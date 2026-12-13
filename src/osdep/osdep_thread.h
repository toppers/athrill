#ifndef ATHRILL_OSDEP_THREAD_H
#define ATHRILL_OSDEP_THREAD_H

/*
 * The few thread calls Athrill uses: create, mutex lock/unlock, condition
 * wait/timedwait/signal.  On POSIX these are the pthread calls themselves;
 * on Windows a header-only mapping onto SRWLOCK and CONDITION_VARIABLE.
 *
 * osdep_cond_timedwait() takes an absolute CLOCK_REALTIME/TIME_UTC time, as
 * pthread_cond_timedwait() does.
 */
#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <errno.h>
#include <stdlib.h>
#include <time.h>

typedef HANDLE osdep_thread_t;
typedef SRWLOCK osdep_mutex_t;
typedef CONDITION_VARIABLE osdep_cond_t;

#define OSDEP_MUTEX_INITIALIZER SRWLOCK_INIT

typedef struct {
	void *(*start)(void *);
	void *arg;
} OsdepThreadStartType;

static inline DWORD WINAPI osdep_thread_trampoline(LPVOID param)
{
	OsdepThreadStartType start = *(OsdepThreadStartType *)param;
	free(param);
	(void)start.start(start.arg);
	return 0;
}

static inline int osdep_thread_create(osdep_thread_t *thread, void *(*start)(void *), void *arg)
{
	OsdepThreadStartType *param = (OsdepThreadStartType *)malloc(sizeof(*param));
	if (param == NULL) {
		return ENOMEM;
	}
	param->start = start;
	param->arg = arg;
	*thread = CreateThread(NULL, 0, osdep_thread_trampoline, param, 0, NULL);
	if (*thread == NULL) {
		free(param);
		return EAGAIN;
	}
	return 0;
}

static inline void osdep_thread_detach(osdep_thread_t thread)
{
	(void)CloseHandle(thread);
}

static inline int osdep_mutex_init(osdep_mutex_t *mutex)
{
	InitializeSRWLock(mutex);
	return 0;
}
static inline int osdep_mutex_lock(osdep_mutex_t *mutex)
{
	AcquireSRWLockExclusive(mutex);
	return 0;
}
static inline int osdep_mutex_unlock(osdep_mutex_t *mutex)
{
	ReleaseSRWLockExclusive(mutex);
	return 0;
}

static inline int osdep_cond_init(osdep_cond_t *cond)
{
	InitializeConditionVariable(cond);
	return 0;
}
static inline int osdep_cond_wait(osdep_cond_t *cond, osdep_mutex_t *mutex)
{
	return SleepConditionVariableSRW(cond, mutex, INFINITE, 0) ? 0 : EINVAL;
}
static inline int osdep_cond_timedwait(osdep_cond_t *cond, osdep_mutex_t *mutex,
	const struct timespec *abstime)
{
	struct timespec now;
	long long wait_ms = 0;
	DWORD timeout;
	if (timespec_get(&now, TIME_UTC) != 0) {
		wait_ms = ((long long)abstime->tv_sec - (long long)now.tv_sec) * 1000LL
			+ ((long long)abstime->tv_nsec - (long long)now.tv_nsec) / 1000000LL;
	}
	timeout = (wait_ms <= 0) ? 0U : ((wait_ms >= (long long)INFINITE) ? (INFINITE - 1U) : (DWORD)wait_ms);
	if (SleepConditionVariableSRW(cond, mutex, timeout, 0)) {
		return 0;
	}
	return (GetLastError() == ERROR_TIMEOUT) ? ETIMEDOUT : EINVAL;
}
static inline int osdep_cond_signal(osdep_cond_t *cond)
{
	WakeConditionVariable(cond);
	return 0;
}

#else /* POSIX */

#include <pthread.h>
#include <time.h>

typedef pthread_t osdep_thread_t;
typedef pthread_mutex_t osdep_mutex_t;
typedef pthread_cond_t osdep_cond_t;

#define OSDEP_MUTEX_INITIALIZER PTHREAD_MUTEX_INITIALIZER

#define osdep_thread_create(thread, start, arg)	pthread_create((thread), NULL, (start), (arg))

static inline void osdep_thread_detach(osdep_thread_t thread)
{
	(void)pthread_detach(thread);
}

#define osdep_mutex_init(mutex)			pthread_mutex_init((mutex), NULL)
#define osdep_mutex_lock(mutex)			pthread_mutex_lock(mutex)
#define osdep_mutex_unlock(mutex)		pthread_mutex_unlock(mutex)
#define osdep_cond_init(cond)			pthread_cond_init((cond), NULL)
#define osdep_cond_wait(cond, mutex)		pthread_cond_wait((cond), (mutex))
#define osdep_cond_timedwait(cond, mutex, abstime)	pthread_cond_timedwait((cond), (mutex), (abstime))
#define osdep_cond_signal(cond)			pthread_cond_signal(cond)

#endif /* _WIN32 */

#endif /* ATHRILL_OSDEP_THREAD_H */
