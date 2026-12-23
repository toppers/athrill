#ifndef ATHRILL_CORE_SCHEDULER_H
#define ATHRILL_CORE_SCHEDULER_H

/*
 * Several cores of one machine in one thread, many instructions at a time.
 *
 * Each core has a clock of its own. In a round every core runs up to the same
 * end, the one that is furthest behind first, for as long as it can: other
 * cores see its writes to memory late, by a round at most. What has to happen
 * in the order of the clocks (accesses to devices, reads of a common counter)
 * is done only by a core that no other one is behind; the target stops a core
 * before such an instruction, and it goes on when it is its turn again. So the
 * devices never see the time go back, and the order does not depend on the
 * host: every run is the same.
 */
#include "std_types.h"
#include "std_errno.h"
#include "std_cpu_ops.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ATHRILL_CORE_SCHEDULER_CORES_MAX 16U

typedef struct {
	Std_ReturnType (*run)(CoreIdType id, uint64 max_clocks, uint64 order_limit, uint64 *clock, uint64 *executed,
		CpuBatchEndType *end);
	std_bool (*is_halt)(CoreIdType id);
	std_bool (*is_woken)(CoreIdType id);
} AthrillCoreSchedulerOps;

typedef struct {
	uint32 core_num;
	uint64 next[ATHRILL_CORE_SCHEDULER_CORES_MAX];		/* the clock of the core's next instruction */
	std_bool sleeps[ATHRILL_CORE_SCHEDULER_CORES_MAX];	/* halted in its last run, and not woken since */
	std_bool waits[ATHRILL_CORE_SCHEDULER_CORES_MAX];	/* its last run ended with CpuBatchEnd_WAIT */
} AthrillCoreScheduler;

/*
 * A round from *clock on, up to budget clocks; *clock is the last one that all
 * cores have done when it is over. It ends early after an access to a device.
 * *halted: all cores were halted, so nothing ran and *clock is the same. An
 * error is the one of the core *id.
 */
Std_ReturnType athrill_core_scheduler_round(AthrillCoreScheduler *scheduler, const AthrillCoreSchedulerOps *ops,
	uint64 budget, uint64 *clock, std_bool *halted, CoreIdType *id);

#ifdef __cplusplus
}
#endif

#endif /* ATHRILL_CORE_SCHEDULER_H */
