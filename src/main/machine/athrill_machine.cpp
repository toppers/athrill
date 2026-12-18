#include "athrill_machine.h"
#include "athrill_machine_thread.h"
#include "target_console_input.h"

#include <atomic>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <utility>

extern "C" {
#include "athrill_memory.h"
#include "file_address_mapping.h"
#include "loader/loader.h"
}
#include "hakoniwa/athrill_hakoniwa.h"

void *athrill_mem_alloc(uint32 size)
{
	return athrill_mem_alloc_from(&virtual_cpu.memory, size);
}

BusAccessLog *athrill_bus_access_log(void)
{
	return &mpu_address_map.log;
}

// The C exit handlers and debugger CPU can outlive the CLI's stack frame.
AthrillMachine AthrillMachine::process_machine;

#ifdef ATHRILL_ENABLE_MULTI_INSTANCE
static thread_local AthrillMachine *thread_machine;
static std::atomic<AthrillMachine *> terminate_machine{nullptr};

AthrillMachine &AthrillMachine::current()
{
	if (thread_machine == nullptr) {
		std::fputs("ERROR: no Athrill machine is bound to this thread\n", stderr);
		std::abort();
	}
	return *thread_machine;
}

CpuType *athrill_current_cpu(void)
{
	return &AthrillMachine::current().cpu();
}

MpuAddressMapType *athrill_current_mpu(void)
{
	return &AthrillMachine::current().mpu();
}
#endif

const MachineProgram *athrill_current_program(void)
{
	return AthrillMachine::current().program();
}

uint32 athrill_machine_index(void *machine)
{
	return static_cast<AthrillMachine *>(machine)->index();
}

Std_ReturnType athrill_machine_get_devcfg_string(void *machine, const char *key, char **value, std_bool echo)
{
	return static_cast<AthrillMachine *>(machine)->config.get_devcfg_string(key, value, echo != FALSE);
}

Std_ReturnType athrill_machine_get_devcfg_value(void *machine, const char *key, uint32 *value)
{
	return static_cast<AthrillMachine *>(machine)->config.get_devcfg_value(key, value);
}

Std_ReturnType athrill_machine_get_devcfg_value_hex(void *machine, const char *key, uint32 *value)
{
	return static_cast<AthrillMachine *>(machine)->config.get_devcfg_value_hex(key, value);
}

ConsoleInputBuffer *athrill_machine_console_input(void *machine)
{
	return &static_cast<AthrillMachine *>(machine)->clock.console_input;
}

std_bool cpuemu_console_input_read(uint64 since, uint8 *data)
{
	return console_input_read(&AthrillMachine::current().clock.console_input, since, data);
}

void *athrill_current_thread_machine(void)
{
	return &AthrillMachine::current();
}

void *athrill_exchange_thread_machine(void *machine)
{
#ifdef ATHRILL_ENABLE_MULTI_INSTANCE
	return std::exchange(thread_machine, static_cast<AthrillMachine *>(machine));
#else
	(void)machine;
	return nullptr;
#endif
}

// The exit handler has no context parameter. The process machine outlives it.
void AthrillMachine::cleanup_device_at_exit()
{
	process_machine.device_cleanup(process_machine.device_cleanup_context);
}

int AthrillMachine::register_device_cleanup(void (*cleanup)(void *), void *context)
{
	if (device_cleanup != nullptr) {
		return 0;
	}
	device_cleanup = cleanup;
	device_cleanup_context = context;
	if (std::atexit(cleanup_device_at_exit) != 0) {
		device_cleanup = nullptr;
		device_cleanup_context = nullptr;
		return -1;
	}
	return 0;
}

int athrill_machine_register_device_cleanup(void *machine, void (*cleanup)(void *), void *context)
{
	return static_cast<AthrillMachine *>(machine)->register_device_cleanup(cleanup, context);
}

void AthrillMachine::set_terminate_machine(AthrillMachine *machine)
{
#ifdef ATHRILL_ENABLE_MULTI_INSTANCE
	terminate_machine.store(machine, std::memory_order_release);
#else
	(void)machine;
#endif
}

void athrill_bind_terminate_thread(void)
{
#ifdef ATHRILL_ENABLE_MULTI_INSTANCE
	thread_machine = terminate_machine.load(std::memory_order_acquire);
#endif
}

namespace {
class ScopedMachineBinding final {
public:
	explicit ScopedMachineBinding(AthrillMachine *machine)
		: previous(athrill_exchange_thread_machine(machine)) {}
	~ScopedMachineBinding() { (void)athrill_exchange_thread_machine(previous); }

	ScopedMachineBinding(const ScopedMachineBinding &) = delete;
	ScopedMachineBinding &operator=(const ScopedMachineBinding &) = delete;

private:
	void *previous;
};
}

static bool claim_machine_slot()
{
	// The legacy globals cannot be reused, even after a failed create.
	static std::atomic_flag claimed = ATOMIC_FLAG_INIT;
	return !claimed.test_and_set(std::memory_order_relaxed);
}

// Hakoniwa's reset callback has no context argument.
static AthrillMachine *hakoniwa_machine;

