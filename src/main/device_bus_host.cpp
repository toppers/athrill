#include "device_bus_host.h"

#include <cstdio>
#include <cstring>

#include "machine_modules.h"

DeviceBusHost *DeviceBusHost::host;

DeviceBusHost::~DeviceBusHost()
{
	if (handle != nullptr) {
		module->destroy(handle);
	}
	host = nullptr;
}

bool DeviceBusHost::rename(size_t machine, const char *words)
{
	const char *equals = std::strchr(words, '=');

	if (equals == nullptr || equals == words || equals[1] == '\0') {
		return false;
	}
	renames.push_back({machine, std::string(words, equals), equals + 1, false});
	return true;
}

bool DeviceBusHost::load(size_t machine_num, uint64_t window_ns)
{
	if (!is_used()) {
		return true;
	}
	auto function = reinterpret_cast<AthrillDeviceBusModuleFunction>(
		load_module_symbol(path, ATHRILL_DEVICE_BUS_MODULE_SYMBOL));
	if (function == nullptr) {
		return false;
	}
	module = function();
	if (module == nullptr || module->magic != ATHRILL_DEVICE_BUS_MODULE_MAGIC
		|| module->abi != ATHRILL_DEVICE_BUS_MODULE_ABI) {
		std::fprintf(stderr, "ERROR: %s has another device bus interface than athrill3\n", path.c_str());
		return false;
	}
	handle = module->create(config.c_str(), static_cast<uint32_t>(machine_num), window_ns);
	if (handle == nullptr) {
		return false;
	}
	host = this;
	machine_ops = *module->ops;
	machine_ops.open = open;
	return true;
}

void DeviceBusHost::work_with(const AthrillTimeModule &time, AthrillTimeConductor *conductor)
{
	time.set_boundary(conductor, work, this);
}

void DeviceBusHost::work(void *context, AthrillSimTime boundary)
{
	const auto *me = static_cast<const DeviceBusHost *>(context);

	me->module->work(me->handle, boundary);
}

// A machine also opens its ports again when it makes its devices anew, after a reset: then others are running.
AthrillDeviceBusPort *DeviceBusHost::open(AthrillDeviceBus *bus, uint32_t machine, const char *bus_name,
	uint64_t address, AthrillDeviceBusKind kind)
{
	for (auto &rename : host->renames) {
		if (rename.machine == machine && rename.name == bus_name) {
			if (!host->is_ready) {
				rename.used = true;
			}
			bus_name = rename.other.c_str();
			break;
		}
	}
	return host->module->ops->open(bus, machine, bus_name, address, kind);
}

bool DeviceBusHost::ready()
{
	bool fits = true;

	if (!is_used()) {
		return true;
	}
	for (const auto &rename : renames) {
		if (!rename.used) {
			std::fprintf(stderr, "ERROR: machine %zu: --bus %s=%s: no device of it is on a bus %s\n", rename.machine,
				rename.name.c_str(), rename.other.c_str(), rename.name.c_str());
			fits = false;
		}
	}
	is_ready = true;
	return module->ready(handle) != 0 && fits;
}
