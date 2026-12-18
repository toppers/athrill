#include "console_input_buffer.h"

void console_input_stamp(ConsoleInputBuffer *buffer, uint64 clock, uint8 data)
{
	uint32 tail = (buffer->head + buffer->count) % CONSOLE_INPUT_CAPACITY;

	buffer->bytes[tail] = data;
	buffer->clocks[tail] = clock;
	if (buffer->count == CONSOLE_INPUT_CAPACITY) {
		buffer->head = (buffer->head + 1U) % CONSOLE_INPUT_CAPACITY;
	}
	else {
		buffer->count++;
	}
}

std_bool console_input_read(ConsoleInputBuffer *buffer, uint64 since, uint8 *data)
{
	while (buffer->count != 0U) {
		uint32 head = buffer->head;

		buffer->head = (head + 1U) % CONSOLE_INPUT_CAPACITY;
		buffer->count--;
		if (buffer->clocks[head] >= since) {
			*data = buffer->bytes[head];
			return TRUE;
		}
	}
	return FALSE;
}

void console_input_reset(ConsoleInputBuffer *buffer)
{
	buffer->head = 0U;
	buffer->count = 0U;
}
