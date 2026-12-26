/*
 * Athrill JIT (experiment): block builder and block cache over sljit.
 * See athrill_jit.h for the contract.
 *
 * Register use in a generated block:
 *   S0 = core, S1 = ctx (the two arguments), S2 = done counter,
 *   S3 = RESULT of the last call, S4.. = the target's temporaries;
 *   R0..R2 are scratch.
 */
#include "athrill_jit.h"
#include "sljitLir.h"
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#include <malloc.h>
#else
#include <pthread.h>
#endif

/*
 * Direct links: a linked exit is one branch instruction instead of a jump
 * through its slot, which the host predicts badly. It changes code that may
 * be running, so it is on only where that is written and tested.
 */
#ifndef ATHRILL_JIT_DIRECT_LINKS
#if defined(__APPLE__) && defined(__aarch64__)
#define ATHRILL_JIT_DIRECT_LINKS 1
#else
#define ATHRILL_JIT_DIRECT_LINKS 0
#endif
#endif
#if ATHRILL_JIT_DIRECT_LINKS
#if !defined(__APPLE__) || !defined(__aarch64__)
#error "ATHRILL_JIT_DIRECT_LINKS: only macOS on arm64"
#endif
#include <libkern/OSCacheControl.h>
#ifndef ATHRILL_JIT_DIRECT_REACH	/* the tests make it small */
#define ATHRILL_JIT_DIRECT_REACH (INT64_C(1) << 27)	/* B: +-128 MB */
#endif
#endif

#define JIT_REG_CORE	SLJIT_S0
#define JIT_REG_CTX	SLJIT_S1
#define JIT_REG_DONE	SLJIT_S2
#define JIT_REG_RESULT	SLJIT_S3
#define JIT_SAVEDS	(4 + (sljit_s32)ATHRILL_JIT_TEMPS)

static const sljit_s32 jit_temp_reg[ATHRILL_JIT_TEMPS] = { SLJIT_S4, SLJIT_S5 };

struct AthrillJitLabel {
	struct sljit_label *placed;
	struct sljit_jump **pending;
	uint32 pending_num;
	uint32 pending_cap;
	AthrillJitLabel *next_in_builder;
};

struct AthrillJitChainSlot {
	void *target;	/* where the exit jumps: its own stub, or a linked block's chain entry */
	void *stub;
	uint64 tag;
	AthrillJitChainSlot *next_linked;
	std_bool linked;
	AthrillJitState *state;
#if ATHRILL_JIT_DIRECT_LINKS
	uint32 *site;	/* the exit's first instruction: a NOP, or a branch to the linked block */
#endif
};

/* A block's chain slots, allocated with the builder (their addresses are emitted). */
#define JIT_CHAIN_SLOTS_MAX 72U

struct AthrillJitBuilder {
	AthrillJitState *state;
	struct sljit_compiler *c;
	std_bool failed;
	AthrillJitLabel *labels;
	/* every exit jumps here: one return sequence per block */
	AthrillJitLabel *exit_label;
	/* right after the prologue: where a linked exit of another block enters */
	struct sljit_label *chain_entry;
	struct sljit_label *near_entry;	/* NULL: the chain entry */
	AthrillJitChainSlot *slots;
	struct sljit_label *stub_labels[JIT_CHAIN_SLOTS_MAX];
#if ATHRILL_JIT_DIRECT_LINKS
	struct sljit_label *site_labels[JIT_CHAIN_SLOTS_MAX];
#endif
	uint32 slot_num;
};

struct AthrillJitCode {
	AthrillJitState *state;
	void *entry;
	void *chain_entry;
	void *near_entry;
	uint32 size;
	AthrillJitChainSlot *slots;
	uint32 slot_num;
};

/* The indirect table: pc 1 (odd, never looked up) marks an empty pair. */
typedef struct {
	uint64 pc;
	void *chain_entry;
} JitIndirectEntry;

/* the emitted lookup scales the index by 16 */
typedef char jit_indirect_entry_is_16_bytes[(sizeof(JitIndirectEntry) == 16U) ? 1 : -1];

struct AthrillJitState {
	char error[160];
	AthrillJitChainSlot *linked_slots;	/* all slots linked now */
	uint32 linked_num;
	JitIndirectEntry indirect[ATHRILL_JIT_INDIRECT_ENTRIES];
	std_bool indirect_ready;
	uint32 indirect_used;
};

static AthrillJitState process_state;

AthrillJitState *athrill_jit_process_state(void)
{
	return &process_state;
}

AthrillJitState *athrill_jit_state_create(void)
{
	AthrillJitState *state;
#ifdef _WIN32
	state = (AthrillJitState *)_aligned_malloc((sizeof(*state) + 127U) & ~(size_t)127U, 128U);
#else
	void *storage = NULL;
	if (posix_memalign(&storage, 128U, (sizeof(*state) + 127U) & ~(size_t)127U) != 0) {
		return NULL;
	}
	state = (AthrillJitState *)storage;
#endif
	if (state != NULL) {
		memset(state, 0, sizeof(*state));
	}
	return state;
}

void athrill_jit_state_destroy(AthrillJitState *state)
{
#ifdef _WIN32
	_aligned_free(state);
#else
	free(state);
#endif
}

static void indirect_clear(AthrillJitState *state)
{
	uint32 i;

	for (i = 0U; i < ATHRILL_JIT_INDIRECT_ENTRIES; i++) {
		state->indirect[i].pc = 1U;
		state->indirect[i].chain_entry = NULL;
	}
	state->indirect_used = 0U;
	state->indirect_ready = TRUE;
}

typedef sljit_sw (*JitEntryFunc)(void *core, void *ctx);

static void set_error(AthrillJitState *state, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	(void)vsnprintf(state->error, sizeof(state->error), fmt, ap);
	va_end(ap);
}

static void fail(AthrillJitBuilder *b, const char *what)
{
	if (!b->failed) {
		set_error(b->state, "%s", what);
	}
	b->failed = TRUE;
}

const char *athrill_jit_state_error(const AthrillJitState *state)
{
	return state->error;
}

const char *athrill_jit_last_error(void)
{
	return athrill_jit_state_error(&process_state);
}

/* ---- operands ---- */

static AthrillJitOperand operand(AthrillJitOperandKind kind, uint8 width, sint64 value)
{
	AthrillJitOperand op;

	op.kind = kind;
	op.width = width;
	op.value = value;
	return op;
}

AthrillJitOperand athrill_jit_imm(sint64 value)
{
	return operand(ATHRILL_JIT_OPERAND_IMM, 0U, value);
}

AthrillJitOperand athrill_jit_core(uint32 offset, uint8 width)
{
	return operand(ATHRILL_JIT_OPERAND_CORE, width, (sint64)offset);
}

