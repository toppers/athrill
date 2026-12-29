#include "machine_group.h"

#if defined(ATHRILL_ENABLE_MULTI_INSTANCE) && defined(ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE)
#include <cstdlib>

void MachineGroup::OptionsDeleter::operator()(CmdOptionType *options) const
{
	std::free(options->load_file.data);
	delete options;
}

void MachineGroup::FileCloser::operator()(FILE *stream) const
{
	std::fclose(stream);
}

bool MachineGroup::open_output(File &stream, const char *path)
{
	if (path == nullptr) {
		return true;
	}
	stream.reset(std::fopen(path, "wb"));
	if (!stream) {
		std::fprintf(stderr, "ERROR: cannot open output file %s\n", path);
		return false;
	}
	return true;
}

bool MachineGroup::parse(int argc, const char *argv[], size_t index)
{
	if (!parse_machine_args(argc, argv, options.get(), &console_mode, &console_path, &log_path,
			static_cast<unsigned>(index))) {
		std::fprintf(stderr, "ERROR: machine group %zu: invalid options\n", index);
		return false;
	}
	return true;
}

bool MachineGroup::open_outputs(size_t index)
{
	if (!open_output(console, console_path) || !open_output(log, log_path)) {
		std::fprintf(stderr, "ERROR: machine group %zu: invalid options or output files\n", index);
		return false;
	}
	return true;
}

int MachineGroup::create(size_t index, const char *directory, bool restoring)
{
	MachineError error;

	machine = AthrillMachine::create(*options, error, directory, restoring);
	if (!machine) {
		std::fprintf(stderr, "ERROR: machine group %zu: creation failed\n", index);
		return error.exit_status;
	}
	machine->set_output(stdout, log.get());
	machine->set_console_log(console.get());
	machine->clock.console_stdio = console_mode == CONSOLE_STDIO;
	return 0;
}
#endif
