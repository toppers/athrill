#ifndef ATHRILL_TEST_RUN_H
#define ATHRILL_TEST_RUN_H

#include "test_file.h"
#include "athrill_sim_time.h"

#include <deque>
#include <functional>

struct TestEvent {
	enum class Kind { line, step, input };
	uint64_t time;
	size_t machine;
	Kind kind;
	std::string text;
};

struct TestState {
	struct Console {
		std::string output;
		std::string line;
		size_t recorded;
	};
	uint64_t limit = 0;
	std::vector<Console> consoles;
};

class TestRun {
public:
	using Send = std::function<uint32_t(size_t, const uint8_t *, uint32_t)>;

	explicit TestRun(const TestFile &file, bool record = false, const TestCase *only = nullptr);
	bool at_point() const { return point; }
	bool select(const TestCase &test, const Send &send);
	const TestCase *selected() const { return choice; }
	bool ended(size_t machine) const { return consoles[machine].ended; }
	void output(size_t machine, AthrillSimTime time, uint8_t data);
	void ended(size_t machine, int status);
	bool boundary(AthrillSimTime time, const Send &send);
	void finish(bool interrupted);
	TestState state() const;
	void restore(uint64_t time, const TestState &state);
	std::vector<const TestStep *> take_saves();
	void save_failed(const TestStep &step);
	bool finished() const { return done; }
	void retain_output() { retaining = true; }

	const TestFile &file;
	uint64_t time() const { return now; }
	size_t completed() const { return count; }
	const std::string &failure() const { return reason; }
	const TestStep *failed_step() const { return failed; }
	std::string tail(size_t machine) const;
	const std::vector<TestEvent> &events() const { return record; }

private:
	struct Console {
		std::string output;
		size_t cursor = 0;
		size_t searched = 0;
		std::string line;
		size_t recorded = 0;
		std::deque<std::string> history;
		std::vector<TestEvent> lines;
		uint64_t last = 0;
		bool ended = false;
		int status = 0;
	};
	struct Watch {
		const TestStep *step;
		size_t start;
	};

	void choose(const TestCase &test);
	void flush(size_t machine);
	void trim_output();
	void log(size_t machine, TestEvent::Kind kind, const std::string &text);
	bool check_never();
	bool advance(const Send &send);
	bool fail(const std::string &message, const TestStep *step);
	bool run(const Send &send, bool final);
	void close();

	std::vector<Console> consoles;
	std::vector<Watch> watches;
	std::vector<const TestStep *> saves;
	bool recording;
	bool retaining = false;
	std::vector<TestEvent> record;
	const TestCase *choice;
	size_t end;
	bool common;
	bool point = false;
	size_t count = 0;
	size_t index = 0;
	uint64_t now = 0;
	uint64_t start = 0;
	uint64_t limit = 10000000000ULL;
	size_t sent = 0;
	bool started = false;
	bool done = false;
	std::string reason;
	const TestStep *failed = nullptr;
};

#endif
