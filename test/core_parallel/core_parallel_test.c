/*
 * Cores that run random programs in threads of their own. A program is a row of
 * steps, one clock each: plain ones, accesses to a device, waits, halts that
 * another core's access ends, and an error. Checked is what the threads may not
 * break: a core that runs alone is alone, the devices see no time that goes
 * back, no step is lost or done twice, and every round comes to its end.
 */
#include "athrill_core_parallel.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CORES_MAX 8U
#define ROUNDS 300U

typedef enum { Step_PLAIN, Step_DEVICE, Step_WAIT, Step_HALT, Step_ERROR } StepType;

typedef struct {
	_Alignas(128) uint32 random;
	uint64 steps;		/* not atomic: only the thread that has the core may write it */
	std_bool halted;
	std_bool woken;
	uint64 last_clock;
	std_bool failed;
	StepType next;
} Core;

static Core cores[CORES_MAX];
static uint32 core_num;
static uint32 weights[5];	/* of the steps, in 1000 */
static uint32 running;		/* cores that run in this moment */
static uint32 together;		/* the most there were */
static uint64 device_clock;
static std_bool device_used;	/* in this round */
static uint64 checks;
static uint64 failures;

static void check(std_bool good, const char *what)
{
	(void)__atomic_add_fetch(&checks, 1U, __ATOMIC_RELAXED);
	if (!good && (__atomic_add_fetch(&failures, 1U, __ATOMIC_RELAXED) <= 10U)) {
		fprintf(stderr, "FAILED: %s\n", what);
	}
}

static uint32 next_random(uint32 *state)
{
	*state ^= *state << 13U;
	*state ^= *state >> 17U;
	*state ^= *state << 5U;
	return *state;
}

static StepType draw(Core *core)
{
	uint32 value = next_random(&core->random) % 1000U;
	uint32 i;

	for (i = 1U; i < 5U; i++) {
		if (value < weights[i]) {
			return (StepType)i;
		}
		value -= weights[i];
	}
	return Step_PLAIN;
}

/* An access to a device: another core that is halted goes on. */
static void use_device(uint32 id, uint64 clock)
{
	uint32 other = (id + 1U) % core_num;

	check(clock >= device_clock, "the device's clock goes back");
	device_clock = clock;
	if (cores[other].halted) {
		cores[other].woken = TRUE;
	}
}

static Std_ReturnType run(uint32 id, std_bool alone, uint64 max_clocks, uint64 limit, uint64 *clock, uint64 *executed,
	CpuBatchEndType *end)
{
	Core *core = &cores[id];
	uint64 n = 0U;

	*end = CpuBatchEnd_CLOCKS;
	if (core->woken) {
		core->woken = FALSE;
		core->halted = FALSE;
	}
	while ((n < max_clocks) && !core->halted && (*end == CpuBatchEnd_CLOCKS)) {
		if ((core->next == Step_DEVICE) && (!alone || ((*clock + 1U) > limit))) {
			*end = CpuBatchEnd_ORDER;
			break;
		}
		(*clock)++;
		n++;
		core->steps++;
		check(!core->failed, "a step after an error");
		check(!device_used, "a step after an access to a device, before the devices' tick");
		check((core->last_clock < *clock) || (*clock == 0U), "a core's clock goes back");
		core->last_clock = *clock;
		switch (core->next) {
		case Step_DEVICE:
			use_device(id, *clock);
			device_used = TRUE;
			*end = CpuBatchEnd_DEVICE;
			break;
		case Step_WAIT:
			*end = CpuBatchEnd_WAIT;
			break;
		case Step_HALT:
			core->halted = TRUE;
			break;
		case Step_ERROR:
			core->failed = TRUE;
			*executed = n;
			return STD_E_INVALID;
		default:
			break;
		}
		core->next = draw(core);
	}
	*executed = n;
	return STD_E_OK;
}

static Std_ReturnType run_alone(CoreIdType id, uint64 max_clocks, uint64 limit, uint64 *clock, uint64 *executed,
	CpuBatchEndType *end)
{
	Std_ReturnType err;

	check(__atomic_add_fetch(&running, 1U, __ATOMIC_SEQ_CST) == 1U, "not alone at the begin");
	err = run(id, TRUE, max_clocks, limit, clock, executed, end);
	check(__atomic_sub_fetch(&running, 1U, __ATOMIC_SEQ_CST) == 0U, "not alone at the end");
	return err;
}

