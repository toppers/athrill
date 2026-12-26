/*
 * Tests athrill3's side of the device bus without CPUs: machines that only count microseconds, send and receive.
 *   athrill_device_bus_test <bus library>       the library is athrill_bus_check.so, or that of athrill-device
 */
#include <atomic>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "athrill_cpu_module.h"
#include "athrill_version.h"
#include "machine_modules.h"

// The words of a machine: [again] <name of its bus, or - for none> <end, usec> <sends every, usec>
struct AthrillCpuMachine {
	uint32_t index;
	bool again = false;
	std::string bus;
	uint64_t end = 0;
	uint64_t period = 0;
	AthrillTimeGate gate = nullptr;
	void *context = nullptr;
	const AthrillDeviceBusOps *ops = nullptr;
	AthrillDeviceBus *buses = nullptr;
	AthrillDeviceBusPort *port = nullptr;
};

namespace {
constexpr uint64_t US = 1000;
constexpr uint64_t LENGTH = 174 * US;
int failures = 0;
unsigned shake = 0;
std::string records[4];		// what each machine received
std::atomic<unsigned> opened_again{0};

void check(const char *name, bool passed)
{
	std::printf("%s %s\n", passed ? "PASS" : "FAIL", name);
	failures += passed ? 0 : 1;
}

AthrillCpuMachine *create(int argc, const char *const argv[], uint32_t index, int *)
{
	auto *machine = new AthrillCpuMachine();
	int i = 0;

	machine->index = index;
	if (argc == 4 && std::strcmp(argv[0], "again") == 0) {
		machine->again = true;
		i++;
	}
	machine->bus = argv[i];
	machine->end = std::stoull(argv[i + 1]);
	machine->period = std::stoull(argv[i + 2]);
	return machine;
}

int uses_keyboard(const AthrillCpuMachine *) { return 0; }

void set_time_gate(AthrillCpuMachine *machine, AthrillTimeGate gate, void *context)
{
	machine->gate = gate;
	machine->context = context;
}

void set_device_bus(AthrillCpuMachine *machine, const AthrillDeviceBusOps *ops, AthrillDeviceBus *buses)
{
	machine->ops = ops;
	machine->buses = buses;
}

int start(AthrillCpuMachine *machine)
{
	if (machine->ops != nullptr && machine->bus != "-") {
		machine->port = machine->ops->open(machine->buses, machine->index, machine->bus.c_str(), 0x4000,
			ATHRILL_DEVICE_BUS_SERIAL);
		return machine->port == nullptr ? 1 : 0;
	}
	return 0;
}

void live(AthrillCpuMachine &machine, uint64_t now)
{
	AthrillDeviceBusEvent event;
	AthrillDeviceBusFrame frame{};

	frame.data = reinterpret_cast<const uint8_t *>("x");
	frame.size = 1;
	if (now == 0U) {
		machine.ops->set_state(machine.port, {0}, ATHRILL_DEVICE_BUS_CAN_RECEIVE);
	}
	if (machine.again && now == machine.end / 2U) {		// as after a reset
		auto *port = machine.ops->open(machine.buses, machine.index, machine.bus.c_str(), 0x4000,
			ATHRILL_DEVICE_BUS_SERIAL);
		opened_again += (port == machine.port) ? 1U : 0U;
	}
	if (machine.period != 0U && now % machine.period == 0U) {
		machine.ops->submit(machine.port, {now * US}, {now * US}, LENGTH, &frame);
	}
	while (machine.ops->take(machine.port, {now * US}, &event) != 0) {
		if (event.kind == ATHRILL_DEVICE_BUS_RECEIVED) {
			records[machine.index] += std::to_string(now) + " " + std::to_string(event.request) + " "
				+ std::to_string(event.start.ns) + " " + std::to_string(event.time.ns) + "\n";
			if (event.request % 3U == 0U) {
				machine.ops->submit(machine.port, {now * US}, {now * US}, LENGTH, &frame);
			}
		}
	}
}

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
		if (machine->port != nullptr) {
			live(*machine, now);
		}
	}
	if (machine->port != nullptr) {
		machine->ops->close(machine->port, {machine->end * US});
	}
	return 0;
}

void request_stop(AthrillCpuMachine *) {}
void destroy(AthrillCpuMachine *machine) { delete machine; }

const AthrillCpuModule module = {
	ATHRILL_CPU_MODULE_MAGIC, ATHRILL_CPU_MODULE_ABI, ATHRILL_CORE_VERSION, "counter", "test", 32,
	create, uses_keyboard, set_time_gate, set_device_bus, start, run, request_stop, destroy,
};

const char *library;
const char CONFIG[] = "athrill_device_bus_test.json";