AthrillJitOperand athrill_jit_ctx(uint32 offset, uint8 width)
{
	return operand(ATHRILL_JIT_OPERAND_CTX, width, (sint64)offset);
}

AthrillJitOperand athrill_jit_abs(const void *address, uint8 width)
{
	return operand(ATHRILL_JIT_OPERAND_ABS, width, (sint64)(uintptr_t)address);
}

AthrillJitOperand athrill_jit_done(void)
{
	return operand(ATHRILL_JIT_OPERAND_DONE, 8U, 0);
}

AthrillJitOperand athrill_jit_result(void)
{
	return operand(ATHRILL_JIT_OPERAND_RESULT, 8U, 0);
}

AthrillJitOperand athrill_jit_temp(uint32 index, uint8 width)
{
	return operand(ATHRILL_JIT_OPERAND_TEMP, width, (sint64)index);
}

static std_bool valid_width(uint8 width)
{
	return (width == 4U) || (width == 8U);
}

static std_bool is_destination(AthrillJitOperand op)
{
	if (op.kind == ATHRILL_JIT_OPERAND_CORE) {
		return TRUE;
	}
	if (op.kind == ATHRILL_JIT_OPERAND_CTX) {
		return TRUE;
	}
	if (op.kind == ATHRILL_JIT_OPERAND_ABS) {
		return TRUE;
	}
	if (op.kind == ATHRILL_JIT_OPERAND_TEMP) {
		return TRUE;
	}
	return FALSE;
}

/* The sljit operand for op (fails the builder for an invalid one). */
static std_bool to_sljit(AthrillJitBuilder *b, AthrillJitOperand op, sljit_s32 *arg, sljit_sw *argw)
{
	if ((op.kind != ATHRILL_JIT_OPERAND_IMM) && !valid_width(op.width)) {
		fail(b, "operand width must be 4 or 8");
		return FALSE;
	}
	switch (op.kind) {
	case ATHRILL_JIT_OPERAND_IMM:
		*arg = SLJIT_IMM;
		*argw = (sljit_sw)op.value;
		return TRUE;
	case ATHRILL_JIT_OPERAND_CORE:
		*arg = SLJIT_MEM1(JIT_REG_CORE);
		*argw = (sljit_sw)op.value;
		return TRUE;
	case ATHRILL_JIT_OPERAND_CTX:
		*arg = SLJIT_MEM1(JIT_REG_CTX);
		*argw = (sljit_sw)op.value;
		return TRUE;
	case ATHRILL_JIT_OPERAND_ABS:
		*arg = SLJIT_MEM0();
		*argw = (sljit_sw)op.value;
		return TRUE;
	case ATHRILL_JIT_OPERAND_DONE:
		*arg = JIT_REG_DONE;
		*argw = 0;
		return TRUE;
	case ATHRILL_JIT_OPERAND_RESULT:
		*arg = JIT_REG_RESULT;
		*argw = 0;
		return TRUE;
	case ATHRILL_JIT_OPERAND_TEMP:
		if ((op.value < 0) || (op.value >= (sint64)ATHRILL_JIT_TEMPS)) {
			fail(b, "temp: index out of range");
			return FALSE;
		}
		*arg = jit_temp_reg[op.value];
		*argw = 0;
		return TRUE;
	}
	fail(b, "unknown operand kind");
	return FALSE;
}

/* The width of an operation on a and c (IMM takes the other's width). */
static uint8 pair_width(AthrillJitOperand a, AthrillJitOperand c)
{
	if (a.kind != ATHRILL_JIT_OPERAND_IMM) {
		return a.width;
	}
	return c.width;
}

static sljit_s32 width_flag(uint8 width)
{
	if (width == 4U) {
		return SLJIT_32;
	}
	return 0;
}

/*
 * An 8-byte memory source in a 4-byte operation is read as its low half
 * (little-endian hosts: the same address). A 4-byte memory source in an
 * 8-byte operation must be widened first: it is loaded into reg.
 */
static std_bool load_widened(AthrillJitBuilder *b, AthrillJitOperand op, uint8 width, sljit_s32 reg,
			     sljit_s32 *arg, sljit_sw *argw)
{
	if (!to_sljit(b, op, arg, argw)) {
		return FALSE;
	}
	if ((width == 8U) && (op.kind != ATHRILL_JIT_OPERAND_IMM) && (op.width == 4U)) {
		sljit_emit_op1(b->c, SLJIT_MOV_U32, reg, 0, *arg, *argw);
		*arg = reg;
		*argw = 0;
	}
	return TRUE;
}

/* sljit initializes host compiler tables on its first compiler creation. */
#ifdef _WIN32
static SRWLOCK compiler_lock = SRWLOCK_INIT;
#else
static pthread_mutex_t compiler_lock = PTHREAD_MUTEX_INITIALIZER;
#endif

static struct sljit_compiler *create_compiler(void)
{
	struct sljit_compiler *compiler;
#ifdef _WIN32
	AcquireSRWLockExclusive(&compiler_lock);
#else
	pthread_mutex_lock(&compiler_lock);
#endif
	compiler = sljit_create_compiler(NULL);
#ifdef _WIN32
	ReleaseSRWLockExclusive(&compiler_lock);
#else
	pthread_mutex_unlock(&compiler_lock);
#endif
	return compiler;
}

/* ---- builder ---- */

AthrillJitBuilder *athrill_jit_builder_create(void)
{
	return athrill_jit_builder_create_in(&process_state);
}

AthrillJitBuilder *athrill_jit_builder_create_in(AthrillJitState *state)
{
	AthrillJitBuilder *b = (AthrillJitBuilder *)calloc(1U, sizeof(*b));

	if (b == NULL) {
		set_error(state, "out of memory");
		return NULL;
	}
	b->state = state;
	b->c = create_compiler();
	if (b->c == NULL) {
		set_error(state, "sljit_create_compiler failed");
		free(b);
		return NULL;
	}
	/* uint64 block(void *core, void *ctx): core -> S0, ctx -> S1 */
	sljit_emit_enter(b->c, 0, SLJIT_ARGS2(W, P, P), 3, JIT_SAVEDS, 0);
	sljit_emit_op1(b->c, SLJIT_MOV, JIT_REG_DONE, 0, SLJIT_IMM, 0);
	sljit_emit_op1(b->c, SLJIT_MOV, JIT_REG_RESULT, 0, SLJIT_IMM, 0);
	b->chain_entry = sljit_emit_label(b->c);
	b->slots = (AthrillJitChainSlot *)calloc(JIT_CHAIN_SLOTS_MAX, sizeof(AthrillJitChainSlot));
	if (b->slots == NULL) {
		set_error(state, "out of memory");
		athrill_jit_builder_abort(b);
		return NULL;
	}
	b->exit_label = athrill_jit_label_new(b);
	if (b->exit_label == NULL) {
		athrill_jit_builder_abort(b);
		return NULL;
	}
	return b;
}

