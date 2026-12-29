#ifndef ATHRILL_DEVICE_BUS_HOST_H
#define ATHRILL_DEVICE_BUS_HOST_H

#include <cstdint>
#include <string>
#include <vector>

#include "athrill_device_bus.h"
#include "athrill_state.h"

/*
 * athrill3's side of athrill-device-bus, a library that athrill-device builds (inc/athrill_device_bus.h): it loads the
 * library, gives the buses to the machines, and has them work when all machines have reached a boundary.
 */
class DeviceBusHost final {
public:
	std::string path;	// of the library; empty: there are no buses
	std::string config;	// the JSON file that defines them

	DeviceBusHost() = default;
	DeviceBusHost(const DeviceBusHost &) = delete;
	DeviceBusHost &operator=(const DeviceBusHost &) = delete;
	// After the machines and the conductor.
	~DeviceBusHost();

	bool is_used() const { return !path.empty(); }
	// <name>=<other>: the devices of the machine that ask for bus name get other. False: it is not of this form.
	bool rename(size_t machine, const char *words);
	// Before the machines are made. window_ns is 0 when they do not wait for each other. False: it said why.
	bool load(size_t machine_num, uint64_t window_ns, bool snapshots = false);
	void state(const AthrillStateParts *parts);
	// All machines wait at boundary.
	void work(AthrillSimTime boundary);
	// For the machines. An open() renames the bus.
	const AthrillDeviceBusOps *ops() const { return &machine_ops; }
	AthrillDeviceBus *buses() const { return handle; }
	// All machines have made their devices, none has run. False: it said what does not fit.
	bool ready();
	// After the machines have ended: the library tells what was sent and lost.
	void close();

private:
	AthrillDeviceBusState save_state = nullptr;
	struct Rename {
		size_t machine;
		std::string name;
		std::string other;
		bool used;
	};

	static AthrillDeviceBusPort *open(AthrillDeviceBus *bus, uint32_t machine, const char *bus_name, uint64_t address,
		AthrillDeviceBusKind kind);

	static DeviceBusHost *host;	// open() has no context, and the process has its buses once
	const AthrillDeviceBusModule *module = nullptr;
	AthrillDeviceBus *handle = nullptr;
	AthrillDeviceBusOps machine_ops{};
	std::vector<Rename> renames;
	bool is_ready = false;
};

#endif
