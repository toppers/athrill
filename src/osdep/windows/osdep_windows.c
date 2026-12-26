#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>

#include "osdep.h"
#include "cpu.h"
#include "std_device_ops.h"
#include "cpuemu_ops.h"

void osdep_install_terminate_handler(void (*cleanup)(void))
{
	(void)cleanup;
}

void osdep_terminate_from_main_loop(void)
{
}

void osdep_handle_terminate_request(void)
{
}

static SRWLOCK console_mode_lock = SRWLOCK_INIT;
static HANDLE console_input_handle;
static DWORD console_saved_mode;
static std_bool console_mode_active;
static HANDLE console_output_handle;
static DWORD console_output_saved_mode;
static std_bool console_output_mode_active;

#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif

static BOOL WINAPI osdep_console_input_ctrl_handler(DWORD event)
{
	(void)event;
	osdep_console_input_restore();
	/* Let the existing handlers or the Windows default handler stop Athrill. */
	return FALSE;
}

static std_bool osdep_console_input_set_mode(void)
{
	DWORD mode;
	int fd = _fileno(stdin);

	if (!_isatty(fd)) {
		return FALSE;
	}
	console_input_handle = (HANDLE)_get_osfhandle(fd);
	if (!GetConsoleMode(console_input_handle, &console_saved_mode)) {
		return FALSE;
	}
	if (atexit(osdep_console_input_restore) != 0) {
		return FALSE;
	}
	if (!SetConsoleCtrlHandler(osdep_console_input_ctrl_handler, TRUE)) {
		return FALSE;
	}
	mode = console_saved_mode & ~(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT);
	mode |= ENABLE_PROCESSED_INPUT | ENABLE_VIRTUAL_TERMINAL_INPUT;
	if (!SetConsoleMode(console_input_handle, mode)) {
		(void)SetConsoleCtrlHandler(osdep_console_input_ctrl_handler, FALSE);
		return FALSE;
	}
	return TRUE;
}

/*
 * The guest's shell redraws its line with escape sequences (ESC[K, cursor
 * moves). Windows Terminal always interprets them; the classic console host
 * does so only with virtual terminal processing on the output. Output that
 * is not a console (a file, a pipe) is left alone.
 */
static void osdep_console_output_set_mode(void)
{
	DWORD mode;

	console_output_handle = GetStdHandle(STD_OUTPUT_HANDLE);
	if (console_output_handle == NULL || console_output_handle == INVALID_HANDLE_VALUE) {
		return;
	}
	if (!GetConsoleMode(console_output_handle, &console_output_saved_mode)) {
		return;
	}
	mode = console_output_saved_mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING;
	if (mode == console_output_saved_mode) {
		return;
	}
	if (SetConsoleMode(console_output_handle, mode)) {
		console_output_mode_active = TRUE;
	}
}

std_bool osdep_console_input_open(void)
{
	std_bool active;

	AcquireSRWLockExclusive(&console_mode_lock);
	console_mode_active = osdep_console_input_set_mode();
	if (console_mode_active) {
		osdep_console_output_set_mode();
	}
	active = console_mode_active;
	ReleaseSRWLockExclusive(&console_mode_lock);
	return active;
}

uint32 osdep_console_input_read(uint8 *data, uint32 size)
{
	DWORD count;

	if (!ReadFile(console_input_handle, data, size, &count, NULL)) {
		return 0U;
	}
	return (uint32)count;
}

void osdep_console_input_restore(void)
{
	AcquireSRWLockExclusive(&console_mode_lock);
	if (console_mode_active) {
		(void)SetConsoleMode(console_input_handle, console_saved_mode);
		console_mode_active = FALSE;
	}
	if (console_output_mode_active) {
		(void)SetConsoleMode(console_output_handle, console_output_saved_mode);
		console_output_mode_active = FALSE;
	}
	ReleaseSRWLockExclusive(&console_mode_lock);
}

void osdep_elaps_reset(struct DeviceClockType *clock)
{
	(void)clock;
}

void osdep_elaps_start(struct DeviceClockType *clock)
{
	(void)clock;
}

void osdep_elaps_end(struct DeviceClockType *clock)
{
	(void)clock;
}

void osdep_elaps_copy(const struct DeviceClockType *clock, struct CpuEmuElapsType *elaps)
{
	(void)clock;
	(void)elaps;
}

/* Windows has no wait or report for skipped clocks. */
void osdep_sync_skipped_clock(uint64 skipc_usec, uint32 sync_time, uint32 show_skip_time)
{
	(void)skipc_usec;
	(void)sync_time;
	(void)show_skip_time;
}

std_bool osdep_supports_mapped_memory(void)
{
	return FALSE;
}

Std_ReturnType osdep_open_mapped_file(const char *path, OsdepMappedFile *mapped_file)
{
	(void)path;
	(void)mapped_file;
	return STD_E_INVALID;
}

Std_ReturnType osdep_map_open_file(OsdepMappedFile *mapped_file, uint32 length)
{
	(void)mapped_file;
	(void)length;
	return STD_E_INVALID;
}
