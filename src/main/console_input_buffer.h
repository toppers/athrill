#ifndef ATHRILL_CONSOLE_INPUT_BUFFER_H
#define ATHRILL_CONSOLE_INPUT_BUFFER_H

#include "std_types.h"

#ifdef __cplusplus
extern "C" {
#endif

void console_input_stamp(uint64 clock, uint8 data);
void console_input_reset(void);

#ifdef __cplusplus
}
#endif

#endif /* ATHRILL_CONSOLE_INPUT_BUFFER_H */
