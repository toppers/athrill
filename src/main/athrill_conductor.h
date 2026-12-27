#ifndef ATHRILL_CONDUCTOR_H
#define ATHRILL_CONDUCTOR_H

#include "athrill_time_module.h"

// athrill3's own time module (docs/multi-instance.md).
const AthrillTimeModule *athrill_conductor();

// The original is stopped inside its boundary callback, with its mutex held.
AthrillTimeConductor *copy_conductor(const AthrillTimeConductor *original, AthrillSimTime boundary);

#endif
