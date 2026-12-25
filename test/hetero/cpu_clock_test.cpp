/*
 * Tests CpuClock against 128-bit arithmetic.
 *   cmake --build build-hetero --target athrill_cpu_clock_test && build-hetero/athrill_cpu_clock_test
 */
#include <cstdio>
#include <random>

#include "cpu_clock.h"

namespace {
__extension__ typedef unsigned __int128 Wide;
int failures = 0;

void check(const char *name, bool passed)
{
	std::printf("%s %s\n", passed ? "PASS" : "FAIL", name);
	failures += passed ? 0 : 1;
}

// Counts from 1 to 58 bits, more than 9 years at 1 GHz.
void test_exact(uint32_t mhz)
{
	const CpuClock cpu(mhz);
	std::mt19937_64 random(mhz);
	bool times = true, clocks = true, back = true;

	for (int i = 0; i < 200000; i++) {
		const uint64_t value = random() >> (6 + random() % 58);
		const AthrillSimTime time = cpu.time_of(value);

		times = times && time.ns == static_cast<uint64_t>(static_cast<Wide>(value) * 1000U / mhz);
		const uint64_t clock = cpu.first_clock_at({value});

		clocks = clocks && clock == static_cast<uint64_t>((static_cast<Wide>(value) * mhz + 999U) / 1000U);
		// A machine that stops at the clock for a time must have reached that time.
		back = back && cpu.time_of(clock).ns >= value;
	}
	std::printf("%u MHz:\n", mhz);
	check("  clocks to time", times);
	check("  time to clocks", clocks);
	check("  the clock for a time has reached it", back);
	check("  a whole microsecond is a whole clock", cpu.time_of(cpu.first_clock_at({123456000})).ns == 123456000);
}
}

int main()
{
	for (const uint32_t mhz : {1U, 7U, 100U, 216U, 480U, 999U, 1000U, 1500U, 3000U}) {
		test_exact(mhz);
	}
	std::printf("%d failures\n", failures);
	return failures == 0 ? 0 : 1;
}
