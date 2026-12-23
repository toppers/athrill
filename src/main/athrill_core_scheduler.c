#include "athrill_core_scheduler.h"

#define NO_CORE ATHRILL_CORE_SCHEDULER_CORES_MAX
#define NEVER (~(uint64)0U)

static std_bool runs(const AthrillCoreSchedulerOps *ops, uint32 id)
{
	return !ops->is_halt((CoreIdType)id) || ops->is_woken((CoreIdType)id);
}

/* A halted core goes on at the clock at which something wakes it, not at the one at which it stopped. */
static void wake(AthrillCoreScheduler *scheduler, const AthrillCoreSchedulerOps *ops, uint64 now)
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

/* The running core that is furthest behind, the first of several; NO_CORE: all are halted */
static uint32 find_first(const AthrillCoreScheduler *scheduler, const AthrillCoreSchedulerOps *ops)
{
	uint32 first = NO_CORE;
	uint32 i;

	for (i = 0U; i < scheduler->core_num; i++) {
		if (runs(ops, i) && ((first == NO_CORE) || (scheduler->next[i] < scheduler->next[first]))) {
			first = i;
		}
	}
	return first;
}

/*
 * The last clock at which the core is not ahead of another running one. At the
 * same clock the cores come in the order of their numbers.
 */
static uint64 order_limit(const AthrillCoreScheduler *scheduler, const AthrillCoreSchedulerOps *ops, uint32 id)
{
	uint64 limit = NEVER;
	uint64 last;
	uint32 i;

	for (i = 0U; i < scheduler->core_num; i++) {
		if ((i == id) || !runs(ops, i)) {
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
static void skip_waiting(AthrillCoreScheduler *scheduler, const AthrillCoreSchedulerOps *ops, uint32 id, uint64 end)
{
	uint64 until = end;
	uint32 i;

	for (i = 0U; i < scheduler->core_num; i++) {
		if (runs(ops, i) && !scheduler->waits[i] && (scheduler->next[i] < until)) {
			until = scheduler->next[i];
		}
	}
	if (scheduler->next[id] < until) {
		scheduler->next[id] = until;
	}
}

/* The clock with which the next round begins: not after the end, even when all running cores are ahead of it */
static uint64 next_round(const AthrillCoreScheduler *scheduler, const AthrillCoreSchedulerOps *ops, uint64 now, uint64 end)
{
	uint32 first = find_first(scheduler, ops);
	uint64 next = now;
	uint32 i;

	if (first != NO_CORE) {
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

Std_ReturnType athrill_core_scheduler_round(AthrillCoreScheduler *scheduler, const AthrillCoreSchedulerOps *ops,
	uint64 budget, uint64 *clock, std_bool *halted, CoreIdType *id)
{
	const uint64 now = *clock;
	const uint64 end = now + budget;
	CpuBatchEndType reason = CpuBatchEnd_CLOCKS;
	uint64 executed;
	uint32 first;
	Std_ReturnType err = STD_E_OK;

	wake(scheduler, ops, now);
	first = find_first(scheduler, ops);
	*halted = (first == NO_CORE);
	if (*halted) {
		return STD_E_OK;
	}
	while ((first != NO_CORE) && (scheduler->next[first] < end) && (reason != CpuBatchEnd_DEVICE)) {
		scheduler->waits[first] = FALSE;
		executed = 0U;
		*clock = scheduler->next[first] - 1U;		/* the target advances it before each instruction */
		err = ops->run((CoreIdType)first, end - scheduler->next[first], order_limit(scheduler, ops, first), clock,
			&executed, &reason);
		scheduler->next[first] += executed;
		scheduler->sleeps[first] = ops->is_halt((CoreIdType)first);
		if (err != STD_E_OK) {
			*id = (CoreIdType)first;
			break;
		}
		if (reason == CpuBatchEnd_WAIT) {
			scheduler->waits[first] = TRUE;
			skip_waiting(scheduler, ops, first, end);
		}
		wake(scheduler, ops, *clock + 1U);
		first = find_first(scheduler, ops);
	}
	*clock = next_round(scheduler, ops, now, end) - 1U;
	return err;
}
