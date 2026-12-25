#ifndef ATHRILL_MACHINE_MODULES_H
#define ATHRILL_MACHINE_MODULES_H

// Whether the command line needs machines with other CPUs (--cpu) or a shared time (--max-delay, --time).
bool has_machine_modules(int argc, const char *argv[]);
// athrill3 --machine with these options (docs/multi-instance.md). Returns an exit status.
int run_machine_modules(int argc, const char *argv[]);

#endif
