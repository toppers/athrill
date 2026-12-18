#ifndef ELF_DWARF_LINE_STATE_H
#define ELF_DWARF_LINE_STATE_H

#include "elf_dwarf_line.h"

typedef struct ElfDwarfLineState {
	ElfDwarfLineType *table;
} ElfDwarfLineState;

#endif
