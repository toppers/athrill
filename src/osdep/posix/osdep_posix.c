#include "osdep.h"
#include "athrill_machine_thread.h"
#include "cpu.h"
#include "std_device_ops.h"
#include "cpuemu_ops.h"
#include "target/target_os_api.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <termios.h>
#include <unistd.h>

/*
 * SIGTERM is blocked in every thread and received by a dedicated thread
 * with sigwait(), so the cleanup never runs inside a signal handler (it is
 * not async-signal-safe). By default that thread runs the cleanup and
 * exits. After osdep_terminate_from_main_loop() it only records the
 * request, and the main loop runs the cleanup from
 * osdep_handle_terminate_request() (Hakoniwa: the main loop owns the
 * Hakoniwa API, which the cleanup uses too).
 */
static pthread_mutex_t osdep_terminate_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_once_t osdep_terminate_once = PTHREAD_ONCE_INIT;
#define OSDEP_TERMINATE_GRACE_SEC 3
static void (*osdep_cleanup)(void);
static std_bool osdep_terminate_polled = FALSE;
static std_bool osdep_terminate_thread_started = FALSE;
/* Written by the SIGTERM thread, read by the main loop: an atomic, not volatile. */
static atomic_int osdep_terminate_requested = 0;

static void osdep_run_cleanup_and_exit(void)
{
	void (*cleanup)(void);

	osdep_console_input_restore();
	pthread_mutex_lock(&osdep_terminate_mutex);
	cleanup = osdep_cleanup;
	pthread_mutex_unlock(&osdep_terminate_mutex);
	if (cleanup != NULL) {
		cleanup();
	}
	sync();
	exit(0);
}

static void *osdep_terminate_thread(void *arg)
{
	sigset_t signals;
	int received;
	std_bool polled;

	(void)arg;
	sigemptyset(&signals);
	sigaddset(&signals, SIGTERM);
	for (;;) {
		if ((sigwait(&signals, &received) == 0) && (received == SIGTERM)) {
			break;
		}
	}
	pthread_mutex_lock(&osdep_terminate_mutex);
	polled = osdep_terminate_polled;
	pthread_mutex_unlock(&osdep_terminate_mutex);
	atomic_store_explicit(&osdep_terminate_requested, 1, memory_order_release);
	if (!polled) {
		athrill_bind_terminate_thread();
		osdep_run_cleanup_and_exit();
	}
	/*
	 * The main loop exits on its own at its next step. If it is blocked
	 * (a device waiting for outside data that never comes), leave without
	 * the cleanup rather than cleaning up under the running loop.
	 */
	sleep(OSDEP_TERMINATE_GRACE_SEC);
	osdep_console_input_restore();
	fprintf(stderr, "athrill: no exit %d s after SIGTERM, leaving without cleanup\n", OSDEP_TERMINATE_GRACE_SEC);
	_exit(1);
	return NULL;
}

/* Called before any other thread exists, so they all inherit the mask. */
static void osdep_start_terminate_thread(void)
{
	sigset_t signals;
	sigset_t saved_signals;
	pthread_t thread;

	sigemptyset(&signals);
	sigaddset(&signals, SIGTERM);
	if (pthread_sigmask(SIG_BLOCK, &signals, &saved_signals) != 0) {
		return;
	}
	if (pthread_create(&thread, NULL, osdep_terminate_thread, NULL) == 0) {
		osdep_terminate_thread_started = TRUE;
		(void)pthread_detach(thread);
	}
	else {
		(void)pthread_sigmask(SIG_SETMASK, &saved_signals, NULL);
	}
}

void osdep_install_terminate_handler(void (*cleanup)(void))
{
	pthread_mutex_lock(&osdep_terminate_mutex);
	osdep_cleanup = cleanup;
	pthread_mutex_unlock(&osdep_terminate_mutex);
	signal(SIGPIPE, SIG_IGN);
	(void)pthread_once(&osdep_terminate_once, osdep_start_terminate_thread);
}

void osdep_terminate_from_main_loop(void)
{
	pthread_mutex_lock(&osdep_terminate_mutex);
	osdep_terminate_polled = TRUE;
	pthread_mutex_unlock(&osdep_terminate_mutex);
}

