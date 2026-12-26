/*
 * Unit tests of the target-independent JIT (src/main/jit/athrill_jit.h).
 *
 * Every result is compared with an independent C reference, never with
 * the JIT itself:
 *   1. alu: every operation, 32 and 64 bit, every operand kind, random and
 *      boundary values; shift counts masked as specified.
 *   2. mov / movs: widening (zero / sign) and narrowing; host loads and
 *      stores of 1, 2, 4 and 8 bytes at any alignment (zero / sign).
 *   3. conditions: every condition, 32 and 64 bit, at the signed and
 *      unsigned boundaries.
 *   4. division: the RISC-V rules (x / 0 = -1, x % 0 = x, MIN / -1 = MIN,
 *      MIN % -1 = 0) written with guards; on an x86 host a missing guard
 *      would kill the test.
 *   5. a toy target: an interpreter and a JIT (native ADDI/ADD/SUB/BNE,
 *      call-threaded for the rest) run the same programs under the same
 *      clock budgets; the whole CPU state, clock and executed counts must
 *      be identical.
 *   6. a trap in the middle of a block: the block stops at the faulting
 *      instruction with its pc and clock, as the interpreter does.
 *   7. the cache: hits, stale generations, keys, full-cache flush, stats.
 *   8. invalid descriptions are refused (no code, an error message).
 *   9. links under change: random blocks whose links are made, moved and
 *      taken away, also while they run, follow a table of the links.
 */
#include "athrill_jit.h"
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <pthread.h>
#include <unistd.h>
#endif

/* where linked exits must be direct branches (see athrill_jit.c) */
#if defined(__APPLE__) && defined(__aarch64__) && (!defined(ATHRILL_JIT_DIRECT_LINKS) || ATHRILL_JIT_DIRECT_LINKS)
#define EXPECT_DIRECT_LINKS 1
#else
#define EXPECT_DIRECT_LINKS 0
#endif

static int failures;
static int checks;

#define CHECK(cond, ...) \
	do { \
		checks++; \
		if (!(cond)) { \
			failures++; \
			if (failures <= 20) { \
				printf("  FAIL %s:%d: ", __FILE__, __LINE__); \
				printf(__VA_ARGS__); \
				printf("\n"); \
			} \
		} \
	} while (0)

static uint64 rng_state = 0x0123456789ABCDEFULL;

static uint64 rnd(void)
{
	/* xorshift64*: fixed seed, the same numbers on every host */
	rng_state ^= rng_state >> 12;
	rng_state ^= rng_state << 25;
	rng_state ^= rng_state >> 27;
	return rng_state * 0x2545F4914F6CDD1DULL;
}

static const uint64 boundary64[] = {
	0ULL, 1ULL, 2ULL, 31ULL, 32ULL, 33ULL, 63ULL, 64ULL, 65ULL,
	0x7FFFFFFFULL, 0x80000000ULL, 0xFFFFFFFFULL, 0x100000000ULL,
	0x7FFFFFFFFFFFFFFFULL, 0x8000000000000000ULL, 0xFFFFFFFFFFFFFFFFULL,
	0xFFFFFFFFFFFFFFFEULL, 0x123456789ABCDEF0ULL,
};
#define BOUNDARY_NUM (sizeof(boundary64) / sizeof(boundary64[0]))

static uint64 sample(int i)
{
	if (i < (int)BOUNDARY_NUM) {
		return boundary64[i];
	}
	return rnd();
}

/* ------------------------------------------------------------------ */
/* 1. alu                                                              */

typedef struct {
	uint64 a;
	uint64 c;
	uint64 dst;
	uint32 a32;
	uint32 c32;
	uint32 dst32;
} AluCore;

typedef struct {
	uint64 c;
	uint32 c32;
} AluCtx;

static uint64 abs_var64;
static uint32 abs_var32;

static uint64 ref_alu(AthrillJitAluOp op, uint64 a, uint64 c, int width)
{
	uint64 mask = (width == 4) ? 0xFFFFFFFFULL : 0xFFFFFFFFFFFFFFFFULL;
	unsigned shift = (unsigned)(c & (uint64)(width * 8 - 1));
	uint64 r;

	a &= mask;
	c &= mask;
	switch (op) {
	case ATHRILL_JIT_ADD:
		r = a + c;
		break;
	case ATHRILL_JIT_SUB:
		r = a - c;
		break;
	case ATHRILL_JIT_MUL:
		r = a * c;
		break;
	case ATHRILL_JIT_AND:
		r = a & c;
		break;
	case ATHRILL_JIT_OR:
		r = a | c;
		break;
	case ATHRILL_JIT_XOR:
		r = a ^ c;
		break;
	case ATHRILL_JIT_SHL:
		r = a << shift;
		break;
	case ATHRILL_JIT_SHR:
		r = a >> shift;
		break;
	case ATHRILL_JIT_SAR:
		if (width == 4) {
			r = (uint64)(uint32)((sint32)(uint32)a >> shift);
		} else {
			r = (uint64)((sint64)a >> shift);
		}
		break;
	default:
		r = 0;
		break;
	}
	return r & mask;
}

static const char *alu_name[] = {
	"ADD", "SUB", "MUL", "AND", "OR", "XOR", "SHL", "SHR", "SAR",
};

/* The second source as each operand kind: 0 core, 1 ctx, 2 abs, 3 imm. */
static AthrillJitOperand second_source(int kind, int width, uint64 value)
{
	if (kind == 0) {
		return (width == 4) ? athrill_jit_core(offsetof(AluCore, c32), 4) : athrill_jit_core(offsetof(AluCore, c), 8);
	}
	if (kind == 1) {
		return (width == 4) ? athrill_jit_ctx(offsetof(AluCtx, c32), 4) : athrill_jit_ctx(offsetof(AluCtx, c), 8);
	}
	if (kind == 2) {
		return (width == 4) ? athrill_jit_abs(&abs_var32, 4) : athrill_jit_abs(&abs_var64, 8);
	}
	return athrill_jit_imm((sint64)value);
}

static void test_alu(void)
{
	int op;
	int width;
	int kind;
	int i;
	AthrillJitBuilder *b;
	AthrillJitCode *code;
	AluCore core;
	AluCtx ctx;
	uint64 a;
	uint64 c;
	uint64 got;
	uint64 want;

	for (op = ATHRILL_JIT_ADD; op <= ATHRILL_JIT_SAR; op++) {
		for (width = 4; width <= 8; width += 4) {
			for (kind = 0; kind < 4; kind++) {
				/* An immediate is fixed in the code: one block per value. */
				int cases = (kind == 3) ? 24 : 400;
				AthrillJitCode *shared = NULL;

				if (kind != 3) {
					b = athrill_jit_builder_create();
					athrill_jit_alu(b, (AthrillJitAluOp)op,
						(width == 4) ? athrill_jit_core(offsetof(AluCore, dst32), 4) : athrill_jit_core(offsetof(AluCore, dst), 8),
						(width == 4) ? athrill_jit_core(offsetof(AluCore, a32), 4) : athrill_jit_core(offsetof(AluCore, a), 8),
						second_source(kind, width, 0));
					shared = athrill_jit_builder_finish(b);
					CHECK(shared != NULL, "alu %s/%d kind %d: no code (%s)", alu_name[op], width, kind, athrill_jit_last_error());
					if (shared == NULL) {
						continue;
					}
				}
				for (i = 0; i < cases; i++) {
					a = sample(i);
					c = sample((i * 7 + 3) % ((int)BOUNDARY_NUM + 22));
					if (kind == 3) {
						c = sample(i);
						a = rnd();
						b = athrill_jit_builder_create();
						athrill_jit_alu(b, (AthrillJitAluOp)op,
							(width == 4) ? athrill_jit_core(offsetof(AluCore, dst32), 4) : athrill_jit_core(offsetof(AluCore, dst), 8),
							(width == 4) ? athrill_jit_core(offsetof(AluCore, a32), 4) : athrill_jit_core(offsetof(AluCore, a), 8),
							second_source(kind, width, c));
						code = athrill_jit_builder_finish(b);
						CHECK(code != NULL, "alu imm: no code (%s)", athrill_jit_last_error());
						if (code == NULL) {
							continue;
						}
					} else {
						code = shared;
					}
					memset(&core, 0xA5, sizeof(core));
					core.a = a;
					core.a32 = (uint32)a;
					core.c = c;
					core.c32 = (uint32)c;
					ctx.c = c;
					ctx.c32 = (uint32)c;
					abs_var64 = c;
					abs_var32 = (uint32)c;
					(void)athrill_jit_code_run(code, &core, &ctx);
					got = (width == 4) ? core.dst32 : core.dst;
					want = ref_alu((AthrillJitAluOp)op, a, c, width);
					CHECK(got == want, "alu %s/%d kind %d: a=%016llx c=%016llx got %016llx want %016llx",
					      alu_name[op], width, kind, (unsigned long long)a, (unsigned long long)c,
					      (unsigned long long)got, (unsigned long long)want);
					if (width == 4) {
						CHECK(core.dst == 0xA5A5A5A5A5A5A5A5ULL, "alu 32-bit wrote the 64-bit field");
					}
					if (kind == 3) {
						athrill_jit_code_free(code);
					}
				}
				athrill_jit_code_free(shared);
			}
		}
	}
}

/* ------------------------------------------------------------------ */
/* 2. mov / movs                                                       */

typedef struct {
	uint32 s32;
	uint64 s64;
	uint64 d64;
	uint32 d32;
} MovCore;

static void test_mov(void)
{
	int i;
	MovCore core;
	AthrillJitBuilder *b;
	AthrillJitCode *zext;
	AthrillJitCode *sext;
	AthrillJitCode *narrow;
	uint64 v;

	b = athrill_jit_builder_create();
	athrill_jit_mov(b, athrill_jit_core(offsetof(MovCore, d64), 8), athrill_jit_core(offsetof(MovCore, s32), 4));
	zext = athrill_jit_builder_finish(b);
	b = athrill_jit_builder_create();
	athrill_jit_movs(b, athrill_jit_core(offsetof(MovCore, d64), 8), athrill_jit_core(offsetof(MovCore, s32), 4));
	sext = athrill_jit_builder_finish(b);
	b = athrill_jit_builder_create();
	athrill_jit_mov(b, athrill_jit_core(offsetof(MovCore, d32), 4), athrill_jit_core(offsetof(MovCore, s64), 8));
	narrow = athrill_jit_builder_finish(b);
	CHECK((zext != NULL) && (sext != NULL) && (narrow != NULL), "mov: no code (%s)", athrill_jit_last_error());
	if ((zext == NULL) || (sext == NULL) || (narrow == NULL)) {
		return;
	}
	for (i = 0; i < 200; i++) {
		v = sample(i);
		memset(&core, 0x5A, sizeof(core));
		core.s32 = (uint32)v;
		core.s64 = v;
		(void)athrill_jit_code_run(zext, &core, NULL);
		CHECK(core.d64 == (uint64)(uint32)v, "mov zero-extend %08x -> %016llx", (unsigned)(uint32)v, (unsigned long long)core.d64);
		(void)athrill_jit_code_run(sext, &core, NULL);
		CHECK(core.d64 == (uint64)(sint64)(sint32)(uint32)v, "movs sign-extend %08x -> %016llx", (unsigned)(uint32)v, (unsigned long long)core.d64);
		(void)athrill_jit_code_run(narrow, &core, NULL);
		CHECK(core.d32 == (uint32)v, "mov narrow %016llx -> %08x", (unsigned long long)v, (unsigned)core.d32);
	}
	athrill_jit_code_free(zext);
	athrill_jit_code_free(sext);
	athrill_jit_code_free(narrow);
}

