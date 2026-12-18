#include "athrill_mpthread.h"
#include "athrill_machine_thread.h"
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include "osdep_thread.h"
#include "assert.h"
#include <time.h>

typedef struct {
    MpthrIdType         id;
    uint32              timeout;
    MpthrStatusType     status;
    MpthrOperationType  *op;
	void *machine;
	osdep_thread_t           thread;
    osdep_mutex_t     mutex;
    osdep_cond_t      cond;
} MpthrInfoType;

static uint32 mpthread_num = 0;
static osdep_mutex_t     mpthread_mutex = OSDEP_MUTEX_INITIALIZER;
#define MPTHREAD_MAX_NUM	1024
static MpthrInfoType mpthread_info[1024];


static void *mpthread_run(void *arg)
{
    MpthrInfoType *infop = ((MpthrInfoType*)arg);
    MpthrIdType id = infop->id;
    struct timespec abstime;
	void *previous = athrill_exchange_thread_machine(infop->machine);

    mpthread_info[id].op->do_init(id);

    mpthread_lock(id);
    while (TRUE) {
        if (mpthread_info[id].status != MPTHR_STATUS_RUNNING) {
            if (mpthread_info[id].timeout == 0) {
                osdep_cond_wait(&mpthread_info[id].cond, &mpthread_info[id].mutex);
            }
            else {
                abstime.tv_sec = 0;
                abstime.tv_nsec = mpthread_info[id].timeout * 1000;
                osdep_cond_timedwait(&mpthread_info[id].cond, &mpthread_info[id].mutex, &abstime);
            }
            continue;
        }
        mpthread_unlock(id);

        mpthread_info[id].op->do_proc(id);

        mpthread_lock(id);
    }
	(void)athrill_exchange_thread_machine(previous);
    return NULL;
}

/*
 * Manager api
 */
Std_ReturnType mpthread_init(void)
{
    //nothing to do
    return STD_E_OK;
}
Std_ReturnType mpthread_register(MpthrIdType *id, MpthrOperationType *op)
{
    MpthrIdType new_id;
    
    osdep_mutex_lock(&mpthread_mutex);
    if (mpthread_num >= MPTHREAD_MAX_NUM) {
    	printf("ERROR: max(%u) mpthread creation litmit\n", MPTHREAD_MAX_NUM);
        osdep_mutex_unlock(&mpthread_mutex);
    	return STD_E_LIMIT;
    }
    new_id = mpthread_num;
    mpthread_num++;

    mpthread_info[new_id].id = new_id;
    mpthread_info[new_id].timeout = 0;
    mpthread_info[new_id].status = MPTHR_STATUS_INITIALIZING;
    mpthread_info[new_id].op = op;
	mpthread_info[new_id].machine = athrill_current_thread_machine();

    osdep_mutex_init(&mpthread_info[new_id].mutex);
    osdep_cond_init(&mpthread_info[new_id].cond);
    osdep_thread_create(&mpthread_info[new_id].thread, mpthread_run, (void*)&mpthread_info[new_id]);

    *id = new_id;
    osdep_mutex_unlock(&mpthread_mutex);
    return STD_E_OK;
}

/*
 * Thread api
 */
void mpthread_lock(MpthrIdType id)
{
    if (id >= mpthread_num) {
        return;
    }
    osdep_mutex_lock(&mpthread_info[id].mutex);
    return;
}

void mpthread_unlock(MpthrIdType id)
{
    if (id >= mpthread_num) {
        return;
    }
    osdep_mutex_unlock(&mpthread_info[id].mutex);
    return;
}

MpthrStatusType mpthread_get_status(MpthrIdType id)
{
    if (id >= mpthread_num) {
        return STD_E_INVALID;
    }
    return mpthread_info[id].status;
}

Std_ReturnType mpthread_start_proc(MpthrIdType id)
{
    if (id >= mpthread_num) {
        return STD_E_INVALID;
    }
    mpthread_lock(id);
    mpthread_info[id].status = MPTHR_STATUS_RUNNING;
    osdep_cond_signal(&mpthread_info[id].cond);
    mpthread_unlock(id);
    return STD_E_OK;
}
Std_ReturnType mpthread_wait_proc(MpthrIdType id)
{
    if (id >= mpthread_num) {
        return STD_E_INVALID;
    }
    mpthread_lock(id);
    mpthread_info[id].timeout = 0;
    mpthread_info[id].status = MPTHR_STATUS_WAITING;
    mpthread_unlock(id);
    return STD_E_OK;
}
Std_ReturnType mpthread_timedwait_proc(MpthrIdType id, sint32 timeout)
{
    if (id >= mpthread_num) {
        return STD_E_INVALID;
    }
    mpthread_lock(id);
    mpthread_info[id].timeout = timeout;
    mpthread_info[id].status = MPTHR_STATUS_WAITING;
    mpthread_unlock(id);
    return STD_E_OK;
}
