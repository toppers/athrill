#ifndef ELF_DWARF_ABBREV_STATE_H
#define ELF_DWARF_ABBREV_STATE_H

#include "elf_dwarf_util.h"

typedef struct ElfDwarfAbbrevState {
	ElfPointerArrayType *entries;
} ElfDwarfAbbrevState;

#endif
