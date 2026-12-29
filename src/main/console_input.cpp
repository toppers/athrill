#include <algorithm>
#include <chrono>
#include <system_error>
#include <thread>

#include "console_input.h"
#include "console_endpoint.h"
#include "osdep.h"
#include "osdep_thread.h"
#include "target_console_input.h"

static_assert(std::atomic<uint32>::is_always_lock_free, "Console ring indices must be lock-free");
static_assert(std::atomic<bool>::is_always_lock_free, "Console pending flag must be lock-free");

void ConsoleInputQueue::read_input(bool process)
{
	uint32 write = ring_write.load(std::memory_order_relaxed);

	for (;;) {
#if defined(ATHRILL_ENABLE_MULTI_INSTANCE) && !defined(_WIN32)
		if (!process && stopping.load(std::memory_order_relaxed)) {
			break;
		}
#endif
		uint32 used = write - ring_read.load(std::memory_order_acquire);
		if (used == ring_capacity) {
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
			continue;
		}
		uint32 offset = write % ring_capacity;
		uint32 size = std::min<uint32>(ring_capacity - used, ring_capacity - offset);
		uint32 count;
#if defined(ATHRILL_ENABLE_MULTI_INSTANCE) && !defined(_WIN32)
		if (!process) {
			int result = osdep_console_input_read_group(&input_ring[offset], size);
			if (result < 0) {
				continue;
			}
			count = static_cast<uint32>(result);
		}
		else
#else
		(void)process;
#endif
		{
			count = osdep_console_input_read(&input_ring[offset], size);
		}
		if (count == 0U) {
			break;
		}
		write += count;
		ring_write.store(write, std::memory_order_release);
		input_pending.store(true, std::memory_order_release);
	}
	osdep_console_input_restore();
}

void *ConsoleInputQueue::process_reader(void *arg)
{
	static_cast<ConsoleInputQueue *>(arg)->read_input(true);
	return nullptr;
}

void ConsoleInputQueue::start_process()
{
	osdep_thread_t thread;

	if (osdep_console_input_open() == FALSE) {
		return;
	}
	if (osdep_thread_create(&thread, process_reader, this) != 0) {
		osdep_console_input_restore();
		return;
	}
	osdep_thread_detach(thread);
}

#ifdef ATHRILL_ENABLE_MULTI_INSTANCE
uint32 ConsoleInputQueue::available() const
{
	return ring_capacity - (ring_write.load(std::memory_order_relaxed) - ring_read.load(std::memory_order_acquire));
}

uint32 ConsoleInputQueue::enqueue(const uint8 *data, uint32 size)
{
	// The endpoint serializes the socket and keyboard producers.
	uint32 write = ring_write.load(std::memory_order_relaxed);
	size = std::min(size, available());
	if (size == 0U) {
		return 0U;
	}
	for (uint32 i = 0; i < size; i++) {
		input_ring[(write + i) % ring_capacity] = data[i];
	}
	ring_write.store(write + size, std::memory_order_release);
	input_pending.store(true, std::memory_order_release);
	return size;
}

uint32 ConsoleInputQueue::enqueue_for_test(const ConsoleInputBuffer &buffer, const uint8 *data, uint32 size)
{
	// The next drain stamps the entire ring into the buffer.
	const uint32 queued = ring_capacity - available();
	const uint32 space = CONSOLE_INPUT_CAPACITY - buffer.count;
	return enqueue(data, std::min(size, space > queued ? space - queued : 0U));
}
#endif

#if defined(ATHRILL_ENABLE_MULTI_INSTANCE) && !defined(_WIN32)
void ConsoleInputQueue::read_group(ConsoleEndpoint *endpoint)
{
	if (endpoint == nullptr) {
		read_input(false);
		return;
	}
	uint8 data[ring_capacity];
	while (!stopping.load(std::memory_order_relaxed)) {
		const uint32 size = std::min<uint32>(sizeof(data), endpoint->keyboard_capacity());
		if (size == 0U) {
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
			continue;
		}
		const int count = osdep_console_input_read_group(data, size);
		if (count == 0) {
			break;
		}
		if (count > 0) {
			const uint32 received = static_cast<uint32>(count);
			uint32 offset = 0U;
			// Detach may have changed the available space since the read began.
			while (offset < received && !stopping.load(std::memory_order_relaxed)) {
				offset += endpoint->keyboard_input(data + offset, received - offset);
				if (offset < received) {
					std::this_thread::sleep_for(std::chrono::milliseconds(1));
				}
			}
		}
	}
	osdep_console_input_restore();
}

void ConsoleInputQueue::start_group(ConsoleEndpoint *endpoint)
{
	if (osdep_console_input_open_group() == FALSE) {
		return;
	}
	stopping.store(false, std::memory_order_relaxed);
	try {
		group_reader = std::thread(&ConsoleInputQueue::read_group, this, endpoint);
	}
	catch (const std::system_error &) {
		osdep_console_input_restore();
	}
}

void ConsoleInputQueue::stop_group()
{
	if (group_reader.joinable()) {
		stopping.store(true, std::memory_order_relaxed);
		group_reader.join();
	}
}
#endif

void ConsoleInputQueue::drain(ConsoleInputBuffer *buffer, uint64 clock)
{
	/* Clear before taking the snapshot so a concurrent publish cannot lose its wakeup. */
	(void)input_pending.exchange(false, std::memory_order_acquire);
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

void ConsoleInputQueue::state(ConsoleInputBuffer &buffer, const AthrillStateIo *io)
{
	const bool load = io->mode == ATHRILL_STATE_LOAD;
	const uint32 count = ATHRILL_STATE_U32(io, &buffer, count, CONSOLE_INPUT_CAPACITY);
	if (load) {
		buffer.head = 0U;
	}
	for (uint32 i = 0; i < count; i++) {
		const uint32 index = (buffer.head + i) % CONSOLE_INPUT_CAPACITY;
		ATHRILL_STATE_U8(io, &buffer, bytes[index], UINT8_MAX);
		ATHRILL_STATE_U64(io, &buffer, clocks[index]);
	}

	const uint32 read = ring_read.load(std::memory_order_relaxed);
	uint32 queued = ring_write.load(std::memory_order_acquire) - read;
	queued = io->value(io->context, "queued", ATHRILL_STATE_TYPE_U32, &queued, ring_capacity);
	for (uint32 i = 0; i < queued; i++) {
		const uint32 index = load ? i : (read + i) % ring_capacity;
		io->value(io->context, "byte", ATHRILL_STATE_TYPE_U8, &input_ring[index], UINT8_MAX);
	}
	if (load) {
		ring_read.store(0U, std::memory_order_relaxed);
		ring_write.store(queued, std::memory_order_release);
		input_pending.store(queued != 0U, std::memory_order_release);
	}
}
