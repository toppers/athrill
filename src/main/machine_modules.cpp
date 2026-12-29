/*
 * athrill3 --machine runs each machine through the interface of a CPU module (inc/athrill_cpu_module.h).
 * athrill3's own CPU has the same interface, without a library.
 */
#include "machine_modules.h"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "athrill_conductor.h"
#include "athrill_cpu_module.h"
#include "athrill_time_module.h"
#include "athrill_version.h"
#include "device_bus_host.h"
#include "physics_host.h"
#include "test/test_copies.h"
#include "snapshot/store.h"
#ifndef _WIN32
#include "console_server.h"
#endif
extern "C" {
#include "shared_library.h"
#ifdef _WIN32
#include "winsock_wrapper/winsock_wrapper.h"
#endif
}

// athrill3's own CPU (athrill_cpu_module.cpp)
extern "C" const AthrillCpuModule *athrill_cpu_module(void);

namespace {
std::atomic<bool> interrupted{false};
static_assert(std::atomic<bool>::is_always_lock_free, "signal flag must be lock-free");

// An AthrillMachine of 32 or 64 bits, behind its module's interface.
struct Machine {
	std::string path;			// of its module; empty: athrill3's own CPU
	std::vector<const char *> args;		// for its module
	const AthrillCpuModule *module = nullptr;
	snapshot::Directory changes;
	std::string directory;
	AthrillCpuMachine *handle = nullptr;
	int status = 0;
	TestRun *test = nullptr;
	size_t index = 0;

	Machine() = default;
	Machine(const Machine &) = delete;
	Machine &operator=(const Machine &) = delete;
	~Machine()
	{
		if (handle != nullptr) {
			module->destroy(handle);
		}
	}
};
using Machines = std::deque<Machine>;

// What keeps the machines' clocks together: the conductor, or the library of --time <module>.
struct SharedTime {
	std::string path;
	uint64_t max_delay_us = 0;	// 0: each machine runs freely
	const AthrillTimeModule *module = nullptr;
	AthrillTimeConductor *conductor = nullptr;

	SharedTime() = default;
	SharedTime(const SharedTime &) = delete;
	SharedTime &operator=(const SharedTime &) = delete;
	~SharedTime()
	{
		if (conductor != nullptr) {
			module->destroy(conductor);
		}
	}
};

struct Snapshots {
	struct Save {
		uint64_t time;
		std::string dir;
	};
	std::deque<Save> saves;
	std::string restore;
	std::map<std::string, uint64_t> seeds;
	std::unique_ptr<snapshot::Store> source;
	SharedTime *time = nullptr;
	bool failed = false;
	bool stopping = false;
	std::mutex stop;

	bool parse(const std::string &option, const std::string &value)
	{
		if (option == "--save") {
			auto colon = value.find(':');
			uint64_t ns;
			if (colon == value.npos || colon + 1 == value.size() || !test_time(value.substr(0, colon), ns)) {
				return false;
			}
			saves.push_back({ns, value.substr(colon + 1)});
			return true;
		}
		if (option == "--restore") {
			if (!restore.empty() || value.empty()) {
				return false;
			}
			restore = value;
			return true;
		}
		auto equals = value.find('=');
		auto name = equals == value.npos ? "" : value.substr(0, equals);
		auto number = value.substr(equals + 1);
		uint64_t seed;
		auto end = number.data() + number.size();
		auto result = std::from_chars(number.data(), end, seed);
		return equals != 0 && result.ec == std::errc() && result.ptr == end && seeds.emplace(name, seed).second;
	}

	bool finish()
	{
		for (const auto &save : saves) {
			std::fprintf(stderr, "ERROR: --save %s: boundary not reached\n", save.dir.c_str());
			failed = true;
		}
		return failed;
	}
};

// What is shared by the machines.
struct Shared {
	std::unique_ptr<Snapshots> snapshots;
	DeviceBusHost bus;
	PhysicsHost physics;
	TestRun *test = nullptr;
	TestCopies *copies = nullptr;
	enum class Point { running, waiting, released };
	std::atomic<Point> point{Point::running};
	Machines *machines = nullptr;
	bool module_options = false;
	unsigned console_port = 0;
#ifndef _WIN32
	std::vector<MachineConsole> consoles;
#endif

