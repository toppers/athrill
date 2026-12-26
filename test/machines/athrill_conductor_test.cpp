/*
 * Tests athrill-conductor without CPUs: threads play the machines.
 * How to run it: CMakeLists.txt in this directory.
 */
#include <atomic>
#include <chrono>
#include <cstdio>
#include <deque>
#include <random>
#include <thread>
#include <vector>

#include "athrill_conductor.h"

namespace {
const AthrillTimeModule &module = *athrill_conductor();
int failures = 0;

void check(const char *name, bool passed)
{
	std::printf("%s %s\n", passed ? "PASS" : "FAIL", name);
	failures += passed ? 0 : 1;
}

struct Player {
	std::atomic<uint64_t> now{0};
	std::atomic<bool> running{true};
	uint64_t end = 0;
	std::vector<uint64_t> grants;
	uint64_t farthest = 0;		// ahead of the slowest one
};

// Runs a player to its end: asks at each time it was allowed, as a machine does.
void play(AthrillTimeConductor *conductor, std::deque<Player> &players, uint32_t index, unsigned seed)
{
	Player &me = players[index];
	std::mt19937 random(seed);
	uint64_t allowed = 0;

	while (me.now.load() < me.end) {
		allowed = module.advance(conductor, index, {me.now.load()}).ns;
		me.grants.push_back(allowed);
		if (random() % 8 == 0) {
			std::this_thread::sleep_for(std::chrono::microseconds(random() % 100));
		}
		me.now.store(std::min(allowed, me.end));
		for (const auto &other : players) {
			const uint64_t now = other.now.load();
			if (other.running.load() && me.now.load() > now) {
				me.farthest = std::max(me.farthest, me.now.load() - now);
			}
		}
	}
	me.running.store(false);
	module.leave(conductor, index);
}

void play_all(uint64_t window, const std::vector<uint64_t> &ends, std::deque<Player> &players, unsigned seed)
{
	AthrillTimeConductor *conductor = module.create(static_cast<uint32_t>(ends.size()), window);
	std::vector<std::thread> threads;

	for (const uint64_t end : ends) {
		players.emplace_back();
		players.back().end = end;
	}
	for (uint32_t i = 0; i < ends.size(); i++) {
		threads.emplace_back([&, i] { play(conductor, players, i, seed + i); });
	}
	for (auto &thread : threads) {
		thread.join();
	}
	module.destroy(conductor);
}

// Each machine gets the ends of the windows, one after the other, whatever the threads do.
void test_windows(uint32_t machine_num, uint64_t window)
{
	std::deque<Player> players;
	bool grants = true, near = true;

	play_all(window, std::vector<uint64_t>(machine_num, 2000 * window), players, 1);
	for (const auto &player : players) {
		grants = grants && player.grants.size() == 2000;
		for (size_t i = 0; i < player.grants.size(); i++) {
			grants = grants && player.grants[i] == (i + 1) * window;
		}
		near = near && player.farthest <= window;
	}
	std::printf("%u machines, window %llu ns:\n", machine_num, static_cast<unsigned long long>(window));
	check("  allowed times are the ends of the windows", grants);
	check("  no machine is ahead by more than a window", near);
}

// At each boundary the work is done once, in order, while all machines wait there or have ended.
void test_boundary()
{
	struct Work {
		std::deque<Player> players;
		uint64_t last = 0;
		bool in_order = true;
		bool all_wait = true;
	} work;
	AthrillTimeConductor *conductor = module.create(3, 1000);
	std::vector<std::thread> threads;

	for (const uint64_t end : {2500U, 1000000U, 700300U}) {
		work.players.emplace_back();
		work.players.back().end = end;
	}
	module.set_boundary(conductor, [](void *context, AthrillSimTime boundary) {
		auto *me = static_cast<Work *>(context);

		me->in_order = me->in_order && boundary.ns == me->last + 1000U;
		me->last = boundary.ns;
		for (const auto &player : me->players) {
			me->all_wait = me->all_wait && (player.now.load() == boundary.ns || !player.running.load());
		}
	}, &work);
	for (uint32_t i = 0; i < 3U; i++) {
		threads.emplace_back([&, i] { play(conductor, work.players, i, 20 + i); });
	}
	for (auto &thread : threads) {
		thread.join();
	}
	module.destroy(conductor);
	check("the work at the boundaries is in order, each once", work.in_order && work.last == 999000U);
	check("all machines wait meanwhile", work.all_wait);
}

// One that ends early, inside a window, is not waited for.
void test_leave()
{
	std::deque<Player> players;

	play_all(1000, {2500, 1000000, 700}, players, 5);
	check("a machine that ended is not waited for", players[1].now == 1000000 && players[1].grants.size() == 1000);
}

// A machine that waits for one that never comes goes on after stop().
void test_stop()
{
	AthrillTimeConductor *conductor = module.create(2, 1000);
	std::atomic<bool> returned{false};
	uint64_t allowed = 0;
	std::thread waiting([&] {
		allowed = module.advance(conductor, 0, {1000}).ns;
		returned.store(true);
	});

	std::this_thread::sleep_for(std::chrono::milliseconds(50));
	const bool waited = !returned.load();
	module.stop(conductor);
	waiting.join();
	check("a machine waits for the slowest one", waited);
	check("stop() lets it go on", allowed > 1000);
	check("after stop() nobody waits", module.advance(conductor, 1, {5000}).ns > 5000);
	module.destroy(conductor);
}

// Asking inside a window gives the end of that window.
void test_inside()
{
	AthrillTimeConductor *conductor = module.create(1, 1000);

	check("asked at the start", module.advance(conductor, 0, {0}).ns == 1000);
	check("asked inside a window", module.advance(conductor, 0, {1999}).ns == 2000);
	check("asked at the end of a window", module.advance(conductor, 0, {2000}).ns == 3000);
	module.destroy(conductor);
}
}

int main()
{
	test_inside();
	for (const uint32_t machine_num : {1U, 2U, 3U, 8U}) {
		test_windows(machine_num, 1000000);
	}
	test_windows(4, 1000);
	test_boundary();
	test_leave();
	test_stop();
	std::printf("%d failures\n", failures);
	return failures == 0 ? 0 : 1;
}