/* ------------------------------------------------------------------ */
/* 2b. host memory through a computed address                          */

typedef struct {
	uint64 addr;
	uint64 bias;
	uint64 value;
	uint64 loaded;
} HostCore;

/* The reference: little-endian bytes of mem at offset, extended as asked. */
static uint64 ref_load(const uint8 *mem, uint32 offset, uint8 size, int sign_extend)
{
	uint64 v = 0U;
	uint32 i;

	for (i = 0U; i < size; i++) {
		v |= (uint64)mem[offset + i] << (8U * i);
	}
	if (sign_extend && (size < 8U) && ((v >> (8U * size - 1U)) & 1U)) {
		v |= ~0ULL << (8U * size);
	}
	return v;
}

static void test_host_memory(void)
{
	static const uint8 sizes[] = { 1U, 2U, 4U, 8U };
	uint8 mem[64];
	uint8 want[64];
	HostCore core;
	AthrillJitBuilder *b;
	AthrillJitCode *load[4][2];
	AthrillJitCode *store[4];
	const uint64 guest_base = 0x40000000ULL;
	uint32 k;
	uint32 sign;
	uint32 offset;
	uint32 i;
	int n;

	for (k = 0U; k < 4U; k++) {
		for (sign = 0U; sign < 2U; sign++) {
			b = athrill_jit_builder_create();
			athrill_jit_load_host(b, athrill_jit_core(offsetof(HostCore, loaded), 8),
					      athrill_jit_core(offsetof(HostCore, addr), 8),
					      athrill_jit_core(offsetof(HostCore, bias), 8), sizes[k], sign != 0U);
			load[k][sign] = athrill_jit_builder_finish(b);
			CHECK(load[k][sign] != NULL, "load_host %u/%u: no code (%s)", sizes[k], sign, athrill_jit_last_error());
		}
		b = athrill_jit_builder_create();
		athrill_jit_store_host(b, athrill_jit_core(offsetof(HostCore, value), 8),
				       athrill_jit_core(offsetof(HostCore, addr), 8),
				       athrill_jit_core(offsetof(HostCore, bias), 8), sizes[k]);
		store[k] = athrill_jit_builder_finish(b);
		CHECK(store[k] != NULL, "store_host %u: no code (%s)", sizes[k], athrill_jit_last_error());
	}
	for (n = 0; n < 400; n++) {
		k = (uint32)(rnd() % 4U);
		offset = (uint32)(rnd() % (64U - 8U));	/* any alignment */
		for (i = 0U; i < 64U; i++) {
			mem[i] = (uint8)rnd();
		}
		memcpy(want, mem, sizeof(mem));
		core.addr = guest_base + offset;
		core.bias = (uint64)(uintptr_t)mem - guest_base;
		for (sign = 0U; sign < 2U; sign++) {
			if (load[k][sign] == NULL) {
				continue;
			}
			core.loaded = 0xA5A5A5A5A5A5A5A5ULL;
			(void)athrill_jit_code_run(load[k][sign], &core, NULL);
			CHECK(core.loaded == ref_load(mem, offset, sizes[k], (int)sign),
			      "load_host %u/%u at +%u: got %016llx want %016llx", sizes[k], sign, offset,
			      (unsigned long long)core.loaded, (unsigned long long)ref_load(mem, offset, sizes[k], (int)sign));
		}
		if (store[k] == NULL) {
			continue;
		}
		core.value = rnd();
		for (i = 0U; i < sizes[k]; i++) {
			want[offset + i] = (uint8)(core.value >> (8U * i));
		}
		(void)athrill_jit_code_run(store[k], &core, NULL);
		CHECK(memcmp(mem, want, sizeof(mem)) == 0, "store_host %u at +%u: only the %u bytes change",
		      sizes[k], offset, sizes[k]);
	}
	for (k = 0U; k < 4U; k++) {
		athrill_jit_code_free(load[k][0]);
		athrill_jit_code_free(load[k][1]);
		athrill_jit_code_free(store[k]);
	}
	/* invalid descriptions */
	b = athrill_jit_builder_create();
	athrill_jit_load_host(b, athrill_jit_core(offsetof(HostCore, loaded), 8),
			      athrill_jit_core(offsetof(HostCore, addr), 8), athrill_jit_core(offsetof(HostCore, bias), 8), 3U, FALSE);
	CHECK(athrill_jit_builder_finish(b) == NULL, "load_host: size 3 refused");
	b = athrill_jit_builder_create();
	athrill_jit_load_host(b, athrill_jit_core(offsetof(HostCore, loaded), 4),
			      athrill_jit_core(offsetof(HostCore, addr), 8), athrill_jit_core(offsetof(HostCore, bias), 8), 4U, FALSE);
	CHECK(athrill_jit_builder_finish(b) == NULL, "load_host: 4-byte destination refused");
	b = athrill_jit_builder_create();
	athrill_jit_store_host(b, athrill_jit_core(offsetof(HostCore, value), 4),
			       athrill_jit_core(offsetof(HostCore, addr), 8), athrill_jit_core(offsetof(HostCore, bias), 8), 8U);
	CHECK(athrill_jit_builder_finish(b) == NULL, "store_host: 4-byte source of an 8-byte store refused");
	b = athrill_jit_builder_create();
	athrill_jit_store_host(b, athrill_jit_core(offsetof(HostCore, value), 8),
			       athrill_jit_core(offsetof(HostCore, addr), 4), athrill_jit_core(offsetof(HostCore, bias), 8), 4U);
	CHECK(athrill_jit_builder_finish(b) == NULL, "store_host: 4-byte address refused");
}

/*
 * The barrier is real code and leaves everything as it is. That it makes an
 * order is seen by a target whose cores have threads (Armv8-A: test/order).
 */
static void test_memory_barrier(void)
{
	AthrillJitCode *code[2];
	AthrillJitBuilder *b;
	HostCore core;
	uint64 mem[2] = { 0x1122334455667788ULL, 0U };
	uint32 with;

	for (with = 0U; with < 2U; with++) {
		b = athrill_jit_builder_create();
		athrill_jit_mov(b, athrill_jit_temp(0U, 8U), athrill_jit_core(offsetof(HostCore, addr), 8));
		athrill_jit_load_host(b, athrill_jit_temp(1U, 8U), athrill_jit_temp(0U, 8U),
				      athrill_jit_core(offsetof(HostCore, bias), 8), 8U, FALSE);
		if (with != 0U) {
			athrill_jit_memory_barrier(b);
		}
		athrill_jit_mov(b, athrill_jit_core(offsetof(HostCore, loaded), 8), athrill_jit_temp(1U, 8U));
		athrill_jit_store_host(b, athrill_jit_core(offsetof(HostCore, value), 8), athrill_jit_temp(0U, 8U),
				       athrill_jit_core(offsetof(HostCore, bias), 8), 8U);
		code[with] = athrill_jit_builder_finish(b);
		CHECK(code[with] != NULL, "memory_barrier: no code (%s)", athrill_jit_last_error());
	}
	if ((code[0] != NULL) && (code[1] != NULL)) {
		CHECK(athrill_jit_code_size(code[1]) > athrill_jit_code_size(code[0]), "memory_barrier: no instruction");
		memset(&core, 0, sizeof(core));
		core.bias = (uint64)(uintptr_t)mem;
		core.value = 77U;
		(void)athrill_jit_code_run(code[1], &core, NULL);
		CHECK(core.loaded == 0x1122334455667788ULL, "memory_barrier: loaded 0x%llx", (unsigned long long)core.loaded);
		CHECK(mem[0] == 77U, "memory_barrier: stored 0x%llx", (unsigned long long)mem[0]);
	}
	athrill_jit_code_free(code[0]);
	athrill_jit_code_free(code[1]);
}

/* temporaries: values in host registers, kept across a call */
typedef struct {
	uint64 a;
	uint64 c;
	uint64 out0;
	uint64 out1;
	uint32 out32;
	uint32 calls;
} TempCore;

static int temp_clobber(void *core_v, void *ctx_v, const void *arg)
{
	TempCore *core = (TempCore *)core_v;
	volatile uint64 sink[32];
	uint32 i;

	(void)ctx_v;
	(void)arg;
	for (i = 0U; i < 32U; i++) {
		sink[i] = rnd();	/* uses registers and stack */
	}
	core->calls += (uint32)(sink[3] & 1U) + 1U - (uint32)(sink[3] & 1U);
	return 0;
}

static void test_temps(void)
{
	AthrillJitBuilder *b;
	AthrillJitCode *code;
	TempCore core;
	uint64 want0;
	uint64 want1;
	int i;

	b = athrill_jit_builder_create();
	/* t0 = a + c, t1 = t0 ^ a; a call; out0 = t0 - 1, out1 = t1 + t0, out32 = (uint32)t1 */
	athrill_jit_alu(b, ATHRILL_JIT_ADD, athrill_jit_temp(0, 8), athrill_jit_core(offsetof(TempCore, a), 8),
			athrill_jit_core(offsetof(TempCore, c), 8));
	athrill_jit_alu(b, ATHRILL_JIT_XOR, athrill_jit_temp(1, 8), athrill_jit_temp(0, 8),
			athrill_jit_core(offsetof(TempCore, a), 8));
	athrill_jit_call(b, temp_clobber, NULL);
	athrill_jit_alu(b, ATHRILL_JIT_SUB, athrill_jit_core(offsetof(TempCore, out0), 8), athrill_jit_temp(0, 8),
			athrill_jit_imm(1));
	athrill_jit_alu(b, ATHRILL_JIT_ADD, athrill_jit_core(offsetof(TempCore, out1), 8), athrill_jit_temp(1, 8),
			athrill_jit_temp(0, 8));
	athrill_jit_mov(b, athrill_jit_core(offsetof(TempCore, out32), 4), athrill_jit_temp(1, 8));
	code = athrill_jit_builder_finish(b);
	CHECK(code != NULL, "temps: no code (%s)", athrill_jit_last_error());
	if (code != NULL) {
		for (i = 0; i < 100; i++) {
			memset(&core, 0, sizeof(core));
			core.a = sample(i);
			core.c = rnd();
			want0 = core.a + core.c;
			want1 = want0 ^ core.a;
			(void)athrill_jit_code_run(code, &core, NULL);
			CHECK((core.out0 == want0 - 1U) && (core.out1 == want1 + want0) && (core.out32 == (uint32)want1)
			      && (core.calls == 1U), "temps: a=%016llx kept across the call", (unsigned long long)core.a);
		}
		athrill_jit_code_free(code);
	}
	b = athrill_jit_builder_create();
	athrill_jit_mov(b, athrill_jit_temp(ATHRILL_JIT_TEMPS, 8), athrill_jit_imm(1));
	CHECK(athrill_jit_builder_finish(b) == NULL, "temps: index out of range refused");
}

/* chaining: a linked exit goes on into the next block without returning */
typedef struct {
	uint64 a_runs;
	uint64 b_runs;
	uint64 slot;	/* slot_out */
	uint64 limit;	/* B exits at its entry when done > limit */
} ChainCore;

