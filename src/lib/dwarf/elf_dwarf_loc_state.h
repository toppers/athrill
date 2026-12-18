#ifndef ELF_DWARF_LOC_STATE_H
#define ELF_DWARF_LOC_STATE_H

#include "elf_dwarf_util.h"

typedef struct ElfDwarfLocState {
	ElfPointerArrayType *entries;
} ElfDwarfLocState;

#endif
