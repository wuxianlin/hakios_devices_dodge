/*
 * [dodge: kept in this repository as kernel/overlay/drivers/input/haptic_pmih.c -- the port on the common kernel's tree's
 * (that repository's kernel-overlay/drivers/board/haptic_pmih.c, adapted from the K90 port's annibale_haptic.c), under this
 * branch's names, as the feature "haptic-pmih010x" (the tenth patch of kernel/series wires it).  The register sequences are
 * that port's, unchanged: they were seen working on this phone.]
 *
 * The vibration motor of the OnePlus 13 (dodge, SM8750 "sun"): a linear resonant actuator driven
 * by the haptics block of the PMIC -- Qualcomm's "hv-haptics" (HAP), not a chip on I2C. Adapted
 * from the K90 port's driver (hackios-redmi-k90-annibale, annibale_haptic.c, with thanks), which
 * was itself written against the vendor driver of this very platform (qcom-hv-haptics.c of the
 * OnePlus SM8750 kernel, branch "sixteen").
 *
 * This phone's own numbers (dt: qcom,pmih010x@7/qcom,hv-haptics@f000, reg <0xf000 0xf100 0xf200>):
 * the motor's period 7692 us (dt: qcom,lra-period-us 0x1e0c, the driver's steps of 5 us), 2400 mV
 * (dt: qcom,vmax-mv 0x960, steps of 50 mV), the brake pattern ff 3f 1f over eight steps, sine-
 * shaped brake and drive waveforms -- everything else the K90 port proved on the same silicon.
 *
 * Reached over SPMI through the arbiter's version 7 layout (core 0x0c400000, cnfg 0x0c42d000,
 * observer 0x0c440000, the write side "chnls" 0x0c500000 -- the same bus the buttons and the
 * touch screen's power chain ride), as three peripherals of the PMIH010X at slave 7: 0x7f0 the
 * driver, 0x7f1 its pattern engine, 0x7f2 its boost regulator.
 *
 * Nothing is touched unless boot-arg haptic=N asks (the argument the AW86927's driver takes too,
 * drivers/input/haptic.c, which this file stands in for on a board that lists the feature):
 *   haptic=1  a look, reading only: the arbiter's table, the three peripherals' revisions, the
 *             driver's fault and status registers as Android's driver leaves them
 *   haptic=2  ... the driver module enabled and configured (faults cleared, VMAX, the motor's
 *             period, brake, waveforms), every write read back; nothing played
 *   haptic=3  ... and one short direct drive for 30 ms at haptic_amp=N of 255 (0x60 default):
 *             a blind test run -- the fault register says whether the motor moved
 *   haptic=4  ... and the motor for iOS until the run ends: what iOS plays on its "Actuator"
 *             device (the audio plugin writes /dev/darwin-haptic) becomes the amplitude of the
 *             pattern engine's direct play, refreshed as iOS's waveform goes up and down
 *
 * Limits, whatever asks: a fault (under-voltage, over-current, over-temperature, the boost's
 * short circuit), a write that does not read back, a channel nobody owns for us -- and the
 * driver module is disabled, nothing more that run. No vibration longer than HAPTIC_MAX_MS.
 * At the run's end (and on a panic's way out) the module is disabled, the motor silent.
 */
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/sched_prim.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <miscfs/devfs/devfs.h>
#include <sys/conf.h>
#include <sys/systm.h>
#include <sys/uio.h>
#include <sys/board/services.h>  /* DarwinHapticsReady(): the service Darwin's haptic server waits for (drivers/iokit/BoardHaptics.cpp) */
#include <sys/board/drivers.h>   /* darwin_bt_uart_wait_past_rom(): not while the Bluetooth's controller is on its ROM */
#include "board.h"              /* which board this is and what it has (the feature, the arbiter's windows) */
#include "mmio.h"               /* rd(), wr(): spmi.h below is written against them */
extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
#include "spmi.h"               /* the arbiter's layout, and the one lock every driver of a PMIC takes */

/* the service iOS's haptic server waits for (iokit/Kernel/BoardHaptics.cpp, as the AW86927's driver calls it) */
/* the constants: this phone's device tree and the vendor driver, distilled; data only */
/* the constants: this phone's device tree and the vendor driver, distilled; data only */
/*
 * annibale_haptic_data.h -- the constants annibale_haptic.c drives the K90 motor with, every one of
 * them read off this phone's device tree (qcom,hv-haptics@f000) or the vendor's qcom-hv-haptics.c:
 * the SPMI arbiter's windows and its v7 command words, the three haptics peripherals' ppids, the
 * driver's and pattern engine's registers, the motor's own numbers (period, VMAX, brake samples,
 * waveform shapes) and the timing iOS's waveform is judged by.  Pure data, no code; the driver is
 * its only reader -- the state machine, the SPMI layer and the boot-arg levels stay in the .c.
 */

/* ---- the SPMI arbiter, version 7 (Linux's spmi-pmic-arb.c: everything >= 0x70000000 is "v7") ------ */

/* the windows of the first controller, the device tree's spmi@c42d000 (reg names as they are there) */
#define ARB_CORE_PHYS           ((unsigned long)darwin_board()->spmi.core)     /* the SoC file's spmi { } */
#define ARB_CORE_SIZE           0x003000UL
#define ARB_CNFG_PHYS           ((unsigned long)darwin_board()->spmi.cnfg)
#define ARB_CNFG_SIZE           0x004000UL
#define ARB_CHNLS_PHYS          ((unsigned long)darwin_board()->spmi.channels)
#define ARB_CHANNEL_SIZE        0x1000UL                /* one write channel of the device tree's 4 MB "chnls" */
#define ARB_OBSRV_PHYS          ((unsigned long)darwin_board()->spmi.observer)
#define ARB_OBSRV_SIZE          0x0080000UL

#define ARB_VERSION             0x000
#define ARB_FEATURES            0x004                   /* [10:0] the number of channels */
#define ARB_VERSION_7           0x70000000u

#define ARB_SYSTEM              0                       /* who we are to the arbiter: the application processor */
#define APID_MAX                ((ARB_CORE_SIZE - 0x2000) / 4)  /* v7: the map of what each channel is at core+0x2000 */
#define APID_MAP(n)             (0x2000UL + 4 * (n))    /* core: [19:8] the peripheral (slave and function) */
#define APID_OWNER(n)           (4 * (n))               /* cnfg: [2:0] the system that may write through it */