static AthrillJitCode *chain_block_a(void)
{
	AthrillJitBuilder *b = athrill_jit_builder_create();

	athrill_jit_count(b, 2U);
	athrill_jit_alu(b, ATHRILL_JIT_ADD, athrill_jit_core(offsetof(ChainCore, a_runs), 8),
			athrill_jit_core(offsetof(ChainCore, a_runs), 8), athrill_jit_imm(1));
	athrill_jit_chain_exit(b, athrill_jit_core(offsetof(ChainCore, slot), 8), 0x1234U);
	return athrill_jit_builder_finish(b);
}

static AthrillJitCode *chain_block_b(void)
{
	AthrillJitBuilder *b = athrill_jit_builder_create();

	/* the entry check sees the counts of the block before */
	athrill_jit_exit_if(b, ATHRILL_JIT_GTU, athrill_jit_done(), athrill_jit_core(offsetof(ChainCore, limit), 8));
	athrill_jit_count(b, 3U);
	athrill_jit_alu(b, ATHRILL_JIT_ADD, athrill_jit_core(offsetof(ChainCore, b_runs), 8),
			athrill_jit_core(offsetof(ChainCore, b_runs), 8), athrill_jit_imm(1));
	return athrill_jit_builder_finish(b);
}

static void test_chain(void)
{
	AthrillJitCode *a = chain_block_a();
	AthrillJitCode *bb = chain_block_b();
	AthrillJitCode *b2;
	ChainCore core;
	uint64 done;
	AthrillJitChainSlot *slot;

	CHECK((a != NULL) && (bb != NULL), "chain: no code (%s)", athrill_jit_last_error());
	if ((a == NULL) || (bb == NULL)) {
		return;
	}
	memset(&core, 0, sizeof(core));
	core.limit = 100U;
	done = athrill_jit_code_run(a, &core, NULL);
	CHECK((done == 2U) && (core.a_runs == 1U) && (core.b_runs == 0U) && (core.slot != 0U),
	      "chain unlinked: A alone, slot reported (done %llu)", (unsigned long long)done);
	slot = (AthrillJitChainSlot *)(uintptr_t)core.slot;
	CHECK(athrill_jit_chain_tag(slot) == 0x1234U, "chain: tag kept");
	athrill_jit_chain_link(slot, bb);
	athrill_jit_chain_link(slot, bb);	/* twice: listed once */
	CHECK(athrill_jit_chain_links() == 1U, "chain: one link (%u)", athrill_jit_chain_links());
	core.slot = 0U;
	done = athrill_jit_code_run(a, &core, NULL);
	CHECK((done == 5U) && (core.a_runs == 2U) && (core.b_runs == 1U) && (core.slot == 0U),
	      "chain linked: A then B in one run (done %llu, b %llu)", (unsigned long long)done,
	      (unsigned long long)core.b_runs);
	/* B's entry check stops it: done 2 > limit 1 */
	core.limit = 1U;
	done = athrill_jit_code_run(a, &core, NULL);
	CHECK((done == 2U) && (core.a_runs == 3U) && (core.b_runs == 1U), "chain: next block's entry check exits");
	core.limit = 100U;
	/* unlink all: back to the stub */
	athrill_jit_chain_unlink_all();
	CHECK(athrill_jit_chain_links() == 0U, "chain: unlinked");
	done = athrill_jit_code_run(a, &core, NULL);
	CHECK((done == 2U) && (core.b_runs == 1U) && (core.slot == (uint64)(uintptr_t)slot), "chain: unlinked exits again");
	/* freeing a linked-to block unlinks it */
	athrill_jit_chain_link(slot, bb);
	b2 = chain_block_b();
	athrill_jit_code_free(bb);
	CHECK(athrill_jit_chain_links() == 0U, "chain: free unlinks");
	done = athrill_jit_code_run(a, &core, NULL);
	CHECK((done == 2U) && (core.b_runs == 1U), "chain: no jump into freed code");
	athrill_jit_chain_link(slot, b2);
	done = athrill_jit_code_run(a, &core, NULL);
	CHECK((done == 5U) && (core.b_runs == 2U), "chain: relinked to a new block");
	athrill_jit_code_free(a);
	athrill_jit_code_free(b2);
	CHECK(athrill_jit_chain_links() == 0U, "chain: freeing the slot's own block unlinks");
}

/* indirect chaining: a pc looked up in the core's table */
typedef struct {
	uint64 next_pc;
	uint64 a_runs;
	uint64 b_runs;
	uint64 missed;
	uint64 slot;
	uint64 limit;
} IndirectCore;

static void test_chain_indirect(void)
{
	AthrillJitBuilder *b;
	AthrillJitCode *a;
	AthrillJitCode *bb;
	IndirectCore core;
	uint64 done;
	const uint64 pc = 0x40001234ULL;

	b = athrill_jit_builder_create();
	athrill_jit_count(b, 2U);
	athrill_jit_alu(b, ATHRILL_JIT_ADD, athrill_jit_core(offsetof(IndirectCore, a_runs), 8),
			athrill_jit_core(offsetof(IndirectCore, a_runs), 8), athrill_jit_imm(1));
	athrill_jit_chain_indirect(b, athrill_jit_core(offsetof(IndirectCore, next_pc), 8));
	athrill_jit_mov(b, athrill_jit_core(offsetof(IndirectCore, missed), 8), athrill_jit_imm(1));
	a = athrill_jit_builder_finish(b);
	b = athrill_jit_builder_create();
	athrill_jit_exit_if(b, ATHRILL_JIT_GTU, athrill_jit_done(), athrill_jit_core(offsetof(IndirectCore, limit), 8));
	athrill_jit_count(b, 3U);
	athrill_jit_alu(b, ATHRILL_JIT_ADD, athrill_jit_core(offsetof(IndirectCore, b_runs), 8),
			athrill_jit_core(offsetof(IndirectCore, b_runs), 8), athrill_jit_imm(1));
	bb = athrill_jit_builder_finish(b);
	CHECK((a != NULL) && (bb != NULL), "indirect: no code (%s)", athrill_jit_last_error());
	if ((a == NULL) || (bb == NULL)) {
		return;
	}
	memset(&core, 0, sizeof(core));
	core.limit = 100U;
	core.next_pc = pc;
	done = athrill_jit_code_run(a, &core, NULL);
	CHECK((done == 2U) && (core.missed == 1U) && (core.b_runs == 0U), "indirect: miss goes on");
	athrill_jit_chain_indirect_set(pc, bb);
	core.missed = 0U;
	done = athrill_jit_code_run(a, &core, NULL);
	CHECK((done == 5U) && (core.missed == 0U) && (core.b_runs == 1U), "indirect: hit jumps to the block (done %llu)",
	      (unsigned long long)done);
	/* another pc in the same table position: a miss */
	core.next_pc = pc + 2U * ATHRILL_JIT_INDIRECT_ENTRIES;
	done = athrill_jit_code_run(a, &core, NULL);
	CHECK((done == 2U) && (core.missed == 1U) && (core.b_runs == 1U), "indirect: a different pc misses");
	core.next_pc = pc;
	core.missed = 0U;
	athrill_jit_chain_unlink_all();
	done = athrill_jit_code_run(a, &core, NULL);
	CHECK((done == 2U) && (core.missed == 1U) && (core.b_runs == 1U), "indirect: unlink_all empties the table");
	athrill_jit_chain_indirect_set(pc, bb);
	athrill_jit_code_free(bb);
	core.missed = 0U;
	done = athrill_jit_code_run(a, &core, NULL);
	CHECK((done == 2U) && (core.missed == 1U), "indirect: freeing the block empties the table");
	athrill_jit_code_free(a);
}

/* The same guest PC can resolve to different code in two domains. */
static AthrillJitCode *domain_indirect(AthrillJitState *state)
{
	AthrillJitBuilder *b = athrill_jit_builder_create_in(state);

	athrill_jit_chain_indirect(b, athrill_jit_core(offsetof(IndirectCore, next_pc), 8));
	athrill_jit_count(b, 1U);
	return athrill_jit_builder_finish(b);
}

static AthrillJitCode *domain_target(AthrillJitState *state, uint32 count)
{
	AthrillJitBuilder *b = athrill_jit_builder_create_in(state);

	athrill_jit_count(b, count);
	return athrill_jit_builder_finish(b);
}

static void test_domains(void)
{
	AthrillJitState *one = athrill_jit_state_create();
	AthrillJitState *two = athrill_jit_state_create();
	IndirectCore core = { 0 };
	AthrillJitCode *a;
	AthrillJitCode *b;
	AthrillJitCode *target_a;
	AthrillJitCode *target_b;

	CHECK((one != NULL) && (two != NULL), "domains: allocation");
	if ((one == NULL) || (two == NULL)) {
		athrill_jit_state_destroy(one);
		athrill_jit_state_destroy(two);
		return;
	}
	a = domain_indirect(one);
	b = domain_indirect(two);
	target_a = domain_target(one, 2U);
	target_b = domain_target(two, 3U);
	CHECK((a != NULL) && (b != NULL) && (target_a != NULL) && (target_b != NULL), "domains: code");
	if ((a != NULL) && (b != NULL) && (target_a != NULL) && (target_b != NULL)) {
		core.next_pc = 0x40001234ULL;
		athrill_jit_chain_indirect_set(core.next_pc, target_a);
		athrill_jit_chain_indirect_set(core.next_pc, target_b);
		CHECK(athrill_jit_code_run(a, &core, NULL) == 2U, "domains: first indirect hit");
		CHECK(athrill_jit_code_run(b, &core, NULL) == 3U, "domains: second indirect hit");
		athrill_jit_state_unlink_all(one);
		CHECK(athrill_jit_code_run(a, &core, NULL) == 1U, "domains: first indirect miss");
		CHECK(athrill_jit_code_run(b, &core, NULL) == 3U, "domains: second indirect unchanged");
		athrill_jit_chain_indirect_set(core.next_pc, target_a);
	}
	athrill_jit_code_free(a);
	athrill_jit_code_free(target_a);
	athrill_jit_state_destroy(one);
	if ((b != NULL) && (target_b != NULL)) {
		CHECK(athrill_jit_code_run(b, &core, NULL) == 3U, "domains: after first freed");
	}
	athrill_jit_code_free(b);
	athrill_jit_code_free(target_b);
	athrill_jit_state_destroy(two);
}

/* ------------------------------------------------------------------ */
/* 3. conditions                                                       */

typedef struct {
	uint64 a;
	uint64 c;
	uint32 a32;
	uint32 c32;
	uint32 taken;
} CondCore;

/* a table in the core's structure: the target's TLB */
#define TABLE_ENTRIES 8U
#define TABLE_PAGE 64U

typedef struct {
	uint64 unused;
	uint64 tag;
	uint64 bias;
	uint64 unused2;
} TableEntry;

typedef struct {
	uint64 address;
	uint64 value;
	uint64 missed;
	TableEntry entries[TABLE_ENTRIES];
} TableCore;

