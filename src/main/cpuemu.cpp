#include <chrono>
#include <iomanip>
#include <iostream>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <thread>

#include "machine/athrill_machine.h"
#include "console_input.h"
#include "console_input_buffer.h"
#include "target_console_input.h"

extern "C" {
#include "cpu.h"
#include "bus.h"
#include "cpuemu_ops.h"
#include "hakoniwa/athrill_hakoniwa.h"
#include "bus.h"
#include "std_device_ops.h"
#include "std_cpu_ops.h"
#include "dbg_log.h"
#include "cpu_control/dbg_cpu_control.h"
#include "cpu_control/dbg_cpu_thread_control.h"
#include "cpu_control/dbg_cpu_callback.h"
#include "elf_section.h"
#include "symbol_ops.h"
#include "token.h"
#include "file.h"
#include "osdep.h"
#include "target/target_os_api.h"
#include "option/option.h"
#include "shared_library.h"
#include "athrill_device.h"
#include "assert.h"
#include "athrill_exdev_header.h"
#include "athrill_host_function_internal.h"
#include "athrill_idle_spin_halt.h"
}

Std_ReturnType cpuemu_symbol_set(void)
{
	const MachineProgram *program = athrill_current_program();
	const auto *sections = program->sections;
	SymbolState *symbols = program->symbols;
	uint32 i;
	uint32 num;
	Std_ReturnType err;
	DbgSymbolType sym;
	ElfSymbolType elfsym;
	std_bool disable_underscore = FALSE;

	(void)cpuemu_get_devcfg_value("DISABLE_SYMBOL_UNDERSCORE", (uint32*)&disable_underscore);


	err = elfsym_get_symbol_num_from(sections, &num);
	if (err != STD_E_OK) {
		return err;
	}

	for (i = 0; i < num; i++) {
		err = elfsym_get_symbol_from(sections, i, &elfsym);
		if (err != STD_E_OK) {
			return err;
		}
		sym.name = (char *)symbol_registered_name(elfsym.name, disable_underscore != FALSE);
		sym.addr = elfsym.addr;
		sym.size = elfsym.size;
		switch (elfsym.type) {
		case SYMBOL_TYPE_OBJECT:
			if (symbol_gl_add_from(symbols, &sym) < 0) {
				return STD_E_INVALID;
			}
			break;
		case SYMBOL_TYPE_FUNC:
			if (symbol_func_add_from(symbols, &sym) < 0) {
				return STD_E_INVALID;
			}
			break;
		case SYMBOL_TYPE_NOTYPE:
			if (sym.name[0] != '$') {
				if (symbol_gl_add_from(symbols, &sym) < 0) {
					return STD_E_INVALID;
				}
				if (symbol_func_add_from(symbols, &sym) < 0) {
					return STD_E_INVALID;
				}
			}
			break;
		default:
			//printf("undefined symbol:%s type:0x%x\n", sym.name, elfsym.type);
			break;
		}

	}

	return STD_E_OK;
}

int cpu_config_get_core_id_num(void)
{
	return (int)virtual_cpu.core_id_num;
}

void cpuemu_init(void *(*cpu_run)(void *), void *opt)
{
	auto &machine = AthrillMachine::current();
	auto &device_clock = machine.clock.device_clock;
	CmdOptionType *copt = (CmdOptionType*)opt;
	CoreIdType i;
	if (machine.is_process()) {
		dbg_log_init((char*)"./log.txt");
	}
	if (copt->core_id_num > 0) {
		virtual_cpu.core_id_num = copt->core_id_num;
	}
	else {
		virtual_cpu.core_id_num = CPU_CONFIG_CORE_NUM;
	}
	osdep_elaps_reset(&device_clock);

	cpu_init();
	athrill_idle_spin_halt_init();
	if (athrill_host_function_init() != STD_E_OK) {
		std::cerr << "ERROR: host-function initialisation failed\n";
		exit(1);
	}
	device_init(&virtual_cpu, &device_clock);
	if (machine.is_process()) {
		cputhr_control_init();
		cpuctrl_init();
	}
	if (cpu_run != NULL) {
		machine.config.is_cui_mode = TRUE;
		for (i = 0; i < cpu_config_get_core_id_num(); i++) {
			dbg_cpu_debug_mode_set(i, TRUE);
		}
		cputhr_control_start(cpu_run);
	}
	else {
		machine.config.is_cui_mode = FALSE;
	}
#ifdef EXDEV_ENABLE
	if (machine.is_process()) {
		device_init_athrill_device();
	}
#endif /* EXDEV_ENABLE */
	return;
}

uint64 cpuemu_get_cpu_end_clock(void)
{
	return AthrillMachine::current().clock.get_end_clock();
}
void cpuemu_set_cpu_end_clock(uint64 clock)
{
	AthrillMachine::current().clock.set_end_clock(clock);
}

void cpuemu_set_entry_addr(AthrillAddrType entry_addr)
{
	AthrillMachine::current().clock.entry_addr = entry_addr;
}

void cpuemu_reset(void)
{
	auto &clock = AthrillMachine::current().clock;
	auto &device_clock = clock.device_clock;
	osdep_elaps_reset(&device_clock);
	clock.reset_cores();
	console_input_reset(&clock.console_input);
	cpu_init();
	device_reset(&virtual_cpu, &device_clock);
	for (CoreIdType i = 0; i < virtual_cpu.core_id_num; i++) {
		cpu_set_core_pc(i, clock.entry_addr);
	}
}

void cpuemu_get_elaps(CpuEmuElapsType *elaps)
{
	auto &device_clock = AthrillMachine::current().clock.device_clock;
	int core_id;
	elaps->core_id_num = cpu_config_get_core_id_num();
	elaps->total_clocks = device_clock.clock;
	elaps->intr_clocks = device_clock.intclock;
	osdep_elaps_copy(&device_clock, elaps);
	for (core_id = 0; core_id < elaps->core_id_num; core_id++) {
		elaps->cpu_clocks[core_id] = virtual_cpu.cores[core_id].elaps;
	}
	return;
}

void cpuemu_start_elaps(void)
{
	osdep_elaps_start(&AthrillMachine::current().clock.device_clock);
}

void cpuemu_end_elaps(void)
{
	osdep_elaps_end(&AthrillMachine::current().clock.device_clock);
}

uint32 cpuemu_get_retaddr(CoreIdType core_id)
{
	return cpu_get_return_addr((const TargetCoreType *)&virtual_cpu.cores[core_id]);
}

Std_ReturnType cpuemu_get_addr_pointer(AthrillAddrType addr, uint8 **data)
{
	return bus_get_pointer(CPU_CONFIG_CORE_ID_0, addr, data);
}


void cpuemu_get_register(CoreIdType core_id, TargetCoreType *cpu)
{
	*cpu = virtual_cpu.cores[core_id].core;
	return;
}

