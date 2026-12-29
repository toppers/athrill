#ifndef ATHRILL_MACHINE_STATE_H
#define ATHRILL_MACHINE_STATE_H

#include "athrill_state.h"
#include "std_types.h"

#ifdef __cplusplus
extern "C" {
#endif

std_bool athrill_machine_restoring(void);
const char *athrill_machine_changes_directory(void);
#ifdef ATHRILL_TARGET_HAS_STATE
void target_cpu_state(const AthrillStateParts *parts);
void target_device_state(const AthrillStateParts *parts);
#endif

#ifdef __cplusplus
}

#include <cstddef>

using IdentityItem = void (*)(void *, const char *, const char *, const void *, std::size_t);
#endif

#endif
