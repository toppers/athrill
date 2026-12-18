#ifndef _ELF_DWARF_DATA_TYPE_H_
#define _ELF_DWARF_DATA_TYPE_H_

#include "std_types.h"
#include "elf_dwarf_util.h"
#include "elf_dwarf_info.h"

typedef struct DwarfDataTypeState DwarfDataTypeState;

#include "elf_dwarf_data_enum.h"

extern void *dwarf_alloc_data_type(DwarfDataEnumType type);
extern void *dwarf_search_data_type(DwarfDataEnumType type, char *dirname, char *filename, char *typename);
extern void *dwarf_search_data_type_from_die(DwarfDataEnumType type, uint32 die_off);
typedef struct {
	ElfDwarfDieType		*die;
	DwarfDataEnumType	type;
	char				*dirname;
	char				*filename;
	char				*typename;
	uint32				size;
} DwarfDataType;
extern void dwarf_register_data_type(DwarfDataType *entry);
extern ElfPointerArrayType	*dwarf_get_data_types(DwarfDataEnumType type);
extern void dwarf_build_data_type_set(void);
extern void dwarf_enable_data_type_set(void);
extern std_bool dwarf_ensure_data_type_set(void);
extern DwarfDataType *elf_dwarf_get_data_type(uint32 debug_info_offset);

extern Std_ReturnType dwarf_get_real_type_offset(uint32 offset, uint32 *retp);

/*
 * An attribute a builder does not use (for example a DWARF 5 attribute
 * such as DW_AT_deleted) is skipped. The debug information only serves
 * the debugger; it must not stop a run (#96). One note per attribute.
 */
extern void dwarf_skip_unknown_attribute(const char *builder, uint32 die_offset, DwAtType attr_type);

/*
 * ex. uint32
 *
 * info.type = DATA_TYPE_BASE
 * info.name = "uint32"
 * info.size = 4
 */
typedef struct {
	DwarfDataType	info;
	DwAteType		encoding;
} DwarfDataBaseType;

/*
 * ex. uint32 *
 *
 * info.type = DATA_TYPE_POINTER
 * info.name = NULL
 * info.size = 4
 * info.ref = (ref of uint32)
 */
typedef struct {
	DwarfDataType	info;
	DwarfDataType	*ref;
	std_bool			is_valid_ref_debug_info_offset;
	uint32			ref_debug_info_offset;
} DwarfDataPointerType;


/*
 * ex. typedef struct a a_t;
 *
 * info.type = DATA_TYPE_TYPEDEF
 * info.name = "a_t"
 * info.size = sizeof (struct a)
 * info.ref = (ref of struct a )
 */
typedef struct {
	DwarfDataType	info;
	DwarfDataType	*ref;
	std_bool			is_valid_ref_debug_info_offset;
	uint32			ref_debug_info_offset;
} DwarfDataTypedefType;


typedef struct {
	DwarfDataType		info;
	ElfPointerArrayType	*members;
} DwarfDataStructType;

typedef struct {
	char				*name;
	char				*linkage_name;
	uint32				off;
	DwarfDataType		*ref;
	std_bool				is_valid_ref_debug_info_offset;
	uint32				ref_debug_info_offset;
} DwarfDataStructMember;
extern void dwarf_add_struct_member(DwarfDataStructType *obj, DwarfDataStructMember *member);


typedef struct {
	DwarfDataType		info;
	ElfPointerArrayType	*members;
} DwarfDataEnumulatorType;
typedef struct {
	char				*name;
	uint32				const_value;
} DwarfDataEnumMember;
extern void dwarf_add_enum_member(DwarfDataEnumulatorType *obj, char *name, uint32 const_value);


typedef struct {
	DwarfDataType			info;
	DwarfDataType			*ref;
	std_bool					is_valid_ref_debug_info_offset;
	uint32					ref_debug_info_offset;
	DwarfUint32ArrayType	*dimension;
} DwarfDataArrayType;

typedef struct {
	DwarfDataType			info;
	DwarfDataType			*ref;
	std_bool					is_valid_ref_debug_info_offset;
	uint32					ref_debug_info_offset;
} DwarfDataVariableType;

typedef struct {
	char					*name;
	std_bool					isSupported;
	sint32					stackLocOff;
	ElfDwarfAttributeType	*DW_AT_location;
	std_bool					is_valid_ref_debug_info_offset;
	uint32					ref_debug_info_offset;
	DwarfDataType			*ref;
	uint8					location_op;
} DwarfLocalVariableType;

typedef struct {
	DwarfDataType			info;
	uint32					frame_loc_offset;
	ElfPointerArrayType		*variables;
} DwarfDataSubprogramType;
extern void dwarf_add_subprogram_variable(DwarfDataSubprogramType *obj, DwarfLocalVariableType *org_val);

extern DwarfDataSubprogramType *elf_dwarf_search_subprogram(char *funcname);
extern DwarfLocalVariableType *elf_dwarf_search_local_variable(DwarfDataSubprogramType *subprogram, char *local_variable);

extern ElfDwarfDieType *dwarf_get_die(uint32 offset);

extern char *elf_dwarf_get_class_method_linkagename(char *classname, char *methodname);


ElfPointerArrayType	*dwarf_get_data_types_from(DwarfDataTypeState *state, DwarfDataEnumType type);
ElfDwarfDieType *dwarf_get_die_from(DwarfDataTypeState *state, uint32 offset);
void dwarf_skip_unknown_attribute_from(DwarfDataTypeState *state, const char *builder, uint32 die_offset, DwAtType attr_type);
Std_ReturnType dwarf_get_real_type_offset_from(DwarfDataTypeState *state, uint32 offset, uint32 *retp);
DwarfDataType *elf_dwarf_get_data_type_from(DwarfDataTypeState *state, uint32 debug_info_offset);
void dwarf_register_data_type_from(DwarfDataTypeState *state, DwarfDataType *entry);

#endif /* _ELF_DWARF_DATA_TYPE_H_ */
