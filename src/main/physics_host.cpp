#include "physics_host.h"

#include <cstdio>

#include "machine_modules.h"

PhysicsHost::~PhysicsHost()
{
	if (module != nullptr) {
		module->close();
	}
}

bool PhysicsHost::load(uint64_t window_ns, bool snapshots, bool restoring)
{
	if (!is_used()) {
		return true;
	}
	if (window_ns == 0U) {
		std::fputs("ERROR: --physics needs a common time: --max-delay-usec must not be 0\n", stderr);
		return false;
	}
	if (cycle_us == 0U) {
		cycle_us = window_ns / 1000U;
	}
	if ((cycle_us * 1000U) % window_ns != 0U) {
		std::fprintf(stderr, "ERROR: --physics-cycle-usec %llu must be a multiple of --max-delay-usec %llu\n",
			static_cast<unsigned long long>(cycle_us), static_cast<unsigned long long>(window_ns / 1000U));
		return false;
	}
	void *extra = nullptr;
	auto function = reinterpret_cast<AthrillPhysicsModuleFunction>(
		load_module_symbol(path, ATHRILL_PHYSICS_MODULE_SYMBOL, snapshots ? ATHRILL_PHYSICS_STATE_SYMBOL : nullptr, &extra));
	save_state = reinterpret_cast<AthrillPhysicsState>(extra);
	if (function == nullptr) {
		return false;
	}
	const AthrillPhysicsModule *found = function();
	if (found == nullptr || found->magic != ATHRILL_PHYSICS_MODULE_MAGIC || found->abi != ATHRILL_PHYSICS_MODULE_ABI) {
		std::fprintf(stderr, "ERROR: %s has another physics interface than athrill3\n", path.c_str());
		return false;
	}
	if (restoring) {
		load_module_symbol(path, ATHRILL_PHYSICS_MODULE_SYMBOL, ATHRILL_PHYSICS_RESTORING_SYMBOL, &extra);
		if (extra != nullptr) {
			reinterpret_cast<AthrillPhysicsRestoring>(extra)();
		}
	}
	if (found->open(cycle_us * 1000U) == 0) {
		return false;
	}
	module = found;
	return true;
}

bool PhysicsHost::ready(bool restoring)
{
	if (module == nullptr) {
		return true;
	}
	if (module->ready() == 0) {
		return false;
	}
	if (!restoring) {
		module->work({0});
	}
	return true;
}

void PhysicsHost::state(const AthrillStateParts *parts)
{
	if (save_state != nullptr) {
		save_state(parts);
	}
	else if (is_used()) {
		auto name = path.substr(path.find_last_of("/\\") + 1);
		parts->refuse(parts->context, "physics", name.c_str(), "no snapshot support");
	}
}

void PhysicsHost::work(AthrillSimTime boundary)
{
	if (module != nullptr && boundary.ns % (cycle_us * 1000U) == 0U) {
		module->work(boundary);
	}
}
