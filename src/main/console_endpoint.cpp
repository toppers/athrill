#include "console_endpoint.h"

#if defined(ATHRILL_ENABLE_MULTI_INSTANCE) && !defined(_WIN32)
#include <algorithm>
#include <cstring>

ConsoleEndpoint::ConsoleEndpoint(ConsoleInputQueue &input, bool tcp, FILE *diagnostics)
	: input(input), tcp(tcp), diagnostics(diagnostics)
{
}

ConsoleEndpoint::AttachResult ConsoleEndpoint::attach()
{
	std::lock_guard<std::mutex> lock(mutex);
	if (ended) {
		return AttachResult::stopped;
	}
	if (attached) {
		return AttachResult::busy;
	}
	attached = true;
	return AttachResult::ok;
}

void ConsoleEndpoint::detach()
{
	unsigned long long count;
	{
		std::lock_guard<std::mutex> lock(mutex);
		attached = false;
		head = 0;
		used = 0;
		count = dropped;
		dropped = 0;
	}
	if (count != 0) {
		std::fprintf(diagnostics, "Console: dropped %llu output bytes\n", count);
		std::fflush(diagnostics);
	}
}

void ConsoleEndpoint::stop()
{
	std::lock_guard<std::mutex> lock(mutex);
	ended = true;
}

bool ConsoleEndpoint::stopped()
{
	std::lock_guard<std::mutex> lock(mutex);
	return ended;
}

void ConsoleEndpoint::write(unsigned char data, FILE *stream)
{
	std::lock_guard<std::mutex> lock(mutex);
	if (!attached && !tcp) {
		std::fputc(data, stream);
		std::fflush(stream);
		return;
	}
	if (used == capacity) {
		if (attached) {
			dropped++;
			return;
		}
		head = (head + 1) % capacity;
		used--;
	}
	output[(head + used) % capacity] = data;
	used++;
}

bool ConsoleEndpoint::has_output()
{
	std::lock_guard<std::mutex> lock(mutex);
	return used != 0;
}

size_t ConsoleEndpoint::copy_output(unsigned char *data, size_t size)
{
	std::lock_guard<std::mutex> lock(mutex);
	size = std::min(size, used);
	const size_t first = std::min(size, capacity - head);
	std::memcpy(data, output.data() + head, first);
	std::memcpy(data + first, output.data(), size - first);
	return size;
}

void ConsoleEndpoint::consume_output(size_t size)
{
	std::lock_guard<std::mutex> lock(mutex);
	head = (head + size) % capacity;
	used -= size;
}

uint32 ConsoleEndpoint::input_capacity()
{
	std::lock_guard<std::mutex> lock(mutex);
	return input.available();
}

void ConsoleEndpoint::client_input(const uint8 *data, uint32 size)
{
	std::lock_guard<std::mutex> lock(mutex);
	if (attached && !ended) {
		input.enqueue(data, size);
	}
}

uint32 ConsoleEndpoint::keyboard_capacity()
{
	std::lock_guard<std::mutex> lock(mutex);
	return attached ? 4096U : input.available();
}

uint32 ConsoleEndpoint::keyboard_input(const uint8 *data, uint32 size)
{
	std::lock_guard<std::mutex> lock(mutex);
	if (attached || ended) {
		return size;
	}
	return input.enqueue(data, size);
}
#endif
