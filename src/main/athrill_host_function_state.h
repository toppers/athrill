#ifndef ATHRILL_HOST_FUNCTION_STATE_H
#define ATHRILL_HOST_FUNCTION_STATE_H

#include "athrill_host_function_internal.h"
#include "shared_library.h"

#define HOST_FUNCTION_MAX 64U

typedef struct {
	const char *guest_name;
	const char *host_name;
	AthrillAddrType address;
	AthrillHostFunction function;
	uint64 handled;
	uint64 refused;
} HostFunctionEntry;

struct HostFunctionState {
	AthrillSharedLibraryHandle library;
	HostFunctionEntry entries[HOST_FUNCTION_MAX];
	uint32 count;
};

#endif
