/*
 * A time module for tests (--time): athrill-conductor, which also looks at when each machine asks. A machine asks at
 * the first clock it may not run. So when a batch of instructions, the JIT or a skip went too far, it asks too late.
 * At the end one line for each machine: TIMECHECK <machine> asks <n> late <n> lead <the farthest ahead of another, ns>
 */
#include <algorithm>
#include <cstdio>
#include <mutex>
#include <vector>

#include "athrill_conductor.h"

namespace {
struct Machine {
	uint64_t now = 0;
	uint64_t allowed = 0;
	uint64_t asks = 0;
	uint64_t late = 0;
	uint64_t lead = 0;
	bool running = true;
};

AthrillTimeModule module;
std::mutex mutex;
std::vector<Machine> machines;

AthrillTimeConductor *create(uint32_t machine_num, uint64_t window_ns)
{
	machines.assign(machine_num, Machine());
	return athrill_conductor()->create(machine_num, window_ns);
}

AthrillSimTime advance(AthrillTimeConductor *conductor, uint32_t index, AthrillSimTime now)
{
	{
		std::lock_guard<std::mutex> lock(mutex);
		Machine &me = machines[index];

		me.now = now.ns;
		me.asks++;
		me.late += (now.ns != me.allowed) ? 1U : 0U;
	}
	const AthrillSimTime allowed = athrill_conductor()->advance(conductor, index, now);
	std::lock_guard<std::mutex> lock(mutex);
	Machine &me = machines[index];

	me.allowed = allowed.ns;
	for (const auto &other : machines) {
		if (other.running) {
			me.lead = std::max(me.lead, allowed.ns - std::min(allowed.ns, other.now));
		}
	}
	return allowed;
}

void leave(AthrillTimeConductor *conductor, uint32_t index)
{
	{
		std::lock_guard<std::mutex> lock(mutex);
		machines[index].running = false;
	}
	athrill_conductor()->leave(conductor, index);
}

void destroy(AthrillTimeConductor *conductor)
{
	for (size_t i = 0; i < machines.size(); i++) {
		std::fprintf(stderr, "TIMECHECK %zu asks %llu late %llu lead %llu\n", i,
			static_cast<unsigned long long>(machines[i].asks), static_cast<unsigned long long>(machines[i].late),
			static_cast<unsigned long long>(machines[i].lead));
	}
	athrill_conductor()->destroy(conductor);
}
}

extern "C" const AthrillTimeModule *athrill_time_module(void)
{
	module = *athrill_conductor();
	module.create = create;
	module.advance = advance;
	module.leave = leave;
	module.destroy = destroy;
	return &module;
}
