#include "test_file.h"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <string_view>
#include <utility>

size_t test_character(const std::string &text, size_t offset, unsigned &value)
{
	unsigned char lead = text[offset];
	if (lead < 128) {
		value = lead;
		return lead >= 32 || lead == '\t' || lead == '\n' || lead == '\r' ? 1 : 0;
	}
	if (lead < 0xC2 || lead > 0xF4) {
		return 0;
	}
	size_t length = lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
	if (text.size() - offset < length) {
		return 0;
	}
	value = lead & (0x7F >> length);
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

namespace {
using Kind = TestStep::Kind;

struct Line {
	std::string_view rest;
	std::string error;

	bool fail(const char *message)
	{
		error = message;
		return false;
	}

	void skip()
	{
		rest.remove_prefix(std::min(rest.size(), rest.find_first_not_of(" \t\r")));
	}

	std::string_view word()
	{
		skip();
		auto value = rest.substr(0, rest.find_first_of(" \t\r"));
		rest.remove_prefix(value.size());
		return value;
	}

	bool words(std::vector<std::string> &result)
	{
		skip();
		while (!rest.empty()) {
			std::string value;
			bool quoted = false;
			while (!rest.empty()) {
				if (!quoted && rest.find_first_of(" \t\r") == 0) {
					break;
				}
				if (rest.front() == '"') {
					quoted = !quoted;
					rest.remove_prefix(1);
				}
				else if (rest.substr(0, 2) == "${") {
					size_t end = rest.find('}');
					if (end == rest.npos || end == 2) {
						return fail("expected an environment variable name and }");
					}
					std::string name(rest.substr(2, end - 2));
					const char *env = std::getenv(name.c_str());
					if (env == nullptr) {
						error = "set the environment variable " + name;
						return false;
					}
					value += env;
					rest.remove_prefix(end + 1);
				}
				else {
					value += rest.front();
					rest.remove_prefix(1);
				}
			}
			if (quoted) {
				return fail("close the quote in the options");
			}
			if (value == "--machine" || value == "--console" || value.substr(0, 10) == "--console="
				|| value == "--console-port" || value.substr(0, 15) == "--console-port=") {
				error = "remove " + value + " from the options";
				return false;
			}
			result.push_back(value);
			skip();
		}
		return !result.empty() || fail("expected options or a load file");
	}

	bool time(uint64_t &duration)
	{
		const auto value = word();
		if (value.empty()) {
			return fail("give a duration in us, ms or s");
		}
		uint64_t count;
		auto end = value.data() + value.size();
		auto number = std::from_chars(value.data(), end, count);
		if (number.ec != std::errc()) {
			return fail("expected a whole number followed by us, ms or s");
		}
		std::string_view unit(number.ptr, end - number.ptr);
		uint64_t scale;
		if (unit == "us") {
			scale = 1000;
		}
		else if (unit == "ms") {
			scale = 1000000;
		}
		else if (unit == "s") {
			scale = 1000000000;
		}
		else {
			return fail("expected us, ms or s after the number");
		}
		if (count > UINT64_MAX / scale) {
			return fail("time too large, use a shorter duration");
		}
		duration = count * scale;
		return true;
	}

	bool escape(std::string &text)
	{
		if (rest.empty()) {
			return fail("expected a character after backslash");
		}
		char code = rest.front();
		rest.remove_prefix(1);
		switch (code) {
		case 'n': text += '\n'; break;
		case 'r': text += '\r'; break;
		case 't': text += '\t'; break;
		case '\\':
		case '"': text += code; break;
		case 'x': {
			unsigned byte = 0;
			if (rest.size() < 2 || std::from_chars(rest.data(), rest.data() + 2, byte, 16).ptr != rest.data() + 2) {
				return fail("expected two hex digits after \\x");
			}
			text += static_cast<char>(byte);
			rest.remove_prefix(2);
			break;
		}
		default:
			return fail("use \\n, \\r, \\t, \\\\, \\\" or \\xNN");
		}
		return true;
	}

	bool text(std::string &value)
	{
		skip();
		if (rest.empty() || rest.front() != '"') {
			return fail("put the text in double quotes");
		}
		rest.remove_prefix(1);
		while (!rest.empty()) {
			char c = rest.front();
			rest.remove_prefix(1);
			if (c == '"') {
				return !value.empty() || fail("give a nonempty text");
			}
			if (c == '\\') {
				if (!escape(value)) {
					return false;
				}
			}
			else {
				value += c;
			}
		}
		return fail("close the quote in the text");
	}
};

size_t find_machine(const TestFile &file, std::string_view name)
{
	size_t i = 0;
	while (i < file.machines.size() && file.machines[i].name != name) {
		i++;
	}
	return i;
}

bool step(Line &line, const TestFile &file, std::string_view command, TestStep &step)
{
	bool named = command.back() == ':';
	if (named) {
		command.remove_suffix(1);
		step.machine = find_machine(file, command);
		if (step.machine == file.machines.size()) {
			return line.fail("unknown machine, use a declared name");
		}
		command = line.word();
	}
	if (command == "save") {
		if (named) {
			return line.fail("remove the machine name from save");
		}
		step.kind = Kind::save;
		return line.text(step.text) && (step.text.find('\0') == step.text.npos || line.fail("zero byte in directory"));
	}
	if (command == "limit" || command == "pause") {
		if (named) {
			return line.fail("remove the machine name from limit or pause");
		}
		step.kind = command == "limit" ? Kind::limit : Kind::pause;
		return line.time(step.duration);
	}
	if (command == "wait") {
		step.kind = Kind::wait;
	}
	else if (command == "send") {
		step.kind = Kind::send;
	}
	else if (command == "never") {
		step.kind = Kind::never;
	}
	else {
		return line.fail("expected limit, wait, send, pause, never or save");
	}
	if (!named && file.machines.size() > 1) {
		return line.fail("prefix this step with a machine name and colon");
	}
	if (!line.text(step.text)) {
		return false;
	}
	if (!line.rest.empty() && line.rest.find_first_of(" \t\r") != 0) {
		return line.fail("put a blank after the closing quote");
	}
	line.skip();
	if (line.rest.empty() || step.kind == Kind::send) {
		return true;
	}
	if (line.word() != (step.kind == Kind::wait ? "within" : "for")) {
		return line.fail(step.kind == Kind::wait ? "use within <time> after wait" : "use for <time> after never");
	}
	step.timed = true;
	return line.time(step.duration);
}

bool printable(const std::string &name)
{
	for (size_t i = 0; i < name.size();) {
		unsigned value;
		size_t size = test_character(name, i, value);
		if (size == 0 || value < 32 || (value >= 127 && value < 0xA0) || value == 0x2028 || value == 0x2029) {
			return false;
		}
		i += size;
	}
	return true;
}

bool test(Line &line, TestFile &file)
{
	std::string name;
	if (!line.text(name)) {
		return false;
	}
	line.skip();
	if (!line.rest.empty()) {
		return line.fail("remove the extra words after the test name");
	}
	if (!printable(name)) {
		return line.fail("use printable text on one line for the test name");
	}
	for (const auto &test : file.tests) {
		if (test.name == name) {
			return line.fail("give each test a different name");
		}
	}
	size_t first = file.steps.size();
	if (!file.tests.empty() && file.tests.back().first == first) {
		return line.fail("add a step to the preceding test");
	}
	file.tests.push_back({std::move(name), first, first});
	return true;
}

bool parse(Line &line, TestFile &file, size_t number)
{
	line.skip();
	if (line.rest.empty() || line.rest.front() == '#') {
		return true;
	}
	std::string source(line.rest.substr(0, line.rest.find_last_not_of(" \t\r") + 1));
	auto command = line.word();
	if (command == "options") {
		if (!file.options.empty() || !file.machines.empty()) {
			return line.fail("put options once before the first machine");
		}
		return line.words(file.options);
	}
	if (command == "machine") {
		if (!file.steps.empty() || !file.tests.empty()) {
			return line.fail("declare all machines before the steps");
		}
		auto name = line.word();
		if (name.empty() || name.find_first_of(":\"") != name.npos || name.front() == '#') {
			return line.fail("give the machine a name without quotes or colons");
		}
		if (find_machine(file, name) != file.machines.size()) {
			return line.fail("use a different name for each machine");
		}
		file.machines.push_back({std::string(name), {}});
		return line.words(file.machines.back().words);
	}
	if (file.machines.empty()) {
		return line.fail("declare a machine before the steps");
	}
	if (command == "test") {
		return test(line, file);
	}
	TestStep next{};
	next.line = number;
	next.source = std::move(source);
	if (!step(line, file, command, next)) {
		return false;
	}
	line.skip();
	if (!line.rest.empty()) {
		return line.fail("remove the extra words after the step");
	}
	file.steps.push_back(std::move(next));
	if (!file.tests.empty()) {
		file.tests.back().end = file.steps.size();
	}
	return true;
}
}

bool test_time(const std::string &text, uint64_t &duration)
{
	Line line{text, {}};
	return line.time(duration) && line.rest.empty();
}

bool TestFile::read(std::istream &input, std::string &error)
{
	std::string source;
	size_t number = 0;
	while (std::getline(input, source)) {
		number++;
		Line line{source, {}};
		if (source.find('\0') != source.npos) {
			line.fail("write a zero byte as \\x00");
		}
		else if (parse(line, *this, number)) {
			continue;
		}
		error = std::to_string(number) + ": " + line.error;
		return false;
	}
	if (input.bad() || machines.empty()) {
		error = std::to_string(number + 1) + (input.bad() ? ": cannot read the test file" : ": declare a machine");
		return false;
	}
	if (steps.empty() || (!tests.empty() && tests.back().first == steps.size())) {
		error = std::to_string(number + 1) + ": add a step";
		return false;
	}
	return true;
}
