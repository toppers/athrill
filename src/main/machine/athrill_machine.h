#ifndef ATHRILL_MACHINE_H
#define ATHRILL_MACHINE_H

#include <memory>
#include <cstdio>
#include <vector>

#include "machine_clock.h"
#include "athrill_machine_thread.h"
#ifdef ATHRILL_ENABLE_MULTI_INSTANCE
#include "athrill_cpu_module.h"
#endif
#include "console_endpoint.h"
#include "machine_config.h"

#include "athrill_machine_program.h"
#include "athrill_memory.h"

extern "C" {
#include "symbol_ops_state.h"
#include "data_type/elf_dwarf_data_type_state.h"
#include "file_address_mapping_state.h"
#include "hash_state.h"
#include "athrill_host_function_state.h"
#include "elf_section_state.h"
#include "elf_dwarf_abbrev_state.h"
#include "elf_dwarf_info_state.h"
#include "elf_dwarf_line_state.h"
#include "elf_dwarf_loc_state.h"
#include "elf_dwarf_info_ops_state.h"
#include "cpuemu_ops.h"
#include "mpu.h"
#include "option/option.h"
}

struct MachineError {
	enum class Code {
		none,
		not_supported,
		configuration,
		load,
		hakoniwa,
	};

	Code code;
	int exit_status;
};

class AthrillMachine final {
public:
	struct Release {
		void operator()(AthrillMachine *machine) const;
	};
	using Handle = std::unique_ptr<AthrillMachine, Release>;

	// The caller owns the options and their data, which must outlive the machine.
	// Section and DWARF tables borrow the ELF buffer in options.load_file,
	// including across a Hakoniwa reload, which restores guest bytes.
	static Handle create(const CmdOptionType &options, MachineError &error, const char *directory = nullptr, bool restoring = false);
	void state(const AthrillStateParts *parts);
	void configure_before_run();
	void identity(void *context, IdentityItem item) const;
	// The CLI owns the process and its exit handlers, even in a multi-instance build.
	static Handle create_process(const CmdOptionType &options, MachineError &error);
	bool is_process() const { return clock.is_process(); }
	// For independently run machines, set before starting.
	// Streams remain owned by the caller.
	void set_output(FILE *console, FILE *diagnostics);
	FILE *console_stream(uint32 channel) const;
#ifdef ATHRILL_ENABLE_MULTI_INSTANCE
	const char *copy_refusal = nullptr;
	AthrillConsoleOutput console_output = nullptr;
	void *console_context = nullptr;
	void set_console_log(FILE *stream) { console_log = stream; }
	FILE *console_log_stream() const { return console_log; }
#endif
	#if defined(ATHRILL_ENABLE_MULTI_INSTANCE) && !defined(_WIN32)
	void enable_console_endpoint(bool tcp);
	ConsoleEndpoint *console_endpoint() const { return endpoint.get(); }
#endif
	FILE *diagnostic_stream() const { return diagnostics != nullptr ? diagnostics : stderr; }
	// May be called from another thread. The caller then joins the run thread.
	void request_stop();
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	bool stop_requested() const { return clock.stop_requested.load(std::memory_order_relaxed); }
#endif
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	friend void *athrill_debug_array_realloc(void *pointer, size_t size);
#endif
	uint32 index() const { return machine_index; }
	static void set_terminate_machine(AthrillMachine *machine);
	int register_device_cleanup(void (*cleanup)(void *), void *context);
#ifdef ATHRILL_ENABLE_MULTI_INSTANCE
	static AthrillMachine &current();
	CpuType &cpu() { return cpu_storage; }
	const CpuType &cpu() const { return cpu_storage; }
	MpuAddressMapType &mpu() { return mpu_storage; }
#else
	static AthrillMachine &current() { return process_machine; }
	CpuType &cpu() { return virtual_cpu; }
	const CpuType &cpu() const { return virtual_cpu; }
	MpuAddressMapType &mpu() { return mpu_address_map; }
#endif

	AthrillMachine(const AthrillMachine &) = delete;
	AthrillMachine &operator=(const AthrillMachine &) = delete;
	AthrillMachine(AthrillMachine &&) = delete;
	AthrillMachine &operator=(AthrillMachine &&) = delete;

	MachineError start_debugger();
	MachineError start_background();
	// Call start_background first. Runs synchronously.
	// Join the executing thread before releasing the handle.
	// The process machine exits at the end clock.
	int run();
	// Reload the image and reset the CPU, with execution stopped.
	int reset();
	MachineClock clock;
	MachineConfig config;
	AthrillMachineDeviceBus device_bus{};	// set before starting
	const MachineProgram *program() { return &loaded_program.table; }

private:
	class ScopedMachineBinding final {
	public:
		explicit ScopedMachineBinding(AthrillMachine *machine, bool keep = false)
			: previous(athrill_exchange_thread_machine(machine)), restore(!keep) {}
		~ScopedMachineBinding()
		{
			if (restore) {
				(void)athrill_exchange_thread_machine(previous);
			}
		}
		ScopedMachineBinding(const ScopedMachineBinding &) = delete;
		ScopedMachineBinding &operator=(const ScopedMachineBinding &) = delete;

	private:
		void *previous;
		bool restore;
	};
	AthrillMachine() = default;
	~AthrillMachine() = default;
	static AthrillMachine process_machine;
	static Handle create_impl(const CmdOptionType &, MachineError &, bool process, const char *, bool);
	FILE *console = nullptr;
#ifdef ATHRILL_ENABLE_MULTI_INSTANCE
	FILE *console_log = nullptr;
#endif
	#if defined(ATHRILL_ENABLE_MULTI_INSTANCE) && !defined(_WIN32)
	std::unique_ptr<ConsoleEndpoint> endpoint;
#endif
	FILE *diagnostics = nullptr;
	uint32 machine_index = 0U;
	bool initialized = false;
	bool ended = false;
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	std::vector<void *> debug_arrays;
	void *process_state_plugin = nullptr;
#endif
	static void cleanup_device_at_exit();
	void (*device_cleanup)(void *) = nullptr;
	void *device_cleanup_context = nullptr;
#ifdef ATHRILL_ENABLE_MULTI_INSTANCE
	alignas(128) CpuType cpu_storage{};
	alignas(128) MpuAddressMapType mpu_storage{};
#endif

	struct alignas(128) ProgramStorage {
		ElfSectionState sections{};
		ElfDwarfAbbrevState abbrev{};
		ElfDwarfInfoState info{};
		ElfDwarfLineState line{};
		ElfDwarfLocState locations{};
		ElfDwarfOpsState ops{};
		SymbolState symbols{};
		DwarfDataTypeState types{};
		FileAddressMappingState source{};
		HashState hash{};
		HostFunctionState host_functions{};
		MachineProgram table{};
	};
	ProgramStorage loaded_program;

	const CmdOptionType *options = nullptr;
	uint8 *hakoniwa_elf_data = nullptr;
	uint64 hakoniwa_elf_size = 0;
	MemoryAddressMapType *hakoniwa_memmap = nullptr;
};

#endif
