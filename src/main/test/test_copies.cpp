#include "test_copies.h"

#include <algorithm>
#include <cstdio>
#include <iostream>
#include <thread>

#if defined(__APPLE__) || defined(__linux__)
#include <cerrno>
#include <chrono>
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>

namespace {
struct Copy {
	pid_t pid = 0;
	FILE *messages = nullptr;
	FILE *result = nullptr;

	~Copy()
	{
		if (messages != nullptr) {
			fclose(messages);
		}
		if (result != nullptr) {
			fclose(result);
		}
	}
};

bool write_text(FILE *file, const std::string &text)
{
	size_t size = text.size();
	return fwrite(&size, sizeof(size), 1, file) == 1 && fwrite(text.data(), 1, size, file) == size;
}

bool read_text(FILE *file, std::string &text)
{
	size_t size;
	if (fread(&size, sizeof(size), 1, file) != 1) {
		return false;
	}
	text.resize(size);
	return fread(text.data(), 1, size, file) == size;
}

bool save(FILE *file, const TestResult &result)
{
	return fwrite(&result.time, sizeof(result.time), 1, file) == 1
		&& write_text(file, result.summary) && write_text(file, result.failure)
		&& write_text(file, result.tail) && write_text(file, result.record) && fflush(file) == 0;
}

bool load(FILE *file, TestResult &result)
{
	rewind(file);
	return fread(&result.time, sizeof(result.time), 1, file) == 1
		&& read_text(file, result.summary) && read_text(file, result.failure)
		&& read_text(file, result.tail) && read_text(file, result.record);
}

void watch_parent(pid_t parent)
{
	while (getppid() == parent) {
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	_exit(1);
}

void child(Copy &copy, pid_t parent, const ProcessCopy &process, const std::function<void()> &run)
{
	std::signal(SIGINT, SIG_DFL);
	std::signal(SIGTERM, SIG_DFL);
	int fd = fileno(copy.messages);
	if (dup2(fd, STDOUT_FILENO) < 0 || dup2(fd, STDERR_FILENO) < 0) {
		_exit(2);
	}
	try {
		std::thread(watch_parent, parent).detach();
		auto reason = process.own_files();
		if (!reason.empty()) {
			fprintf(stderr, "ERROR: %s\n", reason.c_str());
			_exit(2);
		}
		run();
	}
	catch (const std::exception &error) {
		fprintf(stderr, "ERROR: %s\n", error.what());
		_exit(2);
	}
	std::cout.flush();
	std::cerr.flush();
	_exit(fflush(nullptr) == 0 ? 0 : 2);
}

void fail(TestResult &result, const std::string &reason)
{
	result.failure = result.name + ": " + reason;
	result.summary = "FAIL " + result.failure + '\n';
}

void collect(Copy &copy, TestResult &result, int status)
{
	copy.pid = 0;
	if (WIFSIGNALED(status)) {
		fail(result, "the test's process ended by signal " + std::to_string(WTERMSIG(status)));
	}
	else if (!WIFEXITED(status) || WEXITSTATUS(status) != 0 || !load(copy.result, result)) {
		fail(result, "the test's process could not return a result");
	}
}

void messages(Copy &copy, const std::string &name)
{
	if (copy.messages == nullptr) {
		return;
	}
	rewind(copy.messages);
	char data[8192];
	size_t count = fread(data, 1, sizeof(data), copy.messages);
	if (count == 0) {
		return;
	}
	std::cout << "== " << name << '\n';
	char last;
	do {
		std::cout.write(data, count);
		last = data[count - 1];
		count = fread(data, 1, sizeof(data), copy.messages);
	} while (count != 0);
	if (last != '\n') {
		std::cout << '\n';
	}
}

void cancel(std::vector<Copy> &copies)
{
	for (auto &copy : copies) {
		if (copy.pid > 0) {
			kill(copy.pid, SIGTERM);
		}
	}
	std::this_thread::sleep_for(std::chrono::milliseconds(50));
	for (auto &copy : copies) {
		if (copy.pid > 0) {
			kill(copy.pid, SIGKILL);
			while (waitpid(copy.pid, nullptr, 0) < 0 && errno == EINTR) {
			}
		}
	}
}
}
#endif

int TestCopies::run(TestRun &test, size_t threads, const std::atomic<bool> &interrupted,
	const std::function<void(const TestCase &)> &resume)
{
	auto reason = process.refusal(threads);
	if (!reason.empty()) {
		std::cerr << "ERROR: cannot copy the process: " << reason << ". Use --only to run one test\n";
		return 2;
	}
#if defined(__APPLE__) || defined(__linux__)
	const auto &tests = test.file.tests;
	if (jobs == 0) {
		jobs = std::max<size_t>(1, std::thread::hardware_concurrency() / test.file.machines.size());
	}
	std::vector<Copy> copies(tests.size());
	results.resize(tests.size());
	std::cout.flush();
	std::cerr.flush();
	if (fflush(nullptr) != 0) {
		std::cerr << "ERROR: cannot flush the output before copying\n";
		return 2;
	}
	pid_t parent = getpid();
	size_t next = 0;
	size_t running = 0;
	while (next < tests.size() || running != 0) {
		if (interrupted.load(std::memory_order_relaxed)) {
			cancel(copies);
			std::cerr << "FAIL " << name << ": interrupted\n";
			return 1;
		}
		while (next < tests.size() && running < jobs && !interrupted.load(std::memory_order_relaxed)) {
			auto &copy = copies[next];
			const auto &selected = tests[next];
			results[next].name = name + ": " + selected.name;
			copy.messages = tmpfile();
			copy.result = tmpfile();
			if (copy.messages == nullptr || copy.result == nullptr) {
				cancel(copies);
				std::cerr << "ERROR: cannot open temporary files for the test results\n";
				return 2;
			}
			process.inherit(fileno(copy.messages));
			process.inherit(fileno(copy.result));
			copy.pid = fork();
			if (copy.pid == 0) {
				child(copy, parent, process, [&] {
					resume(selected);
					if (!save(copy.result, test_result(test, name))) {
						_exit(2);
					}
				});
			}
			if (copy.pid < 0) {
				std::perror("ERROR: cannot fork a test");
				cancel(copies);
				return 2;
			}
			running++;
			next++;
		}
		bool finished = false;
		for (size_t i = 0; i < next; i++) {
			auto &copy = copies[i];
			if (copy.pid <= 0) {
				continue;
			}
			int status;
			pid_t pid = waitpid(copy.pid, &status, WNOHANG);
			if (pid > 0) {
				collect(copy, results[i], status);
				running--;
				finished = true;
			}
			else if (pid < 0 && errno != EINTR) {
				copy.pid = 0;
				cancel(copies);
				std::cerr << "ERROR: cannot wait for a test process\n";
				return 2;
			}
		}
		if (!finished) {
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
	}
	for (size_t i = 0; i < copies.size(); i++) {
		messages(copies[i], tests[i].name);
	}
	return 0;
#else
	(void)test;
	(void)interrupted;
	(void)resume;
	return 2;
#endif
}
