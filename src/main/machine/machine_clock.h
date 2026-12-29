#ifndef ATHRILL_MACHINE_CLOCK_H
#define ATHRILL_MACHINE_CLOCK_H

#include <chrono>
#include <atomic>

extern "C" {
#include "cpu.h"
#include "std_device_ops.h"
#include "console_input_buffer.h"
#include "athrill_core_scheduler.h"
#ifdef ATHRILL_ENABLE_PARALLEL_CORES
#include "athrill_core_parallel.h"
#endif
}
#include "console_input.h"
#include "cpu_clock.h"
#include "athrill_state.h"

class alignas(128) MachineClock final {
public:
	std_bool run_batch(CpuType &cpu);
	std_bool run_round(CpuType &cpu);
#ifdef ATHRILL_ENABLE_PARALLEL_CORES
	void start_parallel_cores(const CpuType &cpu);
	std_bool run_parallel_round(CpuType &cpu);
	AthrillCoreParallel *parallel = nullptr;	/* the cores have threads of their own */
#endif
	void reset_cores() { scheduler = {}; configured = started = false; timing_base = 0U; }
	void state(CpuType &cpu, const AthrillStateIo *io);
	bool configured = false;	/* the CPU has its reset PC and options */
	bool started = false;
	void start_timing()
	{
		if (!started) {
			real_time_start = std::chrono::steady_clock::now();
			started = true;
		}
	}
	void pace_real_time(uint64 clock, const CpuClock &cpu_clock);
	void report_progress(uint64 clock, const CpuClock &cpu_clock);
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	// Several machines may share a time: returns the time up to which this one may run (athrill_time_module.h).
	using TimeGate = AthrillSimTime (*)(void *context, AthrillSimTime now);
	void set_time_gate(TimeGate gate, void *context) { time_gate = gate; time_gate_context = context; }
	bool has_time_gate() const { return time_gate != nullptr; }
	void wait_for_shared_time(const CpuClock &cpu_clock);
	void limit_to_shared_time();
#endif
	uint64 get_end_clock() const { return end_clock; }
	void set_end_clock(uint64 clock) { end_clock = clock; }

	bool is_process() const {
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
		return process;
#else
		return true;
#endif
	}
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	bool process = true;
	std::atomic<bool> stop_requested{false};
	bool failed = false;
	bool console_stdio = false;
#endif
	DeviceClockType device_clock{};
	ConsoleInputBuffer console_input{};
	ConsoleInputQueue console_pending;
	AthrillAddrType entry_addr = 0U;
	uint32 max_batch_clocks = 0U;
	uint32 real_time = 0U;
	uint32 progress_msec = 0U;

private:
	uint64 batch_budget() const;
	void stop_cpu(CpuType &cpu, CoreIdType id);

	uint64 end_clock = 0U;
	AthrillCoreScheduler scheduler{};
	std::chrono::steady_clock::time_point real_time_start{};
	uint64 real_time_next_clock = 0U;
	uint64 timing_base = 0U;
	uint64 progress_next_clock = 0U;
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	TimeGate time_gate = nullptr;
	void *time_gate_context = nullptr;
	uint64 time_gate_clock = 0U;	/* instructions of the clocks before it may run */
#endif
};

#endif
