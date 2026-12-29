#ifndef ATHRILL_CONDUCTOR_H
#define ATHRILL_CONDUCTOR_H

#include "athrill_time_module.h"
#include <cstddef>

// athrill3's own time module (docs/multi-instance.md).
const AthrillTimeModule *athrill_conductor();

// Before run, with all machines at the restored boundary.
void resume_conductor(AthrillTimeConductor *conductor, AthrillSimTime boundary);
// Only inside the boundary callback, with the mutex held.
bool conductor_running(const AthrillTimeConductor *conductor, size_t machine);

// The original is stopped inside its boundary callback, with its mutex held.
AthrillTimeConductor *copy_conductor(const AthrillTimeConductor *original, AthrillSimTime boundary);

#endif
