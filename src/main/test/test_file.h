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
	enum class Kind { limit, wait, send, pause, never };
	Kind kind;
	size_t line;
	size_t machine;
	std::string source;
	std::string text;
	uint64_t duration = 0;	// nanoseconds
	bool timed = false;
};

struct TestFile {
	std::vector<std::string> options;
	std::vector<TestMachine> machines;
	std::vector<TestStep> steps;

	bool read(std::istream &input, std::string &error);
};

#endif
