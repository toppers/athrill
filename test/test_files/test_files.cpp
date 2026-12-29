#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <sstream>
#include <thread>

#include "athrill_cpu_module.h"
#include "athrill_version.h"
#include "machine_cli.h"
#include "machine_modules.h"
#include "test/test_report.h"

namespace {
void check(bool ok, const char *what)
{
	if (!ok) {
		std::fprintf(stderr, "FAIL %s\n", what);
		std::exit(1);
	}
}

TestFile parse(const std::string &text)
{
	std::istringstream input(text);
	TestFile file;
	std::string error;
	if (!file.read(input, error)) {
		check(false, error.c_str());
	}
	return file;
}

void parser()
{
	auto file = parse(R"(  # comment
options --max-delay-usec 10
machine a -m "a b" ${ATHRILL_TEST_WORD}/a.elf
limit 9s
a: wait "a\n\r\t\\\"\x00é" within 1us
pause 0ms
never "x" for 3ms
send "x"
)");
	check(file.options.size() == 2 && file.machines[0].words[1] == "a b"
		&& file.machines[0].words[2] == "two words/a.elf", "words");
	check(file.steps[1].text == std::string("a\n\r\t\\\"\0é", 9) && file.steps[1].duration == 1000, "text");
	check(file.steps[0].duration == 9000000000ULL && file.steps[3].duration == 3000000, "time");
	auto save = parse("machine a first\nmachine b second\nsave \"a directory\"");
	check(save.steps[0].kind == TestStep::Kind::save && save.steps[0].text == "a directory", "save");
	const char *bad[] = {
		"save", "a: save \"dir\"", "save \"\"", "save \"dir\" extra", "save \"a\\x00b\"",
		"options --time x", "machine a x", "machine b", "machine b \"x", "machine b ${ATHRILL_TEST_UNSET}",
		"machine b ${", "machine b --machine", "machine b --console tcp", "machine b --console-port=10",
		"unknown", "wait x", "wait \"\"", "wait \"x", "wait \"x\\", "wait \"\\xG1\"", "wait \"\\x0\"",
		"wait \"\\q\"", "wait \"x\" for 2s", "never \"x\" within 2s", "send \"x\" more", "wait \"x\" within",
		"pause -1s", "limit 1.5s", "pause 1", "limit 2m", "limit 18446744073709551615s", "pause 1s more",
		"b: wait \"x\"", "a: limit 1s", "a: pause 1ms", "a:", "machine b x\nwait \"x\"",
		"pause 1s\nmachine b x", "test \"\"", "test \"x\\n\"", "test \"x\\t\"", "test \"\\xFF\"", "test \"\\x7F\"", "test \"\\xC2\\x85\"", "test \"x\" extra",
		"test \"x\"\ntest \"y\"", "test \"x\"\nmachine b x"
	};
	for (const auto *line : bad) {
		std::istringstream input(std::string("# comment\nmachine a x\n") + line);
		TestFile invalid;
		std::string error;
		const char *number = std::string(line).find('\n') == std::string::npos ? "3: " : "4: ";
		check(!invalid.read(input, error) && error.find(number) == 0, line);
	}
	for (const auto *line : {"", "machine a x\n", "wait \"x\"", "machine", "options", "options x\noptions y"}) {
		std::istringstream input(line);
		TestFile invalid;
		std::string error;
		const char *number = std::string(line).find('\n') == std::string::npos ? "1: " : "2: ";
		check(!invalid.read(input, error) && error.find(number) == 0, line);
	}
	std::puts("PASS parser and error lines");
}

void write(TestRun &run, size_t machine, uint64_t ns, const std::string &text)
{
	for (unsigned char c : text) {
		run.output(machine, {ns}, c);
	}
}

constexpr uint64_t ms = 1000000;

void cases()
{
	auto file = parse(R"(machine a x
limit 1ms
never "bad"
test "first"
pause 1ms
test "next"
wait "ok"
)");
	check(file.tests[0].first == 2 && file.tests[0].end == 3 && file.tests[1].end == 4, "ranges");
	TestRun start(file, true);
	check(!start.boundary({ms}, {}) && start.at_point() && start.completed() == 2, "point");
	TestRun first(start);
	check(!first.select(file.tests[0], {}) && first.boundary({2 * ms}, {}) && first.completed() == 3, "first");
	TestRun next(start);
	check(!next.select(file.tests[1], {}) && next.boundary({2 * ms}, {}) &&
		next.failure() == "not seen within 1 ms", "common limit");
	TestRun watched(start);
	watched.select(file.tests[1], {});
	write(watched, 0, ms + 1, "bad ok");
	check(watched.boundary({2 * ms}, {}) && watched.failed_step()->line == 3, "common never");
	TestRun only(file, true, &file.tests[1]);
	only.boundary({ms}, {});
	only.boundary({2 * ms}, {});
	auto result = test_result(next, "a.test");
	check(result.record == test_result(only, "a.test").record, "same record");
	std::ostringstream summary, record, junit;
	check(test_report({test_result(first, "a.test"), result}, "a.test", summary, &record, &junit) == 1
		&& summary.str().find("FAIL a.test: 1 of 2 tests") != std::string::npos
		&& record.str().find("== next\n" + result.record) != std::string::npos
		&& junit.str().find("tests=\"2\" failures=\"1\" time=\"0.004\"") != std::string::npos, "reports");
	auto empty = parse("machine a x\ntest \"a\"\npause 0ms");
	TestRun ended(empty);
	ended.ended(0, 0);
	ended.finish(false);
	check(!ended.at_point() && ended.failure() == "all machines have ended", "no machines left at the point");
	TestRun immediate(empty);
	check(!immediate.boundary({ms}, {}) && immediate.at_point() && immediate.select(empty.tests[0], {}), "no start");
}

void waits()
{
	auto file = parse(R"(machine a x
machine b y
limit 1ms
a: wait "hello"
a: wait "next" within 2ms
pause 1us
b: wait "old"
a: wait "next"
)");
	TestRun run(file);
	write(run, 0, 1, "he");
	write(run, 1, 3, "old");
	check(!run.boundary({ms}, {}) && run.completed() == 1, "split");
	write(run, 0, ms + 2, "l\rlo next");
	check(!run.boundary({2 * ms}, {}) && run.completed() == 3, "several at the limit");
	check(!run.boundary({3 * ms}, {}) && run.completed() == 5, "earlier output and pause rounded up");
	check(run.boundary({4 * ms}, {}) && run.failure() == "not seen within 1 ms", "wait consumes its match");
	auto timeout = parse("machine a x\nwait \"x\" within 1001us");
	TestRun rounded(timeout);
	check(!rounded.boundary({ms}, {}) && !rounded.boundary({2 * ms}, {}) && rounded.boundary({3 * ms}, {})
		&& !rounded.failure().empty(), "rounded timeout");
}

void never()
{
	auto file = parse("machine a x\nnever \"bad\"\nwait \"ok\"\nwait \"later\"");
	TestRun run(file);
	write(run, 0, 1, "bad");
	check(!run.boundary({ms}, {}), "never starts here");
	write(run, 0, ms + 1, "ba");
	check(!run.boundary({2 * ms}, {}), "never split");
	write(run, 0, 2 * ms + 1, "d ok");
	check(run.boundary({3 * ms}, {}) && run.failed_step()->line == 2 && run.failure().find("wait \"ok\"") != std::string::npos,
		"never beats wait");
	auto timed = parse("machine a x\nnever \"x\" for 1ms\nwait \"x\"");
	TestRun fail(timed);
	fail.boundary({ms}, {});
	write(fail, 0, ms + 1, "x");
	check(fail.boundary({2 * ms}, {}) && fail.failed_step()->line == 2, "never at deadline");
	TestRun pass(timed);
	pass.boundary({ms}, {});
	check(!pass.boundary({2 * ms}, {}), "never expires");
	write(pass, 0, 2 * ms + 1, "x");
	check(pass.boundary({3 * ms}, {}) && pass.failure().empty(), "allowed after never");
}

void ends()
{
	auto file = parse("machine a x\nmachine b y\nb: wait \"ok\"");
	TestRun success(file);
	success.boundary({ms}, {});
	write(success, 1, ms + 1234, "ok");
	success.ended(0, 0);
	success.ended(1, 0);
	success.finish(false);
	check(success.failure().empty() && success.time() == ms + 1234, "last output after join");
	TestRun gone(file);
	gone.ended(1, 0);
	check(gone.boundary({ms}, {}) && gone.failure() == "b has ended", "machine ended");
	TestRun failed(file);
	failed.ended(0, 7);
	check(failed.boundary({ms}, {}) && failed.failure() == "a stopped with status 7", "other machine failed");
	auto pause = parse("machine a x\npause 1s");
	TestRun all(pause);
	all.ended(0, 0);
	all.finish(false);
	check(all.failure() == "all machines have ended", "all ended");
	TestRun interrupted(file);
	interrupted.finish(true);
	check(interrupted.failure() == "interrupted", "interrupt");
}

void pieces()
{
	auto file = parse("machine a x\nsend \"abc\\x00e\"\nwait \"ok\"");
	TestRun run(file);
	std::string input;
	auto send = [&](size_t machine, const uint8_t *data, uint32_t size) {
		check(machine == 0, "input machine");
		uint32_t count = std::min(size, 2U);
		input.append(reinterpret_cast<const char *>(data), count);
		return count;
	};
	check(!run.boundary({ms}, send) && !run.boundary({2 * ms}, send) && run.completed() == 0, "partial send");
	write(run, 0, 2 * ms + 1, "ok");
	check(run.boundary({3 * ms}, send) && input == std::string("abc\0e", 5), "all bytes");
	write(run, 0, 4 * ms, "ignored");
	check(run.tail(0) == "ok", "ignore after stop");
}
}

