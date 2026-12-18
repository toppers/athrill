#include "athrill_idle_spin_halt.h"

#include "cpu.h"
#include "cpuemu_ops.h"
#include "symbol_ops.h"
#include "std_errno.h"

#include <stdio.h>
#include <string.h>

#define IDLE_FUNCTION_CONFIG "DEVICE_CONFIG_IDLE_FUNCTION"
#define SPIN_HALT_CONFIG "DEVICE_CONFIG_SPIN_HALT"
#define ARM_SPIN_HALT_CONFIG "DEVICE_CONFIG_ARM_SPIN_HALT"

void athrill_idle_spin_halt_register_target(const AthrillIdleSpinHaltTargetOps *ops)
{
	virtual_cpu.halt.ops = ops;
}

static std_bool target_has_idle_halt(const AthrillIdleSpinHaltState *state)
{
	return (state->ops != NULL) && (state->ops->halt_ready != NULL);
}

static std_bool target_has_spin_halt(const AthrillIdleSpinHaltState *state)
{
	return target_has_idle_halt(state) && (state->ops->is_branch_to_self != NULL);
}

static void read_idle_function(AthrillIdleSpinHaltState *state)
{
	char *name = NULL;
	AthrillAddrType address;
	uint32 size;
	uint32 skip = 0U;
	std_bool configured;

	configured = cpuemu_get_devcfg_string(IDLE_FUNCTION_CONFIG, &name) == STD_E_OK;
	if (!configured && (state->ops != NULL)) {
		/* The target's default keeps configurations without the line working as before. */
		name = (char *)state->ops->default_idle_function;
	}
	if ((name == NULL) || (strcmp(name, "none") == 0)) {
		return;
	}
	(void)cpuemu_get_devcfg_value("DEBUG_FUNC_ENABLE_SKIP_CLOCK", &skip);
	if (skip != 1U) {
		fprintf(stderr, "INFO: no clock skip: the idle function is not used\n");
		return;
	}
	if (!target_has_idle_halt(state)) {
		fprintf(stderr, "WARNING: %s is set, but this target does not provide idle-function halt\n",
			IDLE_FUNCTION_CONFIG);
		return;
	}
	if (symbol_get_func(name, (uint32)strlen(name), &address, &size) < 0) {
		if (configured) {
			fprintf(stderr, "WARNING: %s %s: no such function in the ELF; the idle function is not used\n",
				IDLE_FUNCTION_CONFIG, name);
		} else {
			fprintf(stderr, "INFO: no %s in the ELF: the idle function is not used\n", name);
		}
		return;
	}
	/* All supported instruction sets require bit zero of an instruction PC to be clear. */
	state->idle_pc = address & ~(AthrillAddrType)1U;
	fprintf(stderr, "INFO: idle function at 0x%" ATHRILL_ADDR_HEX_PADDED_FORMAT "\n", state->idle_pc);
}

static void read_spin_halt(AthrillIdleSpinHaltState *state)
{
	uint32 enabled = 0U;

	if (cpuemu_get_devcfg_value(SPIN_HALT_CONFIG, &enabled) != STD_E_OK) {
		(void)cpuemu_get_devcfg_value(ARM_SPIN_HALT_CONFIG, &enabled);
	}
	state->spin_halt = enabled != 0U;
	if (!state->spin_halt) {
		return;
	}
	if (!target_has_spin_halt(state)) {
		fprintf(stderr, "WARNING: branch-to-self halt is set, but this target does not provide spin-halt\n");
		state->spin_halt = FALSE;
		return;
	}
	fprintf(stderr, "INFO: a branch to itself halts the core as WFI\n");
}

void athrill_idle_spin_halt_init(void)
{
	AthrillIdleSpinHaltState *state = &virtual_cpu.halt;
	const char *name = (state->ops != NULL) && (state->ops->name != NULL)
		? state->ops->name : "unregistered";

	state->idle_pc = 0U;
	state->spin_halt = FALSE;
	fprintf(stderr, "INFO: %s halt capabilities: idle-function=%s spin-halt=%s\n",
		name,
		target_has_idle_halt(state) ? "yes" : "no",
		target_has_spin_halt(state) ? "yes" : "no");
	read_idle_function(state);
	read_spin_halt(state);
}

std_bool athrill_idle_spin_halt_spin_enabled(void)
{
	return virtual_cpu.halt.spin_halt;
}

AthrillAddrType athrill_idle_spin_halt_idle_pc(void)
{
	const AthrillIdleSpinHaltState *state = &virtual_cpu.halt;

	return target_has_idle_halt(state) ? state->idle_pc : 0U;
}

static std_bool idle_ready(CpuType *cpu, CoreIdType core_id)
{
	const AthrillIdleSpinHaltState *state = &cpu->halt;
	const TargetCoreType *core = &cpu->cores[core_id].core;

	return (state->idle_pc != 0U) && (cpu_get_pc(core) == state->idle_pc)
		&& target_has_idle_halt(state) && state->ops->halt_ready(core_id);
}

std_bool athrill_idle_spin_halt_idle_ready(CoreIdType core_id)
{
	return idle_ready(&virtual_cpu, core_id);
}

std_bool athrill_idle_spin_halt_before_execute(CoreIdType core_id)
{
	CpuType *cpu = &virtual_cpu;

	if (!idle_ready(cpu, core_id)) {
		return FALSE;
	}
	cpu->cores[core_id].core.is_halt = TRUE;
	return TRUE;
}

std_bool athrill_idle_spin_halt_can_spin(const AthrillIdleSpinHaltState *state, CoreIdType id, AthrillAddrType pc)
{
	return state->ops->halt_ready(id) && state->ops->is_branch_to_self(id, pc);
}

void athrill_idle_spin_halt_after_execute(CoreIdType core_id, AthrillAddrType pc)
{
	CpuType *cpu = &virtual_cpu;
	TargetCoreType *core = &cpu->cores[core_id].core;

	if (cpu->halt.spin_halt && (cpu_get_pc(core) == pc)
		&& athrill_idle_spin_halt_can_spin(&cpu->halt, core_id, pc)) {
		core->is_halt = TRUE;
	}
}
