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
size_t xml_character(const std::string &text, size_t offset)
{
	unsigned char lead = text[offset];
	if (lead < 128) {
		return lead >= 32 || lead == '\t' || lead == '\n' || lead == '\r' ? 1 : 0;
	}
	if (lead < 0xC2 || lead > 0xF4) {
		return 0;
	}
	size_t length = lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
	if (text.size() - offset < length) {
		return 0;
	}
	unsigned value = lead & (0x7F >> length);
	for (size_t i = 1; i < length; i++) {
		unsigned char byte = text[offset + i];
		if ((byte & 0xC0) != 0x80) {
			return 0;
		}
		value = (value << 6) | (byte & 0x3F);
	}
	if ((length == 3 && value < 0x800) || (length == 4 && value < 0x10000)
		|| (value >= 0xD800 && value <= 0xDFFF) || value == 0xFFFE || value == 0xFFFF || value > 0x10FFFF) {
		return 0;
	}
	return length;
}

std::string xml(const std::string &text)
{
	std::string result;
	for (size_t i = 0; i < text.size();) {
		size_t length = xml_character(text, i);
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

void write_junit(std::ostream &out, const std::string &name, const std::string &time, const std::string &failure,
	const std::string &tail)
{
	out << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
		<< "<testsuite name=\"athrill3\" tests=\"1\" failures=\"" << !failure.empty() << "\" time=\"" << time << "\">\n"
		<< "  <testcase name=\"" << xml(name) << "\" time=\"" << time << "\">\n";
	if (!failure.empty()) {
		out << "    <failure message=\"" << xml(failure) << "\">" << xml(tail) << "</failure>\n";
	}
	out << "  </testcase>\n</testsuite>\n";
}
}

void test_report(const TestRun &run, const std::string &name, std::ostream &summary,
	std::ostream *record, std::ostream *junit)
{
	const std::string time = seconds(run.time());
	std::string failure;
	std::string tail;
	if (run.failure().empty()) {
		summary << "PASS " << name << ": " << run.completed() << " steps, " << time << " s of virtual time\n";
	}
	else {
		failure = name + ":";
		if (const auto *step = run.failed_step()) {
			failure += std::to_string(step->line) + ": " + step->source + ":";
		}
		failure += " " + run.failure() + " (virtual time " + time + " s)";
		tail = consoles(run);
		summary << "FAIL " << failure << '\n' << tail;
	}
	if (record != nullptr) {
		write_record(run, *record);
	}
	if (junit != nullptr) {
		write_junit(*junit, name, time, failure, tail);
	}
}
