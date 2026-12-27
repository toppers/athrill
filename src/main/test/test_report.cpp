#include "test_report.h"

#include <algorithm>
#include <iomanip>
#include <sstream>

namespace {
std::string seconds(uint64_t ns)
{
	std::ostringstream out;
	out << ns / 1000000000 << '.' << std::setfill('0') << std::setw(6) << ns / 1000 % 1000000;
	std::string value = out.str();
	while (value.back() == '0' && value.size() - value.find('.') > 4) {
		value.pop_back();
	}
	return value;
}

std::string escape(const std::string &text, bool input = false)
{
	const char *hex = "0123456789ABCDEF";
	std::string result;
	for (unsigned char c : text) {
		if (input && c == '\n') {
			result += "\\n";
		}
		else if (input && c == '\\') {
			result += "\\\\";
		}
		else if (c < 32 || c == 127) {
			result += "\\x";
			result += hex[c >> 4];
			result += hex[c & 15];
		}
		else {
			result += static_cast<char>(c);
		}
	}
	return result;
}

void write_record(const TestRun &run, std::ostream &out)
{
	size_t width = 4;
	for (const auto &machine : run.file.machines) {
		width = std::max(width, machine.name.size());
	}
	for (const auto &event : run.events()) {
		const bool input = event.kind == TestEvent::Kind::input;
		const char *name = event.kind == TestEvent::Kind::step ? "test" : run.file.machines[event.machine].name.c_str();
		out << '[' << std::right << std::setw(5) << event.time / 1000000000 << '.'
			<< std::setfill('0') << std::setw(6) << event.time / 1000 % 1000000 << "] "
			<< std::setfill(' ') << std::left << std::setw(static_cast<int>(width)) << name
			<< (input ? " < " : " | ") << escape(event.text, input) << '\n';
	}
}

// XML 1.0 accepts UTF-8, but a console can write any byte.
std::string xml(const std::string &text)
{
	std::string result;
	for (size_t i = 0; i < text.size();) {
		unsigned value;
		size_t length = test_character(text, i, value);
		if (length == 0) {
			result += "\xEF\xBF\xBD";
			i++;
			continue;
		}
		switch (text[i]) {
		case '&': result += "&amp;"; break;
		case '<': result += "&lt;"; break;
		case '>': result += "&gt;"; break;
		case '"': result += "&quot;"; break;
		default: result.append(text, i, length);
		}
		i += length;
	}
	return result;
}

std::string consoles(const TestRun &run)
{
	std::string text;
	const auto *step = run.failed_step();
	size_t first = step != nullptr ? step->machine : 0;
	auto append = [&](size_t i) {
		text += "--- " + run.file.machines[i].name + " ---\n";
		text += run.tail(i);
		if (text.back() != '\n') {
			text += '\n';
		}
	};
	append(first);
	for (size_t i = 0; i < run.file.machines.size(); i++) {
		if (i != first) {
			append(i);
		}
	}
	return text;
}

void write_junit(std::ostream &out, const std::vector<TestResult> &results, size_t failures)
{
	uint64_t total = 0;
	for (const auto &result : results) {
		total += result.time;
	}
	out << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
		<< "<testsuite name=\"athrill3\" tests=\"" << results.size() << "\" failures=\"" << failures
		<< "\" time=\"" << seconds(total) << "\">\n";
	for (const auto &result : results) {
		out << "  <testcase name=\"" << xml(result.name) << "\" time=\"" << seconds(result.time) << "\">\n";
		if (!result.failure.empty()) {
			out << "    <failure message=\"" << xml(result.failure) << "\">" << xml(result.tail) << "</failure>\n";
		}
		out << "  </testcase>\n";
	}
	out << "</testsuite>\n";
}
}

TestResult test_result(const TestRun &run, const std::string &name)
{
	TestResult result;
	result.name = name;
	if (run.selected() != nullptr) {
		result.name += ": " + run.selected()->name;
	}
	result.time = run.time();
	if (run.failure().empty()) {
		result.summary = "PASS " + result.name + ": " + std::to_string(run.completed()) + " steps, "
			+ seconds(result.time) + " s of virtual time\n";
	}
	else {
		result.failure = result.name + ":";
		if (const auto *step = run.failed_step()) {
			result.failure += std::to_string(step->line) + ": " + step->source + ":";
		}
		result.failure += " " + run.failure() + " (virtual time " + seconds(result.time) + " s)";
		result.tail = consoles(run);
		result.summary = "FAIL " + result.failure + '\n' + result.tail;
	}
	std::ostringstream record;
	write_record(run, record);
	result.record = record.str();
	return result;
}

int test_report(const std::vector<TestResult> &results, const std::string &name, std::ostream &summary,
	std::ostream *record, std::ostream *junit)
{
	size_t failures = 0;
	for (const auto &result : results) {
		summary << result.summary;
		if (!result.failure.empty()) {
			failures++;
		}
		if (record != nullptr) {
			*record << "== " << result.name.substr(name.size() + 2) << '\n' << result.record;
		}
	}
	if (failures == 0) {
		summary << "PASS " << name << ": ";
	}
	else {
		summary << "FAIL " << name << ": " << failures << " of ";
	}
	summary << results.size() << " tests\n";
	if (junit != nullptr) {
		write_junit(*junit, results, failures);
	}
	return failures == 0 ? 0 : 1;
}

void test_report(const TestRun &run, const std::string &name, std::ostream &summary,
	std::ostream *record, std::ostream *junit)
{
	auto result = test_result(run, name);
	summary << result.summary;
	if (record != nullptr) {
		*record << result.record;
	}
	if (junit != nullptr) {
		std::vector<TestResult> results;
		if (run.selected() == nullptr && !run.file.tests.empty()) {
			for (const auto &test : run.file.tests) {
				result.name = name + ": " + test.name;
				results.push_back(result);
			}
		}
		else {
			results.push_back(std::move(result));
		}
		write_junit(*junit, results, results.front().failure.empty() ? 0 : results.size());
	}
}