int athrill3(std::vector<const char *> words, bool with_bus = true)
{
	std::vector<const char *> all{"athrill3"};

	if (with_bus) {
		all.insert(all.end(), {"--device-bus", library, "--bus-config", CONFIG});
	}
	all.insert(all.end(), words.begin(), words.end());
	for (auto &record : records) {
		record.clear();
	}
	return run_machine_modules(static_cast<int>(all.size()), all.data());
}

// Two lines: machine 0 with 1, and 2 with 3, all of which ask for the bus "telem1".
void test_two_lines()
{
	const std::vector<const char *> words{"--max-delay-usec", "100",
		"--machine", "--bus", "telem1=first", "again", "telem1", "200000", "700",
		"--machine", "--bus", "telem1=first", "again", "telem1", "200000", "900",
		"--machine", "--bus", "telem1=second", "telem1", "200000", "500",
		"--machine", "--bus", "telem1=second", "telem1", "90000", "0"};
	std::string reference[4];

	opened_again = 0;
	check("four machines on two lines end well", athrill3(words) == 0);
	check("a port opened again is the same", opened_again == 2U);
	// the first frame leaves at 0 and arrives after its length and the delay
	check("the first arrives in time", records[0].rfind("1174 0 0 1174000\n", 0) == 0
		&& records[1].rfind("1174 0 0 1174000\n", 0) == 0 && records[3].rfind("1174 0 0 1174000\n", 0) == 0);
	check("all receive", records[0].size() > 3000U && records[1].size() > 3000U && records[2].size() > 1000U
		&& records[3].size() > 1000U);
	std::copy(std::begin(records), std::end(records), std::begin(reference));
	bool same = true;
	for (shake = 1; shake <= 10U; shake++) {
		same = athrill3(words) == 0 && std::equal(std::begin(records), std::end(records), std::begin(reference)) && same;
	}
	shake = 0;
	check("ten more runs are the same", same);
}

void test_few()
{
	check("one machine alone", athrill3({"--machine", "first", "20000", "500"}) == 0 && records[0].empty());
	check("machines without a port", athrill3({"--machine", "-", "20000", "0", "--machine", "-", "9000", "0"}) == 0);
	check("without a bus", athrill3({"--max-delay-usec", "100", "--machine", "first", "20000", "500", "--machine",
		"first", "20000", "500"}, false) == 0 && records[0].empty() && records[1].empty());
	check("without a common time", athrill3({"--max-delay-usec", "0", "--machine", "first", "200000", "500", "--machine",
		"first", "200000", "0"}) == 0);
}

void test_refused()
{
	const std::vector<const char *> machine{"--machine", "first", "1000", "0"};

	const auto refused = [](const char *name, const std::vector<const char *> &words, bool with_bus = true) {
		check(name, athrill3(words, with_bus) == 1);
	};
	refused("a bus without its configuration", {"--device-bus", library, "--machine", "first", "1000", "0"}, false);
	refused("a configuration without a bus", {"--bus-config", CONFIG, "--machine", "first", "1000", "0"}, false);
	refused("--bus without a bus", {"--machine", "--bus", "a=b", "first", "1000", "0"}, false);
	refused("--bus without a value", {"--machine", "first", "1000", "0", "--bus"});
	refused("--bus without =", {"--machine", "--bus", "first", "first", "1000", "0"});
	refused("--bus without a name", {"--machine", "--bus", "=second", "first", "1000", "0"});
	refused("--bus without another name", {"--machine", "--bus", "first=", "first", "1000", "0"});
	refused("--bus for a name that no device has", {"--machine", "--bus", "other=second", "first", "1000", "0"});
	refused("a bus that is not there", {"--machine", "none", "1000", "0"});
	refused("a library that is not there", {"--device-bus", "no.so", "--bus-config", CONFIG, "--machine", "first", "1000",
		"0"}, false);
	refused("a configuration that the bus refuses", {"--device-bus", library, "--bus-config", "wrong.json", "--machine",
		"first", "1000", "0"}, false);
	check("and a right one is not refused", athrill3(machine) == 0);
}
}

extern "C" const AthrillCpuModule *athrill_cpu_module(void)
{
	return &module;
}

int main(int argc, char *argv[])
{
	if (argc != 2) {
		std::fprintf(stderr, "Usage: %s <bus library>\n", argv[0]);
		return 1;
	}
	library = argv[1];
	std::FILE *file = std::fopen(CONFIG, "w");
	if (file == nullptr) {
		return 1;
	}
	std::fputs("{\"buses\": [{\"name\": \"first\", \"type\": \"serial\"}, "
		"{\"name\": \"second\", \"type\": \"serial\"}]}\n", file);
	std::fclose(file);
	test_two_lines();
	test_few();
	test_refused();
	std::remove(CONFIG);
	std::printf("%d failures\n", failures);
	return failures == 0 ? 0 : 1;
}
