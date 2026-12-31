#ifndef ATHRILL_JIT_MEMORY_H
#define ATHRILL_JIT_MEMORY_H

/*
 * Memory for the JIT's host code, in place of sljit's own allocator, which
 * walks one list of all free places for each block. sljit takes it through
 * sljitConfigPre.h, so sljit itself is not changed. One pool for the process,
 * from any thread; a request looks at a bounded number of places.
 */
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* NULL: the host has no more. The calling thread may write code after it, but not run it. */
void *athrill_jit_memory_alloc(size_t bytes);
/* The calling thread may run code after it. */
void athrill_jit_memory_free(void *code);
/* For the calling thread, on hosts that let a thread either write or run code; else nothing */
void athrill_jit_memory_protect(int executable);

#ifdef ATHRILL_JIT_MEMORY_TEST
typedef struct {
    size_t chunks;
    size_t mapped_bytes;
    size_t free_places;
    unsigned last_steps;
    unsigned max_steps;
} AthrillJitMemoryStats;

AthrillJitMemoryStats athrill_jit_memory_stats(void);
#endif

#ifdef __cplusplus
}
#endif

#endif
