#ifndef _CPUEMU_OPS_H_
#define _CPUEMU_OPS_H_

#include "std_types.h"
#include "cpu_config.h"
#include "target_cpu.h"
#include "cpu_config_ops.h"
#include "athrill_device_bus.h"
#ifdef OS_LINUX
#include <sys/time.h>
#endif /* OS_LINUX */

typedef struct CpuEmuElapsType {
	uint64	total_clocks;
	uint64	intr_clocks;
	int     core_id_num;
	uint64  cpu_clocks[CPU_CONFIG_CORE_NUM];
#ifdef OS_LINUX
	struct timeval elaps_tv;
#endif /* OS_LINUX */
} CpuEmuElapsType;
extern void cpuemu_init(void *(*cpu_run)(void *), void *opt);
extern void cpuemu_get_elaps(CpuEmuElapsType *elaps);
extern void cpuemu_start_elaps(void);
extern void cpuemu_end_elaps(void);
extern uint32 cpuemu_get_retaddr(CoreIdType core_id);
extern Std_ReturnType cpuemu_get_addr_pointer(AthrillAddrType addr, uint8 **data);
extern void cpuemu_get_register(CoreIdType core_id, TargetCoreType *cpu);

extern void *cpuemu_thread_run(void* arg);
extern uint64 cpuemu_get_clock(void);
extern uint32 cpuemu_get_cpu_frequency(void);
extern uint64 cpuemu_get_cpu_end_clock(void);
extern void cpuemu_set_cpu_end_clock(uint64 clock);
extern void cpuemu_set_entry_addr(AthrillAddrType entry_addr);
extern void cpuemu_reset(void);


extern Std_ReturnType cpuemu_set_comm_fifocfg(const char* fifocfg);
extern const char* cpuemu_get_comm_rx_fifo(void);
extern const char* cpuemu_get_comm_tx_fifo(void);

extern Std_ReturnType cpuemu_symbol_set(void);

extern void cpuemu_raise_intr(uint32 intno);


/*
 * the following enum values must be equal MpuAddressGetType(mpu_ops.h).
 */
typedef enum {
	MemoryAddressImplType_ROM = 0,
	MemoryAddressImplType_RAM,
	MemoryAddressImplType_MMAP,
	MemoryAddressImplType_MALLOC,
	MemoryAddressImplType_DEV,
} MemoryAddressImplType;

typedef struct {
	MemoryAddressImplType type;
	AthrillAddrType	start;				/* unit:byte */
	AthrillAddrType	size;				/* unit:KB */
	void *mmap_addr;
	void *extdev_handle;
	std_bool region_executable;				/* X */
	std_bool region_elf_load_from_vaddr;	/* V */
} MemoryAddressType;

typedef struct {
	uint32				rom_num;
	MemoryAddressType	*rom;
	uint32				ram_num;
	MemoryAddressType	*ram;
	uint32				dev_num;
	MemoryAddressType	*dev;
} MemoryAddressMapType;
extern Std_ReturnType cpuemu_load_memmap(const char *path, MemoryAddressMapType *map);

extern Std_ReturnType cpuemu_load_devcfg(const char *path);
extern Std_ReturnType cpuemu_get_devcfg_value(const char* key, uint32 *value);
extern Std_ReturnType cpuemu_get_devcfg_value_hex(const char* key, uint32 *value);
extern Std_ReturnType cpuemu_get_devcfg_string(const char* key, char **value);
/* The machine handle is borrowed from the caller. */
uint32 athrill_machine_index(void *machine);
Std_ReturnType athrill_machine_get_devcfg_string(void *machine, const char *key, char **value, std_bool echo);
Std_ReturnType athrill_machine_get_devcfg_value(void *machine, const char *key, uint32 *value);
Std_ReturnType athrill_machine_get_devcfg_value_hex(void *machine, const char *key, uint32 *value);
/* The buses between the machines, for the device runtime of the target. ops is NULL without them. */
typedef struct {
	const AthrillDeviceBusOps *ops;
	AthrillDeviceBus *bus;
	uint32_t machine;	/* for ops->open(): its number on the command line */
} AthrillMachineDeviceBus;
AthrillMachineDeviceBus athrill_machine_device_bus(void *machine);
extern Std_ReturnType cpuemu_get_devcfg_string_pair_at(const char *key, uint32 occurrence,
	char **first, char **second);

#endif /* _CPUEMU_OPS_H_ */