/* the registers of one channel (the same set in the read window at 0x8000*system + 0x20*apid, and in
 * the write window at 0x1000*apid) */
#define CH_CMD                  0x00
#define CH_STATUS               0x08
#define CH_WDATA0               0x10
#define CH_WDATA1               0x14
#define CH_RDATA0               0x18
#define CH_RDATA1               0x1c
#define STATUS_DONE             0x1
#define STATUS_FAILURE          0x2
#define STATUS_DENIED           0x4
#define STATUS_DROPPED          0x8
#define CMD_OPC(opc)            ((uint32_t)(opc) << 27) /* the opcode, the register [11:4] and the bytes - 1 [2:0] */
#define CMD_REG(reg)            (((uint32_t)(reg) & 0xff) << 4)
#define OPC_EXT_WRITEL          0                       /* eight bytes */
#define OPC_EXT_READL           1                       /* ... read */
#define OPC_EXT_READ            13                      /* ... read */
#define TRANSACT_TIMEOUT_US     2000

/*
 * The three peripherals' ppids, slave and function as the arbiter's table holds them: the block
 * sits on the PMIH010X at slave 7 -- the device tree's /soc/qcom,spmi@c42d000/qcom,pmih010x@7/
 * qcom,hv-haptics@f000, line 41612 of the merged decompile -- so 7 << 8 | 0xf0 and kin.
 */
#define HAP_DRIVER              0x7f0                   /* the driver: registers 0xf0xx */
#define HAP_PATTERN             0x7f1                   /* its pattern engine: 0xf1xx */
#define HAP_BOOST               0x7f2                   /* its boost regulator: 0xf2xx (only looked at) */
/* ---- the driver block (HAP): what the device tree of this phone says, distilled ------------------- */

#define HAP_CFG_REVISION        0xf000                  /* two bytes, the minor in the low one (read 2) */
#define HAP_CFG_HPWR_INTF       0xf00b
#define HAP_CFG_FAULT_STATUS    0xf00c
#define HAP_CFG_RT_LRA_IMPED    0xf00e                  /* the motor's impedance, as measured (read 2) */
#define HAP_CFG_INT_RT_STS      0xf010
#define HAP_CFG_EN_CTL          0xf046                  /* bit 7: the module's enable */
#define HAP_EN                  (1u << 7)
#define HAP_CFG_VMAX            0xf048                  /* millivolts / 50 */
#define HAP_CFG_DRV_WF_SEL      0xf049                  /* [1:0] the drive's shape (1 = sine), bit 4: two's complement */
#define HAP_CFG_AUTO_SHUTDOWN   0xf04a
#define HAP_CFG_HPWR_INTF_CTL   0xf04b                  /* [1:0] high-power rail source (1 = internal boost / BOB) */
#define HAP_CFG_SPMI_PLAY       0xf04c                  /* [2:0] where the samples come from, bit 3 brake, bit 7 play */
#define HAP_PLAY                (1u << 7)
#define HAP_BRAKE_EN            (1u << 3)
#define HAP_SRC_DIRECT          1                       /* the pattern engine's DIRECT_PLAY amplitude */
#define HAP_CFG_BRAKE_MODE      0xf050                  /* [7:6] brake mode (1 = closed loop), [3:2] sine gain, [1:0] brake shape */
#define HAP_CFG_VMAX_HDRM       0xf052                  /* headroom in 50 mV steps */
#define HAP_CFG_TLRA_HIGH       0xf05c                  /* the motor's period, two bytes big-endian, steps of 5 us */
#define HAP_CFG_FAULT_CLR       0xf066                  /* bits 4, 2, 1, 0: clear boost UVLO, short circuit, auto-res error, hpwr */
#define HAP_FAULT_BOOST_UVLO    (1u << 4)
#define HAP_FAULT_CLR_ALL       0x1f

#define HAP_PTN_REVISION        0xf100
#define HAP_PTN_FIFO_READY      0xf108
#define HAP_PTN_DIRECT_PLAY     0xf126                  /* the amplitude the motor is driven at, 0..255 */
#define HAP_PTN_BRAKE_SAMPLES   0xf170                  /* eight steps, the device tree's ff 3f 1f padded with 0 */

/* ---- the boost regulator block (HAP_BOOST): PMIH010X function 0xf2 -------------------------------- */
#define HAP_BOOST_REVISION      0xf200
#define HAP_BOOST_STATUS        0xf208                  /* bit 7: boost ready / VREG_OK */
#define HAP_BOOST_VREG_OK       (1u << 7)
#define HAP_BOOST_HW_CTRL       0xf241                  /* bit 0: follow haptics play state */
#define HAP_BOOST_EN_CTL        0xf246                  /* bit 7: the module's enable */
#define HAP_BOOST_EN            (1u << 7)

#define VIB_CAL_F0_DECIDHZ      1737                    /* K90 persist calibration vib_cal_f0 = 173.7 Hz */
#define VIB_CAL_Z_MOHM          8000                    /* K90 persist calibration vib_cal_z = 8000 mOhm */
#define LRA_PERIOD_US           7692u                  /* dt: qcom,lra-period-us 0x1e0c */
#define LRA_CAL_PERIOD_US       5757                    /* calibrated period 10000000 / 1737 = 5757 us */
#define VMAX_MV                 2400u                  /* dt: qcom,vmax-mv 0x960 */
#define VMAX_STEP_MV            50

static uint8_t brake_samples[8] = { 0xff, 0x3f, 0x1f, 0x00, 0x00, 0x00, 0x00, 0x00 };

/* ---- hv_haptic=4: the timing iOS's waveform is judged by (the POCO X5 Pro driver's numbers) ------ */

#define ACTIVE_US               30000                   /* a write that was not silence counts for this long */
#define SILENT_BELOW            256                     /* of 32768: samples no larger are silence */
#define TAP_US                  60000                   /* longer than this, and it is a vibration, not a tap */
#define SETTLE_US               8000                    /* how long iOS's waveform is listened to before a tap */
#define FOLLOW_US               20000                   /* how often a vibration's strength follows iOS's */
#define HAPTIC_MAX_MS           1000                    /* no vibration longer, then rest for as long */
#define TOLD_EVENTS             24


extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern kern_return_t thread_terminate(thread_t thread);
extern void loader_log_putc(char c);


static vm_offset_t arb_core, arb_cnfg, arb_obsrvr;
static int level;
static uint32_t amplitude = 0x60;
static bool configured, playing, broken, leaving;
static bool written;                            /* something was written: the way out disables the module, configured or not */
static bool writing;                            /* a transfer is being made through the arbiter: the way out waits for it to end */

/*
 * The bus's one lock (drivers/input/buttons.c: darwin_spmi_lock()) is taken for a transfer, but not on the way out
 * (darwin_haptic_pmih_quiesce, below): that runs from the loader's return, on the interrupt way of a processor, and the thread
 * it interrupted may be the one holding the lock -- the buttons' thread, inside a read (2026-12-30: a panic, "hwlock: thread
 * ... is trying to lock ... recursively", locks.c:905, at the end of a run of five minutes) --, and that thread has the
 * processor back only once the way out has returned.  A spin lock is not taken twice by one thread, and a lock not taken is not
 * let go of either: each transfer remembers which it did.  drivers/video/torch.c's quiesce is written the same way.
 */
static void
bus_lock(bool *locked)
{
	*locked = !leaving;
	if (*locked) {
		darwin_spmi_lock();
	}
	__atomic_store_n(&writing, true, __ATOMIC_SEQ_CST);
}

static void
bus_unlock(bool locked)
{
	__atomic_store_n(&writing, false, __ATOMIC_SEQ_CST);
	if (locked) {
		darwin_spmi_unlock();
	}
}

/* every line to the loader's log as well (and to the console when that may be written) */
static int say(const char *format, ...) __printflike(1, 2);

static int
say(const char *format, ...)
{
	char line[300];
	va_list list;
	int length;

	va_start(list, format);
	length = vsnprintf(line, sizeof(line), format, list);
	va_end(list);
	for (const char *c = line; *c != 0; c++) {
		loader_log_putc(*c);
	}
	if (!leaving && ml_get_interrupts_enabled()) {
		printf("%s", line);
	}
	return length;
}

/* rd()/wr() are board/mmio.h's, above -- with the seam the host tests put a model behind */
static void
spin_us(uint32_t us)
{
	uint64_t until;

	nanoseconds_to_absolutetime((uint64_t)us * NSEC_PER_USEC, &until);
	until += mach_absolute_time();
	while (mach_absolute_time() < until) {
	}
}

static void
wait_ms(uint32_t ms)
{
	if (leaving) {
		spin_us(ms * 1000);
	} else {
		delay_for_interval(ms, NSEC_PER_MSEC);
	}
}

static struct {
	uint16_t        ppid;                             /* slave << 8 | function: 0x7f0, 0x7f1, 0x7f2 -- slave 7 (PMIH010X #7), function 0xf0..0xf2 */
	uint16_t        apid;                             /* the channel it is reached through */
	bool            found, ours;                      /* and whether the system that may write is ours */
	vm_offset_t     channel;                          /* its write channel, mapped once known (648 to 650 on this phone) */
} pbuf[3] = { { HAP_DRIVER }, { HAP_PATTERN }, { HAP_BOOST } };

static bool
found_ppid(uint16_t ppid)
{
	for (unsigned i = 0; i < sizeof(pbuf) / sizeof(pbuf[0]); i++) {
		if (pbuf[i].ppid == ppid) {
			return pbuf[i].found;
		}
	}
	return false;
}

/*
 * One transfer at a time through the arbiter (Linux holds one lock for the bus as well): a read goes
 * through the read window and is answered in it, a write through the write window, the address being
 * the 16 bits of the PMIC's and the channel that peripheral's. Returns NULL, or what went wrong.
 */
static const char *
spmi_read16_once(uint16_t ppid, uint16_t addr, uint8_t *bytes, uint32_t count)
{
	vm_offset_t channel;
	uint64_t start, now, interval;
	uint32_t status = 0, data[2] = { 0, 0 };
	const char *problem = NULL;
	int apid = -1;

	for (unsigned i = 0; i < sizeof(pbuf) / sizeof(pbuf[0]); i++) {
		if (pbuf[i].found && pbuf[i].ppid == ppid) {
			apid = pbuf[i].apid;
		}
	}
	if (apid < 0) {
		return "no channel is that peripheral";
	}
	nanoseconds_to_absolutetime(TRANSACT_TIMEOUT_US * (uint64_t)NSEC_PER_USEC, &interval);
	channel = arb_obsrvr + 0x8000UL * ARB_SYSTEM + 0x20UL * (uint32_t)apid;

	/* a read: not while the controller of bluetooth { } is on its ROM (drivers/bluetooth/bt_uart.c: a read of the arbiter's then
	 * left it silent on its UART for the rest of the boot) */
	(void)darwin_bt_uart_wait_past_rom("the motor's driver");
	bool locked;

	bus_lock(&locked);
	start = mach_absolute_time();
	while ((rd(channel + CH_STATUS) & (STATUS_DONE | STATUS_DROPPED | STATUS_FAILURE | STATUS_DENIED)) == 0 &&
	       rd(channel + CH_STATUS) != 0 && mach_absolute_time() - start < interval) {
		spin_us(1);
	}
	wr(channel + CH_CMD, CMD_OPC(count > 4 ? OPC_EXT_READL : OPC_EXT_READ) | CMD_REG(addr & 0xff) | (count - 1));
	start = mach_absolute_time();
	do {
		status = rd(channel + CH_STATUS);
		now = mach_absolute_time();
	} while (!(status & STATUS_DONE) && now - start < interval);
	if (status & STATUS_DONE) {
		data[0] = rd(channel + CH_RDATA0);
		data[1] = count > 4 ? rd(channel + CH_RDATA1) : 0;
	}
	bus_unlock(locked);

	if (!(status & STATUS_DONE)) {
		problem = "no answer from the arbiter";
	} else if (status & STATUS_DENIED) {
		problem = "the arbiter refuses";
	} else if (status & STATUS_FAILURE) {
		problem = "the transfer failed (nobody at that address?)";
	} else if (status & STATUS_DROPPED) {
		problem = "the transfer was dropped";
	} else {
		for (uint32_t i = 0; i < count; i++) {
			bytes[i] = (uint8_t)(data[i / 4] >> (8 * (i % 4)));
		}
	}
	return problem;
}

