#include <algorithm>
#include <chrono>
#include <thread>

#include "console_input.h"
#include "console_input_buffer.h"
#include "osdep.h"
#include "osdep_thread.h"
#include "target_console_input.h"

static constexpr uint32 ring_capacity = 4096U;
static uint8 input_ring[ring_capacity];
static std::atomic<uint32> ring_read{0U};
static std::atomic<uint32> ring_write{0U};
std::atomic<bool> console_input_pending{false};

static_assert(std::atomic<uint32>::is_always_lock_free, "Console ring indices must be lock-free");
static_assert(std::atomic<bool>::is_always_lock_free, "Console pending flag must be lock-free");

static void *console_input_reader(void *arg)
{
	uint32 write = 0U;

	(void)arg;
	for (;;) {
		uint32 used = write - ring_read.load(std::memory_order_acquire);
		if (used == ring_capacity) {
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
			continue;
		}
		uint32 offset = write % ring_capacity;
		uint32 size = std::min<uint32>(ring_capacity - used, ring_capacity - offset);
		uint32 count = osdep_console_input_read(&input_ring[offset], size);
		if (count == 0U) {
			break;
		}
		write += count;
		ring_write.store(write, std::memory_order_release);
		console_input_pending.store(true, std::memory_order_release);
	}
	osdep_console_input_restore();
	return nullptr;
}

void console_input_start(void)
{
	osdep_thread_t thread;

	if (osdep_console_input_open() == FALSE) {
		return;
	}
	if (osdep_thread_create(&thread, console_input_reader, nullptr) != 0) {
		osdep_console_input_restore();
		return;
	}
	osdep_thread_detach(thread);
}

void console_input_drain(ConsoleInputBuffer *buffer, uint64 clock)
{
	/* Clear before taking the snapshot so a concurrent publish cannot lose its wakeup. */
	(void)console_input_pending.exchange(false, std::memory_order_acquire);
	uint32 read = ring_read.load(std::memory_order_relaxed);
	uint32 write = ring_write.load(std::memory_order_acquire);
	if (read == write) {
		return;
	}
	while (read != write) {
		console_input_stamp(buffer, clock, input_ring[read % ring_capacity]);
		read++;
	}
	ring_read.store(read, std::memory_order_release);
	target_console_input_arrived();
}
