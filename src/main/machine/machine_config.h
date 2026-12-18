#ifndef ATHRILL_MACHINE_CONFIG_H
#define ATHRILL_MACHINE_CONFIG_H

extern "C" {
#include "cpuemu_ops.h"
#include "cpu_control/dbg_cpu_callback.h"
#include "file.h"
}

class alignas(128) MachineConfig final {
public:
	Std_ReturnType set_comm_fifocfg(const char* fifocfg);
	const char* get_comm_rx_fifo();
	const char* get_comm_tx_fifo();
	Std_ReturnType load_devcfg(const char *path);
	Std_ReturnType load_memmap(const char *path, MemoryAddressMapType *map);
	Std_ReturnType get_devcfg_value(const char* key, uint32 *value);
	Std_ReturnType get_devcfg_value_hex(const char* key, uint32 *value);
	Std_ReturnType get_devcfg_string(const char* key, char **value, bool echo = true);
	Std_ReturnType get_devcfg_string_pair_at(const char *key, uint32 occurrence,
		char **first, char **second);

	void set_debug_romdata();

	MemoryAddressMapType memory_map{};
	DbgCpuCallbackFuncEnableType debug_options{};
	std_bool is_cui_mode = FALSE;

private:
	Std_ReturnType parse_fifopath(char *buffer, uint32 len);

	struct FifoPaths {
		TokenStringType folder_path;
		TokenStringType rx_path;
		TokenStringType tx_path;
	};

	struct DeviceParameters {
		uint32 param_num;
		struct {
			TokenValueType key;
			TokenValueType value;
			TokenValueType second_value;
			uint32 value_num;
		} param[128];
	};

	FifoPaths fifo_paths{};
	FileType fifo_config_file{};
	DeviceParameters device_parameters{};
	char device_config_buffer[4096]{};
	TokenContainerType device_config_tokens{};
	FileType device_config_file{};
	FileType memory_config_file{};
	char memory_config_buffer[4096]{};
	TokenContainerType memory_config_tokens{};
	TokenContainerType rom_parameter_tokens{};
};

#endif
