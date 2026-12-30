/*
 * [dodge, kept in this repository: kernel/overlay/drivers/net/pcie.c -- what the main kernel's tree did for the OnePlus
 * 13's WCN7850 in its loader (xnuloader/op13_wifi_link_probe.inc, op13_wifi_phy_probe.inc, op13_wifi_mhi_survey.inc,
 * op13_wifi_aop_pdc.inc and loader.c's "op13-wifi-clocks"), done in the kernel instead.  The link was seen up on the phone
 * from the loader, which had the firmware's clock and RPMh protocols to switch things by name; here the same is done by
 * writing what those protocols' drivers write.  Seen on the phone from this kernel: steps 1 to 8 on 2026-11-23, 9
 * and 10 on 2026-11-24, and 11 and 12 in the night after it.]
 *
 * A radio on the SoC's first PCIe controller, from nothing and step by step.  Every address is the board's: the
 * controller's blocks, and the places of its clocks, power domains and resets in the clock controller, are the SoC
 * file's pcie { }; the radio's rails, its pins and what the always-on processor is told of it are the board file's
 * wifi { }.  Nothing here is touched unless a boot-arg asks for it.
 *
 * The radio (a Qualcomm WCN7850, device 0x110e) hangs off the first PCIe controller, and what Android's kernel does to
 * switch it on is spread over its regulators, its pins, the clock controller, the always-on processor's mailbox
 * (cnss2's cnss_aop_pdc_reconfig()), the clock resource manager the controller's votes go to ("CESTA": crm@N of the
 * tree), the state manager that lets the controller change its power state by itself, the PHY and the host driver
 * (pci-msm.c) -- all of that before the device is spoken to over its first BAR by an MHI host (net/mhi_host.c:
 * the next piece).
 *
 * Boot-arg pcie_step=N performs steps 1 to N and stops; a step says what it is about to touch before it touches it and
 * what it found after, reads come before writes, and a step that does not find what it needs ends the sequence instead
 * of going on blind.  pcie_pause=MS waits after each announcement (default 1000: what the loader needs to note the end
 * of the log; 0: none).
 *
 *   1  reads   the clock controller: the votes, the power domains, the sources and the branches as they are; the
 *              TCSR's register; the pins; and RPMh's command database: where the radio's rails are
 *   2  writes  the clock controller: the RSCC's two votes, the power domains' collapse votes cleared and the domains
 *              on, the AUX clock's and the PHY reference's sources, the TCSR's reference on, the branches
 *   3  talks    to the always-on processor: its mailbox opened unless it is, and the radio's PDC messages sent
 *              (wifi { } pdc: the tree's qcom,pdc_init_table), before the radio is powered
 *   4  writes  the pins as the radio is off and is about to be powered: the endpoint in reset, the enable low, the
 *              two sw-ctrl pins and the clock request to their functions, the wake pin an input, the host's SOL pin an
 *              output that is low and the device's an input
 *   5  asks    RPMh for the radio's rails -- the voltage, the mode, then on --, and the enable pin high
 *   6  writes  the PHY: the state manager's tables and its start, the CRM's votes, the resets pulsed, the
 *              controller's own words, the PHY's words (the tree's qcom,phy-sequence), the PIPE clock; and waits for it
 *   7  writes  the root port (DBI mirroring off, its identity read, its configuration), lets the endpoint out of
 *              reset, waits for the link, and reads the endpoint's identity through the configuration window
 *   8  writes  the endpoint's BARs, the root port's memory window and the second outbound window; the endpoint's
 *              memory decoded, bus mastering off; and reads the endpoint's MHI registers
 *   9  maps    the radio's memory: a pool of the kernel's own, where the SoC file's pcie { } dma says the device
 *              sees it, behind a context of the SMMU's for the radio's stream (smmu { } wifi-stream), a free match
 *              register and context found as net/wifi.c and sound/sound.c find theirs; the pool itself is the
 *              kernel's from the thread's start (pool_taken()), while its memory is still in one piece
 *  10  writes  the root complex's table of bus/device/function to stream ID (its bypass off), the endpoint's
 *              interrupts (its "MSI": thirty-two vectors) into a word of the pool's first page, and bus mastering
 *              on, at the endpoint and at the root port
 *  11  boots   the firmware over MHI (net/mhi_host.c): the device's crash dump told where to land, then its
 *              secondary boot loader through BHI, the whole image through BHIe, and the channels of its mission started
 *  12  says    HELLO to the firmware over QRTR, and listens to what it says for a while
 *  13  gives    that QRTR to the kernel: its ports on the radio's two channels (sys/board/qrtr.h), for the
 *              QMI helpers (sys/board/qmi.h) and whoever uses them -- a thread of ours looks at the rings
 *              meanwhile --, and, only when this is the last step asked for, asks the firmware's
 *              service what it is: by hand, the beginning of its answer written down, and through
 *              the helpers (asked before the exchange of step 14, the firmware takes that ill: below)
 *  14  has     the exchange with the firmware that comes before its driver, as the old tree's loader had
 *              it (pcie_wlfw.inc): its indications registered, the host's capabilities told, the memory it
 *              asks for given from the pool, what it is, its files --, until it says it is ready
 *  15  hands    the radio to its driver: Linux's ath12k, compiled outside this tree on the kernel's layer for
 *              Linux drivers (tools/mk-wifi-driver.sh, in this phone's repository) -- from there, and, with
 *              wifi_lx=2, the radio's registers written by its own code; what it asks of the kernel beyond
 *              sys/board/lx.h is at "for the radio's driver"
 *
 * (The loader also voted, by their names in the firmware's clock database, for three clocks of the SMMU's own side before
 * any of the device's DMA -- gcc_mmu_tcu_vote_clk, gcc_hlos1_vote_all_smmu_mmu_clk and gcc_hlos1_vote_aggre_noc_mmu_pcie_qtb_clk
 * --: no public source says where those three are in the clock controller, so they are not asked for here.  The device's
 * first DMA went without them: its boot loader was taken in 88 ms on the phone.)
 *
 * What the steps brought up stays until the run ends, and is then put back -- the endpoint in reset, the radio off,
 * the votes withdrawn, the clocks and the power domains as they were found, the SMMU's context for the stream switched
 * off --; pcie_keep=1 leaves it as it is.  (Of the SMMU's, only the context is switched off: on this phone the sound's
 * writing the stream's registers back, and reading the fault status after them, was an external abort three runs
 * running.)  The
 * CRM's hardware map is left either way: the loader, finding it claimed, would not go on ("cold reset required"),
 * so a run that finds it exactly as this leaves it goes on, and nothing writes to it again.  The same on a panic's
 * way back to the loader, where nothing sleeps and no lock is taken.
 */

#include <kern/clock.h>
#include <kern/kalloc.h>
#include <kern/locks.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/board/input.h>
#include <sys/board/lx.h>                  /* the Wi-Fi driver's object: what it asks of the kernel, this radio's part of it (step 14) */
#include <sys/board/qmi.h>                  /* the QMI helpers: what speaks to the firmware's service (step 13) */
#include <sys/board/qrtr.h>                 /* the kernel's ports on the radio's channels */
#include <sys/random.h>                   /* read_random(): the MHI host's transaction numbers */
#include <sys/systm.h>
#include <vm/memory_types.h>              /* VM_WIMG_WCOMB: the pool's mapping for the processor (ml_io_map_unmappable) */
#include <vm/vm_kern.h>
#include <vm/vm_kern_xnu.h>          /* xnu-12377: the KMA flags and kmem_alloc moved to the internal header */
#include "kernel.h"
#include "board.h"
#include "wifi.h"                   /* the Wi-Fi's own: its options, its files, the radio's address, the driver's start */
#include "log.h"
#include "time.h"
#include "cache.h"                   /* the SMMU reads its page tables from memory: flushed before it is told of them */
#include "smmu.h"                    /* the SMMU between the SoC's devices and memory: its registers */
#include "cmd_db.h"                  /* the command database the boot loader leaves: RPMh's resources by name */
#include "soc.h"                     /* the always-on processor's mailbox: darwin_soc_aop_open(), darwin_soc_aop_send() */
#include "mhi_host.h"                /* the MHI registers' offsets in the endpoint's BAR0, for the last step's reads */
/* What the audio DSP's and the Wi-Fi DSP's starts use too (board/soc.c): the mailbox to the always-on processor is one
 * for all of them, behind a lock each takes. */
extern lck_mtx_t darwin_aop_mailbox_lock;
extern void darwin_rpmh_lock(void);
extern void darwin_rpmh_unlock(void);

#define STEPS                   15
#define CONTROLLER_STEPS        10             /* of them the controller's own; the firmware's come after */
#define FIRMWARE_STEPS          12             /* ... the kernel's router on the firmware's channels ... */
#define ROUTER_STEPS            13             /* ... the exchange with it before its driver ... */
#define EXCHANGE_STEPS          14             /* ... and the radio's driver after those */
#define SPACE_STEP              9              /* ... of which the one that maps the radio's memory (step_space) */

static uint32_t last_step, pause_ms = 1000;
static uint32_t step;                   /* the one being performed */
static uint32_t new_from;               /* the first of the steps that have not been seen to work: they wait */
static char last_write[112] = "nothing written";
static bool leaving;                    /* on the way back to the loader after a panic: no lock is taken, nothing sleeps */
static bool keep, brought;              /* pcie_keep; something was written, and is to be put back at the run's end */
static bool faulted;                    /* a block that cannot be mapped was asked for */
static const struct darwin_board *B;
#define P                       (&B->pcie)      /* the SoC file's pcie { } */

DARWIN_DEFINE_SAY(!leaving)

static LCK_GRP_DECLARE(pcie_lock_group, "hakios-pcie");
static LCK_MTX_DECLARE(state_lock, &pcie_lock_group);

/* ---- register access ------------------------------------------------------------------------------------------------- */
/*
 * Most of the blocks are reached as the loader reached them: a volatile access, each write followed by a barrier
 * (board/mmio.h, DARWIN_MMIO_SYNC).  The SMMU's registers on this phone are not the hardware's but the hypervisor's
 * imitation of them: an access traps and is carried out on our behalf, which works for the simplest instruction forms
 * only (DARWIN_MMIO_EXACT: how sound/sound.c and net/wifi.c reach theirs, and what the phone's own log shows of it: a
 * context's control word that reads 0x37cee702 while off).  So the one file is read twice, the second time under that
 * form and under names of this driver's own; which of the two a block takes is the block's to say.
 */
#define DARWIN_MMIO_SYNC
#include "mmio.h"
#if defined(DARWIN_MMIO_TEST)
#define rd_exact(a)           darwin_test_rd(a)
#define wr_exact(a, v)        darwin_test_wr((a), (v))
#else
#undef DARWIN_MMIO_H
#define DARWIN_MMIO_EXACT
#define rd                      rd_exact
#define wr                      wr_exact
#include "mmio.h"
#undef rd
#undef wr
#undef DARWIN_MMIO_EXACT
#endif
#include "ipc.h"                     /* the always-on processor's mailbox: its words and its doorbell */
#include "rpmh.h"                    /* darwin_rpmh_send_rsc(): a request to RPMh through the sequencer */

struct block {
	const char *name;
	uint32_t phys, size;
	vm_offset_t base;
	bool imitated;                    /* the hypervisor's imitation of the registers: each access in the simplest form (above) */
	bool beyond_said;                 /* a register beyond what was mapped of it was asked for: said once */
};

/* Whether a register is within what was mapped of its block: its size, to the end of its page. */
static bool
within(struct block *b, uint32_t offset)
{
	return offset < ((b->size + 0xfffu) & ~0xfffu);
}

/* A register asked for beyond that: at that address of the kernel's lies whatever was mapped next, another block's or
 * nothing (BAR0, above) -- nothing is read or written there.  Said once for the block, and a fault, as a block that cannot be
 * mapped is: the step that asked ends there. */
static void
beyond(struct block *b, uint32_t offset)
{
	if (!b->beyond_said) {
		b->beyond_said = true;
		say("pcie: %u: %s at %#x is BEYOND THE %#x BYTES MAPPED OF IT (from %#x): not read or written\n", step, b->name,
		    b->phys + offset, (b->size + 0xfffu) & ~0xfffu, b->phys);
	}
	faulted = true;
}

/* Mapped on first use, by whole pages from the one the first register is in (the ELBI's and the TCSR's are not at a
 * page's start).  A block that cannot be mapped: every read of it is all ones, every write to it is dropped, and the
 * step ends with that said. */
static void
need(struct block *b)
{
	uint32_t skip = b->phys & 0xfffu;

	if (b->base == 0) {
		b->base = ml_io_map(b->phys - skip, (skip + b->size + 0xfffu) & ~0xfffu);
		if (b->base == 0) {
			say("pcie: %u: %s at %#x CANNOT BE MAPPED\n", step, b->name, b->phys);
			faulted = true;
			return;
		}
		b->base += skip;
	}
}

/* A word read, or written: in the form the block takes. */
static uint32_t
read_word(struct block *b, uint32_t offset)
{
	return b->imitated ? rd_exact(b->base + offset) : rd(b->base + offset);
}

static void
write_word(struct block *b, uint32_t offset, uint32_t value)
{
	if (b->imitated) {
		wr_exact(b->base + offset, value);
	} else {
		wr(b->base + offset, value);
	}
}

static uint32_t
peek(struct block *b, uint32_t offset)
{
	need(b);
	if (b->base == 0) {
		faulted = true;
		return ~0u;
	}
	if (!within(b, offset)) {
		beyond(b, offset);
		return ~0u;
	}
	return read_word(b, offset);
}

static void
poke(struct block *b, uint32_t offset, uint32_t value)
{
	need(b);
	if (b->base == 0) {
		faulted = true;
		return;
	}
	if (!within(b, offset)) {
		beyond(b, offset);
		return;
	}
	write_word(b, offset, value);
}

static uint32_t
get(struct block *b, const char *name, uint32_t offset)
{
	uint32_t value = peek(b, offset);

	say("pcie: %u: %s %s (%#x) = %#x\n", step, b->name, name, b->phys + offset, value);
	return value;
}

static void
put(struct block *b, const char *name, uint32_t offset, uint32_t value)
{
	need(b);
	say("pcie: %u: about to write %s %s at %#x: %#x\n", step, b->name, name, b->phys + offset, value);
	snprintf(last_write, sizeof(last_write), "step %u wrote %#x to %s %s at %#x", step, value, b->name, name, b->phys + offset);
	brought = true;
	if (b->base == 0) {
		faulted = true;
		return;
	}
	write_word(b, offset, value);
}

/* Some bits of a register cleared and others set, as it was read first.  Returns what it was. */
static uint32_t
change(struct block *b, const char *name, uint32_t offset, uint32_t clear, uint32_t set)
{
	uint32_t was = get(b, name, offset);

	put(b, name, offset, (was & ~clear) | set);
	return was;
}

/* Those of a register's bits that `mask` names to equal `want`, within `ms`; sleeping, or spinning on the way back to
 * the loader. */
static bool
until(struct block *b, const char *name, uint32_t offset, uint32_t mask, uint32_t want, uint32_t ms)
{
	need(b);
	if (b->base == 0) {
		(void)get(b, name, offset);
		return false;
	}
	for (uint32_t i = 0; i < ms * 10; i++) {
		if ((peek(b, offset) & mask) == want) {
			return true;
		}
		if (leaving) {
			spin_us(100);
		} else {
			sleep_us(100);
		}
	}
	(void)get(b, name, offset);
	say("pcie: %u: %s %s does not come to %#x of %#x within %u ms\n", step, b->name, name, want, mask, ms);
	return false;
}

#define bit(n)                 (1u << (n))

/* Time for the loader to note what has just been said, where it is not yet known to be harmless. */
static void
hold(void)
{
	if (step >= new_from && pause_ms && !leaving) {
		sleep_ms(pause_ms);
	}
}

static void
announce(const char *what)
{
	say("pcie: step %u: %s\n", step, what);
	hold();
}

/* ---- the blocks ------------------------------------------------------------------------------------ */

static struct block gcc = { "the clock controller's", 0, 0x80000, 0, false };
static struct block tcsr = { "the TCSR's", 0, 0x40, 0, false };
static struct block parf = { "the controller's", 0, 0x3000, 0, false };
static struct block phy = { "the PHY's", 0, 0x2000, 0, false };
static struct block dm = { "the root port's", 0, 0x1000, 0, false };
static struct block elbi = { "the ELBI's", 0, 0x1000, 0, false };
static struct block iatu = { "the iATU's", 0, 0x1000, 0, false };
static struct block conf = { "the endpoint's configuration", 0, 0x1000, 0, false };
static struct block sm = { "the state manager's", 0, 0x8000, 0, false };
static struct block crm = { "the CRM's", 0, 0x6000, 0, false };

/*
 * The endpoint's BAR0, whole.  Its first page is MHI's; its first half MiB is the chip's own, fixed (among it the register
 * that chooses a window); its second half MiB shows one of the chip's windows, and that is where the radio's driver reaches
 * the copy engines and its own processor's registers ("for the radio's driver", below) -- through this mapping of the
 * kernel's, not through the one the driver maps for itself.
 *
 * This was one page, MHI's.  Nothing of the kernel's own goes beyond that page, and the host test's says nothing of how much
 * of a block was mapped (its addresses are where the registers are, however many bytes were asked for), so the driver's first
 * access through a window on the phone (2026-11-24, the run L11-04) was made at the page's address plus 0x3278 -- read, and
 * written, in whatever the kernel had mapped next -- and plus 0x80000, which something answered with an external abort (a
 * panic: "Unhandled implementation specific error"; no register of the chip's was reached).
 */
#define BAR0_BYTES              0x200000u     /* as the chip's BAR says of itself (its mask, step 8) and as its driver maps it */

/*
 * The WCN7850 comes in two revisions, and an OnePlus 13 carries either.  Android drives the first with its qca_cld3_peach and
 * the second with qca_cld3_peach_v2 -- it asks the chip (dmesg, on a phone of the first: "Driver built for chip ver 0x2,
 * enumerated ver 0x1, reject unsupported driver") -- and gives each its own files: the first amss.bin, the ODM's bdwlang.elf,
 * phy_ucode.elf, aux_ucode.elf and qdss_trace_config_v1.cfg; the second the "20" family and bdwlan.elf, which are what the
 * board's wifi { } names (the port was made on a phone of the second).  The old tree's port met the first on 2026-11-25
 * ("wifi: the WCN7850's two revisions -- peach and peach_v2", its loader sizing the second aperture after BAR0); this kernel
 * met it on 2026-11-27 and stopped at step 8: "BAR1 is 0x200000 bytes ... does not fit where the SoC file puts it (0x40300000)".
 *
 * What tells the two apart before anything is downloaded is the chip's second aperture, the BAR at 0x18: 32 KiB on the second
 * revision and 2 MiB on the first -- but only once BAR0 is in place: until then the endpoint says 32 KiB of both (measured on
 * a phone of the first, 2026-11-26).  So BAR0 is placed first and the second aperture is sized after it: the large one goes
 * where Android puts it, 0x40600000, in a root port window widened for it, and the radio's files are the first revision's.
 * boot-arg wifi_rev=10 or 20 has the files chosen so instead (0, or absent: by the aperture).
 */
#define SECOND_APERTURE_SMALL   0x8000u      /* the second revision's: as the SoC file's bar1 and window have it */
#define SECOND_APERTURE_WIDE    0x200000u    /* the first revision's */
#define SECOND_APERTURE_WIDE_AT 0x40600000u  /* ... where Android puts it: "BAR 2: assigned [mem 0x40600000-0x407fffff]" */
#define WINDOW_WIDE_LO          0x40400000u  /* the root port's memory window over BAR0 and the wide aperture, 1 MiB granularity */
#define WINDOW_WIDE_HI          0x40800000u
static uint32_t radio_rev_asked;              /* boot-arg wifi_rev: 10, 20, or 0 (by the aperture) */
static bool radio_first;                      /* the radio is of the first revision */
/* the first revision's files, as fw/ of the small image has them (fw-wifi/peach/): the board's wifi { } names the second's */
static struct {
	const char *firmware, *board_data, *phy_ucode, *aux_ucode, *trace_config;
	uint64_t firmware_fnv;
} first_files = { "amss.bin", "bdwlang.elf", "phy_ucode.elf", "aux_ucode.elf", "qdss_trace_config_v1.cfg", 0x489e61c9265a507aull };
/* the files of the revision the radio is of: the board's wifi { } (the second revision's) until step 8 has seen the aperture */
static struct {
	const char *firmware, *board_data, *regdb, *phy_ucode, *aux_ucode, *trace_config;
	uint64_t firmware_fnv;
} radio_files;

/* The files of the revision the radio is of. */
static void
radio_files_of(bool first)
{
	radio_first = first;
	if (first) {
		radio_files.firmware = first_files.firmware;
		radio_files.firmware_fnv = first_files.firmware_fnv;
		radio_files.board_data = first_files.board_data;
		radio_files.phy_ucode = first_files.phy_ucode;
		radio_files.aux_ucode = first_files.aux_ucode;
		radio_files.trace_config = first_files.trace_config;
	} else {
		radio_files.firmware = B->wifi.firmware;
		radio_files.firmware_fnv = B->wifi.firmware_fnv;
		radio_files.board_data = B->wifi.board_data;
		radio_files.phy_ucode = B->wifi.phy_ucode;
		radio_files.aux_ucode = B->wifi.aux_ucode;
		radio_files.trace_config = B->wifi.trace_config;
	}
	/* (the regulatory database is both revisions': the same file) */
	radio_files.regdb = B->wifi.regdb;
}
static struct block bar0 = { "the endpoint's BAR0", 0, BAR0_BYTES, 0, false };
static struct block bhi = { "the endpoint's BHI", 0, 0x2000, 0, false };
static struct block aoss = { "the always-on processor's mailbox", 0, 0x400, 0, false };
static struct block ipcc = { "the doorbells'", 0, 0x1000, 0, false };
static struct block rsc = { "RPMh's sequencer's", 0, 0x10000, 0, false };
static struct block smmu = { "the SMMU's", 0, 0x1000, 0, true };
static struct block smmu_contexts = { "the SMMU's contexts'", 0, 0x1000, 0, true };
static struct block smmu_context = { "the SMMU's, the radio's context", 0, 0x1000, 0, true };

