#include "athrill_machine.h"
#include "athrill_machine_thread.h"
#include "athrill_version.h"

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
// A star matches the variable part of a key.
bool host_setting(std::string_view key)
{
	static const std::string_view keys[] = {
		"DEVICE_CONFIG_DEVICE_TREE", "DEVICE_CONFIG_DEVICE_PLUGIN", "DEVICE_CONFIG_DEVICE_PLUGIN_*",
		"DEVICE_CONFIG_HOST_FUNCTION_LIBRARY", "DEVICE_CONFIG_VIRTFS_TOP", "DEVICE_CONFIG_UART_BASENAME",
		"DEVICE_CONFIG_BT_BASENAME", "DEVICE_CONFIG_SERIAL_FILFO_*_RD_FIFO",
		"DEVICE_CONFIG_SERIAL_FILFO_*_WR_FIFO", "DEVICE_CONFIG_CONSOLE_STDIN",
		"DEBUG_FUNC_MROS_MASTER_IPADDR", "DEBUG_FUNC_MROS_NODE_IPADDR", "DEBUG_FUNC_MROS_SLAVE_PORT_NO",
		"DEBUG_FUNC_MROS_PUBLISHER_PORT_NO", "DEBUG_FUNC_REMOTE_ATHRILL_LISTEN_PORT_NO",
		"DEBUG_FUNC_REMOTE_CLIENT_LISTEN_PORT_NO", "DEBUG_FUNC_OPLOG",
		"DEVICE_CONFIG_DISK_*", "DEVICE_CONFIG_EEPROM_*", "DEVICE_CONFIG_SDCARD_IMAGE",
		"DEVICE_CONFIG_STM32_SDCARD_IMAGE", "DEVICE_CONFIG_STM32_FRAM_FILE",
		"DEVICE_CONFIG_STM32_UART_RX_FILE", "DEVICE_CONFIG_STM32_UART_TX_FILE",
		"DEVICE_CONFIG_STM32_UART*_TCP_PORT", "DEVICE_CONFIG_STM32_UART*_UDP_LISTEN_PORT",
		"DEVICE_CONFIG_STM32_UART*_UDP_PEER_*", "DEVICE_CONFIG_STM32_ACTUATOR_FILE",
		"DEVICE_CONFIG_SCREEN_VNC_PORT", "DEVICE_CONFIG_ETHERNET_TCP_PORT", "DEVICE_CONFIG_W5500_TCP_PORT",
		"DEVICE_CONFIG_WIFI_TCP_PORT", "DEVICE_CONFIG_ERBIUM_UART_TCP_PORT", "DEVICE_CONFIG_ERBIUM_UART_RX_FILE",
		"DEVICE_CONFIG_PL011_RX_FILE", "DEVICE_CONFIG_BUZZER_FILE", "DEVICE_CONFIG_BUZZER_WAV",
		"DEVICE_CONFIG_LCD_FILE", "DEVICE_CONFIG_DSHOT_ESC_FILE", "DEVICE_CONFIG_RC_SCENARIO_FILE",
		"DEVICE_CONFIG_MAVLINK_SCENARIO_FILE", "DEVICE_CONFIG_EV3_MANIFEST",
		"DEVICE_CONFIG_EV3_SENSOR_LIBRARY", "DEVICE_CONFIG_EV3_TRACE_FILE", "DEVICE_CONFIG_RASPIMOUSE_MANIFEST",
		"DEVICE_CONFIG_RASPIMOUSE_SENSOR_LIBRARY", "DEVICE_CONFIG_RASPIMOUSE_TRACE_FILE",
		"HAKO_AIRCRAFT_CONFIG_PATH", "HAKO_SENSOR_DEVICE_SENSORS", "HAKO_SENSOR_DEVICE_TRUTH_LOG",
		"HAKO_SENSOR_DEVICE_TRACE_PATH", "HAKO_SENSOR_DEVICE_FLIGHT_TRACE_PATH", "HAKO_SENSOR_DEVICE_ROTOR_FAULT_FILE",
		"HAKO_GZ_LOG_RECORD_PATH", "HAKO_GZ_STATE_LOG", "GZ_IP", "GZ_SIM_RESOURCE_PATH",
	};
	for (auto pattern : keys) {
		auto star = pattern.find('*');
		if (star == pattern.npos) {
			if (key == pattern) {
				return true;
			}
			continue;
		}
		if (key.substr(0, star) != pattern.substr(0, star)) {
			continue;
		}
		auto suffix = pattern.substr(star + 1);
		if (suffix.empty() || (suffix.back() == '*' && key.find(suffix.substr(0, suffix.size() - 1), star) != key.npos)
			|| (key.size() >= star + suffix.size() && key.substr(key.size() - suffix.size()) == suffix)) {
			return true;
		}
	}
	return false;
}

