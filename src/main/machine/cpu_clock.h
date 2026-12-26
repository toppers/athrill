#ifndef ATHRILL_CPU_CLOCK_H
#define ATHRILL_CPU_CLOCK_H

#include <cstdint>

#include "athrill_sim_time.h"

/*
 * The clock of one CPU: the only place that knows its frequency, and turns its count of clocks into the time that all
 * machines share, and back. A time is always made from the whole count, never added up, so nothing is lost by rounding.
 * Whole microseconds and the rest are converted apart: a product of the whole count would overflow after months.
 */
class CpuClock final {
public:
	explicit CpuClock(uint32_t frequency_mhz) : mhz(frequency_mhz) {}

	// When the clock begins, rounded down to a nanosecond.
	AthrillSimTime time_of(uint64_t clock) const
	{
		return {(clock / mhz) * 1000U + (clock % mhz) * 1000U / mhz};
	}
	// The first clock that does not begin before the time.
	uint64_t first_clock_at(AthrillSimTime time) const
	{
		return (time.ns / 1000U) * mhz + ((time.ns % 1000U) * mhz + 999U) / 1000U;
	}
	// The same in whole microseconds, for what counts in them: Hakoniwa, the pace of real time, reports.
	uint64_t usec_of(uint64_t clock) const
	{
		return clock / mhz;
	}
	uint64_t first_clock_at_usec(uint64_t usec) const
	{
		return usec * mhz;
	}

private:
	uint64_t mhz;
};

#endif