static const char *
spmi_read16(uint16_t ppid, uint16_t addr, uint8_t *bytes, uint32_t count)
{
	const char *problem = NULL;

	for (int tries = 0; tries < 15; tries++) {
		problem = spmi_read16_once(ppid, addr, bytes, count);
		if (problem == NULL || (strcmp(problem, "the transfer was dropped") != 0 &&
		    strcmp(problem, "no answer from the arbiter") != 0)) {
			break;
		}
		spin_us(100);
	}
	return problem;
}

static const char *
spmi_write16_once(uint16_t ppid, uint16_t addr, const uint8_t *bytes, uint32_t count)
{
	vm_offset_t channel;
	uint64_t start, now, interval;
	uint32_t status = 0;
	const char *problem = NULL;
	int apid = -1;

	channel = 0;
	for (unsigned i = 0; i < sizeof(pbuf) / sizeof(pbuf[0]); i++) {
		if (pbuf[i].found && pbuf[i].ppid == ppid) {
			apid = pbuf[i].apid;
			channel = pbuf[i].channel;
			if (!pbuf[i].ours) {
				problem = "the arbiter lets another system write that peripheral";
			}
		}
	}
	if (apid < 0 && problem == NULL) {
		return "no channel is that peripheral";
	}
	if (problem != NULL) {
		return problem;
	}
	if (channel == 0) {
		return "the peripheral's write channel is not mapped";
	}
	nanoseconds_to_absolutetime(TRANSACT_TIMEOUT_US * (uint64_t)NSEC_PER_USEC, &interval);
	uint32_t w0 = 0, w1 = 0;

	for (uint32_t i = 0; i < count && i < 8; i++) {
		if (i < 4) {
			w0 |= (uint32_t)bytes[i] << (8 * i);
		} else {
			w1 |= (uint32_t)bytes[i] << (8 * (i - 4));
		}
	}

	bool locked;

	bus_lock(&locked);
	start = mach_absolute_time();
	while ((rd(channel + CH_STATUS) & (STATUS_DONE | STATUS_DROPPED | STATUS_FAILURE | STATUS_DENIED)) == 0 &&
	       rd(channel + CH_STATUS) != 0 && mach_absolute_time() - start < interval) {
		spin_us(1);
	}
	wr(channel + CH_WDATA0, w0);
	if (count > 4) {
		wr(channel + CH_WDATA1, w1);
	}
	/* Extended Register Write Long for every write: the short form left darwin_torch.c's register unchanged */
	wr(channel + CH_CMD, CMD_OPC(OPC_EXT_WRITEL) | CMD_REG(addr & 0xff) | (count - 1));
	start = mach_absolute_time();
	do {
		status = rd(channel + CH_STATUS);
		now = mach_absolute_time();
	} while (!(status & STATUS_DONE) && now - start < interval);
	bus_unlock(locked);

	if (!(status & STATUS_DONE)) {
		problem = "no answer from the arbiter";
	} else if (status & STATUS_DENIED) {
		problem = "the arbiter refuses";
	} else if (status & STATUS_FAILURE) {
		problem = "the transfer failed";
	} else if (status & STATUS_DROPPED) {
		problem = "the transfer was dropped";
	}
	return problem;
}

static const char *
spmi_write16(uint16_t ppid, uint16_t addr, const uint8_t *bytes, uint32_t count)
{
	const char *problem = NULL;

	for (int tries = 0; tries < 15; tries++) {
		problem = spmi_write16_once(ppid, addr, bytes, count);
		if (problem == NULL || (strcmp(problem, "the transfer was dropped") != 0 &&
		    strcmp(problem, "no answer from the arbiter") != 0)) {
			break;
		}
		spin_us(100);
	}
	return problem;
}

/* one register, with the write read back and compared (the house rule) */
static bool
hap_read(uint16_t ppid, uint16_t reg, uint8_t *bytes, uint32_t count)
{
	const char *problem = spmi_read16(ppid, reg, bytes, count);

	if (problem != NULL) {
		say("haptic: reading 0x%04x gave: %s\n", reg, problem);
		broken = true;
		return false;
	}
	return true;
}

static bool
hap_put(uint16_t ppid, uint16_t reg, uint8_t value, bool quiet)
{
	uint8_t back = 0;

	if (spmi_write16(ppid, reg, &value, 1) != NULL || !hap_read(ppid, reg, &back, 1)) {
		say("haptic: writing 0x%04x = 0x%02x did not go through\n", reg, value);
		broken = true;
		return false;
	}
	if (back != value) {
		say("haptic: 0x%04x = 0x%02x read back 0x%02x\n", reg, value, back);
		broken = true;
		return false;
	}
	if (!quiet) {
		say("haptic: 0x%04x = 0x%02x\n", reg, value);
	}
	return true;
}

/* Which channel is each of the three peripherals, and who may write it (all of them, for all anyone
 * here asks, answer through one apid or a couple: Linux keeps the first whose system may write). */
