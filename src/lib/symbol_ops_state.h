#ifndef SYMBOL_OPS_STATE_H
#define SYMBOL_OPS_STATE_H

#include "symbol_ops.h"

typedef struct {
	uint32 id;
	AthrillAddrType addr;
} SymbolRangeEntry;

typedef struct {
	uint32 built_count;
	SymbolRangeEntry *order;
	AthrillAddrType *max_end;
} SymbolRangeIndex;

struct SymbolState {
	uint32 func_capacity;
	uint32 gl_capacity;
	uint32 func_size;
	uint32 gl_size;
	DbgSymbolType *func;
	DbgSymbolType *gl;
	SymbolRangeIndex func_index;
	SymbolRangeIndex gl_index;
	int last_funcid;
	int last_glid;
};

#endif
