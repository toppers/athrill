#ifndef _ELF_DWARF_TYPEDEF_TYPE_H_
#define _ELF_DWARF_TYPEDEF_TYPE_H_

#include "elf_dwarf_data_type.h"
#include "elf_dwarf_info.h"

extern void elf_dwarf_build_typedef_type(ElfDwarfDieType *die);
extern void elf_dwarf_resolve_typedef_type(void);


void elf_dwarf_build_typedef_type_from(DwarfDataTypeState *state, ElfDwarfDieType *die);
void elf_dwarf_resolve_typedef_type_from(DwarfDataTypeState *state);

#endif /* _ELF_DWARF_TYPEDEF_TYPE_H_ */
