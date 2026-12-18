#include "file_address_mapping.h"
#include "file_address_mapping_state.h"
#include "athrill_machine_program.h"
#include "elf_dwarf_line.h"
#include "assert.h"
#include <string.h>

typedef struct {
	KeyAddressType	key;
	ValueFileType	value;
} KeyValueMappingType;

static void file_address_mapping_add(FileAddressMappingState *state, KeyAddressType *key, ValueFileType *value);
static void file_address_mapping_build(FileAddressMappingState *state);

void file_address_mapping_init(void)
{
	FileAddressMappingState *state = athrill_current_program()->source;
	state->mapping = elf_array_alloc();
	file_address_mapping_build(state);

	return;
}
static void do_ext_build(ElfDwarfLineParsedOpCodeType *op, ElfDwarfLineStateMachineRegisterType *machine);
static void do_std_build(FileAddressMappingState *state, ElfDwarfLineParsedOpCodeType *op, ElfDwarfLineStateMachineRegisterType *machine);
static void do_spc_build(FileAddressMappingState *state, ElfDwarfLineParsedOpCodeType *op, ElfDwarfLineStateMachineRegisterType *machine);
static void add_map(FileAddressMappingState *state, KeyValueMappingType *map, ElfDwarfLineParsedOpCodeType *op, ElfDwarfLineStateMachineRegisterType *machine);

static void file_address_mapping_build(FileAddressMappingState *state)
{
	uint32 entry_inx;
	uint32 op_inx;
	ElfDwarfLineStateMachineRegisterType machine;
	ElfDwarfLineType *edl = elf_dwarf_line_get_ElfDwarfLine();

	if (edl == NULL) {
		printf("Not found: ElfDwarfLine\n");
		return;
	}
	//printf("edl=0x%p\n", edl);
	//printf("file_address_mapping_build:enter:size=%u\n", edl->entries->current_array_size);
	for (entry_inx = 0; entry_inx < edl->entries->current_array_size; entry_inx++) {
		ElfDwarfLineEntryType *entry = (ElfDwarfLineEntryType *)edl->entries->data[entry_inx];
		elf_dwarf_line_init_ElfDwarfLineStateMachineRegister(&machine, entry->header);

		//printf("file_address_mapping_build:op_num=%u\n", entry->ops->current_array_size);
		for (op_inx = 0; op_inx < entry->ops->current_array_size; op_inx++) {
			ElfDwarfLineParsedOpCodeType *op = (ElfDwarfLineParsedOpCodeType *)entry->ops->data[op_inx];

			switch (op->type) {
			case OPTYPE_EXTENDED:
				do_ext_build(op, &machine);
				break;
			case OPTYPE_SPECIAL:
				do_spc_build(state, op, &machine);
				break;
			case OPTYPE_STANDARD:
				do_std_build(state, op, &machine);
				break;
			default:
				break;
			}
		}

	}
	//printf("file_address_mapping_build:exit\n");
	return;
}

static void file_address_mapping_add(FileAddressMappingState *state, KeyAddressType *key, ValueFileType *value)
{
	KeyValueMappingType *obj = elf_obj_alloc(sizeof(KeyValueMappingType));
	obj->key = *key;
	obj->value = *value;
	elf_array_add_entry(state->mapping, obj);

	return;
}

Std_ReturnType file_address_mapping_get(AthrillAddrType addr, ValueFileType *value)
{
	FileAddressMappingState *state = athrill_current_program()->source;
	uint32 i;
	KeyValueMappingType *map;
	KeyValueMappingType *last = NULL;
	uint32 min = 0xFFFFFFFF;

	for (i = 0; i < state->mapping->current_array_size; i++) {
		map = (KeyValueMappingType *)state->mapping->data[i];
		if (addr > map->key.addr) {
			if ((addr - map->key.addr) < min) {
				last = map;
				min = (addr - map->key.addr);
			}
			continue;
		}
		else if (addr == map->key.addr) {
			*value = map->value;
			return STD_E_OK;
		}
	}

	if (last != NULL) {
		*value = last->value;
		return STD_E_OK;
	}
	return STD_E_NOENT;
}

