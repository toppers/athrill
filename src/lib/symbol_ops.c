#include "cpuemu_config.h"
#include "symbol_ops_state.h"
#include "athrill_machine_program.h"
#include "std_types.h"
#include "assert.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

uint32 symbol_get_func_num_from(SymbolState *state)
{
	return state->func_size;
}

uint32 symbol_get_func_num(void)
{
	return symbol_get_func_num_from(athrill_current_program()->symbols);
}
uint32 symbol_get_gl_num_from(SymbolState *state)
{
	return state->gl_size;
}

uint32 symbol_get_gl_num(void)
{
	return symbol_get_gl_num_from(athrill_current_program()->symbols);
}
int symbol_gl_add_from(SymbolState *state, DbgSymbolType *sym)
{
	if (state->gl_size >= state->gl_capacity) {
		state->gl_capacity += CPUEMU_CONFIG_OBJECT_SYMBOL_TABLE_NUM;
		state->gl = realloc(state->gl, state->gl_capacity * sizeof(DbgSymbolType));
		ASSERT(state->gl != NULL);
	}
	state->gl[state->gl_size] = *sym;
	state->gl_size++;
	return 0;
}

int symbol_gl_add(DbgSymbolType *sym)
{
	return symbol_gl_add_from(athrill_current_program()->symbols, sym);
}

int symbol_func_add_from(SymbolState *state, DbgSymbolType *sym)
{
	if (state->func_size >= state->func_capacity) {
		state->func_capacity += CPUEMU_CONFIG_OBJECT_SYMBOL_TABLE_NUM;
		state->func = realloc(state->func, state->func_capacity * sizeof(DbgSymbolType));
		ASSERT(state->func != NULL);
	}
	state->func[state->func_size] = *sym;
	state->func_size++;
	return 0;
}

int symbol_func_add(DbgSymbolType *sym)
{
	return symbol_func_add_from(athrill_current_program()->symbols, sym);
}


/*
 * Address lookup for the per-clock debugger features (backtrace, function
 * trace, profiling). The tables are searched with an index of symbol ids
 * sorted by start address, rebuilt when symbols were added.
 *
 * Result of symbol_addr2glid() and symbol_pc2funcid() (each keeps its own
 * last result): the symbol returned last if its range [addr, addr + size)
 * still contains the address, otherwise the lowest id whose range contains
 * it, or -1. (Before the index, a last result of id 0 was not reused.)
 * max_end[k] is the largest end among order[0..k], which bounds the
 * backward scan over symbols that may still contain the address.
 */
/* Each sort entry carries its address so qsort needs no shared context. */
static int symbol_compare_start(const void *left, const void *right)
{
	const SymbolRangeEntry *a = left;
	const SymbolRangeEntry *b = right;

	if (a->addr != b->addr) {
		return a->addr < b->addr ? -1 : 1;
	}
	return a->id < b->id ? -1 : (a->id > b->id ? 1 : 0);
}

static void symbol_index_build(SymbolRangeIndex *index, const DbgSymbolType *table, uint32 count)
{
	AthrillAddrType max_end = 0;
	AthrillAddrType end;
	uint32 k;

	index->order = realloc(index->order, (count + 1U) * sizeof(SymbolRangeEntry));
	index->max_end = realloc(index->max_end, (count + 1U) * sizeof(AthrillAddrType));
	ASSERT((index->order != NULL) && (index->max_end != NULL));
	for (k = 0; k < count; k++) {
		index->order[k].id = k;
		index->order[k].addr = table[k].addr;
	}
	qsort(index->order, count, sizeof(SymbolRangeEntry), symbol_compare_start);
	for (k = 0; k < count; k++) {
		end = index->order[k].addr + table[index->order[k].id].size;
		if (end > max_end) {
			max_end = end;
		}
		index->max_end[k] = max_end;
	}
	index->built_count = count;
}

static int symbol_index_find(SymbolRangeIndex *index, const DbgSymbolType *table, uint32 count,
	AthrillAddrType addr)
{
	uint32 low = 0;
	uint32 high = count;
	uint32 middle;
	uint32 k;
	int found = -1;
	const DbgSymbolType *symbol;

	if (index->built_count != count) {
		symbol_index_build(index, table, count);
	}
	/* low = number of symbols whose start address is <= addr */
	while (low < high) {
		middle = low + (high - low) / 2U;
		if (index->order[middle].addr <= addr) {
			low = middle + 1U;
		}
		else {
			high = middle;
		}
	}
	for (k = low; k > 0U; k--) {
		if (index->max_end[k - 1U] <= addr) {
			break;
		}
		symbol = &table[index->order[k - 1U].id];
		if ((addr < symbol->addr + symbol->size)
			&& ((found < 0) || (index->order[k - 1U].id < (uint32)found))) {
			found = (int)index->order[k - 1U].id;
		}
	}
	return found;
}

const char *symbol_registered_name(const char *elf_name, std_bool keep_prefix)
{
	if (keep_prefix || (elf_name[0] != '_')) {
		return elf_name;
	}
	return &elf_name[1];
}

int symbol_get_func_from(SymbolState *state, char *funcname, uint32 func_len, AthrillAddrType *addrp, uint32 *size)
{
	int i;
	uint32 len;

	for (i = 0; i < state->func_size; i++) {
		len = strlen(state->func[i].name);

		if (func_len != len) {
			continue;
		}
		if (strncmp(funcname, state->func[i].name, func_len) != 0) {
			continue;
		}
		*addrp = state->func[i].addr;
		*size = state->func[i].size;
		return 0;
	}
	return -1;
}
int symbol_get_func(char *funcname, uint32 func_len, AthrillAddrType *addrp, uint32 *size)
{
	return symbol_get_func_from(athrill_current_program()->symbols, funcname, func_len, addrp, size);
}

