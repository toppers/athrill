#include "athrill_core_parallel.h"
#include "athrill_core_order.h"

#include <pthread.h>
#include <stdlib.h>
#include <unistd.h>

/* How often a thread looks before it sleeps: a phase is shorter than waking a thread takes. */
#define SPINS 20000U
#define SEPARATE 128U		/* bytes: what two threads write is not in one cache line */

/* A number that one thread counts up and one waits for */
typedef struct {
	uint32 value;
	uint32 sleeps;		/* the waiting thread needs a signal */
	pthread_mutex_t mutex;
	pthread_cond_t changed;
} Signal;

typedef struct {
	_Alignas(SEPARATE) Signal start;	/* the phase the core has to run */
	AthrillCoreParallel *parallel;
	pthread_t thread;
	uint32 id;
	std_bool has_thread;
	std_bool takes_part;
	uint64 max_clocks;
	uint64 clock;
	uint64 executed;
	CpuBatchEndType end;
	Std_ReturnType err;
} Worker;

struct AthrillCoreParallelTag {
	Worker workers[ATHRILL_CORE_SCHEDULER_CORES_MAX];
	_Alignas(SEPARATE) Signal finished;	/* the phases that are over */
	uint32 left;				/* threads that still run in this one */
	uint32 phase;
	uint32 core_num;
	uint32 spins;
	std_bool stop;
	AthrillCoreParallelOps ops;
};

/* ------------------------------------------------------------------ */
/* Threads */

static void signal_init(Signal *signal)
{
	signal->value = 0U;
	signal->sleeps = 0U;
	(void)pthread_mutex_init(&signal->mutex, NULL);
	(void)pthread_cond_init(&signal->changed, NULL);
}

static void signal_free(Signal *signal)
{
	(void)pthread_cond_destroy(&signal->changed);
	(void)pthread_mutex_destroy(&signal->mutex);
}

/* What was written before is seen by the thread that waited. */
static void signal_set(Signal *signal, uint32 value)
{
	__atomic_store_n(&signal->value, value, __ATOMIC_SEQ_CST);
	if (__atomic_load_n(&signal->sleeps, __ATOMIC_SEQ_CST) != 0U) {
		(void)pthread_mutex_lock(&signal->mutex);
		(void)pthread_cond_signal(&signal->changed);
		(void)pthread_mutex_unlock(&signal->mutex);
	}
}

static inline void pause_spinning(void)
{
#if defined(__aarch64__)
	__asm__ volatile("yield");
#elif defined(__x86_64__)
	__asm__ volatile("pause");
#endif
}

/* Another thread may have made host code: nothing fetched before is used. */
static inline void forget_fetched_code(void)
{
#if defined(__aarch64__)
	__asm__ volatile("isb");
#endif
}

static void signal_wait(Signal *signal, uint32 value, uint32 spins)
{
	uint32 i;

	for (i = 0U; (i < spins) && (__atomic_load_n(&signal->value, __ATOMIC_ACQUIRE) != value); i++) {
		pause_spinning();
	}
	if (__atomic_load_n(&signal->value, __ATOMIC_ACQUIRE) != value) {
		(void)pthread_mutex_lock(&signal->mutex);
		__atomic_store_n(&signal->sleeps, 1U, __ATOMIC_SEQ_CST);
		while (__atomic_load_n(&signal->value, __ATOMIC_SEQ_CST) != value) {
			(void)pthread_cond_wait(&signal->changed, &signal->mutex);
		}
		__atomic_store_n(&signal->sleeps, 0U, __ATOMIC_SEQ_CST);
		(void)pthread_mutex_unlock(&signal->mutex);
	}
	forget_fetched_code();
}

static void run_worker(const AthrillCoreParallel *parallel, Worker *worker)
{
	worker->err = parallel->ops.run_parallel((CoreIdType)worker->id, worker->max_clocks, &worker->clock,
		&worker->executed, &worker->end);
}

