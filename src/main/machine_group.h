#ifndef ATHRILL_MACHINE_GROUP_H
#define ATHRILL_MACHINE_GROUP_H

#if defined(ATHRILL_ENABLE_MULTI_INSTANCE) && defined(ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE)
#include <cstddef>
#include <cstdio>
#include <memory>

#include "machine/athrill_machine.h"

// One machine of the command line: the options after its --machine.
class MachineGroup final {
public:
	// argv[0] is --machine. A failure is told on stderr.
	bool parse(int argc, const char *argv[], size_t index);
	bool open_outputs(size_t index);
	// Returns an exit status. disks: the machine will be restored, with these images.
	int create(size_t index, const AthrillStateDisks *disks);

	ConsoleMode console_mode = CONSOLE_DEFAULT;

private:
	struct OptionsDeleter {
		void operator()(CmdOptionType *options) const;
	};
	struct FileCloser {
		void operator()(FILE *stream) const;
	};
	using File = std::unique_ptr<FILE, FileCloser>;

	static bool open_output(File &stream, const char *path);

	std::unique_ptr<CmdOptionType, OptionsDeleter> options{new CmdOptionType{}};
	const char *console_path = nullptr;
	const char *log_path = nullptr;
	File console;
	File log;

public:
	// After what it borrows, so that it is released first.
	AthrillMachine::Handle machine;
	int status = 0;
};
#endif

#endif
