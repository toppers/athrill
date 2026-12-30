#ifndef _CPU_H_
#define _CPU_H_

#include "std_types.h"
#include "cpu_config.h"
#include "target_cpu.h"
#include "assert.h"
#include "athrill_memory.h"
#include "athrill_idle_spin_halt.h"
#ifdef ATHRILL_ENABLE_POLL_FAST_FORWARD
#include "athrill_poll_fast_forward.h"
#endif
#include "std_errno.h"

typedef struct {
	/*
	 * core must be top.
	 * do not add member on this region. 
	 */
	TargetCoreType		core;
	uint64				elaps;
} CpuCoreType;

typedef struct {
	OpDecodedCodeType	decoded_code;
#ifndef ARCH_V850ES_FK3
	OpCodeId			code_id;
#endif /* ARCH_V850ES_FK3 */
	int (*op_exec) (TargetCoreType *cpu);
	/*
	 * not supported yet..
	 * use this flag if cache region is rewrite by user program.
	 * then cache reconstruction is needed!!
	 */
	std_bool				is_dirty;
} CpuOperationCodeType;

typedef struct {
	AthrillAddrType		code_start_addr;
	uint32				code_size;
	CpuOperationCodeType	*codes;
} CachedOperationCodeType;

#define DEFAULT_CPU_FREQ		100 /* MHz */
typedef struct {
	uint32						cpu_freq; /* Mhz */
	CpuCoreType					*current_core;
	uint32						core_id_num;
	CpuCoreType					cores[CPU_CONFIG_CORE_NUM];
	uint32						cached_code_num;
	CachedOperationCodeType		**cached_code;
	CachedOperationCodeType *last_cached_code;
	AthrillMemHeadType memory;
	AthrillIdleSpinHaltState halt;
#ifdef ATHRILL_ENABLE_POLL_FAST_FORWARD
	AthrillPollFastForward poll_fast_forward;
#endif
#ifdef ATHRILL_TARGET_CPU_CONTEXT
	TargetCpuStateType target_state;
#endif
} CpuType;

#ifdef __cplusplus
extern "C" {
#endif

#ifdef ATHRILL_TARGET_CPU_CONTEXT
Std_ReturnType cpu_supply_clock_for(CpuType *cpu, CoreIdType id);
Std_ReturnType cpu_supply_clocks_for(CpuType *cpu, CoreIdType id, uint64 max_clocks, uint64 *clock, uint64 *executed);
#endif

#ifdef ATHRILL_ENABLE_MULTI_INSTANCE
CpuType *athrill_current_cpu(void);
#define virtual_cpu (*athrill_current_cpu())
#define ATHRILL_CPU_DEFINITION
#else
extern CpuType virtual_cpu;
#define ATHRILL_CPU_DEFINITION CpuType virtual_cpu;
#endif

#ifdef __cplusplus
}
#endif
#define CPU_CONFIG_GET_CORE_ID_NUM()	((int)virtual_cpu.core_id_num)

static inline CachedOperationCodeType *virtual_cpu_get_cached_code(AthrillAddrType pc)
{
	uint32 i;
	CpuType *cpu = &virtual_cpu;
	CachedOperationCodeType *last = cpu->last_cached_code;

	if (last != NULL) {
		if ((pc >= last->code_start_addr) && (pc < (last->code_start_addr + last->code_size))) {
			return last;
		}
	}

	for (i = 0; i < cpu->cached_code_num; i++) {
		if (pc < cpu->cached_code[i]->code_start_addr) {
			continue;
		}
		else if (pc >= (cpu->cached_code[i]->code_start_addr + cpu->cached_code[i]->code_size)) {
			continue;
		}
		cpu->last_cached_code = cpu->cached_code[i];
		return cpu->last_cached_code;
	}
	/*
	 * not reached.
	 */
	return NULL;
}

static inline void virtual_cpu_add_cached_code(CachedOperationCodeType *cached_code)
{
	CpuType *cpu = &virtual_cpu;

	cpu->cached_code_num++;
	cpu->cached_code = (CachedOperationCodeType**)realloc(cpu->cached_code, cpu->cached_code_num * (sizeof (CachedOperationCodeType*)));
	ASSERT(cpu->cached_code != NULL);
	cpu->cached_code[cpu->cached_code_num - 1] = cached_code;
	return;
}
/*
 * start_addr: 	unit=byte
 * memsz: 		unit=byte
 */
static inline void virtual_cpu_cache_code_add_with_check(uint32 memsz, AthrillAddrType start_addr)
{
	CachedOperationCodeType *cached_code = virtual_cpu_get_cached_code(start_addr);
	if (cached_code != NULL) {
		return;
	}

	cached_code = (CachedOperationCodeType*)athrill_mem_alloc(sizeof(CachedOperationCodeType));
	ASSERT(cached_code != NULL);
	cached_code->codes = (CpuOperationCodeType*)calloc(memsz, sizeof(CpuOperationCodeType));
	ASSERT(cached_code->codes != NULL);
	cached_code->code_start_addr = start_addr;
	cached_code->code_size = (memsz);

	virtual_cpu_add_cached_code(cached_code);
	return;
}


extern uint32 cpu_get_current_core_id(void);
extern uint32 cpu_get_ep(const TargetCoreType *core);

extern uint32 cpu_get_current_core_register(uint32 inx);
extern AthrillAddrType cpu_get_current_core_pc(void);
extern void cpu_set_core_pc(CoreIdType core_id, AthrillAddrType pc);
extern uint32 cpu_get_current_core_sp(void);
extern uint32 cpu_get_current_core_ep(void);
extern AthrillAddrType cpu_get_return_addr(const TargetCoreType *core);

extern CoreIdType cpu_get_core_id(const TargetCoreType *core);
extern void intc_cpu_trigger_interrupt(CoreIdType core_id, int intno);

extern std_bool cpu_may_store_on_stack_overflow(uint32 start_addr, uint32 size);

#endif /* _CPU_H_ */
