// The target as a CPU module of athrill3 (inc/athrill_cpu_module.h).
#include "athrill_cpu_module.h"

#include <cstdio>
#include <memory>
#include <vector>

#include "athrill_version.h"
#include "machine_group.h"

struct AthrillCpuMachine {
	MachineGroup group;
	size_t index;
};

namespace {
AthrillCpuMachine *create(int argc, const char *const argv[], uint32_t index, int *exit_status)
{
	auto machine = std::make_unique<AthrillCpuMachine>();
	std::vector<const char *> words{"--machine"};

	machine->index = index;
	words.insert(words.end(), argv, argv + argc);
	*exit_status = 1;
	if (!machine->group.parse(static_cast<int>(words.size()), words.data(), index)) {
		return nullptr;
	}
	if (machine->group.console_mode == CONSOLE_TCP) {
		std::fprintf(stderr, "ERROR: machine group %u: --console tcp is not available here\n", index);
		return nullptr;
	}
	if (!machine->group.open_outputs(index)) {
		return nullptr;
	}
	*exit_status = machine->group.create(index);
	return (*exit_status == 0) ? machine.release() : nullptr;
}

int uses_keyboard(const AthrillCpuMachine *machine)
{
	return machine->group.console_mode == CONSOLE_STDIO;
}

void set_time_gate(AthrillCpuMachine *machine, AthrillTimeGate gate, void *context)
{
	machine->group.machine->clock.set_time_gate(gate, context);
}

void set_device_bus(AthrillCpuMachine *machine, const AthrillDeviceBusOps *ops, AthrillDeviceBus *bus)
{
	machine->group.machine->device_bus = {ops, bus, static_cast<uint32_t>(machine->index)};
}

int start(AthrillCpuMachine *machine)
{
	const MachineError error = machine->group.machine->start_background();

	if (error.code != MachineError::Code::none) {
		std::fprintf(stderr, "ERROR: machine group %zu: initialization failed\n", machine->index);
		return error.exit_status;
	}
	return 0;
}

int run(AthrillCpuMachine *machine)
{
	return machine->group.machine->run();
}

void request_stop(AthrillCpuMachine *machine)
{
	machine->group.machine->request_stop();
}

void destroy(AthrillCpuMachine *machine)
{
	delete machine;
}

const AthrillCpuModule module = {
	ATHRILL_CPU_MODULE_MAGIC,
	ATHRILL_CPU_MODULE_ABI,
	ATHRILL_CORE_VERSION,
	ATHRILL_TARGET_ARCH,
	ATHRILL_TARGET_VERSION,
	ATHRILL_ADDRESS_WIDTH,
	create,
	uses_keyboard,
	set_time_gate,
	set_device_bus,
	start,
	run,
	request_stop,
	destroy,
};
}

extern "C" __attribute__((visibility("default"))) const AthrillCpuModule *athrill_cpu_module(void)
{
	return &module;
}
