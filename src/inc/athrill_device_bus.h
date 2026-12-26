/*
 * athrill-device-bus: the interface between the bus, athrill3 and the machines.
 * Copyright 2026 Hakoniwa Laboratory
 * SPDX-License-Identifier: MIT
 */
#ifndef ATHRILL_DEVICE_BUS_H
#define ATHRILL_DEVICE_BUS_H

#include <stdint.h>

#include "athrill_sim_time.h"

/*
 * athrill-device-bus: what the devices of different machines send to each other. Serial lines so far.
 * The rules (DB-..) are in docs/device-bus.md, the design is docs/design/device-bus-interface.md.
 *
 * The buses live once in the process, in a module that athrill3 loads. A machine reaches them through
 * AthrillDeviceBusOps, the host through AthrillDeviceBusModule. All times are of the shared time, never clocks:
 * inside a machine its device runtime converts them.
 *
 * The file is from athrill-device, and athrill3 has a copy. The ABI number tells when the two differ.
 *
 * Threads: a machine calls the Ops for its own ports only, from its own thread. With a common time work() runs while
 * all machines wait at a boundary, so neither side needs a lock. Without one (window_ns 0) work() is never called, the
 * machines run on while a port is used, and the bus itself locks.
 */
#ifdef __cplusplus
extern "C" {
#endif

#define ATHRILL_DEVICE_BUS_MODULE_MAGIC 0x42445441U
/* Counts up with every change of this file: host and modules must have the same. */
#define ATHRILL_DEVICE_BUS_MODULE_ABI 1U
#define ATHRILL_DEVICE_BUS_MODULE_SYMBOL "athrill_device_bus_module"

typedef struct AthrillDeviceBus AthrillDeviceBus;		/* all buses of the process */
typedef struct AthrillDeviceBusPort AthrillDeviceBusPort;

typedef enum {
	ATHRILL_DEVICE_BUS_SERIAL = 1,
	ATHRILL_DEVICE_BUS_ETHERNET = 2,
	ATHRILL_DEVICE_BUS_CAN = 3
} AthrillDeviceBusKind;

typedef struct {
	uint32_t baud;
	uint8_t data_bits;		/* 5 to 9; the character is in data, the low byte first */
	uint8_t parity;			/* 0 none, 1 odd, 2 even */
	uint8_t stop_half_bits;		/* 2: one stop bit */
	uint8_t is_break;
} AthrillDeviceBusSerial;

typedef struct {
	uint32_t id;			/* 11 bits, or 29 with extended */
	uint8_t extended;
	uint8_t remote;
	uint8_t fd;
	uint8_t bit_rate_switch;
	uint8_t single_shot;		/* a request that loses the arbitration is over (DB-43) */
	uint32_t length;		/* of a remote frame, which has no data */
} AthrillDeviceBusCan;

typedef struct {
	const uint8_t *data;		/* Ethernet: from the MAC addresses to the payload */
	uint32_t size;
	union {
		AthrillDeviceBusSerial serial;
		AthrillDeviceBusCan can;
	} as;
} AthrillDeviceBusFrame;

typedef enum {
	ATHRILL_DEVICE_BUS_RECEIVED = 1,	/* time: its arrival */
	ATHRILL_DEVICE_BUS_STARTED = 2,		/* CAN only */
	ATHRILL_DEVICE_BUS_SENT = 3,		/* time: its end */
	ATHRILL_DEVICE_BUS_NOT_ACKNOWLEDGED = 4,	/* CAN only; time: its end */
	ATHRILL_DEVICE_BUS_CANCELLED = 5,
	ATHRILL_DEVICE_BUS_ARBITRATION_LOST = 6	/* CAN only; time: the start of the frame that won */
} AthrillDeviceBusEventKind;

typedef struct {
	AthrillDeviceBusEventKind kind;
	AthrillSimTime time;			/* when the device sees it, at the earliest */
	AthrillSimTime start;			/* of the frame on the line */
	AthrillSimTime end;
	uint32_t sender;			/* number of the port */
	uint64_t request;			/* what submit() returned to the sender */
	AthrillDeviceBusFrame frame;		/* RECEIVED only; data is valid until the port's next call */
} AthrillDeviceBusEvent;

/* What a port can do now. After open and reset: nothing. */
#define ATHRILL_DEVICE_BUS_CAN_RECEIVE 1U
#define ATHRILL_DEVICE_BUS_CAN_ACKNOWLEDGE 2U

/*
 * The machine's side. now is the time at which the device tells it: it never goes back, and is not before the last
 * boundary.
 */
typedef struct {
	/*
	 * While the machine is built. address is the device's, unique in the machine. A second open of the same device,
	 * after the machine has built its devices anew, gives the same port. NULL: it said why on stderr.
	 */
	AthrillDeviceBusPort *(*open)(AthrillDeviceBus *bus, uint32_t machine, const char *bus_name,
		uint64_t address, AthrillDeviceBusKind kind);
	/* The speed from the configuration, for a device without one of its own. Bits per second. */
	uint64_t (*bits_per_second)(const AthrillDeviceBusPort *port);
	/*
	 * Books a frame, which is copied. from counts for the order of time, not now (DB-04): it may be before or after
	 * now, but not before the last boundary or the port's last reset. Then it is the later of the two, and counted
	 * (DB-27). length_ns, over 0, is how long it occupies the line.
	 * Returns the number of the request, which the port never uses again.
	 */
	uint64_t (*submit)(AthrillDeviceBusPort *port, AthrillSimTime now, AthrillSimTime from, uint64_t length_ns,
		const AthrillDeviceBusFrame *frame);
	/* Answered by CANCELLED, or by the frame's end if it had started. */
	void (*cancel)(AthrillDeviceBusPort *port, AthrillSimTime now, uint64_t request);
	void (*set_state)(AthrillDeviceBusPort *port, AthrillSimTime now, uint32_t state);
	/*
	 * The device is as after power-on. From this call on, not from the next boundary, next_event() and take() give no
	 * send event of an earlier request, also not one that was in the queue already (DB-03).
	 */
	void (*reset)(AthrillDeviceBusPort *port, AthrillSimTime now);
	/* The machine has ended. */
	void (*close)(AthrillDeviceBusPort *port, AthrillSimTime now);
	/* The time of the next event, UINT64_MAX without one. It changes at boundaries and by take() only. */
	AthrillSimTime (*next_event)(const AthrillDeviceBusPort *port);
	/* The next event if its time is not after now. Returns 0 without one. */
	int (*take)(AthrillDeviceBusPort *port, AthrillSimTime now, AthrillDeviceBusEvent *event);
} AthrillDeviceBusOps;

/* The host's side. */
typedef struct {
	uint32_t magic;
	uint32_t abi;
	/* window_ns: of the conductor; 0: the machines do not wait for each other. NULL: it said why on stderr. */
	AthrillDeviceBus *(*create)(const char *config_path, uint32_t machine_num, uint64_t window_ns);
	const AthrillDeviceBusOps *ops;
	/* All machines are built, none has run: numbers the ports. 0: it said on stderr what does not fit. */
	int (*ready)(AthrillDeviceBus *bus);
	/* All machines have reached boundary and wait (DB-20). Not every one is the end of a bus's cycle. */
	void (*work)(AthrillDeviceBus *bus, AthrillSimTime boundary);
	/* All machines have ended. Tells on stderr what was sent, received and not delivered. */
	void (*destroy)(AthrillDeviceBus *bus);
} AthrillDeviceBusModule;

typedef const AthrillDeviceBusModule *(*AthrillDeviceBusModuleFunction)(void);

#ifdef __cplusplus
}
#endif

#endif
