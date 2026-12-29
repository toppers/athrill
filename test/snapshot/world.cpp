// SPDX-License-Identifier: MIT
#include "athrill_device_bus.h"
#include "athrill_physics.h"
#include "athrill_state.h"

#include <cstdlib>

struct AthrillDeviceBus {
	uint64_t pending = 0;
	uint32_t delivered = 0;
};

namespace {
constexpr uint64_t ms = 1000000;
struct World {
	uint64_t next = 0;
	uint64_t result = 0;
	bool ready = false;
	bool restoring = false;
} world;
}

#ifdef _WIN32
#define EXPORT extern "C" __declspec(dllexport)
#else
#define EXPORT extern "C"
#endif

EXPORT const AthrillDeviceBusModule *athrill_device_bus_module()
{
	static const AthrillDeviceBusOps ops{};
	static const AthrillDeviceBusModule module{
		ATHRILL_DEVICE_BUS_MODULE_MAGIC, ATHRILL_DEVICE_BUS_MODULE_ABI,
		[](const char *, uint32_t, uint64_t) { return new AthrillDeviceBus; },
		&ops,
		[](AthrillDeviceBus *) { return 1; },
		[](AthrillDeviceBus *bus, AthrillSimTime time) {
			if (time.ns == ms) {
				bus->pending = 3 * ms;
			}
			if (time.ns == bus->pending) {
				bus->pending = 0;
				bus->delivered++;
			}
		},
		[](AthrillDeviceBus *bus) { delete bus; }
	};
	return &module;
}

EXPORT const AthrillPhysicsModule *athrill_physics_module()
{
	static const AthrillPhysicsModule module{
		ATHRILL_PHYSICS_MODULE_MAGIC, ATHRILL_PHYSICS_MODULE_ABI,
		[](uint64_t cycle) { return cycle == ms && world.restoring == (std::getenv("RESTORE") != nullptr) ? 1 : 0; },
		[] { world.ready = true; return 1; },
		[](AthrillSimTime time) {
			if (!world.ready || time.ns != world.next || (time.ns == 0 && std::getenv("RESTORE"))) {
				std::abort();
			}
			world.result = world.result * 3 + 1;
			world.next += ms;
		},
		[] {}
	};
	return &module;
}

#ifndef NO_STATE
EXPORT void athrill_physics_restoring()
{
	world.restoring = true;
}

EXPORT void athrill_device_bus_state(AthrillDeviceBus *bus, const AthrillStateParts *parts)
{
	if (parts->mode == ATHRILL_STATE_ASK && std::getenv("REFUSE")) {
		parts->refuse(parts->context, "bus", "wire", "busy bus");
	}
	if (auto *io = parts->begin(parts->context, "bus", "", "fake", 1)) {
		ATHRILL_STATE_U64(io, bus, pending);
		ATHRILL_STATE_U32(io, bus, delivered, 1);
		parts->end(parts->context);
	}
}

EXPORT void athrill_physics_state(const AthrillStateParts *parts)
{
	if (!world.ready) {
		std::abort();
	}
	if (auto *io = parts->begin(parts->context, "world", "", "fake", 1)) {
		ATHRILL_STATE_U64(io, &world, next);
		ATHRILL_STATE_U64(io, &world, result);
		parts->end(parts->context);
	}
}
#endif
