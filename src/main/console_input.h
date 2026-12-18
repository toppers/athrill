#ifndef ATHRILL_CONSOLE_INPUT_H
#define ATHRILL_CONSOLE_INPUT_H

#include <atomic>
#include "std_types.h"
#include "console_input_buffer.h"

extern std::atomic<bool> console_input_pending;

void console_input_start(void);
void console_input_drain(ConsoleInputBuffer *buffer, uint64 clock);

#endif /* ATHRILL_CONSOLE_INPUT_H */