static AthrillJitCode *table_block(uint64 compared, uint64 maximum)
{
	AthrillJitBuilder *b = athrill_jit_builder_create();
	AthrillJitLabel *miss = athrill_jit_label_new(b);
	AthrillJitTable table;

	table.entries = offsetof(TableCore, entries);
	table.address_shift = 1U;	/* 64 bytes of page, 32 of entry */
	table.offset_mask = (TABLE_ENTRIES - 1U) * sizeof(TableEntry);
	table.tag = offsetof(TableEntry, tag);
	table.bias = offsetof(TableEntry, bias);
	table.compared = compared;
	table.maximum = maximum;
	athrill_jit_mov(b, athrill_jit_temp(0, 8), athrill_jit_core(offsetof(TableCore, address), 8));
	athrill_jit_look_up(b, athrill_jit_temp(1, 8), athrill_jit_temp(0, 8), &table, miss);
	athrill_jit_load_host(b, athrill_jit_temp(0, 8), athrill_jit_temp(0, 8), athrill_jit_temp(1, 8), 4U, FALSE);
	athrill_jit_mov(b, athrill_jit_core(offsetof(TableCore, value), 8), athrill_jit_temp(0, 8));
	athrill_jit_exit(b);
	athrill_jit_label_place(b, miss);
	athrill_jit_mov(b, athrill_jit_core(offsetof(TableCore, missed), 8), athrill_jit_imm(1));
	return athrill_jit_builder_finish(b);
}

static void test_look_up(void)
{
	static uint8 mem[TABLE_ENTRIES * TABLE_PAGE];
	const uint64 aligned = ~(uint64)(TABLE_PAGE - 1U) | 3U;	/* the page, and a multiple of 4 */
	const uint64 page = ~(uint64)(TABLE_PAGE - 1U);
	AthrillJitCode *code[2];
	AthrillJitBuilder *b;
	AthrillJitTable table;
	TableCore core;
	uint64 entry_page;
	uint32 index;
	uint32 offset;
	uint32 kind;
	uint32 want;
	int hit;
	int n;

	code[0] = table_block(aligned, 0U);
	code[1] = table_block(page, TABLE_PAGE - 4U);
	CHECK((code[0] != NULL) && (code[1] != NULL), "look_up: no code (%s)", athrill_jit_last_error());
	if ((code[0] == NULL) || (code[1] == NULL)) {
		return;
	}
	for (index = 0U; index < sizeof(mem); index++) {
		mem[index] = (uint8)rnd();
	}
	for (n = 0; n < 4000; n++) {
		index = (uint32)(rnd() % TABLE_ENTRIES);
		offset = (uint32)(rnd() % TABLE_PAGE);
		kind = (uint32)(rnd() % 2U);
		entry_page = ((rnd() % 5U) * TABLE_ENTRIES + index) * TABLE_PAGE;
		if ((n % 3) == 0) {
			entry_page |= 0x8000000000000000ULL;
		}
		memset(&core, 0, sizeof(core));
		core.entries[index].tag = entry_page;
		core.entries[index].bias = (uint64)(uintptr_t)&mem[index * TABLE_PAGE] - entry_page;
		core.address = entry_page + offset;
		hit = (kind == 0U) ? ((offset % 4U) == 0U) : (offset <= (TABLE_PAGE - 4U));
		if ((n % 4) == 0) {	/* another page with the same entry */
			core.address ^= (uint64)(TABLE_ENTRIES * TABLE_PAGE) << (rnd() % 40U);
			hit = 0;
		}
		(void)athrill_jit_code_run(code[kind], &core, NULL);
		memcpy(&want, &mem[(index * TABLE_PAGE) + ((offset <= (TABLE_PAGE - 4U)) ? offset : 0U)], 4U);
		CHECK((core.missed == (hit ? 0U : 1U)) && (core.value == (hit ? want : 0U)),
		      "look_up kind %u, page %llx, address %llx: missed %llu", kind, (unsigned long long)entry_page,
		      (unsigned long long)core.address, (unsigned long long)core.missed);
	}
	athrill_jit_code_free(code[0]);
	athrill_jit_code_free(code[1]);
	/* invalid descriptions */
	memset(&table, 0, sizeof(table));
	table.compared = page;
	b = athrill_jit_builder_create();
	athrill_jit_look_up(b, athrill_jit_temp(0, 8), athrill_jit_temp(0, 8), &table, athrill_jit_label_new(b));
	CHECK(athrill_jit_builder_finish(b) == NULL, "look_up: one TEMP for both refused");
	b = athrill_jit_builder_create();
	athrill_jit_look_up(b, athrill_jit_temp(1, 8), athrill_jit_temp(0, 8), &table, NULL);
	CHECK(athrill_jit_builder_finish(b) == NULL, "look_up: NULL label refused");
}

/* the near entry goes round the entry checks */
static void test_chain_near(void)
{
	AthrillJitCode *a = chain_block_a();
	AthrillJitCode *plain = chain_block_b();
	AthrillJitBuilder *b = athrill_jit_builder_create();
	AthrillJitCode *near_code;
	AthrillJitChainSlot *slot;
	ChainCore core;
	uint64 done;

	athrill_jit_exit_if(b, ATHRILL_JIT_GTU, athrill_jit_done(), athrill_jit_core(offsetof(ChainCore, limit), 8));
	athrill_jit_near_entry(b);
	athrill_jit_count(b, 3U);
	near_code = athrill_jit_builder_finish(b);
	CHECK((a != NULL) && (plain != NULL) && (near_code != NULL), "near: no code (%s)", athrill_jit_last_error());
	if ((a == NULL) || (plain == NULL) || (near_code == NULL)) {
		return;
	}
	memset(&core, 0, sizeof(core));	/* limit 0: the entry check exits */
	(void)athrill_jit_code_run(a, &core, NULL);
	slot = (AthrillJitChainSlot *)(uintptr_t)core.slot;
	athrill_jit_chain_link(slot, near_code);
	done = athrill_jit_code_run(a, &core, NULL);
	CHECK(done == 2U, "near: the chain entry checks (done %llu)", (unsigned long long)done);
	athrill_jit_chain_link_near(slot, near_code);
	CHECK(athrill_jit_chain_links() == 1U, "near: listed once");
	done = athrill_jit_code_run(a, &core, NULL);
	CHECK(done == 5U, "near: the near entry does not (done %llu)", (unsigned long long)done);
	athrill_jit_chain_link_near(slot, plain);
	done = athrill_jit_code_run(a, &core, NULL);
	CHECK(done == 2U, "near: without a mark it is the chain entry (done %llu)", (unsigned long long)done);
	athrill_jit_code_free(near_code);
	done = athrill_jit_code_run(a, &core, NULL);
	CHECK((done == 2U) && (athrill_jit_chain_links() == 0U), "near: a free unlinks");
	athrill_jit_code_free(a);
	athrill_jit_code_free(plain);
}

static int ref_cond(AthrillJitCond cond, uint64 a, uint64 c, int width)
{
	sint64 sa;
	sint64 sc;

	if (width == 4) {
		a &= 0xFFFFFFFFULL;
		c &= 0xFFFFFFFFULL;
		sa = (sint32)(uint32)a;
		sc = (sint32)(uint32)c;
	} else {
		sa = (sint64)a;
		sc = (sint64)c;
	}
	switch (cond) {
	case ATHRILL_JIT_EQ: return a == c;
	case ATHRILL_JIT_NE: return a != c;
	case ATHRILL_JIT_LTU: return a < c;
	case ATHRILL_JIT_GEU: return a >= c;
	case ATHRILL_JIT_GTU: return a > c;
	case ATHRILL_JIT_LEU: return a <= c;
	case ATHRILL_JIT_LTS: return sa < sc;
	case ATHRILL_JIT_GES: return sa >= sc;
	case ATHRILL_JIT_GTS: return sa > sc;
	case ATHRILL_JIT_LES: return sa <= sc;
	}
	return -1;
}

static void test_conditions(void)
{
	int cond;
	int width;
	int i;
	int j;
	AthrillJitBuilder *b;
	AthrillJitCode *code;
	AthrillJitLabel *yes;
	AthrillJitLabel *end;
	CondCore core;

	for (cond = ATHRILL_JIT_EQ; cond <= ATHRILL_JIT_LES; cond++) {
		for (width = 4; width <= 8; width += 4) {
			b = athrill_jit_builder_create();
			yes = athrill_jit_label_new(b);
			end = athrill_jit_label_new(b);
			athrill_jit_jump_if(b, (AthrillJitCond)cond,
				(width == 4) ? athrill_jit_core(offsetof(CondCore, a32), 4) : athrill_jit_core(offsetof(CondCore, a), 8),
				(width == 4) ? athrill_jit_core(offsetof(CondCore, c32), 4) : athrill_jit_core(offsetof(CondCore, c), 8),
				yes);
			athrill_jit_mov(b, athrill_jit_core(offsetof(CondCore, taken), 4), athrill_jit_imm(0));
			athrill_jit_jump(b, end);
			athrill_jit_label_place(b, yes);
			athrill_jit_mov(b, athrill_jit_core(offsetof(CondCore, taken), 4), athrill_jit_imm(1));
			athrill_jit_label_place(b, end);
			code = athrill_jit_builder_finish(b);
			CHECK(code != NULL, "cond %d/%d: no code (%s)", cond, width, athrill_jit_last_error());
			if (code == NULL) {
				continue;
			}
			for (i = 0; i < (int)BOUNDARY_NUM + 20; i++) {
				for (j = 0; j < (int)BOUNDARY_NUM + 20; j++) {
					uint64 a = sample(i);
					uint64 c = (i == j) ? a : sample(j);

					core.a = a;
					core.c = c;
					core.a32 = (uint32)a;
					core.c32 = (uint32)c;
					core.taken = 7U;
					(void)athrill_jit_code_run(code, &core, NULL);
					CHECK((int)core.taken == ref_cond((AthrillJitCond)cond, a, c, width),
					      "cond %d/%d a=%016llx c=%016llx got %u", cond, width,
					      (unsigned long long)a, (unsigned long long)c, core.taken);
				}
			}
			athrill_jit_code_free(code);
		}
	}
}

/* exit and exit_if: what runs before and after, and the done counter */
typedef struct {
	uint64 a;
	uint64 c;
	uint32 a32;
	uint32 c32;
	uint32 before;
	uint32 after;
} ExitCore;

/* set_if: every condition, both widths, against ref_cond() */
static void test_set_if(void)
{
	int cond;
	int width;
	int i;
	CondCore core;
	AthrillJitBuilder *b;
	AthrillJitCode *code;

	for (cond = ATHRILL_JIT_EQ; cond <= ATHRILL_JIT_LES; cond++) {
		for (width = 4; width <= 8; width += 4) {
			b = athrill_jit_builder_create();
			if (width == 4) {
				athrill_jit_set_if(b, (AthrillJitCond)cond, athrill_jit_core(offsetof(CondCore, taken), 4),
						   athrill_jit_core(offsetof(CondCore, a32), 4), athrill_jit_core(offsetof(CondCore, c32), 4));
			} else {
				athrill_jit_set_if(b, (AthrillJitCond)cond, athrill_jit_core(offsetof(CondCore, taken), 4),
						   athrill_jit_core(offsetof(CondCore, a), 8), athrill_jit_core(offsetof(CondCore, c), 8));
			}
			code = athrill_jit_builder_finish(b);
			CHECK(code != NULL, "set_if %d/%d: no code (%s)", cond, width, athrill_jit_last_error());
			if (code == NULL) {
				continue;
			}
			for (i = 0; i < 300; i++) {
				uint64 a = sample(i % 40);
				uint64 c = (i < 40) ? sample((i * 7) % 18) : rnd();

				if ((i % 5) == 0) {
					c = a;
				}
				memset(&core, 0, sizeof(core));
				core.a = a;
				core.c = c;
				core.a32 = (uint32)a;
				core.c32 = (uint32)c;
				core.taken = 0x77U;
				(void)athrill_jit_code_run(code, &core, NULL);
				CHECK((int)core.taken == ref_cond((AthrillJitCond)cond, a, c, width),
				      "set_if %d/%d a=%016llx c=%016llx: %u", cond, width, (unsigned long long)a,
				      (unsigned long long)c, core.taken);
			}
			athrill_jit_code_free(code);
		}
	}
}

