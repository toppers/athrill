#ifndef ATHRILL_MACHINE_CLI_H
#define ATHRILL_MACHINE_CLI_H

int run_test_file(int argc, const char *argv[]);
bool has_machine_groups(int argc, const char *argv[]);
bool machine_groups_supported();
int run_machine_groups(int argc, const char *argv[]);

#endif