void MachineConfig::set_debug_romdata()
{
	uint32 param_num;
	uint32 i;
	Std_ReturnType err;
	char *rom_variable_name;
	char parameter[4096];

	err = get_devcfg_value("DEBUG_ROM_DEFINE_NUM", &param_num);
	if (err != STD_E_OK) {
		return;
	}
	std::cout << "rom_param_num=" << param_num << '\n';
	for (i = 0; i < param_num; i++) {
		snprintf(parameter, sizeof(parameter), "DEBUG_ROM_DEFINE_%d", i);
		err = get_devcfg_string(parameter, &rom_variable_name);
		if (err != STD_E_OK) {
			std::cout << "not found param=" << parameter << '\n';
			return;
		}
		err = token_split_with_delimiter(&rom_parameter_tokens, (uint8*)rom_variable_name, strlen(rom_variable_name), '=');
		if (err != STD_E_OK) {
			std::cout << "can not get param value=" << rom_variable_name << '\n';
			return;
		}
		std::cout << "ROM:redefine " << rom_parameter_tokens.array[0].body.str.str
			<< " = " << rom_parameter_tokens.array[1].body.dec.value << '\n';
		{
			int ret;
			char *gl_name = (char*)rom_parameter_tokens.array[0].body.str.str;
			uint32 gl_len = strlen(gl_name);
			AthrillAddrType addr;
			uint32 size;
			uint8* datap;
			ret = symbol_get_gl(gl_name, gl_len, &addr, &size);
			if (ret < 0) {
				std::cout << "can not found global variable=" << gl_name << '\n';
				return;
			}
			err = bus_get_pointer(0U, addr, &datap);
			if (err != 0) {
				std::cout << "can not found memory pointer=" << gl_name << '\n';
				return;
			}
			switch (size) {
			case 1:
				*((uint8*)datap) = (uint8)rom_parameter_tokens.array[1].body.dec.value;
				break;
			case 2:
				*((uint16*)datap) = (uint16)rom_parameter_tokens.array[1].body.dec.value;
				break;
			case 4:
				*((uint32*)datap) = (uint32)rom_parameter_tokens.array[1].body.dec.value;
				break;
			default:
				std::cout << "can not set pointer because gl_size(" << gl_name << ':' << size << ") > 4\n";
				break;
			}
		}
	}
	return;
}


/*
 * Batched execution (background mode, one core, targets that opt in).
 *
 * Devices report in min_intr_interval how many clocks remain until their
 * next event, and Hakoniwa caps it at its world-time limit. Until then the
 * devices need no tick, so after the first instruction of a clock the CPU
 * runs further instructions, one clock each, without device ticks. The
 * batch ends early when the CPU halts or touches a device (an access can
 * move a device event, e.g. a new mtimecmp); devices bring their state up
 * to the current clock on access. Result: the same clocks and events as
 * one tick per clock, with fewer ticks.
 */
#ifndef ATHRILL_TARGET_BATCH_CLOCKS
#define ATHRILL_TARGET_BATCH_CLOCKS 1U
#endif
#ifndef ATHRILL_TARGET_CPU_CONTEXT
static inline Std_ReturnType cpu_supply_clock_for(CpuType *, CoreIdType id)
{
	return cpu_supply_clock(id);
}
#if ATHRILL_TARGET_BATCH_CLOCKS > 1
static inline Std_ReturnType cpu_supply_clocks_for(CpuType *, CoreIdType id, uint64 limit, uint64 *clock, uint64 *executed)
{
	return cpu_supply_clocks(id, limit, clock, executed);
}
#endif
#endif

/* The clocks until the next device event, the end of the run or the longest batch */
uint64 MachineClock::batch_budget() const
{
	const uint64 remaining = end_clock - device_clock.clock;
	uint64 budget = max_batch_clocks;

	if (device_clock.min_intr_interval < budget) {
		budget = device_clock.min_intr_interval;
	}
	if (remaining < budget) {
		budget = remaining;
	}
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	/* Without a next event min_intr_interval does not have the shared time's limit. */
	if ((time_gate != nullptr) && ((time_gate_clock - device_clock.clock) < budget)) {
		budget = time_gate_clock - device_clock.clock;
	}
#endif
	return budget;
}

#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
/*
 * Before anything happens at the current clock, in the devices or in the CPU: waits when the clock is past the time that
 * all machines share. Then what the others did up to that time is complete.
 */
void MachineClock::wait_for_shared_time(const CpuClock &cpu_clock)
{
	while (device_clock.clock >= time_gate_clock) {
		if (stop_requested.load(std::memory_order_relaxed)) {
			time_gate_clock = device_clock.clock + 1U;
			return;
		}
		time_gate_clock = cpu_clock.first_clock_at(time_gate(time_gate_context, cpu_clock.time_of(device_clock.clock)));
	}
}

/* After the devices have told their next event: a skip goes no further than the shared time either. */
void MachineClock::limit_to_shared_time()
{
	if ((device_clock.min_intr_interval != DEVICE_CLOCK_MAX_INTERVAL)
		&& ((time_gate_clock - device_clock.clock) < device_clock.min_intr_interval)) {
		device_clock.min_intr_interval = time_gate_clock - device_clock.clock;
	}
}
#endif

/* A core that cannot go on ends its machine. */
void MachineClock::stop_cpu(CpuType &cpu, CoreIdType id)
{
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	if (!is_process()) {
		printf("CPU(pc=0x%" ATHRILL_ADDR_HEX_FORMAT ") Exception!!\n", cpu_get_pc(&cpu.cores[id].core));
		failed = true;
		return;
	}
#endif
	std::cout << "CPU(pc=0x" << std::hex << cpu_get_pc(&cpu.cores[id].core) << std::dec << ") Exception!!\n";
	fflush(stdout);
	exit(1);
}

std_bool MachineClock::run_batch(CpuType &cpu)
{
#if ATHRILL_TARGET_BATCH_CLOCKS > 1
	const uint64 budget = batch_budget();
	uint64 n;

	if (budget > 1U) {
		if ((cpu_supply_clocks_for(&cpu, 0, budget - 1U, &device_clock.clock, &n) != STD_E_OK)
			&& (cpu_illegal_access(0) == FALSE)) {
			stop_cpu(cpu, 0);
			return FALSE;
		}
	}
	/*
	 * A CPU that halted inside the batch is reported as running: the next
	 * clock ticks the devices first, and only then is a skip computed from
	 * fresh device intervals.
	 */
	return FALSE;
#else
	return FALSE;
#endif
}

/*
 * The same for several cores, when the target can run them in the order of
 * their clocks: from the first instruction of the clock on, without a tick.
 * TRUE: all of them are halted.
 */
#ifdef ATHRILL_TARGET_MULTI_CORE_BATCH
#ifndef ATHRILL_TARGET_CORE_ROUND_CLOCKS
#define ATHRILL_TARGET_CORE_ROUND_CLOCKS ATHRILL_TARGET_BATCH_CLOCKS
#endif
static Std_ReturnType run_core(CoreIdType id, uint64 max_clocks, uint64 order_limit, uint64 *clock, uint64 *executed,
	CpuBatchEndType *end)
{
	cpu_set_current_core(id);
	return cpu_supply_clocks_in_order(id, max_clocks, order_limit, clock, executed, end);
}

std_bool MachineClock::run_round(CpuType &cpu)
{
	static const AthrillCoreSchedulerOps ops = { run_core, cpu_is_halt, cpu_is_woken };
	const uint64 budget = batch_budget();
	std_bool halted = FALSE;
	CoreIdType id = 0U;

	scheduler.core_num = cpu.core_id_num;
	if ((athrill_core_scheduler_round(&scheduler, &ops, (budget > 1U) ? budget : 1U, &device_clock.clock, &halted, &id)
			!= STD_E_OK) && (cpu_illegal_access(id) == FALSE)) {
		stop_cpu(cpu, id);
		return TRUE;
	}
	return halted;
}

