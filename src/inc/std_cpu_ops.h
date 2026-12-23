#ifndef _STD_CPU_OPS_H_
#define _STD_CPU_OPS_H_

#include "std_types.h"
#include "std_errno.h"
#include "cpu_config_ops.h"

extern void cpu_init(void);
extern void cpu_reset(CoreIdType core_id);
extern void cpu_illegal_opcode_trap(CoreIdType core_id);
extern void cpu_set_current_core(CoreIdType core_id);
extern Std_ReturnType cpu_supply_clock(CoreIdType core_id);
extern std_bool cpu_is_halt(CoreIdType core_id);
extern std_bool cpu_is_halt_all(void);
extern void cpu_mpu_construct_containers(CoreIdType core_id);
extern std_bool cpu_illegal_access(CoreIdType core_id);
/*
 * Batched execution (targets that define ATHRILL_TARGET_BATCH_CLOCKS > 1):
 * run up to max_clocks further instructions, one clock each, without
 * device ticks. Before each instruction the target advances *clock (the
 * core's virtual clock, read by devices on access). It stops early when
 * the CPU halts or touches a device. *executed is the number run; an
 * error is reported as by cpu_supply_clock().
 */
extern Std_ReturnType cpu_supply_clocks(CoreIdType core_id, uint64 max_clocks, uint64 *clock,
	uint64 *executed);
/*
 * The same for one of several cores (targets that define
 * ATHRILL_TARGET_MULTI_CORE_BATCH; see src/main/athrill_core_scheduler.h).
 * Other cores may be at an earlier clock. An instruction whose effect depends
 * on the order of the clocks, such as an access to a device, may run only
 * while *clock is not above order_limit: else the core stops before it, and
 * neither *clock nor *executed counts it. A halted core is run only when
 * cpu_is_woken() says that something has ended its wait.
 */
typedef enum {
	CpuBatchEnd_CLOCKS = 0,	/* max_clocks are over, or the core halted */
	CpuBatchEnd_DEVICE,	/* after an access to a device: the devices need a tick */
	CpuBatchEnd_ORDER,	/* before an instruction that has to wait for the other cores */
	CpuBatchEnd_WAIT,	/* the core waits for a change another core makes (Arm's WFE) */
} CpuBatchEndType;
extern Std_ReturnType cpu_supply_clocks_in_order(CoreIdType core_id, uint64 max_clocks, uint64 order_limit,
	uint64 *clock, uint64 *executed, CpuBatchEndType *end);
extern std_bool cpu_is_woken(CoreIdType core_id);
#ifdef ATHRILL_ENABLE_PARALLEL_CORES
/*
 * The same while other cores run in other threads (src/main/athrill_core_parallel.h).
 * The core stops before each instruction that depends on the order of the
 * clocks, or that reads or changes what belongs to another core and is not
 * the guest's memory. It then runs with cpu_supply_clocks_in_order(), alone.
 */
extern Std_ReturnType cpu_supply_clocks_in_parallel(CoreIdType core_id, uint64 max_clocks, uint64 *clock,
	uint64 *executed, CpuBatchEndType *end);
/* Before the first instruction of the run: cpu_supply_clocks_in_parallel() will be used. */
extern void cpu_prepare_parallel(void);
#endif

#endif /* _STD_CPU_OPS_H_ */
