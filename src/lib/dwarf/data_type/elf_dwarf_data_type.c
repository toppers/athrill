#include "elf_dwarf_data_type.h"
#include "elf_dwarf_data_type_state.h"
#include "athrill_machine_program.h"
#include "elf_dwarf_info.h"
#include "elf_dwarf_base_type.h"
#include "elf_dwarf_struct_type.h"
#include "elf_dwarf_typedef_type.h"
#include "elf_dwarf_pointer_type.h"
#include "elf_dwarf_array_type.h"
#include "elf_dwarf_enum_type.h"
#include "elf_dwarf_variable_type.h"
#include "elf_dwarf_subprogram_type.h"
#include "assert.h"
#include <stdlib.h>
#include <string.h>
#include "athrill_memory.h"

ElfPointerArrayType	*dwarf_get_data_types_from(DwarfDataTypeState *state, DwarfDataEnumType type)
{
	return state->dwarf_data_type_set[type];
}

ElfPointerArrayType	*dwarf_get_data_types(DwarfDataEnumType type)
{
	return dwarf_get_data_types_from(athrill_current_program()->types, type);
}


typedef void (*parse_func_table_t)(DwarfDataTypeState *state, ElfDwarfDieType *die);

static const parse_func_table_t parse_func_table[DATA_TYPE_NUM] = {
		elf_dwarf_build_base_type_from,
		elf_dwarf_build_struct_type_from,
		elf_dwarf_build_struct_type_from,
		elf_dwarf_build_array_type_from,
		elf_dwarf_build_pointer_type_from,
		elf_dwarf_build_typedef_type_from,
		elf_dwarf_build_enum_type_from,
		elf_dwarf_build_variable_type_from,
		elf_dwarf_build_subprogram_type_from,
		elf_dwarf_build_struct_type_from,
};

static DwarfDataEnumType get_dataType(DwTagType tag)
{
	DwarfDataEnumType ret = DATA_TYPE_NUM;
	switch (tag) {
	case DW_TAG_array_type:
		ret = DATA_TYPE_ARRAY;
		break;
	case DW_TAG_pointer_type:
		ret = DATA_TYPE_POINTER;
		break;
	case DW_TAG_base_type:
		ret = DATA_TYPE_BASE;
		break;
	case DW_TAG_structure_type:
		ret = DATA_TYPE_STRUCT;
		break;
	case DW_TAG_union_type:
		ret = DATA_TYPE_UNION;
		break;
	case DW_TAG_typedef:
		ret = DATA_TYPE_TYPEDEF;
		break;
	case DW_TAG_enumeration_type:
		ret = DATA_TYPE_ENUM;
		break;
	case DW_TAG_variable:
		ret = DATA_TYPE_VARIABLE;
		break;
	case DW_TAG_subprogram:
		ret = DATA_TYPE_SUBPROGRAM;
		break;
	case DW_TAG_class_type:
		ret = DATA_TYPE_CLASS;
		break;
	//case DW_TAG_const_type:
	//	printf("Unknown DW_TAG_const_type\n");
	//	break;
	default:
		break;
	}
	return ret;
}

/*
 * DIE index (#97): .debug_info offset -> DIE and its registered data type.
 *
 * Every lookup by DIE offset used to scan the DIEs or the registered types,
 * which made building the types O(references x DIEs). The table is sized
 * once from the DIE count (load factor <= 2/3, linear probing) and never
 * grows, so it is one buffer from athrill_debug_array_realloc(), which the
 * machine frees with its other debug arrays.
 */
static uint32 die_index_hash(const DwarfDataTypeState *state, uint32 offset)
{
	return (offset * 2654435761U) % state->die_index_size;
}