#ifdef ATHRILL_ENABLE_PARALLEL_CORES
/* DEBUG_FUNC_PARALLEL_CORES 1 */
void MachineClock::start_parallel_cores(const CpuType &cpu)
{
	static const AthrillCoreParallelOps ops = { { run_core, cpu_is_halt, cpu_is_woken }, cpu_supply_clocks_in_parallel };

	parallel = athrill_core_parallel_create(cpu.core_id_num, &ops);
	if (parallel == nullptr) {
		std::cout << "ERROR: cannot start a thread for each core\n";
		exit(1);
	}
	cpu_prepare_parallel();
	fprintf(stderr, "INFO: %u cores in threads of their own: two runs are not the same\n", cpu.core_id_num);
}

std_bool MachineClock::run_parallel_round(CpuType &cpu)
{
	const uint64 budget = batch_budget();
	std_bool halted = FALSE;
	CoreIdType id = 0U;

	scheduler.core_num = cpu.core_id_num;
	if ((athrill_core_parallel_round(parallel, &scheduler, (budget > 1U) ? budget : 1U, &device_clock.clock, &halted, &id)
			!= STD_E_OK) && (cpu_illegal_access(id) == FALSE)) {
		stop_cpu(cpu, id);
		return TRUE;
	}
	return halted;
}
#endif
#endif

// Let the devices and the time gates run before the CPU takes its next step.
static inline std_bool cpuemu_thread_run_nodbg(MachineClock &clock, CpuType &cpu, const CpuClock &cpu_clock,
	int core_id_num, const DbgCpuCallbackFuncEnableType &, SymbolState *)
{
	auto &device_clock = clock.device_clock;
	std_bool is_halt;
	CoreIdType i = 0;
	Std_ReturnType err;

#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	if (clock.has_time_gate()) {
		clock.wait_for_shared_time(cpu_clock);
	}
#endif
	if (clock.console_pending.pending()) {
		clock.console_pending.drain(&clock.console_input, device_clock.clock);
	}
	/**
	 * デバイス実行実行
	 */
#ifdef EXDEV_ENABLE
	if (clock.is_process()) {
		device_supply_clock_athrill_device();
	}
#endif /* EXDEV_ENABLE */
	device_supply_clock(&device_clock);
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	if (device_clock.target_device->failed) {
		clock.failed = true;
		return TRUE;
	}
	if (clock.has_time_gate()) {
		clock.limit_to_shared_time();
	}
#endif
	if (clock.is_process() && athrill_hakoniwa_stage(device_clock.clock, cpu_clock,
		&device_clock.min_intr_interval) == FALSE) {
		return TRUE;
	}

#ifdef ATHRILL_TARGET_MULTI_CORE_BATCH
	if ((core_id_num > 1) && (clock.max_batch_clocks > 1U)) {
#ifdef ATHRILL_ENABLE_PARALLEL_CORES
		is_halt = (clock.parallel != nullptr) ? clock.run_parallel_round(cpu) : clock.run_round(cpu);
#else
		is_halt = clock.run_round(cpu);
#endif
		device_clock.is_halt = is_halt;
		return is_halt;
	}
#endif

	/**
	 * CPU 実行
	 */
	is_halt = TRUE;
	/* TODO: The single-CPU optimisation was never active because its guard was misspelled. */
	for (i = 0; i < core_id_num; i++) {
		cpu.current_core = &cpu.cores[i];

		err = cpu_supply_clock_for(&cpu, i);
		if ((err != STD_E_OK) && (cpu_illegal_access(i) == FALSE)) {
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
			if (!clock.is_process()) {
				printf("CPU(pc=0x%" ATHRILL_ADDR_HEX_FORMAT ") Exception!!\n", cpu_get_pc(&cpu.cores[i].core));
				clock.failed = true;
				return TRUE;
			}
#endif
			std::cout << "CPU(pc=0x" << std::hex << cpu_get_pc(&cpu.cores[i].core) << std::dec << ") Exception!!\n";
			fflush(stdout);
			exit(1);
		}
		/**
		 * CPU 実行完了通知
		 */
		if (cpu.cores[i].core.is_halt != TRUE) {
			is_halt = FALSE;
		}
	}
	if ((is_halt == FALSE) && (core_id_num == 1) && (clock.max_batch_clocks > 1U)) {
		is_halt = clock.run_batch(cpu);
	}
	device_clock.is_halt = is_halt;
	return is_halt;
}
// Give the debugger a chance to stop each core before it runs.
static inline std_bool cpuemu_thread_run_dbg(MachineClock &clock, CpuType &cpu, const CpuClock &cpu_clock,
	int core_id_num, const DbgCpuCallbackFuncEnableType &debug_options, SymbolState *symbols)
{
	auto &device_clock = clock.device_clock;
	std_bool is_halt;
	CoreIdType i;
	Std_ReturnType err;


	/**
	 * デバイス実行実行
	 */
#ifdef EXDEV_ENABLE
	device_supply_clock_athrill_device();
#endif /* EXDEV_ENABLE */
	device_supply_clock(&device_clock);
	if (athrill_hakoniwa_stage(device_clock.clock, cpu_clock,
		&device_clock.min_intr_interval) == FALSE) {
		return TRUE;
	}

	/**
	 * CPU 実行
	 */
	is_halt = TRUE;
	for (i = 0; i < core_id_num; i++) {
		cpu.current_core = &cpu.cores[i];

		/*
		 * バスのアクセスログをクリアする
		 */
		bus_access_set_log(BUS_ACCESS_TYPE_NONE, 8U, 0, 0);

		/**
		 * CPU 実行開始通知
		 */
		dbg_cpu_callback_start_from(symbols, cpu_get_pc(&cpu.cores[i].core), cpu_get_sp(&cpu.cores[i].core));

		dbg_notify_cpu_clock_supply_start_from(symbols, &cpu.cores[i].core);

		err = cpu_supply_clock_for(&cpu, i);
		if ((err != STD_E_OK) && (cpu_illegal_access(i) == FALSE)) {
			std::cout << "CPU(pc=0x" << std::hex << cpu_get_pc(&cpu.cores[i].core) << std::dec << ") Exception!!\n";
			fflush(stdout);
			cpuctrl_set_force_break();
		}
		/**
		 * CPU 実行完了通知
		 */
		dbg_notify_cpu_clock_supply_end_from(symbols, &cpu.cores[i].core, &debug_options);

		if (cpu.cores[i].core.is_halt != TRUE) {
			is_halt = FALSE;
		}
	}
	device_clock.is_halt = is_halt;
	return is_halt;
}


/*
 * Optionally keep pace with wall-clock time and report the skipped clocks
 * before the main loop jumps to the next device interrupt.
 */
static void cpuemu_sync_skipped_clock(const DeviceClockType &device_clock, const CpuClock &cpu_clock,
	uint32 sync_time, uint32 show_skip_time)
{
	uint64 skipc_usec = 0U;
	if (sync_time > 0U) {
		skipc_usec = cpu_clock.usec_of(device_clock.min_intr_interval - 1U);
	}
	osdep_sync_skipped_clock(skipc_usec, sync_time, show_skip_time);
}

