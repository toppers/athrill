#ifndef ATHRILL_CONSOLE_INPUT_BUFFER_H
#define ATHRILL_CONSOLE_INPUT_BUFFER_H

#include "std_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CONSOLE_INPUT_CAPACITY 4096U

typedef struct ConsoleInputBuffer {
	uint8 bytes[CONSOLE_INPUT_CAPACITY];
	uint64 clocks[CONSOLE_INPUT_CAPACITY];
	uint32 head;
	uint32 count;
} ConsoleInputBuffer;

void console_input_stamp(ConsoleInputBuffer *buffer, uint64 clock, uint8 data);
std_bool console_input_read(ConsoleInputBuffer *buffer, uint64 since, uint8 *data);
void console_input_reset(ConsoleInputBuffer *buffer);
ConsoleInputBuffer *athrill_machine_console_input(void *machine);

#ifdef __cplusplus
}
#endif

#endif /* ATHRILL_CONSOLE_INPUT_BUFFER_H */