	bool is_used() const { return bus.is_used() || physics.is_used(); }
};

// One machine as a client of the shared time.
struct TimeClient {
	const SharedTime *time;
	uint32_t machine;
};

int usage()
{
	std::fputs("Usage: athrill3 [--max-delay-usec <usec>] [--time <module>] "
#ifndef _WIN32
		"[--console-port <port>] "
#endif
		"[--device-bus <module> --bus-config <json>] [--physics <module> [--physics-cycle-usec <usec>]] "
		"[--save <time>:<dir>] [--restore <dir>] [--noise-seed <number>] "
		"--machine [--cpu <module>] [--bus <name>=<other> ...] <options> <load_file> "
		"[--machine [--cpu <module>] <options> <load_file> ...]\n"
		"  --cpu <module>  another CPU: a library that its target builds with ATHRILL_BUILD_CPU_MODULE=ON\n"
		"  --max-delay-usec <usec>  how far one machine may be behind another (1000 with these options)\n"
		"                          0: they do not wait for each other\n"
		"  --time <module> a library that keeps the clocks together in place of athrill3 (inc/athrill_time_module.h)\n"
		"  --device-bus <module>  athrill-device-bus: a library of athrill-device that connects the machines' devices\n"
		"  --bus-config <json>  defines its buses\n"
		"  --physics <module>  athrill3 takes the physics on, not the vehicle's device: a library of athrill-device\n"
		"  --physics-cycle-usec <usec>  so far at a time, a multiple of --max-delay-usec (as long as that)\n"
		"  --bus <name>=<other>  the devices of this machine that ask for bus name get other\n"
#ifndef _WIN32
		"  --console-port <port>  reach every console over TCP, required for --console tcp\n"
#endif
		"  <options>       as after athrill3 --machine\n", stderr);
	return 1;
}

std::atomic<bool> copying{false};

void stop_signal(int)
{
	// Only the coordinating thread may access the machines.
	if (interrupted.exchange(true, std::memory_order_relaxed) && !copying.load(std::memory_order_relaxed)) {
		std::_Exit(1);
	}
}

bool install_signals()
{
#ifdef _WIN32
	return std::signal(SIGINT, stop_signal) != SIG_ERR
		&& std::signal(SIGTERM, stop_signal) != SIG_ERR;
#else
	struct sigaction action{};

	action.sa_handler = stop_signal;
	sigemptyset(&action.sa_mask);
	return sigaction(SIGINT, &action, nullptr) == 0
		&& sigaction(SIGTERM, &action, nullptr) == 0
		&& std::signal(SIGPIPE, SIG_IGN) != SIG_ERR;
#endif
}

// These options turn on the shared time by default and show the CPU of each machine.
bool has_module_options(int argc, const char *argv[])
{
	for (int i = 1; i < argc; i++) {
		if (std::strcmp(argv[i], "--save") == 0 || std::strcmp(argv[i], "--restore") == 0
			|| std::strcmp(argv[i], "--noise-seed") == 0
			|| std::strcmp(argv[i], "--cpu") == 0 || std::strcmp(argv[i], "--max-delay-usec") == 0
			|| std::strcmp(argv[i], "--time") == 0 || std::strcmp(argv[i], "--device-bus") == 0
			|| std::strcmp(argv[i], "--physics") == 0 || std::strcmp(argv[i], "--physics-cycle-usec") == 0
			|| std::strcmp(argv[i], "--bus-config") == 0 || std::strcmp(argv[i], "--bus") == 0) {
			return true;
		}
	}
	return false;
}

// Both --console-port <port> and --console-port=<port> are allowed.
bool parse_console_port(int argc, const char *argv[], int &i, unsigned &port)
{
#ifdef _WIN32
	(void)argc;
	(void)argv;
	(void)i;
	(void)port;
	std::fputs("ERROR: --console-port requires POSIX\n", stderr);
	return false;
#else
	if (port != 0) {
		std::fputs("ERROR: --console-port may be specified only once\n", stderr);
		return false;
	}
	const char *value = argv[i] + 14;
	if (*value == '=') {
		value++;
	}
	else {
		value = i + 1 < argc ? argv[++i] : "";
	}
	while (*value >= '0' && *value <= '9' && port <= 65535) {
		port = port * 10 + static_cast<unsigned>(*value - '0');
		value++;
	}
	if (*value != '\0' || port == 0 || port > 65535) {
		std::fputs("ERROR: --console-port must be in the range 1-65535\n", stderr);
		return false;
	}
	return true;
#endif
}

// The words of each --machine; --cpu <module> and --bus <name>=<other> are for the host, the others are for the module.
bool parse(int argc, const char *argv[], Machines &machines, SharedTime &time, Shared &shared)
{
	DeviceBusHost &bus = shared.bus;
	PhysicsHost &physics = shared.physics;
	bool renamed = false;

	for (int i = 1; i < argc; i++) {
		if (std::strcmp(argv[i], "--machine") == 0) {
			machines.emplace_back();
			continue;
		}
		if (std::strcmp(argv[i], "--console-port") == 0 || std::strncmp(argv[i], "--console-port=", 15) == 0) {
			if (!machines.empty()) {
				std::fputs("ERROR: --console-port must precede the first --machine\n", stderr);
				return false;
			}
			if (!parse_console_port(argc, argv, i, shared.console_port)) {
				return false;
			}
			continue;
		}
		if (std::strcmp(argv[i], "--save") == 0 || std::strcmp(argv[i], "--restore") == 0
			|| std::strcmp(argv[i], "--noise-seed") == 0) {
			if (!shared.snapshots) {
				shared.snapshots = std::make_unique<Snapshots>();
			}
			const char *option = argv[i];
			if (!machines.empty() || i + 1 == argc || std::strncmp(argv[i + 1], "--", 2) == 0
				|| !shared.snapshots->parse(option, argv[++i])) {
				std::fprintf(stderr, "ERROR: invalid %s before the first --machine\n", option);
				return false;
			}
			continue;
		}
		if (machines.empty() && std::strcmp(argv[i], "--time") == 0 && i + 1 < argc) {
			time.path = argv[++i];
			continue;
		}
		if (machines.empty() && std::strcmp(argv[i], "--device-bus") == 0 && i + 1 < argc) {
			bus.path = argv[++i];
			continue;
		}
		if (machines.empty() && std::strcmp(argv[i], "--bus-config") == 0 && i + 1 < argc) {
			bus.config = argv[++i];
			continue;
		}
		if (machines.empty() && std::strcmp(argv[i], "--physics") == 0 && i + 1 < argc) {
			physics.path = argv[++i];
			continue;
		}
		if (machines.empty() && std::strcmp(argv[i], "--physics-cycle-usec") == 0 && i + 1 < argc) {
			char *end;
			physics.cycle_us = std::strtoull(argv[++i], &end, 10);
			if (end == argv[i] || *end != '\0' || physics.cycle_us == 0 || physics.cycle_us > 1000000) {
				std::fputs("ERROR: --physics-cycle-usec: 1 to 1000000 usec\n", stderr);
				return false;
			}
			continue;
		}
		if (machines.empty() && std::strcmp(argv[i], "--max-delay-usec") == 0 && i + 1 < argc) {
			char *end;
			time.max_delay_us = std::strtoull(argv[++i], &end, 10);
			if (end == argv[i] || *end != '\0' || time.max_delay_us > 1000000) {
				std::fputs("ERROR: --max-delay-usec: 0 to 1000000 usec\n", stderr);
				return false;
			}
			continue;
		}
		if (machines.empty()) {
			std::fprintf(stderr, "ERROR: %s: machine options must follow --machine\n", argv[i]);
			return false;
		}
		Machine &machine = machines.back();
		if (std::strcmp(argv[i], "--bus") == 0) {
			if (i + 1 == argc || !bus.rename(machines.size() - 1, argv[i + 1])) {
				std::fprintf(stderr, "ERROR: machine group %zu: --bus needs <name>=<other>\n", machines.size() - 1);
				return false;
			}
			renamed = true;
			i++;
			continue;
		}
		if (std::strcmp(argv[i], "--cpu") != 0) {
			machine.args.push_back(argv[i]);
			continue;
		}
		if (!machine.path.empty() || i + 1 == argc || std::strcmp(argv[i + 1], "--machine") == 0) {
			std::fprintf(stderr, "ERROR: machine group %zu: --cpu needs one module\n", machines.size() - 1);
			return false;
		}
		machine.path = argv[++i];
	}
	if (bus.path.empty() != bus.config.empty()) {
		std::fputs("ERROR: --device-bus and --bus-config need each other\n", stderr);
		return false;
	}
	if (renamed && !bus.is_used()) {
		std::fputs("ERROR: --bus needs --device-bus\n", stderr);
		return false;
	}
	if (physics.cycle_us != 0U && !physics.is_used()) {
		std::fputs("ERROR: --physics-cycle-usec needs --physics\n", stderr);
		return false;
	}
	if (shared.test != nullptr && machines.size() != shared.test->file.machines.size()) {
		std::fputs("ERROR: give each option its value before the next machine\n", stderr);
		return false;
	}
	if (shared.test != nullptr && !shared.snapshots && std::any_of(shared.test->file.steps.begin(),
		shared.test->file.steps.end(), [](const TestStep &step) { return step.kind == TestStep::Kind::save; })) {
		shared.snapshots = std::make_unique<Snapshots>();
	}
	if (shared.snapshots) {
		auto &snap = *shared.snapshots;
		snap.time = &time;
		if (shared.test) {
			shared.test->retain_output();
		}
		if (!time.path.empty() || time.max_delay_us == 0) {
			std::fputs("ERROR: snapshots require the built-in conductor and a positive --max-delay-usec\n", stderr);
			return false;
		}
		if (!snap.seeds.empty() && snap.restore.empty()) {
			std::fputs("ERROR: --noise-seed requires --restore\n", stderr);
			return false;
		}
		std::stable_sort(snap.saves.begin(), snap.saves.end(), [](const auto &a, const auto &b) {
			return a.time < b.time;
		});
	}
	if (shared.test != nullptr && time.max_delay_us == 0) {
		std::fputs("ERROR: --test requires a positive --max-delay-usec\n", stderr);
		return false;
	}
	if (machines.empty() && shared.console_port != 0) {
		std::fputs("ERROR: --console-port requires --machine\n", stderr);
	}
	return !machines.empty();
}

// is_needed: also for a single machine
bool load_time(SharedTime &time, size_t machine_num, bool is_needed)
{
	if (time.max_delay_us == 0 || (time.path.empty() && machine_num == 1 && !is_needed)) {
		return true;
	}
	if (time.path.empty()) {
		time.module = athrill_conductor();
		time.conductor = time.module->create(static_cast<uint32_t>(machine_num), time.max_delay_us * 1000U);
		return true;
	}
	auto function = reinterpret_cast<AthrillTimeModuleFunction>(
		load_module_symbol(time.path, ATHRILL_TIME_MODULE_SYMBOL));
	if (function == nullptr) {
		return false;
	}
	time.module = function();
	if (time.module == nullptr || time.module->magic != ATHRILL_TIME_MODULE_MAGIC
		|| time.module->abi != ATHRILL_TIME_MODULE_ABI) {
		std::fprintf(stderr, "ERROR: %s has another time module interface than athrill3\n", time.path.c_str());
		return false;
	}
	time.conductor = time.module->create(static_cast<uint32_t>(machine_num), time.max_delay_us * 1000U);
	return time.conductor != nullptr;
}

const AthrillCpuModule *load_module(const std::string &path)
{
	auto function = reinterpret_cast<AthrillCpuModuleFunction>(load_module_symbol(path, ATHRILL_CPU_MODULE_SYMBOL));
	const AthrillCpuModule *module = (function != nullptr) ? function() : nullptr;
	if (module == nullptr || module->magic != ATHRILL_CPU_MODULE_MAGIC) {
		std::fprintf(stderr, "ERROR: %s is not a CPU module of athrill3\n", path.c_str());
		return nullptr;
	}
	if (module->abi != ATHRILL_CPU_MODULE_ABI) {
		std::fprintf(stderr, "ERROR: %s has CPU module interface %u, athrill3 %u: build both from one core\n",
			path.c_str(), module->abi, ATHRILL_CPU_MODULE_ABI);
		return nullptr;
	}
	if (std::strcmp(module->core_version, ATHRILL_CORE_VERSION) != 0) {
		std::fprintf(stderr, "ERROR: %s has Athrill core %s, athrill3 %s: build both from one core\n",
			path.c_str(), module->core_version, ATHRILL_CORE_VERSION);
		return nullptr;
	}
	return module;
}

bool load_modules(Machines &machines)
{
	for (auto &machine : machines) {
		machine.module = machine.path.empty() ? athrill_cpu_module() : load_module(machine.path);
		if (machine.module == nullptr) {
			return false;
		}
	}
	return true;
}

AthrillSimTime advance(void *context, AthrillSimTime now)
{
	const auto *client = static_cast<const TimeClient *>(context);

	return client->time->module->advance(client->time->conductor, client->machine, now);
}

TestRun::Send sender(Machines &machines)
{
	return [&](size_t i, const uint8_t *data, uint32_t size) {
		auto &machine = machines[i];
		return machine.module->console_input(machine.handle, data, size);
	};
}

void visit(Shared &shared, snapshot::Store &store, AthrillStateMode mode)
{
	store.phase(mode);
	for (size_t i = 0; i < shared.machines->size(); i++) {
		auto &machine = (*shared.machines)[i];
		auto *parts = store.for_machine(i);
		if (mode == ATHRILL_STATE_ASK) {
			if (!conductor_running(shared.snapshots->time->conductor, i)) {
				store.refuse("machine", "", "machine has ended");
				continue;
			}
			if (shared.snapshots->stopping || interrupted.load(std::memory_order_relaxed)) {
				store.refuse("machine", "", "stop requested");
			}
		}
		machine.module->state(machine.handle, parts);
	}
	auto *parts = store.for_machine(snapshot::shared);
	shared.bus.state(parts);
	shared.physics.state(parts);
	if (shared.test && (mode == ATHRILL_STATE_ASK || store.has_test())) {
		shared.test->state(parts);
	}
	if (mode == ATHRILL_STATE_SAVE || mode == ATHRILL_STATE_CHECK || mode == ATHRILL_STATE_LOAD) {
		store.complete();
	}
}

std::vector<snapshot::Matches> must_match(Shared &shared)
{
	std::vector<snapshot::Matches> result;
	std::string scope;
	try {
		for (const auto &machine : *shared.machines) {
			scope = "machine " + std::to_string(result.size());
			auto &table = result.emplace_back();
			machine.module->identity(machine.handle, &table,
				[](void *context, const char *name, const void *value, size_t size, int contents) {
					auto &items = *static_cast<snapshot::Matches *>(context);
					auto text = contents ? snapshot::hash(value, size)
						: std::string(static_cast<const char *>(value), size);
					snapshot::require(items.emplace(name, std::move(text)).second, "duplicate " + std::string(name));
				});
			table.try_emplace("arch", machine.module->arch);
			table.try_emplace("core", machine.module->core_version);
			table.try_emplace("target", machine.module->target_version);
		}
		auto &common = result.emplace_back();
		common["system"] = snapshot::system_name();
		auto file = [&](const char *name, const std::string &path) {
			scope = std::string("machine shared: ") + name;
			common[name] = snapshot::hash_file(path);
		};
		if (shared.bus.is_used()) {
			file("bus", shared.bus.path);
			file("bus config", shared.bus.config);
		}
		if (shared.physics.is_used()) {
			file("physics", shared.physics.path);
			common["physics cycle"] = std::to_string(shared.physics.cycle_us * 1000);
		}
	}
	catch (const std::exception &e) {
		throw std::runtime_error(scope + ": " + e.what());
	}
	return result;
}

bool save(Shared &shared, AthrillSimTime boundary, const std::string &dir)
{
	snapshot::Store store;
	store.time = boundary.ns;
	store.window = shared.snapshots->time->max_delay_us * 1000;
	return store.save(dir, [&](AthrillStateMode mode) {
		visit(shared, store, mode);
		if (mode == ATHRILL_STATE_ASK && store.ok()) {
			store.must_match = must_match(shared);
		}
	});
}

void save_boundary(Shared &shared, AthrillSimTime boundary)
{
	auto &snap = *shared.snapshots;
	if (shared.test == nullptr && (snap.saves.empty() || snap.saves.front().time > boundary.ns)) {
		return;
	}
	std::lock_guard<std::mutex> lock(snap.stop);
	if (shared.test) {
		for (const auto *step : shared.test->take_saves()) {
			if (!save(shared, boundary, step->text)) {
				shared.test->save_failed(*step);
				break;
			}
		}
	}
	while (!snap.saves.empty() && snap.saves.front().time <= boundary.ns) {
		if (!save(shared, boundary, snap.saves.front().dir)) {
			snap.failed = true;
		}
		snap.saves.pop_front();
	}
}

void test_boundary(Shared &shared, AthrillSimTime boundary)
{
	auto &machines = *shared.machines;
	auto *test = shared.test;
	if (test != nullptr) {
		test->boundary(boundary, sender(machines));
	}
	if (shared.snapshots) {
		save_boundary(shared, boundary);
	}
	if (test == nullptr) {
		return;
	}
	if (test->finished()) {
		if (shared.snapshots) {
			std::lock_guard<std::mutex> lock(shared.snapshots->stop);
			shared.snapshots->stopping = true;
		}
		for (auto &machine : machines) {
			machine.module->request_stop(machine.handle);
		}
	}
	else if (test->at_point() && shared.point.load() == Shared::Point::running) {
		// Keep the conductor locked until all the copies have ended.
		auto running = Shared::Point::running;
		shared.point.compare_exchange_strong(running, Shared::Point::waiting);
		while (shared.point.load() == Shared::Point::waiting) {
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
	}
}

// The buses first: a command that comes over one is then as old as any other.
void work(void *context, AthrillSimTime boundary)
{
	auto &shared = *static_cast<Shared *>(context);
	shared.bus.work(boundary);
	shared.physics.work(boundary);
	test_boundary(shared, boundary);
}

void output(void *context, AthrillSimTime time, uint8_t data)
{
	auto &machine = *static_cast<Machine *>(context);
	machine.test->output(machine.index, time, data);
}

// All machines are ready before the first one runs, and all options are read before a program is loaded. Returns an exit
// status.
int create(Machines &machines, std::deque<TimeClient> &clients, Shared &shared)
{
	DeviceBusHost &bus = shared.bus;
	bool keyboard_claimed = false;

	for (size_t i = 0; i < machines.size(); i++) {
		Machine &machine = machines[i];
		int status = 1;

		if (shared.module_options) {
			std::fprintf(stderr, "INFO: machine %zu: %s, %u-bit addresses (core %s, target %s)\n", i,
				machine.module->arch, machine.module->address_width, machine.module->core_version,
				machine.module->target_version);
		}
		if (shared.snapshots && (!machine.module->snapshots || !machine.module->identity || !machine.module->state)) {
			std::fprintf(stderr, "ERROR: machine %zu: %s has no snapshot support\n", i, machine.module->arch);
			return 1;
		}
		machine.handle = machine.module->create(static_cast<int>(machine.args.size()), machine.args.data(),
			static_cast<uint32_t>(i), &status);
		if (machine.handle == nullptr) {
			return status == 0 ? 1 : status;
		}
		if (shared.snapshots) {
			machine.changes.temporary();
			machine.directory = machine.changes.path.string();
			machine.module->snapshots(machine.handle, machine.directory.c_str(), shared.snapshots->source != nullptr);
		}
		const auto mode = machine.module->console_mode(machine.handle);
		if (shared.test != nullptr && (mode != ATHRILL_CONSOLE_DEFAULT || machine.module->set_console_output == nullptr)) {
			std::fprintf(stderr, "ERROR: machine group %zu: --test requires a CPU with console output and no --console\n", i);
			return 1;
		}
		if (mode == ATHRILL_CONSOLE_TCP && shared.console_port == 0) {
			std::fprintf(stderr, "ERROR: machine group %zu: --console tcp requires --console-port\n", i);
			return 1;
		}
		if (mode == ATHRILL_CONSOLE_STDIO) {
			if (keyboard_claimed) {
				std::fprintf(stderr, "ERROR: machine group %zu: only one machine may use the keyboard "
					"(--console stdio)\n", i);
				return 1;
			}
			keyboard_claimed = true;
		}
	}
	for (size_t i = 0; i < machines.size(); i++) {
		Machine &machine = machines[i];
		int status = machine.module->load(machine.handle);

		if (status != 0 || interrupted.load(std::memory_order_relaxed)) {
			return status;
		}
		if (shared.test != nullptr) {
			machine.test = shared.test;
			machine.index = i;
			machine.module->set_console_output(machine.handle, output, &machine);
		}
#ifndef _WIN32
		if (shared.console_port != 0) {
			auto &console = shared.consoles.emplace_back();
			console.ops = machine.module->enable_console(machine.handle, &console.instance);
			if (console.ops == nullptr) {
				std::fprintf(stderr, "ERROR: machine group %zu: TCP console is not available\n", i);
				return 1;
			}
		}
#endif
	}
	if (shared.snapshots && shared.snapshots->source) {
		auto &snap = *shared.snapshots;
		if (!snap.source->compare(must_match(shared))) {
			return 1;
		}
	}
	if (shared.copies != nullptr) {
		for (const auto &machine : machines) {
			const char *reason = machine.module->copy_refusal == nullptr ? "CPU does not support copying"
				: machine.module->copy_refusal(machine.handle);
			if (reason != nullptr) {
				std::fprintf(stderr, "ERROR: machine group %zu: %s. Use --only to run one test\n", machine.index, reason);
				return 2;
			}
		}
	}
	for (auto &client : clients) {
		Machine &machine = machines[client.machine];

		machine.module->set_time_gate(machine.handle, advance, &client);
	}
	for (auto &machine : machines) {
		if (bus.is_used()) {
			machine.module->set_device_bus(machine.handle, bus.ops(), bus.buses());
		}
	}
	for (size_t i = 0; i < machines.size() && !interrupted.load(std::memory_order_relaxed); i++) {
		int status = machines[i].module->start(machines[i].handle);

		if (status != 0) {
			return status;
		}
	}
	if (shared.test != nullptr && !interrupted.load(std::memory_order_relaxed)) {
		for (const auto &step : shared.test->file.steps) {
			if (step.kind != TestStep::Kind::send) {
				continue;
			}
			auto &machine = machines[step.machine];
			if (machine.module->console_input == nullptr || machine.module->console_input_supported == nullptr
				|| !machine.module->console_input_supported(machine.handle)) {
				std::fprintf(stderr, "ERROR: line %zu: %s has no console input, remove send or configure a console\n",
					step.line, shared.test->file.machines[step.machine].name.c_str());
				return 1;
			}
		}
	}
	if (interrupted.load(std::memory_order_relaxed)) {
		return 1;
	}
	bool restoring = shared.snapshots && shared.snapshots->source;
	if (!bus.ready() || !shared.physics.ready(restoring)) {
		return 1;
	}
	if (restoring) {
		auto &snap = *shared.snapshots;
		auto &store = *snap.source;
		for (auto mode : {ATHRILL_STATE_CHECK, ATHRILL_STATE_LOAD, ATHRILL_STATE_LOADED}) {
			visit(shared, store, mode);
			if (!store.ok()) {
				return 1;
			}
		}
		resume_conductor(snap.time->conductor, {store.time});
		if (shared.test) {
			shared.test->restore(store.time);
		}
	}
	return 0;
}

void stop(Shared &shared, const SharedTime &time)
{
	std::unique_lock<std::mutex> lock;
	if (shared.snapshots) {
		lock = std::unique_lock<std::mutex>(shared.snapshots->stop);
		shared.snapshots->stopping = true;
	}
	for (auto &machine : *shared.machines) {
		machine.module->request_stop(machine.handle);
	}
	if (lock.owns_lock()) {
		lock.unlock();
	}
	if (time.conductor != nullptr) {
		time.module->stop(time.conductor);
	}
}

int run(Shared &shared, SharedTime &time);

int run_copies(Shared &shared, SharedTime &time)
{
	auto &test = *shared.test;
	auto &machines = *shared.machines;
	size_t threads = 1;
	for (size_t i = 0; i < machines.size(); i++) {
		if (!test.ended(i)) {
			threads++;
		}
	}
	return shared.copies->run(test, threads, interrupted, [&](const TestCase &selected) {
		// The old conductor and the original threads belong to the parent.
		time.conductor = copy_conductor(time.conductor, {test.time()});
		shared.point.store(Shared::Point::released);
		bool done = test.select(selected, sender(machines));
		if (shared.snapshots) {
			save_boundary(shared, {test.time()});
		}
		if (!done && !test.finished() && run(shared, time) == 2) {
			throw std::runtime_error("cannot restart the machine threads");
		}
		// As at the end of any run: the devices and the buses have their last messages.
		machines.clear();
		shared.bus.close();
	});
}

// Each machine in a thread of its own; one that ends leaves the others running. Returns an exit status.
int run(Shared &shared, SharedTime &time)
{
	auto &machines = *shared.machines;
	std::atomic<size_t> finished{0};
	std::vector<std::thread> threads;
	int status = 0;

	threads.reserve(machines.size());
	try {
		for (size_t i = 0; i < machines.size(); i++) {
			if (shared.test != nullptr && shared.test->ended(i)) {
				continue;
			}
			threads.emplace_back([&machine = machines[i], &time, &finished, i] {
				machine.status = machine.module->run(machine.handle);
				if (machine.test != nullptr) {
					machine.test->ended(i, machine.status);
				}
				if (time.conductor != nullptr) {
					time.module->leave(time.conductor, static_cast<uint32_t>(i));
				}
				finished.fetch_add(1, std::memory_order_relaxed);
			});
		}
	}
	catch (const std::system_error &error) {
		std::fprintf(stderr, "ERROR: machine group %zu: %s\n", threads.size(), error.what());
		status = 1;
		shared.point.store(Shared::Point::released);
		stop(shared, time);
	}
	while (finished.load(std::memory_order_relaxed) < threads.size()) {
		if (shared.point.load() == Shared::Point::waiting) {
			status = run_copies(shared, time);
			for (auto &machine : machines) {
				machine.module->request_stop(machine.handle);
			}
			shared.point.store(Shared::Point::released);
			time.module->stop(time.conductor);
			break;
		}
		if (interrupted.load(std::memory_order_relaxed)) {
			shared.point.store(Shared::Point::released);
			stop(shared, time);
			break;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	for (auto &thread : threads) {
		thread.join();
	}
	if (shared.test != nullptr && shared.test->at_point()) {
		return status;
	}
	if (machines.front().test != nullptr) {
		if (status != 0) {
			return 2;
		}
		auto &test = *machines.front().test;
		test.finish(interrupted.load(std::memory_order_relaxed));
		return test.failure().empty() ? 0 : 1;
	}
	if (interrupted.load(std::memory_order_relaxed)) {
		return 0;
	}
	for (const auto &machine : machines) {
		if (status == 0) {
			status = machine.status;
		}
	}
	return status;
}
}

// Modules stay loaded to the end of the process: their exit handlers may still run.
void *load_module_symbol(const std::string &path, const char *symbol, const char *optional, void **extra)
{
	char error[512] = "";
	// Without a directory the system would look in its own places only.
	const std::string file = (path.find('/') == std::string::npos) ? "./" + path : path;
	auto library = athrill_shared_library_open(file.c_str(), error, sizeof(error));
	if (library == nullptr) {
		std::fprintf(stderr, "ERROR: %s: %s\n", path.c_str(), error);
		return nullptr;
	}
	if (optional != nullptr) {
		*extra = athrill_shared_library_symbol(library, optional, nullptr, 0);
	}
	void *address = athrill_shared_library_symbol(library, symbol, error, sizeof(error));
	if (address == nullptr) {
		std::fprintf(stderr, "ERROR: %s has no %s: it is not such a module of athrill3\n", path.c_str(), symbol);
	}
	return address;
}

int run_machine_modules(int argc, const char *argv[], TestRun *test, TestCopies *copies)
{
	Shared shared;
	SharedTime time;
	std::deque<TimeClient> clients;
	Machines machines;

	shared.test = test;
	shared.copies = copies;
	shared.machines = &machines;
	std::vector<const char *> words;
	if (test != nullptr) {
		words.push_back("athrill3");
		for (const auto &option : test->file.options) {
			words.push_back(option.c_str());
		}
		for (const auto &machine : test->file.machines) {
			words.push_back("--machine");
			for (const auto &word : machine.words) {
				words.push_back(word.c_str());
			}
		}
		argc = static_cast<int>(words.size());
		argv = words.data();
	}
	const int error = test != nullptr ? 2 : 1;
	shared.module_options = has_module_options(argc, argv);
	if (shared.module_options || test != nullptr) {
		time.max_delay_us = 1000;
	}
	if (!parse(argc, argv, machines, time, shared)) {
		return test != nullptr ? 2 : (shared.module_options ? usage() : 1);
	}
	if (copies != nullptr) {
		if (!time.path.empty() || shared.physics.is_used()) {
			std::fputs("ERROR: copying requires the built-in conductor and no --physics. Use --only\n", stderr);
			return 2;
		}
		auto reason = copies->process.refusal(1);
		if (!reason.empty()) {
			std::fprintf(stderr, "ERROR: %s. Use --only to run one test\n", reason.c_str());
			return 2;
		}
	}
	copying.store(copies != nullptr || shared.snapshots != nullptr, std::memory_order_relaxed);
	if (!install_signals()) {
		std::fputs("ERROR: cannot install the signal handlers\n", stderr);
		return error;
	}
#ifdef _WIN32
	winsock_init();
#endif
	if (shared.snapshots && !shared.snapshots->restore.empty()) {
		auto &snap = *shared.snapshots;
		snap.source = std::make_unique<snapshot::Store>();
		if (!snap.source->open(snap.restore, snap.seeds)) {
			return error;
		}
		if (snap.source->must_match.size() != machines.size() + 1) {
			std::fprintf(stderr, "ERROR: snapshot: machine shared: wrong machine count: needs %zu, this is %zu\n",
				snap.source->must_match.size() - 1, machines.size());
			return error;
		}
		if (snap.source->window != time.max_delay_us * 1000) {
			std::fprintf(stderr, "ERROR: snapshot: machine shared: --max-delay-usec: needs %llu ns, this is %llu ns\n",
				static_cast<unsigned long long>(snap.source->window),
				static_cast<unsigned long long>(time.max_delay_us * 1000));
			return error;
		}
	}
	bool needs_time = shared.is_used() || test != nullptr || shared.snapshots != nullptr;
	if (!load_modules(machines) || !load_time(time, machines.size(), needs_time)) {
		return error;
	}
	const uint64_t window_ns = (time.conductor != nullptr) ? time.max_delay_us * 1000U : 0U;
	if (!shared.bus.load(machines.size(), window_ns, shared.snapshots != nullptr)
		|| !shared.physics.load(window_ns, shared.snapshots != nullptr,
			shared.snapshots != nullptr && shared.snapshots->source != nullptr)) {
		return error;
	}
	if ((shared.is_used() || test != nullptr || (shared.snapshots && !shared.snapshots->saves.empty()))
		&& time.conductor != nullptr) {
		time.module->set_boundary(time.conductor, work, &shared);
	}
	for (size_t i = 0; time.conductor != nullptr && i < machines.size(); i++) {
		clients.push_back({&time, static_cast<uint32_t>(i)});
	}
	int status;
	try {
		status = create(machines, clients, shared);
	}
	catch (const std::exception &e) {
		std::fprintf(stderr, "ERROR: snapshot: %s\n", e.what());
		return error;
	}
	if (status != 0 || interrupted.load(std::memory_order_relaxed)) {
		return test != nullptr ? 2 : status;
	}
#ifndef _WIN32
	ConsoleServer server(std::move(shared.consoles));
	if (shared.console_port != 0 && !server.start(shared.console_port)) {
		return error;
	}
#endif
	if (shared.snapshots && shared.snapshots->source) {
		shared.point.store(Shared::Point::released);
		test_boundary(shared, {shared.snapshots->source->time});
		shared.point.store(Shared::Point::running);
	}
	else if (shared.snapshots && !shared.snapshots->saves.empty() && shared.snapshots->saves.front().time == 0) {
		// Physics has already worked at zero. The first regular test boundary is one window later.
		save_boundary(shared, {0});
	}
	if (test != nullptr && test->at_point()) {
		status = run_copies(shared, time);
	}
	else if (test == nullptr || !test->finished()) {
		status = run(shared, time);
	}
	else {
		status = test->failure().empty() ? 0 : 1;
	}
	if (shared.snapshots && shared.snapshots->finish()) {
		return 1;
	}
	return status;
}
