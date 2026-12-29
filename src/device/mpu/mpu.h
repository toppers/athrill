#ifndef _MPU_H_
#define _MPU_H_

#include "std_types.h"
#include "std_errno.h"
#include "mpu_types.h"
#include "mpu_config.h"
#include "athrill_bus_log.h"
#include "athrill_state.h"

struct MallocRegionGroup;

typedef struct {
	uint32 group_num;
	struct MallocRegionGroup **groups;
} MpuMallocState;

typedef struct MpuAddressMap {
	MpuAddressRegionType	map[MPU_CONFIG_REGION_NUM];
	uint32					dynamic_map_num;
	MpuAddressRegionType	*dynamic_map;
	/* One-based indices keep the empty hint zero and survive reallocation. */
	uint32 read_hint;
	uint32 write_hint;
	MpuMallocState malloc_state;
	BusAccessLog log;
} MpuAddressMapType;

#ifdef __cplusplus
extern "C" {
#endif

void mpu_malloc_state(MpuAddressMapType *map, const AthrillStateIo *io);

#ifdef ATHRILL_ENABLE_MULTI_INSTANCE
/* A target opting in must define this template with its static regions. */
extern const MpuAddressMapType athrill_initial_mpu_address_map;
#ifdef ATHRILL_TARGET_MPU_INIT
void target_mpu_init(MpuAddressMapType *map);
#endif
MpuAddressMapType *athrill_current_mpu(void);
#define mpu_address_map (*athrill_current_mpu())
#define ATHRILL_MPU_MAP_DEFINITION const MpuAddressMapType athrill_initial_mpu_address_map
#else
extern MpuAddressMapType mpu_address_map;
#define ATHRILL_MPU_MAP_DEFINITION MpuAddressMapType mpu_address_map
#endif

#ifdef __cplusplus
}
#endif

extern void mpu_add_dynamic_map(MpuAddressRegionType *p);
extern MpuAddressRegionType *mpu_search_dynamic_map(AthrillAddrType start, AthrillAddrType size);

#endif /* _MPU_H_ */