static void test_exit_if(void)
{
	int cond;
	int width;
	int i;
	int j;
	AthrillJitBuilder *b;
	AthrillJitCode *code;
	ExitCore core;
	uint64 done;
	int want_exit;

	for (cond = ATHRILL_JIT_EQ; cond <= ATHRILL_JIT_LES; cond++) {
		for (width = 4; width <= 8; width += 4) {
			b = athrill_jit_builder_create();
			athrill_jit_count(b, 3U);
			athrill_jit_mov(b, athrill_jit_core(offsetof(ExitCore, before), 4), athrill_jit_imm(1));
			athrill_jit_exit_if(b, (AthrillJitCond)cond,
				(width == 4) ? athrill_jit_core(offsetof(ExitCore, a32), 4) : athrill_jit_core(offsetof(ExitCore, a), 8),
				(width == 4) ? athrill_jit_core(offsetof(ExitCore, c32), 4) : athrill_jit_core(offsetof(ExitCore, c), 8));
			athrill_jit_count(b, 4U);
			athrill_jit_mov(b, athrill_jit_core(offsetof(ExitCore, after), 4), athrill_jit_imm(1));
			athrill_jit_exit(b);
			/* never reached */
			athrill_jit_count(b, 100U);
			athrill_jit_mov(b, athrill_jit_core(offsetof(ExitCore, after), 4), athrill_jit_imm(9));
			code = athrill_jit_builder_finish(b);
			CHECK(code != NULL, "exit_if %d/%d: no code (%s)", cond, width, athrill_jit_last_error());
			if (code == NULL) {
				continue;
			}
			for (i = 0; i < (int)BOUNDARY_NUM + 6; i++) {
				for (j = 0; j < (int)BOUNDARY_NUM + 6; j++) {
					uint64 a = sample(i);
					uint64 c = (i == j) ? a : sample(j);

					core.a = a;
					core.c = c;
					core.a32 = (uint32)a;
					core.c32 = (uint32)c;
					core.before = 0U;
					core.after = 0U;
					done = athrill_jit_code_run(code, &core, NULL);
					want_exit = ref_cond((AthrillJitCond)cond, a, c, width);
					CHECK(core.before == 1U, "exit_if %d/%d: the operation before ran", cond, width);
					if (want_exit) {
						CHECK((done == 3U) && (core.after == 0U),
						      "exit_if %d/%d a=%016llx c=%016llx: should exit (done %llu, after %u)",
						      cond, width, (unsigned long long)a, (unsigned long long)c, (unsigned long long)done, core.after);
					} else {
						CHECK((done == 7U) && (core.after == 1U),
						      "exit_if %d/%d a=%016llx c=%016llx: should stay (done %llu, after %u)",
						      cond, width, (unsigned long long)a, (unsigned long long)c, (unsigned long long)done, core.after);
					}
				}
			}
			athrill_jit_code_free(code);
		}
	}
}

/* call: arguments, the RESULT operand, and fields written by the callee */
typedef struct {
	uint64 seen_ctx;
	uint64 value;
	sint64 result;
	uint32 result32;
	uint32 calls;
} CallCore;

typedef struct {
	uint64 tag;
} CallCtx;

static int call_probe(void *core_v, void *ctx_v, const void *arg)
{
	CallCore *core = (CallCore *)core_v;
	CallCtx *ctx = (CallCtx *)ctx_v;
	const sint32 *ret = (const sint32 *)arg;

	core->seen_ctx = ctx->tag;
	core->value = core->value * 3U + 1U;	/* read by the block afterwards */
	core->calls++;
	return *ret;
}

static int call_value_probe(void *core_v, uint32 value)
{
	CallCore *core = (CallCore *)core_v;

	core->value = core->value * 10U + value;
	core->calls++;
	return (int)(value ^ 0x5AU);
}

static void test_call_value(void)
{
	static const uint32 values[] = { 0U, 1U, 0xFFFFU, 0xE7FEU, 0xF7FFBFFEU, 0xFFFFFFFFU };
	unsigned k;
	AthrillJitBuilder *b;
	AthrillJitCode *code;
	CallCore core;

	for (k = 0U; k < sizeof(values) / sizeof(values[0]); k++) {
		b = athrill_jit_builder_create();
		athrill_jit_call_value(b, call_value_probe, values[k]);
		athrill_jit_mov(b, athrill_jit_core(offsetof(CallCore, result32), 4), athrill_jit_result());
		code = athrill_jit_builder_finish(b);
		CHECK(code != NULL, "call_value: no code (%s)", athrill_jit_last_error());
		if (code == NULL) {
			continue;
		}
		memset(&core, 0, sizeof(core));
		core.value = 7U;
		(void)athrill_jit_code_run(code, &core, NULL);
		CHECK((core.value == 70U + (uint64)values[k]) && (core.calls == 1U) && (core.result32 == (values[k] ^ 0x5AU)),
		      "call_value %08x: value %llu calls %u result %08x", values[k], (unsigned long long)core.value, core.calls,
		      core.result32);
		athrill_jit_code_free(code);
	}
}

static void test_call(void)
{
	static const sint32 returns[] = { 0, 1, -1, 7, 0x7FFFFFFF, (sint32)0x80000000U, -12345 };
	unsigned k;
	AthrillJitBuilder *b;
	AthrillJitCode *code;
	CallCore core;
	CallCtx ctx;

	for (k = 0U; k < sizeof(returns) / sizeof(returns[0]); k++) {
		b = athrill_jit_builder_create();
		athrill_jit_call(b, call_probe, &returns[k]);
		athrill_jit_mov(b, athrill_jit_core(offsetof(CallCore, result), 8), athrill_jit_result());
		athrill_jit_mov(b, athrill_jit_core(offsetof(CallCore, result32), 4), athrill_jit_result());
		/* a native operation after the call sees the callee's write */
		athrill_jit_alu(b, ATHRILL_JIT_ADD, athrill_jit_core(offsetof(CallCore, value), 8),
				athrill_jit_core(offsetof(CallCore, value), 8), athrill_jit_imm(100));
		/* a second call: RESULT is replaced, ctx passed again */
		athrill_jit_call(b, call_probe, &returns[(k + 1U) % (sizeof(returns) / sizeof(returns[0]))]);
		athrill_jit_exit_if(b, ATHRILL_JIT_EQ, athrill_jit_result(), athrill_jit_imm(returns[k]));
		athrill_jit_count(b, 1U);
		code = athrill_jit_builder_finish(b);
		CHECK(code != NULL, "call: no code (%s)", athrill_jit_last_error());
		if (code == NULL) {
			continue;
		}
		memset(&core, 0, sizeof(core));
		core.value = 5U;
		ctx.tag = 0xC0FFEE00ULL + k;
		(void)athrill_jit_code_run(code, &core, &ctx);
		CHECK(core.result == (sint64)returns[k], "call: RESULT %lld want %d", (long long)core.result, returns[k]);
		CHECK(core.result32 == (uint32)returns[k], "call: RESULT (32) %08x want %08x", core.result32, (uint32)returns[k]);
		CHECK(core.seen_ctx == ctx.tag, "call: ctx passed (%llx)", (unsigned long long)core.seen_ctx);
		CHECK(core.calls == 2U, "call: two calls (%u)", core.calls);
		CHECK(core.value == ((5U * 3U + 1U) + 100U) * 3U + 1U, "call: field order (%llu)", (unsigned long long)core.value);
		athrill_jit_code_free(code);
	}
}

/* ------------------------------------------------------------------ */
/* 4. RISC-V division rules with guards                                */

typedef struct {
	uint64 a;
	uint64 c;
	uint64 q;
	uint32 a32;
	uint32 c32;
	uint32 q32;
} DivCore;

/* The RISC-V M extension's results (the reference). */
static uint64 riscv_div(AthrillJitAluOp op, uint64 a, uint64 c, int width)
{
	uint64 mask = (width == 4) ? 0xFFFFFFFFULL : 0xFFFFFFFFFFFFFFFFULL;
	uint64 min = (width == 4) ? 0x80000000ULL : 0x8000000000000000ULL;
	sint64 sa;
	sint64 sc;

	a &= mask;
	c &= mask;
	if (c == 0) {
		if ((op == ATHRILL_JIT_DIVU) || (op == ATHRILL_JIT_DIVS)) {
			return mask;	/* all ones */
		}
		return a;		/* the dividend */
	}
	if ((op == ATHRILL_JIT_DIVS) || (op == ATHRILL_JIT_REMS)) {
		if ((a == min) && (c == mask)) {
			return (op == ATHRILL_JIT_DIVS) ? min : 0;
		}
		if (width == 4) {
			sa = (sint32)(uint32)a;
			sc = (sint32)(uint32)c;
		} else {
			sa = (sint64)a;
			sc = (sint64)c;
		}
		if (op == ATHRILL_JIT_DIVS) {
			return (uint64)(sa / sc) & mask;
		}
		return (uint64)(sa % sc) & mask;
	}
	if (op == ATHRILL_JIT_DIVU) {
		return a / c;
	}
	return a % c;
}

/*
 * What a RISC-V target emits for div/rem: the two special cases first,
 * then the host division (which can no longer trap).
 */
static void emit_riscv_div(AthrillJitBuilder *b, AthrillJitAluOp op, int width,
			   AthrillJitOperand dst, AthrillJitOperand a, AthrillJitOperand c)
{
	AthrillJitLabel *by_zero = athrill_jit_label_new(b);
	AthrillJitLabel *overflow = athrill_jit_label_new(b);
	AthrillJitLabel *end = athrill_jit_label_new(b);
	sint64 min = (width == 4) ? (sint64)(sint32)0x80000000U : (sint64)0x8000000000000000ULL;
	int is_signed = (op == ATHRILL_JIT_DIVS) || (op == ATHRILL_JIT_REMS);
	int is_div = (op == ATHRILL_JIT_DIVU) || (op == ATHRILL_JIT_DIVS);

	athrill_jit_jump_if(b, ATHRILL_JIT_EQ, c, athrill_jit_imm(0), by_zero);
	if (is_signed) {
		AthrillJitLabel *normal = athrill_jit_label_new(b);

		athrill_jit_jump_if(b, ATHRILL_JIT_NE, c, athrill_jit_imm(-1), normal);
		athrill_jit_jump_if(b, ATHRILL_JIT_EQ, a, athrill_jit_imm(min), overflow);
		athrill_jit_label_place(b, normal);
	}
	athrill_jit_alu(b, op, dst, a, c);
	athrill_jit_jump(b, end);

	athrill_jit_label_place(b, by_zero);
	if (is_div) {
		athrill_jit_mov(b, dst, athrill_jit_imm(-1));
	} else {
		athrill_jit_mov(b, dst, a);
	}
	athrill_jit_jump(b, end);

	athrill_jit_label_place(b, overflow);
	if (is_div) {
		athrill_jit_mov(b, dst, athrill_jit_imm(min));
	} else {
		athrill_jit_mov(b, dst, athrill_jit_imm(0));
	}
	athrill_jit_label_place(b, end);
}

