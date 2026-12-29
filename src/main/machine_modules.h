#ifndef ATHRILL_MACHINE_MODULES_H
#define ATHRILL_MACHINE_MODULES_H

#include <string>

class TestRun;
struct TestCopies;

// athrill3 --machine (docs/multi-instance.md). Returns an exit status.
int run_machine_modules(int argc, const char *argv[], TestRun *test = nullptr, TestCopies *copies = nullptr);
// Loads a library, which stays loaded to the end of the process. nullptr: it said why on stderr.
void *load_module_symbol(const std::string &path, const char *symbol,
	const char *optional = nullptr, void **extra = nullptr);

#endif
