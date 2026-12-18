#ifndef ATHRILL_CONSOLE_ENDPOINT_H
#define ATHRILL_CONSOLE_ENDPOINT_H

#if defined(ATHRILL_ENABLE_MULTI_INSTANCE) && !defined(_WIN32)
#include <array>
#include <cstddef>
#include <cstdio>
#include <mutex>

#include "console_input.h"

class ConsoleEndpoint final {
public:
	enum class AttachResult { ok, busy, stopped };

	ConsoleEndpoint(ConsoleInputQueue &input, bool tcp, FILE *diagnostics);
	AttachResult attach();
	void detach();
	void stop();
	bool stopped();
	void write(unsigned char data, FILE *stream);
	bool has_output();
	size_t copy_output(unsigned char *data, size_t size);
	void consume_output(size_t size);
	uint32 input_capacity();
	void client_input(const uint8 *data, uint32 size);
	uint32 keyboard_capacity();
	uint32 keyboard_input(const uint8 *data, uint32 size);

private:
	ConsoleInputQueue &input;
	const bool tcp;
	FILE *const diagnostics;
	std::mutex mutex;
	static constexpr size_t capacity = 64 * 1024;
	std::array<unsigned char, capacity> output{};
	size_t head = 0;
	size_t used = 0;
	unsigned long long dropped = 0;
	bool attached = false;
	bool ended = false;
};
#endif
#endif