static int hakoniwa_reset_athrill()
{
	return hakoniwa_machine != nullptr ? hakoniwa_machine->reset() : 1;
}

void AthrillMachine::Release::operator()(AthrillMachine *machine) const
{
	if (hakoniwa_machine == machine) {
		hakoniwa_machine = nullptr;
	}
#ifdef ATHRILL_ENABLE_MULTI_INSTANCE
	if (thread_machine == machine) {
		thread_machine = nullptr;
	}
#endif
}

AthrillMachine::Handle AthrillMachine::create(const CmdOptionType &options, MachineError &error)
{
	if (!claim_machine_slot()) {
		error = { MachineError::Code::not_supported, 1 };
		return nullptr;
	}

	Handle machine(&process_machine);
	machine->machine_index = 0U;
	(void)athrill_exchange_thread_machine(machine.get());
#ifdef ATHRILL_ENABLE_MULTI_INSTANCE
	machine->mpu() = athrill_initial_mpu_address_map;
#ifdef ATHRILL_TARGET_MPU_INIT
	target_mpu_init(&machine->mpu());
#endif
#endif
	// Populate the table at runtime to keep the storage zero-initialized.
	auto &program = machine->loaded_program;
	program.table.sections = &program.sections;
	program.table.abbrev = &program.abbrev;
	program.table.info = &program.info;
	program.table.line = &program.line;
	program.table.locations = &program.locations;
	program.table.ops = &program.ops;
	program.table.symbols = &program.symbols;
	program.symbols.last_funcid = -1;
	program.symbols.last_glid = -1;
	program.table.types = &program.types;
	program.table.source = &program.source;
	program.table.hash = &program.hash;
	program.table.host_functions = &program.host_functions;
	machine->clock.set_end_clock(ULLONG_MAX);
	machine->options = &options;
	AthrillAddrType entry_addr = 0U;
	if (options.fifocfgpath != nullptr) {
		if (cpuemu_set_comm_fifocfg(options.fifocfgpath) != STD_E_OK) {
			error = { MachineError::Code::configuration, -1 };
			return nullptr;
		}
	}
	if (options.devcfgpath != nullptr) {
		if (cpuemu_load_devcfg(options.devcfgpath) != STD_E_OK) {
			error = { MachineError::Code::configuration, -1 };
			return nullptr;
		}
	}
	if (options.memfilepath != nullptr) {
		if (cpuemu_load_memmap(options.memfilepath, &machine->config.memory_map) != STD_E_OK) {
			error = { MachineError::Code::configuration, -1 };
			return nullptr;
		}
	}

	if (options.is_binary_data) {
		binary_load((uint8*)options.load_file.data, 0U, options.load_file.size);
	}
	else {
		if (elf_load((uint8*)options.load_file.data, options.load_file.size, &machine->config.memory_map, &entry_addr) != STD_E_OK) {
			std::cerr << "can not load ELF file " << options.load_filepath << "\n";
			error = { MachineError::Code::load, 1 };
			return nullptr;
		}
		if (cpuemu_symbol_set() != STD_E_OK) {
			error = { MachineError::Code::load, -1 };
			return nullptr;
		}
		file_address_mapping_init();
	}

	cpuemu_set_entry_addr(entry_addr);
	error = { MachineError::Code::none, 0 };
	return machine;
}

void AthrillMachine::start_debugger()
{
	ScopedMachineBinding binding(this);
	// The legacy CPU initializer takes a void pointer but only reads options.
	cpuemu_init(cpuemu_thread_run, const_cast<CmdOptionType *>(options));
}

MachineError AthrillMachine::start_background()
{
	ScopedMachineBinding binding(this);
	const auto &options = *this->options;
	cpuemu_init(NULL, const_cast<CmdOptionType *>(&options));
	cpuemu_set_cpu_end_clock(options.hakoniwa_asset_name != nullptr && options.timeout == 0
		? ULLONG_MAX : options.timeout);
	if (options.hakoniwa_asset_name != nullptr) {
		hakoniwa_elf_data = (uint8 *)options.load_file.data;
		hakoniwa_elf_size = options.load_file.size;
		hakoniwa_memmap = &config.memory_map;
		hakoniwa_machine = this;
		if (athrill_hakoniwa_initialize(options.hakoniwa_asset_name,
				options.hakoniwa_pdudef_path, options.hakoniwa_delta_usec,
				options.hakoniwa_max_delay_usec, options.hakoniwa_real_sleep_msec,
				options.hakoniwa_disable_conductor, hakoniwa_reset_athrill) != 0) {
			return { MachineError::Code::hakoniwa, 1 };
		}
	}
	return { MachineError::Code::none, 0 };
}

void AthrillMachine::run()
{
	ScopedMachineBinding binding(this);
	(void)cpuemu_thread_run(NULL);
}

int AthrillMachine::reset()
{
	ScopedMachineBinding binding(this);
	if (hakoniwa_memmap == nullptr || elf_reload(hakoniwa_elf_data, hakoniwa_elf_size, hakoniwa_memmap) != STD_E_OK) {
		return 1;
	}
	cpuemu_reset();
	return 0;
}
