#ifndef ATHRILL_MACHINE_H
#define ATHRILL_MACHINE_H

#include <memory>

#include "machine_clock.h"
#include "machine_config.h"

extern "C" {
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

	// The options and the data they reference must outlive the machine.
	static Handle create(const CmdOptionType &options, MachineError &error);
	static void set_terminate_machine(AthrillMachine *machine);
#ifdef ATHRILL_ENABLE_MULTI_INSTANCE
	static AthrillMachine &current();
	CpuType &cpu() { return cpu_storage; }
	MpuAddressMapType &mpu() { return mpu_storage; }
#else
	static AthrillMachine &current() { return process_machine; }
	CpuType &cpu() { return virtual_cpu; }
	MpuAddressMapType &mpu() { return mpu_address_map; }
#endif

	AthrillMachine(const AthrillMachine &) = delete;
	AthrillMachine &operator=(const AthrillMachine &) = delete;
	AthrillMachine(AthrillMachine &&) = delete;
	AthrillMachine &operator=(AthrillMachine &&) = delete;

	void start_debugger();
	MachineError start_background();
	// The CPU loop exits the process at the end clock.
	void run();
	// Reload the image and reset the CPU for Hakoniwa.
	int reset();
	MachineClock clock;
	MachineConfig config;

private:
	AthrillMachine() = default;
	~AthrillMachine() = default;
	static AthrillMachine process_machine;
#ifdef ATHRILL_ENABLE_MULTI_INSTANCE
	alignas(128) CpuType cpu_storage{};
	alignas(128) MpuAddressMapType mpu_storage{};
#endif

	const CmdOptionType *options = nullptr;
	uint8 *hakoniwa_elf_data = nullptr;
	uint64 hakoniwa_elf_size = 0;
	MemoryAddressMapType *hakoniwa_memmap = nullptr;
};

#endif
