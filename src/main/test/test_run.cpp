#include "test_run.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace {
using Kind = TestStep::Kind;

std::string duration(uint64_t ns)
{
	if (ns % 1000000000 == 0) {
		return std::to_string(ns / 1000000000) + " s";
	}
	if (ns % 1000000 == 0) {
		return std::to_string(ns / 1000000) + " ms";
	}
	return std::to_string(ns / 1000) + " us";
}
}

TestRun::TestRun(const TestFile &file, bool record, const TestCase *only)
	: file(file), consoles(file.machines.size()), recording(record), choice(only),
	  end(file.tests.empty() ? file.steps.size() : file.tests.front().first), common(!file.tests.empty())
{
}

// Only the machine's own thread writes its console between boundaries.
void TestRun::output(size_t machine, AthrillSimTime time, uint8_t data)
{
	if (done) {
		return;
	}
	auto &console = consoles[machine];
	console.last = time.ns;
	if (data != '\r') {
		console.output += static_cast<char>(data);
	}
	if (data != '\n') {
		console.line += static_cast<char>(data);
		return;
	}

	// The end of a line is mostly "\r\n".
	while (console.line.size() > console.recorded && console.line.back() == '\r') {
		console.line.pop_back();
	}
	console.history.push_back(console.line);
	if (console.history.size() > 20) {
		console.history.pop_front();
	}
	if (recording) {
		console.lines.push_back({time.ns, machine, TestEvent::Kind::line, console.line.substr(console.recorded)});
	}
	console.line.clear();
	console.recorded = 0;
}

void TestRun::ended(size_t machine, int status)
{
	consoles[machine].ended = true;
	consoles[machine].status = status;
}

void TestRun::flush(size_t machine)
{
	auto &console = consoles[machine];
	if (console.line.size() > console.recorded && recording) {
		console.lines.push_back({console.last, machine, TestEvent::Kind::line, console.line.substr(console.recorded)});
	}
}

void TestRun::log(size_t machine, TestEvent::Kind kind, const std::string &text)
{
	if (recording) {
		record.push_back({now, machine, kind, text});
	}
}

bool TestRun::fail(const std::string &message, const TestStep *step)
{
	reason = message;
	failed = step;
	return true;
}

bool TestRun::check_never()
{
	for (auto &watch : watches) {
		const auto &step = *watch.step;
		const auto &text = consoles[step.machine].output;
		if (text.find(step.text, watch.start) != text.npos) {
			return fail("text came while running " + file.steps[index].source, &step);
		}
		// Only a prefix of the pattern can still match across this boundary.
		if (text.size() - watch.start >= step.text.size()) {
			watch.start = text.size() - step.text.size() + 1;
		}
	}
	return false;
}

bool TestRun::advance(const Send &send)
{
	const auto &step = file.steps[index];
	auto &console = consoles[step.machine];
	switch (step.kind) {
	case Kind::save:
		if (!send) {
			return false;
		}
		saves.push_back(&step);
		return true;
	case Kind::limit:
		limit = step.duration;
		return true;
	case Kind::pause:
		return now - start >= step.duration;
	case Kind::never:
		if (watches.empty() || watches.back().step != &step) {
			watches.push_back({&step, console.output.size()});
		}
		if (!step.timed) {
			return true;
		}
		if (now - start < step.duration) {
			return false;
		}
		watches.pop_back();
		return true;
	case Kind::wait: {
		size_t found = console.output.find(step.text, console.cursor + console.searched);
		if (found != console.output.npos) {
			console.cursor = found + step.text.size();
			console.searched = 0;
			return true;
		}
		// A later wait may start anywhere after the last match. This wait only needs the possible prefix.
		if (console.output.size() - console.cursor >= step.text.size()) {
			size_t next = console.output.size() - step.text.size() + 1;
			if (retaining) {
				console.searched = next - console.cursor;
			}
			else {
				console.cursor = next;
			}
		}
		uint64_t timeout = step.timed ? step.duration : limit;
		if (now - start >= timeout) {
			fail("not seen within " + duration(timeout), &step);
		}
		return false;
	}
	case Kind::send: {
		if (console.ended || !send) {
			return false;
		}
		const auto *bytes = reinterpret_cast<const uint8_t *>(step.text.data() + sent);
		const auto size = static_cast<uint32_t>(std::min<size_t>(UINT32_MAX, step.text.size() - sent));
		uint32_t count = send(step.machine, bytes, size);
		if (count != 0) {
			flush(step.machine);
			console.recorded = console.line.size();
			log(step.machine, TestEvent::Kind::input, step.text.substr(sent, count));
			sent += count;
		}
		return sent == step.text.size();
	}
	}
	return false;
}

bool TestRun::run(const Send &send, bool final)
{
	if (!started) {
		start = now;
		started = true;
	}
	const auto *current = index < end ? &file.steps[index] : nullptr;
	for (size_t i = 0; i < consoles.size(); i++) {
		if (consoles[i].status != 0) {
			return fail(file.machines[i].name + " stopped with status " + std::to_string(consoles[i].status), current);
		}
	}
	if (check_never()) {
		return true;
	}
	while (index < end || (common && choice != nullptr)) {
		if (index == end) {
			choose(*choice);
		}
		const auto &step = file.steps[index];
		if (!advance(send)) {
			if (!reason.empty()) {
				return true;
			}
			if (step.kind != Kind::pause && step.kind != Kind::save && consoles[step.machine].ended) {
				return fail(file.machines[step.machine].name + " has ended", &step);
			}
			return final && fail("all machines have ended", &step);
		}
		log(consoles.size(), TestEvent::Kind::step, std::to_string(step.line) + ": " + step.source);
		index++;
		count++;
		start = now;
		sent = 0;
	}
	if (common && choice == nullptr) {
		if (final) {
			return fail("all machines have ended", nullptr);
		}
		point = true;
		return false;
	}
	return true;
}

