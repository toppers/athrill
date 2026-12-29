#ifndef ATHRILL_CPU_MODULE_H
#define ATHRILL_CPU_MODULE_H

#include <stddef.h>
#include <stdint.h>

#include "athrill_device_bus.h"
#include "athrill_sim_time.h"
#include "athrill_state.h"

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
#define ATHRILL_CPU_MODULE_ABI 8U
#define ATHRILL_CPU_MODULE_SYMBOL "athrill_cpu_module"

typedef struct AthrillCpuMachine AthrillCpuMachine;
typedef void (*AthrillConsoleOutput)(void *context, AthrillSimTime time, uint8_t data);

typedef enum {
	ATHRILL_CONSOLE_DEFAULT,
	ATHRILL_CONSOLE_STDIO,
	ATHRILL_CONSOLE_TCP
} AthrillConsoleMode;

typedef enum {
	ATHRILL_CONSOLE_OK,
	ATHRILL_CONSOLE_BUSY,
	ATHRILL_CONSOLE_STOPPED
} AthrillConsoleAttachResult;

/* The server's thread calls these while the machine runs. Only one client may attach at a time. */
typedef struct {
	AthrillConsoleAttachResult (*attach)(void *instance);
	void (*detach)(void *instance);
	uint8_t (*stopped)(void *instance);
	uint8_t (*has_output)(void *instance);
	/* Copy up to size bytes. The server consumes only the bytes it sent. */
	size_t (*copy_output)(void *instance, uint8_t *data, size_t size);
	void (*consume_output)(void *instance, size_t size);
	/* The server gives the machine at most this many bytes at a time. */
	uint32_t (*input_capacity)(void *instance);
	void (*client_input)(void *instance, const uint8_t *data, uint32_t size);
} AthrillConsoleOps;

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
	 * Creates a machine from its options and opens its output files. It loads nothing yet: a wrong option of
	 * any machine is found first.
	 * args are the words of its group without "--machine", index is its number on the command line, for messages.
	 * NULL: it said why on stderr, and *exit_status is the status to end with.
	 * create, load, start and destroy are called by one thread, one after the other.
	 */
	AthrillCpuMachine *(*create)(int argc, const char *const argv[], uint32_t index, int *exit_status);
	/* After create. At most one machine may take the terminal's keyboard (STDIO). */
	AthrillConsoleMode (*console_mode)(const AthrillCpuMachine *machine);
	/* After create: loads the program and the devices. Returns an exit status. */
	int (*load)(AthrillCpuMachine *machine);
	/*
	 * The host calls this after load and before start to make the console reachable over TCP.
	 * The machine owns *instance until destroy. NULL if the host has no TCP console.
	 */
	const AthrillConsoleOps *(*enable_console)(AthrillCpuMachine *machine, void **instance);
	/* After load and before start. Without it the machine runs freely. */
	void (*set_time_gate)(AthrillCpuMachine *machine, AthrillTimeGate gate, void *context);
	/*
	 * After load and before start. Without it no device of the machine is connected to another
	 * machine. bus is for ops->open().
	 */
	void (*set_device_bus)(AthrillCpuMachine *machine, const AthrillDeviceBusOps *ops, AthrillDeviceBus *bus);
	/* Makes the machine ready to run. Returns an exit status. */
	int (*start)(AthrillCpuMachine *machine);
	/* Runs until the end clock, a stop or a failure. In a copy, resumes at the shared time boundary. */
	int (*run)(AthrillCpuMachine *machine);
	/* From any thread: run() returns soon. */
	void (*request_stop)(AthrillCpuMachine *machine);
	/* After run() has returned, or without it. */
	void (*destroy)(AthrillCpuMachine *machine);
	/* After load, before start. Receives every console byte in the machine's thread. */
	void (*set_console_output)(AthrillCpuMachine *machine, AthrillConsoleOutput output, void *context);
	/* After start, before run. */
	int (*console_input_supported)(const AthrillCpuMachine *machine);
	/* At a boundary, returns the number of bytes accepted. */
	uint32_t (*console_input)(AthrillCpuMachine *machine, const uint8_t *data, uint32_t size);
	/* Before run. NULL means this machine can be copied. */
	const char *(*copy_refusal)(const AthrillCpuMachine *machine);
	/*
	 * After create, before load: a snapshot will be restored. Until the mode LOADED the machine then opens
	 * nothing outside but its own records and logs. It uses the copies in disks, valid until destroy.
	 */
	void (*restoring)(AthrillCpuMachine *machine, const AthrillStateDisks *disks);
	/*
	 * The machine's parts, in a fixed order. ASK and SAVE: at a boundary, with the machine waiting, by any thread.
	 * CHECK, LOAD and LOADED: after start and before run, which then goes on from the restored clock.
	 */
	void (*state)(AthrillCpuMachine *machine, const AthrillStateParts *parts);
	/* What has to be the same on a restore. Calls item for each. After load. value is valid during the call. */
	void (*identity)(const AthrillCpuMachine *machine, void *context,
		void (*item)(void *context, const char *kind, const char *name, const void *value, size_t size));
} AthrillCpuModule;

typedef const AthrillCpuModule *(*AthrillCpuModuleFunction)(void);

#ifdef __cplusplus
}
#endif

#endif