/*
 * Real-time pacing (DEBUG_FUNC_REAL_TIME 1): simulated time must not run
 * ahead of wall-clock time. After every millisecond of simulated time, and
 * after a clock skip, the two are compared and the lead is slept off. A run
 * that is slower than real time is not affected. Simulated results do not
 * change; only inputs from outside (e.g. a TCP UART) arrive at other
 * simulated times.
 */
void MachineClock::pace_real_time(uint64 clock, const CpuClock &cpu_clock)
{
	if (clock < real_time_next_clock) {
		return;
	}
	const uint64 simulated_usec = cpu_clock.usec_of(clock - timing_base);
	const uint64 wall_usec = (uint64)std::chrono::duration_cast<std::chrono::microseconds>(
		std::chrono::steady_clock::now() - real_time_start).count();
	if (simulated_usec > wall_usec) {
		std::this_thread::sleep_for(std::chrono::microseconds(simulated_usec - wall_usec));
	}
	real_time_next_clock = clock + cpu_clock.first_clock_at_usec(1000U);
}

/*
 * Progress report (DEBUG_FUNC_PROGRESS_MSEC n): every n milliseconds of
 * simulated time, and at the first step after a skip past such a point, one
 * line on stderr gives the clock, the simulated time and the wall time since
 * the CPU loop started, for a front end to show the virtual time and the
 * real-time factor. It only writes; simulated results do not change.
 */
void MachineClock::report_progress(uint64 clock, const CpuClock &cpu_clock)
{
	if (clock < progress_next_clock) {
		return;
	}
	const uint64 simulated_usec = cpu_clock.usec_of(clock - timing_base);
	const uint64 wall_usec = (uint64)std::chrono::duration_cast<std::chrono::microseconds>(
		std::chrono::steady_clock::now() - real_time_start).count();
	fprintf(stderr, "PROGRESS clock=%llu virtual_usec=%llu wall_usec=%llu\n",
		(unsigned long long)clock, (unsigned long long)simulated_usec, (unsigned long long)wall_usec);
	fflush(stderr);
	const uint64 period = cpu_clock.first_clock_at_usec(progress_msec * 1000ULL);
	progress_next_clock = clock - ((clock - timing_base) % period) + period;
}

/*
 * Cleans up the external devices before exit(): exit() destroys the static
 * objects of the device libraries before the atexit() cleanup would run.
 */
static void cpuemu_exit_with_cleanup(int status)
{
#ifdef EXDEV_ENABLE
	athrill_device_cleanup();
#endif /* EXDEV_ENABLE */
	exit(status);
}

template <std_bool (*step)(MachineClock &, CpuType &, const CpuClock &, int,
	const DbgCpuCallbackFuncEnableType &, SymbolState *)>
static void cpuemu_run(MachineClock &clock, CpuType &cpu, int core_id_num,
	const DbgCpuCallbackFuncEnableType &debug_options, SymbolState *symbols);

static void configure_cpu(MachineClock &clock, MachineConfig &config, CpuType &cpu, int core_id_num)
{
	auto &device_clock = clock.device_clock;
	auto &debug_options = config.debug_options;
#ifndef ATHRILL_ENABLE_PARALLEL_CORES
	(void)cpu;
#endif
	int core_id;

	debug_options.enable_bt = TRUE;
	debug_options.enable_ft = TRUE;
	debug_options.enable_watch = TRUE;
	debug_options.enable_prof = TRUE;
	debug_options.enable_sync_time = FALSE;
	debug_options.reset_pc = clock.entry_addr;
	device_clock.enable_skip = FALSE;

	(void)config.get_devcfg_value("DEBUG_FUNC_ENABLE_BT", &debug_options.enable_bt);
	(void)config.get_devcfg_value("DEBUG_FUNC_ENABLE_FT", &debug_options.enable_ft);
	(void)config.get_devcfg_value("DEBUG_FUNC_ENABLE_PROF", &debug_options.enable_prof);
	(void)config.get_devcfg_value("DEBUG_FUNC_ENABLE_WATCH", &debug_options.enable_watch);
	(void)config.get_devcfg_value("DEBUG_FUNC_ENABLE_SYNC_TIME", &debug_options.enable_sync_time);
	(void)config.get_devcfg_value("DEBUG_FUNC_SHOW_SKIP_TIME", &debug_options.show_skip_time);
	(void)config.get_devcfg_value_hex("DEBUG_FUNC_RESET_PC", &debug_options.reset_pc);
	for (core_id = 0; core_id < core_id_num; core_id++) {
		cpu_set_core_pc(core_id, debug_options.reset_pc);
	}

	(void)config.get_devcfg_value("DEBUG_FUNC_ENABLE_SKIP_CLOCK", (uint32*)&device_clock.enable_skip);
	(void)config.get_devcfg_value("DEBUG_FUNC_REAL_TIME", &clock.real_time);
	(void)config.get_devcfg_value("DEBUG_FUNC_PROGRESS_MSEC", &clock.progress_msec);
#ifdef ATHRILL_TARGET_MULTI_CORE_BATCH
	/* With several cores this is also how late one may see what another one writes. */
	if (core_id_num > 1) {
		clock.max_batch_clocks = ATHRILL_TARGET_CORE_ROUND_CLOCKS;
	}
#endif
	/* 1 = one device tick per clock (the reference behaviour for comparisons). */
	(void)config.get_devcfg_value("DEBUG_FUNC_MAX_BATCH_CLOCKS", &clock.max_batch_clocks);
	if ((clock.max_batch_clocks == 0U) || (clock.max_batch_clocks > ATHRILL_TARGET_BATCH_CLOCKS)) {
		clock.max_batch_clocks = ATHRILL_TARGET_BATCH_CLOCKS;
	}
#ifdef ATHRILL_ENABLE_PARALLEL_CORES
	uint32 parallel_cores = 0U;

	(void)config.get_devcfg_value("DEBUG_FUNC_PARALLEL_CORES", &parallel_cores);
	if ((parallel_cores == 1U) && (core_id_num > 1) && (clock.max_batch_clocks > 1U) && (config.is_cui_mode == FALSE)) {
		clock.start_parallel_cores(cpu);
	}
	else if (parallel_cores != 0U) {
		fprintf(stderr, "WARNING: DEBUG_FUNC_PARALLEL_CORES is for several cores without the debugger: not used\n");
	}
#endif
	config.set_debug_romdata();
}

void MachineClock::state(CpuType &cpu, const AthrillStateIo *io)
{
	auto *device = &device_clock;
	const uint64 now = ATHRILL_STATE_U64(io, device, clock);
	ATHRILL_STATE_U64(io, device, intclock);
	ATHRILL_STATE_U64(io, device, min_intr_interval);
	ATHRILL_STATE_BOOL(io, device, can_skip_clock);
	ATHRILL_STATE_BOOL(io, device, is_halt);
	for (uint32 i = 0; i < cpu.core_id_num; i++) {
		ATHRILL_STATE_U64(io, &cpu.cores[i], elaps);
	}
	uint32 count = ATHRILL_STATE_U32(io, &scheduler, core_num, ATHRILL_CORE_SCHEDULER_CORES_MAX);
	if (count != 0U && count != cpu.core_id_num) {
		io->refuse(io->context, "wrong scheduler core count");
	}
	for (uint32 i = 0; i < count; i++) {
		ATHRILL_STATE_U64(io, &scheduler, next[i]);
		ATHRILL_STATE_BOOL(io, &scheduler, sleeps[i]);
		ATHRILL_STATE_BOOL(io, &scheduler, waits[i]);
	}
	if (io->mode == ATHRILL_STATE_CHECK && now >= end_clock) {
		io->refuse(io->context, "end clock must be after the restored clock");
	}
	if (io->mode == ATHRILL_STATE_LOAD) {
		timing_base = now;
		real_time_next_clock = now;
		progress_next_clock = now;
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
		time_gate_clock = now;
#endif
	}
}

