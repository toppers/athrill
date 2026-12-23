/*
 * The core scheduler with cores that only have a list of what each of their
 * instructions is. The devices see the accesses in the order of the clocks,
 * whatever the rounds are: as with one instruction of each core at a clock.
 */
#include "athrill_core_scheduler.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CORES_MAX 5U
#define LENGTH 400U
#define ACCESSES_MAX (CORES_MAX * LENGTH)
#define PROGRAMS 20000U

typedef enum {
	Insn_PLAIN = 0,
	Insn_READ,	/* in the order of the clocks, without an effect on devices */
	Insn_DEVICE,
	Insn_WAIT,
	Insn_HALT,	/* until the device's next interrupt for the core */
	Insn_WAKE,	/* an access to a device that wakes the next core */
	Insn_FAIL,
} InsnType;

typedef struct {
	InsnType program[LENGTH];
	uint32 pc;
	std_bool halted;
	std_bool woken;
	uint64 last_clock;	/* of its last instruction */
} Core;

typedef struct {
	uint64 clock;
	uint32 core;
	uint32 pc;
} Access;

static Core cores[CORES_MAX];
static uint32 core_num;
static uint64 round_end;
static Access accesses[ACCESSES_MAX];
static uint32 access_num;
static uint32 runs;		/* calls of run() */
static uint32 failures;
static uint32 checks;
static uint32 random_state = 1U;

#define CHECK(condition) check((condition), #condition, __LINE__)

static void check(std_bool condition, const char *text, int line)
{
	checks++;
	if (!condition) {
		if (failures < 10U) {
			printf("line %d: %s\n", line, text);
		}
		failures++;
	}
}

static uint32 random_below(uint32 limit)
{
	random_state = (random_state * 1103515245U) + 12345U;
	return (random_state >> 8U) % limit;
}

static void access_device(uint32 id, uint64 clock)
{
	CHECK((access_num == 0U) || (accesses[access_num - 1U].clock <= clock));
	accesses[access_num].clock = clock;
	accesses[access_num].core = id;
	accesses[access_num].pc = cores[id].pc;
	access_num++;
}

/* A target's cpu_supply_clocks_in_order() */
static Std_ReturnType run(CoreIdType id, uint64 max_clocks, uint64 order_limit, uint64 *clock, uint64 *executed,
	CpuBatchEndType *end)
{
	Core *core = &cores[id];
	uint64 n;

	runs++;
	CHECK(max_clocks > 0U);
	CHECK((*clock + 1U + max_clocks) <= round_end);
	CHECK(!core->halted || core->woken);
	core->halted = FALSE;
	core->woken = FALSE;
	*end = CpuBatchEnd_CLOCKS;
	for (n = 0U; n < max_clocks; n++) {
		InsnType insn = (core->pc < LENGTH) ? core->program[core->pc] : Insn_HALT;
		std_bool ordered = (insn == Insn_READ) || (insn == Insn_DEVICE) || (insn == Insn_WAKE);

		if (ordered && ((*clock + 1U) > order_limit)) {
			*end = CpuBatchEnd_ORDER;
			break;
		}
		(*clock)++;
		CHECK((core->pc == 0U) || (*clock > core->last_clock));
		core->last_clock = *clock;
		if (ordered) {
			access_device(id, *clock);
		}
		if (insn == Insn_WAKE) {
			cores[(id + 1U) % core_num].woken = TRUE;
		}
		if (core->pc < LENGTH) {
			core->pc++;
		}
		(*executed)++;
		if (insn == Insn_FAIL) {
			return STD_E_EXEC;
		}
		if (insn == Insn_HALT) {
			core->halted = TRUE;
			break;
		}
		if ((insn == Insn_DEVICE) || (insn == Insn_WAKE)) {
			*end = CpuBatchEnd_DEVICE;
			break;
		}
		if (insn == Insn_WAIT) {
			*end = CpuBatchEnd_WAIT;
			break;
		}
	}
	return STD_E_OK;
}

static std_bool is_halt(CoreIdType id)
{
	return cores[id].halted;
}

static std_bool is_woken(CoreIdType id)
{
	return cores[id].halted && cores[id].woken;
}

static const AthrillCoreSchedulerOps ops = { run, is_halt, is_woken };

static void reset(void)
{
	uint32 i;

	for (i = 0U; i < CORES_MAX; i++) {
		cores[i].pc = 0U;
		cores[i].halted = FALSE;
		cores[i].woken = FALSE;
		cores[i].last_clock = 0U;
	}
	access_num = 0U;
	runs = 0U;
}

static std_bool is_over(void)
{
	uint32 i;

	for (i = 0U; i < core_num; i++) {
		if ((cores[i].pc < LENGTH) || !cores[i].halted) {
			return FALSE;
		}
	}
	return TRUE;
}

