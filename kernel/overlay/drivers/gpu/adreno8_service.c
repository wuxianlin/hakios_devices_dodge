/*
 * The Adreno 830 kept for the system to draw with: the old tree's service (its hakios.gpu_dispatch.c, over the external buffers
 * and the one HWSCHED context) as this kernel's answers to the service of drivers/iokit/BoardGPU.cpp, which asks darwin_gpu_* of
 * whichever driver kept a GPU (gpu_dispatch.h).  Step 23 of the ladder (adreno8_step_service, below) starts it; the loader's
 * return stops it (adreno8_service_stop, from darwin_adreno8_stop).
 *
 * What this kernel's user client does otherwise than the old tree's, and what is done about it here:
 *   - of itself it takes a wait of a second or more that came to nothing for a core that has stopped answering, where the old
 *     tree's waited for the timestamp it retired last to stand still for 30 s (a submission may run for seconds): the timestamp
 *     is answered here (retired), and the service keeps the old tree's rule by it;
 *   - of itself it does not wait for room among the outstanding submissions, and brings up to 128 command buffers where the
 *     context takes 82: so the depth is answered here (depth), and the service waits for the oldest of them first, with its own
 *     lock let go.  The wait here stays, patient (the context's own is two seconds, and its failing is for good), for a queue
 *     that is full all the same when the submission comes.  More buffers than the context takes are refused here, before the
 *     context hears of them; and the most is answered here too (submit_cmds), that the service refuses them first;
 *   - it asks at any time what the GPU worked (darwin_gpu_worked): the firmware's notices of finished work are drained first;
 *   - it lets a buffer's memory go without unmapping it only when the GPU is not ready, and keeps it while nothing is done: so
 *     once started, this answers "ready" until the run ends, and a GPU that failed answers "not done" (darwin_gpu_done).  The
 *     old tree's user client kept such a memory by itself.
 * Not here, as not in the old tree: recovery (darwin_gpu_recover answers no), and the statistics of the address space
 * (darwin_gpu_space answers zeros).
 */
#include "adreno8_private.h"
#include "adreno8_bo_private.h"
#include "adreno8_context_private.h"
#include "adreno8_hwsched_private.h"
#include "adreno8_memory_private.h"
#include "gpu_dispatch.h"

extern uint32_t gpu_va, gpu_log;            /* the service's own (drivers/iokit/BoardGPU.cpp), defined with the A660's driver */
extern void DarwinGPUStart(void);
extern void DarwinGPUStop(void);

#define SERVICE_ROOM_MS       5000            /* how long the oldest of the outstanding submissions is given to finish */

static bool service_on;                      /* started (step 23), and not stopped: the GPU is the system's */
static bool service_started;                 /* and the service of BoardGPU.cpp was told to start */

/* Ready until the run ends, after a failure too (the head of this file). */
static bool
ready(void)
{
	return service_on;
}

/* What the GPU is, as the old tree's service said it (the vendor's gen8_0_1): data, no register is read. */
static bool
parameter(uint32_t which, uint64_t *value)
{
	if (value == NULL) {
		return false;
	}
	switch (which) {
	case 0x01: *value = 830; break;                   /* GPU_ID */
	case 0x02: *value = 0xc00000; break;              /* GMEM_SIZE */
	case 0x03: *value = 0x44050001; break;            /* CHIP_ID */
	case 0x04: *value = adreno8_gx_count != 0 ? adreno8_gx_hz[adreno8_gx_count - 1] : 0; break;   /* MAX_FREQ: the fastest of the table */
	case 0x05: *value = mach_absolute_time(); break;  /* TIMESTAMP: what the core's counters are read against */
	case 0x06: *value = 0x04000000; break;            /* GMEM_BASE: the GPU setup's */
	case 0x07: *value = 1; break;                     /* PRIORITIES: one ring */
	case 0x08:                                        /* PP_PGTABLE */
	case 0x09:                                        /* FAULTS: an unhealthy GPU is refused above */
	case 0x0a:                                        /* SUSPENDS: no suspend */
	case 0x11: *value = 0; break;                     /* RAYTRACING: none */
	case 0x10: *value = 16; break;                    /* HIGHEST_BANK_BIT: the vendor's gen8_0_1 */
	case 0x14: *value = 0x1fffffffff000ull; break;    /* UCHE_TRAP_BASE: the GPU setup's */
	default: return false;
	}
	return true;
}

static uint64_t
address(uint64_t size)
{
	return adreno8_bo_reserve(size);
}

static void
address_free(uint64_t address, uint64_t size)
{
	(void)adreno8_bo_release(address, size);
}

