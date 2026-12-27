#ifndef ATHRILL_TEST_REPORT_H
#define ATHRILL_TEST_REPORT_H

#include <ostream>
#include "test_run.h"

void test_report(const TestRun &run, const std::string &name, std::ostream &summary,
	std::ostream *record, std::ostream *junit);

#endif
