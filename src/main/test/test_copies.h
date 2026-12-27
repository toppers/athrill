#ifndef ATHRILL_TEST_COPIES_H
#define ATHRILL_TEST_COPIES_H

#include "process_copy.h"
#include "test_report.h"

#include <atomic>

struct TestCopies {
	ProcessCopy process;
	std::string name;
	size_t jobs = 0;
	std::vector<TestResult> results;

	int run(TestRun &test, size_t threads, const std::atomic<bool> &interrupted,
		const std::function<void(const TestCase &)> &resume);
};

#endif
