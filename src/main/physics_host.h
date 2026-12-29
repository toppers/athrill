#ifndef ATHRILL_PHYSICS_HOST_H
#define ATHRILL_PHYSICS_HOST_H

#include <cstdint>
#include <string>

#include "athrill_physics.h"
#include "athrill_state.h"

// athrill3's side of the physics that the conductor takes on (inc/athrill_physics.h).
class PhysicsHost final {
public:
	std::string path;	// of the library; empty: the devices take the physics on themselves
	uint64_t cycle_us = 0;	// 0: as long as the conductor's window

	PhysicsHost() = default;
	PhysicsHost(const PhysicsHost &) = delete;
	PhysicsHost &operator=(const PhysicsHost &) = delete;
	// After the machines.
	~PhysicsHost();

	bool is_used() const { return !path.empty(); }
	// Before the machines are made. window_ns is 0 when they do not wait for each other. False: it said why.
	bool load(uint64_t window_ns, bool snapshots = false, bool restoring = false);
	void state(const AthrillStateParts *parts);
	// All machines have made their devices, none has run: takes the world on for the first cycle.
	bool ready(bool restoring = false);
	// All machines wait at boundary.
	void work(AthrillSimTime boundary);

private:
	AthrillPhysicsState save_state = nullptr;
	const AthrillPhysicsModule *module = nullptr;
};

#endif
