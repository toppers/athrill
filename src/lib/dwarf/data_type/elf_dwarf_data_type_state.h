#ifndef ELF_DWARF_DATA_TYPE_STATE_H
#define ELF_DWARF_DATA_TYPE_STATE_H

#include "elf_dwarf_data_enum.h"
#include "elf_dwarf_util.h"

#define DWARF_AT_NOTE_RANGE 0x4000U /* DW_AT_hi_user + 1 */

struct DwarfDataTypeState {
	ElfPointerArrayType *dwarf_data_type_set[DATA_TYPE_NUM];
	ElfPointerArrayType *units;
	struct ElfDwarfCompilationUnitHeader *current_cu;
	std_bool data_type_set_enabled;
	std_bool data_type_set_built;
	uint8 noted[DWARF_AT_NOTE_RANGE / 8U];
	std_bool noted_out_of_range;
};

#endif