/* Rounds as Athrill's loop makes them, until all cores have done their programs */
static uint64 run_all(uint32 budget_max)
{
	AthrillCoreScheduler scheduler;
	uint64 clock = 0U;
	uint64 before;
	uint32 rounds;
	std_bool halted;
	CoreIdType id;
	uint32 i;

	memset(&scheduler, 0, sizeof(scheduler));
	scheduler.core_num = core_num;
	reset();
	for (rounds = 0U; !is_over() && (rounds < 1000000U); rounds++) {
		uint64 budget = (budget_max == 1U) ? 1U : (1U + random_below(budget_max));

		round_end = clock + budget;
		before = clock;
		CHECK(athrill_core_scheduler_round(&scheduler, &ops, budget, &clock, &halted, &id) == STD_E_OK);
		if (halted) {
			CHECK(clock == before);
			for (i = 0U; i < core_num; i++) {	/* the device's interrupt */
				cores[i].woken = TRUE;
			}
		}
		else {
			CHECK((clock + 1U) >= before);	/* the same when a device ended the round before all had this clock */
			CHECK((clock + 1U) <= round_end);
		}
		clock++;
	}
	CHECK(is_over());
	return clock;
}

static void make_program(uint32 kinds)
{
	uint32 i;
	uint32 k;

	core_num = 1U + random_below(CORES_MAX);
	for (i = 0U; i < CORES_MAX; i++) {
		for (k = 0U; k < LENGTH; k++) {
			cores[i].program[k] = (random_below(8U) == 0U) ? (InsnType)random_below(kinds) : Insn_PLAIN;
		}
	}
}

/* Without halts and waits the order of the accesses is the one of rounds of one clock. */
static void test_order(void)
{
	static Access expected[ACCESSES_MAX];
	uint32 expected_num;
	uint32 i;

	for (i = 0U; i < (PROGRAMS / 20U); i++) {
		make_program(Insn_WAIT);
		(void)run_all(1U);
		expected_num = access_num;
		memcpy(expected, accesses, sizeof(expected));
		(void)run_all(2U + random_below(300U));
		CHECK(access_num == expected_num);
		CHECK(memcmp(expected, accesses, access_num * sizeof(accesses[0])) == 0);
	}
}

/* With everything: the checks on the way, and the same once more */
static void test_all_kinds(void)
{
	static Access expected[ACCESSES_MAX];
	uint32 expected_num;
	uint64 clock;
	uint32 budget;
	uint32 state;
	uint32 i;

	for (i = 0U; i < (PROGRAMS / 20U); i++) {
		make_program(Insn_FAIL);
		budget = 1U + random_below(300U);
		state = random_state;
		clock = run_all(budget);
		expected_num = access_num;
		memcpy(expected, accesses, sizeof(expected));
		random_state = state;
		CHECK(run_all(budget) == clock);
		CHECK(access_num == expected_num);
		CHECK(memcmp(expected, accesses, access_num * sizeof(accesses[0])) == 0);
	}
}

static void set_program(uint32 id, InsnType first, InsnType then)
{
	uint32 k;

	for (k = 0U; k < LENGTH; k++) {
		cores[id].program[k] = then;
	}
	cores[id].program[0] = first;
}

static AthrillCoreScheduler start(uint32 number)
{
	AthrillCoreScheduler scheduler;

	memset(&scheduler, 0, sizeof(scheduler));
	core_num = number;
	scheduler.core_num = number;
	reset();
	return scheduler;
}

/* A waiting core does not run again before the others have. */
static void test_wait(void)
{
	AthrillCoreScheduler scheduler = start(3U);
	uint64 clock = 0U;
	std_bool halted;
	CoreIdType id;

	set_program(0U, Insn_WAIT, Insn_WAIT);
	set_program(1U, Insn_WAIT, Insn_WAIT);
	set_program(2U, Insn_PLAIN, Insn_PLAIN);
	round_end = 100U;
	CHECK(athrill_core_scheduler_round(&scheduler, &ops, 100U, &clock, &halted, &id) == STD_E_OK);
	CHECK(clock == 99U);
	CHECK(cores[2].pc == 100U);
	CHECK(cores[0].pc <= 3U);
	CHECK(cores[1].pc <= 3U);
	scheduler = start(2U);		/* nobody else runs: nothing can change before the end */
	set_program(0U, Insn_WAIT, Insn_WAIT);
	set_program(1U, Insn_HALT, Insn_HALT);
	clock = 0U;
	CHECK(athrill_core_scheduler_round(&scheduler, &ops, 100U, &clock, &halted, &id) == STD_E_OK);
	CHECK(clock == 99U);
	CHECK(cores[0].pc <= 2U);
}