static void test_division(void)
{
	static const AthrillJitAluOp ops[] = {
		ATHRILL_JIT_DIVU, ATHRILL_JIT_DIVS, ATHRILL_JIT_REMU, ATHRILL_JIT_REMS,
	};
	static const char *names[] = { "DIVU", "DIVS", "REMU", "REMS" };
	unsigned k;
	int width;
	int i;
	int j;
	AthrillJitBuilder *b;
	AthrillJitCode *code;
	DivCore core;

	for (k = 0U; k < 4U; k++) {
		for (width = 4; width <= 8; width += 4) {
			b = athrill_jit_builder_create();
			if (width == 4) {
				emit_riscv_div(b, ops[k], width, athrill_jit_core(offsetof(DivCore, q32), 4),
					       athrill_jit_core(offsetof(DivCore, a32), 4), athrill_jit_core(offsetof(DivCore, c32), 4));
			} else {
				emit_riscv_div(b, ops[k], width, athrill_jit_core(offsetof(DivCore, q), 8),
					       athrill_jit_core(offsetof(DivCore, a), 8), athrill_jit_core(offsetof(DivCore, c), 8));
			}
			code = athrill_jit_builder_finish(b);
			CHECK(code != NULL, "div %s/%d: no code (%s)", names[k], width, athrill_jit_last_error());
			if (code == NULL) {
				continue;
			}
			for (i = 0; i < (int)BOUNDARY_NUM + 30; i++) {
				for (j = 0; j < (int)BOUNDARY_NUM + 30; j++) {
					uint64 a = sample(i);
					uint64 c = sample(j);
					uint64 got;
					uint64 want = riscv_div(ops[k], a, c, width);

					core.a = a;
					core.c = c;
					core.a32 = (uint32)a;
					core.c32 = (uint32)c;
					(void)athrill_jit_code_run(code, &core, NULL);
					got = (width == 4) ? core.q32 : core.q;
					CHECK(got == want, "div %s/%d a=%016llx c=%016llx got %016llx want %016llx",
					      names[k], width, (unsigned long long)a, (unsigned long long)c,
					      (unsigned long long)got, (unsigned long long)want);
				}
			}
			athrill_jit_code_free(code);
		}
	}
}

/* ------------------------------------------------------------------ */
/* 5./6. a toy target: interpreter vs JIT                              */

enum {
	TOY_ADDI,	/* x[rd] = x[rs] + imm            (native in the JIT) */
	TOY_ADD,	/* x[rd] = x[rs] + x[rt]          (native) */
	TOY_SUB,	/* x[rd] = x[rs] - x[rt]          (native) */
	TOY_XORSHL,	/* x[rd] = (x[rs] ^ x[rt]) << 1   (call-threaded) */
	TOY_LOAD,	/* x[rd] = mem[x[rs]]; traps outside mem (call-threaded) */
	TOY_BNE,	/* if (x[rs] != x[rt]) pc = imm   (native, ends the block) */
	TOY_HALT,	/* halted = 1                      (call-threaded, ends the block) */
};

typedef struct {
	int op;
	int rd;
	int rs;
	int rt;
	sint32 imm;
} ToyInsn;

#define TOY_MEM_WORDS 16U
#define TOY_BLOCK_MAX 16U

typedef struct {
	uint32 x[8];
	uint32 pc;	/* byte address, 4 per instruction */
	uint32 halted;
	uint32 trap;	/* the number of traps taken */
	uint32 trap_pc;	/* the pc of the last trap */
	uint64 clock;
	uint32 mem[TOY_MEM_WORDS];
} ToyCpu;

static const ToyInsn *toy_prog;
static uint32 toy_prog_len;

/* The interpreter's execute functions; also called from JIT blocks. */
static int toy_exec(void *core_v, void *ctx, const void *arg)
{
	ToyCpu *cpu = (ToyCpu *)core_v;
	const ToyInsn *in = (const ToyInsn *)arg;
	uint32 addr;

	(void)ctx;
	switch (in->op) {
	case TOY_ADDI:
		cpu->x[in->rd] = cpu->x[in->rs] + (uint32)in->imm;
		cpu->pc += 4U;
		return 0;
	case TOY_ADD:
		cpu->x[in->rd] = cpu->x[in->rs] + cpu->x[in->rt];
		cpu->pc += 4U;
		return 0;
	case TOY_SUB:
		cpu->x[in->rd] = cpu->x[in->rs] - cpu->x[in->rt];
		cpu->pc += 4U;
		return 0;
	case TOY_XORSHL:
		cpu->x[in->rd] = (cpu->x[in->rs] ^ cpu->x[in->rt]) << 1;
		cpu->pc += 4U;
		return 0;
	case TOY_LOAD:
		addr = cpu->x[in->rs];
		if (addr >= TOY_MEM_WORDS) {
			/* the guest trap: count it, skip the instruction */
			cpu->trap++;
			cpu->trap_pc = cpu->pc;
			cpu->pc += 4U;
			return 1;
		}
		cpu->x[in->rd] = cpu->mem[addr];
		cpu->pc += 4U;
		return 0;
	case TOY_BNE:
		if (cpu->x[in->rs] != cpu->x[in->rt]) {
			cpu->pc = (uint32)in->imm;
		} else {
			cpu->pc += 4U;
		}
		return 0;
	case TOY_HALT:
		cpu->halted = 1U;
		return 0;
	}
	return 1;
}

/* One instruction: clock first, then the instruction (the target's rule). */
static void toy_step(ToyCpu *cpu)
{
	const ToyInsn *in = &toy_prog[cpu->pc / 4U];

	cpu->clock++;
	(void)toy_exec(cpu, NULL, in);
}

static uint64 toy_run_interp(ToyCpu *cpu, uint64 budget)
{
	uint64 n = 0;

	while ((n < budget) && (cpu->halted == 0U)) {
		toy_step(cpu);
		n++;
	}
	return n;
}

static int toy_ends_block(int op)
{
	return (op == TOY_BNE) || (op == TOY_HALT);
}

#define CPU_FIELD(f) athrill_jit_core(offsetof(ToyCpu, f), (uint8)sizeof(((ToyCpu *)0)->f))
#define CPU_X(n) athrill_jit_core((uint32)(offsetof(ToyCpu, x) + 4U * (uint32)(n)), 4)

static uint32 toy_native_count;
static uint32 toy_call_count;

/*
 * The target's translator. Rules it keeps, as its interpreter does:
 *   - clock and pc are up to date before any call and at every exit
 *     (precise state); natives between them only count;
 *   - a call-threaded instruction whose result is not 0 (a trap), or that
 *     leaves the pc off the next instruction, ends the block.
 */
static AthrillJitCode *toy_translate(uint32 pc)
{
	AthrillJitBuilder *b = athrill_jit_builder_create();
	uint32 n = 0;
	uint32 pending = 0;	/* instructions whose clock is not yet in cpu->clock */
	const ToyInsn *in;
	AthrillJitLabel *taken;

	while (((pc / 4U) < toy_prog_len) && (n < TOY_BLOCK_MAX)) {
		in = &toy_prog[pc / 4U];
		n++;
		athrill_jit_count(b, 1U);
		pending++;
		switch (in->op) {
		case TOY_ADDI:
			athrill_jit_alu(b, ATHRILL_JIT_ADD, CPU_X(in->rd), CPU_X(in->rs), athrill_jit_imm(in->imm));
			toy_native_count++;
			break;
		case TOY_ADD:
			athrill_jit_alu(b, ATHRILL_JIT_ADD, CPU_X(in->rd), CPU_X(in->rs), CPU_X(in->rt));
			toy_native_count++;
			break;
		case TOY_SUB:
			athrill_jit_alu(b, ATHRILL_JIT_SUB, CPU_X(in->rd), CPU_X(in->rs), CPU_X(in->rt));
			toy_native_count++;
			break;
		case TOY_BNE:
			athrill_jit_alu(b, ATHRILL_JIT_ADD, CPU_FIELD(clock), CPU_FIELD(clock), athrill_jit_imm(pending));
			pending = 0;
			taken = athrill_jit_label_new(b);
			athrill_jit_jump_if(b, ATHRILL_JIT_NE, CPU_X(in->rs), CPU_X(in->rt), taken);
			athrill_jit_mov(b, CPU_FIELD(pc), athrill_jit_imm(pc + 4U));
			athrill_jit_exit(b);
			athrill_jit_label_place(b, taken);
			athrill_jit_mov(b, CPU_FIELD(pc), athrill_jit_imm(in->imm));
			athrill_jit_exit(b);
			toy_native_count++;
			break;
		default:
			/* call-threaded: bring the state up to date, call, check */
			athrill_jit_alu(b, ATHRILL_JIT_ADD, CPU_FIELD(clock), CPU_FIELD(clock), athrill_jit_imm(pending));
			pending = 0;
			athrill_jit_mov(b, CPU_FIELD(pc), athrill_jit_imm(pc));
			athrill_jit_call(b, toy_exec, in);
			if (!toy_ends_block(in->op)) {
				athrill_jit_exit_if(b, ATHRILL_JIT_NE, athrill_jit_result(), athrill_jit_imm(0));
				athrill_jit_exit_if(b, ATHRILL_JIT_NE, CPU_FIELD(pc), athrill_jit_imm(pc + 4U));
			}
			toy_call_count++;
			break;
		}
		if (toy_ends_block(in->op)) {
			break;
		}
		pc += 4U;
	}
	/* the block ended on its length: flush clock, set the next pc */
	if (pending != 0U) {
		athrill_jit_alu(b, ATHRILL_JIT_ADD, CPU_FIELD(clock), CPU_FIELD(clock), athrill_jit_imm(pending));
		athrill_jit_mov(b, CPU_FIELD(pc), athrill_jit_imm(pc + 4U));
	}
	return athrill_jit_builder_finish(b);
}

static uint32 toy_count_block(uint32 pc)
{
	uint32 n = 0;

	while (((pc / 4U) < toy_prog_len) && (n < TOY_BLOCK_MAX)) {
		n++;
		if (toy_ends_block(toy_prog[pc / 4U].op)) {
			break;
		}
		pc += 4U;
	}
	return n;
}

/* The dispatch loop a target would have: a block only if it fits the budget. */
static uint64 toy_run_jit(ToyCpu *cpu, uint64 budget, AthrillJitCache *cache, uint64 generation)
{
	uint64 n = 0;
	const AthrillJitCode *code;
	AthrillJitCode *fresh;
	uint32 length;

	while ((n < budget) && (cpu->halted == 0U)) {
		length = toy_count_block(cpu->pc);
		if (length > budget - n) {
			toy_step(cpu);	/* the rest of the budget, one at a time */
			n++;
			continue;
		}
		code = athrill_jit_cache_lookup(cache, cpu->pc, 0U, generation);
		if (code == NULL) {
			fresh = toy_translate(cpu->pc);
			if (fresh == NULL) {
				toy_step(cpu);
				n++;
				continue;
			}
			athrill_jit_cache_insert(cache, cpu->pc, 0U, generation, fresh);
			code = fresh;
		}
		n += athrill_jit_code_run(code, cpu, NULL);
	}
	return n;
}

