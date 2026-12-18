#ifndef _MPU_OPS_H_
#define _MPU_OPS_H_

#include "std_types.h"

struct MpuAddressMap;

extern Std_ReturnType mpu_get_data8(CoreIdType core_id, AthrillAddrType addr, uint8 *data);
extern Std_ReturnType mpu_get_data8_for(struct MpuAddressMap *map, CoreIdType core_id, AthrillAddrType addr, uint8 *data);
extern Std_ReturnType mpu_get_data16(CoreIdType core_id, AthrillAddrType addr, uint16 *data);
extern Std_ReturnType mpu_get_data16_for(struct MpuAddressMap *map, CoreIdType core_id, AthrillAddrType addr, uint16 *data);
extern Std_ReturnType mpu_get_data32(CoreIdType core_id, AthrillAddrType addr, uint32 *data);
extern Std_ReturnType mpu_get_data32_for(struct MpuAddressMap *map, CoreIdType core_id, AthrillAddrType addr, uint32 *data);

extern Std_ReturnType mpu_put_data8(CoreIdType core_id, AthrillAddrType addr, uint8 data);
extern Std_ReturnType mpu_put_data8_for(struct MpuAddressMap *map, CoreIdType core_id, AthrillAddrType addr, uint8 data);
extern Std_ReturnType mpu_put_data16(CoreIdType core_id, AthrillAddrType addr, uint16 data);
extern Std_ReturnType mpu_put_data16_for(struct MpuAddressMap *map, CoreIdType core_id, AthrillAddrType addr, uint16 data);
extern Std_ReturnType mpu_put_data32(CoreIdType core_id, AthrillAddrType addr, uint32 data);
extern Std_ReturnType mpu_put_data32_for(struct MpuAddressMap *map, CoreIdType core_id, AthrillAddrType addr, uint32 data);

extern Std_ReturnType mpu_get_pointer(CoreIdType core_id, AthrillAddrType addr, uint8 **data);
extern Std_ReturnType mpu_get_memory_window(CoreIdType core_id, AthrillAddrType addr,
	AthrillAddrType *start, AthrillAddrType *size, uint8 **data, std_bool *writable);
extern Std_ReturnType mpu_get_host_memory(CoreIdType core_id, AthrillAddrType addr,
	AthrillAddrType size, std_bool write, uint8 **data);


/*
 * the following enum values must be equal MemoryAddressImplType(cpuemu_ops.h).
 */
typedef enum {
    MpuAddressGetType_ROM = 0,
    MpuAddressGetType_RAM,
    MpuAddressGetType_MMAP,
    MpuAddressGetType_MALLOC,
} MpuAddressGetType;
#define MPU_MALLOC_REGION_UNIT_SIZE         1024    /* KB */
#define MPU_MALLOC_REGION_UNIT_GROUP_NUM    10      /* 10MB */

extern uint8 *mpu_address_set_rom_ram(MpuAddressGetType getType, AthrillAddrType addr, AthrillAddrType size, void *mmap_addr);
extern uint8 *mpu_address_set_dev(AthrillAddrType addr, AthrillAddrType size, void *handler);
extern uint8 *mpu_address_get_rom(AthrillAddrType addr, AthrillAddrType size);
extern uint8 *mpu_address_get_ram(AthrillAddrType addr, AthrillAddrType size);
extern void mpu_address_set_malloc_region(AthrillAddrType addr, AthrillAddrType size);

#endif /* _MPU_OPS_H_ */
