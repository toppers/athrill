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
#include "machine_modules.h"
#include "test/test_copies.h"

#include <charconv>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace {
bool option(int argc, const char *argv[], int &i, const char *name, std::string &file)
{
	size_t length = std::strlen(name);
	if (std::strncmp(argv[i], name, length) != 0 || !file.empty()) {
		return false;
	}
	if (argv[i][length] == '=') {
		file = argv[i] + length + 1;
	}
	else if (argv[i][length] == '\0' && i + 1 < argc && std::strncmp(argv[i + 1], "--", 2) != 0) {
		file = argv[++i];
	}
	return !file.empty();
}

bool open_output(std::ofstream &out, const std::string &name)
{
	if (name.empty()) {
		return true;
	}
	out.open(name, std::ios::binary);
	if (!out) {
		std::cerr << "ERROR: cannot open " << name << " for writing\n";
		return false;
	}
	return true;
}
}

int run_test_file(int argc, const char *argv[])
{
	std::string name, record, junit, jobs, only;
	for (int i = 1; i < argc; i++) {
		if (!option(argc, argv, i, "--test", name) && !option(argc, argv, i, "--record", record)
			&& !option(argc, argv, i, "--junit", junit) && !option(argc, argv, i, "--jobs", jobs)
			&& !option(argc, argv, i, "--only", only)) {
			name.clear();
			break;
		}
	}
	if (name.empty()) {
		std::cerr << "Usage: athrill3 --test <file> [--record <file>] [--junit <file>] [--jobs <n>] [--only <name>]\n";
		return 2;
	}
	std::ifstream input(name, std::ios::binary);
	if (!input) {
		std::cerr << "ERROR: cannot open test file " << name << '\n';
		return 2;
	}
	TestFile file;
	std::string error;
	if (!file.read(input, error)) {
		std::cerr << "ERROR: " << name << ':' << error << '\n';
		return 2;
	}
	if (file.tests.empty() && (!only.empty() || !jobs.empty())) {
		std::cerr << "ERROR: --only and --jobs require named tests\n";
		return 2;
	}
	size_t parallel = 0;
	if (!jobs.empty()) {
		auto end = jobs.data() + jobs.size();
		auto number = std::from_chars(jobs.data(), end, parallel);
		if (number.ec != std::errc() || number.ptr != end || parallel == 0) {
			std::cerr << "ERROR: give --jobs a positive whole number\n";
			return 2;
		}
	}
	const TestCase *selected = nullptr;
	if (!only.empty()) {
		for (const auto &test : file.tests) {
			if (test.name == only) {
				selected = &test;
			}
		}
		if (selected == nullptr) {
			std::cerr << "ERROR: no test named " << only << " in " << name << '\n';
			return 2;
		}
	}
	std::error_code ec;
	if ((!record.empty() && std::filesystem::equivalent(name, record, ec))
		|| (!junit.empty() && std::filesystem::equivalent(name, junit, ec))
		|| (!record.empty() && !junit.empty() && (record == junit || std::filesystem::equivalent(record, junit, ec)))) {
		std::cerr << "ERROR: use separate files for --test, --record and --junit\n";
		return 2;
	}
	std::ofstream log, xml;
	if (!open_output(log, record) || !open_output(xml, junit)) {
		return 2;
	}
	const std::filesystem::path path(name);
	if (path.has_parent_path()) {
		std::filesystem::current_path(path.parent_path(), ec);
		if (ec) {
			std::cerr << "ERROR: cannot enter " << path.parent_path() << ": " << ec.message() << '\n';
			return 2;
		}
	}
	TestRun run(file, !record.empty(), selected);
	// The reports belong to the host. Take the list of open descriptors before loading any machine.
	TestCopies copies;
	copies.name = path.filename().string();
	copies.jobs = parallel;
	bool multiple = !file.tests.empty() && selected == nullptr;
	int status = run_machine_modules(0, nullptr, &run, multiple ? &copies : nullptr);
	if (multiple && run.at_point()) {
		if (status != 0) {
			return status;
		}
		return test_report(copies.results, copies.name, std::cout, record.empty() ? nullptr : &log,
			junit.empty() ? nullptr : &xml);
	}
	if (status != 2) {
		test_report(run, path.filename().string(), std::cout, record.empty() ? nullptr : &log,
			junit.empty() ? nullptr : &xml);
	}
	return status;
}

bool machine_groups_supported()
{
	return true;
}

int run_machine_groups(int argc, const char *argv[])
{
	return run_machine_modules(argc, argv);
}
#else
int run_test_file(int, const char *[])
{
	std::fputs("ERROR: --test requires ATHRILL_ENABLE_MULTI_INSTANCE=ON "
		"and a target declaring ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE\n", stderr);
	return 2;
}

bool machine_groups_supported()
{
	return false;
}

int run_machine_groups(int, const char *[])
{
	std::fputs("ERROR: --machine requires a build with ATHRILL_ENABLE_MULTI_INSTANCE=ON "
		"and a target declaring ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE\n", stderr);
	return 1;
}
#endif
