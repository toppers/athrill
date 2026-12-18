#ifndef ELF_SECTION_STATE_H
#define ELF_SECTION_STATE_H

#include "elf_section.h"

typedef struct ElfSectionState {
	Elf32_Shdr *symbol_header;
	Elf32_Shdr *string_header;
	Elf32_Sym *symbols32;
	uint32 symbol_count32;
	uint8 *strings32;
	const char *section_names;
	std_bool is_64;
	Elf64_Sym *symbols64;
	uint32 symbol_count64;
	uint8 *strings64;
} ElfSectionState;

#endif
