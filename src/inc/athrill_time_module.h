#ifndef ATHRILL_TIME_MODULE_H
#define ATHRILL_TIME_MODULE_H

#include <stdint.h>

#include "athrill_sim_time.h"

/*
 * A time module keeps the clocks of athrill3's machines together: its own
 * conductor, or a shared library (--time <module>). The host is the conductor's side and
 * each machine a client of it: before a machine passes the time it was
 * allowed, it asks for more, and waits until the others have come near enough.
 * With --max-delay-usec 0 there is no module, and the machines do not wait for each other.
 *
 * Machines of different frequencies share the time (athrill_sim_time.h), not a
 * count of clocks. A window is a whole number of microseconds, and the CPUs'
 * frequencies are whole MHz: so the end of a window is a whole clock of each machine.
 * The library's symbol is ATHRILL_TIME_MODULE_SYMBOL, an AthrillTimeModuleFunction.
 */
#ifdef __cplusplus
extern "C" {
#endif

#define ATHRILL_TIME_MODULE_MAGIC 0x4D495441U
/* Counts up with every change of this file: host and module must have the same. */
#define ATHRILL_TIME_MODULE_ABI 3U
#define ATHRILL_TIME_MODULE_SYMBOL "athrill_time_module"

typedef struct AthrillTimeConductor AthrillTimeConductor;

/* Called when all machines have reached boundary, before any may go on, by the thread of the last one. */
typedef void (*AthrillTimeBoundary)(void *context, AthrillSimTime boundary);

typedef struct {
	uint32_t magic;
	uint32_t abi;
	/* window_ns: how far one machine may be ahead of another (--max-delay-usec). NULL: it said why on stderr. */
	AthrillTimeConductor *(*create)(uint32_t machine_num, uint64_t window_ns);
	/* Before the first machine runs; at most one. */
	void (*set_boundary)(AthrillTimeConductor *conductor, AthrillTimeBoundary work, void *context);
	/*
	 * Called by the machine's thread at now, the time it has reached: waits until the machine may go on, and
	 * returns the time up to which it may run. After stop() it returns at once.
	 */
	AthrillSimTime (*advance)(AthrillTimeConductor *conductor, uint32_t machine, AthrillSimTime now);
	/* The machine has ended: nobody waits for it any more. */
	void (*leave)(AthrillTimeConductor *conductor, uint32_t machine);
	/* From any thread: nobody waits any more. */
	void (*stop)(AthrillTimeConductor *conductor);
	/* All machines have ended. */
	void (*destroy)(AthrillTimeConductor *conductor);
} AthrillTimeModule;

typedef const AthrillTimeModule *(*AthrillTimeModuleFunction)(void);

#ifdef __cplusplus
}
#endif

#endif