void AthrillMachine::configure_before_run()
{
	configure_cpu(clock, config, cpu(), cpu().core_id_num);
	clock.configured = true;
}

void *cpuemu_thread_run(void* arg)
{
	auto &machine = AthrillMachine::current();
	auto &cpu = machine.cpu();
	const int core_id_num = (int)cpu.core_id_num;
	auto &clock = machine.clock;
	auto &config = machine.config;
	auto &debug_options = config.debug_options;
	if (!clock.configured) {
		machine.configure_before_run();
	}

	/*
	 * SIGTERM is handled here, between two steps, so that the external
	 * devices are never cleaned up while this loop is still using them.
	 */
	if (machine.is_process()) {
		osdep_terminate_from_main_loop();
	}
	if (machine.is_process() && config.is_cui_mode == FALSE) {
		uint32 console_stdin = 1U;

		(void)config.get_devcfg_value("DEVICE_CONFIG_CONSOLE_STDIN", &console_stdin);
		if ((console_stdin != 0U) && (target_console_input_supported() == TRUE)) {
			clock.console_pending.start_process();
		}
	}
#if defined(ATHRILL_ENABLE_MULTI_INSTANCE) && !defined(_WIN32)
	if (!machine.is_process() && clock.console_stdio && target_console_input_supported() == TRUE) {
		clock.console_pending.start_group(machine.console_endpoint());
	}
#endif
	if (config.is_cui_mode == TRUE) {
		cpuemu_run<cpuemu_thread_run_dbg>(clock, cpu, core_id_num, debug_options, machine.program()->symbols);
	}
	else {
		cpuemu_run<cpuemu_thread_run_nodbg>(clock, cpu, core_id_num, debug_options, machine.program()->symbols);
	}
#if defined(ATHRILL_ENABLE_MULTI_INSTANCE) && !defined(_WIN32)
	if (!machine.is_process() && clock.console_stdio) {
		clock.console_pending.stop_group();
	}
#endif
	return NULL;
}

// Use one clock for the whole run so all steps use the same frequency.
template <std_bool (*step)(MachineClock &, CpuType &, const CpuClock &, int,
	const DbgCpuCallbackFuncEnableType &, SymbolState *)>
static void cpuemu_run(MachineClock &clock, CpuType &cpu, int core_id_num,
	const DbgCpuCallbackFuncEnableType &debug_options, SymbolState *symbols)
{
	const CpuClock cpu_clock(cpu.cpu_freq);
	auto &device_clock = clock.device_clock;
	const uint64 end_clock = clock.get_end_clock();
	uint64 *clockp = &device_clock.clock;
	const std_bool enable_skip = device_clock.enable_skip;

	clock.start_timing();
	while (TRUE) {
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
		if (!clock.is_process()) {
			if (*clockp >= end_clock || clock.failed || clock.stop_requested.load(std::memory_order_relaxed)) {
				return;
			}
		}
#endif
		if ((*clockp)>= end_clock) {
			osdep_console_input_restore();
			dbg_log_sync();
			athrill_hakoniwa_finalize();
			std::cout << "EXIT for timeout(" << device_clock.clock << ").\n";
			fflush(stdout);
			cpuemu_exit_with_cleanup(1);
		}
		if (clock.is_process()) {
			osdep_handle_terminate_request();
		}
		const std_bool is_halt = step(clock, cpu, cpu_clock, core_id_num, debug_options, symbols);

		if ((enable_skip == TRUE) && (is_halt == TRUE)
				&& (device_clock.can_skip_clock == TRUE)
				&& (device_clock.min_intr_interval != DEVICE_CLOCK_MAX_INTERVAL)) {
			/*
			 * CPU is halted: jump to the next device interrupt.
			 */
			cpuemu_sync_skipped_clock(device_clock, cpu_clock, debug_options.enable_sync_time,
				clock.is_process() ? debug_options.show_skip_time : 0U);
			device_clock.clock += device_clock.min_intr_interval;
		}
		else {
			device_clock.clock += 1U;
		}
		if (clock.real_time != 0U) {
			clock.pace_real_time(device_clock.clock, cpu_clock);
		}
		if (clock.progress_msec != 0U) {
			clock.report_progress(device_clock.clock, cpu_clock);
		}
	}
}

uint64 cpuemu_get_clock(void) { return AthrillMachine::current().clock.device_clock.clock; }
uint32 cpuemu_get_cpu_frequency(void) { return virtual_cpu.cpu_freq; }



static const TokenStringType fifo_tx_string = {
		2,
		{ 'T', 'X', '\0' },
};
static const TokenStringType fifo_rx_string = {
		2,
		{ 'R', 'X', '\0' },
};


Std_ReturnType MachineConfig::parse_fifopath(char *buffer, uint32 len)
{
	Std_ReturnType err;
	TokenContainerType token_container;

	err = token_split(&token_container, (uint8*)buffer, len);
	if (err != STD_E_OK) {
		goto errdone;
	}
	err = STD_E_INVALID;
	if (token_container.num != 2) {
		goto errdone;
	}
	if (token_container.array[0].type != TOKEN_TYPE_STRING) {
		goto errdone;
	}
	else if (token_container.array[1].type != TOKEN_TYPE_STRING) {
		goto errdone;
	}

	if (token_strcmp(&fifo_tx_string, &token_container.array[0].body.str) == TRUE) {
		if (fifo_paths.tx_path.len > 0) {
			std::cout << "ERROR: INVALID parameter number of TX >= 2\n";
			return STD_E_INVALID;
		}
		fifo_paths.tx_path = fifo_paths.folder_path;
		if (token_merge(&fifo_paths.tx_path, &token_container.array[1].body.str) == FALSE) {
			std::cout << "ERROR: INVALID filename is too long: " << token_container.array[1].body.str.str << '\n';
			return STD_E_INVALID;
		}
	}
	else if (token_strcmp(&fifo_rx_string, &token_container.array[0].body.str) == TRUE) {
		if (fifo_paths.rx_path.len > 0) {
			std::cout << "ERROR: INVALID parameter number of RX >= 2\n";
			return STD_E_INVALID;
		}
		fifo_paths.rx_path = fifo_paths.folder_path;
		if (token_merge(&fifo_paths.rx_path, &token_container.array[1].body.str) == FALSE) {
			std::cout << "ERROR: INVALID filename is too long: " << token_container.array[1].body.str.str << '\n';
			return STD_E_INVALID;
		}
	}

	return STD_E_OK;
errdone:
	std::cout << "ERROR: Invalid parameter. Format should b {TX|RX} <fifo name>\n";
	return err;
}

/*
 * 出力
 * ・fifoファイル配置フォルダパス
 * ・tx fifo ファイル配置パス
 * ・rx fifo ファイル配置パス
 */
