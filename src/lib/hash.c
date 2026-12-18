#include "hash_state.h"
#include "athrill_machine_program.h"
#include <stdlib.h>
#include <stdio.h>

static uint32 hashValue(uint32 rawdata)
{
	return rawdata % HASHSIZE;
}
static HashEntryType *getEntry(void)
{
	return malloc(sizeof(HashEntryType));
}

void hash_init(void)
{
	HashState *state = athrill_current_program()->hash;
	int i;
	int k;

	for (k = 0; k < HASHID_NUM; k++) {
		state->lists[k].ref = NULL;
		state->lists[k].next = NULL;
		state->lists[k].last = NULL;
		for (i = 0; i < HASHSIZE; i++) {
			state->buckets[k][i].next = NULL;
			state->buckets[k][i].last = NULL;
		}
	}
	return;
}

static HashValueType* hash_search_from(HashState *state, HashIdType id, HashValueType *value)
{
	HashEntryType *entry;
	HashHeadType *head;
	uint32 hvalue;

	hvalue = hashValue(value->rawdata);
	head = &state->buckets[id][hvalue];

	entry = head->next;
	while (entry != NULL) {
		if (value->rawdata == entry->value.rawdata) {
			return &entry->value;
		}
		entry = entry->next;
	}
	return NULL;
}

HashValueType* hash_search(HashIdType id, HashValueType *value)
{
	return hash_search_from(athrill_current_program()->hash, id, value);
}

void hash_add(HashIdType id, HashValueType *value)
{
	HashState *state = athrill_current_program()->hash;
	HashValueType *tmp;
	HashEntryType *entry;
	HashHeadType *head;
	uint32 hvalue;

	tmp = hash_search_from(state, id, value);
	if (tmp != NULL) {
		return;
	}
	//printf("hash_add:0x%x\n", value->rawdata);
	//fflush(stdout);

	hvalue = hashValue(value->rawdata);
	head = &state->buckets[id][hvalue];
	entry = getEntry();
	entry->value = *value;
	entry->next = NULL;
	entry->list = NULL;

	/*
	 * ハッシュリスト登録
	 */
	if (head->last == NULL) {
		head->next = head->last = entry;
	}
	else {
		head->last->next = entry;
		head->last = entry;
	}

	/*
	 * 全エントリ管理用リスト登録
	 */
	if (state->lists[id].last == NULL) {
		state->lists[id].next = state->lists[id].last = entry;
	}
	else {
		state->lists[id].last->list = entry;
		state->lists[id].last = entry;
	}

	return;
}

HashValueType* hash_first(HashIdType id)
{
	HashState *state = athrill_current_program()->hash;
	state->lists[id].ref = state->lists[id].next;
	if (state->lists[id].ref == NULL) {
		return NULL;
	}
	return &state->lists[id].ref->value;
}

HashValueType* hash_next(HashIdType id)
{
	HashState *state = athrill_current_program()->hash;
	if (state->lists[id].ref == NULL) {
		return NULL;
	}
	if (state->lists[id].ref->list == NULL) {
		return NULL;
	}
	state->lists[id].ref = state->lists[id].ref->list;
	return &state->lists[id].ref->value;
}