/* sum = 1 + 2 + ... + x1, with a call-threaded instruction in the loop */
static const ToyInsn toy_sum_prog[] = {
	/* 0x00 */ { TOY_ADDI, 2, 0, 0, 0 },	/* x2 = 0 (counter) */
	/* 0x04 */ { TOY_ADDI, 3, 0, 0, 0 },	/* x3 = 0 (sum) */
	/* 0x08 */ { TOY_ADDI, 2, 2, 0, 1 },	/* loop: x2 += 1 */
	/* 0x0c */ { TOY_ADD, 3, 3, 2, 0 },	/* x3 += x2 */
	/* 0x10 */ { TOY_XORSHL, 4, 3, 2, 0 },	/* x4 = (x3 ^ x2) << 1 (call) */
	/* 0x14 */ { TOY_SUB, 5, 1, 2, 0 },	/* x5 = x1 - x2 */
	/* 0x18 */ { TOY_BNE, 0, 2, 1, 0x08 },	/* if (x2 != x1) goto loop */
	/* 0x1c */ { TOY_HALT, 0, 0, 0, 0 },
};

/* loads through x6 (index), some out of range: traps in the middle of blocks */
static const ToyInsn toy_trap_prog[] = {
	/* 0x00 */ { TOY_ADDI, 6, 0, 0, 0 },	/* x6 = 0 (index) */
	/* 0x04 */ { TOY_ADDI, 7, 0, 0, 40 },	/* x7 = 40 (end) */
	/* 0x08 */ { TOY_ADDI, 6, 6, 0, 3 },	/* loop: x6 += 3 */
	/* 0x0c */ { TOY_LOAD, 5, 6, 0, 0 },	/* x5 = mem[x6] (traps for x6 >= 16) */
	/* 0x10 */ { TOY_ADD, 3, 3, 5, 0 },	/* x3 += x5 */
	/* 0x14 */ { TOY_ADDI, 4, 4, 0, 1 },	/* x4 += 1 (after the trap point) */
	/* 0x18 */ { TOY_BNE, 0, 6, 7, 0x08 },	/* x6 goes 3, 6, ..., 39, 42: never 40 */
	/* 0x1c */ { TOY_HALT, 0, 0, 0, 0 },
};

static void toy_reset(ToyCpu *cpu, uint32 x1)
{
	uint32 i;

	memset(cpu, 0, sizeof(*cpu));
	cpu->x[1] = x1;
	for (i = 0; i < TOY_MEM_WORDS; i++) {
		cpu->mem[i] = 0x1000U + i * 7U;
	}
}

static void toy_compare(const char *what, const ToyCpu *a, const ToyCpu *b, uint64 na, uint64 nb)
{
	CHECK(na == nb, "%s: executed %llu (interp) vs %llu (jit)", what, (unsigned long long)na, (unsigned long long)nb);
	CHECK(memcmp(a, b, sizeof(*a)) == 0,
	      "%s: state differs: pc %x/%x clock %llu/%llu x2 %u/%u x3 %u/%u x4 %u/%u trap %u/%u halted %u/%u",
	      what, a->pc, b->pc, (unsigned long long)a->clock, (unsigned long long)b->clock,
	      a->x[2], b->x[2], a->x[3], b->x[3], a->x[4], b->x[4], a->trap, b->trap, a->halted, b->halted);
}

static void toy_equivalence(const char *name, const ToyInsn *prog, uint32 len, uint32 x1)
{
	/* budgets that end inside blocks, at block ends, and after the end */
	static const uint64 budgets[] = { 1, 2, 3, 5, 7, 8, 13, 100, 1001, 4096, 1000000 };
	unsigned k;
	ToyCpu a;
	ToyCpu b;
	uint64 na;
	uint64 nb;
	char what[96];
	AthrillJitCache *cache = athrill_jit_cache_create(64U);

	toy_prog = prog;
	toy_prog_len = len;
	for (k = 0U; k < sizeof(budgets) / sizeof(budgets[0]); k++) {
		/* one budget for the whole run */
		toy_reset(&a, x1);
		toy_reset(&b, x1);
		na = toy_run_interp(&a, budgets[k]);
		nb = toy_run_jit(&b, budgets[k], cache, 1U);
		(void)snprintf(what, sizeof(what), "%s budget %llu", name, (unsigned long long)budgets[k]);
		toy_compare(what, &a, &b, na, nb);

		/* the same total in slices of that budget (as device events cut it) */
		toy_reset(&a, x1);
		toy_reset(&b, x1);
		na = 0;
		nb = 0;
		while ((a.halted == 0U) && (na < 3000000ULL)) {
			na += toy_run_interp(&a, budgets[k]);
			nb += toy_run_jit(&b, budgets[k], cache, 1U);
		}
		(void)snprintf(what, sizeof(what), "%s slices of %llu", name, (unsigned long long)budgets[k]);
		toy_compare(what, &a, &b, na, nb);
	}
	athrill_jit_cache_destroy(cache);
}

static void test_toy_target(void)
{
	ToyCpu a;
	ToyCpu b;
	uint64 na;
	uint64 nb;
	AthrillJitCache *cache;

	toy_native_count = 0;
	toy_call_count = 0;
	toy_equivalence("sum", toy_sum_prog, sizeof(toy_sum_prog) / sizeof(toy_sum_prog[0]), 1000U);
	toy_equivalence("sum(1)", toy_sum_prog, sizeof(toy_sum_prog) / sizeof(toy_sum_prog[0]), 1U);
	CHECK((toy_native_count > 0U) && (toy_call_count > 0U), "toy: both native and call-threaded instructions were translated");

	/* the sum itself, against arithmetic */
	toy_prog = toy_sum_prog;
	toy_prog_len = sizeof(toy_sum_prog) / sizeof(toy_sum_prog[0]);
	cache = athrill_jit_cache_create(64U);
	toy_reset(&b, 100000U);
	nb = toy_run_jit(&b, 10000000ULL, cache, 1U);
	CHECK(b.x[3] == (uint32)(100000ULL * 100001ULL / 2ULL), "toy sum: %u", b.x[3]);
	CHECK(nb == 2ULL + 5ULL * 100000ULL + 1ULL, "toy sum: %llu instructions", (unsigned long long)nb);
	CHECK(b.clock == nb, "toy sum: clock %llu = instructions", (unsigned long long)b.clock);
	athrill_jit_cache_destroy(cache);

	/* 6. traps in the middle of blocks */
	toy_equivalence("trap", toy_trap_prog, sizeof(toy_trap_prog) / sizeof(toy_trap_prog[0]), 0U);
	toy_prog = toy_trap_prog;
	toy_prog_len = sizeof(toy_trap_prog) / sizeof(toy_trap_prog[0]);
	cache = athrill_jit_cache_create(64U);
	toy_reset(&a, 0U);
	toy_reset(&b, 0U);
	na = toy_run_interp(&a, 25U);	/* x6 = 3, 6, 9, 12, 15, 18: the 6th load traps */
	nb = toy_run_jit(&b, 25U, cache, 1U);
	toy_compare("trap first", &a, &b, na, nb);
	CHECK(b.trap == 0U, "toy trap: no trap within 25 instructions (%u)", b.trap);
	nb += toy_run_jit(&b, 8U, cache, 1U);
	CHECK(b.trap == 1U, "toy trap: one trap (%u)", b.trap);
	CHECK(b.trap_pc == 0x0cU, "toy trap: at the load 0x0c (%x)", b.trap_pc);
	athrill_jit_cache_destroy(cache);
}

/* ------------------------------------------------------------------ */
/* 7. cache                                                            */

static AthrillJitCode *tiny_block(sint64 value)
{
	AthrillJitBuilder *b = athrill_jit_builder_create();
	static uint64 sink;

	athrill_jit_mov(b, athrill_jit_abs(&sink, 8), athrill_jit_imm(value));
	return athrill_jit_builder_finish(b);
}

static void test_cache(void)
{
	AthrillJitCache *cache = athrill_jit_cache_create(20U);	/* rounded up to 32 */
	AthrillJitCacheStats st;
	AthrillJitCode *one = tiny_block(1);
	uint32 i;

	CHECK(athrill_jit_cache_lookup(cache, 0x100U, 0U, 1U) == NULL, "cache: empty");
	athrill_jit_cache_insert(cache, 0x100U, 0U, 1U, one);
	CHECK(athrill_jit_cache_lookup(cache, 0x100U, 0U, 1U) == one, "cache: hit");
	CHECK(athrill_jit_cache_lookup(cache, 0x100U, 1U, 1U) == NULL, "cache: another key misses");
	CHECK(athrill_jit_cache_lookup(cache, 0x104U, 0U, 1U) == NULL, "cache: another pc misses");
	CHECK(athrill_jit_cache_lookup(cache, 0x100U, 0U, 2U) == NULL, "cache: a new generation misses");
	athrill_jit_cache_get_stats(cache, &st);
	CHECK(st.stale == 1U, "cache: one stale (%llu)", (unsigned long long)st.stale);
	CHECK(st.blocks == 0U, "cache: the stale block was freed (%u)", st.blocks);
	CHECK(athrill_jit_cache_lookup(cache, 0x100U, 0U, 1U) == NULL, "cache: a freed block stays gone");

	/* replace in place */
	athrill_jit_cache_insert(cache, 0x100U, 0U, 2U, tiny_block(2));
	athrill_jit_cache_insert(cache, 0x100U, 0U, 3U, tiny_block(3));
	athrill_jit_cache_get_stats(cache, &st);
	CHECK(st.blocks == 1U, "cache: a re-insert replaces (%u)", st.blocks);

	/* fill beyond capacity: one flush, then it keeps working */
	for (i = 0U; i < 40U; i++) {
		athrill_jit_cache_insert(cache, 0x1000U + 4U * i, 0U, 1U, tiny_block((sint64)i));
	}
	athrill_jit_cache_get_stats(cache, &st);
	CHECK(st.flushes == 1U, "cache: one flush when full (%llu)", (unsigned long long)st.flushes);
	CHECK(st.blocks == 40U - 31U, "cache: blocks after the flush (%u)", st.blocks);
	CHECK(athrill_jit_cache_lookup(cache, 0x1000U + 4U * 39U, 0U, 1U) != NULL, "cache: newest block present");
	CHECK(athrill_jit_cache_lookup(cache, 0x1000U, 0U, 1U) == NULL, "cache: flushed block gone");
	CHECK(st.code_bytes > 0U, "cache: code bytes counted");

	athrill_jit_cache_flush(cache);
	athrill_jit_cache_get_stats(cache, &st);
	CHECK((st.blocks == 0U) && (st.code_bytes == 0U), "cache: flush empties (%u, %llu)", st.blocks, (unsigned long long)st.code_bytes);
	athrill_jit_cache_destroy(cache);
}

/* ------------------------------------------------------------------ */
/* 8. invalid descriptions                                             */

static void test_invalid(void)
{
	AthrillJitBuilder *b;
	AthrillJitLabel *never;
	uint64 v = 0;

	b = athrill_jit_builder_create();
	athrill_jit_alu(b, ATHRILL_JIT_DIVU, athrill_jit_abs(&v, 8), athrill_jit_abs(&v, 8), athrill_jit_imm(0));
	CHECK(athrill_jit_builder_finish(b) == NULL, "invalid: division by immediate 0 refused");
	CHECK(strstr(athrill_jit_last_error(), "division") != NULL, "invalid: message (%s)", athrill_jit_last_error());

	b = athrill_jit_builder_create();
	athrill_jit_alu(b, ATHRILL_JIT_DIVS, athrill_jit_abs(&v, 8), athrill_jit_abs(&v, 8), athrill_jit_imm(-1));
	CHECK(athrill_jit_builder_finish(b) == NULL, "invalid: signed division by immediate -1 refused");

	b = athrill_jit_builder_create();
	never = athrill_jit_label_new(b);
	athrill_jit_jump(b, never);
	CHECK(athrill_jit_builder_finish(b) == NULL, "invalid: label never placed refused");

	b = athrill_jit_builder_create();
	athrill_jit_mov(b, athrill_jit_imm(1), athrill_jit_imm(2));
	CHECK(athrill_jit_builder_finish(b) == NULL, "invalid: immediate destination refused");

	b = athrill_jit_builder_create();
	athrill_jit_mov(b, athrill_jit_abs(&v, 3), athrill_jit_imm(2));
	CHECK(athrill_jit_builder_finish(b) == NULL, "invalid: width 3 refused");
}

