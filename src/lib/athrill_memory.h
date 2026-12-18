#ifndef _ATHRLL_MEMORY_H_
#define _ATHRLL_MEMORY_H_

#include "std_types.h"
#include "assert.h"
#include <string.h>

#define ATHRILL_MEM_ENTRY_SIZE	(10240 * 1024 * 4)
typedef struct {
	uint32 free_start;
	uint32 freesize;
	void *next;
	uint8 data[ATHRILL_MEM_ENTRY_SIZE];
} AthrillMemEntryType;

typedef struct {
	AthrillMemEntryType *headp;
	AthrillMemEntryType *currp;
} AthrillMemHeadType;

#ifdef __cplusplus
extern "C" {
#endif

void *athrill_mem_alloc(uint32 size);
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
void *athrill_debug_array_realloc(void *pointer, size_t size);
#else
static inline void *athrill_debug_array_realloc(void *pointer, size_t size)
{
	return realloc(pointer, size);
}
#endif

#ifdef __cplusplus
}
#endif

static inline void athrill_mem_init(AthrillMemEntryType *entryp)
{
	entryp->next = NULL;
	entryp->free_start = 0U;
	entryp->freesize = ATHRILL_MEM_ENTRY_SIZE;
	return;
}

static inline void *athrill_mem_alloc_from(AthrillMemHeadType *head, uint32 size)
{
	ASSERT(size <= ATHRILL_MEM_ENTRY_SIZE);
	if (head->headp == NULL) {
		head->headp = (AthrillMemEntryType*)malloc(sizeof(AthrillMemEntryType));
		ASSERT(head->headp != NULL);
		head->currp = head->headp;
		athrill_mem_init(head->headp);
	}
	if (size > head->currp->freesize) {
		AthrillMemEntryType *new_entryp = (AthrillMemEntryType*)malloc(sizeof(AthrillMemEntryType));
		ASSERT(new_entryp != NULL);
		athrill_mem_init(new_entryp);
		new_entryp->next = head->currp;
		head->currp = new_entryp;
	}
	void *retp =  &head->currp->data[head->currp->free_start];
	head->currp->free_start += size;
	head->currp->freesize -= size;
	return retp;
}
static inline void *athrill_mem_calloc(uint32 memsz, uint32 size)
{
	void *p = athrill_mem_alloc(memsz * size);
	memset(p, 0, size);
	return p;
}

#endif /* _ATHRLL_MEMORY_H_ */
