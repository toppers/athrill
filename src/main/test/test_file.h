#ifndef ATHRILL_TEST_FILE_H
#define ATHRILL_TEST_FILE_H

#include <cstddef>
#include <cstdint>
#include <istream>
#include <string>
#include <vector>

struct TestMachine {
	std::string name;
	std::vector<std::string> words;
};

struct TestStep {
	enum class Kind { limit, wait, send, pause, never, save };
	Kind kind;
	size_t line;
	size_t machine;
	std::string source;
	std::string text;
	uint64_t duration = 0;	// nanoseconds
	bool timed = false;
};

struct TestCase {
	std::string name;
	size_t first;
	size_t end;
};

struct TestFile {
	std::vector<std::string> options;
	std::vector<TestMachine> machines;
	std::vector<TestStep> steps;
	std::vector<TestCase> tests;

	bool read(std::istream &input, std::string &error);
};

// A UTF-8 character allowed in XML 1.0. Returns its byte count or zero.
size_t test_character(const std::string &text, size_t offset, unsigned &value);
bool test_time(const std::string &text, uint64_t &duration);

#endif
