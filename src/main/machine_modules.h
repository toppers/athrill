#ifndef ATHRILL_MACHINE_MODULES_H
#define ATHRILL_MACHINE_MODULES_H

#include <string>

// Whether the command line needs machines with other CPUs (--cpu), a shared time (--max-delay-usec, --time) or
// something that they share (--device-bus, --physics).
bool has_machine_modules(int argc, const char *argv[]);
// athrill3 --machine with these options (docs/multi-instance.md). Returns an exit status.
int run_machine_modules(int argc, const char *argv[]);
// Loads a library, which stays loaded to the end of the process. nullptr: it said why on stderr.
void *load_module_symbol(const std::string &path, const char *symbol);

#endif
