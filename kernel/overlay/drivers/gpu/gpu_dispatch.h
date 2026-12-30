/*
 * The GPU kept for the system to draw with.  The service (drivers/iokit/BoardGPU.cpp) asks darwin_gpu_* (sys/board/gpu.h) of
 * whichever driver kept a GPU: each names its answers in one of these and gives it before the service starts
 * (darwin_gpu_ops_set), and takes it back when the GPU is given back.  Without one, every answer is "there is no GPU".
 * One caller at a time, as the service's own lock has it.
 *
 * (The port on the common kernel's tree's gpu_dispatch.h, with the two answers that branch's service asks and the common's did
 * not -- ib, where a submission that does not come back is -- and without the three the common's service asks for a hang it
 * reports itself: retired, depth and submit_cmds are kept, for they are what the Adreno 830's driver answers and the service
 * may yet ask.)
 */
#ifndef DARWIN_GPU_DISPATCH_H
#define DARWIN_GPU_DISPATCH_H

#include <stdbool.h>
#include <stdint.h>

struct darwin_gpu_ops {
	bool (*ready)(void);
	bool (*parameter)(uint32_t which, uint64_t *value);
	uint64_t (*address)(uint64_t size);
	void (*address_free)(uint64_t address, uint64_t size);
	void (*space)(uint64_t *used, uint32_t *live, uint64_t *largest, unsigned *holes, unsigned *most, uint64_t *lost,
	    uint32_t *refused);
	bool (*map)(uint64_t address, uint64_t phys, bool read_only);
	void (*mapped)(void);
	bool (*unmap)(uint64_t address, uint64_t size);
	void (*to_memory)(void *start, uint64_t size);
	uint32_t (*submit)(const uint64_t *addresses, const uint32_t *words, uint32_t count);
	bool (*done)(uint32_t fence);
	uint32_t (*last)(void);
	void (*worked)(uint64_t *microseconds, uint32_t *submissions, uint32_t by[7]);
	void (*ib)(uint64_t ib[2]);          /* NULL: the driver says nowhere */
	void (*report)(const char *why);
	bool (*recover)(void);
	void (*stop)(void);
	/*
	 * Answers a driver may leave out (NULL).  What the service does without one is what it did before the answer existed, so a
	 * driver that gives none of them is asked as it always was.
	 *  - retired:  the timestamp the GPU retired last, which the driver fills in and answers true for (darwin_gpu_retired
	 *    answers false for a driver that has none).  A service that reports a GPU that has stopped answering by it: one whose
	 *    timestamp stood still for 30 s across the waits of a second or more that came to nothing.  Without the answer any such
	 *    wait is taken for a GPU that has stopped.
	 *  - depth:  how many submissions may be outstanding at once.  With that many outstanding the oldest retires first, and the
	 *    service waits for that before it asks for a submission, with its own lock let go meanwhile.  Without the answer (0) none
	 *    is waited for.
	 *  - submit_cmds:  the most command buffers one submission takes.  The service refuses more before anything else is done for
	 *    them, as the request that is not allowed.  Without the answer the service's own limit stands.
	 */
	bool (*retired)(uint32_t *timestamp);
	uint32_t (*depth)(void);
	uint32_t (*submit_cmds)(void);
};

void darwin_gpu_ops_set(const struct darwin_gpu_ops *ops);

#endif /* DARWIN_GPU_DISPATCH_H */