static void *worker_main(void *argument)
{
	Worker *worker = argument;
	AthrillCoreParallel *parallel = worker->parallel;
	uint32 phase = 0U;

	for (;;) {
		phase++;
		signal_wait(&worker->start, phase, parallel->spins);
		if (parallel->stop) {
			return NULL;
		}
		run_worker(parallel, worker);
		if (__atomic_sub_fetch(&parallel->left, 1U, __ATOMIC_ACQ_REL) == 0U) {
			signal_set(&parallel->finished, parallel->finished.value + 1U);
		}
	}
}

AthrillCoreParallel *athrill_core_parallel_create(uint32 core_num, const AthrillCoreParallelOps *ops)
{
	AthrillCoreParallel *parallel;
	void *storage = NULL;
	uint32 i;

	if ((core_num > ATHRILL_CORE_SCHEDULER_CORES_MAX) || (posix_memalign(&storage, SEPARATE, sizeof(*parallel)) != 0)) {
		return NULL;
	}
	parallel = storage;
	*parallel = (AthrillCoreParallel){ .core_num = core_num, .ops = *ops };
	/* With fewer processors than threads the one that spins may keep the other from running. */
	parallel->spins = (sysconf(_SC_NPROCESSORS_ONLN) >= (long)core_num) ? SPINS : 0U;
	signal_init(&parallel->finished);
	for (i = 0U; i < core_num; i++) {
		parallel->workers[i].parallel = parallel;
		parallel->workers[i].id = i;
		signal_init(&parallel->workers[i].start);
	}
	for (i = 1U; i < core_num; i++) {
		if (pthread_create(&parallel->workers[i].thread, NULL, worker_main, &parallel->workers[i]) != 0) {
			athrill_core_parallel_destroy(parallel);
			return NULL;
		}
		parallel->workers[i].has_thread = TRUE;
	}
	return parallel;
}

void athrill_core_parallel_destroy(AthrillCoreParallel *parallel)
{
	uint32 i;

	parallel->stop = TRUE;
	for (i = 0U; i < parallel->core_num; i++) {
		Worker *worker = &parallel->workers[i];

		if (worker->has_thread) {
			signal_set(&worker->start, worker->start.value + 1U);
			(void)pthread_join(worker->thread, NULL);
		}
		signal_free(&worker->start);
	}
	signal_free(&parallel->finished);
	free(parallel);
}

/* ------------------------------------------------------------------ */
/* A round */

/* What the core did; FALSE: it cannot go on. */
static std_bool take_over(AthrillCoreParallel *parallel, AthrillCoreScheduler *scheduler, uint32 id)
{
	const Worker *worker = &parallel->workers[id];

	scheduler->next[id] += worker->executed;
	scheduler->sleeps[id] = parallel->ops.alone.is_halt((CoreIdType)id);
	scheduler->waits[id] = (worker->end == CpuBatchEnd_WAIT);
	return worker->err == STD_E_OK;
}

static void prepare(Worker *worker, const AthrillCoreScheduler *scheduler, uint64 max_clocks)
{
	worker->max_clocks = max_clocks;
	worker->clock = scheduler->next[worker->id] - 1U;	/* the target advances it before each instruction */
	worker->executed = 0U;
	worker->end = CpuBatchEnd_CLOCKS;
}

/* The cores that have clocks left run at the same time. */
static void run_phase(AthrillCoreParallel *parallel)
{
	Worker *workers = parallel->workers;
	uint32 threads = 0U;
	uint32 i;

	for (i = 1U; i < parallel->core_num; i++) {
		threads += workers[i].takes_part ? 1U : 0U;
	}
	if (threads != 0U) {
		parallel->phase++;
		__atomic_store_n(&parallel->left, threads, __ATOMIC_RELEASE);
	}
	for (i = 1U; i < parallel->core_num; i++) {
		if (workers[i].takes_part) {
			signal_set(&workers[i].start, workers[i].start.value + 1U);
		}
	}
	if (workers[0].takes_part) {
		run_worker(parallel, &workers[0]);
	}
	if (threads != 0U) {
		signal_wait(&parallel->finished, parallel->phase, parallel->spins);
	}
}

