/*
 * athrill-conductor: keeps the clocks of the machines in one process together.
 *
 * Time is cut into windows of equal length. A machine may run to the end of
 * the window that the slowest machine is in, and waits there:
 *
 *   allowed = (slowest / window + 1) * window
 *
 * So no machine is ahead of another by more than a window, and where a machine
 * stops does not depend on how fast the threads run.
 */
#include "athrill_conductor.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

struct AthrillTimeConductor {
	struct Machine {
		uint64_t now = 0;
		bool running = true;
	};

	AthrillTimeConductor(uint32_t machine_num, uint64_t window_ns) : window(window_ns), machines(machine_num) {}

	// All times in nanoseconds.
	const uint64_t window;
	std::mutex mutex;			// of machines, and of what the waiting ones look at
	std::condition_variable changed;
	std::vector<Machine> machines;
	std::atomic<uint64_t> allowed{0};
	std::atomic<bool> stopped{false};
	AthrillTimeBoundary work = nullptr;
	void *work_context = nullptr;

	// After a change of machines, with the mutex: tells the others when they may go on.
	void update()
	{
		uint64_t slowest = UINT64_MAX;
		bool any_running = false;

		for (const auto &machine : machines) {
			if (machine.running) {
				slowest = std::min(slowest, machine.now);
				any_running = true;
			}
		}
		if (!any_running) {
			return;		// nobody is left to be told
		}
		const uint64_t next = (slowest / window + 1U) * window;
		if (next != allowed.load(std::memory_order_relaxed)) {
			if (work != nullptr && next > window && !stopped.load(std::memory_order_relaxed)) {
				work(work_context, {next - window});	// all wait: nobody else touches what it works on
			}
			allowed.store(next, std::memory_order_release);
			changed.notify_all();	// wakes the machines that sleep in advance()
		}
	}

	bool may_pass(uint64_t now_ns) const
	{
		return allowed.load(std::memory_order_acquire) > now_ns || stopped.load(std::memory_order_acquire);
	}
};

namespace {
// The others are mostly near: looking again for a moment costs less than to sleep and wake up.
constexpr int LOOKS_BEFORE_SLEEP = 200;

AthrillTimeConductor *create(uint32_t machine_num, uint64_t window_ns)
{
	return new AthrillTimeConductor(machine_num, window_ns);
}

void set_boundary(AthrillTimeConductor *conductor, AthrillTimeBoundary work, void *context)
{
	conductor->work = work;
	conductor->work_context = context;
}

AthrillSimTime advance(AthrillTimeConductor *conductor, uint32_t machine, AthrillSimTime now)
{
	const uint64_t now_ns = now.ns;

	{
		std::lock_guard<std::mutex> lock(conductor->mutex);
		conductor->machines[machine].now = now_ns;
		conductor->update();
	}
	for (int i = 0; i < LOOKS_BEFORE_SLEEP && !conductor->may_pass(now_ns); i++) {
		std::this_thread::yield();
	}
	if (!conductor->may_pass(now_ns)) {
		std::unique_lock<std::mutex> lock(conductor->mutex);
		conductor->changed.wait(lock, [conductor, now_ns] { return conductor->may_pass(now_ns); });
	}
	if (conductor->stopped.load(std::memory_order_acquire)) {
		return {now_ns + conductor->window};
	}
	return {conductor->allowed.load(std::memory_order_acquire)};
}

void leave(AthrillTimeConductor *conductor, uint32_t machine)
{
	std::lock_guard<std::mutex> lock(conductor->mutex);

	conductor->machines[machine].running = false;
	conductor->update();
}

void stop(AthrillTimeConductor *conductor)
{
	std::lock_guard<std::mutex> lock(conductor->mutex);

	conductor->stopped.store(true, std::memory_order_release);
	conductor->changed.notify_all();
}

void destroy(AthrillTimeConductor *conductor)
{
	delete conductor;
}

const AthrillTimeModule conductor_module = {
	ATHRILL_TIME_MODULE_MAGIC, ATHRILL_TIME_MODULE_ABI, create, set_boundary, advance, leave, stop, destroy,
};
}

const AthrillTimeModule *athrill_conductor()
{
	return &conductor_module;
}

void resume_conductor(AthrillTimeConductor *conductor, AthrillSimTime boundary)
{
	for (auto &machine : conductor->machines) {
		machine.now = boundary.ns;
	}
	conductor->allowed.store(boundary.ns + conductor->window, std::memory_order_relaxed);
}

bool conductor_running(const AthrillTimeConductor *conductor, size_t machine)
{
	return conductor->machines[machine].running;
}

AthrillTimeConductor *copy_conductor(const AthrillTimeConductor *original, AthrillSimTime boundary)
{
	auto *copy = new AthrillTimeConductor(static_cast<uint32_t>(original->machines.size()), original->window);
	copy->machines = original->machines;
	copy->allowed.store(boundary.ns + original->window, std::memory_order_relaxed);
	copy->work = original->work;
	copy->work_context = original->work_context;
	return copy;
}
