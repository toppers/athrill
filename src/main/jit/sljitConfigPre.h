#ifndef ATHRILL_SLJIT_CONFIG_PRE_H
#define ATHRILL_SLJIT_CONFIG_PRE_H

/* sljit reads this before its own configuration (SLJIT_HAVE_CONFIG_PRE). */
#include "athrill_jit_memory.h"

#define SLJIT_EXECUTABLE_ALLOCATOR 0
#define SLJIT_MALLOC_EXEC(size, data) athrill_jit_memory_alloc(size)
#define SLJIT_FREE_EXEC(ptr, data) athrill_jit_memory_free(ptr)
#define SLJIT_UPDATE_WX_FLAGS(from, to, enable_exec) athrill_jit_memory_protect(enable_exec)

#endif
