#include "bus.h"

#undef bus_access_set_log
void bus_access_set_log(BusAccessType type, uint32 size, AthrillAddrType access_addr, uint32 data)
{
	BusAccessLog *log = athrill_bus_access_log();
	if (type == BUS_ACCESS_TYPE_NONE) {
		log->size = 0;
		return;
	}
	else if (log->size >= BUS_ACCESS_LOG_SIZE) {
		return;
	}
	log->entries[log->size].type = type;
	log->entries[log->size].size = size;
	log->entries[log->size].addr = access_addr;
	log->entries[log->size].data = data;
	log->size++;
	return;
}

Std_ReturnType bus_access_get_log(BusAccessType *type, uint32 *size, AthrillAddrType *access_addr, uint32 *last_data)
{
	BusAccessLog *log = athrill_bus_access_log();
	if (log->size == 0) {
		return STD_E_NOENT;
	}
	log->size--;
	*type = log->entries[log->size].type;
	*size = log->entries[log->size].size;
	*access_addr = log->entries[log->size].addr;
	*last_data = log->entries[log->size].data;
	return STD_E_OK;
}
