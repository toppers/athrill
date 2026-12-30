#ifndef ATHRILL_POLL_FAST_FORWARD_H
#define ATHRILL_POLL_FAST_FORWARD_H

#include "std_types.h"
#include <stdio.h>

/*
 * Fast-forward of a polling loop (docs/poll-fast-forward.md): a program that reads a device register again and
 * again until it changes. Compiled in with ATHRILL_ENABLE_POLL_FAST_FORWARD, used with DEVICE_CONFIG_POLL_FAST_FORWARD 1.
 * The results are those of the loop executed instruction by instruction.
 *
 * It rests on one rule of the batch (std_cpu_ops.h): nothing but the CPU's own instructions changes the machine
 * before the batch ends. A device event, the time to save, the end of the run and the time that several machines share
 * all end the batch, and the debugger runs without batches.
 *
 * The target finds the loop. It may count turns at once only when in one whole turn, executed in this batch,
 *   - the program came back to the same instruction with every register as it was,
 *   - it only loaded, calculated and jumped: no store, no trap, no change of the machine's mode or interrupts,
 *   - every device register it read is stable: the model says that the value stays until the next event or write.
 */
typedef struct {
	std_bool enabled;
	/* For the report only, not saved in a snapshot. */
	uint64 loops;
	uint64 clocks;
} AthrillPollFastForward;

#ifdef __cplusplus
extern "C" {
#endif

/* Reads the setting. Called once the number of cores is known. */
void athrill_poll_fast_forward_init(void);

#ifdef __cplusplus
}
#endif

/* The clocks to count at once: the whole turns that fit into the rest of the batch. */
static inline uint64 athrill_poll_fast_forward_clocks(AthrillPollFastForward *state, uint64 turn, uint64 rest)
{
	uint64 clocks = rest - (rest % turn);

	if (clocks != 0U) {
		state->loops++;
		state->clocks += clocks;
	}
	return clocks;
}

/* One line when it is on: how often and how much. */
static inline void athrill_poll_fast_forward_report(const AthrillPollFastForward *state, FILE *stream)
{
	if (state->enabled) {
		fprintf(stream, "POLL FAST FORWARD loops=%llu clocks=%llu\n",
			(unsigned long long)state->loops, (unsigned long long)state->clocks);
	}
}

#endif /* ATHRILL_POLL_FAST_FORWARD_H */
