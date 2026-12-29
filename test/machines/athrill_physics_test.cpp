/*
 * Tests athrill3's side of the physics without CPUs: machines that only count microseconds, read and command.
 *   athrill_physics_test <athrill_physics_check.so> <athrill_bus_check.so>
 */
#include <cstdio>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "athrill_cpu_module.h"
#include "athrill_version.h"
#include "machine_modules.h"

// The words of a machine: <end, usec> <commands every, usec; 0: it does not know the world>
struct AthrillCpuMachine {
	uint32_t index;
	uint64_t end;
	uint64_t period;
	AthrillTimeGate gate = nullptr;
	void *context = nullptr;
};

namespace {
using Use = uint64_t (*)(uint32_t, uint64_t, uint64_t);
using End = uint64_t (*)();
constexpr uint64_t US = 1000;
int failures = 0;
unsigned shake = 0;
const char *library;
const char *bus_library;
Use use;
std::string records[4];		// what each machine read

void check(const char *name, bool passed)
{
	std::printf("%s %s\n", passed ? "PASS" : "FAIL", name);
	failures += passed ? 0 : 1;
}

AthrillCpuMachine *create(int, const char *const argv[], uint32_t index, int *)
{
	return new AthrillCpuMachine{index, std::stoull(argv[0]), std::stoull(argv[1])};
}

AthrillConsoleMode console_mode(const AthrillCpuMachine *) { return ATHRILL_CONSOLE_DEFAULT; }
const AthrillConsoleOps *enable_console(AthrillCpuMachine *, void **) { return nullptr; }

int load(AthrillCpuMachine *) { return 0; }

void set_time_gate(AthrillCpuMachine *machine, AthrillTimeGate gate, void *context)
{
	machine->gate = gate;
	machine->context = context;
}

void set_device_bus(AthrillCpuMachine *, const AthrillDeviceBusOps *, AthrillDeviceBus *) {}
int start(AthrillCpuMachine *) { return 0; }

int run(AthrillCpuMachine *machine)
{
	std::mt19937 random(shake * 10U + machine->index);
	uint64_t allowed = (machine->gate != nullptr) ? 0U : UINT64_MAX;

	for (uint64_t now = 0; now < machine->end; now++) {
		if (now * US >= allowed) {
			for (unsigned i = shake == 0U ? 0U : random() % 20U; i > 0U; i--) {
				std::this_thread::yield();
			}
			allowed = machine->gate(machine->context, {now * US}).ns;
		}
		if (machine->period != 0U && now % machine->period == 0U) {
			records[machine->index] += std::to_string(use(machine->index, now * US, now + machine->index)) + "\n";
		}
	}
	return 0;
}

void request_stop(AthrillCpuMachine *) {}
void destroy(AthrillCpuMachine *machine) { delete machine; }

const AthrillCpuModule module = {
	ATHRILL_CPU_MODULE_MAGIC, ATHRILL_CPU_MODULE_ABI, ATHRILL_CORE_VERSION, "counter", "test", 32,
	create, console_mode, load, enable_console, set_time_gate, set_device_bus, start, run, request_stop, destroy,
	nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
};

int athrill3(std::vector<const char *> words)
{
	words.insert(words.begin(), "athrill3");
	for (auto &record : records) {
		record.clear();
	}
	return run_machine_modules(static_cast<int>(words.size()), words.data());
}

void test_world(End end)
{
	const std::vector<const char *> words{"--max-delay-usec", "100", "--physics", library, "--physics-cycle-usec", "500",
		"--machine", "20000", "70", "--machine", "20000", "90", "--machine", "9000", "110"};
	std::string reference[4];

	check("three machines in one world end well", athrill3(words) == 0);
	check("the first position is that before any command", records[0].rfind("0\n0\n", 0) == 0);
	check("the world went on to the end", end() == 20000U * US);
	std::copy(std::begin(records), std::end(records), std::begin(reference));
	bool same = true;
	for (shake = 1; shake <= 10U; shake++) {
		same = athrill3(words) == 0 && std::equal(std::begin(records), std::end(records), std::begin(reference)) && same;
	}
	shake = 0;
	check("ten more runs are the same", same && !reference[0].empty() && !reference[2].empty());
	check("the cycle is the window unless given", athrill3({"--physics", library, "--machine", "3500", "10"}) == 0
		&& end() == 4000U * US);
	check("together with a bus", athrill3({"--device-bus", bus_library, "--bus-config", "any.json", "--physics", library,
		"--machine", "3500", "10", "--machine", "3500", "10"}) == 0 && end() == 4000U * US);
	check("without --physics nothing works on it", athrill3({"--max-delay-usec", "100", "--machine", "900", "0"}) == 0
		&& end() == 4000U * US);
}

void test_refused()
{
	const auto refused = [](const char *name, const std::vector<const char *> &words) {
		check(name, athrill3(words) == 1);
	};
	refused("a cycle without a physics", {"--physics-cycle-usec", "500", "--machine", "100", "0"});
	refused("a cycle of 0", {"--physics", library, "--physics-cycle-usec", "0", "--machine", "100", "0"});
	refused("a cycle that is no number", {"--physics", library, "--physics-cycle-usec", "1ms", "--machine", "100", "0"});
	refused("a cycle that is no multiple of the window", {"--physics", library, "--physics-cycle-usec", "500",
		"--machine", "100", "0"});
	refused("no common time", {"--max-delay-usec", "0", "--physics", library, "--machine", "100", "0"});
	refused("a library that is not there", {"--physics", "no.so", "--machine", "100", "0"});
	refused("a library that is no physics", {"--physics", bus_library, "--machine", "100", "0"});
}
}

extern "C" const AthrillCpuModule *athrill_cpu_module(void)
{
	return &module;
}

int main(int argc, char *argv[])
{
	if (argc != 3) {
		std::fprintf(stderr, "Usage: %s <physics library> <bus library>\n", argv[0]);
		return 1;
	}
	library = argv[1];
	bus_library = argv[2];
	use = reinterpret_cast<Use>(load_module_symbol(library, "athrill_physics_check_use"));
	const auto end = reinterpret_cast<End>(load_module_symbol(library, "athrill_physics_check_end"));
	if (use == nullptr || end == nullptr) {
		return 1;
	}
	test_world(end);
	test_refused();
	std::printf("%d failures\n", failures);
	return failures == 0 ? 0 : 1;
}
