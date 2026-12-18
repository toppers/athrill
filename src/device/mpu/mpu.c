#include "cpu_config.h"
#include "mpu.h"
#include "mpu_ops.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "assert.h"
#include "mpu_malloc.h"
#include "athrill_machine_thread.h"
#ifdef EXDEV_ENABLE
#include "athrill_device.h"
#include "athrill_exdev.h"
#include "shared_library.h"
#endif

static Std_ReturnType memory_get_data8(MpuAddressRegionType *region, CoreIdType core_id, AthrillAddrType addr, uint8 *data);
static Std_ReturnType memory_get_data16(MpuAddressRegionType *region, CoreIdType core_id, AthrillAddrType addr, uint16 *data);
static Std_ReturnType memory_get_data32(MpuAddressRegionType *region, CoreIdType core_id, AthrillAddrType addr, uint32 *data);
static Std_ReturnType memory_put_data8(MpuAddressRegionType *region, CoreIdType core_id, AthrillAddrType addr, uint8 data);
static Std_ReturnType memory_put_data16(MpuAddressRegionType *region, CoreIdType core_id, AthrillAddrType addr, uint16 data);
static Std_ReturnType memory_put_data32(MpuAddressRegionType *region, CoreIdType core_id, AthrillAddrType addr, uint32 data);
static Std_ReturnType memory_get_pointer(MpuAddressRegionType *region, CoreIdType core_id, AthrillAddrType addr, uint8 **data);

MpuAddressRegionOperationType	default_memory_operation = {
		.get_data8 		= 	memory_get_data8,
		.get_data16		=	memory_get_data16,
		.get_data32		=	memory_get_data32,

		.put_data8 		= 	memory_put_data8,
		.put_data16		=	memory_put_data16,
		.put_data32		=	memory_put_data32,

		.get_pointer	= memory_get_pointer
};

/* The full access must lie inside the region after applying its mask. */
static inline std_bool region_covers(const MpuAddressRegionType *region, AthrillAddrType addr, AthrillAddrType size)
{
	AthrillAddrType start = region->start;
	AthrillAddrType end = start + region->size;
	AthrillAddrType paddr = addr & region->mask;
	AthrillAddrType paddr_end = paddr + size;

	return (start <= paddr) && (paddr < end) && (start < paddr_end) && (paddr_end <= end);
}

static inline MpuAddressRegionType *search_region(MpuAddressMapType *map, uint32 *hint,
	AthrillAddrType addr, AthrillAddrType size, const char *caller)
{
	uint32 i;

	if (hint != NULL && *hint != 0U && *hint <= map->dynamic_map_num) {
		MpuAddressRegionType *region = &map->dynamic_map[*hint - 1U];
		if (region->data != NULL && region_covers(region, addr, size)) {
			return region;
		}
	}
	for (i = 0U; i < map->dynamic_map_num; i++) {
		MpuAddressRegionType *region = &map->dynamic_map[i];
		if (region_covers(region, addr, size)) {
			if (region->data == NULL) {
				return NULL;
			}
			if (hint != NULL) {
				*hint = i + 1U;
			}
			return region;
		}
	}
	for (i = 0U; i < MPU_CONFIG_REGION_NUM; i++) {
		if (region_covers(&map->map[i], addr, size)) {
			return &map->map[i];
		}
	}
	printf("%s():search_region:not found error:addr=0x%" ATHRILL_ADDR_HEX_FORMAT "\n", caller, addr);
	return NULL;
}

#ifdef SEARCH_REGION_OPTIMIZE
#define REGION_HINT(map, member) (&(map)->member)
#define READ_SEARCH_NAME "search_region_r"
#else
#define REGION_HINT(map, member) NULL
#define READ_SEARCH_NAME "search_region"
#endif

static MpuAddressRegionType *mpu_address_search_region(MpuAddressMapType *map, AthrillAddrType addr, AthrillAddrType size)
{
	uint32 i;

	for (i = 0U; i < map->dynamic_map_num; i++) {
		if (region_covers(&map->dynamic_map[i], addr, size)) {
			return &map->dynamic_map[i];
		}
	}
	return NULL;
}

