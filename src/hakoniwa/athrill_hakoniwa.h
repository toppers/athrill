#ifndef ATHRILL_HAKONIWA_H
#define ATHRILL_HAKONIWA_H

#include "std_types.h"

#ifdef __cplusplus
class CpuClock;
extern "C" {
#endif

int athrill_hakoniwa_initialize(const char *asset_name, const char *pdudef_path,
	uint64 delta_usec, uint64 max_delay_usec, uint64 real_sleep_msec,
	std_bool disable_conductor, int (*reset_callback)(void));
std_bool athrill_hakoniwa_is_enabled(void);
#ifdef __cplusplus
std_bool athrill_hakoniwa_stage(uint64 clock, const CpuClock &cpu_clock, uint64 *min_intr_interval);
#endif
void athrill_hakoniwa_finalize(void);

#ifdef __cplusplus
}
#endif

#endif