void input(void *context, IdentityItem item, const char *kind, const char *path)
{
	if (path == nullptr) {
		return;
	}
	std::ifstream file(path, std::ios::binary | std::ios::ate);
	const auto size = file.tellg();
	if (size < 0 || !file.seekg(0)) {
		throw std::runtime_error(std::string("cannot read ") + kind);
	}
	std::vector<char> data(static_cast<size_t>(size));
	if (!file.read(data.data(), data.size())) {
		throw std::runtime_error(std::string("cannot read ") + kind);
	}
	item(context, kind, "", data.data(), data.size());
}

void text_item(void *context, IdentityItem item, const char *kind, const char *name, std::string_view value)
{
	item(context, kind, name, value.data(), value.size());
}

#ifdef ATHRILL_TARGET_HAS_STATE
MpuAddressRegionType &region(MpuAddressMapType &map, uint32 index)
{
	return index < map.dynamic_map_num ? map.dynamic_map[index] : map.map[index - map.dynamic_map_num];
}

void memory_state(MpuAddressMapType &map, const AthrillStateParts *parts)
{
	auto *io = parts->begin(parts->context, "memory-map", "", "athrill", 1);
	if (!io) {
		return;
	}
	const uint32 count = map.dynamic_map_num + MPU_CONFIG_REGION_NUM;
	uint32 saved_count = count;
	if (io->value(io->context, "regions", ATHRILL_STATE_TYPE_U32, &saved_count, count) != count) {
		io->refuse(io->context, "wrong memory region count");
		parts->end(parts->context);
		return;
	}
	std::vector<uint8> backed(count);
	for (uint32 i = 0; i < count; i++) {
		auto &r = region(map, i);
		uint64 start = r.start;
		uint64 size = r.size;
		uint32 type = r.type;
		const auto saved_start = io->value(io->context, "start", ATHRILL_STATE_TYPE_U64, &start, ATHRILL_ADDR_MAX);
		const auto saved_size = io->value(io->context, "size", ATHRILL_STATE_TYPE_U64, &size, ATHRILL_ADDR_MAX);
		const auto saved_type = io->value(io->context, "type", ATHRILL_STATE_TYPE_U32, &type, REGION_UNKNOWN);
		if (saved_start != r.start || saved_size != r.size || saved_type != (uint32)r.type) {
			io->refuse(io->context, "memory region differs");
		}
		int present = r.type != DEVICE && r.data != nullptr;
		backed[i] = io->value(io->context, "backed", ATHRILL_STATE_TYPE_BOOL, &present, 1);
		if (!r.is_malloc && backed[i] != (r.type != DEVICE && r.data != nullptr)) {
			io->refuse(io->context, "memory backing differs");
		}
		if (r.is_malloc && io->mode == ATHRILL_STATE_LOAD) {
			if (backed[i] && !r.data) {
				r.data = static_cast<uint8 *>(std::malloc(r.size));
				if (!r.data) {
					io->refuse(io->context, "cannot allocate heap unit");
					backed[i] = 0;
				}
			}
			else if (!backed[i]) {
				std::free(r.data);
				r.data = nullptr;
			}
		}
	}
	mpu_malloc_state(&map, io);
	ATHRILL_STATE_U32(io, &map, read_hint, map.dynamic_map_num);
	ATHRILL_STATE_U32(io, &map, write_hint, map.dynamic_map_num);
	parts->end(parts->context);
	for (uint32 i = 0; i < count; i++) {
		auto &r = region(map, i);
		if (backed[i]) {
			parts->memory(parts->context, r.start, r.data, r.size);
		}
	}
}
#endif
}

