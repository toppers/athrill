#ifndef ATHRILL_TARGET_CONSOLE_INPUT_H
#define ATHRILL_TARGET_CONSOLE_INPUT_H

#include "std_types.h"

#ifdef __cplusplus
extern "C" {
#endif

std_bool target_console_input_supported(void);
void target_console_input_arrived(void);

/* CPU thread only. Discards older bytes and consumes the first byte at or after since. */
std_bool cpuemu_console_input_read(uint64 since, uint8 *data);

#ifdef __cplusplus
}
#endif

#endif /* ATHRILL_TARGET_CONSOLE_INPUT_H */