Std_ReturnType MachineConfig::set_comm_fifocfg(const char* fifocfg)
{
	uint32 len;
	Std_ReturnType err;
	char buffer[4096];
	std_bool ret;

	ret = token_string_set(&fifo_config_file.filepath, fifocfg);
	if (ret == FALSE) {
		return STD_E_INVALID;
	}

	ret = file_ropen(&fifo_config_file);
	if (ret == FALSE) {
		return STD_E_NOENT;
	}

	//fifoファイル配置フォルダパス
	len = file_get_parent_folder_pathlen(fifocfg);
	memcpy(fifo_paths.folder_path.str, fifocfg, len);
	fifo_paths.folder_path.str[len] = '\0';
	fifo_paths.folder_path.len = len;

	err = STD_E_INVALID;
	//fifo ファイル配置パス取得(1回目)
	len = file_getline(&fifo_config_file, buffer, 4096);
	if (len > 0) {
		err = parse_fifopath(buffer, len);
		if (err != STD_E_OK) {
			goto errdone;
		}
	}
	else {
		std::cout << "ERROR: can not found data on " << fifocfg << "...\n";
		goto errdone;
	}

	//fifo ファイル配置パス取得(2回目)
	len = file_getline(&fifo_config_file, buffer, 4096);
	if (len > 0) {
		err = parse_fifopath(buffer, len);
		if (err != STD_E_OK) {
			goto errdone;
		}
	}
	else {
		std::cout << "ERROR: can not found data on " << fifocfg << "...\n";
		goto errdone;
	}

	err = STD_E_INVALID;
	if (file_exist(get_comm_rx_fifo()) == FALSE) {
		std::cout << "ERROR: can not found fifo file " << get_comm_rx_fifo() << "...\n";
		goto errdone;
	}
	if (file_exist(get_comm_tx_fifo()) == FALSE) {
		std::cout << "ERROR: can not found fifo file " << get_comm_rx_fifo() << "...\n";
		goto errdone;
	}

	std::cout << "RX fifo:" << get_comm_rx_fifo() << '\n';
	std::cout << "TX fifo:" << get_comm_tx_fifo() << '\n';

	file_close(&fifo_config_file);
	return STD_E_OK;
errdone:
	fifo_paths.tx_path.len = 0;
	fifo_paths.rx_path.len = 0;
	file_close(&fifo_config_file);
	return err;
}

const char* MachineConfig::get_comm_rx_fifo()
{
	if (fifo_paths.rx_path.len > 0) {
		return (const char*)fifo_paths.rx_path.str;
	}
	else {
		return NULL;
	}
}

const char* MachineConfig::get_comm_tx_fifo()
{
	if (fifo_paths.tx_path.len > 0) {
		return (const char*)fifo_paths.tx_path.str;
	}
	else {
		return NULL;
	}
}

Std_ReturnType MachineConfig::load_devcfg(const char *path)
{
	Std_ReturnType err = STD_E_OK;
	uint32 len;
	std_bool ret;

	device_parameters.param_num = 0;

	ret = token_string_set(&device_config_file.filepath, path);
	if (ret == FALSE) {
		return STD_E_INVALID;
	}
	ret = file_ropen(&device_config_file);
	if (ret == FALSE) {
		return STD_E_NOENT;
	}
	while (TRUE) {
		err = STD_E_INVALID;

		len = file_getline(&device_config_file, device_config_buffer, 4096);
		if ((len == 0) && file_is_end(&device_config_file)) {
			break;
		}

		err = token_split(&device_config_tokens, (uint8*)device_config_buffer, len);
		if (err != STD_E_OK) {
			std::cout << "ERROR: can not parse data on " << path << "...\n";
			goto errdone;
		}
		if (device_config_tokens.num == 0) {	/* an empty line */
			continue;
		}
		if ((device_config_tokens.num != 2)
			&& !((device_config_tokens.num == 3)
				&& (strcmp((char *)device_config_tokens.array[0].body.str.str,
					"DEVICE_CONFIG_HOST_FUNCTION") == 0))) {
			std::cout << "ERROR: the token is invalid " << device_config_buffer << " on " << path << "...\n";
			err = STD_E_INVALID;	/* token_split() set err to STD_E_OK */
			goto errdone;
		}
		if (device_parameters.param_num >= (sizeof(device_parameters.param) / sizeof(device_parameters.param[0]))) {
			std::cout << "ERROR: too many device parameters on " << path << "...\n";
			err = STD_E_INVALID;
			goto errdone;
		}
		device_parameters.param[device_parameters.param_num].key = device_config_tokens.array[0];
		device_parameters.param[device_parameters.param_num].value = device_config_tokens.array[1];
		device_parameters.param[device_parameters.param_num].value_num = device_config_tokens.num - 1U;
		if (device_config_tokens.num == 3) {
			device_parameters.param[device_parameters.param_num].second_value = device_config_tokens.array[2];
		}
		device_parameters.param_num++;
		//printf("param=%s\n", device_config_tokens.array[0].body.str.str);
		//printf("value=%s\n", device_config_tokens.array[1].body.str.str);
	}

	file_close(&device_config_file);
	return STD_E_OK;
errdone:
	file_close(&device_config_file);
	return err;
}