uint8 *mpu_address_get_rom(AthrillAddrType addr, AthrillAddrType size)
{
	MpuAddressMapType *map = &mpu_address_map;
	MpuAddressRegionType *region = NULL;

	region = mpu_address_search_region(map, addr, size);
	if ((region != NULL) && (region->type == READONLY_MEMORY)) {
		return region->data;
	}
	return NULL;
}
uint8 *mpu_address_get_ram(AthrillAddrType addr, AthrillAddrType size)
{
	MpuAddressMapType *map = &mpu_address_map;
	MpuAddressRegionType *region = NULL;

	region = mpu_address_search_region(map, addr, size);
	if ((region != NULL) && (region->type == GLOBAL_MEMORY)) {
		return region->data;
	}
	return NULL;
}

uint8 *mpu_address_set_rom_ram(MpuAddressGetType getType, AthrillAddrType addr, AthrillAddrType size, void *mmap_addr)
{
	MpuAddressMapType *map = &mpu_address_map;
	MpuAddressRegionType *region = NULL;

	region = mpu_address_search_region(map, addr, size);

	if (region == NULL) {
		map->dynamic_map_num++;
		map->dynamic_map = realloc(map->dynamic_map, (sizeof(MpuAddressRegionType)) * map->dynamic_map_num);
		ASSERT(map->dynamic_map != NULL);
		map->dynamic_map[map->dynamic_map_num -1].start = addr;
		map->dynamic_map[map->dynamic_map_num -1].is_malloc = FALSE;

		map->dynamic_map[map->dynamic_map_num -1].permission	= MPU_ADDRESS_REGION_PERM_ALL;
		map->dynamic_map[map->dynamic_map_num -1].mask		= MPU_ADDRESS_REGION_MASK_ALL;
		map->dynamic_map[map->dynamic_map_num -1].ops			= &default_memory_operation;

		if (getType == MpuAddressGetType_ROM) {
			map->dynamic_map[map->dynamic_map_num -1].type = READONLY_MEMORY;
			map->dynamic_map[map->dynamic_map_num -1].size = size;
			#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
			if (!athrill_machine_is_process(athrill_current_thread_machine())) {
				map->dynamic_map[map->dynamic_map_num -1].data = calloc(1U, size);
			}
			else
#endif
			{
				map->dynamic_map[map->dynamic_map_num -1].data = malloc(size);
			}
		}
		else if (getType == MpuAddressGetType_RAM) {
			map->dynamic_map[map->dynamic_map_num -1].type = GLOBAL_MEMORY;
			map->dynamic_map[map->dynamic_map_num -1].size = size;
			map->dynamic_map[map->dynamic_map_num -1].data = calloc(1U, size);
		}
		else {
#ifdef OS_LINUX
			map->dynamic_map[map->dynamic_map_num -1].size = size;
			if (getType == MpuAddressGetType_MMAP) {
				/* MMAP */
				map->dynamic_map[map->dynamic_map_num -1].type = GLOBAL_MEMORY;
				map->dynamic_map[map->dynamic_map_num -1].data = mmap_addr;
			}
			else if (getType == MpuAddressGetType_MALLOC) {
				/* MALLOC */
				map->dynamic_map[map->dynamic_map_num -1].type = GLOBAL_MEMORY;
				map->dynamic_map[map->dynamic_map_num -1].is_malloc = TRUE;
				map->dynamic_map[map->dynamic_map_num -1].data = NULL;
			}
#endif /* OS_LINUX */
		}
		if (getType == MpuAddressGetType_MALLOC) {
			ASSERT(map->dynamic_map[map->dynamic_map_num -1].data == NULL);
		}
		else {
			ASSERT(map->dynamic_map[map->dynamic_map_num -1].data != NULL);
		}
		return map->dynamic_map[map->dynamic_map_num -1].data;
	}
	else {
		return region->data;
	}
}
#ifdef EXDEV_ENABLE
uint8 *mpu_address_set_dev(AthrillAddrType addr, AthrillAddrType size, void *handler)
{
	MpuAddressMapType *map = &mpu_address_map;
	MpuAddressRegionType *region = NULL;
	char error_message[512];
	AthrillExDeviceType *exdev;

	region = mpu_address_search_region(map, addr, size);
	if (region != NULL) {
		printf("ERROR: addr=0x%" ATHRILL_ADDR_HEX_FORMAT " size=%" ATHRILL_ADDR_DEC_FORMAT " already found existing region(soff=0x%" ATHRILL_ADDR_HEX_FORMAT " size=%" ATHRILL_ADDR_DEC_FORMAT ")\n",
				addr, size, region->start, region->size);
		return NULL;
	}
	exdev = athrill_shared_library_symbol(
		handler, "athrill_ex_device", error_message, sizeof(error_message));
	if (exdev == NULL) {
		printf("ERROR: addr=0x%" ATHRILL_ADDR_HEX_FORMAT " size=%" ATHRILL_ADDR_DEC_FORMAT " can not load exdev symbol: %s\n",
				addr, size, error_message);
		return NULL;
	}
	if (exdev->devinit == NULL) {
		printf("ERROR: addr=0x%" ATHRILL_ADDR_HEX_FORMAT " size=%" ATHRILL_ADDR_DEC_FORMAT " not found ex_device_init\n", addr, size);
		return NULL;
	}
	if (exdev->supply_clock == NULL) {
		printf("ERROR: addr=0x%" ATHRILL_ADDR_HEX_FORMAT " size=%" ATHRILL_ADDR_DEC_FORMAT " not found ex_device_supply_clock\n", addr, size);
		return NULL;
	}

	if (exdev->ops == NULL) {
		printf("INFO: addr=0x%" ATHRILL_ADDR_HEX_FORMAT " size=%" ATHRILL_ADDR_DEC_FORMAT ": default memory operation\n", addr, size);
		exdev->ops = &default_memory_operation;
	}
	if (exdev->datap == NULL) {
		printf("INFO: addr=0x%" ATHRILL_ADDR_HEX_FORMAT " size=%" ATHRILL_ADDR_DEC_FORMAT ": default memory\n", addr, size);
		exdev->datap = malloc(size);
		ASSERT(exdev->datap != NULL);
		memset(exdev->datap, 0, size);
	}

	map->dynamic_map_num++;
	map->dynamic_map = realloc(map->dynamic_map, (sizeof(MpuAddressRegionType)) * map->dynamic_map_num);
	ASSERT(map->dynamic_map != NULL);
	map->dynamic_map[map->dynamic_map_num -1].type = DEVICE;
	map->dynamic_map[map->dynamic_map_num -1].start = addr;
	map->dynamic_map[map->dynamic_map_num -1].size = size;
	map->dynamic_map[map->dynamic_map_num -1].is_malloc = FALSE;

	map->dynamic_map[map->dynamic_map_num -1].permission	= MPU_ADDRESS_REGION_PERM_ALL;
	map->dynamic_map[map->dynamic_map_num -1].mask		= MPU_ADDRESS_REGION_MASK_ALL;
	map->dynamic_map[map->dynamic_map_num -1].data		= (uint8*)exdev->datap;
	map->dynamic_map[map->dynamic_map_num -1].ops			= exdev->ops;

	device_add_athrill_exdev(
		exdev,
		&map->dynamic_map[map->dynamic_map_num -1],
		handler);
	return map->dynamic_map[map->dynamic_map_num -1].data;
}
#endif

