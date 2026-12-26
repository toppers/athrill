#ifndef ATHRILL_CPU_MODULE_H
#define ATHRILL_CPU_MODULE_H

#include <stdint.h>

#include "athrill_device_bus.h"
#include "athrill_sim_time.h"

/*
 * A CPU module: a target together with its own copy of the Athrill core, in a
 * shared library. athrill3 loads one for each kind of CPU and runs
 * their machines side by side in one process. The core is built for one
 * address width, so nothing in this interface has a type that depends on it.
 *
 * A module's only visible symbol is ATHRILL_CPU_MODULE_SYMBOL, an
 * AthrillCpuModuleFunction.
 */
#ifdef __cplusplus
extern "C" {
#endif

#define ATHRILL_CPU_MODULE_MAGIC 0x4D435041U
/* Counts up with every change of this file: host and module must have the same. */
#define ATHRILL_CPU_MODULE_ABI 4U
#define ATHRILL_CPU_MODULE_SYMBOL "athrill_cpu_module"

typedef struct AthrillCpuMachine AthrillCpuMachine;

/*
 * Called by the machine's thread when it has reached the time it was allowed, first at 0. Returns the time up to
 * which it may run, after waiting if it has to.
 */
typedef AthrillSimTime (*AthrillTimeGate)(void *context, AthrillSimTime now);

typedef struct {
	uint32_t magic;
	uint32_t abi;
	const char *core_version;	/* host and module must have the same */
	const char *arch;
	const char *target_version;
	uint32_t address_width;		/* 32 or 64 */

	/*
	 * Creates a machine. args are the words of its group without "--machine", index is its number on the
	 * command line, for messages. NULL: it said why on stderr, and *exit_status is the status to end with.
	 * create, start and destroy are called by one thread, one after the other.
	 */
	AthrillCpuMachine *(*create)(int argc, const char *const argv[], uint32_t index, int *exit_status);
	/* Whether the machine takes the terminal's keyboard: at most one of all may. */
	int (*uses_keyboard)(const AthrillCpuMachine *machine);
	/* Before start. Without it the machine runs freely. */
	void (*set_time_gate)(AthrillCpuMachine *machine, AthrillTimeGate gate, void *context);
	/* Before start. Without it no device of the machine is connected to another machine. bus is for ops->open(). */
	void (*set_device_bus)(AthrillCpuMachine *machine, const AthrillDeviceBusOps *ops, AthrillDeviceBus *bus);
	/* Makes the machine ready to run. Returns an exit status. */
	int (*start)(AthrillCpuMachine *machine);
	/* Runs in the calling thread until the end clock, a stop or a failure. Returns an exit status. */
	int (*run)(AthrillCpuMachine *machine);
	/* From any thread: run() returns soon. */
	void (*request_stop)(AthrillCpuMachine *machine);
	/* After run() has returned, or without it. */
	void (*destroy)(AthrillCpuMachine *machine);
} AthrillCpuModule;

typedef const AthrillCpuModule *(*AthrillCpuModuleFunction)(void);

#ifdef __cplusplus
}
#endif

#endif