static void analize_memmap_arguments(const TokenContainerType *token, const MemoryAddressMapType *map, MemoryAddressType *memp)
{
	int i;
	memp->region_executable = FALSE;
	memp->region_elf_load_from_vaddr = FALSE;
	if (token->num <= 3) {
		return;
	}
	for (i = 0; i < 2; i++) {
		if (token->array[3].body.str.str[i] == 'X') {
			memp->region_executable = TRUE;
		}
		else if (token->array[3].body.str.str[i] == 'V') {
			memp->region_elf_load_from_vaddr = TRUE;
		}
	}
	return;
}
Std_ReturnType MachineConfig::load_memmap(const char *path, MemoryAddressMapType *map)
{
	Std_ReturnType err = STD_E_OK;
	uint32 len;
	std_bool ret;
	MemoryAddressType *memp = NULL;

	map->ram_num = 0;
	map->rom_num = 0;
	map->dev_num = 0;
	map->ram = NULL;
	map->rom = NULL;
	map->dev = NULL;

	ret = token_string_set(&memory_config_file.filepath, path);
	if (ret == FALSE) {
		return STD_E_INVALID;
	}
	ret = file_ropen(&memory_config_file);
	if (ret == FALSE) {
		return STD_E_NOENT;
	}
	while (TRUE) {
		err = STD_E_INVALID;

		len = file_getline(&memory_config_file, memory_config_buffer, 4096);
		if ((len == 0) && file_is_end(&memory_config_file)) {
			break;
		}

		err = token_split(&memory_config_tokens, (uint8*)memory_config_buffer, len);
		if (err != STD_E_OK) {
			std::cout << "ERROR: can not parse data on " << path << "...\n";
			goto errdone;
		}
		if (memory_config_tokens.num == 0) {	/* an empty line */
			continue;
		}
		/*
		 * <memtype>, <startaddr>, <size> [, [opt]+ ]
		 * opt = {V|X}, V= load from virtual address, X = executable region
		 */
		if ((memory_config_tokens.num != 3) && (memory_config_tokens.num != 4)) {
			std::cout << "ERROR: the token is invalid " << memory_config_buffer << " on " << path << "...\n";
			err = STD_E_INVALID;	/* token_split() set err to STD_E_OK */
			goto errdone;
		}
		if (!AthrillMachine::current().is_process()
			&& (!strcmp("DEV", (char*)memory_config_tokens.array[0].body.str.str)
				|| !strcmp("MMAP", (char*)memory_config_tokens.array[0].body.str.str)
				|| !strcmp("MALLOC", (char*)memory_config_tokens.array[0].body.str.str))) {
			std::cerr << "ERROR: memory configuration " << memory_config_tokens.array[0].body.str.str
				<< " is unavailable for multiple machines\n";
			goto errdone;
		}
		if (!strcmp("ROM", (char*)memory_config_tokens.array[0].body.str.str)) {
			std::cout << "ROM";
			map->rom_num++;
			map->rom = (MemoryAddressType*)realloc(map->rom, map->rom_num * sizeof(MemoryAddressType));
			ASSERT(map->rom != NULL);
			memp = &map->rom[map->rom_num - 1];
			memp->type = MemoryAddressImplType_ROM;
			memp->size = memory_config_tokens.array[2].body.dec.value;
			memp->mmap_addr = NULL;
			analize_memmap_arguments(&memory_config_tokens, map, memp);
		}
		else if (!strcmp("RAM", (char*)memory_config_tokens.array[0].body.str.str)) {
			std::cout << "RAM";
			map->ram_num++;
			map->ram = (MemoryAddressType*)realloc(map->ram, map->ram_num * sizeof(MemoryAddressType));
			ASSERT(map->ram != NULL);
			memp = &map->ram[map->ram_num - 1];
			memp->type = MemoryAddressImplType_RAM;
			memp->size = memory_config_tokens.array[2].body.dec.value;
			memp->mmap_addr = NULL;
			analize_memmap_arguments(&memory_config_tokens, map, memp);
		}
		else if (!strcmp("MMAP", (char*)memory_config_tokens.array[0].body.str.str)) {
			if (osdep_supports_mapped_memory() == FALSE) {
				std::cout << "WARNING: unknown memory type=" << (char*)memory_config_tokens.array[0].body.str.str << '\n';
				continue;
			}
			map->ram_num++;
			map->ram = (MemoryAddressType*)realloc(map->ram, map->ram_num * sizeof(MemoryAddressType));
			ASSERT(map->ram != NULL);
			memp = &map->ram[map->ram_num - 1];
			memp->type = MemoryAddressImplType_MMAP;
			{
				char* filepath;
				OsdepMappedFile mapped_file;
				AthrillDeviceMmapInfoType info;

				parse_devcfg_environment(&memory_config_tokens.array[2].body.str);
				filepath = (char*)memory_config_tokens.array[2].body.str.str;
				//printf("mmap path=%s\n", filepath);
				err = osdep_open_mapped_file(filepath, &mapped_file);
				if (err != STD_E_OK) {
					std::cout << "can not open mmapfile:" << filepath << " err=" << mapped_file.error_number << '\n';
					ASSERT(err == STD_E_OK);
				}
				memp->size = (uint32)(((mapped_file.file_size + 8191) / 8192) * 8);
				if (memp->size == 0) {
					memp->size = 8;
				}
				err = osdep_map_open_file(&mapped_file, memp->size * 1024U);
				ASSERT(err == STD_E_OK);
				memp->mmap_addr = mapped_file.address;
				std::cout << "MMAP(" << filepath << " filesize=" << mapped_file.file_size << ')';
				analize_memmap_arguments(&memory_config_tokens, map, memp);
				info.fd = mapped_file.fd;
				info.addr = CAST_UINT32_TO_ADDR(memory_config_tokens.array[1].body.hex.value);
#if defined(EXDEV_ENABLE) && defined(OS_LINUX)
				/* athrill_device.c is built only with EXDEV_ENABLE and defines this only for OS_LINUX. */
				athrill_device_set_mmap_info(&info);
#else
				(void)info;
#endif
			}
		}
		else if (!strcmp("MALLOC", (char*)memory_config_tokens.array[0].body.str.str)) {
			if (osdep_supports_mapped_memory() == FALSE) {
				std::cout << "WARNING: unknown memory type=" << (char*)memory_config_tokens.array[0].body.str.str << '\n';
				continue;
			}
			map->ram_num++;
			map->ram = (MemoryAddressType*)realloc(map->ram, map->ram_num * sizeof(MemoryAddressType));
			ASSERT(map->ram != NULL);
			memp = &map->ram[map->ram_num - 1];
			memp->type = MemoryAddressImplType_MALLOC;
			memp->size = memory_config_tokens.array[2].body.dec.value;
			memp->mmap_addr = NULL;
			if ((memp->size % (MPU_MALLOC_REGION_UNIT_SIZE * MPU_MALLOC_REGION_UNIT_GROUP_NUM)) != 0) {
				err = STD_E_INVALID;
				std::cout << "ERROR: Invalid MALLOC size(" << memp->size << "). The size must be multiples of 10MB.\n";
				goto errdone;
			}
			analize_memmap_arguments(&memory_config_tokens, map, memp);
			std::cout << "MALLOC";
		}
#ifdef EXDEV_ENABLE
		else if (!strcmp("DEV", (char*)memory_config_tokens.array[0].body.str.str)) {
			char error_message[512];
			char *filepath = (char*)memory_config_tokens.array[2].body.str.str;
			AthrillSharedLibraryHandle handle = athrill_shared_library_open(
				filepath, error_message, sizeof(error_message));
			AthrillExDeviceHeaderType *ext_dev_header;

			if (handle == NULL) {
				std::cout << "ERROR: Can not load shared library " << filepath << " reason=" << error_message << '\n';
				continue;
			}
			ext_dev_header = (AthrillExDeviceHeaderType*)athrill_shared_library_symbol(
				handle, "athrill_ex_device", error_message, sizeof(error_message));
			if (ext_dev_header == NULL) {
				std::cout << "ERROR: Can not find symbol(athrill_ex_device) on " << filepath
					<< " reason=" << error_message << '\n';
				athrill_shared_library_close(handle);
				continue;
			}
			if (ext_dev_header->magicno != ATHRILL_EXTERNAL_DEVICE_MAGICNO) {
				std::cout << "ERROR: magicno is invalid(0x" << std::hex << ext_dev_header->magicno << std::dec << ") on " << filepath << '\n';
				athrill_shared_library_close(handle);
				continue;
			}
			if (ext_dev_header->version != ATHRILL_EXTERNAL_DEVICE_VERSION) {
				std::cout << "ERROR: version is invalid(0x" << std::hex << ext_dev_header->version << std::dec << ") on " << filepath << '\n';
				athrill_shared_library_close(handle);
				continue;
			}
			if (ext_dev_header->memory_size <= 0) {
				std::cout << "ERROR: memory size is invalid(" << ext_dev_header->memory_size << ") on " << filepath << '\n';
				athrill_shared_library_close(handle);
				continue;
			}
			map->dev_num++;
			map->dev = (MemoryAddressType*)realloc(map->dev, map->dev_num * sizeof(MemoryAddressType));
			ASSERT(map->dev != NULL);
			memp = &map->dev[map->dev_num - 1];
			memp->type = MemoryAddressImplType_DEV;
			memp->extdev_handle = handle;
			memp->size = (uint32)ext_dev_header->memory_size;
			memp->mmap_addr = NULL;
			std::cout << "DEV";
		}
#endif
		else {
			std::cout << "WARNING: unknown memory type=" << (char*)memory_config_tokens.array[0].body.str.str << '\n';
			continue;
		}
		memp->start = (AthrillAddrType)memory_config_tokens.array[1].body.hex.value;
		if (AthrillMachine::current().is_process()) {
			std::cout << " : START=0x" << std::hex << memp->start << std::dec << " SIZE=" << memp->size << '\n';
		}
		else {
			printf(" : START=0x%" ATHRILL_ADDR_HEX_FORMAT " SIZE=%" ATHRILL_ADDR_DEC_FORMAT "\n", memp->start, memp->size);
		}
	}

	file_close(&memory_config_file);
	return STD_E_OK;
errdone:
	file_close(&memory_config_file);
	return err;
}


