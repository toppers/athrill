// The target as a CPU module of athrill3 (inc/athrill_cpu_module.h).
#include "athrill_cpu_module.h"

#include <cstdio>
#include <memory>
#include <vector>

#include "athrill_version.h"
#include "machine_group.h"
#include "athrill_machine_thread.h"
#include "target_console_input.h"

struct AthrillCpuMachine {
	MachineGroup group;
	size_t index;
	const AthrillStateDisks *disks = nullptr;	/* not NULL: it is being restored */
};

namespace {
AthrillCpuMachine *create(int argc, const char *const argv[], uint32_t index, int *exit_status)
{
	auto machine = std::make_unique<AthrillCpuMachine>();
	std::vector<const char *> words{"--machine"};

	machine->index = index;
	words.insert(words.end(), argv, argv + argc);
	*exit_status = 1;
	if (!machine->group.parse(static_cast<int>(words.size()), words.data(), index)
		|| !machine->group.open_outputs(index)) {
		return nullptr;
	}
	return machine.release();
}

void restoring(AthrillCpuMachine *machine, const AthrillStateDisks *disks)
{
	static const AthrillStateDisks empty{};
	machine->disks = disks != nullptr ? disks : &empty;
}

int load(AthrillCpuMachine *machine)
{
#ifndef ATHRILL_TARGET_HAS_STATE
	if (machine->disks) {
		std::fprintf(stderr, "ERROR: machine group %zu: %s has no snapshot support\n",
			machine->index, ATHRILL_TARGET_ARCH);
		return 1;
	}
#endif
	return machine->group.create(machine->index, machine->disks);
}

AthrillConsoleMode console_mode(const AthrillCpuMachine *machine)
{
	switch (machine->group.console_mode) {
	case CONSOLE_STDIO:
		return ATHRILL_CONSOLE_STDIO;
	case CONSOLE_TCP:
		return ATHRILL_CONSOLE_TCP;
	default:
		return ATHRILL_CONSOLE_DEFAULT;
	}
}

#ifndef _WIN32
ConsoleEndpoint &endpoint(void *instance)
{
	return *static_cast<ConsoleEndpoint *>(instance);
}

AthrillConsoleAttachResult attach(void *instance)
{
	switch (endpoint(instance).attach()) {
	case ConsoleEndpoint::AttachResult::ok:
		return ATHRILL_CONSOLE_OK;
	case ConsoleEndpoint::AttachResult::busy:
		return ATHRILL_CONSOLE_BUSY;
	case ConsoleEndpoint::AttachResult::stopped:
		return ATHRILL_CONSOLE_STOPPED;
	}
	return ATHRILL_CONSOLE_STOPPED;
}

const AthrillConsoleOps console_ops = {
	attach,
	[](void *instance) { endpoint(instance).detach(); },
	[](void *instance) -> uint8_t { return endpoint(instance).stopped(); },
	[](void *instance) -> uint8_t { return endpoint(instance).has_output(); },
	[](void *instance, uint8_t *data, size_t size) { return endpoint(instance).copy_output(data, size); },
	[](void *instance, size_t size) { endpoint(instance).consume_output(size); },
	[](void *instance) { return endpoint(instance).input_capacity(); },
	[](void *instance, const uint8_t *data, uint32_t size) { endpoint(instance).client_input(data, size); },
};
#endif

const AthrillConsoleOps *enable_console(AthrillCpuMachine *machine, void **instance)
{
#ifdef _WIN32
	(void)machine;
	*instance = nullptr;
	return nullptr;
#else
	auto &group = machine->group;
	group.machine->enable_console_endpoint(group.console_mode != CONSOLE_STDIO);
	*instance = group.machine->console_endpoint();
	return &console_ops;
#endif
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

void set_console_output(AthrillCpuMachine *machine, AthrillConsoleOutput output, void *context)
{
	machine->group.machine->console_output = output;
	machine->group.machine->console_context = context;
}

int console_input_supported(const AthrillCpuMachine *machine)
{
	void *previous = athrill_exchange_thread_machine(machine->group.machine.get());
	int supported = target_console_input_supported();
	athrill_exchange_thread_machine(previous);
	return supported;
}

uint32_t console_input(AthrillCpuMachine *machine, const uint8_t *data, uint32_t size)
{
	auto &clock = machine->group.machine->clock;
	return clock.console_pending.enqueue_for_test(clock.console_input, data, size);
}

void state(AthrillCpuMachine *machine, const AthrillStateParts *parts)
{
	if (parts->mode == ATHRILL_STATE_ASK) {
#ifndef _WIN32
		if (machine->group.machine->console_endpoint()) {
			parts->outside(parts->context, "tcp console", "--console-port");
		}
#endif
		if (machine->group.console_mode == CONSOLE_STDIO) {
			parts->outside(parts->context, "terminal", "--console stdio");
		}
	}
	machine->group.machine->state(parts);
}

const AthrillCpuModule module = {
	ATHRILL_CPU_MODULE_MAGIC,
	ATHRILL_CPU_MODULE_ABI,
	ATHRILL_CORE_VERSION,
	ATHRILL_TARGET_ARCH,
	ATHRILL_TARGET_VERSION,
	ATHRILL_ADDRESS_WIDTH,
	create,
	console_mode,
	load,
	enable_console,
	set_time_gate,
	set_device_bus,
	start,
	run,
	request_stop,
	destroy,
	set_console_output,
	console_input_supported,
	console_input,
	[](const AthrillCpuMachine *machine) { return machine->group.machine->copy_refusal; },
	restoring,
	state,
	[](const AthrillCpuMachine *machine, void *context, IdentityItem item) {
		machine->group.machine->identity(context, item);
	},
};
}

extern "C"
#ifndef _WIN32
__attribute__((visibility("default")))
#endif
const AthrillCpuModule *athrill_cpu_module(void)
{
	return &module;
}
