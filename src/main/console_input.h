#ifndef ATHRILL_CONSOLE_INPUT_H
#define ATHRILL_CONSOLE_INPUT_H

#include <atomic>
#if defined(ATHRILL_ENABLE_MULTI_INSTANCE) && !defined(_WIN32)
#include <thread>
class ConsoleEndpoint;
#endif
#include "std_types.h"
#include "console_input_buffer.h"
#include "athrill_state.h"

class ConsoleInputQueue final {
public:
	void start_process();
	bool pending() const { return input_pending.load(std::memory_order_relaxed); }
	void drain(ConsoleInputBuffer *buffer, uint64 clock);
	void state(ConsoleInputBuffer &buffer, const AthrillStateIo *io);
#if defined(ATHRILL_ENABLE_MULTI_INSTANCE) && !defined(_WIN32)
	void start_group(ConsoleEndpoint *endpoint);
	void stop_group();
#endif
#ifdef ATHRILL_ENABLE_MULTI_INSTANCE
	uint32 available() const;
	uint32 enqueue(const uint8 *data, uint32 size);
	uint32 enqueue_for_test(const ConsoleInputBuffer &buffer, const uint8 *data, uint32 size);
#endif

private:
	static constexpr uint32 ring_capacity = 4096U;
	uint8 input_ring[ring_capacity];
	std::atomic<uint32> ring_read{0U};
	std::atomic<uint32> ring_write{0U};
	std::atomic<bool> input_pending{false};
	static void *process_reader(void *arg);
	void read_input(bool process);
#if defined(ATHRILL_ENABLE_MULTI_INSTANCE) && !defined(_WIN32)
	std::atomic<bool> stopping{false};
	std::thread group_reader;
	void read_group(ConsoleEndpoint *endpoint);
#endif
};

#endif /* ATHRILL_CONSOLE_INPUT_H */
