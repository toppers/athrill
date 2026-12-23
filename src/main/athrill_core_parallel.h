#ifndef ATHRILL_CORE_PARALLEL_H
#define ATHRILL_CORE_PARALLEL_H

/*
 * Several cores of one machine, each in a thread of its own: an option, for
 * programs that shall meet what really happens at the same time. Two runs are
 * not the same. athrill_core_scheduler.h has the cores in one thread.
 *
 * A round has the same meaning as there: every core runs up to the same end.
 * It is made of phases. In a parallel one the cores run at the same time, each
 * until the end or an instruction that must not run beside other cores: an
 * access to a device, or one that changes another core's state. Then all
 * threads stand still, and the core that is furthest behind does its
 * instruction alone. So the devices and the target see one thread at a time
 * and a time that does not go back.
 */
#include "athrill_core_scheduler.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
	AthrillCoreSchedulerOps alone;		/* the other cores stand still */
	/* The other cores may run: ends with CpuBatchEnd_ORDER before an instruction that is not for that. */
	Std_ReturnType (*run_parallel)(CoreIdType id, uint64 max_clocks, uint64 *clock, uint64 *executed,
		CpuBatchEndType *end);
} AthrillCoreParallelOps;

typedef struct AthrillCoreParallelTag AthrillCoreParallel;

/* A thread for each core but the first, which runs in the caller's. NULL: there is no thread to be had. */
AthrillCoreParallel *athrill_core_parallel_create(uint32 core_num, const AthrillCoreParallelOps *ops);
void athrill_core_parallel_destroy(AthrillCoreParallel *parallel);

/* As athrill_core_scheduler_round() */
Std_ReturnType athrill_core_parallel_round(AthrillCoreParallel *parallel, AthrillCoreScheduler *scheduler,
	uint64 budget, uint64 *clock, std_bool *halted, CoreIdType *id);

#ifdef __cplusplus
}
#endif

#endif /* ATHRILL_CORE_PARALLEL_H */