static bool
find_peripherals(void)
{
	uint32_t version = rd(arb_core + ARB_VERSION), channels = rd(arb_core + ARB_FEATURES) & 0x7ff;

	say("haptic: the arbiter is version 0x%08x with %u channels\n", version, channels);
	if (version < ARB_VERSION_7) {
		say("haptic: this layout (v7) was not expected: nothing more is done\n");
		return false;
	}
	if (channels > APID_MAX) {
		channels = APID_MAX;
	}
	for (uint32_t n = 0; n < channels; n++) {
		uint32_t map = rd(arb_core + APID_MAP(n)), ppid;
		unsigned owner;

		if (map == 0) {
			continue;
		}
		ppid = (map >> 8) & 0xfff;
		for (unsigned i = 0; i < sizeof(pbuf) / sizeof(pbuf[0]); i++) {
			if ((uint16_t)ppid != pbuf[i].ppid) {
				continue;
			}
			owner = rd(arb_cnfg + APID_OWNER(n)) & 7;
			say("haptic: channel %u is haptics function %#x, written by system %u%s\n", n, ppid & 0xff, owner,
			    (map & (1u << 24)) ? ", which also gets its interrupts" : "");
			if (!pbuf[i].found || owner == ARB_SYSTEM) {
				pbuf[i].found = true;
				pbuf[i].apid = (uint16_t)n;
				pbuf[i].ours = owner == ARB_SYSTEM;
			}
		}
	}
	for (unsigned i = 0; i < sizeof(pbuf) / sizeof(pbuf[0]); i++) {
		if (!pbuf[i].found) {
			say("haptic: no channel of the arbiter is haptics function %#x\n", pbuf[i].ppid & 0xff);
		} else if (pbuf[i].ours) {
			/* (the whole 4 MB of write channels cannot be mapped this early in the boot: kmem_alloc fails) */
			pbuf[i].channel = ml_io_map(ARB_CHNLS_PHYS + ARB_CHANNEL_SIZE * pbuf[i].apid, ARB_CHANNEL_SIZE);
		}
	}
	if (!pbuf[0].found || !pbuf[1].found || !pbuf[2].found) {
		say("haptic: missing peripherals: driver=%d pattern=%d boost=%d\n",
		    pbuf[0].found, pbuf[1].found, pbuf[2].found);
		return false;
	}
	if (!pbuf[0].ours || !pbuf[1].ours || !pbuf[2].ours) {
		say("haptic: peripherals not owned by APPS: driver=%d pattern=%d boost=%d\n",
		    pbuf[0].ours, pbuf[1].ours, pbuf[2].ours);
		return false;
	}
	if (pbuf[0].channel == 0 || pbuf[1].channel == 0 || pbuf[2].channel == 0) {
		say("haptic: failed to map write channels for haptics peripherals\n");
		return false;
	}
	return true;
}

static void
show_state(const char *why)
{
	uint8_t rev[2], fault = 0, rt = 0, hpwr = 0, imp[2] = { 0, 0 }, ready = 0;

	say("haptic: %s:\n", why);
	if (hap_read(HAP_DRIVER, HAP_CFG_REVISION, rev, 2)) {
		say("haptic:   the driver's revision 0x%00x.0x%00x\n", rev[1], rev[0]);
	}
	if (hap_read(HAP_PATTERN, HAP_PTN_REVISION, rev, 2)) {
		say("haptic:   the pattern engine's revision 0x%00x.0x%00x\n", rev[1], rev[0]);
	}
	if (found_ppid(HAP_BOOST)) {
		uint8_t bstatus = 0;

		if (hap_read(HAP_BOOST, 0, rev, 2)) {
			say("haptic:   the boost's revision 0x%00x.0x%00x\n", rev[1], rev[0]);
		}
		if (hap_read(HAP_BOOST, HAP_BOOST_STATUS, &bstatus, 1)) {
			say("haptic:   boost status 0x%00x\n", bstatus);
		}
	}
	hap_read(HAP_DRIVER, HAP_CFG_FAULT_STATUS, &fault, 1);
	hap_read(HAP_DRIVER, HAP_CFG_INT_RT_STS, &rt, 1);
	hap_read(HAP_DRIVER, HAP_CFG_HPWR_INTF, &hpwr, 1);
	hap_read(HAP_DRIVER, HAP_CFG_RT_LRA_IMPED, imp, 2);
	hap_read(HAP_PATTERN, HAP_PTN_FIFO_READY, &ready, 1);
	say("haptic:   fault 0x%00x, real-time status 0x%00x, hpwr 0x%00x, impedance %u mohm, fifo ready 0x%00x\n", fault, rt, hpwr,
	    (unsigned)imp[0] | (unsigned)imp[1] << 8, ready);
	if (fault != 0) {
		say("haptic:   (a fault is set: under-voltage, over-current, over-temperature, or the boost's -- see the vendor's bits at 0x0c)\n");
	}
}

static bool
boost_enable(bool enable)
{
	uint8_t value = enable ? HAP_BOOST_EN : 0;

	if (!pbuf[2].found || !pbuf[2].ours) {
		say("haptic: boost converter peripheral not accessible\n");
		return false;
	}
	if (!hap_put(HAP_BOOST, HAP_BOOST_EN_CTL, value, false)) {
		say("haptic: failed to %s boost converter\n", enable ? "enable" : "disable");
		return false;
	}
	if (enable) {
		uint8_t bstatus = 0, hw_ctrl = 0x01;

		(void)spmi_write16(HAP_BOOST, HAP_BOOST_HW_CTRL, &hw_ctrl, 1);
		for (int i = 0; i < 25; i++) {
			wait_ms(1);
			if (hap_read(HAP_BOOST, HAP_BOOST_STATUS, &bstatus, 1) && (bstatus & HAP_BOOST_VREG_OK)) {
				break;
			}
		}
		say("haptic: boost converter ready, status 0x%00x\n", bstatus);
	}
	return true;
}

static bool
module_enable(bool enable)
{
	uint8_t value = 0;

	if (!hap_read(HAP_DRIVER, HAP_CFG_EN_CTL, &value, 1)) {
		return false;
	}
	value = enable ? HAP_EN : 0;
	if (enable) {
		spin_us(100);                 /* (the vendor's: a moment before enabling, or the hardware's debounce blocks it) */
	}
	return hap_put(HAP_DRIVER, HAP_CFG_EN_CTL, (uint8_t)value, true);
}

static bool
clear_faults(uint8_t *fault_out)
{
	uint8_t clear = HAP_FAULT_CLR_ALL, fault = 0, b_en = HAP_BOOST_EN;

	(void)spmi_write16(HAP_BOOST, HAP_BOOST_EN_CTL, &b_en, 1);
	if (spmi_write16(HAP_DRIVER, HAP_CFG_FAULT_CLR, &clear, 1) != NULL ||
	    !hap_read(HAP_DRIVER, HAP_CFG_FAULT_STATUS, &fault, 1)) {
		return false;
	}
	for (int retry = 0; retry < 6 && fault != 0; retry++) {
		wait_ms(2);
		(void)spmi_write16(HAP_BOOST, HAP_BOOST_EN_CTL, &b_en, 1);
		(void)spmi_write16(HAP_DRIVER, HAP_CFG_FAULT_CLR, &clear, 1);
		(void)hap_read(HAP_DRIVER, HAP_CFG_FAULT_STATUS, &fault, 1);
	}
	/* Transient boost UVLO (0x10) on cold rail ramp is non-fatal once boost is enabled */
	if (fault == HAP_FAULT_BOOST_UVLO) {
		uint8_t bstatus = 0;
		(void)hap_read(HAP_BOOST, HAP_BOOST_STATUS, &bstatus, 1);
		say("haptic: transient boost UVLO 0x10 cleared (bstatus 0x%00x)\n", bstatus);
		fault = 0;
	}
	if (fault_out != NULL) {
		*fault_out = fault;
	}
	return fault == 0;
}

