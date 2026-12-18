#ifndef _SYMBOL_OPS_H_
#define _SYMBOL_OPS_H_

#include "std_types.h"
#include "cpu_config.h"

typedef struct {
	char *name;
	AthrillAddrType addr;
	uint32 size;
	uint32 enter_sp[CPU_CONFIG_CORE_NUM];
} DbgSymbolType;

typedef struct SymbolState SymbolState;

uint32 symbol_get_func_num_from(SymbolState *state);
uint32 symbol_get_gl_num_from(SymbolState *state);
int symbol_get_func_from(SymbolState *state, char *funcname, uint32 func_len, AthrillAddrType *addrp, uint32 *size);
AthrillAddrType symbol_glid2gladdr_from(SymbolState *state, int id);
int symbol_gl_add_from(SymbolState *state, DbgSymbolType *sym);
int symbol_func_add_from(SymbolState *state, DbgSymbolType *sym);
int symbol_pc2funcid_from(SymbolState *state, AthrillAddrType pc, AthrillAddrType *funcaddr);
char * symbol_funcid2funcname_from(SymbolState *state, int id);
AthrillAddrType symbol_funcid2funcaddr_from(SymbolState *state, int id);
int symbol_addr2glid_from(SymbolState *state, AthrillAddrType addr, AthrillAddrType *gladdr);
char * symbol_glid2glname_from(SymbolState *state, int id);

extern uint32 symbol_get_func_num(void);
extern uint32 symbol_get_gl_num(void);

/*
 * The name under which an ELF symbol is registered: without its leading
 * underscore (the V850 toolchain prefixes C symbols with one) unless
 * keep_prefix, which DISABLE_SYMBOL_UNDERSCORE sets. A name that does not
 * start with an underscore is kept whole.
 */
extern const char *symbol_registered_name(const char *elf_name, std_bool keep_prefix);
extern int symbol_get_func(char *funcname, uint32 func_len, AthrillAddrType *addrp, uint32 *size);
extern char * symbol_pc2func(AthrillAddrType pc);
extern int symbol_pc2funcid(AthrillAddrType pc, AthrillAddrType *funcaddr);
extern char * symbol_funcid2funcname(int id);
extern AthrillAddrType symbol_funcid2funcaddr(int id);
extern int symbol_get_gl(char *gl_name, uint32 gl_len, AthrillAddrType *addrp, uint32 *size);

extern int symbol_addr2glid(AthrillAddrType addr, AthrillAddrType *gladdr);
extern char * symbol_glid2glname(int id);
extern AthrillAddrType symbol_glid2gladdr(int id);

extern void symbol_print_gl(char *gl_name, uint32 show_num);
extern void symbol_print_func(char *gl_name, uint32 show_num);


extern int symbol_gl_add(DbgSymbolType *sym);
extern int symbol_func_add(DbgSymbolType *sym);
extern uint32 symbol_funcid2funcsize(int id);


extern uint32 symbol_get_entered_sp(int funcid, uint32 core_id);
extern void symbol_set_pc(int funcid, uint32 core_id, uint32 sp);


#endif /* _SYMBOL_OPS_H_ */
