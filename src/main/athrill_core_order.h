#ifndef ATHRILL_CORE_ORDER_H
#define ATHRILL_CORE_ORDER_H

/*
 * Which core comes next: common to the cores in one thread
 * (athrill_core_scheduler.c) and in threads of their own
 * (athrill_core_parallel.c), and for these two only.
 */
#include "athrill_core_scheduler.h"

#define ATHRILL_NO_CORE ATHRILL_CORE_SCHEDULER_CORES_MAX
#define ATHRILL_CLOCK_NEVER (~(uint64)0U)

static inline std_bool athrill_core_runs(const AthrillCoreSchedulerOps *ops, uint32 id)
{
	return !ops->is_halt((CoreIdType)id) || ops->is_woken((CoreIdType)id);
}

/* A halted core goes on at the clock at which something wakes it, not at the one at which it stopped. */
static inline void athrill_core_wake(AthrillCoreScheduler *scheduler, const AthrillCoreSchedulerOps *ops, uint64 now)
{
	uint32 i;

	for (i = 0U; i < scheduler->core_num; i++) {
		if (!scheduler->sleeps[i] || !ops->is_woken((CoreIdType)i)) {
			continue;
		}
		scheduler->sleeps[i] = FALSE;
		if (scheduler->next[i] < now) {
			scheduler->next[i] = now;
		}
	}
}

/* The running core that is furthest behind, the first of several; ATHRILL_NO_CORE: all are halted */
static inline uint32 athrill_core_find_first(const AthrillCoreScheduler *scheduler, const AthrillCoreSchedulerOps *ops)
{
	uint32 first = ATHRILL_NO_CORE;
	uint32 i;

	for (i = 0U; i < scheduler->core_num; i++) {
		if (athrill_core_runs(ops, i) && ((first == ATHRILL_NO_CORE) || (scheduler->next[i] < scheduler->next[first]))) {
			first = i;
		}
	}
	return first;
}

/*
 * The last clock at which the core is not ahead of another running one. At the
 * same clock the cores come in the order of their numbers.
 */
static inline uint64 athrill_core_order_limit(const AthrillCoreScheduler *scheduler, const AthrillCoreSchedulerOps *ops,
	uint32 id)
{
	uint64 limit = ATHRILL_CLOCK_NEVER;
	uint64 last;
	uint32 i;

	for (i = 0U; i < scheduler->core_num; i++) {
		if ((i == id) || !athrill_core_runs(ops, i)) {
			continue;
		}
		last = (i < id) ? (scheduler->next[i] - 1U) : scheduler->next[i];
		if (last < limit) {
			limit = last;
		}
	}
	return limit;
}

/* What the core waits for comes from another one: nothing changes before one runs that does not wait itself. */
static inline void athrill_core_skip_waiting(AthrillCoreScheduler *scheduler, const AthrillCoreSchedulerOps *ops,
	uint32 id, uint64 end)
{
	uint64 until = end;
	uint32 i;

	for (i = 0U; i < scheduler->core_num; i++) {
		if (athrill_core_runs(ops, i) && !scheduler->waits[i] && (scheduler->next[i] < until)) {
			until = scheduler->next[i];
		}
	}
	if (scheduler->next[id] < until) {
		scheduler->next[id] = until;
	}
}

/* The clock with which the next round begins: not after the end, even when all running cores are ahead of it */
static inline uint64 athrill_core_next_round(const AthrillCoreScheduler *scheduler, const AthrillCoreSchedulerOps *ops,
	uint64 now, uint64 end)
{
	uint32 first = athrill_core_find_first(scheduler, ops);
	uint64 next = now;
	uint32 i;

	if (first != ATHRILL_NO_CORE) {
		next = scheduler->next[first];
	}
	else {
		for (i = 0U; i < scheduler->core_num; i++) {
			if (scheduler->next[i] > next) {
				next = scheduler->next[i];
			}
		}
	}
	return (next < end) ? next : end;
}

#endif /* ATHRILL_CORE_ORDER_H */