static bool
configure(void)
{
	uint32_t period_us = LRA_PERIOD_US;
	uint32_t tlra = period_us / 5;
	uint8_t two[2], eight[8], fault = 0, no_autosd = 0;

	written = true;
	if (!boost_enable(true)) {
		return false;
	}
	if (!module_enable(true)) {
		return false;
	}
	wait_ms(2);
	/* Keep boost active instead of entering auto-shutdown between taps */
	(void)spmi_write16(HAP_DRIVER, HAP_CFG_AUTO_SHUTDOWN, &no_autosd, 1);
	if (!clear_faults(&fault)) {
		say("haptic: the fault status is 0x%02x after clearing\n", fault);
		broken = true;
		return false;
	}
	if (!hap_put(HAP_DRIVER, HAP_CFG_VMAX, VMAX_MV / VMAX_STEP_MV, false)) {     /* 1300 mV in 50 mV steps */
		return false;
	}
	two[0] = (uint8_t)(tlra >> 8);                    /* (the vendor writes the two bytes of 0x5c together, high first; */
	two[1] = (uint8_t)tlra;                           /* its [3:0] mask falls out of the value itself at 5714 us)      */
	if (spmi_write16(HAP_DRIVER, HAP_CFG_TLRA_HIGH & 0xff, two, 2) != NULL) {
		say("haptic: writing the motor's period %#x us gave a problem\n", period_us);
		broken = true;
		return false;
	}
	if (!hap_put(HAP_DRIVER, HAP_CFG_BRAKE_MODE, (1u << 6) | 0x01, false)) {  /* closed-loop brake, sine-shaped, gain 0 */
		return false;
	}
	memcpy(eight, brake_samples, sizeof(eight));
	if (spmi_write16(HAP_PATTERN, HAP_PTN_BRAKE_SAMPLES & 0xff, eight, 8) != NULL) {
		say("haptic: writing the brake pattern gave a problem\n");
		broken = true;
		return false;
	}
	if (!hap_put(HAP_DRIVER, HAP_CFG_DRV_WF_SEL, 0x10 | 0x01, false)) {       /* two's complement, sine drive */
		return false;
	}
	configured = true;
	say("haptic: the driver and boost converter are configured: %u mV, %u us period (cal f0 %u.%u Hz), brake ff 3f 1f, sine waveforms, module enabled\n",
	    VMAX_MV, period_us, VIB_CAL_F0_DECIDHZ / 10, VIB_CAL_F0_DECIDHZ % 10);
	return true;
}

/* one direct drive of `ms' at `amp': what level 3 plays, and what a tap of level 4 becomes */
static bool
drive(uint8_t amp, uint32_t ms)
{
	uint8_t fault = 0;

	(void)clear_faults(NULL);
	if (!hap_put(HAP_PATTERN, HAP_PTN_DIRECT_PLAY, amp, true) ||
	    !hap_put(HAP_DRIVER, HAP_CFG_SPMI_PLAY, HAP_PLAY | HAP_BRAKE_EN | HAP_SRC_DIRECT, true)) {
		return false;
	}
	playing = true;
	wait_ms(ms);
	if (!hap_put(HAP_DRIVER, HAP_CFG_SPMI_PLAY, HAP_SRC_DIRECT, true)) {
		return false;
	}
	playing = false;
	wait_ms(10);                                      /* (the brake does its work over some periods) */
	if (!hap_read(HAP_DRIVER, HAP_CFG_FAULT_STATUS, &fault, 1)) {
		return false;
	}
	if (fault != 0 && !clear_faults(&fault)) {
		say("haptic: the fault register reads 0x%00x after driving at 0x%00x: giving up on the motor\n", fault, amp);
		broken = true;
		return false;
	}
	return true;
}

/* ---- haptic_boot=4: the motor for iOS (the scheme of the POCO X5 Pro's level 5, onto a direct drive) -------- */

static volatile uint64_t heard_us, quiet_us, onset_us;
static volatile uint32_t heard_peak;
static uint64_t written_frames;
static unsigned taps, loops, capped;

static uint64_t
now_us(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / NSEC_PER_USEC;
}

/* From the audio server's I/O thread or CLI test writes: never waits. */
static int
haptic_write(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	int16_t samples[256];
	int error = 0;

	if (uio_resid(uio) > 0 && uio_resid(uio) <= 12) {
		char cmd[16] = { 0 };
		user_ssize_t len = uio_resid(uio);

		if ((error = uiomove(cmd, (int)len, uio)) != 0) {
			return error;
		}
		if (cmd[0] == '0' || (cmd[0] == 'o' && cmd[1] == 'f')) {
			quiet_us = now_us();
			return 0;
		}
		if ((cmd[0] >= '1' && cmd[0] <= '9') || cmd[0] == 't' || cmd[0] == 'c' || cmd[0] == 'o') {
			uint64_t now = now_us();
			uint32_t scale = (cmd[0] >= '1' && cmd[0] <= '9') ? (uint32_t)(cmd[0] - '0') : 6;

			onset_us = now > SETTLE_US ? now - SETTLE_US : 1;
			heard_us = now;
			heard_peak = scale * 3600;
			written_frames++;
			thread_wakeup((event_t)&heard_us);
			return 0;
		}
	}
	while (uio_resid(uio) >= 2) {
		user_ssize_t bytes = uio_resid(uio);
		uint32_t peak = 0;

		if (bytes > (user_ssize_t)sizeof(samples)) {
			bytes = sizeof(samples);
		}
		bytes &= ~(user_ssize_t)1;
		if ((error = uiomove((caddr_t)samples, (int)bytes, uio)) != 0) {
			break;
		}
		for (unsigned i = 0; i < bytes / 2; i++) {
			uint32_t v = samples[i] < 0 ? (uint32_t)-(int32_t)samples[i] : (uint32_t)samples[i];

			peak = v > peak ? v : peak;
		}
		written_frames += (uint64_t)bytes / 2;
		if (peak > SILENT_BELOW) {
			uint64_t now = now_us();

			if (heard_us == 0 || quiet_us > heard_us || now - heard_us >= ACTIVE_US) {
				onset_us = now;
				heard_peak = 0;
			}
			heard_us = now;
			if (peak > heard_peak) {
				heard_peak = peak;
			}
			thread_wakeup((event_t)&heard_us);
		} else {
			quiet_us = now_us();
		}
	}
	if (uio_resid(uio) == 1) {
		char c = 0;
		(void)uiomove(&c, 1, uio);
	}
	return error;
}

