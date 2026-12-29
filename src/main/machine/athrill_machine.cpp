#include "athrill_machine.h"
#include "athrill_machine_thread.h"
#include "target_console_input.h"
#include "shared_library.h"

#include <atomic>
#include <algorithm>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <utility>

extern "C" {
#include "athrill_memory.h"
#include "file_address_mapping.h"
#include "loader/loader.h"
#include "symbol_ops.h"
}
#include "hakoniwa/athrill_hakoniwa.h"

void *athrill_mem_alloc(uint32 size)
{
	return athrill_mem_alloc_from(&virtual_cpu.memory, size);
}

#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
void *athrill_debug_array_realloc(void *pointer, size_t size)
{
	auto &machine = AthrillMachine::current();
	if (machine.is_process()) {
		return realloc(pointer, size);
	}
	auto &arrays = machine.debug_arrays;
	auto found = std::find(arrays.begin(), arrays.end(), pointer);
	void *data = realloc(pointer, size);
	if (data != nullptr) {
		if (found != arrays.end()) {
			*found = data;
		}
		else {
			arrays.push_back(data);
		}
	}
	return data;
}
#endif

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

AthrillMachineDeviceBus athrill_machine_device_bus(void *machine)
{
	return static_cast<AthrillMachine *>(machine)->device_bus;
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

const char *athrill_machine_changes_directory(void)
{
	return AthrillMachine::current().config.changes_directory;
}

std_bool athrill_machine_restoring(void)
{
	return AthrillMachine::current().config.restoring;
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

void AthrillMachine::set_output(FILE *console_stream, FILE *diagnostic_stream)
{
	console = console_stream;
	diagnostics = diagnostic_stream != nullptr ? diagnostic_stream : stderr;
}

#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
FILE *athrill_machine_diagnostics(void *machine)
{
	return static_cast<AthrillMachine *>(machine)->diagnostic_stream();
}
#endif

FILE *AthrillMachine::console_stream(uint32 channel) const
{
	return console != nullptr ? console : (channel == 0U ? stdout : stderr);
}

#if defined(ATHRILL_ENABLE_MULTI_INSTANCE) && !defined(_WIN32)
void AthrillMachine::enable_console_endpoint(bool tcp)
{
	endpoint = std::make_unique<ConsoleEndpoint>(clock.console_pending, tcp, diagnostic_stream());
}
#endif

int athrill_machine_console_write(void *machine, unsigned int channel, unsigned char data)
{
	auto *endpoint = static_cast<AthrillMachine *>(machine);
#ifdef ATHRILL_ENABLE_MULTI_INSTANCE
	if (FILE *log = endpoint->console_log_stream()) {
		fputc(data, log);
		fflush(log);
	}
	if (endpoint->console_output != nullptr) {
		const CpuClock clock(endpoint->cpu().cpu_freq);
		endpoint->console_output(endpoint->console_context, clock.time_of(endpoint->clock.device_clock.clock), data);
		return 0;
	}
#endif
	FILE *stream = endpoint->console_stream(channel);
#if defined(ATHRILL_ENABLE_MULTI_INSTANCE) && !defined(_WIN32)
	if (auto *console = endpoint->console_endpoint()) {
		console->write(data, stream);
		return 0;
	}
#endif
	fputc(data, stream);
	fflush(stream);
	return 0;
}

#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
int athrill_machine_stop_requested(void *machine)
{
	return static_cast<AthrillMachine *>(machine)->stop_requested();
}

int athrill_machine_is_process(void *machine)
{
	return static_cast<AthrillMachine *>(machine)->is_process();
}
#endif

void AthrillMachine::request_stop()
{
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	clock.stop_requested.store(true, std::memory_order_relaxed);
#endif
}

int AthrillMachine::register_device_cleanup(void (*cleanup)(void *), void *context)
{
	if (device_cleanup != nullptr) {
		return 0;
	}
	device_cleanup = cleanup;
	device_cleanup_context = context;
	if (is_process() && std::atexit(cleanup_device_at_exit) != 0) {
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

#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
static uint32 next_machine_index;
// Keep the process-state plugin loaded from create(), before the device runtime opens it.
static std::mutex process_state_plugin_mutex;
static void *process_state_plugin_handle;
static uint32 process_state_plugin_users;
#endif

static bool claim_machine_slot(bool process, uint32 &index)
{
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	static bool exclusive = false;
	if (exclusive || (process && next_machine_index != 0U)) {
		return false;
	}
	exclusive = process;
	index = next_machine_index;
	return true;
#else
	(void)process;
	index = 0U;
	// The legacy globals cannot be reused, even after a failed create.
	static std::atomic_flag claimed = ATOMIC_FLAG_INIT;
	return !claimed.test_and_set(std::memory_order_relaxed);
#endif
}

// Hakoniwa's reset callback has no context argument.
static AthrillMachine *hakoniwa_machine;

static int hakoniwa_reset_athrill()
{
	return hakoniwa_machine != nullptr ? hakoniwa_machine->reset() : 1;
}

void AthrillMachine::Release::operator()(AthrillMachine *machine) const
{
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	if (!machine->is_process()) {
		ScopedMachineBinding binding(machine);
		if (machine->device_cleanup != nullptr) {
			machine->device_cleanup(machine->device_cleanup_context);
		}
		if (machine->initialized) {
			target_machine_destroy();
		}
		auto &map = machine->mpu();
		for (uint32 i = 0; i < map.dynamic_map_num; i++) {
			auto &region = map.dynamic_map[i];
			if (region.type == READONLY_MEMORY || region.type == GLOBAL_MEMORY) {
				free(region.data);
			}
		}
		free(map.dynamic_map);
		auto &memmap = machine->config.memory_map;
		free(memmap.rom);
		free(memmap.ram);
		free(memmap.dev);
		auto &symbols = machine->loaded_program.symbols;
		free(symbols.func);
		free(symbols.gl);
		free(symbols.func_index.order);
		free(symbols.func_index.max_end);
		free(symbols.gl_index.order);
		free(symbols.gl_index.max_end);
		auto &hash = machine->loaded_program.hash;
		for (auto &list : hash.lists) {
			while (list.next != nullptr) {
				auto *entry = list.next;
				list.next = entry->list;
				free(entry);
			}
		}
		for (auto pointer : machine->debug_arrays) {
			free(pointer);
		}
		auto *entry = machine->cpu().memory.currp;
		while (entry != nullptr) {
			auto *next = static_cast<AthrillMemEntryType *>(entry->next);
			free(entry);
			entry = next;
		}
		if (machine->process_state_plugin != nullptr) {
			std::lock_guard<std::mutex> lock(process_state_plugin_mutex);
			athrill_shared_library_close(machine->process_state_plugin);
			if (--process_state_plugin_users == 0) {
				process_state_plugin_handle = nullptr;
			}
		}
		delete machine;
		return;
	}
#endif
	if (hakoniwa_machine == machine) {
		hakoniwa_machine = nullptr;
	}
#ifdef ATHRILL_ENABLE_MULTI_INSTANCE
	if (thread_machine == machine) {
		thread_machine = nullptr;
	}
#endif
}

AthrillMachine::Handle AthrillMachine::create(const CmdOptionType &options, MachineError &error,
	const char *directory, bool restoring)
{
	return create_impl(options, error, false, directory, restoring);
}

AthrillMachine::Handle AthrillMachine::create_process(const CmdOptionType &options, MachineError &error)
{
	return create_impl(options, error, true, nullptr, false);
}

AthrillMachine::Handle AthrillMachine::create_impl(const CmdOptionType &options, MachineError &error, bool process,
	const char *directory, bool restoring)
{
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	// Loading also writes the process's formatted startup log.
	static std::mutex creation_mutex;
	std::lock_guard<std::mutex> lock(creation_mutex);
#else
	process = true;
#endif
	uint32 index;
	if (!claim_machine_slot(process, index)) {
		error = { MachineError::Code::not_supported, 1 };
		return nullptr;
	}

	Handle machine(process ? &process_machine : new AthrillMachine);
	machine->machine_index = index;
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	machine->clock.process = process;
#endif
	ScopedMachineBinding binding(machine.get(), process);
	if (!process) {
		if (options.core_id_num > CPU_CONFIG_CORE_NUM) {
			fprintf(stderr, "ERROR: -c exceeds the target's core count\n");
			error = { MachineError::Code::configuration, 1 };
			return nullptr;
		}
		const char *unsupported = nullptr;
		if (options.is_interaction || options.is_remote || options.gdb_port != 0U) {
			unsupported = "-i/-r/-g";
		}
		else if (options.hakoniwa_asset_name != nullptr) {
			unsupported = "--hakoniwa";
		}
		else if (options.fifocfgpath != nullptr) {
			unsupported = "-p";
		}
		if (unsupported != nullptr) {
			fprintf(stderr, "ERROR: %s is unavailable for multiple machines\n", unsupported);
			error = { MachineError::Code::not_supported, 1 };
			return nullptr;
		}
	}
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
	machine->config.changes_directory = directory;
	machine->config.restoring = restoring;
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
	// Known before the devices are made: they get it from here, too.
	uint32 &cpu_freq = machine->cpu().cpu_freq;
	cpu_freq = DEFAULT_CPU_FREQ;
	(void)machine->config.get_devcfg_value("DEVICE_CPU_FREQ", &cpu_freq);
	if (cpu_freq == 0U) {
		std::cerr << "ERROR: DEVICE_CPU_FREQ is in MHz, and must not be 0\n";
		error = { MachineError::Code::configuration, 1 };
		return nullptr;
	}
	if (!process) {
		char *value;
		char *first;
		char *second;
		for (uint32 i = 0; i < 32; i++) {
			char key[64];
			snprintf(key, sizeof(key), "DEVICE_CONFIG_DEVICE_PLUGIN_%u", i);
			if (machine->config.get_devcfg_string(key, &value, false) == STD_E_OK) {
				const char *path = strchr(value, '=');
				auto handle = path != nullptr ? athrill_shared_library_open(path + 1, nullptr, 0) : nullptr;
				auto capability = static_cast<const uint32 *>(athrill_shared_library_symbol(
					handle, "athrill_device_plugin_multi_instance_v1", nullptr, 0));
				const bool supported = capability != nullptr && *capability == 1U;
				if (!supported) {
					athrill_shared_library_close(handle);
					fprintf(stderr, "ERROR: %s is unavailable for multiple machines\n", key);
					error = { MachineError::Code::not_supported, 1 };
					return nullptr;
				}
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
#ifdef ATHRILL_ENABLE_MULTI_INSTANCE
				auto copy = static_cast<const uint32 *>(athrill_shared_library_symbol(
					handle, "athrill_device_plugin_copy_v1", nullptr, 0));
				if (copy == nullptr || *copy != 1U) {
					machine->copy_refusal = "device plugin needs athrill_device_plugin_copy_v1 = 1";
				}
#endif
				auto process_state = static_cast<const uint32 *>(athrill_shared_library_symbol(
					handle, "athrill_device_plugin_process_state_v1", nullptr, 0));
				if (process_state != nullptr && *process_state == 1U) {
					std::lock_guard<std::mutex> guard(process_state_plugin_mutex);
					if (process_state_plugin_handle != nullptr && process_state_plugin_handle != handle) {
						athrill_shared_library_close(handle);
						fprintf(stderr, "ERROR: %s names a different process-state plugin\n", key);
						error = { MachineError::Code::not_supported, 1 };
						return nullptr;
					}
					if (machine->process_state_plugin == nullptr) {
						process_state_plugin_handle = handle;
						machine->process_state_plugin = handle;
						++process_state_plugin_users;
						handle = nullptr;
					}
				}
#endif
				athrill_shared_library_close(handle);
			}
		}
		if (machine->config.get_devcfg_string_pair_at("DEVICE_CONFIG_HOST_FUNCTION", 0, &first, &second) == STD_E_OK) {
			fprintf(stderr, "ERROR: DEVICE_CONFIG_HOST_FUNCTION is unavailable for multiple machines\n");
			error = { MachineError::Code::not_supported, 1 };
			return nullptr;
		}
		const char *keys[] = {
			"DEVICE_CONFIG_DEVICE_PLUGIN", "DEVICE_CONFIG_HOST_FUNCTION_LIBRARY"
		};
		for (auto key : keys) {
			if (machine->config.get_devcfg_string(key, &value, false) == STD_E_OK) {
				fprintf(stderr, "ERROR: %s is unavailable for multiple machines\n", key);
				error = { MachineError::Code::not_supported, 1 };
				return nullptr;
			}
		}
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
		if (target_machine_validate_config(machine.get(), machine->process_state_plugin) != 0) {
			error = { MachineError::Code::not_supported, 1 };
			return nullptr;
		}
#endif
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
		if (!process) {
			const char *names[] = { "athrill_device_func_call", "athrill_device_raise_interrupt" };
			for (auto name : names) {
				uint32 size;
				AthrillAddrType address;
				if (symbol_get_gl(const_cast<char *>(name), strlen(name), &address, &size) >= 0) {
					fprintf(stderr, "ERROR: %s is unavailable for multiple machines\n", name);
					error = { MachineError::Code::not_supported, 1 };
					return nullptr;
				}
			}
		}
		file_address_mapping_init();
	}

	cpuemu_set_entry_addr(entry_addr);
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	if (!process) {
		next_machine_index++;
	}
#endif
	error = { MachineError::Code::none, 0 };
	return machine;
}

MachineError AthrillMachine::start_debugger()
{
	if (!is_process()) {
		fprintf(stderr, "ERROR: -i/-g is unavailable for multiple machines\n");
		return { MachineError::Code::not_supported, 1 };
	}
	ScopedMachineBinding binding(this);
	// The legacy CPU initializer takes a void pointer but only reads options.
	cpuemu_init(cpuemu_thread_run, const_cast<CmdOptionType *>(options));
	return { MachineError::Code::none, 0 };
}

MachineError AthrillMachine::start_background()
{
	ScopedMachineBinding binding(this);
	const auto &options = *this->options;
	cpuemu_init(NULL, const_cast<CmdOptionType *>(&options));
	initialized = true;
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	if (!is_process() && clock.device_clock.target_device->failed) {
		clock.failed = true;
		return { MachineError::Code::configuration, 1 };
	}
#endif
	cpuemu_set_cpu_end_clock(options.hakoniwa_asset_name != nullptr && options.timeout == 0
		? ULLONG_MAX : options.timeout);
	if (config.restoring) {
		configure_before_run();
	}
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

int AthrillMachine::run()
{
	if (!is_process() && !initialized) {
		return 1;
	}
	ScopedMachineBinding binding(this);
	(void)cpuemu_thread_run(NULL);
	ended = true;
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	if (!is_process()) {
		target_machine_finish();
#if defined(ATHRILL_ENABLE_MULTI_INSTANCE) && !defined(_WIN32)
		if (endpoint) {
			endpoint->stop();
		}
#endif
		return clock.failed ? 1 : 0;
	}
#endif
	return 0;
}

int AthrillMachine::reset()
{
	ended = false;
	ScopedMachineBinding binding(this);
	if (!is_process()) {
		if (!initialized || options->is_binary_data
			|| elf_reload(options->load_file.data, options->load_file.size, &config.memory_map) != STD_E_OK) {
			return 1;
		}
		cpuemu_reset();
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
		clock.stop_requested.store(false, std::memory_order_relaxed);
		clock.failed = clock.device_clock.target_device->failed;
		if (clock.failed) {
			return 1;
		}
#endif
		return 0;
	}
	if (hakoniwa_memmap == nullptr || elf_reload(hakoniwa_elf_data, hakoniwa_elf_size, hakoniwa_memmap) != STD_E_OK) {
		return 1;
	}
	cpuemu_reset();
	return 0;
}
