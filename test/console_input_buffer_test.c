#include <assert.h>
#include <stdio.h>

#include "console_input_buffer.h"
#include "target_console_input.h"

static void test_stamping_order(void)
{
	uint8 data;
	uint64 clock = 0x100000001ULL;

	console_input_reset();
	assert(cpuemu_console_input_read(0U, &data) == FALSE);
	console_input_stamp(clock, 'a');
	console_input_stamp(clock, 'b');
	console_input_stamp(clock + 1U, 'c');
	assert(cpuemu_console_input_read(clock, &data) == TRUE);
	assert(data == 'a');
	assert(cpuemu_console_input_read(clock, &data) == TRUE);
	assert(data == 'b');
	assert(cpuemu_console_input_read(clock + 1U, &data) == TRUE);
	assert(data == 'c');
	assert(cpuemu_console_input_read(0U, &data) == FALSE);
}

static void test_since_filter(void)
{
	uint8 data;

	console_input_reset();
	console_input_stamp(10U, 'a');
	console_input_stamp(11U, 'b');
	console_input_stamp(12U, 'c');
	console_input_stamp(13U, 'd');
	assert(cpuemu_console_input_read(12U, &data) == TRUE);
	assert(data == 'c');
	assert(cpuemu_console_input_read(14U, &data) == FALSE);
	assert(cpuemu_console_input_read(0U, &data) == FALSE);
}

static void test_capacity(void)
{
	uint8 data;
	uint32 i;

	console_input_reset();
	for (i = 0U; i < 4099U; i++) {
		console_input_stamp(i, (uint8)i);
	}
	for (i = 3U; i < 4099U; i++) {
		assert(cpuemu_console_input_read(0U, &data) == TRUE);
		assert(data == (uint8)i);
	}
	assert(cpuemu_console_input_read(0U, &data) == FALSE);
}

int main(void)
{
	test_stamping_order();
	test_since_filter();
	test_capacity();
	puts("PASS: stamped console input buffer");
	return 0;
}