static vm_offset_t tlmm_at;
#define DARWIN_TLMM tlmm_at
#include "tlmm.h"                    /* a pin's configuration: [1:0] pull, [5:2] function, [8:6] drive, [9] output; its level: bit 1 */
static struct block tlmm = { "the pins'", 0, TLMM_SIZE, 0, false };

/* The controller's own registers, as the vendor's host driver (pci-msm.c) and the loader write them: offsets of the
 * tree's "parf" region -- DesignWare's DBI at its start, Qualcomm's PARF beyond --, of "dm_core", "elbi", "iatu" and
 * "phy"; and of the CRM (crm-v2.c) and the state manager. */
#define PARF_DBI_WINDOW_LOW     0x350           /* disable_dbi_mirroring(): the DBI's and the iATU's windows in the DBI's view of themselves, off */
#define PARF_DBI_WINDOW_HIGH    0x354
#define PARF_ATU_WINDOW_LOW     0x634
#define PARF_ATU_WINDOW_HIGH    0x638
#define PARF_SLV_DBI_WINDOW_LOW 0x358
#define PARF_SLV_DBI_WINDOW_HIGH 0x35c
#define PARF_DBI_MIRROR         0x1a8           /* bit 31 */
#define PARF_LTSSM              0x1000
#define PARF_SYSCTRL            0x40            /* bit 0 */
#define PARF_FIRST_WORD         0x000           /* 0x365e, the vendor driver's */
#define PARF_PHY_CTRL           0x174           /* bit 4 */
#define PARF_CLKREQ             0x2c48          /* the tree's qcom,pcie-clkreq-offset: bits 0 and 3 */
#define PARF_PM_CTRL            0x1b0           /* bit 8 */
#define PARF_MSI_CLOCK          0x2c4           /* bit 8 */
#define PARF_MSI_CONFIG         0x22c
#define PHY_STATUS              0x414           /* the tree's qcom,phy-status-offset: bit 6 (qcom,phy-status-bit) set while the PHY is not ready */
#define PHY_READY               (1u << 6)
#define DM_IDENTITY             0x000           /* the vendor in the low 16 bits */
#define DM_COMMAND              0x004           /* PCI_COMMAND: bit 1, memory space */
#define DM_CLASS                0x008           /* the revision, then the class code: 06 04 00, a PCI-to-PCI bridge */
#define DM_HEADER               0x00c           /* ... the header type in bits 23:16: 1, a bridge */
#define DM_BUSES                0x018           /* the secondary bus in bits 15:8, the highest under it in bits 23:16 */
#define DM_MEMORY_WINDOW        0x020           /* the memory window's base in bits 15:4 and its limit in bits 31:20: megabytes */
#define DM_LINK_STATUS          0x080           /* bit 29: the link is up */
#define DM_VENDOR_0B40          0xb40           /* ... and four of the root port's own, as the vendor driver leaves them */
#define DM_VENDOR_00A0          0x0a0
#define DM_VENDOR_0714          0x714
#define DM_VENDOR_080C          0x80c
#define DM_DBI_WRITE_ENABLE     0x8bc           /* DesignWare: the core's own words are writable while bit 0 is set */
#define ELBI_LINK_STATUS        0x008           /* bit 10: the link is up */
#define IATU_STRIDE             0x200           /* an outbound window's words: its type, its switch, its base, its limit, its target */
#define IATU_TYPE               0x000
#define IATU_ENABLE             0x004           /* bit 31 */
#define IATU_BASE               0x008
#define IATU_LIMIT              0x010
#define IATU_TARGET             0x014
#define IATU_TYPE_MEMORY        0x000
#define IATU_TYPE_CONFIGURATION 0x004           /* the configuration of a bus's devices: the target says which (its bus in bits 31:24) */
#define EP_IDENTITY             0x000
#define EP_COMMAND              0x004           /* PCI_COMMAND: bit 1, memory space; bit 2, bus master */
#define EP_BAR0                 0x010           /* 64 bits with the word after it; likewise BAR1 at 0x18 */
#define EP_BAR0_UPPER           0x014
#define EP_BAR1                 0x018
#define EP_BAR1_UPPER           0x01c
#define BAR_MEMORY_64           0x4             /* a BAR's low bits: memory, 64 bits */
#define SECONDARY_BUS           1               /* the only bus under the root port (DM_BUSES): the endpoint's */
#define SM_SEQUENCE             0x000           /* the state manager's: its tables (the tree's qcom,pcie-sm-seq), word for word ... */
#define SM_BRANCH_OFFSET        0x1000          /* ... its branches' (qcom,pcie-sm-branch-offset) ... */
#define SM_DEBUG                0x1040          /* ... its debug words, the first two of qcom,pcie-sm-debug, cleared ... */
#define SM_START                0x1090          /* ... and its start (qcom,pcie-sm-start-offset): bit 0 */
#define CRM_HW_MAP              0x000           /* the CRM's: the hardware driver 0's map of the domain's power states to performance levels, a word a state */
#define CRM_HW_BUSY             0x370
#define CRM_HW_UPDATE           0x374
#define CRM_SW_ACTIVE           0x3b0           /* the software driver 0's vote: the performance level asked for (2: Gen1) */
#define CRM_SW_IRQ              0x3c0
#define CRM_SW_IRQ_CLEAR        0x3c4
#define CRM_COMMON_VERSION      0x4f00
#define CRM_COMMON_CONFIG       0x4f04
#define CRM_COMMON_ENABLE       0x4f0c
#define CRM_CURRENT_PERF        0x2824          /* the domain's performance level now, bits 2:0 */
#define CRM_VERSION             0x20000         /* what the loader required of the CRM before it voted in it */
#define CRM_CONFIG              0x80228225
#define CRM_RESOURCE_STRIDE     0x2c            /* a hardware driver's tables: two channels of five states each, 0x14 apart */
#define CRM_CHANNEL_STRIDE      0x14
#define CRM_STATES              5
#define CRM_PASSTHROUGH         0xb0            /* ... then the sixteen passthrough nodes' */
#define CRM_PASSTHROUGH_COUNT   16
#define CRM_GEN1                2               /* the performance level of the first generation, as the stock driver numbers them */

/* the clock controller's words (Linux drivers/clk/qcom/clk-branch.c, clk-rcg2.c, clk-gdsc.c) */
#define GDSC_COLLAPSE           (1u << 0)       /* a power domain's control word: set, the domain is collapsed */
#define GDSC_ON                 (1u << 16)      /* ... and its status word (four on): the domain is on */
#define RCG_ROOT_ENABLE         (1u << 1)       /* a source's command word: the root clock's gate */
#define RCG_UPDATE              (1u << 0)       /* ... the bit that takes a new configuration ... */
#define RCG_OFF                 (1u << 31)      /* ... and the bit that says the root clock is off */
#define BRANCH_OFF              (1u << 31)      /* a branch's own word, where it has one: set, the clock is off.  A branch the
                                                * stock driver says BRANCH_HALT_SKIP of (hardware-gated: the master AXI, the PIPE
                                                * clock) has none: its bit stays set, and is not waited for */

/* ---- the radio, as the board file says of it -------------------------------------------------------------------------------------- */

static unsigned pin_enable, pin_sw_ctrl, pin_sw_cx, pin_perst, pin_clkreq, pin_wake, pin_sol_host, pin_sol_dev;
static uint32_t pins_found[8][2];       /* each pin's configuration and level as they were found */
static uint32_t rail[8];                /* where RPMh has each of the radio's rails */
static unsigned rails_voted;            /* how many of them were asked for: they are withdrawn again from the last */

static void
pin_name(char *to, size_t size, unsigned pin, const char *what)
{
	snprintf(to, size, "gpio%u's %s", pin, what);
}

static uint32_t
pin_configuration(unsigned pin)
{
	char name[48];

	pin_name(name, sizeof(name), pin, "configuration");
	return get(&tlmm, name, GPIO_CFG(pin) - tlmm_at);
}

static uint32_t
pin_level(unsigned pin)
{
	char name[48];

	pin_name(name, sizeof(name), pin, "level");
	return get(&tlmm, name, GPIO_IO(pin) - tlmm_at);
}

static void
pin_configure(unsigned pin, uint32_t value)
{
	char name[48];

	pin_name(name, sizeof(name), pin, "configuration");
	put(&tlmm, name, GPIO_CFG(pin) - tlmm_at, value);
}

static void
pin_drive(unsigned pin, uint32_t value)
{
	char name[48];

	pin_name(name, sizeof(name), pin, "level");
	put(&tlmm, name, GPIO_IO(pin) - tlmm_at, value);
}

/* A pin to one of the SoC's functions, the rest of its configuration as it is (cnss_get_pinctrl()'s way for the sw-ctrl pins). */
static void
pin_function(unsigned pin, unsigned function)
{
	pin_configure(pin, (pin_configuration(pin) & ~0x3cu) | CFG_FUNCTION(function));
}

/* The pins this writes, in the order they are written */
static const unsigned *
pins_in_order(void)
{
	static unsigned order[8];

	order[0] = pin_sw_ctrl;
	order[1] = pin_sw_cx;
	order[2] = pin_sol_host;
	order[3] = pin_sol_dev;
	order[4] = pin_perst;
	order[5] = pin_clkreq;
	order[6] = pin_wake;
	order[7] = pin_enable;
	return order;
}

/* ---- RPMh: the radio's rails ----------------------------------------------------------------------- */

static vm_offset_t db;                  /* the command database, mapped */

static bool
rpmh(const uint32_t *address, const uint32_t *value, unsigned count, const char *what)
{
	const char *problem;

	say("pcie: %u: about to ask RPMh: %s\n", step, what);
	if (!leaving) {
		darwin_rpmh_lock();
	}
	problem = darwin_rpmh_send_rsc(rsc.base, B->rpmh.tcs_offset, address, value, count);
	if (!leaving) {
		darwin_rpmh_unlock();
	}
	if (problem) {
		say("pcie: %u: RPMh: %s\n", step, problem);
		return false;
	}
	return true;
}

/* ---- the always-on processor's mailbox: the kernel's own to it (drivers/soc/soc.c) --------------------------- */

static bool mailbox_open;              /* said once the kernel's mailbox to it is open (the audio DSP's start may have opened it) */

/* A message to the always-on processor (Linux's qmp_send()): darwin_soc_aop_send() opens the mailbox where it is not open,
 * sends one message under the lock every other sender takes, and waits for it to be taken. */
static bool
mailbox_send(const char *text)
{
	bool was_open = false;
	const char *problem;

	if (!mailbox_open) {
		problem = darwin_soc_aop_open(&was_open);
		if (problem != NULL) {
			say("pcie: %u: the mailbox to the always-on processor is not opened: %s\n", step, problem);
			return false;
		}
		say("pcie: %u: THE MAILBOX TO THE ALWAYS-ON PROCESSOR IS OPEN%s\n", step,
		    was_open ? " (opened already: the audio DSP's start, or a kernel before this one)" : "");
		mailbox_open = true;
	}
	problem = darwin_soc_aop_send(text, leaving);
	if (problem != NULL) {
		say("pcie: %u: the always-on processor's mailbox: %s\n", step, problem);
		return false;
	}
	return true;
}

/* ---- the radio's view of memory: a pool of ours behind the device's addresses, through a context of the SMMU's --------- */
/*
 * The boot chain sets nothing up for the radio's stream, and a stream nobody matches faults.  Before the device can be
 * given the address of anything, the stream needs a match register, a translation context and page tables: as
 * net/wifi.c makes them for the Wi-Fi DSP's and sound/sound.c for the audio DSP's (the formats and the order of
 * programming there; and what is found rather than known: the first match register that is not valid, and the lowest
 * context that no valid match register sends a stream through and that is not switched on).  The loader made the same
 * for this stream, on this phone.
 *
 * The pool: pcie { } dma says where it begins for the device -- 0x18000000 on this phone: between the device tree's
 * reserved regions of its IOMMU, as Android's own cnss driver lays its pool out -- and how much of it there is.  Its
 * first page is never handed out: the endpoint's interrupts land in it (step 10), in a word of ours that nobody reads.
 * The kernel's memory is mapped for the processor beside the allocation that holds it as memory without the cache, as
 * the SMMU shows it to the device: the two see the same bytes with no cache to keep in step (the loader's pool was so,
 * both sides non-cacheable).  The mapping is the kernel's "write-combining" one, which on this kernel is normal memory
 * that is not cached: what the kernel's memset() and memcpy() are written for.  Its mapping for devices (ml_io_map(),
 * which the first run of step 11 had: the phone panicked in bzero) is Device memory, where their ways are faults.
 *
 * A match register a kernel before this one left for the stream is taken over with its context (the stream is not
 * sent to fault meanwhile: the context it leads to is off, and is programmed anew here); and what is put back at the
 * end is the context alone -- on this phone the sound's writing the stream's registers back was an external abort
 * three runs running, and every boot programs them anew anyway.
 */
#define DMA_PTE                 (3ull | 1ull << 6 | 2ull << 8 | 1ull << 10 | 1ull << 11)   /* as net/wifi.c's: a page; for requests of either privilege; shared, accessed, not global */
#define PTE_ADDRESS             0x0000fffffffff000ull
#define DMA_BLOCK               0x200000u       /* what one page of the third level maps: 512 pages of 4K */
#define DMA_SINK                0x40u           /* in the pool's first page: where the endpoint's interrupts are written */
#define SMMU_SCTLR_ON           (1u << 0 | 1u << 1 | 1u << 2 | 1u << 5 | 1u << 8 | 1u << 12)
#define SMMU_SGFSYNR0           0x050           /* ... and of which address */
#define SID_ENTRIES             256             /* the root complex's table of bus/device/function to stream ID */
#define SID_ENTRY               0x01000100u     /* what the loader wrote for the endpoint's own (bus 1, device 0): ... */
#define PCI_CAPABILITIES        0x34            /* ... in the endpoint's configuration: where the list of its capabilities begins */
#define PCI_CAPABILITY_MSI      5
/* ... and the control, which is the upper half of the capability's first word (the lower half is its number and the next
 * one's place, which are not written): */
#define MSI_ON                  (1u << 16)      /* the capability's control: ... */
#define MSI_VECTORS_32          (0x5u << 20)    /* ... thirty-two vectors (the loader's: Android has as many) */
#define MSI_UNMASKED            (~0u & ~0x7u)   /* the per-vector mask: the first three alone let through */

static struct {
	uint32_t page, pages;           /* of the SMMU's registers: a page's size, and how many before the contexts' */
	uint32_t match, context;        /* the stream match register and the context taken for the radio */
	uint32_t old_smr, old_s2cr, old_sctlr;
	bool taken_over;                /* the match register (and its context) a kernel before this one left for the stream */
	vm_offset_t tables;             /* the root, the second level, and the third levels: a page each */
	uint32_t table_count;
	vm_offset_t held;               /* the kernel's allocation that holds the pool */
	vm_offset_t pool;               /* ... and the pool as the processor sees it: memory without the cache */
	uint64_t physical;              /* ... and where it is */
	bool on;
} space;
static uint32_t found_sid[2];      /* the table's entry for the endpoint, and the table's switch, as they were found */
static bool master;                /* bus mastering is on: the device may write into the pool */

/* The hash the root complex makes of a bus/device/function to find its entry: a CRC of the two bytes, polynomial 0x07. */
static uint8_t
bdf_hash(uint16_t bdf)
{
	uint8_t crc = 0, bytes[2] = { (uint8_t)(bdf >> 8), (uint8_t)bdf };

	for (unsigned b = 0; b < 2; b++) {
		crc ^= bytes[b];
		for (unsigned i = 0; i < 8; i++) {
			crc = (uint8_t)((crc & 0x80) ? (crc << 1) ^ 7 : crc << 1);
		}
	}
	return crc;
}

/* The endpoint's capability of PCI's number `id': where it is in the configuration space, or 0. */
static uint32_t
endpoint_capability(uint32_t id)
{
	uint32_t at = peek(&conf, PCI_CAPABILITIES) & 0xfcu;

	for (unsigned n = 0; at >= 0x40 && (at & 3) == 0 && n < 48; n++) {
		uint32_t header = peek(&conf, at);

		if ((header & 0xff) == id) {
			return at;
		}
		at = header >> 8 & 0xfcu;
	}
	return 0;
}

/* Which match register and which context are the radio's; nothing is written. */
static bool
space_find(void)
{
	bool used[256] = { false };
	uint32_t stream = B->smmu.wifi_stream[0], mask = B->smmu.wifi_stream[1];
	uint32_t scr0 = get(&smmu, "scr0", SMMU_SCR0), idr0 = get(&smmu, "idr0", SMMU_IDR0);
	uint32_t idr1 = get(&smmu, "idr1", SMMU_IDR1), matches = idr0 & 0xff, contexts = idr1 & 0xff;
	uint32_t covering = ~0u, left_context = ~0u;

	if (scr0 & 1u << 3) {
		say("pcie: %u: this SMMU numbers its streams with 16 bits, which nothing here is written for\n", step);
		return false;
	}
	space.page = idr1 >> 31 ? 0x10000 : 0x1000;
	space.pages = 2u << (idr1 >> 28 & 7);
	if (2 * space.pages * space.page != 0x100000) {
		say("pcie: %u: the SMMU says it has 2 x %u pages of %#x bytes, which is not the megabyte the device tree gives it: "
		    "its contexts are not looked for\n", step, space.pages, space.page);
		return false;
	}
	space.match = ~0u;
	space.taken_over = false;
	for (uint32_t n = 0; n < matches && SMMU_SMR(n) < 0xc00; n++) {
		uint32_t smr = peek(&smmu, SMMU_SMR(n)), s2cr = peek(&smmu, SMMU_S2CR(n));

		if (smr >> 31) {
			used[s2cr & 0xff] = true;
			if ((((smr & 0x7fff) ^ stream) & ~(smr >> 16 & 0x7fff) & 0x7fff) == 0 && covering == ~0u) {
				covering = n;
				space.old_smr = smr;
				space.old_s2cr = s2cr;
			}
		} else if (space.match == ~0u && covering == ~0u) {
			space.match = n;
			space.old_smr = smr;
			space.old_s2cr = s2cr;
		}
	}
	if (covering != ~0u) {
		/* (a kernel before this one left the stream's match register: taken with its context, as the Wi-Fi DSP's is) */
		space.match = covering;
		space.taken_over = true;
		if ((space.old_s2cr >> 16 & 3) == 0 && (space.old_s2cr & 0xff) < contexts) {
			left_context = space.old_s2cr & 0xff;
		}
	}
	for (space.context = 0; space.context < contexts && used[space.context]; space.context++) {
	}
	space.context = left_context != ~0u ? left_context : space.context;
	if (space.match == ~0u || space.context >= contexts) {
		say("pcie: %u: the SMMU has no match register or no context left\n", step);
		return false;
	}
	smmu_contexts.phys = smmu.phys + space.page;
	smmu_context.phys = smmu.phys + (space.pages + space.context) * space.page;
	smmu_context.base = 0;           /* (another context than the one an earlier look found: mapped where it is) */
	space.old_sctlr = get(&smmu_context, "sctlr", SMMU_CB_SCTLR);
	if (space.old_sctlr & 1) {
		say("pcie: %u: CONTEXT %u IS SWITCHED ON although no stream of anybody's is sent through it: it is left alone\n", step,
		    space.context);
		return false;
	}
	(void)mask;
	say("pcie: %u: the boot chain has set nothing up for stream %#x: match register %u (smr %#x, s2cr %#x)%s and context %u, "
	    "at %#x, are the radio's\n", step, stream, space.match, space.old_smr, space.old_s2cr,
	    space.taken_over ? ", left by a kernel before this one and taken over," : "", space.context, smmu_context.phys);
	return true;
}

/* What the SMMU has recorded of requests of the radio's that it could not serve. */
static void
space_faults(void)
{
	uint32_t status, global;

	if (!space.on) {
		return;
	}
	status = peek(&smmu_context, SMMU_CB_FSR);
	global = peek(&smmu, SMMU_SGFSR);
	if ((status & SMMU_FSR_ALL) == 0 && global == 0) {
		say("pcie: %u: the SMMU has refused the radio nothing (context %u: fsr %#x)\n", step, space.context, status);
		return;
	}
	say("pcie: %u: THE SMMU HAS REFUSED A REQUEST of the radio's: context %u: status %#x, address %#llx, syndrome %#x; the SMMU "
	    "as a whole: status %#x, address %#x, stream %#x\n", step, space.context, status,
	    (uint64_t)peek(&smmu_context, SMMU_CB_FAR + 4) << 32 | peek(&smmu_context, SMMU_CB_FAR), peek(&smmu_context, SMMU_CB_FSYNR0),
	    global, peek(&smmu, SMMU_SGFSYNR0), peek(&smmu, SMMU_SGFSYNR1));
}

static void space_off(void);