static void mov_common(AthrillJitBuilder *b, AthrillJitOperand dst, AthrillJitOperand src, std_bool sign_extend)
{
	sljit_s32 d;
	sljit_sw dw;
	sljit_s32 s;
	sljit_sw sw;
	sljit_s32 op;

	if (b->failed) {
		return;
	}
	if (!is_destination(dst)) {
		fail(b, "mov: the destination must be a CORE, CTX or ABS field");
		return;
	}
	if (!to_sljit(b, dst, &d, &dw) || !to_sljit(b, src, &s, &sw)) {
		return;
	}
	if (dst.width == 4U) {
		sljit_emit_op1(b->c, SLJIT_MOV32, d, dw, s, sw);
		return;
	}
	if ((src.kind != ATHRILL_JIT_OPERAND_IMM) && (src.width == 4U)) {
		/*
		 * Widen in a register: MOV_U32 / MOV_S32 with a memory destination
		 * would store only 4 bytes and leave the upper half as it was.
		 */
		op = sign_extend ? SLJIT_MOV_S32 : SLJIT_MOV_U32;
		sljit_emit_op1(b->c, op, SLJIT_R0, 0, s, sw);
		sljit_emit_op1(b->c, SLJIT_MOV, d, dw, SLJIT_R0, 0);
		return;
	}
	sljit_emit_op1(b->c, SLJIT_MOV, d, dw, s, sw);
}

void athrill_jit_mov(AthrillJitBuilder *b, AthrillJitOperand dst, AthrillJitOperand src)
{
	mov_common(b, dst, src, FALSE);
}

void athrill_jit_movs(AthrillJitBuilder *b, AthrillJitOperand dst, AthrillJitOperand src)
{
	mov_common(b, dst, src, TRUE);
}

static std_bool is_division(AthrillJitAluOp op)
{
	switch (op) {
	case ATHRILL_JIT_DIVU:
	case ATHRILL_JIT_DIVS:
	case ATHRILL_JIT_REMU:
	case ATHRILL_JIT_REMS:
		return TRUE;
	default:
		return FALSE;
	}
}

static std_bool is_signed_division(AthrillJitAluOp op)
{
	if (op == ATHRILL_JIT_DIVS) {
		return TRUE;
	}
	if (op == ATHRILL_JIT_REMS) {
		return TRUE;
	}
	return FALSE;
}

static sljit_s32 sljit_op2_of(AthrillJitAluOp op)
{
	switch (op) {
	case ATHRILL_JIT_ADD:
		return SLJIT_ADD;
	case ATHRILL_JIT_SUB:
		return SLJIT_SUB;
	case ATHRILL_JIT_MUL:
		return SLJIT_MUL;
	case ATHRILL_JIT_AND:
		return SLJIT_AND;
	case ATHRILL_JIT_OR:
		return SLJIT_OR;
	case ATHRILL_JIT_XOR:
		return SLJIT_XOR;
	case ATHRILL_JIT_SHL:
		return SLJIT_MSHL;	/* masked count on every host */
	case ATHRILL_JIT_SHR:
		return SLJIT_MLSHR;
	case ATHRILL_JIT_SAR:
		return SLJIT_MASHR;
	default:
		return -1;
	}
}

/*
 * Division: R0 = a, R1 = c, then sljit's divide (R0 = quotient,
 * R1 = remainder). The target guarded the divisor; an immediate divisor
 * that could trap the host is refused here.
 */
static void emit_division(AthrillJitBuilder *b, AthrillJitAluOp op, uint8 width,
			  sljit_s32 d, sljit_sw dw, AthrillJitOperand a, AthrillJitOperand c)
{
	sljit_s32 s;
	sljit_sw sw;
	sljit_s32 div_op;
	sljit_s32 result_reg;

	if (c.kind == ATHRILL_JIT_OPERAND_IMM) {
		if (c.value == 0) {
			fail(b, "alu: division by an immediate 0");
			return;
		}
		if (is_signed_division(op) && (c.value == -1)) {
			fail(b, "alu: signed division by an immediate -1 (MIN / -1 traps the host)");
			return;
		}
	}
	if (!load_widened(b, a, width, SLJIT_R0, &s, &sw)) {
		return;
	}
	sljit_emit_op1(b->c, (width == 4U) ? SLJIT_MOV32 : SLJIT_MOV, SLJIT_R0, 0, s, sw);
	if (!load_widened(b, c, width, SLJIT_R1, &s, &sw)) {
		return;
	}
	sljit_emit_op1(b->c, (width == 4U) ? SLJIT_MOV32 : SLJIT_MOV, SLJIT_R1, 0, s, sw);

	if (is_signed_division(op)) {
		div_op = SLJIT_DIVMOD_SW;
	} else {
		div_op = SLJIT_DIVMOD_UW;
	}
	sljit_emit_op0(b->c, div_op | width_flag(width));

	if ((op == ATHRILL_JIT_DIVU) || (op == ATHRILL_JIT_DIVS)) {
		result_reg = SLJIT_R0;
	} else {
		result_reg = SLJIT_R1;
	}
	sljit_emit_op1(b->c, (width == 4U) ? SLJIT_MOV32 : SLJIT_MOV, d, dw, result_reg, 0);
}

void athrill_jit_alu(AthrillJitBuilder *b, AthrillJitAluOp op,
		     AthrillJitOperand dst, AthrillJitOperand a, AthrillJitOperand c)
{
	sljit_s32 d;
	sljit_sw dw;
	sljit_s32 s1;
	sljit_sw s1w;
	sljit_s32 s2;
	sljit_sw s2w;
	sljit_s32 sop;
	uint8 width;

	if (b->failed) {
		return;
	}
	if (!is_destination(dst)) {
		fail(b, "alu: the destination must be a CORE, CTX or ABS field");
		return;
	}
	if (!to_sljit(b, dst, &d, &dw)) {
		return;
	}
	width = dst.width;
	if (is_division(op)) {
		emit_division(b, op, width, d, dw, a, c);
		return;
	}
	sop = sljit_op2_of(op);
	if (sop < 0) {
		fail(b, "alu: unknown operation");
		return;
	}
	if (!load_widened(b, a, width, SLJIT_R0, &s1, &s1w)) {
		return;
	}
	if (!load_widened(b, c, width, SLJIT_R1, &s2, &s2w)) {
		return;
	}
	sljit_emit_op2(b->c, sop | width_flag(width), d, dw, s1, s1w, s2, s2w);
}

