#include "elf_dwarf_info_ops.h"
#include "elf_dwarf_info_ops_state.h"
#include "athrill_machine_program.h"
#include "elf_dwarf_util.h"
#include "assert.h"
#include <stdio.h>

void elf_dwarf_info_ops_init(void)
{
	elf_dwarf_info_ops_init_stack(athrill_current_program()->ops);
}

void elf_dwarf_info_ops_init_stack(ElfDwarfOpsState *state)
{
	ElfDwarfStackType *stack = &state->stack;
	stack->stack_size = 0;
	stack->stack = dwarf_uint32_array_alloc();
	return;
}
static uint32 stack_pop(ElfDwarfStackType *stack)
{
	if (stack->stack_size > 0) {
		stack->stack_size--;
		return stack->stack->data[stack->stack_size];
	}
	return 0;
}
static void stack_push(ElfDwarfStackType *stack, uint32 data)
{
	if (stack->stack->current_array_size > stack->stack_size) {
		stack->stack->data[stack->stack_size] = data;
		stack->stack_size++;
	}
	else {
		dwarf_uint32_array_add_entry(stack->stack, data);
		stack->stack_size++;
	}
	return;
}

static void plus_uconst(ElfDwarfStackType *stack, uint8 *addr)
{
	uint32 size;
	uint32 data1 = stack_pop(stack);
	uint32 data2 = elf_dwarf_decode_uleb128(addr, &size);
	//printf("data1=%u data2=%u\n", data1, data2);
	stack_push(stack, data1 + data2);
	return;
}
uint32 elf_dwarf_info_ops_pop(void)
{
	return stack_pop(&athrill_current_program()->ops->stack);
}

void elf_dwarf_info_ops_push(uint32 data)
{
	stack_push(&athrill_current_program()->ops->stack, data);
}

void elf_dwarf_info_ops_DW_OP_plus_uconst(uint8 *data)
{
	plus_uconst(&athrill_current_program()->ops->stack, data);
}

uint32 elf_dwarf_info_ops_eval_uconst(ElfDwarfOpsState *state, uint8 *data)
{
	ElfDwarfStackType *stack = &state->stack;

	stack_push(stack, 0);
	plus_uconst(stack, data);
	return stack_pop(stack);
}

void elf_dwarf_info_ops_DW_OP(ElfDwarfInfoOpsType optype, uint8 *data)
{
	ElfDwarfStackType *stack = &athrill_current_program()->ops->stack;

	switch (optype) {
	case DW_OP_plus_uconst:
		plus_uconst(stack, data);
		break;
	default:
		printf("not supported optype = 0x%x\n", optype);
		ASSERT(0);
		break;
	}
}
