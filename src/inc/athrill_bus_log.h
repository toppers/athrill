#ifndef ATHRILL_BUS_LOG_H
#define ATHRILL_BUS_LOG_H

#include "std_types.h"

typedef enum {
	BUS_ACCESS_TYPE_NONE = 0,
	BUS_ACCESS_TYPE_READ,
	BUS_ACCESS_TYPE_WRITE,
} BusAccessType;
#define BUS_ACCESS_LOG_SIZE	128

typedef struct {
	BusAccessType type;
	uint32 size;
	AthrillAddrType addr;
	uint32 data;
} BusAccessLogEntry;

typedef struct {
	uint32 size;
	BusAccessLogEntry entries[BUS_ACCESS_LOG_SIZE];
} BusAccessLog;

#ifdef __cplusplus
extern "C" {
#endif

BusAccessLog *athrill_bus_access_log(void);

#ifdef __cplusplus
}
#endif

#endif
