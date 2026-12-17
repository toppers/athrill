#ifndef ATHRILL_MACHINE_H
#define ATHRILL_MACHINE_H

#include <memory>

extern "C" {
#include "cpuemu_ops.h"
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
	// The options and the data they reference must outlive the machine.
	static std::unique_ptr<AthrillMachine> create(const CmdOptionType &options, MachineError &error);
	~AthrillMachine();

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

private:
	explicit AthrillMachine(const CmdOptionType &options);

	const CmdOptionType &options;
	MemoryAddressMapType memmap{};
	uint8 *hakoniwa_elf_data = nullptr;
	uint64 hakoniwa_elf_size = 0;
	MemoryAddressMapType *hakoniwa_memmap = nullptr;
};

#endif