static DwarfDieIndexEntry *die_index_find(const DwarfDataTypeState *state, uint32 offset)
{
	uint32 i;
	DwarfDieIndexEntry *entry;

	if (state->die_index == NULL) {
		return NULL;
	}
	i = die_index_hash(state, offset);
	for (;;) {
		entry = &state->die_index[i];
		if (entry->die == NULL) {
			return NULL;
		}
		if (entry->offset == offset) {
			return entry;
		}
		i++;
		if (i == state->die_index_size) {
			i = 0;
		}
	}
}

static void die_index_insert(DwarfDataTypeState *state, ElfDwarfDieType *die)
{
	uint32 i = die_index_hash(state, die->offset);
	DwarfDieIndexEntry *entry;

	for (;;) {
		entry = &state->die_index[i];
		if (entry->die == NULL) {
			entry->offset = die->offset;
			entry->die = die;
			entry->dtype = NULL;
			return;
		}
		if (entry->offset == die->offset) {
			/* offsets are unique in .debug_info: keep the first */
			return;
		}
		i++;
		if (i == state->die_index_size) {
			i = 0;
		}
	}
}

static void die_index_build(DwarfDataTypeState *state)
{
	int i_cu;
	int i_die;
	uint32 count = 0;
	uint32 size;
	void *buf;
	ElfDwarfCompilationUnitHeaderType *cu;
	ElfPointerArrayType *units = state->units;

	for (i_cu = 0; i_cu < units->current_array_size; i_cu++) {
		cu = (ElfDwarfCompilationUnitHeaderType *)units->data[i_cu];
		if (cu->dies != NULL) {
			count += cu->dies->current_array_size;
		}
	}
	if (count == 0) {
		return;
	}
	size = count + (count / 2U) + 1U;
	buf = athrill_debug_array_realloc(state->die_index, (size_t)size * sizeof(DwarfDieIndexEntry));
	ASSERT(buf != NULL);
	memset(buf, 0, (size_t)size * sizeof(DwarfDieIndexEntry));
	state->die_index = (DwarfDieIndexEntry *)buf;
	state->die_index_size = size;
	state->die_index_ambiguous = FALSE;

	for (i_cu = 0; i_cu < units->current_array_size; i_cu++) {
		cu = (ElfDwarfCompilationUnitHeaderType *)units->data[i_cu];
		if (cu->dies == NULL) {
			continue;
		}
		for (i_die = 0; i_die < cu->dies->current_array_size; i_die++) {
			die_index_insert(state, (ElfDwarfDieType *)cu->dies->data[i_die]);
		}
	}
}

/* The DIE at offset in any unit, or NULL: the index, else a scan. */
static ElfDwarfDieType *find_die_any_unit(DwarfDataTypeState *state, uint32 offset)
{
	int i_cu;
	int i_die;
	ElfDwarfCompilationUnitHeaderType *cu;
	ElfDwarfDieType *die;
	DwarfDieIndexEntry *entry;
	ElfPointerArrayType *units;

	if (state->die_index != NULL) {
		entry = die_index_find(state, offset);
		return (entry != NULL) ? entry->die : NULL;
	}
	units = (state->units != NULL) ? state->units : elf_dwarf_info_get();
	for (i_cu = 0; i_cu < units->current_array_size; i_cu++) {
		cu = (ElfDwarfCompilationUnitHeaderType *)units->data[i_cu];
		if (cu->dies == NULL) {
			continue;
		}
		for (i_die = 0; i_die < cu->dies->current_array_size; i_die++) {
			die = (ElfDwarfDieType *)cu->dies->data[i_die];
			if (die->offset == offset) {
				return die;
			}
		}
	}
	return NULL;
}

