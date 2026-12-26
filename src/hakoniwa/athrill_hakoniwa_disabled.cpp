#include <iostream>
#include "hakoniwa/athrill_hakoniwa.h"

extern "C" int athrill_hakoniwa_initialize(const char *, const char *, uint64, uint64, uint64, std_bool, int (*)(void))
{
	std::cerr << "athrill3 was built without Hakoniwa support (ATHRILL_ENABLE_HAKONIWA=OFF)\n";
	return 1;
}

// Let the CPU run freely when there is no world time to wait for.
extern "C" std_bool athrill_hakoniwa_stage(uint64, const CpuClock &, uint64 *) { return TRUE; }
extern "C" void athrill_hakoniwa_finalize(void) {}

extern "C" std_bool athrill_hakoniwa_is_enabled(void)
{
	return FALSE;
}