Std_ReturnType MachineConfig::get_devcfg_value(const char* key, uint32 *value)
{
	int i;
	TokenStringType token;

	token.len = strlen(key);
	memcpy(token.str, key, token.len);
	token.str[token.len] = '\0';

	for (i = 0; i < device_parameters.param_num; i++) {
		if (device_parameters.param[i].value.type != TOKEN_TYPE_VALUE_DEC) {
			continue;
		}
		if (token_strcmp(&device_parameters.param[i].key.body.str, &token) == FALSE) {
			continue;
		}
		*value = device_parameters.param[i].value.body.dec.value;
		return STD_E_OK;
	}
	return STD_E_NOENT;
}

Std_ReturnType MachineConfig::get_devcfg_value_hex(const char* key, uint32 *value)
{
	int i;
	TokenStringType token;

	token.len = strlen(key);
	memcpy(token.str, key, token.len);
	token.str[token.len] = '\0';

	for (i = 0; i < device_parameters.param_num; i++) {
		if (device_parameters.param[i].value.type != TOKEN_TYPE_VALUE_HEX) {
			continue;
		}
		if (token_strcmp(&device_parameters.param[i].key.body.str, &token) == FALSE) {
			continue;
		}
		*value = (uint32)device_parameters.param[i].value.body.hex.value;
		return STD_E_OK;
	}
	return STD_E_NOENT;
}

void MachineConfig::parse_devcfg_environment(TokenStringType* strp)
{
	char env_name[TOKEN_STRING_MAX_SIZE];
	char out_name[TOKEN_STRING_MAX_SIZE];
	const char *start = strchr((const char*)strp->str, '{');
	const char *end = strchr((const char*)strp->str, '}');
	if ((start == NULL) || (end == NULL)) {
		return;
	}
	int len = ((int)(end - start) - 1);
	if (len == 0) {
		return;
	}
	memset(env_name, 0, TOKEN_STRING_MAX_SIZE);
	memcpy(env_name, (start + 1), len);

	//printf("%s\n", env_name);
	char *ep = getenv(env_name);
	if (ep == NULL) {
		return;
	}
	//printf("ep = %s\n", ep);
	memset(out_name, 0, TOKEN_STRING_MAX_SIZE);
	len = snprintf(out_name, TOKEN_STRING_MAX_SIZE, "%s%s", ep, (end + 1));
	if (len < 0 || len >= TOKEN_STRING_MAX_SIZE) {
		return;
	}
	out_name[len] = '\0';
	len++;
	//printf("out_name=%s len=%d\n", out_name, len);
	memcpy(strp->str, out_name, len);
	strp->len = len;

	return;
}

Std_ReturnType MachineConfig::get_devcfg_string(const char* key, char **value, bool echo)
{
	if (disks != nullptr) {
		for (uint32 i = 0; i < disks->count; i++) {
			if (strcmp(key, disks->disks[i].setting) == 0) {
				*value = const_cast<char *>(disks->disks[i].path);
				return STD_E_OK;
			}
		}
	}
	int i;
	TokenStringType token;

	token.len = strlen(key);
	memcpy(token.str, key, token.len);
	token.str[token.len] = '\0';

	for (i = 0; i < device_parameters.param_num; i++) {
		if (device_parameters.param[i].value.type != TOKEN_TYPE_STRING) {
			continue;
		}
		if (token_strcmp(&device_parameters.param[i].key.body.str, &token) == FALSE) {
			continue;
		}
		parse_devcfg_environment(&device_parameters.param[i].value.body.str);
		*value = (char*)device_parameters.param[i].value.body.str.str;
		if (echo) {
			std::cout << key << " = " << *value << '\n';
		}
		return STD_E_OK;
	}
	return STD_E_NOENT;
}

Std_ReturnType MachineConfig::get_devcfg_string_pair_at(const char *key, uint32 occurrence,
	char **first, char **second)
{
	uint32 i;
	uint32 found = 0U;
	TokenStringType token;

	token.len = strlen(key);
	memcpy(token.str, key, token.len);
	token.str[token.len] = '\0';
	for (i = 0U; i < device_parameters.param_num; i++) {
		if ((device_parameters.param[i].value_num != 2U)
			|| (device_parameters.param[i].value.type != TOKEN_TYPE_STRING)
			|| (device_parameters.param[i].second_value.type != TOKEN_TYPE_STRING)
			|| !token_strcmp(&device_parameters.param[i].key.body.str, &token)) {
			continue;
		}
		if (found++ != occurrence) {
			continue;
		}
		parse_devcfg_environment(&device_parameters.param[i].value.body.str);
		parse_devcfg_environment(&device_parameters.param[i].second_value.body.str);
		*first = (char *)device_parameters.param[i].value.body.str.str;
		*second = (char *)device_parameters.param[i].second_value.body.str.str;
		return STD_E_OK;
	}
	return STD_E_NOENT;
}

std_bool cpuemu_cui_mode(void)
{
	return AthrillMachine::current().config.is_cui_mode;
}

Std_ReturnType cpuemu_set_comm_fifocfg(const char* fifocfg)
{
	return AthrillMachine::current().config.set_comm_fifocfg(fifocfg);
}

const char* cpuemu_get_comm_rx_fifo(void)
{
	return AthrillMachine::current().config.get_comm_rx_fifo();
}

const char* cpuemu_get_comm_tx_fifo(void)
{
	return AthrillMachine::current().config.get_comm_tx_fifo();
}

Std_ReturnType cpuemu_load_devcfg(const char *path)
{
	return AthrillMachine::current().config.load_devcfg(path);
}

Std_ReturnType cpuemu_load_memmap(const char *path, MemoryAddressMapType *map)
{
	return AthrillMachine::current().config.load_memmap(path, map);
}

Std_ReturnType cpuemu_get_devcfg_value(const char* key, uint32 *value)
{
	return AthrillMachine::current().config.get_devcfg_value(key, value);
}

Std_ReturnType cpuemu_get_devcfg_value_hex(const char* key, uint32 *value)
{
	return AthrillMachine::current().config.get_devcfg_value_hex(key, value);
}

Std_ReturnType cpuemu_get_devcfg_string(const char* key, char **value)
{
	return AthrillMachine::current().config.get_devcfg_string(key, value);
}

Std_ReturnType cpuemu_get_devcfg_string_pair_at(const char *key, uint32 occurrence,
	char **first, char **second)
{
	return AthrillMachine::current().config.get_devcfg_string_pair_at(key, occurrence, first, second);
}

void cpuemu_raise_intr(uint32 intno)
{
	(void)intc_raise_intr(intno);
	return;
}