static int
haptic_open(__unused dev_t dev, __unused int flags, __unused int type, __unused struct proc *p)
{
	return 0;
}

static const struct cdevsw haptic_cdevsw = {
	.d_open = haptic_open, .d_close = haptic_open, .d_read = eno_rdwrt, .d_write = haptic_write,
	.d_ioctl = eno_ioctl, .d_stop = eno_stop, .d_reset = eno_reset, .d_select = eno_select,
	.d_mmap = eno_mmap, .d_strategy = eno_strat, .d_type = 0
};

/*
 * How strong to drive with what iOS plays: the POCO X5 Pro driver's reasoning, onto an amplitude of 255 --
 * from a third of iOS's full scale at the haptic_amp of the boot-arg, down to five eighths of it for
 * the softest feedbacks, never above.
 */
static uint8_t
amplitude_for(uint32_t peak)
{
	uint32_t low = amplitude * 5 / 8, third = 32767 / 3;

	return (uint8_t)(peak >= third ? amplitude : low + (amplitude - low) * peak / third);
}

static void
serve(void)
{
	enum { IDLE, TAP, LOOP, REST } state = IDLE;
	uint64_t since = 0, rest_until = 0, last_look = 0, tap_onset = 0, followed = 0;
	uint8_t driving = 0;
	int major = cdevsw_add(-1, &haptic_cdevsw);

	if (major < 0 || devfs_make_node(makedev(major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0666, "darwin-haptic") == NULL) {
		say("haptic: /dev/darwin-haptic cannot be made\n");
		DarwinHapticsGone();
		return;
	}
	DarwinHapticsReady();
	say("haptic: THE MOTOR PLAYS WHAT IOS PLAYS ON ITS ACTUATOR (/dev/darwin-haptic) from here on, until the run ends\n");
	while (!broken) {
		uint64_t now = now_us();
		bool active = heard_us != 0 && now - heard_us < ACTIVE_US;
		uint32_t peak = heard_peak;
		uint8_t amp = amplitude_for(peak);

		switch (state) {
		case IDLE:
		case TAP:
			if (active && onset_us != tap_onset && now - onset_us >= SETTLE_US) {
				uint64_t began = onset_us;

				if (state == TAP && playing) {
					if (!hap_put(HAP_DRIVER, HAP_CFG_SPMI_PLAY, HAP_SRC_DIRECT, true)) {
						break;
					}
					playing = false;
					wait_ms(4);
				}
				(void)clear_faults(NULL);
				if (!hap_put(HAP_PATTERN, HAP_PTN_DIRECT_PLAY, amp ? amp : 1, true) ||
				    !hap_put(HAP_DRIVER, HAP_CFG_SPMI_PLAY, HAP_PLAY | HAP_BRAKE_EN | HAP_SRC_DIRECT, true)) {
					break;
				}
				playing = true;
				driving = amp ? amp : 1;
				state = TAP;
				since = now;
				tap_onset = began;
				taps++;
				if (taps + loops <= TOLD_EVENTS) {
					say("haptic: tap %u: iOS's waveform peaks at %u of 32768: the motor driven directly at 0x%02x\n", taps,
					    peak, driving);
				}
				break;
			}
			if (state == IDLE) {
				break;
			}
			if (active && quiet_us < tap_onset && now - since > TAP_US) {
				state = LOOP;
				since = followed = now;
				loops++;
				heard_peak = 0;
				if (taps + loops <= TOLD_EVENTS) {
					say("haptic: vibration %u: iOS goes on playing (peak %u): the motor keeps being driven, %u ms at "
					    "most\n", loops, peak, HAPTIC_MAX_MS);
				}
			} else if (!active && now - since > TAP_US) {
				if (!hap_put(HAP_DRIVER, HAP_CFG_SPMI_PLAY, HAP_SRC_DIRECT, true)) {
					break;
				}
				playing = false;
				state = IDLE;
			}
			break;
		case LOOP:
			if (active && now - followed >= FOLLOW_US) {
				followed = now;
				heard_peak = 0;
				if (amp != 0 && (amp > driving + 8 || amp + 8 < driving)) {
					if (!hap_put(HAP_PATTERN, HAP_PTN_DIRECT_PLAY, amp, true)) {
						break;
					}
					driving = amp;
				}
			}
			if (!active || now - since > HAPTIC_MAX_MS * 1000ull) {
				bool cut = now - since > HAPTIC_MAX_MS * 1000ull;

				if (cut) {
					capped++;
					rest_until = now + HAPTIC_MAX_MS * 1000ull;
				}
				if (!hap_put(HAP_DRIVER, HAP_CFG_SPMI_PLAY, HAP_SRC_DIRECT, true)) {
					break;
				}
				playing = false;
				state = rest_until > now ? REST : IDLE;
				if (taps + loops <= TOLD_EVENTS + 1) {
					say("haptic: vibration %u: %s after %llu ms (last driven at 0x%02x)\n", loops,
					    cut ? "CUT at the limit" : "iOS stopped, and so does the motor", (now - since) / 1000, driving);
				}
			}
			break;
		case REST:
			if (now >= rest_until) {
				state = IDLE;
			}
			break;
		}
		if (state != IDLE && state != REST && now - last_look > 1000000) {
			uint8_t fault = 0;

			last_look = now;
			if (!hap_read(HAP_DRIVER, HAP_CFG_FAULT_STATUS, &fault, 1)) {
				broken = false;
			} else if (fault != 0 && !clear_faults(&fault)) {
				static const uint8_t stop_play = HAP_SRC_DIRECT;
				say("haptic: fault 0x%00x while playing: stopping current vibration and resetting\n", fault);
				(void)spmi_write16(HAP_DRIVER, HAP_CFG_SPMI_PLAY, &stop_play, 1);
				playing = false;
				state = IDLE;
			}
		}
		if (state == IDLE) {
			assert_wait((event_t)&heard_us, THREAD_INTERRUPTIBLE);
			uint64_t check_now = now_us();
			if (broken || (heard_us != 0 && check_now - heard_us < ACTIVE_US)) {
				clear_wait(current_thread(), THREAD_AWAKENED);
			} else {
				thread_block(THREAD_CONTINUE_NULL);
			}
		} else {
			wait_ms(4);
		}
	}
	DarwinHapticsGone();
	say("haptic: the motor is given up on (%u taps and %u vibrations played, %u cut at %u ms)\n", taps, loops, capped,
	    HAPTIC_MAX_MS);
}

static void
haptic_thread(__unused void *parameter, __unused wait_result_t result)
{
	/* (nothing of the arbiter is read, its tables included, while the controller of bluetooth { } is on its ROM: spmi.h) */
	(void)darwin_bt_uart_wait_past_rom("the motor's driver");
	arb_core = ml_io_map(ARB_CORE_PHYS, ARB_CORE_SIZE);
	arb_cnfg = ml_io_map(ARB_CNFG_PHYS, ARB_CNFG_SIZE);
	arb_obsrvr = ml_io_map(ARB_OBSRV_PHYS, ARB_OBSRV_SIZE);
	if (arb_core == 0 || arb_cnfg == 0 || arb_obsrvr == 0) {
		say("haptic: the arbiter's windows cannot be mapped: nothing is done\n");
		goto done;
	}
	say("haptic: level %u: %s\n", level, level == 1 ? "a look, reading only" : level == 2 ? "the driver configured, nothing played" :
	    level == 3 ? "one direct drive of 30 ms" : "the motor for iOS");
	if (!find_peripherals()) {
		goto done;
	}
	show_state("as found");
	if (level >= 2) {
		if (!configure()) {
			goto done;
		}
		show_state("after configuring");
	}
	if (level == 3 && !broken) {
		if (drive((uint8_t)amplitude, 30)) {
			say("haptic: drove the motor at 0x%02x for 30 ms with no fault reported\n", amplitude);
		}
		show_state("after driving");
	} else if (level == 4 && !broken) {
		serve();
	}
done:
	if (written) {
		static const uint8_t stop_play = HAP_SRC_DIRECT, module_off = 0, boost_off = 0;

		(void)spmi_write16(HAP_DRIVER, HAP_CFG_SPMI_PLAY, &stop_play, 1);
		(void)spmi_write16(HAP_DRIVER, HAP_CFG_EN_CTL, &module_off, 1);
		(void)spmi_write16(HAP_BOOST, HAP_BOOST_EN_CTL, &boost_off, 1);
	}
	say("haptic: done\n");
	thread_terminate(current_thread());
}

void
darwin_haptic_pmih_init(void)
{
	thread_t thread;

	if (!PE_parse_boot_argn("haptic", &level, sizeof(level)) || level <= 0) {
		return;                         /* nothing is touched unless the boot argument asks */
	}
	if (darwin_board() == NULL || !darwin_board_has(DARWIN_HAS_HAPTIC_PMIH010X) || darwin_board()->spmi.core == 0) {
		say("haptic: disabled: this board's board.dts lists neither \"haptic-pmih010x\" in features nor where the PMIC"
		    " arbiter is (spmi { } of the SoC file)\n");
		level = 0;
		return;
	}
	if (level > 4) {
		level = 4;
	}
	PE_parse_boot_argn("haptic_amp", &amplitude, sizeof(amplitude));
	if (amplitude > 0xff) {
		amplitude = 0x60;
	}
	if (kernel_thread_start(haptic_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}

/*
 * At the run's end and on a panic's way out: the driver module disabled, the motor silent.  From the loader's return, on the
 * interrupt way of a processor (drivers/board/drivers.c: darwin_drivers_quiesce): the bus's lock is not taken here, whatever
 * thread holds it (bus_lock(), above); a transfer this driver was making is waited for first -- the thread making it finishes
 * what it writes, 100 ms at most; a stopped processor's never ends --, and with the arbiter then taken while another driver's
 * thread, interrupted mid-transfer, still has its channel busy, the arbiter may drop one of the two: said, and the motor's
 * registers are as they are (the loader's own reset ends what the motor still does).
 */
void
darwin_haptic_pmih_quiesce(void)
{
	if (written) {
		static const uint8_t stop_play = HAP_SRC_DIRECT, module_off = 0, boost_off = 0;
		const char *problem;
		bool waited = false;

		__atomic_store_n(&leaving, true, __ATOMIC_SEQ_CST);
		for (unsigned i = 0; i < 100 && __atomic_load_n(&writing, __ATOMIC_SEQ_CST); i++) {
			wait_ms(1);
			waited = true;
		}
		problem = spmi_write16(HAP_DRIVER, HAP_CFG_SPMI_PLAY, &stop_play, 1);
		if (problem != NULL) {
			say("haptic: at the run's end: the play register: %s\n", problem);
		}
		problem = spmi_write16(HAP_DRIVER, HAP_CFG_EN_CTL, &module_off, 1);
		if (problem != NULL) {
			say("haptic: at the run's end: the driver module's enable: %s\n", problem);
		}
		problem = spmi_write16(HAP_BOOST, HAP_BOOST_EN_CTL, &boost_off, 1);
		if (problem != NULL) {
			say("haptic: at the run's end: the boost converter's enable: %s\n", problem);
		}
		if (waited) {
			say("haptic: at the run's end: waited for a transfer to end%s\n",
			    __atomic_load_n(&writing, __ATOMIC_SEQ_CST) ? " (it had not, after 100 ms)" : "");
		}
		if (level == 4) {
			say("haptic: at the run's end: %u taps and %u vibrations played (%u cut at %u ms), from %llu frames iOS wrote; "
			    "the driver module and boost converter are disabled\n", taps, loops, capped, HAPTIC_MAX_MS, written_frames);
		}
	}
}