/* The pool, and the context with page tables that show the pool behind the device's addresses: on. */
static bool
space_on(void)
{
	uint64_t *root, *second, table_root, at = P->dma[0], physical = space.physical;
	uint32_t blocks = P->dma[1] / DMA_BLOCK, smr = SMMU_SMR(space.match), s2cr = SMMU_S2CR(space.match);
	uint32_t sees = 1u << 31 | (uint32_t)(B->smmu.wifi_stream[1] & 0x7fff) << 16 | (B->smmu.wifi_stream[0] & 0x7fff);

	space.table_count = 2 + blocks;
	if (space.tables == 0 &&
	    kmem_alloc(kernel_map, &space.tables, 4096ull * space.table_count, KMA_KOBJECT | KMA_ZERO | KMA_DATA,
	        VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		space.tables = 0;
		say("pcie: %u: no memory for the SMMU's %u pages of tables\n", step, space.table_count);
		return false;
	}
	root = (uint64_t *)space.tables;
	second = (uint64_t *)(space.tables + 4096);
	root[at >> 30 & 0x1ff] = kvtophys((vm_offset_t)second) | 3;
	for (uint32_t block = 0; block < blocks; block++) {
		uint64_t *third = (uint64_t *)(space.tables + 4096ull * (2 + block));

		second[(at >> 21 & 0x1ff) + block] = kvtophys((vm_offset_t)third) | 3;
		for (uint32_t page = 0; page < 512; page++) {
			third[(at >> 12 & 0x1ff) + page] = physical | DMA_PTE;
			physical += 4096;
		}
	}
	darwin_cache_flush((uintptr_t)space.tables, (uintptr_t)(space.tables + 4096ull * space.table_count));
	darwin_barrier();
	table_root = kvtophys(space.tables) | (uint64_t)space.context << 48;
	say("pcie: %u: THE SMMU IS ABOUT TO BE WRITTEN: context %u gets page tables of ours (root %#llx, %u pages) that show the "
	    "pool (%#llx, %#x bytes) behind the device's addresses from %#llx on, and match register %u sends stream %#x through "
	    "it\n", step, space.context, table_root & PTE_ADDRESS, space.table_count, space.physical, P->dma[1], at, space.match,
	    B->smmu.wifi_stream[0]);
	hold();
	put(&smmu_context, "sctlr", SMMU_CB_SCTLR, 0);
	put(&smmu_contexts, "cba2r", SMMU_CBA2R(space.context), SMMU_CBA2R_64_BIT);
	put(&smmu_contexts, "cbar", SMMU_CBAR(space.context), SMMU_CBAR_STAGE_1);
	put(&smmu_context, "tcr2", SMMU_CB_TCR2, SMMU_TCR2);
	put(&smmu_context, "tcr", SMMU_CB_TCR, SMMU_TCR_39_BITS);
	put(&smmu_context, "ttbr0, low", SMMU_CB_TTBR0, (uint32_t)table_root);
	put(&smmu_context, "ttbr0, high", SMMU_CB_TTBR0 + 4, (uint32_t)(table_root >> 32));
	put(&smmu_context, "ttbr1, low", SMMU_CB_TTBR1, 0);
	put(&smmu_context, "ttbr1, high", SMMU_CB_TTBR1 + 4, 0);
	put(&smmu_context, "mair0", SMMU_CB_MAIR0, SMMU_MAIR0);
	put(&smmu_context, "mair1", SMMU_CB_MAIR1, 0);
	put(&smmu_context, "fsr", SMMU_CB_FSR, SMMU_FSR_ALL);
	put(&smmu_context, "tlbiasid", SMMU_CB_TLBIASID, space.context);
	put(&smmu_context, "tlbsync", SMMU_CB_TLBSYNC, 1);
	if (!until(&smmu_context, "tlbstatus", SMMU_CB_TLBSTATUS, 1, 0, 1000)) {
		say("pcie: %u: the SMMU does not finish forgetting old translations\n", step);
		return false;
	}
	put(&smmu_context, "sctlr", SMMU_CB_SCTLR, SMMU_SCTLR_ON);
	space.on = true;
	put(&smmu, "s2cr", s2cr, space.context);
	put(&smmu, "smr", smr, sees);
	if (faulted || peek(&smmu, smr) != sees || (peek(&smmu, s2cr) & 0x300ff) != space.context ||
	    !(peek(&smmu_context, SMMU_CB_SCTLR) & 1) || peek(&smmu_context, SMMU_CB_TTBR0) != (uint32_t)table_root) {
		say("pcie: %u: THE SMMU DID NOT TAKE WHAT WAS WRITTEN: stream %#x is not going through context %u\n", step,
		    B->smmu.wifi_stream[0], space.context);
		space_off();
		return false;
	}
	say("pcie: %u: THE RADIO'S STREAM GOES THROUGH CONTEXT %u of the SMMU, with our page tables\n", step, space.context);
	return true;
}

/* The context off: what is put back of the SMMU's is this alone (see above). */
static void
space_off(void)
{
	if (!space.on) {
		return;
	}
	space_faults();
	say("pcie: the SMMU's context %u for the radio's stream is switched off; its match register is left as it is\n", space.context);
	put(&smmu_context, "sctlr", SMMU_CB_SCTLR, 0);
	space.on = false;
}

/* ---- what was found, to be put back ----------------------------------------------------------------- */

static uint32_t found_rscc, found_collapses, found_tcsr, found_window, found_bar0[2], found_bar1[2], size_bar0, size_bar1;
static bool crm_voted, crm_map_left;
static uint32_t crm_saved;
static bool windows_set;
/*
 * The clock controller's vote registers (the PIPE clock's, which is the branches' own, among them): each as step 1 found
 * it, and the bits this driver asked for in it.  They are given back as they were found: a bit that was set already when
 * the steps began is somebody's -- on this phone the PHY reference's own is, by the boot chain -- and is not taken away
 * from them when this driver's votes are withdrawn.  Likewise the sources' configuration words and the PIPE clock's source,
 * which the steps write: the clock controller is left as it was found, all of it.  (The phone's own log showed the first
 * runs out leaving 0x152000 at 0x20257f, where they had found 0x60257f.)
 */
static struct {
	uint32_t address, found, asked;
} vote_registers[19];                  /* the PIPE clock's vote register and the branches' (board.h: gcc_clocks[54]: eighteen) */
static unsigned vote_register_count;
static uint32_t found_source[4];       /* the sources' configuration words (board.h: gcc_sources[8]: four) */
static uint32_t found_pipe_source;

/* A vote register as step 1 read it: remembered for the put-back (the first read of each is the one) */
static void
vote_register_found(uint32_t address, uint32_t found)
{
	for (unsigned i = 0; i < vote_register_count; i++) {
		if (vote_registers[i].address == address) {
			return;
		}
	}
	if (vote_register_count < sizeof(vote_registers) / sizeof(vote_registers[0])) {
		vote_registers[vote_register_count].address = address;
		vote_registers[vote_register_count].found = found;
		vote_register_count++;
	}
}

/* A vote for a clock: the vote register's bit set as the register was read; the bit is remembered as this driver's */
static void
clock_vote(const char *name, uint32_t address, uint32_t vote)
{
	(void)change(&gcc, name, address, 0, vote);
	for (unsigned i = 0; i < vote_register_count; i++) {
		if (vote_registers[i].address == address) {
			vote_registers[i].asked |= vote;
		}
	}
}

/* ---- the steps -------------------------------------------------------------------------------------- */

static bool
step_survey(void)
{
	const struct cmd_db_header *header;

	announce("read the clock controller, the TCSR's register, the pins and RPMh's command database: nothing is written");
	/* the clock controller, as it is */
	found_rscc = get(&gcc, "RSCC's votes", P->gcc_rscc_vote[0]);
	for (unsigned i = 1; i <= 2; i++) {
		say("pcie: %u:   the %s clock's vote (bit %u): %s\n", step, i == 1 ? "RSCC's AHB" : "RSCC's crystal", P->gcc_rscc_vote[i],
		    found_rscc & bit(P->gcc_rscc_vote[i]) ? "on" : "off");
	}
	found_collapses = get(&gcc, "power domains' collapse votes", P->gcc_collapse_votes[0]);
	for (unsigned i = 0; i < 2; i++) {
		const char *whose = i == 0 ? "the controller's" : "the PHY's";

		(void)get(&gcc, i == 0 ? "the controller's power domain" : "the PHY's power domain", P->gcc_gdsc[i]);
		say("pcie: %u:   %s collapse vote (bit %u): %s\n", step, whose, P->gcc_collapse_votes[i + 1],
		    found_collapses & bit(P->gcc_collapse_votes[i + 1]) ? "set" : "clear");
	}
	for (unsigned i = 0; i < 2; i++) {
		(void)get(&gcc, i == 0 ? "the controller's power domain's status" : "the PHY's power domain's status", P->gcc_gdsc[i] + 4);
	}
	for (unsigned i = 0; i < P->gcc_source_count; i++) {
		(void)get(&gcc, i == 0 ? "the AUX clock's source's command" : "the PHY reference's source's command", P->gcc_sources[2 * i]);
		if (i < sizeof(found_source) / sizeof(found_source[0])) {
			found_source[i] = get(&gcc, i == 0 ? "the AUX clock's source's configuration" : "the PHY reference's source's configuration",
			    P->gcc_sources[2 * i] + 4);
		}
	}
	found_pipe_source = get(&gcc, "the PIPE clock's source", P->gcc_pipe_source);
	vote_register_found(P->gcc_pipe[0], get(&gcc, "the PIPE clock's vote", P->gcc_pipe[0]));
	if (P->gcc_pipe[2] != 0) {
		(void)get(&gcc, "the PIPE clock", P->gcc_pipe[2]);
	}
	for (unsigned i = 0; i < P->gcc_clock_count; i++) {
		char name[64];

		snprintf(name, sizeof(name), "branch %u's vote register", i + 1);
		vote_register_found(P->gcc_clocks[3 * i], get(&gcc, name, P->gcc_clocks[3 * i]));
		if (P->gcc_clocks[3 * i + 2] != 0) {
			snprintf(name, sizeof(name), "branch %u", i + 1);
			(void)get(&gcc, name, P->gcc_clocks[3 * i + 2]);
		}
	}
	(void)get(&gcc, "the controller's reset", P->gcc_resets[0]);
	if (P->gcc_reset_count > 1) {
		(void)get(&gcc, "the PHY's reset", P->gcc_resets[1]);
	}
	found_tcsr = get(&tcsr, "the reference clock's switch", 0);
	/* the pins, as they are */
	const unsigned *order = pins_in_order();

	for (unsigned i = 0; i < 8; i++) {
		pins_found[i][0] = pin_configuration(order[i]);
		pins_found[i][1] = pin_level(order[i]);
	}
	/* RPMh: the radio's rails by their names in the command database, each a regulator's and no other's */
	need(&rsc);
	(void)get(&rsc, "version", 0);
	header = (const struct cmd_db_header *)(uintptr_t)db;
	if (db == 0 || !darwin_cmd_db_valid(header)) {
		say("pcie: %u: the command database the SoC file names is not one\n", step);
		return false;
	}
	for (unsigned i = 0; i < B->wifi.rail_count; i++) {
		rail[i] = darwin_cmd_db_address(header, B->rpmh.cmd_db_size, B->wifi.rail[i]);
		say("pcie: %u: the rail %s, for RPMh, is at %#x\n", step, B->wifi.rail[i], rail[i]);
		if (rail[i] == 0 || (rail[i] & 0xf) || ((rail[i] >> 16) & 15) != CMD_DB_VRM) {
			say("pcie: %u: the rail %s is not a regulator's in the command database\n", step, B->wifi.rail[i]);
			return false;
		}
		for (unsigned j = 0; j < i; j++) {
			if (rail[j] == rail[i]) {
				say("pcie: %u: the rails %s and %s are one\n", step, B->wifi.rail[j], B->wifi.rail[i]);
				return false;
			}
		}
	}
	return !faulted;
}

static bool
step_clocks(void)
{
	uint32_t votes;

	announce("write the clock controller: the RSCC's two votes, the power domains on, the two sources, the reference clock, and the branches");
	/* the RSCC's two clocks, on as the stock kernel's own start leaves them */
	votes = bit(P->gcc_rscc_vote[1]) | bit(P->gcc_rscc_vote[2]);
	change(&gcc, "RSCC's votes", P->gcc_rscc_vote[0], 0, votes);
	/* the two power domains: their collapse votes cleared and not collapsed, then waited for */
	change(&gcc, "power domains' collapse votes", P->gcc_collapse_votes[0], bit(P->gcc_collapse_votes[1]) | bit(P->gcc_collapse_votes[2]), 0);
	for (unsigned i = 0; i < 2; i++) {
		(void)change(&gcc, i == 0 ? "the controller's power domain" : "the PHY's power domain", P->gcc_gdsc[i], GDSC_COLLAPSE, 0);
	}
	if (!until(&gcc, "the controller's power domain's status", P->gcc_gdsc[0] + 4, GDSC_ON, GDSC_ON, 200) ||
	    !until(&gcc, "the PHY's power domain's status", P->gcc_gdsc[1] + 4, GDSC_ON, GDSC_ON, 200)) {
		return false;
	}
	/* the two sources: the root clock's gate opened and waited for, the configuration written, and taken */
	for (unsigned i = 0; i < P->gcc_source_count; i++) {
		uint32_t command = P->gcc_sources[2 * i];
		const char *source = i == 0 ? "the AUX clock's source" : "the PHY reference's source";
		char name[64];

		snprintf(name, sizeof(name), "%s's command", source);
		(void)change(&gcc, name, command, 0, RCG_ROOT_ENABLE);
		if (!until(&gcc, name, command, RCG_OFF, 0, 200)) {
			return false;
		}
		snprintf(name, sizeof(name), "%s's configuration", source);
		put(&gcc, name, command + 4, P->gcc_sources[2 * i + 1]);
		snprintf(name, sizeof(name), "%s's command", source);
		(void)change(&gcc, name, command, 0, RCG_UPDATE);
		if (!until(&gcc, name, command, RCG_UPDATE, 0, 200)) {
			return false;
		}
	}
	/* the reference clock (TCSR_PCIE_0_CLKREF_EN: separate from the PIPE clock) */
	(void)change(&tcsr, "the reference clock's switch", 0, 0, 1);
	/* the branches: voted for, then each waited for where a register says of it */
	for (unsigned i = 0; i < P->gcc_clock_count; i++) {
		char name[64];

		snprintf(name, sizeof(name), "branch %u's vote register", i + 1);
		clock_vote(name, P->gcc_clocks[3 * i], bit(P->gcc_clocks[3 * i + 1]));
	}
	for (unsigned i = 0; i < P->gcc_clock_count; i++) {
		char name[64];

		if (P->gcc_clocks[3 * i + 2] == 0) {
			continue;
		}
		snprintf(name, sizeof(name), "branch %u", i + 1);
		if (!until(&gcc, name, P->gcc_clocks[3 * i + 2], BRANCH_OFF, 0, 300)) {
			return false;
		}
	}
	say("pcie: %u: the clock controller's power domains and clocks are on\n", step);
	return !faulted;
}

static bool
step_aop(void)
{
	announce("talk to the always-on processor: its mailbox, and the radio's PDC messages, before the radio is powered");
	/* (the first message opens the mailbox if the audio DSP's start has not: mailbox_send(), under the lock) */
	for (unsigned i = 0; i < B->wifi.pdc_count; i++) {
		say("pcie: %u: about to tell the always-on processor \"%s\"\n", step, B->wifi.pdc[i]);
		if (!mailbox_send(B->wifi.pdc[i])) {
			return false;
		}
		say("pcie: %u: the always-on processor has taken it\n", step);
	}
	say("pcie: %u: THE ALWAYS-ON PROCESSOR HAS TAKEN THE RADIO'S %u PDC MESSAGES; the radio can be powered\n", step, B->wifi.pdc_count);
	return true;
}

static bool
step_pins(void)
{
	announce("write the pins: the endpoint in reset, the radio's enable low, the sw-ctrl pins and the clock request to their functions, "
	    "the wake pin an input, the host's SOL pin a low output and the device's an input");
	/* the vendor's cnss_get_pinctrl(): the radio's sw-ctrl and the coexistence one (wcn_sw_ctrl, wcn_sw) */
	pin_function(pin_sw_ctrl, B->wifi.sw_ctrl_function);
	pin_function(pin_sw_cx, B->wifi.sw_ctrl_function);
	/* the host's SOL ("sleep out low") pin: an output that is low, 4 mA, pulled down; the device's: an input */
	pin_drive(pin_sol_host, pin_level(pin_sol_host) & ~2u);
	pin_configure(pin_sol_host, PULL_DOWN | CFG_FUNCTION(0) | CFG_DRIVE_MA(4) | CFG_OUTPUT);
	pin_configure(pin_sol_dev, pin_configuration(pin_sol_dev) & ~(0x3cu | CFG_OUTPUT | 7u << 6));
	/* the endpoint's reset: an output that is low (held until the PHY is up), pulled down, 2 mA */
	pin_drive(pin_perst, pin_level(pin_perst) & ~2u);
	pin_configure(pin_perst, PULL_DOWN | CFG_FUNCTION(0) | CFG_DRIVE_MA(2) | CFG_OUTPUT);
	/* the controller's clock request (pcie0_clk_req_n) and its wake pin, as the tree's pinctrl has them */
	pin_configure(pin_clkreq, PULL_UP | CFG_FUNCTION(B->wifi.clkreq_function) | CFG_DRIVE_MA(2));
	pin_configure(pin_wake, PULL_UP | CFG_FUNCTION(0) | CFG_DRIVE_MA(2));
	/* the reference clock, once more where the loader had it a second time */
	(void)change(&tcsr, "the reference clock's switch", 0, 0, 1);
	/* the radio's enable (wlan_en): an output that is low until the rails are on, pulled up, 16 mA */
	pin_drive(pin_enable, pin_level(pin_enable) & ~2u);
	pin_configure(pin_enable, PULL_UP | CFG_FUNCTION(0) | CFG_DRIVE_MA(16) | CFG_OUTPUT);
	hold();
	return !faulted;
}

static bool
step_rails(void)
{
	announce("ask RPMh for the radio's rails -- the voltage, the mode, then on --, and the enable pin high");
	/* "Native Linux power.c sets voltage then enables each regulator": the mode (7: the regulators' high-performance one,
	 * as the stock regulator driver numbers it on this SoC) between the two, as the loader wrote it */
	for (unsigned i = 0; i < B->wifi.rail_count; i++) {
		uint32_t address[3] = { rail[i], rail[i] + 8, rail[i] + 4 };
		uint32_t value[3] = { B->wifi.rail_mv[i], 7, 1 };
		char what[96];

		snprintf(what, sizeof(what), "the rail %s: %u mV, the mode 7, on", B->wifi.rail[i], B->wifi.rail_mv[i]);
		/* remembered even if RPMh does not answer: the request may have reached the resource */
		rails_voted = i + 1;
		if (!rpmh(address, value, 3, what)) {
			return false;
		}
	}
	sleep_ms(10);
	pin_drive(pin_enable, pin_level(pin_enable) | 2u);
	if (!leaving) {
		sleep_ms(100);               /* the loader's 100 ms between the radio's enable and its PHY */
	}
	say("pcie: %u: the radio's %u rails are on and its enable pin high\n", step, B->wifi.rail_count);
	return !faulted;
}

/* The CRM's version, its configuration and its switch: what the loader required before it wrote to it. */
static bool
crm_is_known(void)
{
	uint32_t version = get(&crm, "version", CRM_COMMON_VERSION);
	uint32_t configuration = get(&crm, "configuration", CRM_COMMON_CONFIG);
	uint32_t enable = get(&crm, "switch", CRM_COMMON_ENABLE);

	if (version != CRM_VERSION || configuration != CRM_CONFIG || !(enable & 1)) {
		say("pcie: %u: not the CRM this knows: wanted version %#x, configuration %#x and bit 0 of the switch\n", step, CRM_VERSION,
		    CRM_CONFIG);
		return false;
	}
	return true;
}

/*
 * The CRM's votes, as the loader made them (crm-v2.c's definitions): the software driver 0's vote for the first
 * generation, from an idle vote; and the hardware driver 0's map of the domain's power states to performance levels
 * ("D0 map_save": the two lowest states to level 2), from tables nobody has claimed -- or from exactly the map this
 * leaves, when a kernel before this one brought the controller up: the map is the one thing this cannot give back.
 */
static bool
crm_votes(void)
{
	static const uint32_t map[CRM_STATES] = { CRM_GEN1, CRM_GEN1, 0, 0, 0 };
	uint32_t level, busy, update, claimed = 0;
	bool ours = true;

	if (!crm_is_known()) {
		return false;
	}
	/* the software driver 0's vote: only an idle one, with no completion to consume, is claimed */
	crm_saved = get(&crm, "the software driver 0's vote", CRM_SW_ACTIVE);
	if (crm_saved != 0 || get(&crm, "the software driver 0's interrupts", CRM_SW_IRQ) != 0 ||
	    (get(&crm, "the performance level now", CRM_CURRENT_PERF) & 7) != 0) {
		say("pcie: %u: the CRM's software vote is not idle: another's, or one a kernel before this one could not give back\n", step);
		return false;
	}
	put(&crm, "the software driver 0's vote", CRM_SW_ACTIVE, CRM_GEN1);
	crm_voted = true;
	level = 0;
	for (uint32_t i = 0; i < 1000; i++) {
		level = peek(&crm, CRM_CURRENT_PERF) & 7;
		if (level >= CRM_GEN1 && level <= 5) {
			break;
		}
		sleep_us(10);
	}
	(void)get(&crm, "the performance level now", CRM_CURRENT_PERF);
	if (level < CRM_GEN1 || level > 5) {
		say("pcie: %u: THE CRM DOES NOT TAKE THE VOTE within 100 ms\n", step);
		return false;
	}
	/* the hardware driver 0's map: two drivers' tables (two channels of five states each) and the sixteen passthrough
	 * nodes', all of them read before any is written; none said one by one, there are two hundred */
	busy = get(&crm, "the hardware driver 0's busy word", CRM_HW_BUSY);
	update = get(&crm, "the hardware driver 0's update word", CRM_HW_UPDATE);
	for (unsigned driver = 0; driver < 2; driver++) {
		for (unsigned channel = 0; channel < 2; channel++) {
			for (unsigned state = 0; state < CRM_STATES; state++) {
				uint32_t word = peek(&crm, driver * CRM_RESOURCE_STRIDE + channel * CRM_CHANNEL_STRIDE + state * 4);

				claimed += word != 0;
				if (driver != 0 || channel != 0) {
					ours = ours && word == 0;
				} else {
					ours = ours && word == map[state];
				}
			}
		}
	}
	for (unsigned node = 0; node < CRM_PASSTHROUGH_COUNT; node++) {
		for (unsigned channel = 0; channel < 2; channel++) {
			for (unsigned state = 0; state < CRM_STATES; state++) {
				uint32_t word = peek(&crm, CRM_PASSTHROUGH + node * CRM_RESOURCE_STRIDE + channel * CRM_CHANNEL_STRIDE + state * 4);

				claimed += word != 0;
				ours = ours && word == 0;
			}
		}
	}
	if (faulted) {
		return false;
	}
	say("pcie: %u: the CRM's hardware tables: %u words claimed; the busy word %#x, the update word %#x\n", step, claimed, busy, update);
	ours = ours && (busy & 3) == 1;
	if (busy == 0 && update == 0 && claimed == 0) {
		/* "D0 map_save(Gen1): power states 0 and 1 to performance 2, the other states to 0; no bandwidth register written" */
		for (unsigned state = 0; state < CRM_STATES; state++) {
			char name[64];

			snprintf(name, sizeof(name), "the hardware driver 0's map, power state %u", state);
			put(&crm, name, CRM_HW_MAP + state * 4, map[state]);
		}
		put(&crm, "the hardware driver 0's update word", CRM_HW_UPDATE, 1);
		if (!until(&crm, "the hardware driver 0's busy word", CRM_HW_BUSY, 3, 1, 100)) {
			return false;
		}
		say("pcie: %u: the CRM's hardware map is written: the first generation for the domain's two lowest power states (it stays "
		    "until a cold reset)\n", step);
		crm_map_left = true;
	} else if (ours) {
		say("pcie: %u: the CRM's hardware map is already exactly this one's own, from a kernel before this one: left as it is\n", step);
		crm_map_left = true;
	} else {
		say("pcie: %u: THE CRM'S HARDWARE MAP IS ANOTHER'S: the PHY is not brought up on it; a cold reset of the phone is needed\n", step);
		return false;
	}
	return !faulted;
}

/* The PHY's words: the tree's qcom,phy-sequence, an offset and a value each, written one after the other as the loader
 * wrote them (and as Android's driver does).  Not said one by one, and not read back: whether the PHY's registers read
 * back has not been seen. */
static void
phy_words(void)
{
	announce("write the PHY's words: the tree's qcom,phy-sequence, an offset and a value each");
	need(&phy);
	if (phy.base == 0) {
		faulted = true;
		return;
	}
	brought = true;
	for (unsigned i = 0; i < P->phy_count; i++) {
		wr(phy.base + P->phy_sequence[2 * i], P->phy_sequence[2 * i + 1]);
	}
	snprintf(last_write, sizeof(last_write), "step %u wrote the PHY's %u words", step, P->phy_count);
	say("pcie: %u: the PHY's %u words are written\n", step, P->phy_count);
	sleep_ms(1);
}

static bool
step_phy(void)
{
	announce("write the PHY: the state manager's tables and its start, the CRM's votes, the resets pulsed, the controller's own words, "
	    "the PHY's words, the PIPE clock; and wait for the PHY");
	/* the endpoint stays in reset meanwhile: PERST a plain output, low, no pull (the loader's last word to it) */
	pin_configure(pin_perst, PULL_NONE | CFG_FUNCTION(0) | CFG_DRIVE_MA(2) | CFG_OUTPUT);
	sleep_ms(1);
	/* the state manager (qcom,drv-name "cesta"): its first two debug words cleared, its tables written word for word, and started */
	put(&sm, "first debug word", SM_DEBUG, 0);
	put(&sm, "second debug word", SM_DEBUG + 8, 0);
	for (unsigned i = 0; i < P->sm_count; i++) {
		char name[64];

		snprintf(name, sizeof(name), "sequence's word %u", i + 1);
		put(&sm, name, SM_SEQUENCE + 4 * i, P->sm_sequence[i]);
	}
	for (unsigned i = 0; i < P->sm_branch_count; i++) {
		char name[64];

		snprintf(name, sizeof(name), "branches' word %u", i + 1);
		put(&sm, name, SM_BRANCH_OFFSET + 4 * i, P->sm_branch_sequence[i]);
	}
	(void)change(&sm, "start", SM_START, 0, 1);
	if (faulted || !crm_votes()) {
		return false;
	}
	/* the branches, as they are now that the CRM votes: each on where a register says of it */
	for (unsigned i = 0; i < P->gcc_clock_count; i++) {
		char name[64];

		if (P->gcc_clocks[3 * i + 2] == 0) {
			continue;
		}
		snprintf(name, sizeof(name), "branch %u", i + 1);
		if (!until(&gcc, name, P->gcc_clocks[3 * i + 2], BRANCH_OFF, 0, 300)) {
			return false;
		}
	}
	/* the resets, as the tree's two reset-names have them ("pcie_0_core_reset", "pcie_0_phy_reset"): both asserted, the PHY's
	 * let go first */
	if (P->gcc_reset_count == 0) {
		say("pcie: %u: the SoC file names no reset of the controller's\n", step);
		return false;
	}
	for (unsigned i = 0; i < P->gcc_reset_count; i++) {
		(void)change(&gcc, i == 0 ? "the controller's reset" : "the PHY's reset", P->gcc_resets[i], 0, 1);
	}
	sleep_ms(1);
	for (unsigned i = P->gcc_reset_count; i-- > 0;) {
		(void)change(&gcc, i == 0 ? "the controller's reset" : "the PHY's reset", P->gcc_resets[i], 1, 0);
	}
	sleep_ms(1);
	/* the controller's own words, as the vendor's host driver writes them before the PHY's */
	put(&parf, "the link training's type", PARF_LTSSM, 4);
	(void)change(&parf, "system control", PARF_SYSCTRL, 1, 0);
	put(&parf, "first word", PARF_FIRST_WORD, 0x365e);
	(void)change(&parf, "PHY control", PARF_PHY_CTRL, 0, bit(4));
	/* the PHY's words, then its clock: the PIPE clock's source is the PHY (0, not the crystal: 2), and the branch on */
	phy_words();
	if (faulted) {
		return false;
	}
	(void)change(&gcc, "the PIPE clock's source", P->gcc_pipe_source, 3, 0);
	clock_vote("the PIPE clock's vote", P->gcc_pipe[0], bit(P->gcc_pipe[1]));
	if (P->gcc_pipe[2] != 0 && !until(&gcc, "the PIPE clock", P->gcc_pipe[2], BRANCH_OFF, 0, 300)) {
		return false;
	}
	/* the PHY's status (qcom,phy-status-offset): bit 6 clears when it is ready; the endpoint is still in reset */
	if (!until(&phy, "status", PHY_STATUS, PHY_READY, 0, 100)) {
		say("pcie: %u: THE PHY IS NOT READY: the endpoint stays in reset\n", step);
		return false;
	}
	say("pcie: %u: THE PHY IS READY; the endpoint is still in reset\n", step);
	return !faulted;
}

static bool
step_link(void)
{
	uint32_t identity, header, level, elbi_status, link_status;

	announce("write the root port: DBI mirroring off, its configuration; then the endpoint out of reset, and the link waited for");
	/* PHY probe left PERST asserted; never inspect endpoint config yet */
	if (pin_level(pin_perst) & 2u) {
		say("pcie: %u: the endpoint's reset is not asserted: refusing\n", step);
		return false;
	}
	/* the vendor's disable_dbi_mirroring(): the DBI's and the iATU's windows in the DBI's view of themselves, before the DBI is used */
	put(&parf, "the DBI's window, low", PARF_DBI_WINDOW_LOW, 0x40000000u);
	put(&parf, "the DBI's window, high", PARF_DBI_WINDOW_HIGH, 0);
	put(&parf, "the iATU's window, low", PARF_ATU_WINDOW_LOW, 0x40001000u);
	put(&parf, "the iATU's window, high", PARF_ATU_WINDOW_HIGH, 0);
	put(&parf, "the DBI's window in the peripherals' view, low", PARF_SLV_DBI_WINDOW_LOW, 0);
	put(&parf, "the DBI's window in the peripherals' view, high", PARF_SLV_DBI_WINDOW_HIGH, 0x80000000u);
	(void)change(&parf, "the DBI mirror", PARF_DBI_MIRROR, 0, bit(31));
	if (faulted) {
		return false;
	}
	identity = get(&dm, "identity", DM_IDENTITY);
	header = get(&dm, "header", DM_HEADER);
	if (faulted || (identity & 0xffff) != 0x17cb || ((header >> 16) & 0x7f) != 1) {
		say("pcie: %u: the root port does not say it is Qualcomm's and a bridge\n", step);
		return false;
	}
	/* the native Gen1 configuration: the root port's memory space on, bus mastering left off */
	found_window = get(&dm, "memory window", DM_MEMORY_WINDOW);
	put(&dm, "command", DM_COMMAND, 2);
	put(&dm, "buses", DM_BUSES, SECONDARY_BUS << 8 | SECONDARY_BUS << 16);
	(void)change(&dm, "DBI write enable", DM_DBI_WRITE_ENABLE, 0, 1);
	(void)change(&dm, "class", DM_CLASS, 0xffffff00u, 0x06040000u);
	(void)change(&dm, "DBI write enable", DM_DBI_WRITE_ENABLE, 1, 0);
	put(&dm, "a word of the vendor driver's (0xb40)", DM_VENDOR_0B40, 20);
	(void)change(&dm, "a word of the vendor driver's (0xa0)", DM_VENDOR_00A0, 0xf, 1);
	(void)change(&dm, "a word of the vendor driver's (0x80c)", DM_VENDOR_080C, 0x1f00, 0x100);
	(void)change(&dm, "a word of the vendor driver's (0x714)", DM_VENDOR_0714, 0, bit(5));
	(void)change(&parf, "the MSI clock", PARF_MSI_CLOCK, 0, bit(8));
	put(&parf, "the MSI configuration", PARF_MSI_CONFIG, 0);
	if (faulted) {
		return false;
	}
	say("pcie: %u: the root port is configured: bus mastering and interrupts off\n", step);
	hold();
	/* the reference clock (clock-controller@f204008 of the tree: TCSR_PCIE_0_CLKREF_EN, bit 0), separate from the PIPE clocks */
	(void)change(&tcsr, "the reference clock's switch", 0, 0, 1);
	level = get(&tcsr, "the reference clock's switch", 0);
	if (faulted || !(level & 1)) {
		return false;
	}
	/* the clock request on (qcom,pcie-clkreq-offset: bits 0 and 3); PERST high -- the radio is powered already: it stays high
	 * across the host's setup --; 10 ms; and the link training's control */
	(void)change(&parf, "the clock request", PARF_CLKREQ, 0, 9);
	pin_drive(pin_perst, pin_level(pin_perst) | 2u);
	if (!leaving) {
		sleep_ms(10);
	}
	if (faulted) {
		return false;
	}
	(void)change(&parf, "the power management control", PARF_PM_CTRL, 0, bit(8));
	hold();
	/* the link: ELBI's status (bit 10) and the root port's (bit 29), within a second */
	for (uint32_t i = 0; i < 1000; i++) {
		if ((peek(&elbi, ELBI_LINK_STATUS) & 0x400) && (peek(&dm, DM_LINK_STATUS) & bit(29))) {
			break;
		}
		if (leaving) {
			spin_us(1000);
		} else {
			sleep_us(1000);
		}
	}
	elbi_status = get(&elbi, "link status", ELBI_LINK_STATUS);
	link_status = get(&dm, "link status", DM_LINK_STATUS);
	if (faulted || !(elbi_status & 0x400) || !(link_status & bit(29))) {
		say("pcie: %u: THE LINK DOES NOT COME UP (the link training's state %u): the endpoint is put back in reset\n", step,
		    (elbi_status >> 12) & 0x3f);
		pin_drive(pin_perst, pin_level(pin_perst) & ~2u);
		return false;
	}
	say("pcie: %u: THE LINK IS UP (the link training's state %u)\n", step, (elbi_status >> 12) & 0x3f);
	/* the outbound window for the configuration of bus 1's devices (region 0, the tree's "conf"), and the endpoint's identity */
	put(&iatu, "window 1's switch", 0 * IATU_STRIDE + IATU_ENABLE, 0);
	put(&iatu, "window 1's type", 0 * IATU_STRIDE + IATU_TYPE, IATU_TYPE_CONFIGURATION);
	put(&iatu, "window 1's base, low", 0 * IATU_STRIDE + IATU_BASE, P->conf);
	put(&iatu, "window 1's base, high", 0 * IATU_STRIDE + IATU_BASE + 4, 0);
	put(&iatu, "window 1's limit, low", 0 * IATU_STRIDE + IATU_LIMIT, P->conf + 0xfff);
	put(&iatu, "window 1's target, low", 0 * IATU_STRIDE + IATU_TARGET, SECONDARY_BUS << 24);
	put(&iatu, "window 1's target, high", 0 * IATU_STRIDE + IATU_TARGET + 4, 0);
	(void)change(&iatu, "window 1's switch", 0 * IATU_STRIDE + IATU_ENABLE, 0, bit(31));
	windows_set = true;
	if (faulted) {
		return false;
	}
	identity = get(&conf, "identity", EP_IDENTITY);
	header = get(&conf, "command", EP_COMMAND);
	if (faulted || identity != B->wifi.endpoint) {
		say("pcie: %u: the endpoint is %#x, not the radio (%#x)\n", step, identity, B->wifi.endpoint);
		return false;
	}
	if (header & 4) {
		say("pcie: %u: the endpoint is a bus master already: not what a reset device is\n", step);
		return false;
	}
	say("pcie: %u: THE ENDPOINT IS THE RADIO (%#x), its memory not decoded yet\n", step, B->wifi.endpoint);
	return true;
}

/* One of the endpoint's BARs: its size read with its decode off (all ones written, then what was there), which must be a
 * power of two; 0 where it is none, or is not a 64-bit memory BAR.  (The second aperture is sized after BAR0 is placed:
 * radio_files_of() above says why.) */
static uint64_t
bar_size(const char *which, uint32_t at, uint32_t *found)
{
	uint32_t low = get(&conf, which, at), high = get(&conf, which, at + 4), mask_low, mask_high;
	uint64_t size;

	if ((low & 0xf) != BAR_MEMORY_64 || (peek(&conf, EP_COMMAND) & 7) != 0) {
		say("pcie: %u: %s is not a 64-bit memory BAR, or the endpoint's decode is on\n", step, which);
		return 0;
	}
	found[0] = low;
	found[1] = high;
	put(&conf, which, at, ~0u);
	put(&conf, which, at + 4, ~0u);
	mask_low = peek(&conf, at);
	mask_high = peek(&conf, at + 4);
	put(&conf, which, at + 4, high);
	put(&conf, which, at, low);
	size = ~(uint64_t)((uint64_t)mask_high << 32 | (mask_low & ~0xfu)) + 1;
	say("pcie: %u: %s is %#llx bytes (mask %#x:%#x)\n", step, which, (unsigned long long)size, mask_high, mask_low);
	if (size == 0 || (size & (size - 1)) != 0 || size > 0x1000000) {
		say("pcie: %u: %s is no size a BAR has\n", step, which);
		return 0;
	}
	return size;
}

/* ... and its base written: the size's multiple, within the end of the window it goes in. */
static bool
bar_place(const char *which, uint32_t at, uint32_t base, uint64_t size, uint32_t window_end)
{
	if ((base & (size - 1)) || (uint64_t)base + size > window_end) {
		say("pcie: %u: %s does not fit where the SoC file puts it (%#x)\n", step, which, base);
		return false;
	}
	if (at == EP_BAR0) {
		size_bar0 = (uint32_t)size;
	} else {
		size_bar1 = (uint32_t)size;
	}
	put(&conf, which, at + 4, 0);
	put(&conf, which, at, base | BAR_MEMORY_64);
	return peek(&conf, at) == (base | BAR_MEMORY_64) && peek(&conf, at + 4) == 0;
}

static bool
step_windows(void)
{
	uint32_t identity, header, length, offset, state, bar1 = P->bar1;
	uint32_t window[2] = { P->window[0], P->window[1] };
	uint64_t size;
	bool wide;

	announce("write the endpoint's BARs, the root port's memory window and the second outbound window; and read the endpoint's MHI registers");
	/* the endpoint's memory not decoded while its BARs are written */
	put(&conf, "command", EP_COMMAND, 0);
	/* BAR0 first; the second aperture is sized only now (the first revision's says 32 KiB until BAR0 is placed: above) */
	if ((size = bar_size("BAR0", EP_BAR0, found_bar0)) == 0 || !bar_place("BAR0", EP_BAR0, P->bar0, size, P->window[1]) ||
	    (size = bar_size("BAR1", EP_BAR1, found_bar1)) == 0) {
		return false;
	}
	wide = size == SECOND_APERTURE_WIDE;
	if (wide) {
		/* the first revision: at 0x40600000, where Android puts it, in a root port window widened to hold BAR0 and it */
		bar1 = SECOND_APERTURE_WIDE_AT;
		window[0] = WINDOW_WIDE_LO;
		window[1] = WINDOW_WIDE_HI;
	}
	if (!bar_place("BAR1", EP_BAR1, bar1, size, window[1])) {
		return false;
	}
	if ((uint64_t)P->bar0 + size_bar0 > bar1 && (uint64_t)bar1 + size_bar1 > P->bar0) {
		say("pcie: %u: BAR0 (%#x, %#x bytes) and BAR1 (%#x, %#x bytes) are one over the other\n", step, P->bar0, size_bar0, bar1,
		    size_bar1);
		return false;
	}
	/* which revision the radio is of, and its files by it */
	if (radio_rev_asked == 10 || radio_rev_asked == 20) {
		radio_files_of(radio_rev_asked == 10);
		say("pcie: %u: the radio's files are the %s revision's, as wifi_rev=%u says (the second aperture is %#x bytes)%s\n", step,
		    radio_rev_asked == 10 ? "first" : "second", radio_rev_asked, size_bar1,
		    (radio_rev_asked == 10) != wide ? ": NOT what its second aperture says" : "");
	} else {
		radio_files_of(wide);
		say("pcie: %u: THE RADIO IS OF THE WCN7850'S %s REVISION: its second aperture is %#x bytes%s\n", step, wide ? "FIRST" : "SECOND",
		    size_bar1, wide ? ", at 0x40600000 in the window 0x40400000 to 0x407fffff" : "");
	}
	/* PCI bridge memory base/limit, 1 MiB granularity (the SoC file's window: the wide one on the first revision) */
	/* the value: the window's end in bits 31:20 and its beginning in bits 15:4 (0x40504030 for 0x40300000 to 0x405fffff: the
	 * loader's, and what the phone's own driver leaves there; 0x40704040 for 0x40400000 to 0x407fffff) */
	const uint32_t bridge_window = ((window[1] - 1) & 0xfff00000u) | ((window[0] >> 16) & 0xfff0u);

	put(&dm, "memory window", DM_MEMORY_WINDOW, bridge_window);
	/* the outbound window for that memory (region 1): the same addresses on both sides */
	put(&iatu, "window 2's switch", 1 * IATU_STRIDE + IATU_ENABLE, 0);
	put(&iatu, "window 2's type", 1 * IATU_STRIDE + IATU_TYPE, IATU_TYPE_MEMORY);
	put(&iatu, "window 2's base, low", 1 * IATU_STRIDE + IATU_BASE, window[0]);
	put(&iatu, "window 2's base, high", 1 * IATU_STRIDE + IATU_BASE + 4, 0);
	put(&iatu, "window 2's limit, low", 1 * IATU_STRIDE + IATU_LIMIT, window[1] - 1);
	put(&iatu, "window 2's target, low", 1 * IATU_STRIDE + IATU_TARGET, window[0]);
	put(&iatu, "window 2's target, high", 1 * IATU_STRIDE + IATU_TARGET + 4, 0);
	(void)change(&iatu, "window 2's switch", 1 * IATU_STRIDE + IATU_ENABLE, 0, bit(31));
	if (faulted) {
		return false;
	}
	sleep_ms(1);
	header = get(&iatu, "window 2's switch", 1 * IATU_STRIDE + IATU_ENABLE);
	identity = get(&dm, "memory window", DM_MEMORY_WINDOW);
	if (faulted || !(header & bit(31)) || identity != bridge_window) {
		return false;
	}
	/* the endpoint's memory decoded: the processor's access only, bus mastering off */
	put(&conf, "command", EP_COMMAND, 2);
	put(&dm, "command", DM_COMMAND, 2);
	header = get(&conf, "command", EP_COMMAND);
	identity = get(&dm, "command", DM_COMMAND);
	if (faulted || (header & 7) != 2 || (identity & 7) != 2) {
		return false;
	}
	say("pcie: %u: the BAR windows are on: the processor's access only, bus mastering off\n", step);
	hold();
	/* the MHI registers (board/mhi_host.h), through BAR0: MHIREGLEN, the offsets, the state */
	bar0.phys = P->bar0;
	length = get(&bar0, "MHIREGLEN", 0x000);
	if (faulted || length < 0xa8 || length > 0x200000) {
		say("pcie: %u: MHIREGLEN is not a length this knows\n", step);
		return false;
	}
	(void)get(&bar0, "MHICFG", MHI_REG_MHICFG);
	(void)get(&bar0, "CHDBOFF", MHI_REG_CHDBOFF);
	(void)get(&bar0, "ERDBOFF", MHI_REG_ERDBOFF);
	offset = get(&bar0, "BHIOFF", MHI_REG_BHIOFF);
	(void)get(&bar0, "BHIEOFF", MHI_REG_BHIEOFF);
	(void)get(&bar0, "MHICTRL", MHI_REG_MHICTRL);
	state = get(&bar0, "MHISTATUS", MHI_REG_MHISTATUS);
	if (faulted || offset < 0x80 || offset > 0x1fff00 || (offset & 3)) {
		say("pcie: %u: BHI is not where this looks for it (%#x)\n", step, offset);
		return false;
	}
	bhi.phys = P->bar0 + offset;
	(void)get(&bhi, "BHI, its first word", 0);
	(void)get(&bhi, "BHI, its second word", 4);
	(void)get(&bhi, "BHI EXECENV", MHI_BHI_EXECENV);
	(void)get(&bhi, "BHI STATUS", MHI_BHI_STATUS);
	(void)get(&bhi, "BHI ERRCODE", MHI_BHI_ERRCODE);
	if (faulted) {
		return false;
	}
	say("pcie: %u: THE RADIO IS ON ITS LINK: endpoint %#x, BAR0 at %#x, MHI's state %#x and execution environment %u (a device in "
	    "reset says PBL, 0); nothing more is asked of it here\n", step, B->wifi.endpoint, P->bar0, state >> 8 & 0xff,
	    peek(&bhi, MHI_BHI_EXECENV));
	return true;
}

/*
 * The radio's pool, taken once: contiguous, whole, zeroed; the kernel keeps it allocated, and the processor reaches it
 * without the cache.  It is the kernel's I/O range that it is taken from, not its private data range: that one is 253 MB, the
 * code-signature blobs of whatever is executed live in it too, and this pool is 128 MB of it as the OnePlus 13's SoC file
 * has it -- taken there, a Darwin 27 session had no address left for a blob, and its launchd stopped the system on
 * "unexpected exec of non-platform binary" three seconds after the pool's (2026-11-26).
 *
 * Taken as the thread starts, not where step 9 wants it.  On the OnePlus 13 (2026-11-25), with Darwin 27's 4 GB image as the
 * root (md0), the kernel's own memory is the 3.7 GB above the image, in one piece.  Fifteen seconds after the thread's start,
 * when step 9 came, 145100 of its 238058 pages were neither free nor wired and the longest run of free pages was 108 pages (of
 * 16 KB): the 128 MB were not to be had, and seven sessions of nine lost their radio so.  With the small image alone for the
 * root the same kernel never did.  If it is not to be had even as the thread starts, step 9 says so again, and the steps
 * after it are not attempted; if they end before the ninth, what was taken is given back (pool_released()).
 */
static bool
pool_taken(const char *when)
{
	if (space.held != 0) {
		return true;
	}
	if (kmem_alloc_contig(kernel_map, &space.held, P->dma[1], 0, 0, 0, KMA_KOBJECT | KMA_ZERO | KMA_IO,
	    VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		space.held = 0;
		say("pcie: no %#x bytes in one piece for the radio's pool, %s\n", P->dma[1], when);
		return false;
	}
	/* (the allocation was zeroed through the kernel's cached mapping of it: none of those lines is left in a cache, so that
	 * nothing of the kernel's own is ever written over what the processor puts there through the other mapping) */
	darwin_cache_flush((uintptr_t)space.held, (uintptr_t)space.held + P->dma[1]);
	space.physical = kvtophys(space.held);
	/* (unmappable: io_map() makes its other mappings permanent, and pool_released() takes this one back when the steps end
	 * before the ninth -- on the first phone of the first revision, 2026-11-27, step 8 failed and the kernel panicked in
	 * giving the pool back: "vm_map_delete(...): Attempting to remove permanent VM map entry") */
	space.pool = ml_io_map_unmappable((vm_offset_t)space.physical, P->dma[1], VM_WIMG_WCOMB);
	if (space.pool == 0) {
		say("pcie: the pool at %#llx cannot be mapped without the cache, %s\n", space.physical, when);
		return false;
	}
	say("pcie: the pool, %s: %#x bytes at %#llx for the device at %#llx on; the processor's view of it, not cached, at %#llx\n",
	    when, P->dma[1], space.physical, (uint64_t)P->dma[0], (uint64_t)space.pool);
	return true;
}

/* The pool given back: the steps ended before the ninth, and nothing was ever shown it. */
static void
pool_released(void)
{
	ml_io_unmap(space.pool, P->dma[1]);
	kmem_free(kernel_map, space.held, P->dma[1]);
	space.pool = space.held = space.physical = 0;
	say("pcie: the pool given back: the radio never came to it\n");
}

static bool
step_space(void)
{
	announce("map the radio's memory: a pool of the kernel's own, behind a context of the SMMU's for the radio's stream");
	if (B->smmu.apps == 0 || B->smmu.wifi_stream[0] == 0 || B->smmu.wifi_stream[0] > 0x7fff || B->smmu.wifi_stream[1] > 0x7fff) {
		say("pcie: %u: the SoC file does not say where the SMMU is, or which stream the radio's is (smmu { } apps, "
		    "wifi-stream)\n", step);
		return false;
	}
	smmu.phys = B->smmu.apps;
	if (!space_find()) {
		return false;
	}
	hold();
	if (!pool_taken("at step 9: not as the thread started")) {
		return false;
	}
	if (P->dma[1] % DMA_BLOCK != 0 || (P->dma[0] & (DMA_BLOCK - 1)) != 0 || (space.physical & 0xfff) != 0) {
		say("pcie: %u: the pool's place for the device, its size and the memory's own are not as the page tables take them\n",
		    step);
		return false;
	}
	/* what the device will read where it is not shown anything: the first word of the first page, written and read back */
	*(volatile uint32_t *)(space.pool + DMA_SINK) = 0xdeadbeefu;
	darwin_barrier();
	if (*(volatile uint32_t *)(space.pool + DMA_SINK) != 0xdeadbeefu) {
		say("pcie: %u: the pool does not read back what was written to it\n", step);
		return false;
	}
	if (!space_on()) {
		return false;
	}
	return !faulted;
}

static bool
step_master(void)
{
	uint32_t entry = P->sid[0] + 4 * bdf_hash(SECONDARY_BUS << 8), msi, cap, control;

	announce("the root complex's table of bus/device/function to stream ID, the endpoint's interrupts into the pool, and bus "
	    "mastering on");
	if (!space.on || space.pool == 0) {
		say("pcie: %u: nothing of the radio's memory is mapped yet\n", step);
		return false;
	}
	if (P->sid[0] == 0 || P->sid[1] == 0 || P->sid[0] + 4 * SID_ENTRIES > parf.size) {
		say("pcie: %u: the SoC file does not say where the root complex's SID table and its switch are (pcie { } sid)\n", step);
		return false;
	}
	/* both ends decode memory, neither is a bus master: as step 8 left them */
	if ((peek(&conf, EP_COMMAND) & 7) != 2 || (peek(&dm, DM_COMMAND) & 7) != 2) {
		say("pcie: %u: the endpoint and the root port are not as step 8 leaves them\n", step);
		return false;
	}
	if (peek(&smmu_context, SMMU_CB_FSR) & SMMU_FSR_ALL) {
		say("pcie: %u: the SMMU has refused the radio something already\n", step);
		return false;
	}
	/* The table: the vendor driver's msm_pcie_config_sid(), written while neither end is a bus master.  The hash is the
	 * root complex's own of the endpoint's bus/device/function. */
	found_sid[0] = get(&parf, "the SID table's entry for the endpoint", entry);
	found_sid[1] = get(&parf, "the SID table's switch", P->sid[1]);
	if (bdf_hash(SECONDARY_BUS << 8) == 0) {
		say("pcie: %u: the endpoint's hash is 0, where the loader would not go on\n", step);
		return false;
	}
	if (found_sid[1] & 1) {
		/* (a cold root complex: bypass on and the table uninitialised, so none of its entries routes anything: the
		 * whole table is made zero and the one entry written, as the vendor driver does) */
		for (unsigned i = 0; i < SID_ENTRIES; i++) {
			wr(parf.base + P->sid[0] + 4 * i, 0);
		}
		wr(parf.base + entry, SID_ENTRY);
		snprintf(last_write, sizeof(last_write), "step %u wrote %#x to the SID table's entry %u at %#x", step, SID_ENTRY,
		    bdf_hash(SECONDARY_BUS << 8), P->parf + entry);
		for (unsigned i = 0; i < SID_ENTRIES; i++) {
			if (rd(parf.base + P->sid[0] + 4 * i) != (i == bdf_hash(SECONDARY_BUS << 8) ? SID_ENTRY : 0)) {
				say("pcie: %u: THE SID TABLE DOES NOT KEEP WHAT WAS WRITTEN (entry %u)\n", step, i);
				return false;
			}
		}
	} else if ((found_sid[0] & 0xffffff00) != SID_ENTRY) {
		/* (translation on already: every entry kept, the endpoint's among them) */
		say("pcie: %u: the SID table's entry for the endpoint is %#x, not the radio's %#x: it is somebody's\n", step, found_sid[0],
		    SID_ENTRY);
		return false;
	}
	put(&parf, "the SID table's switch", P->sid[1], found_sid[1] & ~1u);
	if (faulted || (peek(&parf, entry) & 0xffffff00) != SID_ENTRY || (peek(&parf, P->sid[1]) & 1) != 0) {
		say("pcie: %u: the SID table's switch or its entry did not take\n", step);
		return false;
	}
	say("pcie: %u: the root complex sends the endpoint's traffic out as stream %#x\n", step, B->smmu.wifi_stream[0]);
	/* The endpoint's interrupts: Android's own configuration has the 32-bit MSI capability, with a mask a vector;
	 * thirty-two vectors, all into one word of the pool's first page that nobody reads -- the loader's way, which keeps
	 * the device's writes out of the GIC and out of the firmware's interrupts (the MHI host polls). */
	msi = endpoint_capability(PCI_CAPABILITY_MSI);
	if (msi == 0) {
		say("pcie: %u: the endpoint has no MSI capability\n", step);
		return false;
	}
	cap = get(&conf, "the endpoint's MSI capability", msi);
	control = cap >> 16;
	if ((cap & 0xff) != PCI_CAPABILITY_MSI || (control & 0x80) || !(control & 0x100) || (control & MSI_ON) ||
	    (control >> 1 & 7) < 5) {
		say("pcie: %u: the endpoint's MSI is not as the loader's was: a 32-bit address, a mask a vector, off now, thirty-two "
		    "vectors possible\n", step);
		return false;
	}
	put(&conf, "the MSI mask: every vector", msi + 0xc, ~0u);
	put(&conf, "the MSI address", msi + 4, (uint32_t)(P->dma[0] + DMA_SINK));
	put(&conf, "the MSI data", msi + 8, 0);
	put(&conf, "the MSI mask: the first three alone let through", msi + 0xc, MSI_UNMASKED);
	put(&conf, "the MSI control", msi, (cap & ~(0x71u << 16)) | MSI_VECTORS_32 | MSI_ON);
	if (faulted) {
		return false;
	}
	say("pcie: %u: the endpoint's interrupts go to %#llx in the pool, its word now %#x\n", step, (uint64_t)(P->dma[0] + DMA_SINK),
	    *(volatile uint32_t *)(space.pool + DMA_SINK));
	hold();
	/* Both PCI command registers: memory and master, no I/O decode -- the root port's, then the endpoint's */
	put(&dm, "command", DM_COMMAND, 6);
	put(&conf, "command", EP_COMMAND, 6);
	if (faulted || (peek(&conf, EP_COMMAND) & 7) != 6 || (peek(&dm, DM_COMMAND) & 7) != 6) {
		say("pcie: %u: bus mastering did not come on at both ends\n", step);
		return false;
	}
	master = true;
	hold();
	space_faults();
	say("pcie: %u: BUS MASTERING IS ON: the device may write into the pool (nothing has been asked of it)\n", step);
	return !faulted;
}

/* ---- the firmware, over MHI (net/mhi_host.c) ---------------------------------------------------------------------------- */
/*
 * The WCN7850 over MHI, as Android's own host has it (cnss2's configuration for "peach") and as the old tree's loader
 * brought it up on this phone: QRTR on two channels -- 20 ours to the device, 21 the device's to us -- whose transfers
 * complete on one event ring of 256 elements; the control ring of 32 elements; and two more event rings of the
 * configuration, which the device's own "satellite" runs (their contexts are left zero, and nothing of ours is rung or
 * looked for there).  The host's memory is the pool's (step 9): its first page takes the interrupts (step 10); what the
 * host allocates -- contexts, rings, buffers, the image -- comes after, within 16 MiB; the rest of the pool is the crash
 * dump's, which the device is told of before anything is loaded of it (a firmware that dies writes its dump there, where
 * nothing of ours lies).
 */
#define MHI_CHANNELS             72              /* of the device's channel context array */
#define MHI_TIMEOUT_MS           2500
#define MHI_BUFFER_BYTES         0x8000u         /* of an element's buffer */
#define MHI_ELEMENTS             64              /* of a channel's transfer ring */
#define MHI_BOOT_BYTES           0x80000u        /* the image's first piece: what BHI loads (the secondary boot loader), and BHIe's pieces' size */
#define MHI_HOST_BYTES           0x1000000u      /* of the pool: the host's own, its first page's end onwards */
#define MHI_DUMP_BYTES           0x780000u       /* the crash dump's, after them: in pieces of the boot loader's size */
#define MHI_DUMP_PIECES          (MHI_DUMP_BYTES / MHI_BOOT_BYTES)
#define MHI_OUTBOUND             20              /* QRTR: ours to the device */
#define MHI_INBOUND              21              /* QRTR: the device's to us */
#define MHI_IN_AMSS              (1u << 2)       /* a channel's environments: the image's mission (EE AMSS is 2) */
#define MHI_WLAN_SERVICE         0x45            /* QRTR's service of the WLAN firmware: ath12k's QMI goes to it */
#define MHI_LISTEN_MS            3000            /* step 12: how long the firmware's answer is listened for */
#define DARWIN_QRTR_MAX          8192            /* the most a QRTR datagram holds, either way */
#define MHI_ASK_MS               5000            /* step 13: how long the firmware's answer to a question is waited for */
#define MHI_CAPABILITIES_MESSAGE 0x24            /* ... the Wi-Fi firmware's service asked what it and the chip are (its message "cap": ath12k's QMI_WLANFW_CAP_REQ of this firmware's numbering, where 0x25 is the board data's download) */
/*
 * The vendor's own in the window (its "misc.h"): a list of capabilities, each a word -- its number in bits 31:24, the
 * next one's place in bits 23:12 -- beginning where the word at 0x24 says; in it the link's bandwidth scaling (3), which
 * this host leaves disabled (the link is not retrained: a request of the device's is answered "no", net/mhi_host.c),
 * and the device's way of notifying the host (6), which is taken with its doorbell 124.  Walked as the old tree's loader
 * walked it: bounded, and nothing written until the whole list has been read.
 */
#define MHI_CAPABILITIES         0x24
#define MHI_MOST_CAPABILITIES    32
#define MHI_CAPABILITY_SCALING   3
#define MHI_CAPABILITY_NOTIFY    6
#define MHI_NOTIFY_ENABLED       0x8000007cu    /* capability 6's configuration: on, doorbell 124 */
#define MHI_BHIE_DUMP            0x284           /* where the window has BHIe's reception of the crash dump: what this was seen with */

extern const uint8_t *darwin_image_file(const char *dir, const char *name, uint64_t *size, int *disk_out);   /* board/image.c: a file of the small image, in the RAM disk's memory */
#include "qrtr_frame.h"

static struct mhi_host radio;                   /* the MHI host: its memory stays allocated for the next boot */
static uint64_t mhi_used;                       /* of the pool: where the host's next allocation begins */

static uint32_t
mhi_read(void *context __unused, uint32_t offset)
{
	return peek(&bar0, offset);
}

static void
mhi_write(void *context __unused, uint32_t offset, uint32_t value)
{
	poke(&bar0, offset, value);
}

/* The host's allocations in the pool, one after another from its first page's end: aligned as asked and to a power of two
 * that holds them (as an allocation the device reaches coherently is), and never past the first 16 MiB less a page -- where
 * nothing of the live image or of a ring lies under the crash dump's reception. */
static void *
mhi_alloc(void *context __unused, size_t size, size_t align, uint64_t *address)
{
	size_t natural = 1;
	uint64_t at;

	while (natural < size) {
		natural <<= 1;
	}
	if (align < natural) {
		align = natural;
	}
	at = (mhi_used + align - 1) & ~(uint64_t)(align - 1);
	if (at > MHI_HOST_BYTES - 4096 || size > MHI_HOST_BYTES - 4096 - at) {
		return NULL;
	}
	*address = P->dma[0] + at;
	mhi_used = at + size;
	uint8_t *memory = (uint8_t *)(uintptr_t)(space.pool + at);

	memset(memory, 0, size);
	return memory;
}

static uint64_t
mhi_nanoseconds(void *context __unused)
{
	return now_us() * 1000ull;
}

/* the host's lock: nobody else comes to the MHI host while the steps run, and what comes later takes this before the
 * controller's state; on a panic's way back to the loader, where the other cores are stopped, nothing is taken */
static LCK_MTX_DECLARE(mhi_lock, &pcie_lock_group);

static void
mhi_take(void *context __unused)
{
	if (!leaving) {
		lck_mtx_lock(&mhi_lock);
	}
}

static void
mhi_give(void *context __unused)
{
	if (!leaving) {
		lck_mtx_unlock(&mhi_lock);
	}
}

static void
mhi_pause(void *context __unused, unsigned microseconds)
{
	if (leaving) {
		spin_us(microseconds);
	} else {
		sleep_us(microseconds);
	}
}

static void
mhi_random(void *context __unused, void *bytes, size_t length)
{
	read_random(bytes, (unsigned int)length);
}

static void
mhi_say(void *context __unused, const char *line)
{
	say("pcie: %u: %s\n", step, line);
}

static void
mhi_status(void *context __unused, enum mhi_host_status what)
{
	say("pcie: %u: mhi: the device's own event: %s\n", step, what == MHI_HOST_MISSION ? "its mission has begun" :
	    what == MHI_HOST_SYS_ERROR ? "a system error" : "it has died into its dump mode");
	if (what != MHI_HOST_SYS_ERROR) {
		/* (of 2026-11-24: the old tree's loader had the firmware dying after QRTR until the crash dump's reception was told to the
		 * device before its boot -- a configuration it needs; this tells it too (step 11), and here is what the device says of it) */
		uint32_t status = peek(&bar0, radio.bhie + MHI_BHIE_RXVECSTATUS);

		say("pcie: %u: mhi: BHIe's reception of the crash dump: %#x (%s)\n", step, status, (status >> 30) == 2 ? "taken whole" :
		    (status >> 30) == 3 ? "stopped on an error" : (status >> 30) == 1 ? "being taken" : "idle: not taken");
	}
}

/* A queue between the two halves of handing a datagram on: what the MHI host has put by, and the thread that looks has
 * not given to the name service yet (below).  A slot stays as it is from the look that filled it to the look after it
 * that has read it: the one who fills never comes to a slot the one who reads has not done with. */
#define RX_SLOTS                16
#define RX_BYTES                (sizeof(struct qrtr_header) + DARWIN_QRTR_MAX)
static LCK_MTX_DECLARE(rx_lock, &pcie_lock_group);
struct rx_slot {
	uint32_t length;
	uint8_t bytes[RX_BYTES];
};
static struct rx_slot rx[RX_SLOTS];
static unsigned rx_in, rx_out, rx_dropped;
static unsigned mhi_packets, mhi_bad;           /* what came on the firmware's channel: QRTR datagrams, and what is not one */

/* The first half: what the firmware sends on its channel is QRTR datagrams -- said and counted and put by here, by
 * whoever looks at the rings.  The MHI host calls this without its lock, and from within a send of ours too (when the
 * outbound ring is full it makes room by looking): so nothing is done in here that could send again or wait. */
static void
mhi_receive(void *context __unused, unsigned channel, const void *data, size_t length)
{
	struct qrtr_header header;
	uint32_t at;
	unsigned slot;

	if (channel != MHI_INBOUND || qrtr_frame(data, (uint32_t)length, &header, &at) != QRTR_FRAME_OK) {
		mhi_bad++;
		say("pcie: %u: mhi: channel %u: %zu bytes that are not a QRTR datagram\n", step, channel, length);
		return;
	}
	mhi_packets++;
	{
		char shown[3 * 24 + 1];                /* of a small datagram: what it says after its QRTR header (a reply, an indication) */

		shown[0] = 0;
		if (header.size <= 48) {
			const uint8_t *words = (const uint8_t *)data + at;

			for (unsigned i = 0; i < sizeof(shown) / 3 - 1 && i < header.size; i++) {
				snprintf(shown + 3 * i, 4, "%02x ", words[i]);
			}
		}
		say("pcie: %u: qrtr: from %u:%u to %u:%u, type %u%s, %u bytes%s%s\n", step, header.from_node, header.from_port,
		    header.to_node, header.to_port, header.type, header.confirm ? " (to be confirmed)" : "", header.size,
		    shown[0] != 0 ? "; it says: " : "", shown);
	}
	lck_mtx_lock(&rx_lock);
	if (rx_in - rx_out >= RX_SLOTS) {
		rx_dropped++;
	} else {
		slot = rx_in % RX_SLOTS;
		memcpy(rx[slot].bytes, data, length);
		rx[slot].length = (uint32_t)length;
		rx_in++;
	}
	lck_mtx_unlock(&rx_lock);
}

/* Before anything is loaded: where a firmware that dies writes its crash dump -- the pool after the host's own 16 MiB,
 * in fifteen pieces, their table in the pool's last page -- told to the device through BHIe. */
static int
mhi_prepare(void *context __unused, struct mhi_host *h)
{
	uint64_t table = P->dma[0] + P->dma[1] - 4096 + 0x100;
	uint64_t *vectors = (uint64_t *)(uintptr_t)(space.pool + P->dma[1] - 4096 + 0x100);

	if (h->bhie + MHI_BHIE_RXVECADDR_LOW != MHI_BHIE_DUMP || P->dma[1] < MHI_HOST_BYTES + MHI_DUMP_BYTES + 4096) {
		say("pcie: %u: mhi: the crash dump's reception is not armed: BHIe is not where this looks for it (%#x), or the pool "
		    "(%#x bytes) holds neither the host's %#x nor the dump's %#x\n", step, h->bhie + MHI_BHIE_RXVECADDR_LOW, P->dma[1],
		    MHI_HOST_BYTES, MHI_DUMP_BYTES);
		return EINVAL;
	}
	memset((void *)(uintptr_t)(space.pool + MHI_HOST_BYTES), 0, MHI_DUMP_BYTES);
	for (unsigned i = 0; i < MHI_DUMP_PIECES; i++) {
		vectors[2 * i] = P->dma[0] + MHI_HOST_BYTES + i * MHI_BOOT_BYTES;
		vectors[2 * i + 1] = MHI_BOOT_BYTES;
	}
	darwin_barrier();
	poke(&bar0, h->bhie + MHI_BHIE_RXVECADDR_HIGH, (uint32_t)(table >> 32));
	poke(&bar0, h->bhie + MHI_BHIE_RXVECADDR_LOW, (uint32_t)table);
	poke(&bar0, h->bhie + MHI_BHIE_RXVECSIZE, MHI_DUMP_PIECES * 16);
	poke(&bar0, h->bhie + MHI_BHIE_RXVECDB, 1);
	say("pcie: %u: mhi: the crash dump's reception is armed: %#x bytes at %#llx in the pool, their table at %#llx\n", step,
	    MHI_DUMP_BYTES, (uint64_t)P->dma[0] + MHI_HOST_BYTES, table);
	return faulted ? EIO : 0;
}

/* The contexts and the doorbells written: what else the window takes of the vendor's own (above). */
static int
mhi_window(void *context __unused, struct mhi_host *h __unused)
{
	uint32_t at = peek(&bar0, MHI_CAPABILITIES), seen[MHI_MOST_CAPABILITIES] = { 0 }, scaling = 0, notify = 0, n = 0, header;

	while (at != 0) {
		if ((at & 3) != 0 || !((at >= 0x1c8 && at <= 0x2f8) || (at >= 0x720 && at <= 0xff8)) || n == MHI_MOST_CAPABILITIES) {
			say("pcie: %u: mhi: the window's capabilities are not a list this walks: %#x\n", step, at);
			return -1;
		}
		for (unsigned i = 0; i < n; i++) {
			if (seen[i] == at) {
				say("pcie: %u: mhi: the window's capabilities come round to %#x again\n", step, at);
				return -2;
			}
		}
		seen[n++] = at;
		header = peek(&bar0, at);
		if (header == ~0u) {
			say("pcie: %u: mhi: the window does not answer at %#x\n", step, at);
			return -3;
		}
		if (header >> 24 == MHI_CAPABILITY_SCALING) {
			if (scaling != 0) {
				return -4;
			}
			scaling = at + 4;
		}
		if (header >> 24 == MHI_CAPABILITY_NOTIFY) {
			if (notify != 0) {
				return -4;
			}
			notify = at + 4;
		}
		at = header >> 12 & 0xfff;
	}
	/* nothing written until the list is read whole: the scaling stays as a reset leaves it, disabled */
	if (scaling != 0 && peek(&bar0, scaling) != 0) {
		say("pcie: %u: mhi: the link's bandwidth scaling is not disabled as a reset leaves it (%#x): the window is left as it is\n",
		    step, peek(&bar0, scaling));
		return -5;
	}
	if (notify != 0) {
		poke(&bar0, notify, MHI_NOTIFY_ENABLED);
	}
	say("pcie: %u: mhi: the window's own: %u capabilities read; the device's notifying of the host %s; the link's bandwidth scaling "
	    "left off\n", step, n, notify != 0 ? "taken" : "not among them");
	return faulted ? EIO : 0;
}

static const struct mhi_host_ops mhi_ops = { mhi_read, mhi_write, mhi_alloc, NULL, mhi_nanoseconds, mhi_take, mhi_give,
    mhi_pause, mhi_random, mhi_say, mhi_status, mhi_receive, mhi_prepare, mhi_window };

/* ---- the QRTR over the radio's channels: the kernel's ports on them (sys/board/qrtr.h) ------------------- */
/*
 * What the channels carry (Linux: net/qrtr/af_qrtr.c, ns.c, mhi.c): datagrams from a port of a node to a port of a
 * node, one in each transfer, behind a header of eight words. A node's services announce themselves to the other nodes
 * through a port that all have, the control port: when a link comes up each side says hello, and is told the other's
 * services one by one ("new server": a service, an instance, a node, a port), and later their going. We are node 1
 * (Linux's default, and what this phone's Android is); the firmware says who it is in what it sends.
 *
 * The interface for the rest of the kernel is sys/board/qrtr.h: the four calls at the end of this section, handed to the
 * QMI helpers (board/qmi.c), which is what speaks to the services. It is the name service net/wifi.c keeps for the Wi-Fi
 * DSP of the other radio over its GLINK channel, with the MHI host's channel in GLINK's place.
 *
 * A datagram is handed on in two halves.  The first is mhi_receive(): said and put by, by whoever looks at the rings.  The
 * second is qrtr_drain(), the other half of a look: the queue given to the name service, and so to the ports' callbacks, on
 * the thread that looks and under qrtr_calling -- which is the contract of sys/board/qrtr.h (one thread at a time, never
 * from an interrupt, they may sleep and may send).  Who looks: the thread that runs the steps, while they run, and the link's
 * thread from step 13 on, every millisecond (the device's interrupt is a word in the pool that nobody reads yet).
 */
#define QRTR_FIRST_PORT         0x4000u         /* where Linux begins numbering ports that ask for no number */

struct darwin_qrtr_port {
	uint32_t number;                        /* 0: free */
	darwin_qrtr_receive_t receive;
	darwin_qrtr_server_t server;
	void *context;
	struct {
		uint32_t service, instance;     /* the instance as on the wire: version | instance << 8; 0: any */
		bool asked;
		bool fresh;                     /* not yet told of the services that were there before it */
	} lookups[4];
};

static LCK_MTX_DECLARE(qrtr_lock, &pcie_lock_group);    /* the tables below */
static LCK_MTX_DECLARE(qrtr_calling, &pcie_lock_group); /* held by the thread that gives a datagram on, around the callbacks */
static struct darwin_qrtr_port qrtr_ports[16];
static struct {
	uint32_t service, instance, node, port;
	bool there;
} qrtr_servers[64];
static uint32_t qrtr_peer;                      /* the firmware's node; 0: it has not said */
static uint32_t qrtr_next_port = QRTR_FIRST_PORT, qrtr_in, qrtr_out;
static bool qrtr_hello_said, mhi_hello_heard;  /* ours, once is enough (two that answer every hello never end); and theirs */
static unsigned mhi_services;                   /* the services the firmware has announced */
static uint32_t mhi_wlfw_node, mhi_wlfw_port;   /* the WLAN firmware service, as the firmware announced it */
static thread_t link_thread_is;
static volatile bool link_wanted, link_runs;
static bool transport_ours;                     /* the kernel's router is this one's: taken away with the link */

/* One datagram out, of any type. */
static int
qrtr_out_packet(uint32_t type, uint32_t from_port, uint32_t to_node, uint32_t to_port, const void *data, uint32_t length)
{
	uint32_t padded = (length + 3) & ~3u;
	struct qrtr_header *packet;
	int error;

	if (length == 0 || length > DARWIN_QRTR_MAX) {
		return EMSGSIZE;
	}
	packet = kalloc_data(sizeof(*packet) + padded, Z_WAITOK | Z_ZERO);
	if (packet == NULL) {
		return ENOMEM;
	}
	packet->version = 1;
	packet->type = type;
	packet->from_node = QRTR_US;
	packet->from_port = from_port;
	packet->size = length;
	packet->to_node = to_node;
	packet->to_port = to_port;
	memcpy(packet + 1, data, length);
	error = mhi_host_send(&radio, MHI_OUTBOUND, packet, sizeof(*packet) + padded);
	kfree_data(packet, sizeof(*packet) + padded);
	qrtr_out += error == 0;
	return error;
}

static bool
qrtr_matches(uint32_t service, uint32_t instance, unsigned server)
{
	return qrtr_servers[server].there && qrtr_servers[server].service == service &&
	       (instance == 0 || qrtr_servers[server].instance == instance);
}

/* How many services the firmware has announced. */
static unsigned
qrtr_services(void)
{
	unsigned n = 0;

	lck_mtx_lock(&qrtr_lock);
	for (unsigned i = 0; i < sizeof(qrtr_servers) / sizeof(qrtr_servers[0]); i++) {
		n += qrtr_servers[i].there;
	}
	lck_mtx_unlock(&qrtr_lock);
	return n;
}

/* Everybody who looked a service up is told that it has come, or gone. From the thread that looks. */
static void
qrtr_tell(uint32_t service, uint32_t instance, uint32_t node, uint32_t port, bool arrived)
{
	for (unsigned p = 0; p < sizeof(qrtr_ports) / sizeof(qrtr_ports[0]); p++) {
		for (unsigned l = 0; l < 4; l++) {
			darwin_qrtr_server_t server = NULL;
			void *context;

			lck_mtx_lock(&qrtr_lock);
			if (qrtr_ports[p].number != 0 && qrtr_ports[p].lookups[l].asked && !qrtr_ports[p].lookups[l].fresh &&
			    qrtr_ports[p].lookups[l].service == service &&
			    (qrtr_ports[p].lookups[l].instance == 0 || qrtr_ports[p].lookups[l].instance == instance)) {
				server = qrtr_ports[p].server;
			}
			context = qrtr_ports[p].context;
			lck_mtx_unlock(&qrtr_lock);
			if (server != NULL) {
				server(context, arrived, service, instance & 0xff, instance >> 8, node, port);
			}
		}
	}
}

/* The control port's part: Linux's name service, without services of our own to tell of. */
static void
qrtr_control(const struct qrtr_header *header, const struct qrtr_control *control)
{
	struct qrtr_control hello = { .command = QRTR_HELLO };
	int found = -1, error;

	switch (control->command) {
	case QRTR_HELLO:
		mhi_hello_heard = true;
		if (qrtr_hello_said) {
			break;                                  /* (ours went first, or answered once already: enough) */
		}
		qrtr_hello_said = true;
		error = qrtr_out_packet(QRTR_HELLO, QRTR_CONTROL, header->from_node, QRTR_CONTROL, &hello, sizeof(hello));
		say("pcie: %u: qrtr: HELLO FROM NODE %u; ours to it: %s\n", step, header->from_node, error == 0 ? "SENT" : "NOT SENT");
		break;
	case QRTR_NEW_SERVER:
		lck_mtx_lock(&qrtr_lock);
		for (unsigned i = 0; i < sizeof(qrtr_servers) / sizeof(qrtr_servers[0]); i++) {
			if (qrtr_servers[i].there && qrtr_servers[i].node == control->words[2] && qrtr_servers[i].port == control->words[3]) {
				found = (int)i;
				break;
			}
			if (!qrtr_servers[i].there && found < 0) {
				found = (int)i;
			}
		}
		if (found >= 0) {
			qrtr_servers[found].there = true;
			qrtr_servers[found].service = control->words[0];
			qrtr_servers[found].instance = control->words[1];
			qrtr_servers[found].node = control->words[2];
			qrtr_servers[found].port = control->words[3];
		}
		lck_mtx_unlock(&qrtr_lock);
		mhi_services++;
		if (control->words[0] == MHI_WLAN_SERVICE) {
			mhi_wlfw_node = control->words[2];
			mhi_wlfw_port = control->words[3];
		}
		say("pcie: %u: qrtr: a service: %u (%#x), version %u, instance %u, at node %u port %u\n", step, control->words[0],
		    control->words[0], control->words[1] & 0xff, control->words[1] >> 8, control->words[2], control->words[3]);
		qrtr_tell(control->words[0], control->words[1], control->words[2], control->words[3], true);
		break;
	case QRTR_DEL_SERVER:
	case QRTR_BYE:
		for (unsigned i = 0; i < sizeof(qrtr_servers) / sizeof(qrtr_servers[0]); i++) {
			bool gone;

			lck_mtx_lock(&qrtr_lock);
			gone = qrtr_servers[i].there && (control->command == QRTR_BYE ? qrtr_servers[i].node == header->from_node :
			    qrtr_servers[i].node == control->words[2] && qrtr_servers[i].port == control->words[3]);
			qrtr_servers[i].there = qrtr_servers[i].there && !gone;
			lck_mtx_unlock(&qrtr_lock);
			if (gone) {
				say("pcie: %u: qrtr: service %u at node %u port %u has gone\n", step, qrtr_servers[i].service,
				    qrtr_servers[i].node, qrtr_servers[i].port);
				qrtr_tell(qrtr_servers[i].service, qrtr_servers[i].instance, qrtr_servers[i].node, qrtr_servers[i].port, false);
			}
		}
		break;
	default:
		break;                                  /* (a client's going, and what else there is: nothing here wants it) */
	}
}

/* A datagram of the firmware's: the name service's part, or a port's. From the thread that looks. */
static void
qrtr_input(const uint8_t *data, uint32_t length)
{
	struct qrtr_header header;
	darwin_qrtr_receive_t receive = NULL;
	void *context = NULL;
	uint32_t at;

	switch (qrtr_frame(data, length, &header, &at)) {
	case QRTR_FRAME_NO_DATAGRAM:
		say("pcie: %u: qrtr: %u bytes that are no datagram (they begin %#x)\n", step, length, length ? data[0] : 0);
		return;
	case QRTR_FRAME_SIZE_WRONG:
		say("pcie: %u: qrtr: a datagram of %u bytes in a transfer of %u: dropped\n", step, header.size, length);
		return;
	case QRTR_FRAME_OK:
		break;
	}
	qrtr_in++;
	if (qrtr_peer == 0) {
		qrtr_peer = header.from_node;
	}
	if (header.type == QRTR_RESUME_TX) {
		return;                                 /* (we never ask for one: the channel's ring holds us back) */
	}
	if (header.confirm) {
		/* the sender counts what it has sent to this port, and waits for this before it sends many more */
		struct qrtr_control resume = { .command = QRTR_RESUME_TX, .words = { header.to_node, header.to_port } };

		qrtr_out_packet(QRTR_RESUME_TX, header.to_port, header.from_node, header.from_port, &resume, sizeof(resume));
	}
	if (header.to_port == QRTR_CONTROL) {
		struct qrtr_control control = { 0 };

		memcpy(&control, data + at, header.size < sizeof(control) ? header.size : sizeof(control));
		qrtr_control(&header, &control);
		return;
	}
	lck_mtx_lock(&qrtr_lock);
	for (unsigned p = 0; p < sizeof(qrtr_ports) / sizeof(qrtr_ports[0]); p++) {
		if (qrtr_ports[p].number == header.to_port && header.type == QRTR_DATA) {
			receive = qrtr_ports[p].receive;
			context = qrtr_ports[p].context;
		}
	}
	lck_mtx_unlock(&qrtr_lock);
	if (receive != NULL) {
		receive(context, header.from_node, header.from_port, data + at, header.size);
	}
}

/* Lookups made since the last look are told of the services that were there before them. From the thread that looks. */
static void
qrtr_fresh(void)
{
	for (unsigned p = 0; p < sizeof(qrtr_ports) / sizeof(qrtr_ports[0]); p++) {
		for (unsigned l = 0; l < 4; l++) {
			darwin_qrtr_server_t server;
			uint32_t service, instance;
			void *context;

			lck_mtx_lock(&qrtr_lock);
			if (qrtr_ports[p].number == 0 || !qrtr_ports[p].lookups[l].fresh) {
				lck_mtx_unlock(&qrtr_lock);
				continue;
			}
			qrtr_ports[p].lookups[l].fresh = false;
			server = qrtr_ports[p].server;
			service = qrtr_ports[p].lookups[l].service;
			instance = qrtr_ports[p].lookups[l].instance;
			context = qrtr_ports[p].context;
			lck_mtx_unlock(&qrtr_lock);
			for (unsigned i = 0; i < sizeof(qrtr_servers) / sizeof(qrtr_servers[0]) && server != NULL; i++) {
				if (qrtr_matches(service, instance, i)) {
					server(context, true, qrtr_servers[i].service, qrtr_servers[i].instance & 0xff,
					    qrtr_servers[i].instance >> 8, qrtr_servers[i].node, qrtr_servers[i].port);
				}
			}
		}
	}
}

static struct darwin_qrtr_port *
qrtr_open(const struct darwin_qrtr_ops *transport __unused, darwin_qrtr_receive_t receive, darwin_qrtr_server_t server,
    void *context)
{
	struct darwin_qrtr_port *port = NULL;

	lck_mtx_lock(&qrtr_lock);
	for (unsigned p = 0; p < sizeof(qrtr_ports) / sizeof(qrtr_ports[0]) && port == NULL; p++) {
		if (qrtr_ports[p].number == 0) {
			port = &qrtr_ports[p];
			bzero(port, sizeof(*port));
			port->number = qrtr_next_port++;
			port->receive = receive;
			port->server = server;
			port->context = context;
		}
	}
	lck_mtx_unlock(&qrtr_lock);
	return port;
}

static int
qrtr_send(struct darwin_qrtr_port *port, uint32_t node, uint32_t to, const void *data, size_t length)
{
	if (port == NULL || port->number == 0 || length > DARWIN_QRTR_MAX) {
		return EINVAL;
	}
	return qrtr_out_packet(QRTR_DATA, port->number, node, to, data, (uint32_t)length);
}

static int
qrtr_lookup(struct darwin_qrtr_port *port, uint32_t service, uint32_t version, uint32_t instance)
{
	int error = ENOSPC;

	lck_mtx_lock(&qrtr_lock);
	for (unsigned l = 0; l < 4 && error != 0 && port != NULL && port->number != 0; l++) {
		if (!port->lookups[l].asked) {
			port->lookups[l].service = service;
			port->lookups[l].instance = instance != 0 ? (version & 0xff) | instance << 8 : 0;
			port->lookups[l].asked = true;
			port->lookups[l].fresh = true;
			error = 0;
		}
	}
	lck_mtx_unlock(&qrtr_lock);
	return error;
}

static void
qrtr_close(struct darwin_qrtr_port *port)
{
	struct qrtr_control gone = { .command = QRTR_DEL_CLIENT, .words = { QRTR_US, port ? port->number : 0 } };
	bool outside = current_thread() != link_thread_is;

	if (port == NULL || port->number == 0) {
		return;
	}
	if (outside) {
		lck_mtx_lock(&qrtr_calling);            /* (a callback of the port's that is running ends first) */
	}
	lck_mtx_lock(&qrtr_lock);
	port->number = 0;
	lck_mtx_unlock(&qrtr_lock);
	if (outside) {
		lck_mtx_unlock(&qrtr_calling);
	}
	if (qrtr_peer != 0) {
		qrtr_out_packet(QRTR_DEL_CLIENT, gone.words[1], qrtr_peer, QRTR_CONTROL, &gone, sizeof(gone));
	}
}

static const struct darwin_qrtr_ops qrtr_ops = { .open = qrtr_open, .send = qrtr_send, .lookup = qrtr_lookup, .close = qrtr_close };

/* The tables as they were before the link: at step 12's start, when nobody looks. */
static void
qrtr_reset(void)
{
	bzero(qrtr_servers, sizeof(qrtr_servers));
	qrtr_peer = 0;
	qrtr_hello_said = mhi_hello_heard = false;
	qrtr_in = qrtr_out = 0;
	mhi_services = 0;
	mhi_wlfw_node = mhi_wlfw_port = 0;
	rx_in = rx_out = rx_dropped = 0;
}

/* ---- the look, and the link's thread ------------------------------------------------------------------------------ */

/* The second half of a look: what was put by, given on. With qrtr_calling held, from the thread that looks. */
static void
qrtr_drain(void)
{
	for (;;) {
		const struct rx_slot *slot;

		lck_mtx_lock(&rx_lock);
		if (rx_in == rx_out) {
			lck_mtx_unlock(&rx_lock);
			break;
		}
		slot = &rx[rx_out % RX_SLOTS];           /* (not the one being filled: it stays as it is until let go below) */
		lck_mtx_unlock(&rx_lock);
		qrtr_input(slot->bytes, slot->length);
		lck_mtx_lock(&rx_lock);
		rx_out++;
		lck_mtx_unlock(&rx_lock);
	}
	qrtr_fresh();
}

/* A look: everything the device has put on the event rings since the last one, handled -- what it sends on its channel
 * given on --, and the lookups made since told of the services there are. */
static void
look(void)
{
	lck_mtx_lock(&qrtr_calling);
	mhi_host_interrupt(&radio, -1);
	qrtr_drain();
	lck_mtx_unlock(&qrtr_calling);
}

static void
link_thread(__unused void *parameter, __unused wait_result_t result)
{
	link_thread_is = current_thread();
	while (link_wanted) {
		sleep_us(1000);
		look();
	}
	/* This thread's handle is no longer one once it ends: a thread at the same address must not be taken for it (qrtr_close()). */
	link_thread_is = NULL;
	link_runs = false;
	thread_terminate(current_thread());
}

/* The link given up, before the device is reset: the thread told, and waited for where there is waiting (not on a panic's
 * way back to the loader: nothing waits there, and the thread finds link_wanted clear if it runs at all), and the kernel's
 * router taken away if this was it. */
static void
link_stop(void)
{
	link_wanted = false;
	if (link_runs && !leaving) {
		for (unsigned ms = 0; ms < 6000 && link_runs; ms++) {
			sleep_us(1000);
		}
		say("pcie: qrtr: the link's thread %s; QRTR sent %u and heard %u datagrams (%u of the firmware's channel's were not "
		    "QRTR's, %u put by with no room), %llu events handled\n", link_runs ? "DOES NOT END" : "is down", qrtr_out, qrtr_in,
		    mhi_bad, rx_dropped, radio.serviced);
	}
	if (transport_ours) {
		transport_ours = false;
		darwin_qmi_set_transport(NULL);
		say("pcie: qrtr: the kernel's router is not this one's any more\n");
	}
	if (!leaving) {
		lck_mtx_lock(&qrtr_lock);
		bzero(qrtr_servers, sizeof(qrtr_servers));
		qrtr_peer = 0;
		lck_mtx_unlock(&qrtr_lock);
	}
}

/* 11 */
static bool
step_boot(void)
{
	const uint8_t *image;
	uint64_t length, hash = 0xcbf29ce484222325ull;
	struct mhi_host_config config = { 0 };
	int error;

	announce("boot the firmware over MHI: its crash dump told where to land, its secondary boot loader through BHI, the whole image "
	    "through BHIe, and the channels of its mission started");
	if (!master || !space.on || space.pool == 0) {
		say("pcie: %u: nothing of the radio's memory is mapped and decoded: steps 9 and 10 come first\n", step);
		return false;
	}
	if (B->wifi.firmware[0] == 0 || B->wifi.firmware_fnv == 0) {
		say("pcie: %u: the board's wifi { } names no firmware (firmware, firmware-fnv): the radio is not booted\n", step);
		return false;
	}
	image = darwin_image_file("fw", radio_files.firmware, &length, NULL);
	if (image == NULL) {
		say("pcie: %u: no fw/%s in the image%s: put the radio's image into fw-wifi/ and run tools/mkroot.sh\n", step, radio_files.firmware,
		    radio_first ? " (the first revision's: fw-wifi/peach/)" : "");
		return false;
	}
	for (uint64_t i = 0; i < length; i++) {
		hash = (hash ^ image[i]) * 0x100000001b3ull;    /* FNV-1a */
	}
	if (hash != radio_files.firmware_fnv) {
		say("pcie: %u: fw/%s is not the image the %s names: %llu bytes, FNV %#llx, wanted %#llx: not booted\n", step, radio_files.firmware,
		    radio_first ? "first revision's file" : "board's file", length, hash, radio_files.firmware_fnv);
		return false;
	}
	say("pcie: %u: the firmware: fw/%s, %llu bytes, the image %s\n", step, radio_files.firmware, length,
	    radio_first ? "of the radio's first revision" : "the board's file names");
	hold();
	config.max_channels = MHI_CHANNELS;
	config.timeout_ms = MHI_TIMEOUT_MS;
	config.buffer_length = MHI_BUFFER_BYTES;
	config.channel_count = 2;
	config.event_count = 4;
	config.offload_event_mask = 1u << 3;              /* the fourth ring: the satellite's, as the third's configuration has it */
	config.channels[0] = (struct mhi_host_channel_config){ MHI_OUTBOUND, MHI_ELEMENTS, 1, false, MHI_IN_AMSS };
	config.channels[1] = (struct mhi_host_channel_config){ MHI_INBOUND, MHI_ELEMENTS, 1, true, MHI_IN_AMSS };
	config.events[0] = (struct mhi_host_event_config){ 32, 1, 0, true };
	config.events[1] = (struct mhi_host_event_config){ 256, 2, 0, false };
	config.events[2] = (struct mhi_host_event_config){ 32, 1, 0, false };
	config.events[3] = (struct mhi_host_event_config){ 256, 2, 0, false };
	config.image = image;
	config.image_length = length;
	config.image_offset = config.sbl_length = config.segment_length = MHI_BOOT_BYTES;
	config.iova_start = P->dma[0];
	config.iova_stop = P->dma_limit != 0 ? P->dma_limit : P->dma[0] + P->dma[1];
	config.trace = true;
	mhi_used = 4096;
	error = mhi_host_init(&radio, &mhi_ops, NULL, &config);
	if (error != 0) {
		say("pcie: %u: mhi: the host's own is not set up (%d): %#llx bytes of the pool were used\n", step, error, mhi_used);
		return false;
	}
	say("pcie: %u: mhi: the host's own takes %#llx bytes of the pool\n", step, mhi_used);
	hold();
	error = mhi_host_power_up(&radio);
	say("pcie: %u: mhi: the boot is over: %s (EE %u, state %#x, %llu events handled)\n", step, error == 0 ? "the firmware runs" :
	    "it did not come", radio.ee, radio.state, radio.serviced);
	return error == 0 && !radio.failed && !faulted;
}

/* 12 */
static bool
step_hello(void)
{
	struct qrtr_control hello = { .command = QRTR_HELLO };
	uint64_t until;
	int error;

	announce("say HELLO to the firmware over QRTR, and listen to what it says for a while");
	if (!radio.powered || !radio.mission || radio.failed) {
		say("pcie: %u: no firmware runs: step 11 comes first\n", step);
		return false;
	}
	qrtr_reset();
	error = qrtr_out_packet(QRTR_HELLO, QRTR_CONTROL, ~0u, QRTR_CONTROL, &hello, sizeof(hello));
	if (error != 0) {
		say("pcie: %u: mhi: HELLO is not put on the ring (%d)\n", step, error);
		return false;
	}
	qrtr_hello_said = true;                         /* (the firmware's own hello, when it comes, is not answered again) */
	say("pcie: %u: qrtr: HELLO sent, %zu bytes\n", step, sizeof(struct qrtr_header) + sizeof(hello));
	hold();
	until = now_us() + MHI_LISTEN_MS * 1000ull;
	while (now_us() < until && !radio.failed && radio.ee != MHI_HOST_EE_RDDM) {
		look();
		sleep_us(200);
	}
	look();
	say("pcie: %u: qrtr: %u datagrams of the firmware's (%u not QRTR's), %u services announced; its HELLO %s; the WLAN firmware "
	    "service %s (%u:%u); EE %u, state %#x, %llu events handled\n", step, mhi_packets, mhi_bad, mhi_services,
	    mhi_hello_heard ? "heard" : "not heard", mhi_wlfw_port != 0 ? "announced" : "not announced", mhi_wlfw_node, mhi_wlfw_port,
	    radio.ee, radio.state, radio.serviced);
	return !radio.failed && radio.mission && (mhi_hello_heard || mhi_wlfw_port != 0);
}

/*
 * What the phone's firmware says to that question (2026-11-24, the run L7-02): result 1, error 90 -- "incompatible state".
 * Asked before anything is registered with it, it will not say what it is. (The run before asked 0x25, which in this firmware's
 * numbering is the board data's download, with nothing in it: error 17.)  What stands between this and an answer is the
 * exchange a driver has with it first -- its indications registered (0x20), the host's capabilities (0x34), the memory it asks
 * for and is given (0x35, 0x36) --: step 14's (pcie_wlfw.inc, next), which the old tree's loader had message by message
 * (xnuloader/op13_wifi_mhi_runtime.inc).
 */

/* 13 */
static uint8_t ask_bytes[96];                   /* the beginning of the firmware's answer to the question asked by hand */
static uint32_t ask_length, ask_from_node, ask_from_port;
static uint32_t ask_node, ask_port;             /* the firmware's service, as the router told the QMI helpers of it */

static void
ask_receive(__unused void *context, uint32_t node, uint32_t port, const void *data, size_t length)
{
	ask_from_node = node;
	ask_from_port = port;
	ask_length = (uint32_t)length;
	memcpy(ask_bytes, data, length < sizeof(ask_bytes) ? length : sizeof(ask_bytes));
}

static int
ask_new_server(__unused struct qmi_handle *qmi, struct qmi_service *service)
{
	say("pcie: %u: qmi: the firmware's service %#x, version %u, instance %u, is at node %u port %u\n", step, service->service,
	    service->version, service->instance, service->node, service->port);
	ask_node = service->node;
	ask_port = service->port;
	return 0;
}

static void
ask_del_server(__unused struct qmi_handle *qmi, __unused struct qmi_service *service)
{
	ask_node = ask_port = 0;
}

/* A reply's first TLV (type 2) is its result and error, in every message; the rest of this one -- the chip, the board,
 * what the firmware is -- is left as it lies: the driver's own tables read it. */
struct capabilities_reply {
	struct qmi_response_type_v01 result;
};
static const struct qmi_elem_info capabilities_reply_ei[] = {
	{ QMI_STRUCT, 1, sizeof(struct qmi_response_type_v01), NO_ARRAY, 0x02, offsetof(struct capabilities_reply, result),
	  qmi_response_type_v01_ei },
	{ QMI_EOTI, 0, 0, NO_ARRAY, QMI_COMMON_TLV_TYPE, 0, NULL },
};

static bool
step_transport(void)
{
	static const struct qmi_ops ask_ops = { .new_server = ask_new_server, .del_server = ask_del_server };
	struct qmi_handle handle = { NULL };
	struct sockaddr_qrtr server = { AF_QIPCRTR, 0, 0 };
	struct capabilities_reply reply;
	struct darwin_qrtr_port *port;
	struct qmi_txn txn;
	uint8_t question[7] = { QMI_REQUEST, 0x2a, 0x15, MHI_CAPABILITIES_MESSAGE, 0, 0, 0 };   /* transaction 0x152a, nothing asked but by its number */
	char shown[3 * 24 + 1], rest[3 * 40 + 1];
	thread_t thread;
	uint64_t until, began;
	int error, decoded;

	announce("give the QRTR over the radio's channels to the kernel -- its ports on them, a thread of ours looking at the "
	    "rings --, and, the last step asked for, ask the firmware's service what it is: by hand, and through the QMI helpers");
	if (!radio.powered || !radio.mission || radio.failed) {
		say("pcie: %u: no firmware runs: steps 11 and 12 come first\n", step);
		return false;
	}
	if (mhi_wlfw_port == 0) {
		say("pcie: %u: the firmware announced no WLAN firmware service in step 12: there is nobody to ask\n", step);
		return false;
	}
	link_wanted = link_runs = true;
	if (kernel_thread_start(link_thread, NULL, &thread) != KERN_SUCCESS) {
		link_wanted = link_runs = false;
		say("pcie: %u: qrtr: no thread of ours to look at the rings: the kernel is given no router\n", step);
		return false;
	}
	thread_deallocate(thread);
	transport_ours = true;
	darwin_qmi_set_transport(&qrtr_ops);
	say("pcie: %u: qrtr: THE KERNEL'S ROUTER IS THE RADIO'S CHANNELS: %u services of the firmware's known, its node %u\n", step,
	    qrtr_services(), qrtr_peer);
	if (last_step != step) {
		/*
		 * Not the last step asked for: the service is not asked what it is, and the exchange of step 14 is the first and the
		 * only thing said to it.  What the phone said (2026-11-24): asked what it is from two other ports before the exchange
		 * -- as this step did --, the firmware took the exchange's own question (0x24) ill: it answered with all its
		 * capabilities and "error 90, the state incompatible", though the same question, after the same exchange, was taken
		 * when nothing had been asked before.  So a question before the exchange is one the firmware holds against it for the
		 * rest of the boot.
		 */
		say("pcie: %u: qrtr: the firmware's service is not asked what it is: step %u comes first, and a question before the "
		    "exchange is one the firmware holds against it\n", step, step + 1);
		return true;
	}

	/* by hand: a port of ours asks the question, and the beginning of the answer is written down */
	ask_length = 0;
	port = qrtr_open(&qrtr_ops, ask_receive, NULL, NULL);
	if (port == NULL) {
		say("pcie: %u: qrtr: no port of ours to ask from\n", step);
		return false;
	}
	began = now_us();
	error = qrtr_send(port, mhi_wlfw_node, mhi_wlfw_port, question, sizeof(question));
	for (until = now_us() + MHI_ASK_MS * 1000ull; error == 0 && ask_length == 0 && now_us() < until && !radio.failed;) {
		sleep_us(200);
	}
	shown[0] = 0;
	for (unsigned i = 0; i < sizeof(shown) / 3 && i < ask_length; i++) {
		snprintf(shown + 3 * i, 4, "%02x ", ask_bytes[i]);
	}
	say("pcie: %u: qrtr: the firmware's service asked BY HAND what it is (message %#x): %s, %u bytes from %u:%u in %llu ms; "
	    "the beginning: %s\n", step, MHI_CAPABILITIES_MESSAGE,
	    ask_length != 0 ? "ANSWERED" : error != 0 ? "not asked" : radio.failed ? "the firmware gave up" : "NOT ANSWERED",
	    ask_length, ask_from_node, ask_from_port, (now_us() - began) / 1000, shown);
	rest[0] = 0;
	for (unsigned i = 24; i < 24 + sizeof(rest) / 3 && i < ask_length; i++) {
		snprintf(rest + 3 * (i - 24), 4, "%02x ", ask_bytes[i]);
	}
	say("pcie: %u: qrtr: ... and what follows the beginning of its answer: %s%s\n", step, rest,
	    ask_length > 24 + sizeof(rest) / 3 ? "..." : "");
	qrtr_close(port);
	if (ask_length == 0) {
		return false;
	}

	/* through the helpers: a handle looks the service up, a transaction is sent and waited for, its reply decoded */
	ask_node = ask_port = 0;
	error = qmi_handle_init(&handle, DARWIN_QRTR_MAX, &ask_ops, NULL);
	if (error < 0) {
		say("pcie: %u: qmi: no handle (%d)\n", step, error);
		return false;
	}
	error = qmi_add_lookup(&handle, MHI_WLAN_SERVICE, 1, 1);
	for (until = now_us() + MHI_ASK_MS * 1000ull; error == 0 && ask_node == 0 && now_us() < until && !radio.failed;) {
		sleep_us(200);
	}
	if (error < 0 || ask_node == 0) {
		say("pcie: %u: qmi: the firmware's service is not told of the handle (%d, %u:%u)\n", step, error, ask_node, ask_port);
		qmi_handle_release(&handle);
		return false;
	}
	bzero(&reply, sizeof(reply));
	error = qmi_txn_init(&handle, &txn, capabilities_reply_ei, &reply);
	server.sq_node = ask_node;
	server.sq_port = ask_port;
	began = now_us();
	if (error >= 0) {
		error = qmi_send_request(&handle, &server, &txn, MHI_CAPABILITIES_MESSAGE, 0, NULL, NULL);
	}
	if (error < 0) {
		say("pcie: %u: qmi: the question is not sent through the helpers (%d)\n", step, error);
		qmi_txn_cancel(&txn);
		qmi_handle_release(&handle);
		return false;
	}
	decoded = darwin_qmi_txn_wait_ms(&txn, MHI_ASK_MS);   /* (the link's thread gives the reply on meanwhile) */
	say("pcie: %u: qmi: the firmware's service asked THROUGH THE HELPERS what it is (message %#x): %s, result %u, error %u; "
	    "%d bytes decoded, %llu ms; EE %u, state %#x, %llu events handled\n", step, MHI_CAPABILITIES_MESSAGE,
	    decoded >= 0 ? "ANSWERED" : decoded == -ETIMEDOUT ? "NOT ANSWERED" : "not answered well", reply.result.result,
	    reply.result.error, decoded, (now_us() - began) / 1000, radio.ee, radio.state, radio.serviced);
	qmi_handle_release(&handle);
	/* (answered through the helpers is this step's to show; what the firmware answers is its own to say, and the driver's to read) */
	return decoded >= 0;
}

/* ---- for the radio's driver: its memory, its registers through windows, its own processor's wake ---------------------- */
/*
 * The Wi-Fi driver is Linux's ath12k, compiled outside this tree (tools/mk-wifi-driver.sh, in this phone's repository) on the
 * kernel's layer for Linux drivers (kernel/lx), and tied into one object that shows lx_start() and asks for the calls of
 * sys/board/lx.h (board/lx.c's, for the most part).  What it asks beyond that header is here, for this radio, as the old
 * tree's kernel answered the same driver:
 *
 *   memory    the driver's pool is the radio's own pool from its 64th MiB on (the firmware's and the MHI host's is before
 *             it): shown to the radio already, and mapped for the processor without the cache, so that each sees what the
 *             other writes at once;
 *   registers the driver reaches the chip through BAR0, 2 MiB.  Its first half is fixed (MHI's registers are in its first
 *             page, and the vendor's own among the rest); its second half shows one of the chip's "windows" at a time,
 *             chosen by a register of the first (0x3278: the window's number in its low six bits, bit 30 for the windows
 *             that are switched).  The driver's are three: its "UMAC" (0x14), its copy engines (0x37) and its common
 *             memory (0x02).  A window is chosen, the register reached, and the one that was there put back, under one
 *             lock, so that two of the driver's threads do not read each other's window.  All of that is done through the
 *             kernel's own mapping of BAR0 (the block bar0: whole, as the driver's own mapping of it is for the first half);
 *   wake      the radio has a processor of its own ("UMAC") that sleeps: asked to wake with a register (0x3004), it says
 *             so in a word of a window of its own (0x3c: 2 when it is awake).  The vendor's driver does this once the
 *             firmware is up (hif_soc_wake_request), and lets it sleep when the driver stops.
 * Where the driver may not go -- MHI's page, the window's own register, a window that is not one of its three -- nothing
 * is read or written: all ones, and the first few said.
 */
#define DRIVER_MEMORY_AT        0x4000000u     /* of the pool: the firmware's and the MHI host's own is before it */
#define WINDOW_FIRST            (BAR0_BYTES / 4)   /* BAR0's second half MiB: one of the chip's windows */
#define WINDOW_BYTES            0x80000u
#define WINDOW_SHIFT            19
#define WINDOW_REGISTER         0x3278         /* of the first half: bits 5:0 the window shown, bit 30 set for the switched ones */
#define WINDOW_UMAC             0x14u          /* the driver's: its own processor's registers */
#define WINDOW_COPY_ENGINES     0x37u
#define WINDOW_COMMON_MEMORY    0x02u
#define MHI_OWN                 0x1000u        /* the first page of BAR0: the MHI host's, never the driver's */
#define WAKE_REGISTER           0x3004         /* 1: the radio's own processor is asked to wake; 0: it may sleep */
#define WAKE_WINDOW             0x3cu          /* the window with the word that says whether it is */
#define WAKE_STATUS             0x4040u        /* ... in that window: 2 when it is awake */
#define WAKE_POLLS              10             /* of 5 ms */
#define DRIVER_REFUSED_SAID     8              /* of the driver's accesses that go where they may not: said */

extern void darwin_wifi_join_given(uint64_t began);  /* net/wifi.c: the network of the file, joined by asking the station */
static uint64_t thread_began;           /* when the thread that runs the steps began: what the steps say of how long things took */

static LCK_MTX_DECLARE(bus_lock, &pcie_lock_group);    /* a window: chosen, used and put back under it, one at a time */
static unsigned bus_refused;                            /* of the driver's accesses that went where they may not */
static unsigned bus_reads, bus_writes;                  /* of the driver's: said when the radio is put back */
static bool driver_attempted;                           /* step 14 was gone into: the driver is told to stop before the link */

/* The firmware runs, its link is the kernel's, and the driver may come: from step 13 on until the controller is put back.
 * (board/lx.c asks too, where the driver's object asks it for the processor the firmware runs on.) */
bool
darwin_pcie_ready(void)
{
	return radio.powered && radio.mission && !radio.failed && transport_ours;
}

/* The driver's memory: the pool from its 64th MiB on, as the radio sees it and as the processor does (without the cache).
 * NULL, and nothing said of, where the radio is not the driver's yet or the pool has not that much.  (board/lx.c's
 * lx_os_radio_memory() asks here first.) */
void *
darwin_pcie_radio_memory(unsigned long size, unsigned long long *address)
{
	uint8_t *memory;

	if (!darwin_pcie_ready() || size == 0 || size > P->dma[1] - DRIVER_MEMORY_AT) {
		return NULL;
	}
	*address = P->dma[0] + DRIVER_MEMORY_AT;
	memory = (uint8_t *)(uintptr_t)(space.pool + DRIVER_MEMORY_AT);
	memset(memory, 0, size);
	say("pcie: the driver's memory: %#lx bytes of the pool from its %#x on, %#llx for the radio, %#llx for the processor\n",
	    size, DRIVER_MEMORY_AT, *address, (uint64_t)(uintptr_t)memory);
	return memory;
}

/* The chip's registers as the driver maps them (its ioremap of BAR0, whole): Device memory, the bus's own.  The driver reaches
 * the first half through it directly, and the windows through lx_os_radio_read32() and its kin (a direct read up there sees
 * whatever window was last left chosen, as it did in the old tree's kernel).  NULL where it is not the radio's BAR, more than
 * the two MiB of it, or the radio is not the driver's yet.  (board/lx.c's lx_os_map_registers() asks here first.) */
void *
darwin_pcie_map_registers(unsigned long long physical, unsigned long size)
{
	vm_offset_t mapped;

	/* (a BAR begins on a page and is a whole number of them: mapped as it is, Device memory, as the blocks above are) */
	if (!darwin_pcie_ready() || (physical & 0xfffu) != 0 || physical != B->pcie.bar0 || size == 0 || (size & 0xfffu) != 0 ||
	    size > BAR0_BYTES) {
		return NULL;
	}
	mapped = ml_io_map((vm_offset_t)physical, size);
	if (mapped != 0) {
		say("pcie: the chip's registers for the driver: %#llx bytes at %#llx, mapped at %#llx\n", (unsigned long long)size, physical,
		    (unsigned long long)mapped);
	}
	return (void *)mapped;
}

static uint32_t
bus_read(unsigned offset)
{
	return peek(&bar0, offset);
}

static void
bus_write(unsigned offset, uint32_t value)
{
	poke(&bar0, offset, value);
}

/* Where an offset of the chip's is reached in BAR0 (address), and through which of its windows (0: the fixed half).
 * False where the driver may not go. */
static bool
bus_plan(uint32_t offset, uint32_t *address, uint32_t *window)
{
	*window = 0;
	if ((offset & 3) != 0) {
		return false;
	}
	if (offset < WINDOW_FIRST) {
		/* (fixed: not MHI's page, nor the registers that choose a window and ask for the wake) */
		if (offset < MHI_OWN || offset == WINDOW_REGISTER || offset == WAKE_REGISTER) {
			return false;
		}
		*address = offset;
		return true;
	}
	*window = offset >> WINDOW_SHIFT;
	if (*window != WINDOW_UMAC && *window != WINDOW_COPY_ENGINES && *window != WINDOW_COMMON_MEMORY) {
		return false;
	}
	*address = WINDOW_FIRST + (offset & (WINDOW_BYTES - 1));
	return true;
}

/* One register of the chip's read or written for the driver, under the bus lock. All ones where nothing was read. */
static uint32_t
bus_access(uint32_t offset, uint32_t value, bool write)
{
	uint32_t address, window, saved = 0, selected, got = ~0u;
	bool chosen = false;

	if (!darwin_pcie_ready()) {
		return ~0u;
	}
	lck_mtx_lock(&bus_lock);
	if (!bus_plan(offset, &address, &window)) {
		if (bus_refused++ < DRIVER_REFUSED_SAID) {
			say("pcie: the driver's %s of the chip's %#x is REFUSED: %s\n", write ? "write" : "read", offset,
			    (offset & 3) != 0 ? "not a word's place" : offset < WINDOW_FIRST ? "MHI's own page, or the register that chooses a window" :
			    "in no window of the driver's");
		}
		goto out;
	}
	if (window != 0) {
		saved = bus_read(WINDOW_REGISTER);
		if (saved == ~0u) {
			bus_refused++;
			say("pcie: the driver's %s of the chip's %#x: the register that chooses a window reads all ones\n", write ? "write" : "read",
			    offset);
			goto out;
		}
		selected = (saved & ~0x3fu) | 0x40000000u | window;
		chosen = true;
		bus_write(WINDOW_REGISTER, selected);
		if (bus_read(WINDOW_REGISTER) != selected) {
			bus_refused++;
			say("pcie: the driver's %s of the chip's %#x: window %#x is asked for and %#x is shown\n", write ? "write" : "read", offset,
			    window, bus_read(WINDOW_REGISTER));
			goto out;
		}
	}
	if (write) {
		bus_write(address, value);
		bus_writes++;
	} else {
		got = bus_read(address);
		bus_reads++;
	}
out:
	if (chosen) {
		bus_write(WINDOW_REGISTER, saved);
		if (bus_read(WINDOW_REGISTER) != saved) {
			say("pcie: the chip's window does not go back to %#x after the driver's %s of %#x: %#x\n", saved, write ? "write" : "read",
			    offset, bus_read(WINDOW_REGISTER));
		}
	}
	lck_mtx_unlock(&bus_lock);
	return got;
}

unsigned
lx_os_radio_read32(unsigned offset)
{
	return bus_access(offset, 0, false);
}

void
lx_os_radio_write32(unsigned offset, unsigned value)
{
	(void)bus_access(offset, value, true);
}

int
lx_os_radio_calibrated(void)
{
	return 0;                                      /* (the firmware was not asked for a cold calibration before the driver came) */
}

/* The radio's own processor asked to wake, and waited for until it says it is: with the device in M0 for it (a wake vote
 * of the MHI host's).  0, or -1. The wake stays asked until lx_os_radio_sleep(). */
int
lx_os_radio_wake(void)
{
	uint32_t saved, selected, status = 0;
	unsigned polls = 0;
	int error;

	if (!darwin_pcie_ready()) {
		return -1;
	}
	error = mhi_host_wake_get(&radio);
	lck_mtx_lock(&bus_lock);
	saved = bus_read(WINDOW_REGISTER);
	selected = (saved & ~0x3fu) | 0x40000000u | WAKE_WINDOW;
	bus_write(WAKE_REGISTER, 1);
	if (saved == ~0u) {
		error = -1;
	} else {
		bus_write(WINDOW_REGISTER, selected);
		if (bus_read(WINDOW_REGISTER) != selected) {
			error = -1;
		}
	}
	while (error == 0 && polls < WAKE_POLLS && status != 2) {
		status = bus_read(WINDOW_FIRST + WAKE_STATUS);/* (the word is in the window just chosen: at its place in BAR0) */
		if (status != 2) {
			polls++;
			sleep_ms(5);
		}
	}
	if (status != 2) {
		error = -1;                             /* (asked, and not awake in WAKE_POLLS polls: the wake is taken back below) */
	}
	if (saved != ~0u) {
		bus_write(WINDOW_REGISTER, saved);
		if (bus_read(WINDOW_REGISTER) != saved) {
			say("pcie: the chip's window does not go back to %#x after the wake was asked for: %#x\n", saved, bus_read(WINDOW_REGISTER));
			error = -1;
		}
	}
	if (error != 0) {
		bus_write(WAKE_REGISTER, 0);
	}
	lck_mtx_unlock(&bus_lock);
	mhi_host_wake_put(&radio);
	say("pcie: the radio's own processor %s woken: its word %#x after %u polls\n", error == 0 ? "IS" : "IS NOT", status, polls);
	return error != 0 ? -1 : 0;
}

/* ... and let to sleep again. */
void
lx_os_radio_sleep(void)
{
	if (!darwin_pcie_ready()) {
		return;
	}
	lck_mtx_lock(&bus_lock);
	bus_write(WAKE_REGISTER, 0);
	lck_mtx_unlock(&bus_lock);
	say("pcie: the radio's own processor is let to sleep\n");
}

#include "pcie_wlfw.inc"           /* step 14: the exchange with the firmware before its driver comes */

/*
 * What the phone said when the driver came straight after step 13 (2026-11-24, the runs L8-01 and L8-02): the driver's object
 * starts -- ath12k on kernel/lx, "Peach v2 PCIe 17cb:110e" --, takes its 44 MiB, maps the chip's 2 MiB, is told of the
 * firmware's service through the kernel's router, and asks the firmware what it is (message 0x24) first thing: result 1,
 * error 90, the state incompatible.  This driver was written for the old tree's order of things, in which the loader had the
 * exchange with the firmware before it, and the driver's qmi.c, as this repository carries it, skips all of that for this
 * chip ("OP13_PEACH_ADOPT" in wifi/ath12k/src/ath12k/qmi.c).  The exchange is step 14's now.
 */

/* 15 */
static bool
step_driver(void)
{
	static const uint8_t zero[6];
	uint8_t address[6];
	int error;

	announce("hand the radio to its driver -- Linux's ath12k on the kernel's layer for Linux drivers -- from where the exchange "
	    "with the firmware ended, and, with wifi_lx=2, the radio's registers written by its own code");
	if (!darwin_pcie_ready()) {
		say("pcie: %u: the firmware's service is not the kernel's to talk to: step 13 comes first\n", step);
		return false;
	}
	if (!wlfw.done) {
		say("pcie: %u: the firmware has not said it is ready: step 14 comes first\n", step);
		return false;
	}
	if (darwin_wifi_radio_address(address) && memcmp(address, zero, sizeof(address)) != 0) {
		say("pcie: %u: the radio has an address of its own (boot-arg wifi_mac)\n", step);
	} else {
		say("pcie: %u: the radio has no address of its own: the driver is given none, and Linux's layer makes one up\n", step);
	}
	driver_attempted = true;
	error = darwin_lx_start();
	say("pcie: %u: the driver's start returns %d; %u reads and %u writes of the chip's registers through the driver's bus, "
	    "%u refused; EE %u, state %#x, %llu events handled\n", step, error, bus_reads, bus_writes, bus_refused, radio.ee,
	    radio.state, radio.serviced);
	if (error == 0 && darwin_wifi_option("wifi_station")) {
		/*
		 * (with wifi=1: the driver has offered its station to the kernel -- Darwin's Wi-Fi side asks it for scans, channels
		 * and joins --, and the network of the file is joined by asking that station, as the WCN6750's does with wifi=1;
		 * without, the driver has joined it by itself, as before)
		 */
		darwin_wifi_join_given(thread_began);
	}
	return error == 0 && darwin_pcie_ready();
}

static bool (*const steps[STEPS])(void) = {
	step_survey, step_clocks, step_aop, step_pins, step_rails, step_phy, step_link, step_windows, step_space, step_master,
	step_boot, step_hello, step_transport, step_exchange, step_driver,
};

/* ---- put back --------------------------------------------------------------------------------------- */

/*
 * One chip, two drivers.  The Bluetooth controller (bluetooth/bt_uart.c) is the radio's other half: the six rails of wifi { } are its
 * supplies too, and whoever comes first votes for them.  RPMh keeps one vote of each: the other's taking its own off turns the rail
 * off under the first.  (2026-11-25, the runs L11-07 and L11-08: the Bluetooth's failing start powered "itself" down while the
 * radio's firmware ran, and that firmware answered nothing more.)  So each asks the other before it unvotes: this is the radio's
 * answer, told to the Bluetooth's driver at the entry (it holds the chip from its rails on, step 2, until they are put back), and
 * put_back asks it the same.
 */
extern bool darwin_bt_uart_holds_chip(void);
extern void darwin_bt_uart_chip_held_by(bool (*held)(void));

static bool
chip_held(void)
{
	return rails_voted != 0;
}

static void
put_back(const char *why)
{
	const unsigned *order = pins_in_order();

	say("pcie: %s: the controller is put back\n", why);
	/* the driver first, if it was gone into (it leaves the network and takes itself down in order; nothing of that on a
	 * panic's way out, where its threads are never run again), and what it did said; then the exchange's handle; then the
	 * router's link (its thread told; nothing waited for on the way out); then a firmware that runs is reset through MHI, by
	 * the hand it knows */
	if (driver_attempted && !leaving) {
		darwin_lx_stop();
		say("pcie: the driver's bus: %u reads and %u writes of the chip's registers, %u refused\n", bus_reads, bus_writes, bus_refused);
	}
	wlfw_stop();
	link_stop();
	if (radio.allocated && radio.powered && !leaving) {
		mhi_host_power_down(&radio);
	}
	/* the endpoint in reset first, and neither end a bus master: the device may write no more into the pool */
	if (master) {
		pin_drive(pin_perst, pin_level(pin_perst) & ~2u);
		poke(&conf, EP_COMMAND, peek(&conf, EP_COMMAND) & ~4u);
		poke(&dm, DM_COMMAND, peek(&dm, DM_COMMAND) & ~4u);
		master = false;
		say("pcie: the endpoint is in reset and bus mastering is off at both ends\n");
	}
	/* the endpoint's memory no longer decoded, the windows closed, the BARs and the bridge's window as they were found */
	if (windows_set) {
		poke(&conf, EP_COMMAND, peek(&conf, EP_COMMAND) & ~7u);
		poke(&iatu, 1 * IATU_STRIDE + IATU_ENABLE, peek(&iatu, 1 * IATU_STRIDE + IATU_ENABLE) & ~bit(31));
		poke(&iatu, 0 * IATU_STRIDE + IATU_ENABLE, peek(&iatu, 0 * IATU_STRIDE + IATU_ENABLE) & ~bit(31));
		poke(&conf, EP_BAR0_UPPER, found_bar0[1]);
		poke(&conf, EP_BAR0, found_bar0[0]);
		poke(&conf, EP_BAR1_UPPER, found_bar1[1]);
		poke(&conf, EP_BAR1, found_bar1[0]);
		poke(&dm, DM_MEMORY_WINDOW, found_window);
		poke(&dm, DM_COMMAND, peek(&dm, DM_COMMAND) & ~7u);
		windows_set = false;
		say("pcie: the windows are closed and the BARs as they were found\n");
	}
	/* the endpoint in reset, the radio off */
	pin_drive(pin_perst, pin_level(pin_perst) & ~2u);
	pin_drive(pin_enable, pin_level(pin_enable) & ~2u);
	if (!leaving) {
		sleep_ms(10);
	}
	/* the SMMU's context for the radio's stream off (its match register left: see above) */
	space_off();
	/* the SID table's entry and its switch as they were found */
	if (found_sid[1] != 0) {
		poke(&parf, P->sid[0] + 4 * bdf_hash(SECONDARY_BUS << 8), found_sid[0]);
		poke(&parf, P->sid[1], found_sid[1]);
	}
	/* the CRM's software vote given back as the loader's own probe gave it back; its hardware map stays */
	if (crm_voted) {
		/* (the level stays where the hardware map puts it while the map stands: not waited for) */
		uint32_t level;

		put(&crm, "the software driver 0's vote", CRM_SW_ACTIVE, crm_saved);
		if (!leaving) {
			sleep_ms(10);
		}
		level = get(&crm, "the performance level now", CRM_CURRENT_PERF) & 7;
		if (crm_map_left && level != crm_saved) {
			say("pcie: the level %u is the hardware map's, left as it is\n", level);
		}
		put(&crm, "the software driver 0's interrupts, cleared", CRM_SW_IRQ_CLEAR, 1);
		(void)get(&crm, "the software driver 0's interrupts", CRM_SW_IRQ);
		crm_voted = false;
	}
	/* the clock controller: the vote registers (the PIPE clock's vote among the branches'), each of this driver's bits as it
	 * was found; the two sources gated and their configuration as it was found; the PIPE clock's source; the reference
	 * clock; the power domains; the RSCC */
	for (unsigned i = 0; i < vote_register_count; i++) {
		uint32_t now = get(&gcc, "vote register", vote_registers[i].address);

		put(&gcc, "vote register, this driver's bits as they were found", vote_registers[i].address,
		    (now & ~vote_registers[i].asked) | (vote_registers[i].found & vote_registers[i].asked));
	}
	for (unsigned i = P->gcc_source_count; i-- > 0;) {
		const char *source = i == 0 ? "the AUX clock's source" : "the PHY reference's source";
		char name[64];

		snprintf(name, sizeof(name), "%s's command", source);
		(void)change(&gcc, name, P->gcc_sources[2 * i], RCG_ROOT_ENABLE, 0);
		snprintf(name, sizeof(name), "%s's configuration, as it was found", source);
		put(&gcc, name, P->gcc_sources[2 * i] + 4, found_source[i]);
	}
	put(&gcc, "the PIPE clock's source, as it was found", P->gcc_pipe_source, found_pipe_source);
	put(&tcsr, "the reference clock's switch", 0, found_tcsr);
	/* the two power domains collapsed again, their status not waited for (the tree's qcom,no-status-check-on-disable) */
	for (unsigned i = 0; i < 2; i++) {
		(void)change(&gcc, i == 0 ? "the controller's power domain" : "the PHY's power domain", P->gcc_gdsc[i], 0, GDSC_COLLAPSE);
	}
	put(&gcc, "power domains' collapse votes", P->gcc_collapse_votes[0], found_collapses);
	put(&gcc, "RSCC's votes", P->gcc_rscc_vote[0], found_rscc);
	/* the pins as they were found */
	for (unsigned i = 0; i < 8; i++) {
		pin_drive(order[i], pins_found[i][1]);
		pin_configure(order[i], pins_found[i][0]);
	}
	/* the rails: their votes withdrawn, the last first -- unless the Bluetooth controller, the chip's other half, holds them
	 * (darwin_bt_uart_holds_chip): then they are its to put back, and this driver holds them no more */
	if (darwin_bt_uart_holds_chip()) {
		if (rails_voted != 0) {
			say("pcie: the rails stay voted: the Bluetooth controller, the chip's other half, puts them back\n");
		}
	} else {
		for (unsigned i = rails_voted; i-- > 0;) {
			uint32_t address = rail[i] + 4, value = 0;
			char what[96];

			snprintf(what, sizeof(what), "the rail %s off", B->wifi.rail[i]);
			(void)rpmh(&address, &value, 1, what);
		}
	}
	rails_voted = 0;
	windows_set = false;
	found_sid[1] = 0;
	brought = false;
	say("pcie: PUT BACK: the endpoint in reset, the radio off, the votes withdrawn, the clocks and the power domains as they were "
	    "found%s\n", crm_map_left ? "; the CRM's hardware map is left (a cold reset gives it back)" : "");
}

/* When the run ends in order: what was brought up is put back, for the next kernel to start again. */
void
darwin_pcie_stop(void)
{
	lck_mtx_lock(&state_lock);
	if (brought && !keep) {
		put_back("the run is about to end");
	} else if (brought) {
		say("pcie: pcie_keep: the controller is left as the steps brought it up\n");
	}
	lck_mtx_unlock(&state_lock);
}

/* The same on a panic's way back to the loader: one processor, interrupts off, no lock, no sleep. */
void
darwin_pcie_quiesce(void)
{
	if (!brought || keep) {
		return;
	}
	leaving = true;
	new_from = ~0u;
	put_back("the kernel is on its way back to the loader");
}

static void
pcie_thread(__unused void *parameter, __unused wait_result_t result)
{
	uint32_t done = 0;
	uint64_t began = now_us();

	thread_began = began;

	lck_mtx_lock(&state_lock);
	/* the pool while the kernel's memory is in one piece (pool_taken(): at step 9 it was not, on the OnePlus 13) */
	if (last_step >= SPACE_STEP) {
		(void)pool_taken("as the thread starts");
	}
	for (step = 1; step <= last_step && !leaving; step++) {
		if (!steps[step - 1]()) {
			say("pcie: step %u: FAILED; the steps after it are not attempted (%s)\n", step, last_write);
			break;
		}
		say("pcie: step %u: done\n", step);
		done = step;
		if (step == CONTROLLER_STEPS) {
			/* (the controller's own steps, said here whatever the firmware's steps after it do) */
			say("pcie: THE RADIO'S PCIe CONTROLLER IS UP, steps 1 to %u: it stays until the run ends%s\n", step,
			    keep ? " and after (pcie_keep=1)" : ", and is then put back");
		}
		if (step == FIRMWARE_STEPS) {
			/* (... and its firmware's) */
			say("pcie: THE RADIO IS UP: its controller (steps 1 to %u) and its firmware (steps %u and %u)\n", CONTROLLER_STEPS,
			    CONTROLLER_STEPS + 1, FIRMWARE_STEPS);
		}
		if (step == ROUTER_STEPS) {
			/* (... and the kernel's talking to it) */
			say("pcie: THE FIRMWARE IS THE KERNEL'S TO TALK TO: the QRTR over its channels is the kernel's router (step %u), and its "
			    "service answers the QMI helpers\n", step);
		}
	}
	if (done < SPACE_STEP && space.held != 0) {
		pool_released();
	}
	new_from = STEPS + 1;
	say("pcie: over after step %u of %u, %llu ms after the kernel began on it; %s\n", done, last_step, (now_us() - began) / 1000,
	    last_write);
	if (done == STEPS) {
		say("pcie: THE RADIO'S DRIVER IS UP: the controller (steps 1 to %u), the firmware (steps %u to %u), the kernel's talking to "
		    "it (%u) and the exchange before its driver (%u), and Linux's ath12k on all of that (step %u)\n", CONTROLLER_STEPS,
		    CONTROLLER_STEPS + 1, FIRMWARE_STEPS, ROUTER_STEPS, EXCHANGE_STEPS, done);
	}
	lck_mtx_unlock(&state_lock);
	thread_terminate(current_thread());
}

/* Called while the system starts (bsd/dev/board/drivers.c), after the other users of RPMh and of the mailbox. */
void
darwin_pcie_init(void)
{
	thread_t thread;

	B = darwin_board();
	if (!PE_parse_boot_argn("pcie_step", &last_step, sizeof(last_step)) || last_step == 0) {
		return;
	}
	darwin_bt_uart_chip_held_by(chip_held);        /* (one chip, two drivers: the Bluetooth's driver asks this before it unvotes) */
	if (!darwin_board_has(DARWIN_HAS_WIFI_WCN7850) || P->parf == 0 || P->phy == 0 || P->dm_core == 0 || P->elbi == 0 ||
	    P->iatu == 0 || P->conf == 0 || P->sm == 0 || P->crm == 0 || P->tcsr == 0 || P->gcc_clock_count == 0 || P->gcc_source_count == 0 ||
	    P->gcc_reset_count == 0 || P->phy_count == 0 || P->sm_count == 0 || P->dma[0] == 0 || P->dma[1] == 0 || P->sid[0] == 0 ||
	    P->sid[1] == 0 || B->wifi.rail_count == 0 || B->wifi.pdc_count == 0) {
		printf("pcie: pcie_step=N is for a radio on the SoC's first PCIe controller: this board's files do not say of one "
		    "(the feature \"wifi-wcn7850\", pcie { } in the SoC file, the rails and the pdc messages in wifi { })\n");
		return;
	}
	if (B->clocks.gcc == 0 || B->pins.tlmm == 0 || B->rpmh.cmd_db == 0 || B->rpmh.rsc == 0 || B->ipc.aoss == 0 || B->ipc.ipcc == 0 ||
	    B->smmu.apps == 0 || B->smmu.wifi_stream[0] == 0) {
		printf("pcie: disabled: the SoC file does not say where the clock controller, the pins, RPMh, the way to the always-on "
		    "processor and the SMMU are (clocks { }, pins { }, rpmh { }, ipc { }, smmu { } wifi-stream)\n");
		return;
	}
	if (last_step > STEPS) {
		last_step = STEPS;
	}
	{
		uint32_t on = 0;

		keep = PE_parse_boot_argn("pcie_keep", &on, sizeof(on)) && on != 0;
	}
	new_from = 1;
	PE_parse_boot_argn("pcie_new", &new_from, sizeof(new_from));
	PE_parse_boot_argn("pcie_pause", &pause_ms, sizeof(pause_ms));
	PE_parse_boot_argn("wifi_rev", &radio_rev_asked, sizeof(radio_rev_asked));
	if (radio_rev_asked != 0 && radio_rev_asked != 10 && radio_rev_asked != 20) {
		printf("pcie: wifi_rev=%u is 10 (the WCN7850's first revision), 20 (its second), or absent (by the chip's second aperture)\n",
		    radio_rev_asked);
		radio_rev_asked = 0;
	}
	radio_files_of(false);
	gcc.phys = B->clocks.gcc;
	tcsr.phys = P->tcsr;
	parf.phys = P->parf;
	phy.phys = P->phy;
	dm.phys = P->dm_core;
	elbi.phys = P->elbi;
	iatu.phys = P->iatu;
	conf.phys = P->conf;
	sm.phys = P->sm;
	crm.phys = P->crm;
	aoss.phys = B->ipc.aoss;
	ipcc.phys = B->ipc.ipcc;
	rsc.phys = B->rpmh.rsc;
	tlmm.phys = B->pins.tlmm;
	pin_enable = B->wifi.pin[0];
	pin_sw_ctrl = B->wifi.pin[2];
	pin_sw_cx = B->wifi.sw_ctrl_cx;
	pin_perst = B->wifi.perst;
	pin_clkreq = B->wifi.clkreq_pin;
	pin_wake = B->wifi.wake;
	pin_sol_host = B->wifi.sol[0];
	pin_sol_dev = B->wifi.sol[1];
	const unsigned *order = pins_in_order();

	for (unsigned i = 0; i < 8; i++) {
		if (order[i] > 255) {
			printf("pcie: disabled: wifi { } does not name the radio's %s\n", i == 0 ? "sw-ctrl pin" : i == 1 ?
			    "coexistence sw-ctrl pin" : i == 2 || i == 3 ? "SOL pins" : i == 4 ? "reset" : i == 5 ? "clock request pin" :
			    i == 6 ? "wake pin" : "enable pin");
			return;
		}
		for (unsigned j = 0; j < i; j++) {
			if (order[j] == order[i]) {
				printf("pcie: disabled: wifi { } names pin %u twice\n", order[i]);
				return;
			}
		}
	}
	need(&tlmm);
	tlmm_at = tlmm.base;
	db = ml_io_map_wcomb(B->rpmh.cmd_db, B->rpmh.cmd_db_size);
	say("pcie: steps up to %u; those from %u on are new and wait %u ms after each announcement\n", last_step, new_from, pause_ms);
	if (kernel_thread_start(pcie_thread, NULL, &thread) != KERN_SUCCESS) {
		printf("pcie: no thread: the controller is not brought up\n");
		return;
	}
	thread_deallocate(thread);
}