static void dwarf_search_die_recursive(DwarfDataTypeState *state, ElfDwarfDieType *die)
{
	int i_childs;
	ElfDwarfDieType *child;
	DwarfDataEnumType type;

	if (die->attribute == NULL) {
		return;
	}
	type = get_dataType(die->abbrev_info->tag);
	if ((type != DATA_TYPE_NUM) && (parse_func_table[type] != NULL)) {
		//printf("die(%u)=0x%x\n", die->level, die->abbrev_info->tag);
		parse_func_table[type](state, die);
	}
	if (die->children == NULL) {
		return;
	}
	for (i_childs = 0; i_childs < die->children->current_array_size; i_childs++) {
		child = die->children->data[i_childs];
		dwarf_search_die_recursive(state, child);
	}
	return;
}
static void build_types(DwarfDataTypeState *state)
{
	int i_cu;
	int i_die;
	ElfDwarfCompilationUnitHeaderType	*cu;
	ElfDwarfDieType						*die;

	ElfPointerArrayType *compilation_unit_set = state->units;

	for (i_cu = 0; i_cu < compilation_unit_set->current_array_size; i_cu++) {
		cu = (ElfDwarfCompilationUnitHeaderType *)compilation_unit_set->data[i_cu];
		//printf("cu->offset=0x%x\n", cu->offset);
		state->current_cu = cu;
		if (cu->dies == NULL) {
			continue;
		}
		for (i_die = 0; i_die < cu->dies->current_array_size; i_die++) {
			die = (ElfDwarfDieType *)cu->dies->data[i_die];
			if (die->parent != NULL) {
				continue;
			}
			//printf("die->abbrev_code=%u\n", die->abbrev_code);
			//printf("die->children=0x%p\n", die->children);
			dwarf_search_die_recursive(state, die);
		}
	}
	state->current_cu = NULL;
	return;
}
ElfDwarfDieType *dwarf_get_die_from(DwarfDataTypeState *state, uint32 offset)
{
	int i_die;
	ElfDwarfCompilationUnitHeaderType	*cu = state->current_cu;
	ElfDwarfDieType						*die;
	if (cu == NULL) {
		return NULL;
	}
	if (state->die_index != NULL) {
		/* only a DIE of the current unit, as the scan below finds */
		if ((offset < cu->offset) || ((offset - cu->offset) >= (cu->length + 4U))) {
			return NULL;
		}
		die = find_die_any_unit(state, offset);
		return die;
	}
	for (i_die = 0; i_die < cu->dies->current_array_size; i_die++) {
		die = (ElfDwarfDieType *)cu->dies->data[i_die];
		if (die->offset == offset) {
			return die;
		}
	}
	return NULL;
}

ElfDwarfDieType *dwarf_get_die(uint32 offset)
{
	return dwarf_get_die_from(athrill_current_program()->types, offset);
}

static Std_ReturnType get_DW_AT_type_value(DwarfDataTypeState *state, ElfDwarfDieType *die, uint32 *retp)
{
	int i;
	uint32 size;
	ElfDwarfAttributeType *attr;
	ElfDwarfAbbrevType *abbrev;
	DwAtType attr_type;

	if (die->attribute->current_array_size == 0) {
		//printf("get_DW_AT_type_value:not supported:off=0x%x die->attribute->current_array_size=%u\n", die->offset, die->attribute->current_array_size);
		//ASSERT(0);
		return STD_E_NOENT;
	}

	for (i = 0; i < die->attribute->current_array_size; i++) {
		abbrev = (ElfDwarfAbbrevType *)die->abbrev_info;
		attr = (ElfDwarfAttributeType*)die->attribute->data[i];
		attr_type = abbrev->attribute_name->data[i];
		//printf("get_DW_AT_type_value:off=0x%x 0x%x\n", die->offset, attr_type);
		switch (attr_type) {
		case DW_AT_type:
			*retp = elf_dwarf_info_get_value(abbrev->attribute_form->data[i], attr, &size);
			return STD_E_OK;
		case DW_AT_prototyped:
		case DW_AT_byte_size:
		case DW_AT_name:
			//printf("Not Supported:get_DW_AT_type_value:off=0x%x 0x%x\n", die->offset, attr_type);
			return STD_E_NOENT;
		default:
			dwarf_skip_unknown_attribute_from(state, "type", die->offset, attr_type);
			break;
		}
	}
	/* No DW_AT_type: the caller treats the type as unknown. */
	return STD_E_NOENT;
}