void MachineConfig::identity(void *context, IdentityItem item) const
{
	for (uint32 i = 0; i < device_parameters.param_num; i++) {
		const auto &param = device_parameters.param[i];
		auto key = reinterpret_cast<const char *>(param.key.body.str.str);
		const auto &value = param.value;
		if (host_setting(key)) {
			if (strcmp(key, "DEVICE_CONFIG_DEVICE_TREE") == 0 && value.type == TOKEN_TYPE_STRING) {
				auto path = value.body.str;
				parse_devcfg_environment(&path);
				input(context, item, "device tree", reinterpret_cast<const char *>(path.str));
			}
			continue;
		}
		if (value.type == TOKEN_TYPE_VALUE_DEC) {
			text_item(context, item, "setting", key, std::to_string(value.body.dec.value));
		}
		else if (value.type == TOKEN_TYPE_VALUE_HEX) {
			char hex[32];
			std::snprintf(hex, sizeof(hex), "0x%" ATHRILL_ADDR_HEX_FORMAT, value.body.hex.value);
			text_item(context, item, "setting", key, hex);
		}
		else if (value.type == TOKEN_TYPE_STRING) {
			auto text = value.body.str;
			parse_devcfg_environment(&text);
			text_item(context, item, "setting", key, reinterpret_cast<const char *>(text.str));
		}
	}
}

void AthrillMachine::identity(void *context, IdentityItem item) const
{
	text_item(context, item, "core", "", ATHRILL_CORE_VERSION);
	text_item(context, item, "target", "", ATHRILL_TARGET_VERSION);
	text_item(context, item, "arch", "", ATHRILL_TARGET_ARCH);
	item(context, "program", "", options->load_file.data, options->load_file.size);
	input(context, item, "memory map", options->memfilepath);
	config.identity(context, item);
	text_item(context, item, "setting", "cores", std::to_string(
		options->core_id_num ? options->core_id_num : CPU_CONFIG_CORE_NUM));
	text_item(context, item, "setting", "frequency", std::to_string(cpu().cpu_freq));
	text_item(context, item, "setting", "binary", options->is_binary_data ? "1" : "0");
}

void AthrillMachine::state(const AthrillStateParts *parts)
{
	ScopedMachineBinding binding(this);
	auto refuse = [parts](const char *reason) {
		parts->refuse(parts->context, "machine", "", reason);
	};
	if (parts->mode == ATHRILL_STATE_ASK) {
		if (is_process()) {
			refuse("process machine");
		}
		if (config.is_cui_mode) {
			refuse("debugger");
		}
		if (!initialized || ended || clock.device_clock.clock >= clock.get_end_clock()) {
			refuse("machine has ended");
		}
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
		if (!clock.has_time_gate()) {
			refuse("no shared time");
		}
		if (clock.failed || (initialized && clock.device_clock.target_device->failed)) {
			refuse("machine failed");
		}
		if (stop_requested()) {
			refuse("stop requested");
		}
#endif
#ifdef ATHRILL_ENABLE_PARALLEL_CORES
		if (clock.parallel) {
			refuse("cores run in separate threads");
		}
#endif
		char *library;
		if (config.get_devcfg_string("DEVICE_CONFIG_HOST_FUNCTION_LIBRARY", &library, false) == STD_E_OK) {
			refuse("host function library");
		}
		if (options->hakoniwa_asset_name) {
			refuse("Hakoniwa");
		}
		if (options->fifocfgpath) {
			refuse("FIFO serial");
		}
		for (uint32 i = 0; i < config.memory_map.ram_num; i++) {
			if (config.memory_map.ram[i].type == MemoryAddressImplType_MMAP) {
				refuse("shared memory");
			}
		}
		if (config.memory_map.dev_num != 0U) {
			refuse("external device");
		}
	}
#ifdef ATHRILL_TARGET_HAS_STATE
	// At time 0 no instruction has run yet, and the reset PC would come only after the save.
	if (parts->mode == ATHRILL_STATE_ASK && initialized && !clock.configured) {
		configure_before_run();
	}
	target_cpu_state(parts);
	if (auto *io = parts->begin(parts->context, "clock", "", "athrill", 1)) {
		clock.state(cpu(), io);
		parts->end(parts->context);
	}
	if (auto *io = parts->begin(parts->context, "console", "", "athrill", 1)) {
		clock.console_pending.state(clock.console_input, io);
		parts->end(parts->context);
	}
	memory_state(mpu(), parts);
	target_device_state(parts);
	if (parts->mode == ATHRILL_STATE_LOADED) {
		config.restoring = false;
	}
#else
	parts->refuse(parts->context, "cpu", ATHRILL_TARGET_ARCH, "target has no snapshot support");
#endif
}
