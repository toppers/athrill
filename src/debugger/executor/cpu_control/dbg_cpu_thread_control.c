#include "cpu_control/dbg_cpu_thread_control.h"
#include "athrill_machine_thread.h"
#include "std_types.h"
#include "target/target_os_api.h"
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include "osdep_thread.h"
#include <sys/time.h>


typedef enum {
	THREAD_STATE_RUNNING,
	THREAD_STATE_WAIT,
} DbgCpuThrStateType;
static osdep_mutex_t dbg_mutex;
static osdep_cond_t dbg_cv;
static osdep_cond_t cpu_cv;
static volatile DbgCpuThrStateType dbgthr_state = THREAD_STATE_RUNNING;
static volatile DbgCpuThrStateType cputhr_state = THREAD_STATE_WAIT;
/*
 * Wake-up request for the CPU thread, guarded by dbg_mutex.
 * The debugger may ask the CPU to run before the CPU thread has reached
 * osdep_cond_wait() (commands arrive at once through a pipe). A bare
 * signal would be lost then and the CPU would never run; the flag keeps
 * the request until the CPU thread takes it.
 */
static std_bool cputhr_wakeup_requested = FALSE;

void cputhr_control_init(void)
{
	osdep_mutex_init(&dbg_mutex);
	osdep_cond_init(&dbg_cv);
	osdep_cond_init(&cpu_cv);
	return;

}
#if 0 /* for test */
#include "cpu.h"
#include "cpu_control/dbg_cpu_callback.h"
#include <stdio.h>
#include <time.h>
#include <sys/time.h>

static void *cpuemu_thread_run(void* arg)
{
	TargetCoreType core;


	core.core_id = 0;
	core.reg.pc = 0;
	while (TRUE) {
		DBG_PRINT((DBG_EXEC_OP_BUF(), DBG_EXEC_OP_BUF_LEN(), "pc=0x%x\n", core.reg.pc));
		fflush(stdout);

		dbg_notify_cpu_clock_supply_start(&core);

		Sleep(100);

		core.reg.pc++;
	}
	return NULL;
}
#endif
typedef struct {
	void *(*run)(void *);
	void *machine;
} CpuThreadStart;

static void *run_cpu_thread(void *arg)
{
	CpuThreadStart start = *(CpuThreadStart *)arg;
	free(arg);
	void *previous = athrill_exchange_thread_machine(start.machine);
	void *result = start.run(NULL);
	(void)athrill_exchange_thread_machine(previous);
	return result;
}

void cputhr_control_start(void *(*cpu_run) (void *))
{
	osdep_thread_t thread;
	CpuThreadStart *start = malloc(sizeof(*start));
	cputhr_state = THREAD_STATE_RUNNING;
	if (start == NULL) {
		fputs("ERROR: can not allocate debugger CPU thread arguments\n", stderr);
		exit(1);
	}
	start->run = cpu_run;
	start->machine = athrill_current_thread_machine();
	if (osdep_thread_create(&thread, run_cpu_thread, start) != 0) {
		free(start);
		fputs("ERROR: can not start debugger CPU thread\n", stderr);
		exit(1);
	}
}


void cputhr_control_cpu_wait(void)
{
	osdep_mutex_lock(&dbg_mutex);
	cputhr_state = THREAD_STATE_WAIT;
	while (cputhr_wakeup_requested == FALSE) {
		osdep_cond_wait(&cpu_cv, &dbg_mutex);
	}
	cputhr_wakeup_requested = FALSE;
	cputhr_state = THREAD_STATE_RUNNING;
	osdep_mutex_unlock(&dbg_mutex);
	return;
}
void cputhr_control_dbg_wait(void)
{
	osdep_mutex_lock(&dbg_mutex);
	dbgthr_state = THREAD_STATE_WAIT;
	osdep_cond_wait(&dbg_cv, &dbg_mutex);
	dbgthr_state = THREAD_STATE_RUNNING;
	osdep_mutex_unlock(&dbg_mutex);
	return;
}

void cputhr_control_dbg_wakeup_cpu_and_wait_for_cpu_stopped(void)
{
	osdep_mutex_lock(&dbg_mutex);
	cputhr_wakeup_requested = TRUE;
	osdep_cond_signal(&cpu_cv);
	/* Stopped again: the request was taken and the CPU is waiting. */
	while ((cputhr_wakeup_requested == TRUE) || (cputhr_state == THREAD_STATE_RUNNING)) {
		osdep_mutex_unlock(&dbg_mutex);

		target_os_api_sleep(50);

		osdep_mutex_lock(&dbg_mutex);
	}
	osdep_mutex_unlock(&dbg_mutex);
	return;
}

void cputhr_control_dbg_waitfor_cpu_stopped(void)
{
	osdep_mutex_lock(&dbg_mutex);
	while (cputhr_state == THREAD_STATE_RUNNING) {
		osdep_mutex_unlock(&dbg_mutex);

		target_os_api_sleep(50);

		osdep_mutex_lock(&dbg_mutex);
	}
	osdep_mutex_unlock(&dbg_mutex);
	return;
}

void cputhr_control_dbg_wakeup_cpu(void)
{
	osdep_mutex_lock(&dbg_mutex);
	cputhr_wakeup_requested = TRUE;
	osdep_cond_signal(&cpu_cv);
	osdep_mutex_unlock(&dbg_mutex);
}
void cputhr_control_cpu_wakeup_dbg(void)
{
	osdep_mutex_lock(&dbg_mutex);
	osdep_cond_signal(&dbg_cv);
	osdep_mutex_unlock(&dbg_mutex);
}