void dwarf_skip_unknown_attribute_from(DwarfDataTypeState *state, const char *builder, uint32 die_offset, DwAtType attr_type)
{
	uint32 type = (uint32)attr_type;

	if (type < DWARF_AT_NOTE_RANGE) {
		if ((state->noted[type / 8U] & (uint8)(1U << (type % 8U))) != 0U) {
			return;
		}
		state->noted[type / 8U] |= (uint8)(1U << (type % 8U));
	}
	else {
		if (state->noted_out_of_range) {
			return;
		}
		state->noted_out_of_range = TRUE;
	}
	printf("WARNING: DWARF: skipped unsupported attribute 0x%x (%s, first at die 0x%x)\n",
		type, builder, die_offset);
}

void dwarf_skip_unknown_attribute(const char *builder, uint32 die_offset, DwAtType attr_type)
{
	dwarf_skip_unknown_attribute_from(athrill_current_program()->types, builder, die_offset, attr_type);
}


Std_ReturnType dwarf_get_real_type_offset_from(DwarfDataTypeState *state, uint32 offset, uint32 *retp)
{
	uint32 ret_offset;
	ElfDwarfDieType						*die;
	DwarfDataEnumType					type;
	Std_ReturnType err;

	/* follow DIEs that are no data type here (const, volatile, ...) to one that is */
	for (;;) {
		die = find_die_any_unit(state, offset);
		if (die == NULL) {
			ASSERT(0);
			return STD_E_NOENT;
		}
		if (die->abbrev_info->tag == DW_TAG_subroutine_type) {
			//printf("Not supported:dwarf_get_real_type_offset(0x%x) DW_TAG_subroutine_type\n", die->offset);
			return STD_E_NOENT;
		}
		type = get_dataType(die->abbrev_info->tag);
		if (type != DATA_TYPE_NUM) {
			*retp = die->offset;
			return STD_E_OK;
		}
		//printf("tag=0x%x\n", die->abbrev_info->tag);
		err = get_DW_AT_type_value(state, die, &ret_offset);
		if (err != STD_E_OK) {
			//printf("err = %d\n", err);
			return err;
		}
		offset = ret_offset;
	}
}

Std_ReturnType dwarf_get_real_type_offset(uint32 offset, uint32 *retp)
{
	return dwarf_get_real_type_offset_from(athrill_current_program()->types, offset, retp);
}


DwarfDataType *elf_dwarf_get_data_type_from(DwarfDataTypeState *state, uint32 debug_info_offset)
{
	int i;
	int j;
	DwarfDieIndexEntry *entry;

	if ((state->die_index != NULL) && (state->die_index_ambiguous == FALSE)) {
		/* each DIE has at most one type, so the order of kinds below does not matter */
		entry = die_index_find(state, debug_info_offset);
		return (entry != NULL) ? (DwarfDataType *)entry->dtype : NULL;
	}
	for (i = 0; i < DATA_TYPE_NUM; i++) {
		if (state->dwarf_data_type_set[i] == NULL) {
			continue;
		}
		for (j = 0; j < state->dwarf_data_type_set[i]->current_array_size; j++) {
			DwarfDataType *dtype = (DwarfDataType*)state->dwarf_data_type_set[i]->data[j];
			if (dtype->die->offset == debug_info_offset) {
				//printf("debug_info_offset=0x%x\n", debug_info_offset);
				//printf("type=0x%x %s\n", dtype->type, dtype->typename);
				return dtype;
			}
		}
	}
	return NULL;
}

DwarfDataType *elf_dwarf_get_data_type(uint32 debug_info_offset)
{
	return elf_dwarf_get_data_type_from(athrill_current_program()->types, debug_info_offset);
}

