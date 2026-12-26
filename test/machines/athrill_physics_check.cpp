/*
 * A world for tests (--physics): a position that each cycle moves on by the machines' commands. It looks whether
 * athrill3 calls it as inc/athrill_physics.h says, and ends the process if not. The machines of athrill_physics_test
 * reach it as a device does, in the same library.
 */
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "athrill_physics.h"

namespace {
struct World {
	uint64_t cycle = 0;
	uint64_t end = 0;		// the world is known up to here
	bool open = false;
	bool ready = false;
	uint64_t command[4] = {};
	std::vector<uint64_t> positions;	// at the start of each cycle
} world;

void expect(bool right, const char *what)
{
	if (!right) {
		std::fprintf(stderr, "PHYSICSCHECK: %s\n", what);
		std::_Exit(3);
	}
}

int open(uint64_t cycle_ns)
{
	expect(!world.open, "open() twice");
	world = {};
	world.open = true;
	world.cycle = cycle_ns;
	return 1;
}

int ready(void)
{
	expect(world.open && !world.ready, "ready() at a wrong time");
	world.ready = true;
	return 1;
}

// No lock here and below: ThreadSanitizer finds a machine that does not wait.
void work(AthrillSimTime begin)
{
	expect(world.ready, "work() before ready()");
	expect(begin.ns == world.end, "a cycle is missing or came twice");
	uint64_t position = world.positions.empty() ? 0U : world.positions.back();
	for (const uint64_t command : world.command) {
		position = position * 3U + command;
	}
	world.positions.push_back(position);
	world.end = begin.ns + world.cycle;
}

void close(void)
{
	expect(world.open, "close() without open()");
	std::fprintf(stderr, "PHYSICSCHECK: up to %llu ns\n", static_cast<unsigned long long>(world.end));
	world.open = false;
}

const AthrillPhysicsModule module = {
	ATHRILL_PHYSICS_MODULE_MAGIC, ATHRILL_PHYSICS_MODULE_ABI, open, ready, work, close,
};
}

extern "C" const AthrillPhysicsModule *athrill_physics_module(void)
{
	return &module;
}

// For the machines: gives a command at this time, and returns the position then.
extern "C" uint64_t athrill_physics_check_use(uint32_t machine, uint64_t now_ns, uint64_t command)
{
	expect(world.ready, "used before ready()");
	expect(now_ns < world.end, "the world was not taken on in time");
	expect(now_ns + world.cycle >= world.end, "the world is too far ahead");
	world.command[machine] = command;
	return world.positions[now_ns / world.cycle];
}

extern "C" uint64_t athrill_physics_check_end(void)
{
	return world.end;
}