/* One core runs while the others stand still, up to where it would come before another one. */
static void run_alone(AthrillCoreParallel *parallel, const AthrillCoreScheduler *scheduler, uint32 id, uint64 *clock)
{
	Worker *worker = &parallel->workers[id];

	*clock = worker->clock;
	worker->err = parallel->ops.alone.run((CoreIdType)id, worker->max_clocks,
		athrill_core_order_limit(scheduler, &parallel->ops.alone, id), clock, &worker->executed, &worker->end);
}

/* The cores that have clocks left take part; how many they are */
static uint32 choose(AthrillCoreParallel *parallel, const AthrillCoreScheduler *scheduler, uint64 end)
{
	uint32 count = 0U;
	uint32 i;

	for (i = 0U; i < parallel->core_num; i++) {
		Worker *worker = &parallel->workers[i];

		worker->takes_part = athrill_core_runs(&parallel->ops.alone, i) && (scheduler->next[i] < end);
		if (worker->takes_part) {
			prepare(worker, scheduler, end - scheduler->next[i]);
			count++;
		}
	}
	return count;
}

/* FALSE: the core *id cannot go on. */
static std_bool take_over_phase(AthrillCoreParallel *parallel, AthrillCoreScheduler *scheduler, uint64 end,
	CoreIdType *id)
{
	std_bool good = TRUE;
	uint32 i;

	for (i = 0U; i < parallel->core_num; i++) {
		if (parallel->workers[i].takes_part && !take_over(parallel, scheduler, i) && good) {
			*id = (CoreIdType)i;
			good = FALSE;
		}
	}
	for (i = 0U; i < parallel->core_num; i++) {
		if (parallel->workers[i].takes_part && scheduler->waits[i]) {
			athrill_core_skip_waiting(scheduler, &parallel->ops.alone, i, end);
		}
	}
	return good;
}

Std_ReturnType athrill_core_parallel_round(AthrillCoreParallel *parallel, AthrillCoreScheduler *scheduler,
	uint64 budget, uint64 *clock, std_bool *halted, CoreIdType *id)
{
	const AthrillCoreSchedulerOps *ops = &parallel->ops.alone;
	const uint64 now = *clock;
	const uint64 end = now + budget;
	std_bool stopped = FALSE;	/* the last phase ended before an instruction for one core alone */
	uint32 first;
	uint32 count;

	athrill_core_wake(scheduler, ops, now);
	first = athrill_core_find_first(scheduler, ops);
	*halted = (first == ATHRILL_NO_CORE);
	if (*halted) {
		return STD_E_OK;
	}
	while ((first != ATHRILL_NO_CORE) && (scheduler->next[first] < end)) {
		Worker *worker = &parallel->workers[first];

		count = choose(parallel, scheduler, end);
		if ((count > 1U) && !stopped) {
			run_phase(parallel);
			if (!take_over_phase(parallel, scheduler, end, id)) {
				return parallel->workers[*id].err;
			}
			stopped = TRUE;		/* whoever is not at the end has such an instruction */
		}
		else {
			if (count > 1U) {
				worker->max_clocks = 1U;
			}
			run_alone(parallel, scheduler, first, clock);
			if (!take_over(parallel, scheduler, first)) {
				*id = (CoreIdType)first;
				return worker->err;
			}
			if (scheduler->waits[first]) {
				athrill_core_skip_waiting(scheduler, ops, first, end);
			}
			athrill_core_wake(scheduler, ops, *clock + 1U);
			if (worker->end == CpuBatchEnd_DEVICE) {
				break;
			}
			stopped = FALSE;
		}
		first = athrill_core_find_first(scheduler, ops);
	}
	*clock = athrill_core_next_round(scheduler, ops, now, end) - 1U;
	return STD_E_OK;
}
