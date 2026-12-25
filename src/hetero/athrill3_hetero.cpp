/*
 * athrill3-hetero: machines with different CPUs in one process. It knows no
 * CPU itself: each kind comes in a CPU module (inc/athrill_cpu_module.h).
 */
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <deque>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "athrill_cpu_module.h"
#include "athrill_version.h"
extern "C" {
#include "shared_library.h"
}

namespace {
std::atomic<bool> interrupted{false};
static_assert(std::atomic<bool>::is_always_lock_free, "signal flag must be lock-free");

// An AthrillMachine of 32 or 64 bits, behind its module's interface.
struct Machine {
	std::string path;			// of its module
	std::vector<const char *> args;		// for its module
	const AthrillCpuModule *module = nullptr;
	AthrillCpuMachine *handle = nullptr;
	int status = 0;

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

int usage()
{
	std::fputs("Usage: athrill3-hetero --machine --cpu <module> <options> <load_file> "
		"[--machine --cpu <module> <options> <load_file> ...]\n"
		"  --cpu <module>  the CPU's module, a library that a target builds with ATHRILL_BUILD_CPU_MODULE=ON\n"
		"  <options>       as after athrill3 --machine; --console tcp is not available\n", stderr);
	return 1;
}

void stop_signal(int)
{
	// Only the coordinating thread may access the machines.
	if (interrupted.exchange(true, std::memory_order_relaxed)) {
		std::_Exit(1);
	}
}

bool install_signals()
{
	struct sigaction action{};

	action.sa_handler = stop_signal;
	sigemptyset(&action.sa_mask);
	return sigaction(SIGINT, &action, nullptr) == 0
		&& sigaction(SIGTERM, &action, nullptr) == 0
		&& std::signal(SIGPIPE, SIG_IGN) != SIG_ERR;
}

// The words of each --machine; --cpu <module> is for the host, the others are for the module.
bool parse(int argc, const char *argv[], Machines &machines)
{
	for (int i = 1; i < argc; i++) {
		if (std::strcmp(argv[i], "--machine") == 0) {
			machines.emplace_back();
			continue;
		}
		if (machines.empty()) {
			std::fprintf(stderr, "ERROR: %s: options must follow --machine\n", argv[i]);
			return false;
		}
		Machine &machine = machines.back();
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
	for (size_t i = 0; i < machines.size(); i++) {
		if (machines[i].path.empty()) {
			std::fprintf(stderr, "ERROR: machine group %zu: --cpu <module> is missing\n", i);
			return false;
		}
	}
	return !machines.empty();
}

// Modules stay loaded to the end of the process: their exit handlers may still run.
const AthrillCpuModule *load_module(const std::string &path)
{
	char error[512] = "";
	// Without a directory the system would look in its own places only.
	const std::string file = (path.find('/') == std::string::npos) ? "./" + path : path;
	auto library = athrill_shared_library_open(file.c_str(), error, sizeof(error));
	if (library == nullptr) {
		std::fprintf(stderr, "ERROR: %s: %s\n", path.c_str(), error);
		return nullptr;
	}
	auto function = reinterpret_cast<AthrillCpuModuleFunction>(
		athrill_shared_library_symbol(library, ATHRILL_CPU_MODULE_SYMBOL, error, sizeof(error)));
	const AthrillCpuModule *module = (function != nullptr) ? function() : nullptr;
	if (module == nullptr || module->magic != ATHRILL_CPU_MODULE_MAGIC) {
		std::fprintf(stderr, "ERROR: %s is not a CPU module of athrill3-hetero\n", path.c_str());
		return nullptr;
	}
	if (module->abi != ATHRILL_CPU_MODULE_ABI) {
		std::fprintf(stderr, "ERROR: %s has CPU module interface %u, athrill3-hetero %u: build both from one core\n",
			path.c_str(), module->abi, ATHRILL_CPU_MODULE_ABI);
		return nullptr;
	}
	if (std::strcmp(module->core_version, ATHRILL_CORE_VERSION) != 0) {
		std::fprintf(stderr, "ERROR: %s has Athrill core %s, athrill3-hetero %s: build both from one core\n",
			path.c_str(), module->core_version, ATHRILL_CORE_VERSION);
		return nullptr;
	}
	return module;
}

bool load_modules(Machines &machines)
{
	for (auto &machine : machines) {
		machine.module = load_module(machine.path);
		if (machine.module == nullptr) {
			return false;
		}
	}
	return true;
}

// All machines are ready before the first one runs. Returns an exit status.
int create(Machines &machines)
{
	bool keyboard_claimed = false;

	for (size_t i = 0; i < machines.size() && !interrupted.load(std::memory_order_relaxed); i++) {
		Machine &machine = machines[i];
		int status = 1;

		std::fprintf(stderr, "INFO: machine %zu: %s, %u-bit addresses (core %s, target %s)\n", i, machine.module->arch,
			machine.module->address_width, machine.module->core_version, machine.module->target_version);
		machine.handle = machine.module->create(static_cast<int>(machine.args.size()), machine.args.data(),
			static_cast<uint32_t>(i), &status);
		if (machine.handle == nullptr) {
			return status;
		}
		if (machine.module->uses_keyboard(machine.handle)) {
			if (keyboard_claimed) {
				std::fprintf(stderr, "ERROR: machine group %zu: only one machine may use the keyboard (--console stdio)\n", i);
				return 1;
			}
			keyboard_claimed = true;
		}
	}
	for (size_t i = 0; i < machines.size() && !interrupted.load(std::memory_order_relaxed); i++) {
		int status = machines[i].module->start(machines[i].handle);

		if (status != 0) {
			return status;
		}
	}
	return 0;
}

void stop(Machines &machines)
{
	for (auto &machine : machines) {
		machine.module->request_stop(machine.handle);
	}
}

// Each machine in a thread of its own; one that ends leaves the others running. Returns an exit status.
int run(Machines &machines)
{
	std::atomic<size_t> finished{0};
	std::vector<std::thread> threads;
	int status = 0;

	threads.reserve(machines.size());
	try {
		for (auto &machine : machines) {
			threads.emplace_back([&machine, &finished] {
				machine.status = machine.module->run(machine.handle);
				finished.fetch_add(1, std::memory_order_relaxed);
			});
		}
	}
	catch (const std::system_error &error) {
		std::fprintf(stderr, "ERROR: machine group %zu: %s\n", threads.size(), error.what());
		status = 1;
		stop(machines);
	}
	while (finished.load(std::memory_order_relaxed) < threads.size()) {
		if (interrupted.load(std::memory_order_relaxed)) {
			stop(machines);
			break;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	for (auto &thread : threads) {
		thread.join();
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

int main(int argc, const char *argv[])
{
	Machines machines;

	if (argc == 1) {
		return usage();
	}
	if (!parse(argc, argv, machines)) {
		return usage();
	}
	if (!install_signals()) {
		std::fputs("ERROR: cannot install the signal handlers\n", stderr);
		return 1;
	}
	if (!load_modules(machines)) {
		return 1;
	}
	int status = create(machines);
	if (status != 0 || interrupted.load(std::memory_order_relaxed)) {
		return status;
	}
	return run(machines);
}