char * symbol_pc2func(AthrillAddrType pc)
{
	SymbolState *state = athrill_current_program()->symbols;
	int i;

	for (i = 0; i < state->func_size; i++) {
		if (pc < state->func[i].addr) {
			continue;
		}
		if (pc >= (state->func[i].addr + state->func[i].size)) {
			continue;
		}
		return  state->func[i].name;
	}
	return NULL;
}
void symbol_set_pc(int funcid, uint32 core_id, uint32 sp)
{
	SymbolState *state = athrill_current_program()->symbols;
	state->func[funcid].enter_sp[core_id] = sp;
	return;
}
uint32 symbol_get_entered_sp(int funcid, uint32 core_id)
{
	SymbolState *state = athrill_current_program()->symbols;
	return state->func[funcid].enter_sp[core_id];
}

int symbol_pc2funcid_from(SymbolState *state, AthrillAddrType pc, AthrillAddrType *funcaddr)
{
	int found;

	if (state->last_funcid >= 0) {
		if ((pc >= state->func[state->last_funcid].addr) &&
				(pc < (state->func[state->last_funcid].addr + state->func[state->last_funcid].size))) {
			*funcaddr = state->func[state->last_funcid].addr;
			return state->last_funcid;
		}
	}
	found = symbol_index_find(&state->func_index, state->func, state->func_size, pc);
	if (found >= 0) {
		*funcaddr = state->func[found].addr;
		state->last_funcid = found;
	}
	return found;
}

int symbol_pc2funcid(AthrillAddrType pc, AthrillAddrType *funcaddr)
{
	return symbol_pc2funcid_from(athrill_current_program()->symbols, pc, funcaddr);
}
char * symbol_funcid2funcname_from(SymbolState *state, int id)
{
	if (id < 0) {
		return "unknown";
	}
	return state->func[id].name;
}

char * symbol_funcid2funcname(int id)
{
	return symbol_funcid2funcname_from(athrill_current_program()->symbols, id);
}
AthrillAddrType symbol_funcid2funcaddr_from(SymbolState *state, int id)
{
	return state->func[id].addr;
}

AthrillAddrType symbol_funcid2funcaddr(int id)
{
	return symbol_funcid2funcaddr_from(athrill_current_program()->symbols, id);
}
uint32 symbol_funcid2funcsize(int id)
{
	SymbolState *state = athrill_current_program()->symbols;
	return state->func[id].size;
}


int symbol_get_gl(char *gl_name, uint32 gl_len, AthrillAddrType *addrp, uint32 *size)
{
	SymbolState *state = athrill_current_program()->symbols;
	int i;
	uint32 len;

	for (i = 0; i < state->gl_size; i++) {
		len = strlen(state->gl[i].name);

		if (gl_len != len) {
			continue;
		}
		if (strncmp(gl_name, state->gl[i].name, gl_len) != 0) {
			continue;
		}
		*addrp = state->gl[i].addr;
		*size = state->gl[i].size;
		return i;
	}
	return -1;
}

int symbol_addr2glid_from(SymbolState *state, AthrillAddrType addr, AthrillAddrType *gladdr)
{
	int found;

	if (state->last_glid >= 0) {
		if ((addr >= state->gl[state->last_glid].addr) &&
				(addr < (state->gl[state->last_glid].addr + state->gl[state->last_glid].size))) {
			*gladdr = state->gl[state->last_glid].addr;
			return state->last_glid;
		}
	}
	found = symbol_index_find(&state->gl_index, state->gl, state->gl_size, addr);
	if (found >= 0) {
		*gladdr = state->gl[found].addr;
		state->last_glid = found;
	}
	return found;
}

int symbol_addr2glid(AthrillAddrType addr, AthrillAddrType *gladdr)
{
	return symbol_addr2glid_from(athrill_current_program()->symbols, addr, gladdr);
}

char * symbol_glid2glname_from(SymbolState *state, int id)
{
	return state->gl[id].name;
}

char * symbol_glid2glname(int id)
{
	return symbol_glid2glname_from(athrill_current_program()->symbols, id);
}

AthrillAddrType symbol_glid2gladdr_from(SymbolState *state, int id)
{
	return state->gl[id].addr;
}

AthrillAddrType symbol_glid2gladdr(int id)
{
	return symbol_glid2gladdr_from(athrill_current_program()->symbols, id);
}

void symbol_print_gl(char *gl_name, uint32 show_num)
{
	SymbolState *state = athrill_current_program()->symbols;
	int i;
	uint32 len;
	uint32 gl_len;

	gl_len = strlen(gl_name);
	for (i = 0; i < state->gl_size; i++) {
		len = strlen(state->gl[i].name);
		if (len < gl_len) {
			continue;
		}

		if (strncmp(gl_name, state->gl[i].name, gl_len) != 0) {
			continue;
		}
		if (show_num > 0) {
			printf("candidate %s\n", state->gl[i].name);
			show_num--;
		}
		else {
			break;
		}
	}
	return;
}


void symbol_print_func(char *gl_name, uint32 show_num)
{
	SymbolState *state = athrill_current_program()->symbols;
	int i;
	uint32 len;
	uint32 gl_len;

	gl_len = strlen(gl_name);
	for (i = 0; i < state->func_size; i++) {
		len = strlen(state->func[i].name);
		if (len < gl_len) {
			continue;
		}

		if (strncmp(gl_name, state->func[i].name, gl_len) != 0) {
			continue;
		}
		if (show_num > 0) {
			printf("candidate %s\n", state->func[i].name);
			show_num--;
		}
		else {
			break;
		}
	}
	return;
}