/* One address space for every client, placed as it comes: there are no statistics of it to give. */
static void
space(uint64_t *used, uint32_t *live, uint64_t *largest, unsigned *holes, unsigned *most, uint64_t *lost, uint32_t *refused)
{
	*used = *largest = *lost = 0;
	*live = *holes = *most = *refused = 0;
}

static bool
map(uint64_t address, uint64_t phys, bool read_only)
{
	return adreno8_bo_map(address, phys, read_only);
}

static void
mapped(void)
{
	(void)adreno8_bo_commit();
}

static bool
unmap(uint64_t address, uint64_t size)
{
	return adreno8_bo_unmap(address, size);
}

static void
to_memory(void *start, uint64_t size)
{
	adreno8_to_memory((vm_offset_t)start, size);    /* (a cache's cleaning only: the first publication runs outside the service's lock) */
}

/* With as many submissions outstanding as the context takes, the oldest retires first.  The old user client waited for that with
 * its lock let go; this one does not wait, and the context's own wait fails for good: so the wait is here.  False when the time
 * is over, or the context is no longer one to submit to.
 * The service waits first, and with its lock let go, by `depth` below (BoardGPU.cpp submit): this one is for a queue that is full
 * all the same when the submission comes, and keeps the context's own two seconds from being what a full queue meets. */
static bool
room(void)
{
	uint32_t depth = adreno8_context_depth();
	uint64_t began = mach_absolute_time(), elapsed;

	while (adreno8_context_last() >= depth && !adreno8_context_done(adreno8_context_last() - depth + 1)) {
		if (!adreno8_context_live()) {
			return false;
		}
		absolutetime_to_nanoseconds(mach_absolute_time() - began, &elapsed);
		if (elapsed >= (uint64_t)SERVICE_ROOM_MS * 1000000ull) {
			adreno8_say("adreno8: the oldest of %u submissions outstanding is not done in %u ms: the next is not taken\n", depth,
			    SERVICE_ROOM_MS);
			return false;
		}
		adreno8_sleep_us(200);
	}
	return true;
}

/* The timestamp the GPU retired last (adreno8_context_retired): what the service's rule for a core that has stopped answering
 * goes by (gpu_dispatch.h `retired`). */
static bool
retired(uint32_t *timestamp)
{
	*timestamp = adreno8_context_retired();
	return true;
}

/* How many submissions may be outstanding at once (adreno8_context_depth): the service waits for room among so many before it
 * asks for a submission, with its lock let go (gpu_dispatch.h `depth`). */
static uint32_t
depth(void)
{
	return adreno8_context_depth();
}

/* How many command buffers one submission takes here: the service refuses more before anything else (it brought up to 128). */
static uint32_t
submit_cmds(void)
{
	return ADRENO8_CONTEXT_MAX_IBS;
}

static uint32_t
submit(const uint64_t *addresses, const uint32_t *words, uint32_t count)
{
	if (!service_on || !adreno8_bo_ready()) {
		return 0;
	}
	if (count > ADRENO8_CONTEXT_MAX_IBS) {
		/* (refused here: the context refuses more by failing for good) */
		adreno8_say("adreno8: a submission of %u command buffers, where the context takes %u: not taken\n", count,
		    ADRENO8_CONTEXT_MAX_IBS);
		return 0;
	}
	if (!room()) {
		return 0;
	}
	adreno8_speed_tick();
	return adreno8_context_submit(addresses, words, count);
}

/*
 * A fence of 0 names no submission: done.  The old tree's service asked only of a buffer's real fence (AnnibaleGPU.cpp:
 * "fence != 0 && gpuWait(...)"), and the old backend answered "not done" of 0; this kernel's service asks of a buffer that no
 * submission has named yet -- a new one's CPU_PREP (BoardGPU.cpp: b->fence is 0 until a submission names the buffer), as the
 * A660's answers "done" -- so with the old answer a new buffer's CPU_PREP of a second's patience waited its second out, and
 * the service took that for a core that had stopped ("no answer", every boot: IOS26-M01..M03, 2026-11-26; the core had retired
 * everything: "given to 7, the core retired 7").
 */
static bool
done(uint32_t fence)
{
	return fence == 0 || (service_on && adreno8_bo_ready() && adreno8_context_done(fence));
}

static uint32_t
last(void)
{
	return adreno8_context_last();
}

/* Whether the GPU is the system's (the service is on): adreno8.c's watch asks before it says what the GPU has done. */
bool
adreno8_service_on(void)
{
	return service_on;
}

/*
 * For the log: the end of a line of adreno8.c's watch (the "alive" lines after the last step), saying what the GPU was given
 * and has retired since the service started -- where a submission the core never finishes shows, a second at a time:
 * "given" the last timestamp handed out, "the core retired" the one the core wrote last at its end of pipe, "read of" how far
 * the GMU has read the context queue, "on the core" the time of every submission retired (the firmware's TS_RETIRE notices),
 * and the speed voted last.  Nothing is said when the service is not on.  Read only: it may run beside the service's callers.
 */
