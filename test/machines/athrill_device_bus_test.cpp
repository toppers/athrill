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

#ifndef _WIN32
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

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
	bool tcp = false;
	uint8_t output = 0;
};

namespace {
constexpr uint64_t US = 1000;
constexpr uint64_t LENGTH = 174 * US;
int failures = 0;
unsigned shake = 0;
unsigned gates = 0;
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
	if (argc == 5 && std::strcmp(argv[0], "--console") == 0 && std::strcmp(argv[1], "tcp") == 0) {
		machine->tcp = true;
		i += 2;
	}
	if (argc == 4 && std::strcmp(argv[0], "again") == 0) {
		machine->again = true;
		i++;
	}
	machine->bus = argv[i];
	machine->end = std::stoull(argv[i + 1]);
	machine->period = std::stoull(argv[i + 2]);
	return machine;
}

AthrillConsoleMode console_mode(const AthrillCpuMachine *machine)
{
	return machine->tcp ? ATHRILL_CONSOLE_TCP : ATHRILL_CONSOLE_DEFAULT;
}

// Echo one byte at a time. Only the server's thread uses this byte.
const AthrillConsoleOps *enable_console(AthrillCpuMachine *machine, void **instance)
{
	static const AthrillConsoleOps ops = {
		[](void *) { return ATHRILL_CONSOLE_OK; },
		[](void *) {},
		[](void *) -> uint8_t { return 0; },
		[](void *p) -> uint8_t { return *static_cast<uint8_t *>(p) != 0; },
		[](void *p, uint8_t *data, size_t) -> size_t {
			*data = *static_cast<uint8_t *>(p);
			return *data != 0 ? 1 : 0;
		},
		[](void *p, size_t) { *static_cast<uint8_t *>(p) = 0; },
		[](void *p) -> uint32_t { return *static_cast<uint8_t *>(p) == 0 ? 1 : 0; },
		[](void *p, const uint8_t *data, uint32_t) { *static_cast<uint8_t *>(p) = *data; },
	};
	*instance = &machine->output;
	if (!machine->tcp) {
		// A client that reaches the wrong machine gets a different byte.
		machine->output = '!';
	}
	return &ops;
}

int load(AthrillCpuMachine *) { return 0; }

void set_time_gate(AthrillCpuMachine *machine, AthrillTimeGate gate, void *context)
{
	gates++;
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

#ifndef _WIN32
// The server must already be listening when the machine starts to run.
int check_console(uint16_t port)
{
	const int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0) {
		return 1;
	}
	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	address.sin_port = htons(port);
	const timeval timeout{3, 0};
	const char request[] = "machine 1\nx";
	char reply[4];
	const bool ok = setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0
		&& connect(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) == 0
		&& send(fd, request, sizeof(request) - 1, 0) == sizeof(request) - 1
		&& recv(fd, reply, sizeof(reply), MSG_WAITALL) == sizeof(reply)
		&& std::memcmp(reply, "ok\nx", sizeof(reply)) == 0;
	close(fd);
	return ok ? 0 : 1;
}
#endif

int run(AthrillCpuMachine *machine)
{
#ifndef _WIN32
	if (machine->tcp) {
		return check_console(static_cast<uint16_t>(machine->period));
	}
#endif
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
	create, console_mode, load, enable_console, set_time_gate, set_device_bus, start, run, request_stop, destroy,
	nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
};

const char *library;
const char CONFIG[] = "athrill_device_bus_test.json";

int athrill3(std::vector<const char *> words, bool with_bus = true)
{
	std::vector<const char *> all{"athrill3"};

	gates = 0;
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
	check("plain machines have no time gate", athrill3({"--machine", "-", "10", "0", "--machine", "-", "10", "0"},
		false) == 0 && gates == 0);
	check("one machine alone", athrill3({"--machine", "first", "20000", "500"}) == 0 && records[0].empty());
	check("machines without a port", athrill3({"--machine", "-", "20000", "0", "--machine", "-", "9000", "0"}) == 0);
	check("without a bus", athrill3({"--max-delay-usec", "100", "--machine", "first", "20000", "500", "--machine",
		"first", "20000", "500"}, false) == 0 && records[0].empty() && records[1].empty());
	check("without a common time", athrill3({"--max-delay-usec", "0", "--machine", "first", "200000", "500", "--machine",
		"first", "200000", "0"}) == 0);
}

#ifndef _WIN32
void test_console()
{
	const int fd = socket(AF_INET, SOCK_STREAM, 0);
	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	socklen_t size = sizeof(address);
	const bool bound = fd >= 0 && bind(fd, reinterpret_cast<sockaddr *>(&address), size) == 0
		&& getsockname(fd, reinterpret_cast<sockaddr *>(&address), &size) == 0;
	if (fd >= 0) {
		close(fd);
	}
	if (!bound) {
		std::perror("console test socket");
		check("free console port", false);
		return;
	}
	const std::string port = std::to_string(ntohs(address.sin_port));
	check("TCP console without a time gate", athrill3({"--console-port", port.c_str(), "--machine", "-", "10", "0",
		"--machine", "--console", "tcp", "-", "0", port.c_str()}, false) == 0 && gates == 0);
	const std::string option = "--console-port=" + port;
	check("TCP console with shared time", athrill3({"--max-delay-usec", "100", option.c_str(), "--machine", "-",
		"10", "0", "--machine", "--console", "tcp", "-", "0", port.c_str()}, false) == 0 && gates == 2);
}
#endif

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
#ifndef _WIN32
	test_console();
#endif
	test_refused();
	std::remove(CONFIG);
	std::printf("%d failures\n", failures);
	return failures == 0 ? 0 : 1;
}
