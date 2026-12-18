#ifndef FILE_ADDRESS_MAPPING_STATE_H
#define FILE_ADDRESS_MAPPING_STATE_H

#include "elf_dwarf_util.h"

typedef struct FileAddressMappingState {
	ElfPointerArrayType *mapping;
} FileAddressMappingState;

#endif