void mpu_address_set_malloc_region(AthrillAddrType addr, AthrillAddrType size)
{
	MpuAddressMapType *map = &mpu_address_map;
	MpuAddressRegionType *region = NULL;

	region = mpu_address_search_region(map, addr, size);

	mpu_malloc_add_region(region);
	return;
}

MpuAddressRegionEnumType mpu_address_region_type_get(AthrillAddrType addr, std_bool *is_malloc)
{
	MpuAddressMapType *map = &mpu_address_map;
	uint32 i;

	for (i = 0U; i < map->dynamic_map_num; i++) {
		AthrillAddrType start = map->dynamic_map[i].start;
		AthrillAddrType end = start + map->dynamic_map[i].size;
		AthrillAddrType paddr_str = (addr & map->dynamic_map[i].mask);

		if ((start <= paddr_str) && (paddr_str < end)) {
			if (is_malloc != NULL) {
				*is_malloc = map->dynamic_map[i].is_malloc;
			}
			return map->dynamic_map[i].type;
		}
	}

	for (i = 0U; i < MPU_CONFIG_REGION_NUM; i++) {
		AthrillAddrType start = map->map[i].start;
		AthrillAddrType end = start + map->map[i].size;
		AthrillAddrType paddr_str = (addr & map->map[i].mask);

		if ((start <= paddr_str) && (paddr_str < end)) {
			if (is_malloc != NULL) {
				*is_malloc = FALSE;
			}
			return map->map[i].type;
		}
	}
	//printf("%s():search_region:not found error:addr=0x%x\n", __FUNCTION__, addr);
	return REGION_UNKNOWN;
}


