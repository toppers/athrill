#include "console_input_buffer.h"
#include "target_console_input.h"

#define CONSOLE_INPUT_CAPACITY 4096U

static uint8 input_bytes[CONSOLE_INPUT_CAPACITY];
static uint64 input_clocks[CONSOLE_INPUT_CAPACITY];
static uint32 input_head;
static uint32 input_count;

void console_input_stamp(uint64 clock, uint8 data)
{
	uint32 tail = (input_head + input_count) % CONSOLE_INPUT_CAPACITY;

	input_bytes[tail] = data;
	input_clocks[tail] = clock;
	if (input_count == CONSOLE_INPUT_CAPACITY) {
		input_head = (input_head + 1U) % CONSOLE_INPUT_CAPACITY;
	}
	else {
		input_count++;
	}
}

std_bool cpuemu_console_input_read(uint64 since, uint8 *data)
{
	while (input_count != 0U) {
		uint32 head = input_head;

		input_head = (head + 1U) % CONSOLE_INPUT_CAPACITY;
		input_count--;
		if (input_clocks[head] >= since) {
			*data = input_bytes[head];
			return TRUE;
		}
	}
	return FALSE;
}

void console_input_reset(void)
{
	input_head = 0U;
	input_count = 0U;
}