struct AthrillCpuMachine {
	uint32_t index;
	AthrillTimeGate gate = nullptr;
	void *context = nullptr;
	AthrillConsoleOutput output = nullptr;
	void *console = nullptr;
	std::string input;
	uint64_t now = 0;
	std::atomic<bool> stopped{false};
};

namespace {
unsigned seed;
AthrillCpuMachine *create(int argc, const char *const argv[], uint32_t index, int *status)
{
	*status = 1;
	if (argc != 1 || std::string(argv[0]) != (index == 0 ? "first" : "second")) {
		return nullptr;
	}
	auto *machine = new AthrillCpuMachine;
	machine->index = index;
	return machine;
}

int run(AthrillCpuMachine *machine)
{
	std::mt19937 random(seed * 2 + machine->index);
	auto write = [&](uint64_t time, const std::string &text) {
		for (unsigned char c : text) {
			machine->output(machine->console, {time}, c);
		}
	};
	for (auto &now = machine->now; now < 10 * ms; now += ms) {
		std::this_thread::sleep_for(std::chrono::microseconds(random() % 100));
		machine->gate(machine->context, {now});
		if (machine->stopped) {
			write(now, "ignored\n");
			return 0;
		}
		if (now == 0) {
			write(500, "ready\n>");
			if (machine->index == 1) {
				write(600, std::string("<&\0\x01\xff>\n", 7));
			}
		}
		write(now + 1000, machine->input);
		machine->input.clear();
	}
	return 1;
}

const AthrillCpuModule module = {
	ATHRILL_CPU_MODULE_MAGIC, ATHRILL_CPU_MODULE_ABI, ATHRILL_CORE_VERSION, "fake", "test", 32,
	create,
	[](const AthrillCpuMachine *) { return ATHRILL_CONSOLE_DEFAULT; },
	[](AthrillCpuMachine *) { return 0; },
	nullptr,
	[](AthrillCpuMachine *m, AthrillTimeGate gate, void *context) {
		m->gate = gate;
		m->context = context;
	},
	nullptr,
	[](AthrillCpuMachine *) { return 0; },
	run,
	[](AthrillCpuMachine *m) { m->stopped = true; },
	[](AthrillCpuMachine *m) { delete m; },
	[](AthrillCpuMachine *m, AthrillConsoleOutput output, void *context) {
		m->output = output;
		m->console = context;
	},
	[](const AthrillCpuMachine *) { return 1; },
	[](AthrillCpuMachine *m, const uint8_t *bytes, uint32_t size) {
		m->input.append(reinterpret_cast<const char *>(bytes), size);
		return size;
	},
	[](const AthrillCpuMachine *) -> const char * { return nullptr; },
	nullptr, nullptr, nullptr,
};

void repeat()
{
	auto file = parse(R"(machine a first
machine b second
b: wait ">"
a: wait ">"
a: send "hello\n"
b: send "world\n"
b: wait "world"
a: wait "hello"
)");
	std::string reference;
	for (seed = 0; seed < 50; seed++) {
		TestRun test(file, true);
		check(run_machine_modules(0, nullptr, &test) == 0 && test.time() == 2 * ms, "two machines");
		std::ostringstream summary, record;
		test_report(test, "pair.test", summary, &record, nullptr);
		if (seed == 0) {
			reference = record.str();
			check(reference.find("ignored") == reference.npos && reference.find("a    < hello\\n") != reference.npos,
				"input and stop");
		}
		check(record.str() == reference, "same record");
	}
	std::puts("PASS 50 runs with random sleeps");
}
}

extern "C" const AthrillCpuModule *athrill_cpu_module()
{
	return &module;
}

int main(int argc, const char *argv[])
{
	if (argc > 1) {
		return run_test_file(argc, argv);
	}
	parser();
	cases();
	waits();
	never();
	ends();
	pieces();
	std::puts("PASS boundary engine");
	repeat();
	return 0;
}