/* The sljit move of size bytes (sign: the signed load forms). -1: invalid size. */
static sljit_s32 host_move_of(uint8 size, std_bool sign_extend)
{
	switch (size) {
	case 1U:
		return sign_extend ? SLJIT_MOV_S8 : SLJIT_MOV_U8;
	case 2U:
		return sign_extend ? SLJIT_MOV_S16 : SLJIT_MOV_U16;
	case 4U:
		return sign_extend ? SLJIT_MOV_S32 : SLJIT_MOV_U32;
	case 8U:
		return SLJIT_MOV;
	default:
		return -1;
	}
}

static void bind_jump(AthrillJitBuilder *b, AthrillJitLabel *label, struct sljit_jump *jump);

static std_bool is_register(sljit_s32 arg)
{
	return ((arg & SLJIT_MEM) == 0) && (arg != SLJIT_IMM);
}

/* The sljit operand for host memory at (addr + bias); it may use R0. */
static std_bool host_address(AthrillJitBuilder *b, AthrillJitOperand addr, AthrillJitOperand bias, sljit_s32 *mem, sljit_sw *memw)
{
	sljit_s32 s1;
	sljit_sw s1w;
	sljit_s32 s2;
	sljit_sw s2w;

	if ((addr.kind != ATHRILL_JIT_OPERAND_IMM) && (addr.width != 8U)) {
		fail(b, "host access: the address must be 8 bytes");
		return FALSE;
	}
	if ((bias.kind != ATHRILL_JIT_OPERAND_IMM) && (bias.width != 8U)) {
		fail(b, "host access: the bias must be 8 bytes");
		return FALSE;
	}
	if (!to_sljit(b, addr, &s1, &s1w) || !to_sljit(b, bias, &s2, &s2w)) {
		return FALSE;
	}
	*memw = 0;
	if (is_register(s1) && is_register(s2)) {
		*mem = SLJIT_MEM2(s1, s2);
		return TRUE;
	}
	sljit_emit_op2(b->c, SLJIT_ADD, SLJIT_R0, 0, s1, s1w, s2, s2w);
	*mem = SLJIT_MEM1(SLJIT_R0);
	return TRUE;
}

void athrill_jit_load_host(AthrillJitBuilder *b, AthrillJitOperand dst, AthrillJitOperand addr,
			   AthrillJitOperand bias, uint8 size, std_bool sign_extend)
{
	sljit_s32 d;
	sljit_sw dw;
	sljit_s32 mem;
	sljit_sw memw;
	sljit_s32 move = host_move_of(size, sign_extend);

	if (b->failed) {
		return;
	}
	if (move < 0) {
		fail(b, "load_host: size must be 1, 2, 4 or 8");
		return;
	}
	if (!is_destination(dst) || (dst.width != 8U)) {
		fail(b, "load_host: the destination must be an 8-byte CORE, CTX or ABS field");
		return;
	}
	if (!to_sljit(b, dst, &d, &dw) || !host_address(b, addr, bias, &mem, &memw)) {
		return;
	}
	if (is_register(d)) {
		sljit_emit_op1(b->c, move, d, dw, mem, memw);
		return;
	}
	sljit_emit_op1(b->c, move, SLJIT_R1, 0, mem, memw);
	sljit_emit_op1(b->c, SLJIT_MOV, d, dw, SLJIT_R1, 0);
}

void athrill_jit_memory_barrier(AthrillJitBuilder *b)
{
	if (b->failed) {
		return;
	}
	if (sljit_emit_op0(b->c, SLJIT_MEMORY_BARRIER) == SLJIT_ERR_UNSUPPORTED) {
		fail(b, "memory_barrier: the host has none");
	}
}

void athrill_jit_store_host(AthrillJitBuilder *b, AthrillJitOperand src, AthrillJitOperand addr,
			    AthrillJitOperand bias, uint8 size)
{
	sljit_s32 s;
	sljit_sw sw;
	sljit_s32 mem;
	sljit_sw memw;
	sljit_s32 move = host_move_of(size, FALSE);

	if (b->failed) {
		return;
	}
	if (move < 0) {
		fail(b, "store_host: size must be 1, 2, 4 or 8");
		return;
	}
	if ((src.kind != ATHRILL_JIT_OPERAND_IMM) && (src.width < size)) {
		fail(b, "store_host: the source is narrower than size");
		return;
	}
	if (!to_sljit(b, src, &s, &sw) || !host_address(b, addr, bias, &mem, &memw)) {
		return;
	}
	if (!is_register(s)) {
		sljit_emit_op1(b->c, (size == 8U) ? SLJIT_MOV : SLJIT_MOV32, SLJIT_R1, 0, s, sw);
		s = SLJIT_R1;
	}
	sljit_emit_op1(b->c, move, mem, memw, s, 0);
}

static std_bool is_temp(AthrillJitOperand op)
{
	return (op.kind == ATHRILL_JIT_OPERAND_TEMP) && (op.width == 8U);
}

void athrill_jit_look_up(AthrillJitBuilder *b, AthrillJitOperand dst, AthrillJitOperand address,
			 const AthrillJitTable *table, AthrillJitLabel *miss)
{
	sljit_s32 d;
	sljit_s32 a;
	sljit_sw unused;

	if (b->failed) {
		return;
	}
	if (!is_temp(dst) || !is_temp(address) || (dst.value == address.value)) {
		fail(b, "look_up: dst and address must be two 8-byte TEMPs");
		return;
	}
	if ((table->compared == 0U) || (miss == NULL)) {
		fail(b, "look_up: no bits to compare, or a NULL label");
		return;
	}
	if (!to_sljit(b, dst, &d, &unused) || !to_sljit(b, address, &a, &unused)) {
		return;
	}
	/* R0 = the entry minus entries, R1 = tag xor address */
	sljit_emit_op2(b->c, SLJIT_LSHR, SLJIT_R0, 0, a, 0, SLJIT_IMM, (sljit_sw)table->address_shift);
	sljit_emit_op2(b->c, SLJIT_AND, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, (sljit_sw)table->offset_mask);
	sljit_emit_op2(b->c, SLJIT_ADD, SLJIT_R0, 0, SLJIT_R0, 0, JIT_REG_CORE, 0);
	sljit_emit_op1(b->c, SLJIT_MOV, SLJIT_R1, 0, SLJIT_MEM1(SLJIT_R0), (sljit_sw)table->entries + (sljit_sw)table->tag);
	sljit_emit_op2(b->c, SLJIT_XOR, SLJIT_R1, 0, SLJIT_R1, 0, a, 0);
	if (table->maximum != 0U) {
		bind_jump(b, miss, sljit_emit_cmp(b->c, SLJIT_GREATER, SLJIT_R1, 0, SLJIT_IMM, (sljit_sw)table->maximum));
	}
	sljit_emit_op2u(b->c, SLJIT_AND | SLJIT_SET_Z, SLJIT_R1, 0, SLJIT_IMM, (sljit_sw)table->compared);
	bind_jump(b, miss, sljit_emit_jump(b->c, SLJIT_NOT_ZERO));
	sljit_emit_op1(b->c, SLJIT_MOV, d, 0, SLJIT_MEM1(SLJIT_R0), (sljit_sw)table->entries + (sljit_sw)table->bias);
}