Std_ReturnType mpu_get_data8_for(MpuAddressMapType *map, CoreIdType core_id, AthrillAddrType addr, uint8 *data)
{
	MpuAddressRegionType *region = search_region(map, REGION_HINT(map, read_hint), addr, 1U, READ_SEARCH_NAME);
	if (region == NULL) {
		printf("mpu_get_data8():addr=0x%" ATHRILL_ADDR_HEX_FORMAT "\n", addr);
		return STD_E_SEGV;
	}
	if (region->ops->get_data8 == NULL) {
		return STD_E_SEGV;
	}
	if (!CPU_HAS_PERMISSION(core_id, region->type, CpuMemoryAccess_READ, addr, 1U)) {
		return STD_E_SEGV;
	}
	AthrillAddrType paddr = (addr & region->mask);
	return region->ops->get_data8(region, core_id, paddr, data);
}

Std_ReturnType mpu_get_data8(CoreIdType core_id, AthrillAddrType addr, uint8 *data)
{
	return mpu_get_data8_for(&mpu_address_map, core_id, addr, data);
}

Std_ReturnType mpu_get_data16_for(MpuAddressMapType *map, CoreIdType core_id, AthrillAddrType addr, uint16 *data)
{
	MpuAddressRegionType *region = search_region(map, REGION_HINT(map, read_hint), addr, 2U, READ_SEARCH_NAME);
	if (region == NULL) {
		printf("mpu_get_data16():addr=0x%" ATHRILL_ADDR_HEX_FORMAT "\n", addr);
		return STD_E_SEGV;
	}
	if (region->ops->get_data16 == NULL) {
		return STD_E_SEGV;
	}
	if (!CPU_HAS_PERMISSION(core_id, region->type, CpuMemoryAccess_READ, addr, 2U)) {
		return STD_E_SEGV;
	}
	AthrillAddrType paddr = (addr & region->mask);
	return region->ops->get_data16(region, core_id, paddr, data);
}

Std_ReturnType mpu_get_data16(CoreIdType core_id, AthrillAddrType addr, uint16 *data)
{
	return mpu_get_data16_for(&mpu_address_map, core_id, addr, data);
}

Std_ReturnType mpu_get_data32_for(MpuAddressMapType *map, CoreIdType core_id, AthrillAddrType addr, uint32 *data)
{
	MpuAddressRegionType *region = search_region(map, REGION_HINT(map, read_hint), addr, 4U, READ_SEARCH_NAME);
	if (region == NULL) {
		printf("mpu_get_data32():addr=0x%" ATHRILL_ADDR_HEX_FORMAT "\n", addr);
		return STD_E_SEGV;
	}
	if (region->ops->get_data32 == NULL) {
		return STD_E_SEGV;
	}
	if (!CPU_HAS_PERMISSION(core_id, region->type, CpuMemoryAccess_READ, addr, 4U)) {
		return STD_E_SEGV;
	}
	AthrillAddrType paddr = (addr & region->mask);
	return region->ops->get_data32(region, core_id, paddr, data);
}

Std_ReturnType mpu_get_data32(CoreIdType core_id, AthrillAddrType addr, uint32 *data)
{
	return mpu_get_data32_for(&mpu_address_map, core_id, addr, data);
}


Std_ReturnType mpu_put_data8_for(MpuAddressMapType *map, CoreIdType core_id, AthrillAddrType addr, uint8 data)
{
	Std_ReturnType err;
	MpuAddressRegionType *region = search_region(map, REGION_HINT(map, write_hint), addr, 1U, "search_region");
	if (region == NULL) {
		printf("mpu_put_data8:error1:addr=0x%" ATHRILL_ADDR_HEX_FORMAT " data=%u\n", addr, data);
		return STD_E_SEGV;
	}
	if (region->ops->put_data8 == NULL) {
		printf("mpu_put_data8:error2:addr=0x%" ATHRILL_ADDR_HEX_FORMAT " data=%u\n", addr, data);
		return STD_E_SEGV;
	}
	if (region->type == READONLY_MEMORY) {
		printf("mpu_put_data8:error: can not write data on ROM :addr=0x%" ATHRILL_ADDR_HEX_FORMAT " data=%u\n", addr, data);
		return STD_E_SEGV;
	}
	if (!CPU_HAS_PERMISSION(core_id, region->type, CpuMemoryAccess_WRITE, addr, 1U)) {
		return STD_E_SEGV;
	}
	AthrillAddrType paddr = (addr & region->mask);
	err = region->ops->put_data8(region, core_id, paddr, data);
	if (err != STD_E_OK) {
		printf("mpu_put_data8:error3:addr=0x%" ATHRILL_ADDR_HEX_FORMAT " data=%u\n", addr, data);
	}
	return err;
}