void
adreno8_service_say(void)
{
	uint32_t last, eop, read, write, mhz = 0, changes = 0;

	if (!service_on) {
		return;
	}
	adreno8_context_status(&last, &eop, &read, &write);
	adreno8_speed_state(&mhz, &changes);
	adreno8_say("; the GPU: given %u, the core retired %u, the queue read %u of %u, on the core %llu us in all, the vote %u MHz (%u changes)",
	    last, eop, read, write, adreno8_retired_total * 10 / 192, mhz, changes);
}

static void
worked(uint64_t *microseconds, uint32_t *submissions, uint32_t by[7])
{
	(void)adreno8_hfi_poll();                        /* the notices of finished work come by the queues: drained first */
	adreno8_hfi_worked(microseconds, submissions, by);
}

/* Both of the service's callers say that execution failed: a wait that came to nothing, a submission not taken.  The buffers are
 * closed (nothing more is given; their memory stays until the run ends, as the head of this file says). */
static void
report(const char *why)
{
	uint32_t last, eop, read, write, mhz = 0, changes = 0;

	/* (what the GPU stood at, and the GMU's own last look: the two say whether the core stood still or was not given) */
	adreno8_context_status(&last, &eop, &read, &write);
	adreno8_speed_state(&mhz, &changes);
	adreno8_say("adreno8: the service says \"%s\": given to %u, the core retired %u, the queue read %u of %u, on the core %llu us in all, "
	    "the vote %u MHz (%u changes), the GPU's fault %u\n", why, last, eop, read, write, adreno8_retired_total * 10 / 192, mhz, changes,
	    (unsigned)adreno8_gpu_faulted());
	/* (as K90's annibale_gpu_report: the queues are tended for up to three seconds, that the GMU's own report of a hang
	 * -- HFI 150, which prints the message and reads the 3D core's registers -- has time to come; then the core's
	 * registers once more, in case none did) */
	for (unsigned i = 0; i < 30 && adreno8_hfi_poll(); i++) {
		adreno8_sleep_us(100000);
	}
	adreno8_gpu_hang_dump();
	(void)adreno8_step_last_look();
	adreno8_bo_stop();
}

static bool
recover(void)
{
	return false;                                    /* (the old tree's had no way back either: nothing more is given in this run) */
}

/* The run is ending, under the service's lock: nothing more is asked through these. */
static void
stop(void)
{
	darwin_gpu_ops_set(NULL);
	if (adreno8_bo_ready()) {
		(void)adreno8_context_close();
	}
	adreno8_bo_stop();
	service_on = false;
}

static const struct darwin_gpu_ops adreno8_gpu_ops = {
	.ready = ready,
	.parameter = parameter,
	.address = address,
	.address_free = address_free,
	.space = space,
	.map = map,
	.mapped = mapped,
	.unmap = unmap,
	.to_memory = to_memory,
	.submit = submit,
	.done = done,
	.last = last,
	.worked = worked,
	.report = report,
	.recover = recover,
	.stop = stop,
	.retired = retired,
	.depth = depth,
	.submit_cmds = submit_cmds,
};

/* 23: the GPU kept for the system to draw with, as the old tree's step had it: the external buffers on, the service told of
 * this driver's answers, the service started. */
bool
adreno8_step_service(void)
{
	if (!adreno8_gpu8_keep || adreno8_gpu8_return) {
		adreno8_say("adreno8: %u: the service needs adreno8_keep=1 and no adreno8_return=1: the GPU stays up for the system\n",
		    adreno8_step);
		return false;
	}
	if (!adreno8_bo_enable()) {
		adreno8_say("adreno8: %u: the external buffers were refused: there is no service\n", adreno8_step);
		return false;
	}
	gpu_va = 0;                                      /* (one address space for every client: nothing to describe, gpu_va=0) */
	PE_parse_boot_argn("gpu_log", &gpu_log, sizeof(gpu_log));
	service_on = true;
	darwin_gpu_ops_set(&adreno8_gpu_ops);
	DarwinGPUStart();                                /* (it says itself if it cannot start) */
	service_started = true;
	adreno8_say("adreno8: DarwinGPU registered with A830 BOs and standard HWSCHED submission\n");
	return true;
}

/* The run is ending (darwin_adreno8_stop): the service's end, taken under its own lock (BoardGPU.cpp: nobody is in the middle
 * of anything when the GPU goes). */
void
adreno8_service_stop(void)
{
	if (service_started) {
		service_started = false;
		DarwinGPUStop();                             /* which asks this driver's stop(), above */
	}
	service_on = false;
}