void athrill_jit_count(AthrillJitBuilder *b, uint32 n)
{
	if (b->failed) {
		return;
	}
	sljit_emit_op2(b->c, SLJIT_ADD, JIT_REG_DONE, 0, JIT_REG_DONE, 0, SLJIT_IMM, (sljit_sw)n);
}

void athrill_jit_call(AthrillJitBuilder *b, AthrillJitCallFunc func, const void *arg)
{
	if (b->failed) {
		return;
	}
	if (func == NULL) {
		fail(b, "call: NULL function");
		return;
	}
	sljit_emit_op1(b->c, SLJIT_MOV_P, SLJIT_R0, 0, JIT_REG_CORE, 0);
	sljit_emit_op1(b->c, SLJIT_MOV_P, SLJIT_R1, 0, JIT_REG_CTX, 0);
	sljit_emit_op1(b->c, SLJIT_MOV_P, SLJIT_R2, 0, SLJIT_IMM, (sljit_sw)(uintptr_t)arg);
	sljit_emit_icall(b->c, SLJIT_CALL, SLJIT_ARGS3(32, P, P, P), SLJIT_IMM, SLJIT_FUNC_ADDR(func));
	sljit_emit_op1(b->c, SLJIT_MOV_S32, JIT_REG_RESULT, 0, SLJIT_R0, 0);
}

void athrill_jit_call_value(AthrillJitBuilder *b, AthrillJitCallValueFunc func, uint32 value)
{
	if (b->failed) {
		return;
	}
	if (func == NULL) {
		fail(b, "call_value: NULL function");
		return;
	}
	sljit_emit_op1(b->c, SLJIT_MOV_P, SLJIT_R0, 0, JIT_REG_CORE, 0);
	sljit_emit_op1(b->c, SLJIT_MOV32, SLJIT_R1, 0, SLJIT_IMM, (sljit_sw)value);
	sljit_emit_icall(b->c, SLJIT_CALL, SLJIT_ARGS2(32, P, 32), SLJIT_IMM, SLJIT_FUNC_ADDR(func));
	sljit_emit_op1(b->c, SLJIT_MOV_S32, JIT_REG_RESULT, 0, SLJIT_R0, 0);
}

/* ---- labels and jumps ---- */

AthrillJitLabel *athrill_jit_label_new(AthrillJitBuilder *b)
{
	AthrillJitLabel *label = (AthrillJitLabel *)calloc(1U, sizeof(*label));

	if (label == NULL) {
		fail(b, "out of memory");
		return NULL;
	}
	label->next_in_builder = b->labels;
	b->labels = label;
	return label;
}

static void label_add_pending(AthrillJitBuilder *b, AthrillJitLabel *label, struct sljit_jump *jump)
{
	struct sljit_jump **grown;
	uint32 cap;

	if (label->pending_num == label->pending_cap) {
		cap = (label->pending_cap == 0U) ? 4U : label->pending_cap * 2U;
		grown = (struct sljit_jump **)realloc(label->pending, cap * sizeof(*grown));
		if (grown == NULL) {
			fail(b, "out of memory");
			return;
		}
		label->pending = grown;
		label->pending_cap = cap;
	}
	label->pending[label->pending_num] = jump;
	label->pending_num++;
}

static void bind_jump(AthrillJitBuilder *b, AthrillJitLabel *label, struct sljit_jump *jump)
{
	if (jump == NULL) {
		fail(b, "sljit could not emit a jump");
		return;
	}
	if (label->placed != NULL) {
		sljit_set_label(jump, label->placed);
	} else {
		label_add_pending(b, label, jump);
	}
}

void athrill_jit_label_place(AthrillJitBuilder *b, AthrillJitLabel *label)
{
	uint32 i;

	if (b->failed) {
		return;
	}
	if ((label == NULL) || (label->placed != NULL)) {
		fail(b, "label: NULL or placed twice");
		return;
	}
	label->placed = sljit_emit_label(b->c);
	for (i = 0U; i < label->pending_num; i++) {
		sljit_set_label(label->pending[i], label->placed);
	}
	label->pending_num = 0U;
}

void athrill_jit_jump(AthrillJitBuilder *b, AthrillJitLabel *label)
{
	if (b->failed) {
		return;
	}
	if (label == NULL) {
		fail(b, "jump: NULL label");
		return;
	}
	bind_jump(b, label, sljit_emit_jump(b->c, SLJIT_JUMP));
}

static sljit_s32 sljit_cond_of(AthrillJitCond cond)
{
	switch (cond) {
	case ATHRILL_JIT_EQ:
		return SLJIT_EQUAL;
	case ATHRILL_JIT_NE:
		return SLJIT_NOT_EQUAL;
	case ATHRILL_JIT_LTU:
		return SLJIT_LESS;
	case ATHRILL_JIT_GEU:
		return SLJIT_GREATER_EQUAL;
	case ATHRILL_JIT_GTU:
		return SLJIT_GREATER;
	case ATHRILL_JIT_LEU:
		return SLJIT_LESS_EQUAL;
	case ATHRILL_JIT_LTS:
		return SLJIT_SIG_LESS;
	case ATHRILL_JIT_GES:
		return SLJIT_SIG_GREATER_EQUAL;
	case ATHRILL_JIT_GTS:
		return SLJIT_SIG_GREATER;
	case ATHRILL_JIT_LES:
		return SLJIT_SIG_LESS_EQUAL;
	}
	return -1;
}

static struct sljit_jump *emit_compare(AthrillJitBuilder *b, AthrillJitCond cond,
				       AthrillJitOperand a, AthrillJitOperand c)
{
	sljit_s32 s1;
	sljit_sw s1w;
	sljit_s32 s2;
	sljit_sw s2w;
	sljit_s32 type = sljit_cond_of(cond);
	uint8 width = pair_width(a, c);

	if (type < 0) {
		fail(b, "jump_if: unknown condition");
		return NULL;
	}
	if (!valid_width(width)) {
		fail(b, "jump_if: two immediates (no width)");
		return NULL;
	}
	if (!load_widened(b, a, width, SLJIT_R0, &s1, &s1w)) {
		return NULL;
	}
	if (!load_widened(b, c, width, SLJIT_R1, &s2, &s2w)) {
		return NULL;
	}
	return sljit_emit_cmp(b->c, type | width_flag(width), s1, s1w, s2, s2w);
}

