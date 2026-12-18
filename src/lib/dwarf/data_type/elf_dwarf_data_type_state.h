#ifndef ELF_DWARF_DATA_TYPE_STATE_H
#define ELF_DWARF_DATA_TYPE_STATE_H

#include "elf_dwarf_data_enum.h"
#include "elf_dwarf_util.h"

#define DWARF_AT_NOTE_RANGE 0x4000U /* DW_AT_hi_user + 1 */

/*
 * One slot of the DIE index: a hash table keyed by .debug_info offset,
 * built once when the variable types are built. die == NULL marks a free
 * slot. dtype is the data type registered for the DIE, if any.
 */
typedef struct {
	uint32 offset;
	struct ElfDwarfDie *die;
	void *dtype;
} DwarfDieIndexEntry;

struct DwarfDataTypeState {
	ElfPointerArrayType *dwarf_data_type_set[DATA_TYPE_NUM];
	ElfPointerArrayType *units;
	struct ElfDwarfCompilationUnitHeader *current_cu;
	std_bool data_type_set_enabled;
	std_bool data_type_set_built;
	uint8 noted[DWARF_AT_NOTE_RANGE / 8U];
	std_bool noted_out_of_range;
	DwarfDieIndexEntry *die_index;
	uint32 die_index_size;
	/* A DIE got two data types: lookups by DIE fall back to the scans. */
	std_bool die_index_ambiguous;
};

#endif
