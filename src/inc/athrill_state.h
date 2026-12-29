/*
 * The state of a simulation, for snapshots: the interface between athrill3 and everything that has a state.
 * Copyright 2026 Hakoniwa Laboratory
 * SPDX-License-Identifier: MIT
 */
#ifndef ATHRILL_STATE_H
#define ATHRILL_STATE_H

#include <stdint.h>

/*
 * Each part goes through its values once, always in the same order, whatever the mode. All machines wait at a boundary
 * of the shared time. docs/snapshot.md of athrill describes the whole, docs/design/snapshot.md of athrill-device how a
 * device model uses this.
 *
 * The file is from athrill-device, and athrill3 has a copy. The ABI number tells when the two differ.
 */
#ifdef __cplusplus
extern "C" {
#endif

#define ATHRILL_STATE_ABI 2U

typedef enum {
	ATHRILL_STATE_ASK,	/* can it be saved? */
	ATHRILL_STATE_SAVE,
	ATHRILL_STATE_CHECK,	/* read and compare, change nothing */
	ATHRILL_STATE_LOAD,	/* take the values, no effect on others */
	ATHRILL_STATE_LOADED	/* everybody has them: make what follows from them, open outputs */
} AthrillStateMode;

typedef enum {
	ATHRILL_STATE_TYPE_U8,
	ATHRILL_STATE_TYPE_U16,
	ATHRILL_STATE_TYPE_U32,
	ATHRILL_STATE_TYPE_U64,
	ATHRILL_STATE_TYPE_S32,
	ATHRILL_STATE_TYPE_S64,
	ATHRILL_STATE_TYPE_F32,
	ATHRILL_STATE_TYPE_F64,
	ATHRILL_STATE_TYPE_BOOL		/* an int or std_bool in memory, one byte 0 or 1 in the file */
} AthrillStateType;

/* The values of one part */
typedef struct {
	uint32_t abi;
	uint32_t struct_size;
	AthrillStateMode mode;
	void *context;
	/*
	 * Returns the integer's bits, or 0 for a floating-point number: on asking and saving those of field, on checking
	 * and loading those of the file. Only loading writes to field. field NULL: there is no place for the value now,
	 * as on checking an element of a list that does not exist yet.
	 * most: the largest valid value of an unsigned integer. A larger one is refused, and 0 returned.
	 */
	uint64_t (*value)(void *context, const char *name, AthrillStateType type, void *field, uint64_t most);
	/* data may be NULL as field */
	void (*bytes)(void *context, const char *name, void *data, uint64_t size);
	/* The part cannot be saved, or the values do not fit together. May be called several times. */
	void (*refuse)(void *context, const char *reason);
	/* Something of the host is connected. need: what has to be there on restore. For asking. */
	void (*outside)(void *context, const char *kind, const char *need);
	/* The read-only image that this part's changes refer to. Give the same setting in every mode.
	 * The host checks the file on asking, records its size and hash on saving and compares them on checking. */
	void (*disk)(void *context, const char *setting, const char *path);
	/* This part compares the device setting itself, so another value is not refused for the machine. Call it in every
	 * mode, also without a value. A list of later inputs is such a setting: only what is over has to be the same. */
	void (*own_setting)(void *context, const char *setting);
} AthrillStateIo;

/* All parts */
typedef struct {
	uint32_t abi;
	uint32_t struct_size;
	AthrillStateMode mode;
	void *context;
	/*
	 * The values of a part, until end(). kind and name are unique in a machine. version is not 0.
	 * NULL: there is nothing to do for it, as it was refused or the mode is LOADED. Then no end().
	 */
	const AthrillStateIo *(*begin)(void *context, const char *kind, const char *name, const char *type,
		uint32_t version);
	void (*end)(void *context);
	/* A region of memory, with data. Blocks of zeros take no space. On checking only the size is compared. */
	void (*memory)(void *context, uint64_t start, uint8_t *data, uint64_t size);
	/* The part cannot be saved or restored. */
	void (*refuse)(void *context, const char *kind, const char *name, const char *reason);
	void (*outside)(void *context, const char *kind, const char *need);
} AthrillStateParts;

/*
 * Optional functions of a physics module and of the device bus module. Without them a snapshot is refused.
 * The mode is in parts. On a restore the module was opened and is ready, but has not worked.
 */
struct AthrillDeviceBus;
#define ATHRILL_PHYSICS_STATE_SYMBOL "athrill_physics_state"
typedef void (*AthrillPhysicsState)(const AthrillStateParts *parts);
/* Called before open when a snapshot will be restored: make everything, but compute and send nothing. */
#define ATHRILL_PHYSICS_RESTORING_SYMBOL "athrill_physics_restoring"
typedef void (*AthrillPhysicsRestoring)(void);
#define ATHRILL_DEVICE_BUS_STATE_SYMBOL "athrill_device_bus_state"
typedef void (*AthrillDeviceBusState)(struct AthrillDeviceBus *bus, const AthrillStateParts *parts);

/*
 * The member of the struct that object points to, under its own name. Each gives the value to go on with: use it, not the
 * member, to decide what comes next. tools/state_fields.py of athrill-device reads the names.
 */
/* Functions, as compilers warn about a cast whose value is not used */
static inline uint8_t athrill_state_u8(uint64_t bits) { return (uint8_t)bits; }
static inline uint16_t athrill_state_u16(uint64_t bits) { return (uint16_t)bits; }
static inline uint32_t athrill_state_u32(uint64_t bits) { return (uint32_t)bits; }
static inline int32_t athrill_state_s32(uint64_t bits) { return (int32_t)(uint32_t)bits; }
static inline int64_t athrill_state_s64(uint64_t bits) { return (int64_t)bits; }
static inline int athrill_state_bool(uint64_t bits) { return bits != 0U; }

#define ATHRILL_STATE_SIZE_IS(object, member, bytes) \
	((void)sizeof(char[(sizeof((object)->member) == (bytes)) ? 1 : -1]))
#define ATHRILL_STATE_VALUE(io, object, member, type, size, most) \
	(ATHRILL_STATE_SIZE_IS(object, member, size), \
	 (io)->value((io)->context, #member, (type), &(object)->member, (most)))

#define ATHRILL_STATE_U8(io, object, member, most) \
	(athrill_state_u8(ATHRILL_STATE_VALUE(io, object, member, ATHRILL_STATE_TYPE_U8, 1, most)))
#define ATHRILL_STATE_U16(io, object, member, most) \
	(athrill_state_u16(ATHRILL_STATE_VALUE(io, object, member, ATHRILL_STATE_TYPE_U16, 2, most)))
#define ATHRILL_STATE_U32(io, object, member, most) \
	(athrill_state_u32(ATHRILL_STATE_VALUE(io, object, member, ATHRILL_STATE_TYPE_U32, 4, most)))
#define ATHRILL_STATE_U64(io, object, member) \
	(ATHRILL_STATE_VALUE(io, object, member, ATHRILL_STATE_TYPE_U64, 8, UINT64_MAX))
#define ATHRILL_STATE_S32(io, object, member) \
	(athrill_state_s32(ATHRILL_STATE_VALUE(io, object, member, ATHRILL_STATE_TYPE_S32, 4, UINT64_MAX)))
#define ATHRILL_STATE_S64(io, object, member) \
	(athrill_state_s64(ATHRILL_STATE_VALUE(io, object, member, ATHRILL_STATE_TYPE_S64, 8, UINT64_MAX)))
#define ATHRILL_STATE_F32(io, object, member) \
	((void)ATHRILL_STATE_VALUE(io, object, member, ATHRILL_STATE_TYPE_F32, 4, UINT64_MAX))
#define ATHRILL_STATE_F64(io, object, member) \
	((void)ATHRILL_STATE_VALUE(io, object, member, ATHRILL_STATE_TYPE_F64, 8, UINT64_MAX))
#define ATHRILL_STATE_BOOL(io, object, member) \
	(athrill_state_bool(ATHRILL_STATE_VALUE(io, object, member, ATHRILL_STATE_TYPE_BOOL, sizeof(int), 1U)))
/* A whole array of bytes */
#define ATHRILL_STATE_BYTES(io, object, member) \
	((io)->bytes((io)->context, #member, (object)->member, sizeof((object)->member)))

#ifdef __cplusplus
}
#endif

#endif