Std_ReturnType file_address_mapping_get_addr(const char*file, uint32 line, KeyAddressType *value)
{
	FileAddressMappingState *state = athrill_current_program()->source;
	uint32 i;
	KeyValueMappingType *map;
	int len = strlen(file);
	int file_len;

	for (i = 0; i < state->mapping->current_array_size; i++) {
		map = (KeyValueMappingType *)state->mapping->data[i];
		file_len = strlen(map->value.file);
		if (len != file_len) {
			continue;
		}
		if (line != map->value.line) {
			continue;
		}
		if (strncmp(file, map->value.file, len) == 0) {
			*value = map->key;
			return STD_E_OK;
		}
	}
	return STD_E_NOENT;
}
Std_ReturnType file_address_mapping_get_candidate(const char*file, uint32 line, ValueFileType *value)
{
	FileAddressMappingState *state = athrill_current_program()->source;
	uint32 i;
	KeyValueMappingType *map;
	int len = strlen(file);
	int file_len;

	for (i = 0; i < state->mapping->current_array_size; i++) {
		map = (KeyValueMappingType *)state->mapping->data[i];
		file_len = strlen(map->value.file);
		if (len != file_len) {
			continue;
		}
		if (line >= map->value.line) {
			continue;
		}
		if (strncmp(file, map->value.file, len) == 0) {
			*value = map->value;
			return STD_E_OK;
		}
	}
	return STD_E_NOENT;
}

Std_ReturnType file_address_mapping_get_last(KeyAddressType *key, ValueFileType *value)
{
	FileAddressMappingState *state = athrill_current_program()->source;
	KeyValueMappingType *map;
	if (state->mapping->current_array_size == 0) {
		return STD_E_NOENT;
	}
	map = (KeyValueMappingType *)state->mapping->data[state->mapping->current_array_size - 1];
	*key = map->key;
	*value = map->value;
	return STD_E_OK;
}


static void do_ext_build(ElfDwarfLineParsedOpCodeType *op, ElfDwarfLineStateMachineRegisterType *machine)
{
	//printf("do_ext_build:op->subtype=%d\n", op->subtype);
	switch (op->subtype) {
	case DW_LNE_end_sequence:
		elf_dwarf_line_machine_init(machine);
		break;
	case DW_LNE_set_address:
		machine->address = op->args.extSetAddress.addr;
		break;
	case DW_LINE_define_file:
		ASSERT(0);
		break;
	case DW_LNE_set_discriminator:
		break;
	default:
		break;
	}
	return;
}
static void do_std_build(FileAddressMappingState *state, ElfDwarfLineParsedOpCodeType *op, ElfDwarfLineStateMachineRegisterType *machine)
{

	switch (op->subtype) {
	case DW_LNS_copy:
		{
			KeyValueMappingType map;
			map.key.addr = machine->address;
			map.value.line = machine->line;
			//printf("std:%u	", map.value.line);
			//printf("0x%x\n", map.key.addr);
			add_map(state, &map, op, machine);
		}
		break;
	case DW_LNS_advance_pc:
		machine->address += op->args.stdAdvancePc.advance_size;
		break;
	case DW_LNS_advance_line:
		machine->line = (((sint32)(machine->line)) + op->args.stdAdvanceLine.advance_line);
		break;
	case DW_LNS_set_file:
		machine->file = op->args.stdSetFile.file;
		break;
	case DW_LNS_set_column:
		break;
	case DW_LNS_negate_stmt:
		break;
	case DW_LNS_set_basic_block:
		break;
	case DW_LNS_const_add_pc:
		machine->address += op->args.stdConstAddPc.const_add_pc;
		break;
	case DW_LNS_fixed_advance_pc:
		machine->address += op->args.stdFixedAdvancePc.fixed_advance_pc;
		break;
	default:
		break;
	}
	return;
}

static void add_map(FileAddressMappingState *state, KeyValueMappingType *map, ElfDwarfLineParsedOpCodeType *op, ElfDwarfLineStateMachineRegisterType *machine)
{
	uint32 file_inx;
	uint32 dir_inx;
	DwLineDefineFileType *dldf;
	char *file;
	char *dir;

	file_inx = machine->file  - 1;
	ASSERT(file_inx < op->hdr->file_names->current_array_size);
	dldf = (DwLineDefineFileType*)op->hdr->file_names->data[file_inx];
	file = dldf->file;

	dir_inx = dldf->dir;
	if (dir_inx == 0) {
		//TODO current dir
		dir = ".";
	}
	else {
		dir = (char*)op->hdr->include_directories->data[dir_inx -1];
	}
#if 0
	printf("%s %u 0x%x dir=%s\n", file, map->value.line, map->key.addr, dir);
#endif

	map->value.file = file;
	map->value.dir = dir;
	//printf("file=%s		", file);

	file_address_mapping_add(state, &map->key, &map->value);

	return;
}
static void do_spc_build(FileAddressMappingState *state, ElfDwarfLineParsedOpCodeType *op, ElfDwarfLineStateMachineRegisterType *machine)
{
	machine->address = machine->address + op->args.special.advance_addr;
	machine->line = machine->line + op->args.special.advance_line;

	//if (op->args.special.advance_addr != 0x0) {
		KeyValueMappingType map;

		map.key.addr = machine->address;
		map.value.line = machine->line;


		add_map(state, &map, op, machine);
		//printf("%u	", map.value.line);
		//printf("0x%x\n", map.key.addr);
	//}

	return;
}