void athrill_jit_jump_if(AthrillJitBuilder *b, AthrillJitCond cond,
			 AthrillJitOperand a, AthrillJitOperand c, AthrillJitLabel *label)
{
	struct sljit_jump *jump;

	if (b->failed) {
		return;
	}
	if (label == NULL) {
		fail(b, "jump_if: NULL label");
		return;
	}
	jump = emit_compare(b, cond, a, c);
	if (b->failed) {
		return;
	}
	bind_jump(b, label, jump);
}

void athrill_jit_set_if(AthrillJitBuilder *b, AthrillJitCond cond, AthrillJitOperand dst,
			AthrillJitOperand a, AthrillJitOperand c)
{
	sljit_s32 s1;
	sljit_sw s1w;
	sljit_s32 s2;
	sljit_sw s2w;
	sljit_s32 d;
	sljit_sw dw;
	sljit_s32 type = sljit_cond_of(cond);
	sljit_s32 set;
	uint8 width = pair_width(a, c);

	if (b->failed) {
		return;
	}
	if (type < 0) {
		fail(b, "set_if: unknown condition");
		return;
	}
	if (!valid_width(width)) {
		fail(b, "set_if: two immediates (no width)");
		return;
	}
	if (!is_destination(dst)) {
		fail(b, "set_if: the destination must be a CORE, CTX, ABS or TEMP field");
		return;
	}
	if (!load_widened(b, a, width, SLJIT_R0, &s1, &s1w) || !load_widened(b, c, width, SLJIT_R1, &s2, &s2w)) {
		return;
	}
	if (!to_sljit(b, dst, &d, &dw)) {
		return;
	}
	/* a condition and its inverse share one flag setting (sljit: even, odd) */
	set = ((type == SLJIT_EQUAL) || (type == SLJIT_NOT_EQUAL)) ? SLJIT_SET_Z : SLJIT_SET(type & ~1);
	sljit_emit_op2u(b->c, SLJIT_SUB | set | width_flag(width), s1, s1w, s2, s2w);
	sljit_emit_op_flags(b->c, (dst.width == 4U) ? SLJIT_MOV32 : SLJIT_MOV, d, dw, type);
}

void athrill_jit_exit(AthrillJitBuilder *b)
{
	athrill_jit_jump(b, b->exit_label);
}

void athrill_jit_exit_if(AthrillJitBuilder *b, AthrillJitCond cond,
			 AthrillJitOperand a, AthrillJitOperand c)
{
	athrill_jit_jump_if(b, cond, a, c, b->exit_label);
}

/* ---- finish ---- */

static void free_labels(AthrillJitBuilder *b)
{
	AthrillJitLabel *label = b->labels;
	AthrillJitLabel *next;

	while (label != NULL) {
		next = label->next_in_builder;
		free(label->pending);
		free(label);
		label = next;
	}
	b->labels = NULL;
}

static std_bool labels_complete(AthrillJitBuilder *b)
{
	AthrillJitLabel *label;

	for (label = b->labels; label != NULL; label = label->next_in_builder) {
		if (label->placed == NULL) {
			return FALSE;
		}
	}
	return TRUE;
}

/* ---- chaining ---- */

#if ATHRILL_JIT_DIRECT_LINKS
/*
 * The site holds a NOP (the exit goes on to the jump through the slot) or a B
 * to the linked block. Arm lets a processor run an instruction while it is
 * changed between these two: it sees the old one or the new one.
 */
#define HOST_NOP	0xd503201fU
#define HOST_B		0x14000000U
#define HOST_B_OFFSET	0x03ffffffU

/* Code pages are writable or executable, per thread: every change is between these two. */
static void sites_writable(void)
{
	pthread_jit_write_protect_np(0);
}

static void sites_executable(void)
{
	pthread_jit_write_protect_np(1);
}

static void site_write(AthrillJitChainSlot *slot, uint32 insn)
{
	if (*slot->site != insn) {
		*slot->site = insn;
		sys_icache_invalidate(slot->site, sizeof(insn));
	}
}

static uint32 site_branch(const AthrillJitChainSlot *slot, const void *entry)
{
	sint64 distance = (sint64)((intptr_t)entry - (intptr_t)slot->site);

	if ((distance >= ATHRILL_JIT_DIRECT_REACH) || (distance < -ATHRILL_JIT_DIRECT_REACH)) {
		return HOST_NOP;	/* too far: through the slot */
	}
	return HOST_B | ((uint32)((uint64)distance >> 2) & HOST_B_OFFSET);
}
#endif

void athrill_jit_chain_exit(AthrillJitBuilder *b, AthrillJitOperand slot_out, uint64 tag)
{
	AthrillJitChainSlot *slot;
	struct sljit_jump *skip;
	sljit_s32 d;
	sljit_sw dw;

	if (b->failed) {
		return;
	}
	if (((slot_out.kind != ATHRILL_JIT_OPERAND_CORE) && (slot_out.kind != ATHRILL_JIT_OPERAND_CTX))
	    || (slot_out.width != 8U)) {
		fail(b, "chain_exit: slot_out must be an 8-byte CORE or CTX field");
		return;
	}
	if (b->slot_num >= JIT_CHAIN_SLOTS_MAX) {
		fail(b, "chain_exit: too many chain exits in one block");
		return;
	}
	if (!to_sljit(b, slot_out, &d, &dw)) {
		return;
	}
	slot = &b->slots[b->slot_num];
	slot->tag = tag;
	slot->state = b->state;
#if ATHRILL_JIT_DIRECT_LINKS
	b->site_labels[b->slot_num] = sljit_emit_label(b->c);
	sljit_emit_op0(b->c, SLJIT_NOP);
#endif
	/* jump through the slot */
	sljit_emit_ijump(b->c, SLJIT_JUMP, SLJIT_MEM0(), (sljit_sw)(uintptr_t)&slot->target);
	/* the stub: unlinked, report the slot and exit (only reached through the slot) */
	b->stub_labels[b->slot_num] = sljit_emit_label(b->c);
	sljit_emit_op1(b->c, SLJIT_MOV, d, dw, SLJIT_IMM, (sljit_sw)(uintptr_t)slot);
	skip = sljit_emit_jump(b->c, SLJIT_JUMP);
	bind_jump(b, b->exit_label, skip);
	b->slot_num++;
}

