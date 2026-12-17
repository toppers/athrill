#include "athrill_machine.h"

#include <atomic>
#include <iostream>

extern "C" {
#include "athrill_memory.h"
#include "file_address_mapping.h"
#include "loader/loader.h"
}
#include "hakoniwa/athrill_hakoniwa.h"

AthrillMemHeadType athrill_mem_head = { NULL, NULL };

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

AthrillMachine::AthrillMachine(const CmdOptionType &options)
	: options(options)
{
}

AthrillMachine::~AthrillMachine()
{
	if (hakoniwa_machine == this) {
		hakoniwa_machine = nullptr;
	}
}

std::unique_ptr<AthrillMachine> AthrillMachine::create(const CmdOptionType &options, MachineError &error)
{
	if (!claim_machine_slot()) {
		error = { MachineError::Code::not_supported, 1 };
		return nullptr;
	}

	std::unique_ptr<AthrillMachine> machine(new AthrillMachine(options));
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
		if (cpuemu_load_memmap(options.memfilepath, &machine->memmap) != STD_E_OK) {
			error = { MachineError::Code::configuration, -1 };
			return nullptr;
		}
	}

	if (options.is_binary_data) {
		binary_load((uint8*)options.load_file.data, 0U, options.load_file.size);
	}
	else {
		if (elf_load((uint8*)options.load_file.data, options.load_file.size, &machine->memmap, &entry_addr) != STD_E_OK) {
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
	// The legacy CPU initializer takes a void pointer but only reads options.
	cpuemu_init(cpuemu_thread_run, const_cast<CmdOptionType *>(&options));
}

MachineError AthrillMachine::start_background()
{
	cpuemu_init(NULL, const_cast<CmdOptionType *>(&options));
	cpuemu_set_cpu_end_clock(options.hakoniwa_asset_name != nullptr && options.timeout == 0
		? (uint64)-1 : options.timeout);
	if (options.hakoniwa_asset_name != nullptr) {
		hakoniwa_elf_data = (uint8 *)options.load_file.data;
		hakoniwa_elf_size = options.load_file.size;
		hakoniwa_memmap = &memmap;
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
	(void)cpuemu_thread_run(NULL);
}

int AthrillMachine::reset()
{
	if (hakoniwa_memmap == nullptr || elf_reload(hakoniwa_elf_data, hakoniwa_elf_size, hakoniwa_memmap) != STD_E_OK) {
		return 1;
	}
	cpuemu_reset();
	return 0;
}
