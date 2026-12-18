#include "machine_cli.h"

#include <cstdio>
#include <cstring>

bool has_machine_groups(int argc, const char *argv[])
{
	for (int i = 1; i < argc; i++) {
		if (std::strcmp(argv[i], "--machine") == 0) {
			return true;
		}
	}
	return false;
}

#if defined(ATHRILL_ENABLE_MULTI_INSTANCE) && defined(ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE)
#include "machine/athrill_machine.h"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <memory>
#include <system_error>
#include <thread>
#include <vector>

extern "C" {
#include "target/target_os_api.h"
}

namespace {
static std::atomic<bool> interrupted{false};
static_assert(std::atomic<bool>::is_always_lock_free, "signal flag must be lock-free");

void stop_signal(int)
{
	// Only the coordinating thread may access the machine handles.
	if (interrupted.exchange(true, std::memory_order_relaxed)) {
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

struct OptionsDeleter {
	void operator()(CmdOptionType *options) const
	{
		std::free(options->load_file.data);
		delete options;
	}
};

struct FileCloser {
	void operator()(FILE *stream) const
	{
		std::fclose(stream);
	}
};

struct Group {
	std::unique_ptr<CmdOptionType, OptionsDeleter> options{new CmdOptionType{}};
	std::unique_ptr<FILE, FileCloser> console;
	std::unique_ptr<FILE, FileCloser> log;
	AthrillMachine::Handle machine;
	int status = 0;
};

bool open_output(std::unique_ptr<FILE, FileCloser> &stream, const char *path)
{
	if (path == nullptr) {
		return true;
	}
	stream.reset(std::fopen(path, "wb"));
	if (!stream) {
		std::fprintf(stderr, "ERROR: cannot open output file %s\n", path);
		return false;
	}
	return true;
}

int create_groups(int argc, const char *argv[], std::vector<Group> &groups)
{
	if (std::strcmp(argv[1], "--machine") != 0) {
		std::fputs("ERROR: machine options must follow --machine\n", stderr);
		return 1;
	}
	for (int start = 1; start < argc;) {
		int end = start + 1;
		while (end < argc && std::strcmp(argv[end], "--machine") != 0) {
			end++;
		}
		const size_t index = groups.size();
		Group &group = groups.emplace_back();
		const char *console = nullptr;
		const char *log = nullptr;
		if (!parse_machine_args(end - start, argv + start, group.options.get(), &console, &log, static_cast<unsigned>(index))
			|| !open_output(group.console, console) || !open_output(group.log, log)) {
			std::fprintf(stderr, "ERROR: machine group %zu: invalid options or output files\n", index);
			return 1;
		}
		MachineError error;
		group.machine = AthrillMachine::create(*group.options, error);
		if (!group.machine) {
			std::fprintf(stderr, "ERROR: machine group %zu: creation failed\n", index);
			return error.exit_status;
		}
		group.machine->set_output(group.console ? group.console.get() : stdout,
			group.log ? group.log.get() : stderr);
		start = end;
		if (interrupted.load(std::memory_order_relaxed)) {
			return 0;
		}
	}
	for (size_t i = 0; i < groups.size(); i++) {
		MachineError error = groups[i].machine->start_background();
		if (error.code != MachineError::Code::none) {
			std::fprintf(stderr, "ERROR: machine group %zu: initialization failed\n", i);
			return error.exit_status;
		}
		if (interrupted.load(std::memory_order_relaxed)) {
			return 0;
		}
	}
	return 0;
}

void stop_groups(std::vector<Group> &groups)
{
	for (auto &group : groups) {
		group.machine->request_stop();
	}
}

int execute_groups(std::vector<Group> &groups)
{
	std::atomic<size_t> finished{0};
	std::vector<std::thread> threads;
	threads.reserve(groups.size());
	int status = 0;
	try {
		for (auto &group : groups) {
			threads.emplace_back([&group, &finished] {
				group.status = group.machine->run();
				finished.fetch_add(1, std::memory_order_relaxed);
			});
		}
	}
	catch (const std::system_error &error) {
		std::fprintf(stderr, "ERROR: machine group %zu: %s\n", threads.size(), error.what());
		status = 1;
		stop_groups(groups);
	}
	while (finished.load(std::memory_order_relaxed) < threads.size()) {
		if (interrupted.load(std::memory_order_relaxed)) {
			stop_groups(groups);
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
	for (const auto &group : groups) {
		if (status == 0 && group.status != 0) {
			status = group.status;
		}
	}
	return status;
}
}

bool machine_groups_supported()
{
	return true;
}

int run_machine_groups(int argc, const char *argv[])
{
	if (!install_signals()) {
		std::fputs("ERROR: cannot install machine signal handlers\n", stderr);
		return 1;
	}
	winsock_init();
	std::vector<Group> groups;
	int status = create_groups(argc, argv, groups);
	if (status != 0 || interrupted.load(std::memory_order_relaxed)) {
		return status;
	}
	return execute_groups(groups);
}
#else
bool machine_groups_supported()
{
	return false;
}

int run_machine_groups(int, const char *[])
{
	std::fputs("ERROR: --machine requires a build with ATHRILL_ENABLE_MULTI_INSTANCE=ON and a target declaring ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE\n", stderr);
	return 1;
}
#endif
