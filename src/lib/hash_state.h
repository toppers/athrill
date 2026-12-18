#ifndef HASH_STATE_H
#define HASH_STATE_H

#include "hash.h"

struct HashEntry;
typedef struct HashEntry {
	struct HashEntry 	*list;
	struct HashEntry 	*next;
	HashValueType		value;
} HashEntryType;

typedef struct  {
	struct HashEntry 	*next;
	struct HashEntry 	*last;
} HashHeadType;

typedef struct {
	struct HashEntry 	*ref;
	struct HashEntry 	*next;
	struct HashEntry 	*last;
} HashListCtrlType;
typedef struct HashState {
	HashListCtrlType lists[HASHID_NUM];
	HashHeadType buckets[HASHID_NUM][HASHSIZE];
} HashState;

#endif