static void resolve_reference(DwarfDataTypeState *state)
{
	elf_dwarf_resolve_typedef_type_from(state);
	elf_dwarf_resolve_pointer_type_from(state);
	elf_dwarf_resolve_array_type_from(state);
	elf_dwarf_resolve_struct_type_from(state);
	elf_dwarf_resolve_variable_type_from(state);
	elf_dwarf_resolve_subprogram_type_from(state);
	return;
}

/*
 * 1) build definition
 * 2) resolve reference
 */
static void dwarf_build_data_type_set_from(DwarfDataTypeState *state)
{
	state->units = elf_dwarf_info_get();
	die_index_build(state);
	build_types(state);
	resolve_reference(state);
	state->units = NULL;
}

void dwarf_build_data_type_set(void)
{
	dwarf_build_data_type_set_from(athrill_current_program()->types);
}

/*
 * The variable types serve only the debugger's print command. Building
 * them for a large program (PX4: ~26 MB of DWARF 4) takes minutes, so the
 * loader only enables them and the first print builds them.
 */

void dwarf_enable_data_type_set(void)
{
	DwarfDataTypeState *state = athrill_current_program()->types;
	state->data_type_set_enabled = TRUE;
}

std_bool dwarf_ensure_data_type_set(void)
{
	DwarfDataTypeState *state = athrill_current_program()->types;
	if (state->data_type_set_enabled == FALSE) {
		return FALSE;
	}
	if (state->data_type_set_built == FALSE) {
		state->data_type_set_built = TRUE;
		printf("INFO: building DWARF variable types for the first print ...\n");
		dwarf_build_data_type_set_from(state);
	}
	return TRUE;
}

void *dwarf_alloc_data_type(DwarfDataEnumType type)
{
	uint32 size;
	DwarfDataType *obj;

	switch (type) {
	case DATA_TYPE_BASE:
		size = sizeof(DwarfDataBaseType);
		break;
	case DATA_TYPE_STRUCT:
		size = sizeof(DwarfDataStructType);
		break;
	case DATA_TYPE_CLASS:
		size = sizeof(DwarfDataStructType);
		break;
	case DATA_TYPE_UNION:
		size = sizeof(DwarfDataStructType);
		break;
	case DATA_TYPE_ARRAY:
		size = sizeof(DwarfDataArrayType);
		break;
	case DATA_TYPE_POINTER:
		size = sizeof(DwarfDataPointerType);
		break;
	case DATA_TYPE_TYPEDEF:
		size = sizeof(DwarfDataTypedefType);
		break;
	case DATA_TYPE_ENUM:
		size = sizeof(DwarfDataEnumulatorType);
		break;
	case DATA_TYPE_VARIABLE:
		size = sizeof(DwarfDataVariableType);
		break;
	case DATA_TYPE_SUBPROGRAM:
		size = sizeof(DwarfDataSubprogramType);
		break;
	default:
		ASSERT(0);
		break;
	}
	obj = (DwarfDataType *)elf_obj_alloc(size);
	obj->type = type;
	return obj;
}