void osdep_handle_terminate_request(void)
{
	if (atomic_load_explicit(&osdep_terminate_requested, memory_order_acquire) == 0) {
		return;
	}
	osdep_run_cleanup_and_exit();
}

static pthread_mutex_t console_mode_mutex = PTHREAD_MUTEX_INITIALIZER;
static std_bool console_mode_active;
static struct termios console_saved_mode;
static struct sigaction console_saved_sigint;
static std_bool console_sigint_active;

static void osdep_console_input_sigint(int signum)
{
	int saved_errno = errno;

	(void)signum;
	/* The existing SIGTERM path can restore the terminal and clean up safely. */
	(void)kill(getpid(), SIGTERM);
	errno = saved_errno;
}

static std_bool osdep_console_input_set_mode(std_bool process)
{
	struct termios mode;
	struct sigaction action = { 0 };

	if (tcgetattr(STDIN_FILENO, &console_saved_mode) != 0) {
		return FALSE;
	}
	if (atexit(osdep_console_input_restore) != 0) {
		return FALSE;
	}
	if (process) {
		action.sa_handler = osdep_console_input_sigint;
		sigemptyset(&action.sa_mask);
		if (sigaction(SIGINT, &action, &console_saved_sigint) != 0) {
			return FALSE;
		}
		console_sigint_active = TRUE;
	}
	mode = console_saved_mode;
	mode.c_iflag = 0;
	mode.c_lflag &= ~(ICANON | ECHO | ECHONL | IEXTEN);
	mode.c_lflag |= ISIG;
	mode.c_cc[VMIN] = 1;
	mode.c_cc[VTIME] = 0;
	mode.c_cc[VINTR] = 3;
	mode.c_cc[VQUIT] = _POSIX_VDISABLE;
	mode.c_cc[VSUSP] = _POSIX_VDISABLE;
#ifdef VDSUSP
	mode.c_cc[VDSUSP] = _POSIX_VDISABLE;
#endif
	if (tcsetattr(STDIN_FILENO, TCSANOW, &mode) != 0) {
		if (console_sigint_active) {
			(void)sigaction(SIGINT, &console_saved_sigint, NULL);
			console_sigint_active = FALSE;
		}
		return FALSE;
	}
	return TRUE;
}

static std_bool osdep_console_input_open_terminal(std_bool process)
{
	pid_t foreground;
	std_bool active;

	if ((process && !osdep_terminate_thread_started) || !isatty(STDIN_FILENO)) {
		return FALSE;
	}
	/* Reading a controlling terminal from a shell background job would stop it. */
	foreground = tcgetpgrp(STDIN_FILENO);
	if ((foreground >= 0) && (foreground != getpgrp())) {
		return FALSE;
	}
	pthread_mutex_lock(&console_mode_mutex);
	console_mode_active = osdep_console_input_set_mode(process);
	active = console_mode_active;
	pthread_mutex_unlock(&console_mode_mutex);
	return active;
}

std_bool osdep_console_input_open(void)
{
	return osdep_console_input_open_terminal(TRUE);
}

#if defined(ATHRILL_ENABLE_MULTI_INSTANCE)
std_bool osdep_console_input_open_group(void)
{
	struct stat info;
	if (fstat(STDIN_FILENO, &info) == 0 && S_ISFIFO(info.st_mode)) {
		return TRUE;
	}
	return osdep_console_input_open_terminal(FALSE);
}
#endif

static int osdep_console_input_read_poll(uint8 *data, uint32 size, int timeout)
{
	struct pollfd input = { STDIN_FILENO, POLLIN, 0 };

	for (;;) {
		int ready = poll(&input, 1, timeout);
		if (ready == 0) {
			return -1;
		}
		if ((ready < 0) && (errno == EINTR)) {
			continue;
		}
		if ((ready <= 0) || !(input.revents & POLLIN)) {
			return 0U;
		}
		ssize_t count = read(STDIN_FILENO, data, size);
		if ((count < 0) && ((errno == EINTR) || (errno == EAGAIN))) {
			continue;
		}
		return (count > 0) ? (int)count : 0;
	}
}

uint32 osdep_console_input_read(uint8 *data, uint32 size)
{
	return (uint32)osdep_console_input_read_poll(data, size, -1);
}

