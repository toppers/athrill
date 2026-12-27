#ifndef ATHRILL_TEST_REPORT_H
#define ATHRILL_TEST_REPORT_H

#include <ostream>
#include "test_run.h"

struct TestResult {
	std::string name;
	uint64_t time = 0;
	std::string summary;
	std::string failure;
	std::string tail;
	std::string record;
};

TestResult test_result(const TestRun &run, const std::string &name);
int test_report(const std::vector<TestResult> &results, const std::string &name, std::ostream &summary,
	std::ostream *record, std::ostream *junit);

void test_report(const TestRun &run, const std::string &name, std::ostream &summary,
	std::ostream *record, std::ostream *junit);

#endif