static Std_ReturnType run_parallel(CoreIdType id, uint64 max_clocks, uint64 *clock, uint64 *executed, CpuBatchEndType *end)
{
	uint32 now = __atomic_add_fetch(&running, 1U, __ATOMIC_SEQ_CST);
	Std_ReturnType err;

	if (now > __atomic_load_n(&together, __ATOMIC_RELAXED)) {
		__atomic_store_n(&together, now, __ATOMIC_RELAXED);
	}
	err = run(id, FALSE, max_clocks, 0U, clock, executed, end);
	(void)__atomic_sub_fetch(&running, 1U, __ATOMIC_SEQ_CST);
	return err;
}

static std_bool is_halt(CoreIdType id)
{
	return cores[id].halted;
}

static std_bool is_woken(CoreIdType id)
{
	return cores[id].halted && cores[id].woken;
}

static const AthrillCoreParallelOps ops = { { run_alone, is_halt, is_woken }, run_parallel };

/* What holds after each round; TRUE: go on with the next one. */
static std_bool check_round(const AthrillCoreScheduler *scheduler, const AthrillCoreScheduler *old, uint64 before, uint64 after, uint64 budget, std_bool halted)
{
	std_bool all_halted = TRUE;
	uint32 i;

	for (i = 0U; i < core_num; i++) {
		all_halted = all_halted && cores[i].halted && !cores[i].woken;
		/* A round that a device ended leaves cores that are ahead of the next one's end: they wait. */
		check((scheduler->next[i] <= (before + budget)) || (scheduler->next[i] == old->next[i]), "a core ran beyond the end");
		check(scheduler->next[i] >= old->next[i], "a core went back");
		check(scheduler->next[i] >= cores[i].steps, "a step is counted twice");
	}
	check((after + 1U) >= before, "the round's clock goes back");
	check(after < (before + budget), "the round's clock is beyond the end");
	check(!halted || all_halted, "halted, but there is a core that runs");
	return !halted;
}

static void run_program(uint32 seed, const uint32 chosen[5], std_bool with_error)
{
	AthrillCoreScheduler scheduler = { 0 };
	AthrillCoreScheduler old;
	AthrillCoreParallel *parallel;
	Std_ReturnType err = STD_E_OK;
	std_bool halted;
	CoreIdType failed;
	uint64 clock = 1U;
	uint64 before;
	uint64 budget;
	uint32 i;

	memset(cores, 0, sizeof(cores));
	memcpy(weights, chosen, sizeof(weights));
	device_clock = 0U;
	core_num = 2U + (seed % (CORES_MAX - 1U));
	scheduler.core_num = core_num;
	for (i = 0U; i < core_num; i++) {
		cores[i].random = (seed * 7919U) + (i * 104729U) + 1U;
		cores[i].next = draw(&cores[i]);
		scheduler.next[i] = clock;
	}
	parallel = athrill_core_parallel_create(core_num, &ops);
	check(parallel != NULL, "no threads");
	for (i = 0U; (parallel != NULL) && (i < ROUNDS) && (err == STD_E_OK); i++) {
		before = clock;
		old = scheduler;
		device_used = FALSE;
		budget = 1U + (next_random(&seed) % 200U);
		failed = (CoreIdType)core_num;
		err = athrill_core_parallel_round(parallel, &scheduler, budget, &clock, &halted, &failed);
		if (err != STD_E_OK) {
			check(with_error && (cores[failed].next == Step_ERROR), "an error of a core that has none");
			break;
		}
		if (!check_round(&scheduler, &old, before, clock, budget, halted)) {
			cores[seed % core_num].woken = TRUE;	/* as a device's interrupt in the tick */
		}
		clock++;
	}
	check(!with_error || (err != STD_E_OK), "the error was not reported");
	if (parallel != NULL) {
		athrill_core_parallel_destroy(parallel);
	}
}

int main(int argc, char *argv[])
{
	static const uint32 programs[][5] = {
		{ 0U, 0U, 0U, 0U, 0U },
		{ 0U, 20U, 0U, 0U, 0U },
		{ 0U, 20U, 20U, 10U, 0U },
		{ 0U, 300U, 100U, 100U, 0U },
		{ 0U, 5U, 5U, 1U, 0U },
		{ 0U, 20U, 20U, 0U, 2U },
	};
	uint32 seeds = (argc > 1) ? (uint32)strtoul(argv[1], NULL, 0) : 300U;
	uint32 seed;
	uint32 i;

	for (seed = 1U; seed <= seeds; seed++) {
		for (i = 0U; i < (sizeof(programs) / sizeof(programs[0])); i++) {
			run_program(seed, programs[i], programs[i][Step_ERROR] != 0U);
		}
	}
	check(together > 1U, "no two cores ran at the same time");
	printf("%llu checks, %llu failures, up to %u cores at the same time\n", (unsigned long long)checks,
		(unsigned long long)failures, together);
	return (failures == 0U) ? 0 : 1;
}
