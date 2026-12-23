#include "athrill_core_order.h"

Std_ReturnType athrill_core_scheduler_round(AthrillCoreScheduler *scheduler, const AthrillCoreSchedulerOps *ops,
	uint64 budget, uint64 *clock, std_bool *halted, CoreIdType *id)
{
	const uint64 now = *clock;
	const uint64 end = now + budget;
	CpuBatchEndType reason = CpuBatchEnd_CLOCKS;
	uint64 executed;
	uint32 first;
	Std_ReturnType err = STD_E_OK;

	athrill_core_wake(scheduler, ops, now);
	first = athrill_core_find_first(scheduler, ops);
	*halted = (first == ATHRILL_NO_CORE);
	if (*halted) {
		return STD_E_OK;
	}
	while ((first != ATHRILL_NO_CORE) && (scheduler->next[first] < end) && (reason != CpuBatchEnd_DEVICE)) {
		scheduler->waits[first] = FALSE;
		executed = 0U;
		*clock = scheduler->next[first] - 1U;		/* the target advances it before each instruction */
		err = ops->run((CoreIdType)first, end - scheduler->next[first], athrill_core_order_limit(scheduler, ops, first), clock,
			&executed, &reason);
		scheduler->next[first] += executed;
		scheduler->sleeps[first] = ops->is_halt((CoreIdType)first);
		if (err != STD_E_OK) {
			*id = (CoreIdType)first;
			break;
		}
		if (reason == CpuBatchEnd_WAIT) {
			scheduler->waits[first] = TRUE;
			athrill_core_skip_waiting(scheduler, ops, first, end);
		}
		athrill_core_wake(scheduler, ops, *clock + 1U);
		first = athrill_core_find_first(scheduler, ops);
	}
	*clock = athrill_core_next_round(scheduler, ops, now, end) - 1U;
	return err;
}
