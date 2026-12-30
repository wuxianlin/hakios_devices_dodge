/*
 * The GPU kept for the system to draw with: the service's questions (darwin_gpu_*, sys/board/gpu.h) to the driver that kept the
 * GPU (gpu_dispatch.h).  Until one gives its answers, and after they are taken back, there is no GPU for the system: a buffer is
 * given no address, nothing is submitted, nothing is done.
 *
 * (The port on the common kernel's tree's gpu_dispatch.c, under this branch's names and with this branch's questions: the
 * A660's answers were these functions themselves until the dispatch took their names -- the eleventh patch of kernel/series
 * renames them a660_* and has the driver give them --, and the Adreno 830's (adreno8_service.c) give their own.)
 */
#include <stddef.h>
#include <string.h>

#include "gpu_dispatch.h"

static const struct darwin_gpu_ops *gpu_ops;

void
darwin_gpu_ops_set(const struct darwin_gpu_ops *ops)
{
	gpu_ops = ops;
}

bool
darwin_gpu_ready(void)
{
	return gpu_ops != NULL && gpu_ops->ready();
}

bool
darwin_gpu_parameter(uint32_t which, uint64_t *value)
{
	return gpu_ops != NULL && gpu_ops->parameter(which, value);
}

uint64_t
darwin_gpu_address(uint64_t size)
{
	return gpu_ops != NULL ? gpu_ops->address(size) : 0;
}

void
darwin_gpu_address_free(uint64_t address, uint64_t size)
{
	if (gpu_ops != NULL) {
		gpu_ops->address_free(address, size);
	}
}

void
darwin_gpu_space(uint64_t *used, uint32_t *live, uint64_t *largest, unsigned *holes, unsigned *most, uint64_t *lost,
    uint32_t *refused)
{
	if (gpu_ops != NULL) {
		gpu_ops->space(used, live, largest, holes, most, lost, refused);
		return;
	}
	*used = *largest = *lost = 0;
	*live = *holes = *most = *refused = 0;
}

bool
darwin_gpu_map(uint64_t address, uint64_t phys, bool read_only)
{
	return gpu_ops != NULL && gpu_ops->map(address, phys, read_only);
}

void
darwin_gpu_mapped(void)
{
	if (gpu_ops != NULL) {
		gpu_ops->mapped();
	}
}

bool
darwin_gpu_unmap(uint64_t address, uint64_t size)
{
	return gpu_ops != NULL && gpu_ops->unmap(address, size);
}

void
darwin_gpu_to_memory(void *start, uint64_t size)
{
	if (gpu_ops != NULL) {
		gpu_ops->to_memory(start, size);
	}
}

uint32_t
darwin_gpu_submit(const uint64_t *addresses, const uint32_t *words, uint32_t count)
{
	return gpu_ops != NULL ? gpu_ops->submit(addresses, words, count) : 0;
}

bool
darwin_gpu_done(uint32_t fence)
{
	return gpu_ops != NULL && gpu_ops->done(fence);
}

uint32_t
darwin_gpu_last(void)
{
	return gpu_ops != NULL ? gpu_ops->last() : 0;
}

void
darwin_gpu_worked(uint64_t *microseconds, uint32_t *submissions, uint32_t by[7])
{
	if (gpu_ops != NULL) {
		gpu_ops->worked(microseconds, submissions, by);
	} else {
		*microseconds = 0;
		*submissions = 0;
		for (unsigned i = 0; i < 7; i++) {
			by[i] = 0;
		}
	}
}

void
darwin_gpu_ib(uint64_t ib[2])
{
	if (gpu_ops != NULL && gpu_ops->ib != NULL) {
		gpu_ops->ib(ib);
	} else {
		ib[0] = ib[1] = 0;                  /* (a driver that says nothing of it: nowhere) */
	}
}

void
darwin_gpu_report(const char *why)
{
	if (gpu_ops != NULL) {
		gpu_ops->report(why);
	}
}

bool
darwin_gpu_recover(void)
{
	return gpu_ops != NULL && gpu_ops->recover();
}

void
darwin_gpu_stop(void)
{
	if (gpu_ops != NULL) {
		gpu_ops->stop();
	}
}

/* Whether the driver can say which submission the GPU retired last, and then which (gpu_dispatch.h `retired`). */
bool
darwin_gpu_retired(uint32_t *timestamp)
{
	if (gpu_ops == NULL || gpu_ops->retired == NULL) {
		return false;
	}
	return gpu_ops->retired(timestamp);
}

/* How many submissions may be outstanding at once; 0: the driver does not say (gpu_dispatch.h `depth`). */
uint32_t
darwin_gpu_depth(void)
{
	return gpu_ops != NULL && gpu_ops->depth != NULL ? gpu_ops->depth() : 0;
}

/* The most command buffers one submission takes; 0: the driver does not say (gpu_dispatch.h `submit_cmds`). */
uint32_t
darwin_gpu_submit_cmds(void)
{
	return gpu_ops != NULL && gpu_ops->submit_cmds != NULL ? gpu_ops->submit_cmds() : 0;
}