void TestRun::choose(const TestCase &test)
{
	common = false;
	choice = &test;
	point = false;
	index = test.first;
	end = test.end;
}

bool TestRun::select(const TestCase &test, const Send &send)
{
	choose(test);
	return boundary({now}, send);
}

void TestRun::trim_output()
{
	for (size_t i = 0; i < consoles.size(); i++) {
		auto &console = consoles[i];
		size_t used = console.cursor;
		for (const auto &watch : watches) {
			if (watch.step->machine == i) {
				used = std::min(used, watch.start);
			}
		}
		if (used != 0) {
			console.output.erase(0, used);
			console.cursor -= used;
			for (auto &watch : watches) {
				if (watch.step->machine == i) {
					watch.start -= used;
				}
			}
		}
	}
}

void TestRun::close()
{
	done = true;
	if (index < end) {
		const auto &step = file.steps[index];
		log(consoles.size(), TestEvent::Kind::step, std::to_string(step.line) + ": " + step.source + " (failed)");
	}
	for (size_t i = 0; i < consoles.size(); i++) {
		flush(i);
		auto &lines = consoles[i].lines;
		record.insert(record.end(), std::make_move_iterator(lines.begin()), std::make_move_iterator(lines.end()));
		lines.clear();
	}
	std::stable_sort(record.begin(), record.end(), [](const TestEvent &a, const TestEvent &b) {
		if (a.time != b.time) {
			return a.time < b.time;
		}
		// At one time the consoles come first. Steps and inputs keep the order in which they were done.
		const bool a_line = a.kind == TestEvent::Kind::line;
		const bool b_line = b.kind == TestEvent::Kind::line;
		return a_line != b_line ? a_line : (a_line && a.machine < b.machine);
	});
}

bool TestRun::boundary(AthrillSimTime time, const Send &send)
{
	if (!done && !point) {
		now = time.ns;
		if (run(send, false)) {
			close();
		}
		else if (!point) {
			trim_output();
		}
	}
	return done;
}

void TestRun::finish(bool interrupted)
{
	if (done || point) {
		return;
	}
	for (const auto &console : consoles) {
		now = std::max(now, console.last);
	}
	if (interrupted) {
		fail("interrupted", index < end ? &file.steps[index] : nullptr);
	}
	else {
		run({}, true);
	}
	close();
}

void TestRun::state(const AthrillStateParts *parts)
{
	auto *io = parts->begin(parts->context, "test", "", "athrill", 1);
	if (!io) {
		return;
	}
	ATHRILL_STATE_U64(io, this, limit);
	auto text = [io](const char *name, std::string &bytes, size_t start) {
		uint64_t size = bytes.size() - start;
		size = io->value(io->context, name, ATHRILL_STATE_TYPE_U64, &size, bytes.max_size());
		if (io->mode == ATHRILL_STATE_LOAD) {
			bytes.resize(static_cast<size_t>(size));
		}
		io->bytes(io->context, name, io->mode == ATHRILL_STATE_CHECK ? nullptr : bytes.data() + start, size);
		return size;
	};
	for (auto &console : consoles) {
		text("output", console.output, console.cursor);
		auto size = text("line", console.line, 0);
		uint64_t recorded = console.recorded;
		io->value(io->context, "recorded", ATHRILL_STATE_TYPE_U64, &recorded, size);
		if (io->mode == ATHRILL_STATE_LOAD) {
			console.recorded = static_cast<size_t>(recorded);
		}
	}
	parts->end(parts->context);
}

void TestRun::restore(uint64_t time)
{
	now = time;
	for (auto &console : consoles) {
		console.last = time;
	}
}

std::vector<const TestStep *> TestRun::take_saves()
{
	return std::exchange(saves, {});
}

void TestRun::save_failed(const TestStep &step)
{
	fail("cannot save " + step.text, &step);
	point = false;
	if (!done) {
		close();
	}
	size_t failed_index = static_cast<size_t>(&step - file.steps.data());
	count -= std::min(count, index - failed_index);
	index = failed_index;
	if (recording) {
		auto event = std::find_if(record.begin(), record.end(), [&](const TestEvent &entry) {
			return entry.kind == TestEvent::Kind::step && entry.text == std::to_string(step.line) + ": " + step.source;
		});
		if (event != record.end()) {
			event->text += " (failed)";
			record.erase(std::remove_if(event + 1, record.end(), [](const TestEvent &entry) {
				return entry.kind == TestEvent::Kind::step;
			}), record.end());
		}
	}
}

std::string TestRun::tail(size_t machine) const
{
	const auto &console = consoles[machine];
	std::string text;
	for (const auto &line : console.history) {
		text += line + '\n';
	}
	if (!console.line.empty() && console.history.size() == 20) {
		text.erase(0, console.history.front().size() + 1);
	}
	return text + console.line;
}