uint64 athrill_jit_chain_tag(const AthrillJitChainSlot *slot)
{
	return slot->tag;
}

void athrill_jit_near_entry(AthrillJitBuilder *b)
{
	if (b->failed) {
		return;
	}
	b->near_entry = sljit_emit_label(b->c);
}

static void link_slot(AthrillJitChainSlot *slot, const AthrillJitCode *next, void *entry)
{
	AthrillJitState *state = next->state;

	slot->target = entry;
#if ATHRILL_JIT_DIRECT_LINKS
	sites_writable();
	site_write(slot, site_branch(slot, entry));
	sites_executable();
#endif
	if (!slot->linked) {
		slot->linked = TRUE;
		slot->next_linked = state->linked_slots;
		state->linked_slots = slot;
		state->linked_num++;
	}
}

void athrill_jit_chain_link(AthrillJitChainSlot *slot, const AthrillJitCode *next)
{
	if ((slot == NULL) || (next == NULL) || (slot->state != next->state)) {
		return;
	}
	link_slot(slot, next, next->chain_entry);
}

void athrill_jit_chain_link_near(AthrillJitChainSlot *slot, const AthrillJitCode *next)
{
	if ((slot == NULL) || (next == NULL) || (slot->state != next->state)) {
		return;
	}
	link_slot(slot, next, next->near_entry);
}

void athrill_jit_chain_unlink_all(void)
{
	athrill_jit_state_unlink_all(&process_state);
}

void athrill_jit_state_unlink_all(AthrillJitState *state)
{
	AthrillJitChainSlot *slot = state->linked_slots;
	AthrillJitChainSlot *next;

#if ATHRILL_JIT_DIRECT_LINKS
	if (slot != NULL) {
		sites_writable();
		for (next = slot; next != NULL; next = next->next_linked) {
			site_write(next, HOST_NOP);
		}
		sites_executable();
	}
#endif
	while (slot != NULL) {
		next = slot->next_linked;
		slot->target = slot->stub;
		slot->linked = FALSE;
		slot->next_linked = NULL;
		slot = next;
	}
	state->linked_slots = NULL;
	state->linked_num = 0U;
	if (state->indirect_used != 0U) {
		indirect_clear(state);
	}
}

std_bool athrill_jit_chain_is_direct(const AthrillJitChainSlot *slot)
{
#if ATHRILL_JIT_DIRECT_LINKS
	return *slot->site != HOST_NOP;
#else
	(void)slot;
	return FALSE;
#endif
}

uint32 athrill_jit_chain_links(void)
{
	return athrill_jit_state_links(&process_state);
}

uint32 athrill_jit_state_links(const AthrillJitState *state)
{
	return state->linked_num;
}

void athrill_jit_chain_indirect(AthrillJitBuilder *b, AthrillJitOperand pc)
{
	sljit_s32 s;
	sljit_sw sw;
	struct sljit_jump *miss;
	AthrillJitState *state = b->state;

	if (b->failed) {
		return;
	}
	if ((pc.kind != ATHRILL_JIT_OPERAND_IMM) && (pc.width != 8U)) {
		fail(b, "chain_indirect: the pc must be 8 bytes");
		return;
	}
	if (!to_sljit(b, pc, &s, &sw)) {
		return;
	}
	if (!state->indirect_ready) {
		indirect_clear(state);
	}
	/* R0 = pc; R1 = &state->indirect[(pc >> 1) % entries] */
	sljit_emit_op1(b->c, SLJIT_MOV, SLJIT_R0, 0, s, sw);
	sljit_emit_op2(b->c, SLJIT_LSHR, SLJIT_R1, 0, SLJIT_R0, 0, SLJIT_IMM, 1);
	sljit_emit_op2(b->c, SLJIT_AND, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, (sljit_sw)(ATHRILL_JIT_INDIRECT_ENTRIES - 1U));
	sljit_emit_op2(b->c, SLJIT_SHL, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, 4);	/* sizeof(JitIndirectEntry) */
	sljit_emit_op2(b->c, SLJIT_ADD, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, (sljit_sw)(uintptr_t)state->indirect);
	sljit_emit_op1(b->c, SLJIT_MOV, SLJIT_R2, 0, SLJIT_MEM1(SLJIT_R1), 0);
	miss = sljit_emit_cmp(b->c, SLJIT_NOT_EQUAL, SLJIT_R2, 0, SLJIT_R0, 0);
	sljit_emit_ijump(b->c, SLJIT_JUMP, SLJIT_MEM1(SLJIT_R1), (sljit_sw)sizeof(uint64));
	sljit_set_label(miss, sljit_emit_label(b->c));
}

void athrill_jit_chain_indirect_set(uint64 pc, const AthrillJitCode *next)
{
	JitIndirectEntry *e;

	if ((next == NULL) || ((pc & 1U) != 0U)) {
		return;
	}
	AthrillJitState *state = next->state;
	if (!state->indirect_ready) {
		indirect_clear(state);
	}
	e = &state->indirect[(pc >> 1) & (ATHRILL_JIT_INDIRECT_ENTRIES - 1U)];
	if (e->pc == 1U) {
		state->indirect_used++;
	}
	e->pc = pc;
	e->chain_entry = next->chain_entry;
}

void athrill_jit_builder_abort(AthrillJitBuilder *b)
{
	if (b == NULL) {
		return;
	}
	free(b->slots);
	free_labels(b);
	sljit_free_compiler(b->c);
	free(b);
}

