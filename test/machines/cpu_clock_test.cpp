/*
 * Tests CpuClock against 128-bit arithmetic.
 * How to run it: CMakeLists.txt in this directory.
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

// Whole microseconds are the same as by way of the time, at the points where a report or a wait can change.
void test_whole_usec(uint32_t mhz)
{
	const CpuClock cpu(mhz);
	const uint64_t boundary = 1ULL << 32;
	const uint64_t years = 300ULL * 365U * 24U * 60U * 60U * 1000000U;
	const uint64_t last_usec = UINT64_MAX / 1000U;
	const uint64_t clocks[] = {
		0, 1, mhz - 1U, mhz, mhz + 1U,
		1000ULL * mhz - 1U, 1000ULL * mhz, 1000ULL * mhz + 1U,
		boundary - 1U, boundary, boundary + 1U,
		years * mhz - 1U, years * mhz, years * mhz + 1U,
		last_usec * mhz - 1U, last_usec * mhz
	};
	bool times = true;
	for (const uint64_t clock : clocks) {
		times = times && cpu.usec_of(clock) == clock / mhz
			&& cpu.usec_of(clock) == cpu.time_of(clock).ns / 1000U;
	}
	check("  whole usec of a clock", times);

	const uint64_t usecs[] = {
		0, 1, 999, 1000, 1001, boundary - 1U, boundary, boundary + 1U,
		years, last_usec - 1U, last_usec
	};
	bool counts = true;
	for (const uint64_t usec : usecs) {
		counts = counts && cpu.first_clock_at_usec(usec) == usec * mhz
			&& cpu.first_clock_at_usec(usec) == cpu.first_clock_at({usec * 1000U});
	}
	check("  first clock at a whole usec", counts);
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
	for (const uint32_t mhz : {1U, 7U, 54U, 100U, 216U, 333U, 480U, 999U, 1000U, 1500U, 3000U}) {
		test_exact(mhz);
		test_whole_usec(mhz);
	}
	std::printf("%d failures\n", failures);
	return failures == 0 ? 0 : 1;
}