/* A core that was halted for long goes on at the clock of its interrupt. */
static void test_wake(void)
{
	AthrillCoreScheduler scheduler = start(2U);
	uint64 clock = 0U;
	std_bool halted;
	CoreIdType id;

	set_program(0U, Insn_HALT, Insn_PLAIN);
	set_program(1U, Insn_HALT, Insn_PLAIN);
	round_end = 50U;
	CHECK(athrill_core_scheduler_round(&scheduler, &ops, 50U, &clock, &halted, &id) == STD_E_OK);
	CHECK(!halted);
	CHECK(clock == 0U);
	clock = 1U;
	CHECK(athrill_core_scheduler_round(&scheduler, &ops, 50U, &clock, &halted, &id) == STD_E_OK);
	CHECK(halted);
	CHECK(clock == 1U);
	clock = 1000U;
	round_end = 1010U;
	cores[1].woken = TRUE;
	CHECK(athrill_core_scheduler_round(&scheduler, &ops, 10U, &clock, &halted, &id) == STD_E_OK);
	CHECK(cores[1].last_clock == 1009U);
	CHECK(cores[1].pc == 11U);
	CHECK(cores[0].pc == 1U);
}

/* After an access to a device the round is over. The core it woke goes on with the next clock. */
static void test_device(void)
{
	AthrillCoreScheduler scheduler = start(3U);
	uint64 clock = 0U;
	std_bool halted;
	CoreIdType id;

	set_program(0U, Insn_WAKE, Insn_PLAIN);
	set_program(1U, Insn_PLAIN, Insn_PLAIN);
	set_program(2U, Insn_PLAIN, Insn_PLAIN);
	cores[1].halted = TRUE;
	scheduler.sleeps[1] = TRUE;
	clock = 40U;
	scheduler.next[0] = 40U;
	scheduler.next[2] = 45U;
	round_end = 60U;
	CHECK(athrill_core_scheduler_round(&scheduler, &ops, 20U, &clock, &halted, &id) == STD_E_OK);
	CHECK(clock == 40U);
	CHECK(cores[0].pc == 1U);
	CHECK(cores[2].pc == 0U);
	CHECK(scheduler.next[1] == 41U);
}

/* A core that is woken gets its turn, though one that comes before it goes on. */
static void test_turn_after_wake(void)
{
	AthrillCoreScheduler scheduler = start(2U);
	uint64 clock = 0U;
	std_bool halted;
	CoreIdType id;
	uint32 i;

	set_program(0U, Insn_DEVICE, Insn_DEVICE);
	set_program(1U, Insn_HALT, Insn_PLAIN);
	for (i = 0U; i < 6U; i++) {
		round_end = clock + 10U;
		CHECK(athrill_core_scheduler_round(&scheduler, &ops, 10U, &clock, &halted, &id) == STD_E_OK);
		cores[1].woken = TRUE;
		clock++;
	}
	CHECK(cores[0].pc >= 2U);
	CHECK(cores[1].pc >= 2U);
}

/* Where no other core runs, one goes on through all that needs the order. */
static void test_alone(void)
{
	AthrillCoreScheduler scheduler = start(2U);
	uint64 clock = 0U;
	std_bool halted;
	CoreIdType id;

	set_program(0U, Insn_READ, Insn_READ);
	set_program(1U, Insn_HALT, Insn_HALT);
	cores[1].halted = TRUE;
	round_end = 100U;
	CHECK(athrill_core_scheduler_round(&scheduler, &ops, 100U, &clock, &halted, &id) == STD_E_OK);
	CHECK(cores[0].pc == 100U);
	CHECK(runs == 1U);
}

/* A core that has waited, but runs again, counts for the others that wait. */
static void test_wait_over(void)
{
	AthrillCoreScheduler scheduler = start(2U);
	uint64 clock = 0U;
	std_bool halted;
	CoreIdType id;
	uint32 k;

	set_program(0U, Insn_WAIT, Insn_PLAIN);
	set_program(1U, Insn_PLAIN, Insn_WAIT);
	for (k = 50U; k < LENGTH; k++) {
		cores[0].program[k] = Insn_READ;
	}
	for (k = 0U; k < 5U; k++) {
		cores[1].program[k] = Insn_PLAIN;
	}
	cores[1].program[5] = Insn_READ;	/* core 0 runs up to its own reads before this */
	round_end = 100U;
	CHECK(athrill_core_scheduler_round(&scheduler, &ops, 100U, &clock, &halted, &id) == STD_E_OK);
	CHECK(cores[0].pc == 100U);
	CHECK(cores[1].pc > 10U);	/* its waits were for core 0, not until the end */
}

static void test_error(void)
{
	AthrillCoreScheduler scheduler = start(3U);
	uint64 clock = 0U;
	std_bool halted;
	CoreIdType id = 0U;

	set_program(0U, Insn_PLAIN, Insn_PLAIN);
	set_program(1U, Insn_FAIL, Insn_PLAIN);
	set_program(2U, Insn_PLAIN, Insn_PLAIN);
	round_end = 10U;
	CHECK(athrill_core_scheduler_round(&scheduler, &ops, 10U, &clock, &halted, &id) == STD_E_EXEC);
	CHECK(id == 1U);
	CHECK(cores[2].pc == 0U);
}

int main(void)
{
	test_order();
	test_all_kinds();
	test_wait();
	test_wake();
	test_device();
	test_turn_after_wake();
	test_alone();
	test_wait_over();
	test_error();
	printf("%u checks, %u failures\n", checks, failures);
	return (failures == 0U) ? 0 : 1;
}