void *dwarf_search_data_type(DwarfDataEnumType type, char *dirname, char *filename, char *typename)
{
	DwarfDataTypeState *state = athrill_current_program()->types;
	int i;
#if 0
	int dirlen = strlen(dirname);
	int filelen = strlen(filename);
#endif
	int typelen = strlen(typename);

	//printf("type=%u name=%s\n", type, typename);
	if (type >= DATA_TYPE_NUM) {
		return NULL;
	}
	if (state->dwarf_data_type_set[type] == NULL) {
		return NULL;
	}

	for (i = 0; i < state->dwarf_data_type_set[type]->current_array_size; i++) {
		int len;
		DwarfDataType *entry = (DwarfDataType *)state->dwarf_data_type_set[type]->data[i];

		//printf("entry(0x%p\n", entry);
		if (entry->typename == NULL) {
			continue;
		}
		len = strlen(entry->typename);
		//printf("in_len=%u chk_len=%u in_name=%s chk_name=%s\n", typelen, len, typename, entry->typename);
		if (typelen != len) {
			continue;
		}
		if (strncmp(typename, entry->typename, len) != 0) {
			continue;
		}
#if 0
		len = strlen(entry->dirname);
		if (dirlen != len) {
			continue;
		}
		if (strncmp(dirname, entry->dirname, len) == 0) {
			continue;
		}
		len = strlen(entry->filename);
		if (filelen != len) {
			continue;
		}
		if (strncmp(filename, entry->filename, len) == 0) {
			continue;
		}
#endif

		return entry;
	}
	return NULL;
}
void *dwarf_search_data_type_from_die(DwarfDataEnumType type, uint32 die_off)
{
	DwarfDataTypeState *state = athrill_current_program()->types;
	int i;
	DwarfDieIndexEntry *slot;
	DwarfDataType *dtype;

	if (type >= DATA_TYPE_NUM) {
		return NULL;
	}
	if (state->dwarf_data_type_set[type] == NULL) {
		return NULL;
	}
	if ((state->die_index != NULL) && (state->die_index_ambiguous == FALSE)) {
		slot = die_index_find(state, die_off);
		dtype = (slot != NULL) ? (DwarfDataType *)slot->dtype : NULL;
		if ((dtype != NULL) && (dtype->type == type)) {
			return dtype;
		}
		return NULL;
	}

	for (i = 0; i < state->dwarf_data_type_set[type]->current_array_size; i++) {
		DwarfDataType *entry = (DwarfDataType *)state->dwarf_data_type_set[type]->data[i];
		if (entry->die->offset == die_off) {
			return entry;
		}
	}
	return NULL;
}

void dwarf_register_data_type_from(DwarfDataTypeState *state, DwarfDataType *entry)
{
	if (entry->type >= DATA_TYPE_NUM) {
		return;
	}
	if (state->dwarf_data_type_set[entry->type] == NULL) {
		state->dwarf_data_type_set[entry->type] = elf_array_alloc();
	}
	//printf("type=%u reg data=%s\n", entry->type, entry->typename);

	elf_array_add_entry(state->dwarf_data_type_set[entry->type], entry);

	if (state->die_index != NULL) {
		DwarfDieIndexEntry *slot = die_index_find(state, entry->die->offset);
		if ((slot != NULL) && (slot->dtype == NULL)) {
			slot->dtype = entry;
		}
		else {
			/* not expected: keep the scans' first-registered answer */
			state->die_index_ambiguous = TRUE;
		}
	}
	return;
}

void dwarf_register_data_type(DwarfDataType *entry)
{
	dwarf_register_data_type_from(athrill_current_program()->types, entry);
}


void dwarf_add_struct_member(DwarfDataStructType *obj, DwarfDataStructMember *org_mem)
{
	DwarfDataStructMember *member;

	member = (DwarfDataStructMember*)elf_obj_alloc(sizeof(DwarfDataStructMember));
	*member = *org_mem;
	if (obj->members == NULL) {
		obj->members = elf_array_alloc();
	}

	elf_array_add_entry(obj->members, member);

	return;
}


void dwarf_add_subprogram_variable(DwarfDataSubprogramType *obj, DwarfLocalVariableType *org_val)
{
	DwarfLocalVariableType *val;

	val = (DwarfLocalVariableType*)elf_obj_alloc(sizeof(DwarfLocalVariableType));
	*val = *org_val;
	if (obj->variables == NULL) {
		obj->variables = elf_array_alloc();
	}

	elf_array_add_entry(obj->variables, val);

	return;
}

void dwarf_add_enum_member(DwarfDataEnumulatorType *obj, char *name, uint32 const_value)
{
	DwarfDataEnumMember *member;

	member = (DwarfDataEnumMember*)elf_obj_alloc(sizeof(DwarfDataEnumMember));
	member->name = name;
	member->const_value = const_value;
	if (obj->members == NULL) {
		obj->members = elf_array_alloc();
	}

	elf_array_add_entry(obj->members, member);

	return;
}