Std_ReturnType mpu_put_data8(CoreIdType core_id, AthrillAddrType addr, uint8 data)
{
	return mpu_put_data8_for(&mpu_address_map, core_id, addr, data);
}

Std_ReturnType mpu_put_data16_for(MpuAddressMapType *map, CoreIdType core_id, AthrillAddrType addr, uint16 data)
{
	MpuAddressRegionType *region = search_region(map, REGION_HINT(map, write_hint), addr, 2U, "search_region");
	if (region == NULL) {
		printf("mpu_put_data16():addr=0x%" ATHRILL_ADDR_HEX_FORMAT "\n", addr);
		return STD_E_SEGV;
	}
	if (region->ops->put_data16 == NULL) {
		return STD_E_SEGV;
	}
	if (region->type == READONLY_MEMORY) {
		printf("mpu_put_data16:error: can not write data on ROM :addr=0x%" ATHRILL_ADDR_HEX_FORMAT " data=%u\n", addr, data);
		return STD_E_SEGV;
	}
	if (!CPU_HAS_PERMISSION(core_id, region->type, CpuMemoryAccess_WRITE, addr, 2U)) {
		return STD_E_SEGV;
	}
	AthrillAddrType paddr = (addr & region->mask);
	return region->ops->put_data16(region, core_id, paddr, data);
}

Std_ReturnType mpu_put_data16(CoreIdType core_id, AthrillAddrType addr, uint16 data)
{
	return mpu_put_data16_for(&mpu_address_map, core_id, addr, data);
}

Std_ReturnType mpu_put_data32_for(MpuAddressMapType *map, CoreIdType core_id, AthrillAddrType addr, uint32 data)
{
	MpuAddressRegionType *region = search_region(map, REGION_HINT(map, write_hint), addr, 4U, "search_region");
	if (region == NULL) {
		printf("mpu_put_data32():addr=0x%" ATHRILL_ADDR_HEX_FORMAT "\n", addr);
		return STD_E_SEGV;
	}
	if (region->ops->put_data32 == NULL) {
		return STD_E_SEGV;
	}
	if (region->type == READONLY_MEMORY) {
		printf("mpu_put_data32:error: can not write data on ROM :addr=0x%" ATHRILL_ADDR_HEX_FORMAT " data=%u\n", addr, data);
		return STD_E_SEGV;
	}
	if (!CPU_HAS_PERMISSION(core_id, region->type, CpuMemoryAccess_WRITE, addr, 4U)) {
		return STD_E_SEGV;
	}
	AthrillAddrType paddr = (addr & region->mask);
	return region->ops->put_data32(region, core_id, paddr, data);
}

Std_ReturnType mpu_put_data32(CoreIdType core_id, AthrillAddrType addr, uint32 data)
{
	return mpu_put_data32_for(&mpu_address_map, core_id, addr, data);
}


/*
 * For direct memory access by a target: the ROM or RAM region containing
 * addr, as its range and host buffer. Devices, regions with other access
 * operations and not yet allocated MALLOC regions are not memory windows.
 * Regions do not move after loading, so a target may keep the result.
 */
Std_ReturnType mpu_get_memory_window(CoreIdType core_id, AthrillAddrType addr,
	AthrillAddrType *start, AthrillAddrType *size, uint8 **data, std_bool *writable)
{
	MpuAddressMapType *map = &mpu_address_map;
	MpuAddressRegionType *region = search_region(map, REGION_HINT(map, write_hint), addr, 1U, "search_region");

	if ((region == NULL) || (region->data == NULL) || (region->ops != &default_memory_operation)
		|| (region->mask != MPU_ADDRESS_REGION_MASK_ALL)
		|| ((region->type != GLOBAL_MEMORY) && (region->type != READONLY_MEMORY))) {
		return STD_E_NOENT;
	}
	*start = region->start;
	*size = region->size;
	*data = region->data;
	*writable = (region->type == GLOBAL_MEMORY);
	return STD_E_OK;
}

