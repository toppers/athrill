#include <assert.h>
#include <stdio.h>

#include "console_input_buffer.h"


static void test_stamping_order(void)
{
	ConsoleInputBuffer buffer = {0};
	uint8 data;
	uint64 clock = 0x100000001ULL;

	console_input_reset(&buffer);
	assert(console_input_read(&buffer, 0U, &data) == FALSE);
	console_input_stamp(&buffer, clock, 'a');
	console_input_stamp(&buffer, clock, 'b');
	console_input_stamp(&buffer, clock + 1U, 'c');
	assert(console_input_read(&buffer, clock, &data) == TRUE);
	assert(data == 'a');
	assert(console_input_read(&buffer, clock, &data) == TRUE);
	assert(data == 'b');
	assert(console_input_read(&buffer, clock + 1U, &data) == TRUE);
	assert(data == 'c');
	assert(console_input_read(&buffer, 0U, &data) == FALSE);
}

static void test_since_filter(void)
{
	ConsoleInputBuffer buffer = {0};
	uint8 data;

	console_input_reset(&buffer);
	console_input_stamp(&buffer, 10U, 'a');
	console_input_stamp(&buffer, 11U, 'b');
	console_input_stamp(&buffer, 12U, 'c');
	console_input_stamp(&buffer, 13U, 'd');
	assert(console_input_read(&buffer, 12U, &data) == TRUE);
	assert(data == 'c');
	assert(console_input_read(&buffer, 14U, &data) == FALSE);
	assert(console_input_read(&buffer, 0U, &data) == FALSE);
}

static void test_capacity(void)
{
	ConsoleInputBuffer buffer = {0};
	uint8 data;
	uint32 i;

	console_input_reset(&buffer);
	for (i = 0U; i < 4099U; i++) {
		console_input_stamp(&buffer, i, (uint8)i);
	}
	for (i = 3U; i < 4099U; i++) {
		assert(console_input_read(&buffer, 0U, &data) == TRUE);
		assert(data == (uint8)i);
	}
	assert(console_input_read(&buffer, 0U, &data) == FALSE);
}

int main(void)
{
	test_stamping_order();
	test_since_filter();
	test_capacity();
	puts("PASS: stamped console input buffer");
	return 0;
}