AthrillJitCode *athrill_jit_builder_finish(AthrillJitBuilder *b)
{
	AthrillJitCode *code;
	void *entry;
	sljit_s32 err;
	uint32 i;

	if (b == NULL) {
		return NULL;
	}
	/* A block that falls off its end exits like athrill_jit_exit(). */
	athrill_jit_label_place(b, b->exit_label);
	if (!b->failed && !labels_complete(b)) {
		fail(b, "a label was used but never placed");
	}
	if (b->failed) {
		athrill_jit_builder_abort(b);
		return NULL;
	}
	sljit_emit_return(b->c, SLJIT_MOV, JIT_REG_DONE, 0);
	err = sljit_get_compiler_error(b->c);
	if (err != SLJIT_SUCCESS) {
		set_error(b->state, "sljit error %d while building", (int)err);
		athrill_jit_builder_abort(b);
		return NULL;
	}
	entry = sljit_generate_code(b->c, 0, NULL);
	if (entry == NULL) {
		set_error(b->state, "sljit_generate_code failed (%d)", (int)sljit_get_compiler_error(b->c));
		athrill_jit_builder_abort(b);
		return NULL;
	}
	code = (AthrillJitCode *)malloc(sizeof(*code));
	if (code == NULL) {
		sljit_free_code(entry, NULL);
		set_error(b->state, "out of memory");
		athrill_jit_builder_abort(b);
		return NULL;
	}
	code->state = b->state;
	code->entry = entry;
	code->chain_entry = (void *)sljit_get_label_addr(b->chain_entry);
	code->near_entry = code->chain_entry;
	if (b->near_entry != NULL) {
		code->near_entry = (void *)sljit_get_label_addr(b->near_entry);
	}
	code->size = (uint32)sljit_get_generated_code_size(b->c);
	code->slots = b->slots;
	code->slot_num = b->slot_num;
	for (i = 0U; i < b->slot_num; i++) {
		code->slots[i].stub = (void *)sljit_get_label_addr(b->stub_labels[i]);
		code->slots[i].target = code->slots[i].stub;
#if ATHRILL_JIT_DIRECT_LINKS
		code->slots[i].site = (uint32 *)sljit_get_label_addr(b->site_labels[i]);
#endif
	}
	b->slots = NULL;	/* now the code's */
	athrill_jit_builder_abort(b);
	return code;
}

/* ---- running ---- */

uint64 athrill_jit_code_run(const AthrillJitCode *code, void *core, void *ctx)
{
	JitEntryFunc fn = (JitEntryFunc)code->entry;

	return (uint64)fn(core, ctx);
}

uint32 athrill_jit_code_size(const AthrillJitCode *code)
{
	return code->size;
}

const void *athrill_jit_code_entry(const AthrillJitCode *code)
{
	return code->entry;
}

void athrill_jit_code_free(AthrillJitCode *code)
{
	if (code == NULL) {
		return;
	}
	AthrillJitState *state = code->state;
	/* no link may point into this code, nor be one of its slots */
	if ((state->linked_slots != NULL) || (state->indirect_used != 0U)) {
		athrill_jit_state_unlink_all(state);
	}
	sljit_free_code(code->entry, NULL);
	free(code->slots);
	free(code);
}

/* ---- block cache ---- */

typedef struct {
	std_bool used;
	AthrillAddrType pc;
	uint32 key;
	uint64 generation;
	AthrillJitCode *code;	/* NULL: the slot is kept for (pc, key) but holds no block */
} JitCacheSlot;

struct AthrillJitCache {
	JitCacheSlot *slots;
	uint32 capacity;	/* a power of 2 */
	uint32 used_slots;
	AthrillJitCacheStats stats;
};

AthrillJitCache *athrill_jit_cache_create(uint32 capacity)
{
	AthrillJitCache *cache;
	uint32 cap = 16U;

	while (cap < capacity) {
		cap *= 2U;
	}
	cache = (AthrillJitCache *)calloc(1U, sizeof(*cache));
	if (cache == NULL) {
		return NULL;
	}
	/* twice the blocks, so the table never fills */
	cache->slots = (JitCacheSlot *)calloc((size_t)cap * 2U, sizeof(JitCacheSlot));
	if (cache->slots == NULL) {
		free(cache);
		return NULL;
	}
	cache->capacity = cap;
	return cache;
}

static uint32 slot_count(const AthrillJitCache *cache)
{
	return cache->capacity * 2U;
}

static uint32 slot_hash(const AthrillJitCache *cache, AthrillAddrType pc, uint32 key)
{
	uint64 h = ((uint64)pc ^ ((uint64)key << 48)) * 0x9E3779B97F4A7C15ULL;

	return (uint32)(h >> 32) & (slot_count(cache) - 1U);
}

void athrill_jit_cache_flush(AthrillJitCache *cache)
{
	uint32 i;

	for (i = 0U; i < slot_count(cache); i++) {
		athrill_jit_code_free(cache->slots[i].code);
	}
	memset(cache->slots, 0, (size_t)slot_count(cache) * sizeof(JitCacheSlot));
	cache->used_slots = 0U;
	cache->stats.blocks = 0U;
	cache->stats.code_bytes = 0U;
}

void athrill_jit_cache_destroy(AthrillJitCache *cache)
{
	if (cache == NULL) {
		return;
	}
	athrill_jit_cache_flush(cache);
	free(cache->slots);
	free(cache);
}

/* The slot of (pc, key), or the empty slot where it would go. */
static JitCacheSlot *find_slot(AthrillJitCache *cache, AthrillAddrType pc, uint32 key)
{
	uint32 mask = slot_count(cache) - 1U;
	uint32 i = slot_hash(cache, pc, key);
	JitCacheSlot *slot;

	for (;;) {
		slot = &cache->slots[i];
		if (!slot->used) {
			return slot;
		}
		if ((slot->pc == pc) && (slot->key == key)) {
			return slot;
		}
		i = (i + 1U) & mask;
	}
}

static void drop_block(AthrillJitCache *cache, JitCacheSlot *slot)
{
	if (slot->code == NULL) {
		return;
	}
	cache->stats.code_bytes -= slot->code->size;
	cache->stats.blocks--;
	athrill_jit_code_free(slot->code);
	slot->code = NULL;
}

const AthrillJitCode *athrill_jit_cache_lookup(AthrillJitCache *cache,
					       AthrillAddrType pc, uint32 key, uint64 generation)
{
	JitCacheSlot *slot = find_slot(cache, pc, key);

	cache->stats.lookups++;
	if (!slot->used || (slot->code == NULL)) {
		return NULL;
	}
	if (slot->generation != generation) {
		cache->stats.stale++;
		drop_block(cache, slot);
		return NULL;
	}
	cache->stats.hits++;
	return slot->code;
}

void athrill_jit_cache_insert(AthrillJitCache *cache, AthrillAddrType pc, uint32 key,
			      uint64 generation, AthrillJitCode *code)
{
	JitCacheSlot *slot;

	if (code == NULL) {
		return;
	}
	slot = find_slot(cache, pc, key);
	if (!slot->used && (cache->used_slots >= cache->capacity)) {
		cache->stats.flushes++;
		athrill_jit_cache_flush(cache);
		slot = find_slot(cache, pc, key);
	}
	if (slot->used) {
		drop_block(cache, slot);
	} else {
		slot->used = TRUE;
		slot->pc = pc;
		slot->key = key;
		cache->used_slots++;
	}
	slot->generation = generation;
	slot->code = code;
	cache->stats.inserts++;
	cache->stats.blocks++;
	cache->stats.code_bytes += code->size;
}

void athrill_jit_cache_get_stats(const AthrillJitCache *cache, AthrillJitCacheStats *stats)
{
	*stats = cache->stats;
}
