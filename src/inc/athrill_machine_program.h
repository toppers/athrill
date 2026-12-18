#ifndef ATHRILL_MACHINE_PROGRAM_H
#define ATHRILL_MACHINE_PROGRAM_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
	struct ElfSectionState *sections;
	struct ElfDwarfAbbrevState *abbrev;
	struct ElfDwarfInfoState *info;
	struct ElfDwarfLineState *line;
	struct ElfDwarfLocState *locations;
	struct ElfDwarfOpsState *ops;
	struct SymbolState *symbols;
	struct DwarfDataTypeState *types;
	struct FileAddressMappingState *source;
	struct HashState *hash;
	struct HostFunctionState *host_functions;
} MachineProgram;

const MachineProgram *athrill_current_program(void);

#ifdef __cplusplus
}
#endif

#endif