/*
 * A complete, plain-memory range for a host function.  Unlike the bus access
 * helpers this never calls a device operation, and unlike get_pointer it
 * checks the whole range and the CPU's MPU permissions before returning a
 * host pointer.
 */
Std_ReturnType mpu_get_host_memory(CoreIdType core_id, AthrillAddrType addr,
	AthrillAddrType size, std_bool write, uint8 **data)
{
	MpuAddressMapType *map = &mpu_address_map;
	MpuAddressRegionType *region;
	AthrillAddrType end;
#ifdef CPU_CONFIG_MEMORY_PROTECTION_ENABLE
	/* mpu_types.h declares CpuMemoryAccessType (target_cpu.h) only with memory protection;
	 * without it CPU_HAS_PERMISSION() drops this argument. */
	CpuMemoryAccessType access = write ? CpuMemoryAccess_WRITE : CpuMemoryAccess_READ;
	(void)access;
#endif

	if (size == 0U) {
		*data = NULL;
		return STD_E_OK;
	}
	end = addr + size;
	if (end < addr) {
		return STD_E_SEGV;
	}
	region = search_region(map, REGION_HINT(map, write_hint), addr, size, "search_region");
	if ((region == NULL) || (region->data == NULL) || (region->ops != &default_memory_operation)
		|| (region->mask != MPU_ADDRESS_REGION_MASK_ALL)
		|| ((region->type != GLOBAL_MEMORY) && (region->type != READONLY_MEMORY))
		|| (write && (region->type != GLOBAL_MEMORY))
		|| !CPU_HAS_PERMISSION(core_id, region->type, access, addr, size)) {
		return STD_E_SEGV;
	}
	*data = &region->data[addr - region->start];
	return STD_E_OK;
}

Std_ReturnType mpu_get_pointer(CoreIdType core_id, AthrillAddrType addr, uint8 **data)
{
	MpuAddressMapType *map = &mpu_address_map;
	MpuAddressRegionType *region = search_region(map, REGION_HINT(map, write_hint), addr, 1U, "search_region");
	if (region == NULL) {
		printf("%s():addr=0x%" ATHRILL_ADDR_HEX_FORMAT "\n", __FUNCTION__, addr);
		return STD_E_SEGV;
	}
	if (region->ops->get_pointer == NULL) {
		return STD_E_INVALID;
	}
	AthrillAddrType paddr = (addr & region->mask);
	return region->ops->get_pointer(region, core_id, paddr, data);
}





static Std_ReturnType memory_get_data8(MpuAddressRegionType *region, CoreIdType core_id, AthrillAddrType addr, uint8 *data)
{
	AthrillAddrType off = (addr - region->start);
	*data = *((uint8*)(&region->data[off]));
	return STD_E_OK;
}
static Std_ReturnType memory_get_data16(MpuAddressRegionType *region, CoreIdType core_id, AthrillAddrType addr, uint16 *data)
{
	AthrillAddrType off = (addr - region->start);
	*data = *((uint16*)(&region->data[off]));
	return STD_E_OK;
}
static Std_ReturnType memory_get_data32(MpuAddressRegionType *region, CoreIdType core_id, AthrillAddrType addr, uint32 *data)
{
	AthrillAddrType off = (addr - region->start);
	*data = *((uint32*)(&region->data[off]));
	return STD_E_OK;
}
static Std_ReturnType memory_put_data8(MpuAddressRegionType *region, CoreIdType core_id, AthrillAddrType addr, uint8 data)
{
	AthrillAddrType off = (addr - region->start);
	*((uint8*)(&region->data[off])) = data;
	return STD_E_OK;
}
static Std_ReturnType memory_put_data16(MpuAddressRegionType *region, CoreIdType core_id, AthrillAddrType addr, uint16 data)
{
	AthrillAddrType off = (addr - region->start);
	*((uint16*)(&region->data[off])) = data;
	return STD_E_OK;
}
static Std_ReturnType memory_put_data32(MpuAddressRegionType *region, CoreIdType core_id, AthrillAddrType addr, uint32 data)
{
	AthrillAddrType off = (addr - region->start);
	*((uint32*)(&region->data[off])) = data;
	return STD_E_OK;
}
static Std_ReturnType memory_get_pointer(MpuAddressRegionType *region, CoreIdType core_id, AthrillAddrType addr, uint8 **data)
{
	AthrillAddrType off = (addr - region->start);
	*data = ((uint8*)(&region->data[off]));
	return STD_E_OK;
}
