#include "athrill_poll_fast_forward.h"

#include "cpu.h"
#include "cpuemu_ops.h"

#include <stdio.h>

#define POLL_FAST_FORWARD_CONFIG "DEVICE_CONFIG_POLL_FAST_FORWARD"

void athrill_poll_fast_forward_init(void)
{
	AthrillPollFastForward *state = &virtual_cpu.poll_fast_forward;
	uint32 value = 0U;

	(void)cpuemu_get_devcfg_value(POLL_FAST_FORWARD_CONFIG, &value);
	state->enabled = value == 1U;
	state->loops = 0U;
	state->clocks = 0U;
	if (state->enabled && (virtual_cpu.core_id_num > 1U)) {
		/* Another core can change the memory that a loop reads. */
		fprintf(stderr, "WARNING: %s is for one core: not used\n", POLL_FAST_FORWARD_CONFIG);
		state->enabled = FALSE;
	}
}
