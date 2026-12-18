#ifndef ELF_DWARF_INFO_STATE_H
#define ELF_DWARF_INFO_STATE_H

#include "elf_dwarf_util.h"

typedef struct ElfDwarfInfoState {
	char *debug_strings;
	ElfPointerArrayType *units;
	uint8 noted_forms[256 / 8];
} ElfDwarfInfoState;

#endif
