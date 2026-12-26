/*
 * The physics that athrill3's conductor takes on: the interface between athrill3 and the world.
 * Copyright 2026 Hakoniwa Laboratory
 * SPDX-License-Identifier: MIT
 */
#ifndef ATHRILL_PHYSICS_H
#define ATHRILL_PHYSICS_H

#include <stdint.h>

#include "athrill_sim_time.h"

/*
 * The world is in the process once, in a library that athrill3 loads (--physics <module>). It is the library of the
 * sensor device: a machine's device makes the vehicle, reads its sensors and gives its commands, all inside it.
 *
 * Time is cut into cycles of equal length. At the start of each, all machines wait, and work() takes the world on for
 * the whole cycle with the commands as they are then. A sensor's value therefore is there before its time comes, and a
 * command takes effect at most one cycle late.
 *
 * Without --physics nothing changes: a vehicle's device then takes the world on itself.
 *
 * The file is from athrill-device, and athrill3 has a copy. The ABI number tells when the two differ.
 */
#ifdef __cplusplus
extern "C" {
#endif

#define ATHRILL_PHYSICS_MODULE_MAGIC 0x59485041U
/* Counts up with every change of this file: host and module must have the same. */
#define ATHRILL_PHYSICS_MODULE_ABI 1U
#define ATHRILL_PHYSICS_MODULE_SYMBOL "athrill_physics_module"

typedef struct {
	uint32_t magic;
	uint32_t abi;
	/* Before the machines are made: from now on only work() takes the world on. 0: it said why on stderr. */
	int (*open)(uint64_t cycle_ns);
	/* All machines have made their devices, none has run. 0: it said what is missing. */
	int (*ready)(void);
	/*
	 * Takes the world from begin, a multiple of the cycle, to begin + cycle. First with begin 0, before a machine
	 * runs, then at each boundary. All machines wait, so nothing here needs a lock; the thread differs. When the
	 * physics fails, the device that needs its values tells it, and ends its machine.
	 */
	void (*work)(AthrillSimTime begin);
	/* All machines have ended. */
	void (*close)(void);
} AthrillPhysicsModule;

typedef const AthrillPhysicsModule *(*AthrillPhysicsModuleFunction)(void);

#ifdef __cplusplus
}
#endif

#endif