#if defined(ATHRILL_ENABLE_MULTI_INSTANCE)
int osdep_console_input_read_group(uint8 *data, uint32 size)
{
	/* Wake periodically so the owning machine can stop and join the reader. */
	return osdep_console_input_read_poll(data, size, 50);
}
#endif

void osdep_console_input_restore(void)
{
	sigset_t signals;
	sigset_t saved_signals;
	int mask_result;
	int result;

	pthread_mutex_lock(&console_mode_mutex);
	if (console_mode_active) {
		sigemptyset(&signals);
		sigaddset(&signals, SIGTTOU);
		mask_result = pthread_sigmask(SIG_BLOCK, &signals, &saved_signals);
		do {
			result = tcsetattr(STDIN_FILENO, TCSANOW, &console_saved_mode);
		} while ((result < 0) && (errno == EINTR));
		if (mask_result == 0) {
			(void)pthread_sigmask(SIG_SETMASK, &saved_signals, NULL);
		}
		if (console_sigint_active) {
			(void)sigaction(SIGINT, &console_saved_sigint, NULL);
			console_sigint_active = FALSE;
		}
		console_mode_active = FALSE;
	}
	pthread_mutex_unlock(&console_mode_mutex);
}

void osdep_elaps_reset(struct DeviceClockType *clock)
{
	memset(&clock->start_tv, 0, sizeof(struct timeval));
	memset(&clock->elaps_tv, 0, sizeof(struct timeval));
}

void osdep_elaps_start(struct DeviceClockType *clock)
{
	(void)gettimeofday(&clock->start_tv, NULL);
}

void osdep_elaps_end(struct DeviceClockType *clock)
{
	struct timeval current;
	struct timeval elaps_tv;

	if (clock->start_tv.tv_sec == 0) {
		return;
	}
	(void)gettimeofday(&current, NULL);
	cpuemu_timeval_sub(&current, &clock->start_tv, &elaps_tv);
	cpuemu_timeval_add(&elaps_tv, &clock->elaps_tv, &clock->elaps_tv);
}

void osdep_elaps_copy(const struct DeviceClockType *clock, struct CpuEmuElapsType *elaps)
{
	elaps->elaps_tv = clock->elaps_tv;
}

void osdep_sync_skipped_clock(uint64 min_intr_interval, uint32 cpu_freq,
	uint32 sync_time, uint32 show_skip_time)
{
	uint64 skipc_usec = 0;
	if (sync_time > 0) {
		skipc_usec = ((min_intr_interval - 1) / cpu_freq);
		if (skipc_usec > (uint64)sync_time) {
			(void)usleep((useconds_t)(skipc_usec - (uint64)sync_time));
		}
	}
	if (show_skip_time != 0) {
		static struct timeval prev_elaps;
		struct timeval result;
		struct timeval elaps;
		(void)gettimeofday(&elaps, NULL);
		cpuemu_timeval_sub(&elaps, &prev_elaps, &result);
		printf("skip-clock = "PRINT_FMT_UINT64" : %ld sec %ld usec sync_time=%u \n",
			skipc_usec, (long)result.tv_sec, (long)result.tv_usec, (unsigned int)sync_time);
		prev_elaps = elaps;
	}
}

std_bool osdep_supports_mapped_memory(void)
{
	return TRUE;
}

Std_ReturnType osdep_open_mapped_file(const char *path, OsdepMappedFile *mapped_file)
{
	struct stat statbuf;

	mapped_file->fd = open(path, O_RDWR);
	mapped_file->error_number = errno;
	if (mapped_file->fd < 0) {
		return STD_E_NOENT;
	}
	if (fstat(mapped_file->fd, &statbuf) < 0) {
		mapped_file->error_number = errno;
		return STD_E_INVALID;
	}
	mapped_file->file_size = (uint64)statbuf.st_size;
	mapped_file->address = NULL;
	return STD_E_OK;
}

Std_ReturnType osdep_map_open_file(OsdepMappedFile *mapped_file, uint32 length)
{
	mapped_file->address = mmap(NULL, length, PROT_READ | PROT_WRITE,
		MAP_SHARED, mapped_file->fd, 0);
	if (mapped_file->address == MAP_FAILED) {
		mapped_file->error_number = errno;
		return STD_E_INVALID;
	}
	return STD_E_OK;
}