/*
 * Links under change: random blocks with three linkable exits each, against a
 * table of what is linked to what. Links are made, moved and taken away
 * between runs and from a C call inside a running block; blocks are freed and
 * made again. Every step must go where the table says.
 */
#define NET_BLOCKS	24U
#define NET_EXITS	3U
#define NET_STEPS	64U

struct NetTag;
typedef struct {
	struct NetTag *net;
	uint32 id;
	AthrillJitCode *code;
	AthrillJitChainSlot *slot[NET_EXITS];
	sint32 to[NET_EXITS];	/* the block it is linked to; -1: none */
	std_bool to_near[NET_EXITS];
} NetBlock;

typedef struct NetTag {
	uint64 choice;		/* the exit the block takes; NET_EXITS: its plain end */
	uint64 slot;		/* slot_out */
	uint64 entries;		/* counted by the chain entry, not by the near one */
	/* not seen by the code */
	AthrillJitState *state;
	NetBlock block[NET_BLOCKS];
	uint64 rng;
	std_bool probing;
	sint32 expected;	/* the block that must run next; -1: none, the run ends */
	uint64 expected_entries;
	uint32 last;
	uint32 steps;
	uint32 links;
	uint32 wrong;
	uint64 total_steps;
	uint64 direct;
	uint64 through_slot;
} Net;

static uint32 net_rnd(Net *net, uint32 n)
{
	net->rng ^= net->rng << 13;
	net->rng ^= net->rng >> 7;
	net->rng ^= net->rng << 17;
	return (uint32)((net->rng >> 20) % n);
}

static void net_unlink_all(Net *net)
{
	uint32 i, k;

	athrill_jit_state_unlink_all(net->state);
	for (i = 0U; i < NET_BLOCKS; i++) {
		for (k = 0U; k < NET_EXITS; k++) {
			net->block[i].to[k] = -1;
		}
	}
	net->links = 0U;
}

static void net_link(Net *net, uint32 from, uint32 k, uint32 to, std_bool use_near)
{
	NetBlock *f = &net->block[from];

	if (use_near) {
		athrill_jit_chain_link_near(f->slot[k], net->block[to].code);
	} else {
		athrill_jit_chain_link(f->slot[k], net->block[to].code);
	}
	net->links += (f->to[k] < 0) ? 1U : 0U;
	f->to[k] = (sint32)to;
	f->to_near[k] = use_near;
	if (athrill_jit_chain_is_direct(f->slot[k])) {
		net->direct++;
	} else {
		net->through_slot++;
	}
}

/* a block has started: is it the one? Then say which exit it takes, and where that must go. */
static int net_step(void *core_v, void *ctx, const void *arg)
{
	const NetBlock *me = (const NetBlock *)arg;
	Net *net = me->net;
	uint32 r;

	if (net->probing) {
		return 0;
	}
	if ((net->expected != (sint32)me->id) || (net->entries != net->expected_entries)) {
		net->wrong++;
		net->choice = NET_EXITS;
		net->expected = -1;
		return 0;
	}
	r = net_rnd(net, 512U);
	if (r == 0U) {
		net_unlink_all(net);
	} else if (r < 80U) {
		/* often this block's own exit: the code that is running */
		net_link(net, (r < 50U) ? me->id : net_rnd(net, NET_BLOCKS), net_rnd(net, NET_EXITS),
			 net_rnd(net, NET_BLOCKS), net_rnd(net, 2U) != 0U);
	}
	net->steps++;
	net->total_steps++;
	net->last = me->id;
	net->choice = (net->steps >= NET_STEPS) ? NET_EXITS : net_rnd(net, NET_EXITS);
	net->expected = (net->choice < NET_EXITS) ? me->to[net->choice] : -1;
	if ((net->expected >= 0) && !me->to_near[net->choice]) {
		net->expected_entries++;
	}
	return 0;
}

static void net_make(Net *net, uint32 id)
{
	NetBlock *me = &net->block[id];
	AthrillJitBuilder *b = athrill_jit_builder_create_in(net->state);
	AthrillJitOperand entries = athrill_jit_core(offsetof(Net, entries), 8);
	uint32 i, k, filler = net_rnd(net, 400U);

	athrill_jit_alu(b, ATHRILL_JIT_ADD, entries, entries, athrill_jit_imm(1));
	athrill_jit_near_entry(b);
	athrill_jit_count(b, 1U);
	athrill_jit_call(b, net_step, me);
	for (k = 0U; k < NET_EXITS; k++) {
		AthrillJitLabel *other = athrill_jit_label_new(b);

		athrill_jit_jump_if(b, ATHRILL_JIT_NE, athrill_jit_core(offsetof(Net, choice), 8), athrill_jit_imm(k), other);
		athrill_jit_chain_exit(b, athrill_jit_core(offsetof(Net, slot), 8), id * NET_EXITS + k);
		athrill_jit_label_place(b, other);
	}
	athrill_jit_exit(b);
	for (i = 0U; i < filler; i++) {	/* never run: puts the blocks at different distances */
		athrill_jit_count(b, 1U);
	}
	me->net = net;
	me->id = id;
	me->code = athrill_jit_builder_finish(b);
	net->probing = TRUE;
	for (k = 0U; (me->code != NULL) && (k < NET_EXITS); k++) {
		me->to[k] = -1;
		net->choice = k;
		net->slot = 0U;
		(void)athrill_jit_code_run(me->code, net, NULL);
		me->slot[k] = (AthrillJitChainSlot *)(uintptr_t)net->slot;
		if ((me->slot[k] == NULL) || (athrill_jit_chain_tag(me->slot[k]) != id * NET_EXITS + k) ||
		    athrill_jit_chain_is_direct(me->slot[k])) {
			net->wrong++;
		}
	}
	net->probing = FALSE;
}

/* TRUE: no code could be made */
static std_bool net_run(Net *net, uint64 seed, uint32 rounds)
{
	uint32 i, round;

	memset(net, 0, sizeof(*net));
	net->rng = seed;
	net->state = athrill_jit_state_create();
	if (net->state == NULL) {
		return TRUE;
	}
	for (i = 0U; i < NET_BLOCKS; i++) {
		net_make(net, i);
		if (net->block[i].code == NULL) {
			return TRUE;
		}
	}
	for (round = 0U; (round < rounds) && (net->wrong == 0U); round++) {
		uint64 done;
		uint32 first = net_rnd(net, NET_BLOCKS);

		for (i = net_rnd(net, 24U); i > 0U; i--) {
			net_link(net, net_rnd(net, NET_BLOCKS), net_rnd(net, NET_EXITS), net_rnd(net, NET_BLOCKS), net_rnd(net, 2U) != 0U);
		}
		if (net_rnd(net, 64U) == 0U) {	/* a block goes: no link is left */
			uint32 gone = net_rnd(net, NET_BLOCKS);

			athrill_jit_code_free(net->block[gone].code);
			net->block[gone].code = NULL;
			net_unlink_all(net);
			net_make(net, gone);
			if (net->block[gone].code == NULL) {
				return TRUE;
			}
		}
		net->expected = (sint32)first;
		net->expected_entries = net->entries + 1U;
		net->steps = 0U;
		net->slot = 0U;
		done = athrill_jit_code_run(net->block[first].code, net, NULL);
		if ((net->expected != -1) || (done != net->steps) || (net->links != athrill_jit_state_links(net->state)) ||
		    (net->slot != ((net->choice < NET_EXITS) ? (uint64)(uintptr_t)net->block[net->last].slot[net->choice] : 0U))) {
			net->wrong++;
		}
	}
	for (i = 0U; i < NET_BLOCKS; i++) {
		athrill_jit_code_free(net->block[i].code);
	}
	athrill_jit_state_destroy(net->state);
	return FALSE;
}

#define NET_ROUNDS 20000U
static Net nets[4];

static void net_check(const Net *net, std_bool failed, const char *what)
{
	CHECK(!failed && (net->wrong == 0U) && (net->total_steps > 10U * NET_ROUNDS),
	      "links under change, %s: %u wrong, %llu steps", what, net->wrong, (unsigned long long)net->total_steps);
#if EXPECT_DIRECT_LINKS
	CHECK(net->direct > NET_ROUNDS, "links under change, %s: only %llu direct", what, (unsigned long long)net->direct);
#ifdef ATHRILL_JIT_DIRECT_REACH
	CHECK(net->through_slot > NET_ROUNDS, "links under change, %s: only %llu too far", what, (unsigned long long)net->through_slot);
#else
	CHECK(net->through_slot == 0U, "links under change, %s: %llu too far", what, (unsigned long long)net->through_slot);
#endif
#else
	CHECK(net->direct == 0U, "links under change, %s: %llu direct", what, (unsigned long long)net->direct);
#endif
}

#ifndef _WIN32
static void *net_thread(void *arg)
{
	Net *net = (Net *)arg;

	return net_run(net, 0x9E3779B97F4A7C15ULL * (uint64)(net - nets + 1), NET_ROUNDS) ? arg : NULL;
}
#endif

static void test_links_under_change(void)
{
	net_check(&nets[0], net_run(&nets[0], 0x2545F4914F6CDD1DULL, NET_ROUNDS), "alone");
#ifndef _WIN32
	/* four machines in their own threads: code pages change for one thread at a time */
	pthread_t thread[4];
	void *failed;
	int i;

	for (i = 0; i < 4; i++) {
		CHECK(pthread_create(&thread[i], NULL, net_thread, &nets[i]) == 0, "links under change: no thread");
	}
	for (i = 0; i < 4; i++) {
		(void)pthread_join(thread[i], &failed);
		net_check(&nets[i], failed != NULL, "in threads");
	}
#endif
}

int main(void)
{
#ifndef _WIN32
	/* a broken JIT can loop forever: end the test instead of hanging */
	(void)alarm(60U);
#endif
	printf("athrill_jit unit tests\n");
	test_alu();
	printf("  alu: %d checks so far\n", checks);
	test_mov();
	test_host_memory();
	test_memory_barrier();
	test_temps();
	test_chain();
	test_chain_indirect();
	test_domains();
	test_look_up();
	test_chain_near();
	test_links_under_change();
	printf("  links under change: %llu direct, %llu through the slot\n",
	       (unsigned long long)nets[0].direct, (unsigned long long)nets[0].through_slot);
	test_conditions();
	test_set_if();
	test_exit_if();
	test_call();
	test_call_value();
	printf("  conditions, exit_if: %d checks so far\n", checks);
	test_division();
	printf("  division: %d checks so far\n", checks);
	test_toy_target();
	printf("  toy target: %d checks so far\n", checks);
	test_cache();
	test_invalid();
	printf("%s: %d checks, %d failures\n", failures == 0 ? "PASS" : "FAIL", checks, failures);
	return failures == 0 ? 0 : 1;
}
