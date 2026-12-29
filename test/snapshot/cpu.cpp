// SPDX-License-Identifier: MIT
#include "athrill_cpu_module.h"
#include "athrill_version.h"
#include "machine_cli.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

struct AthrillCpuMachine {
	uint32_t index;
	std::string program;
	std::string disk;
	std::fstream changes;
	uint8_t written[6]{};
	uint64_t now = 0;
	uint32_t count = 0;
	uint16_t small = 0x1234;
	int32_t sign = -2;
	int flag = 1;
	float single = 1.5f;
	double real = -2.0;
	uint8_t bytes[3] = {0, 1, 255};
	uint64_t seed = 7;
	double drift = 0.125;
	std::vector<uint8_t> memory;
	AthrillTimeGate gate = nullptr;
	void *context = nullptr;
	AthrillConsoleOutput output = nullptr;
	void *console = nullptr;
	std::atomic<bool> stopped{false};
	bool restoring = false;
	bool ready = false;
	bool checked = false;
};

namespace {
constexpr uint64_t ms = 1000000;

AthrillCpuMachine *create(int argc, const char *const argv[], uint32_t index, int *status)
{
	*status = 1;
	if (argc != 1 || std::getenv("NO_CREATE")) {
		std::fputs("created machine\n", stderr);
		return nullptr;
	}
	auto *m = new AthrillCpuMachine;
	m->index = index;
	m->program = argv[0];
	m->disk = std::getenv("IMAGE") ? std::getenv("IMAGE") : "disk";
	return m;
}

void snapshots(AthrillCpuMachine *m, const char *directory, int restoring)
{
	m->restoring = restoring;
	std::fprintf(stderr, "changes directory %s\n", directory);
	m->changes.open(std::string(directory) + "/image", std::ios::in | std::ios::out | std::ios::binary | std::ios::trunc);
}

int load(AthrillCpuMachine *m)
{
	if (!m->changes || m->restoring != (std::getenv("RESTORE") != nullptr) || std::getenv("NO_LOAD")) {
		return 1;
	}
	if (!m->restoring) {
		m->memory.resize(16385);
		m->memory[0] = 1;
		m->memory[4096] = 2;
		m->memory[12288] = 3;
		m->memory[16384] = 4;
	}
	return 0;
}

void identity(const AthrillCpuMachine *m, void *context,
	void (*item)(void *, const char *, const void *, size_t, int))
{
	item(context, "program", m->program.data(), m->program.size(), 1);
	const char *speed = std::getenv("SPEED") ? std::getenv("SPEED") : "1";
	if (*speed) {
		item(context, "setting speed", speed, std::strlen(speed), 0);
	}
	item(context, "setting label", "\xe6\xb0\xb4", 3, 0);
}

void state(AthrillCpuMachine *m, const AthrillStateParts *parts)
{
	if (!m->ready || (parts->mode == ATHRILL_STATE_LOAD && !m->checked)) {
		std::abort();
	}
	if (parts->mode == ATHRILL_STATE_ASK) {
		parts->outside(parts->context, "console", "terminal");
	}
	if (parts->mode == ATHRILL_STATE_ASK && m->index == 0 && std::getenv("REFUSE")) {
		parts->refuse(parts->context, "cpu", "fake", "busy cpu");
	}
	if (auto *io = parts->begin(parts->context, "cpu", "", "fake", 1)) {
		ATHRILL_STATE_U64(io, m, now);
		ATHRILL_STATE_U32(io, m, count, sizeof(m->written));
		ATHRILL_STATE_U16(io, m, small, UINT16_MAX);
		ATHRILL_STATE_S32(io, m, sign);
		ATHRILL_STATE_BOOL(io, m, flag);
		ATHRILL_STATE_F32(io, m, single);
		ATHRILL_STATE_F64(io, m, real);
		ATHRILL_STATE_BYTES(io, m, bytes);
		io->disk(io->context, "image", m->disk.c_str());
		ATHRILL_STATE_BYTES(io, m, written);
		if (io->mode == ATHRILL_STATE_LOAD) {
			m->changes.write(reinterpret_cast<const char *>(m->written), m->count);
			if (!m->changes) {
				io->refuse(io->context, "cannot load changes");
			}
		}
		if (std::getenv("OWN")) {
			io->own_setting(io->context, "speed");
		}
		parts->end(parts->context);
	}
	if (parts->mode == ATHRILL_STATE_LOAD) {
		m->memory.resize(16385, 0xff);
	}
	parts->memory(parts->context, 0x1000, m->memory.empty() ? nullptr : m->memory.data(), 16385);
	if (!std::getenv("QUIET")) {
		if (auto *io = parts->begin(parts->context, "noise", "gyro", "fake", 1)) {
			ATHRILL_STATE_U64(io, m, seed);
			ATHRILL_STATE_F64(io, m, drift);
			parts->end(parts->context);
		}
	}
	if (parts->mode == ATHRILL_STATE_CHECK) {
		if (m->now != 0 || m->count != 0 || !m->memory.empty()) {
			std::abort();
		}
		m->checked = true;
	}
	if (parts->mode == ATHRILL_STATE_LOADED) {
		m->restoring = false;
	}
}

int run(AthrillCpuMachine *m)
{
	if (m->restoring) {
		return 1;
	}
	for (; m->now < 6 * ms; m->now += ms) {
		if (m->index == 0) {
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		if (m->gate != nullptr && m->gate(m->context, {m->now}).ns != m->now + ms) {
			return 1;
		}
		if (m->stopped) {
			return 0;
		}
		m->count++;
		m->memory[0]++;
		// Read the previous byte from the open file, including in a copy of the process.
		if (m->count > 1) {
			m->changes.seekg(m->count - 2);
			if (m->changes.get() != m->written[m->count - 2]) {
				return 1;
			}
		}
		m->written[m->count - 1] = static_cast<uint8_t>(m->count + m->index);
		m->changes.seekp(m->count - 1);
		m->changes.put(static_cast<char>(m->written[m->count - 1]));
		m->changes.flush();
		if (!m->changes) {
			return 1;
		}
		if (m->output) {
			std::string line = m->now == 0 ? "ready\n" : m->now == ms ? "left" : "right\n";
			for (unsigned char c : line) {
				m->output(m->console, {m->now + 1}, c);
			}
		}
	}
	return 0;
}

const AthrillCpuModule module{
	ATHRILL_CPU_MODULE_MAGIC, ATHRILL_CPU_MODULE_ABI, ATHRILL_CORE_VERSION, "fake", "test", 32,
	create,
	[](const AthrillCpuMachine *) { return ATHRILL_CONSOLE_DEFAULT; },
	load, nullptr,
	[](AthrillCpuMachine *m, AthrillTimeGate gate, void *context) { m->gate = gate; m->context = context; },
	[](AthrillCpuMachine *, const AthrillDeviceBusOps *, AthrillDeviceBus *) {},
	[](AthrillCpuMachine *m) { m->ready = true; return 0; },
	run,
	[](AthrillCpuMachine *m) { m->stopped = true; },
	[](AthrillCpuMachine *m) { delete m; },
	[](AthrillCpuMachine *m, AthrillConsoleOutput output, void *context) { m->output = output; m->console = context; },
	nullptr, nullptr, [](const AthrillCpuMachine *) -> const char * { return nullptr; },
	snapshots, state, identity
};
}

extern "C" const AthrillCpuModule *athrill_cpu_module()
{
	if (std::getenv("NO_STATE")) {
		static AthrillCpuModule unsupported = module;
		unsupported.snapshots = nullptr;
		unsupported.state = nullptr;
		unsupported.identity = nullptr;
		return &unsupported;
	}
	return &module;
}

int main(int argc, const char *argv[])
{
	return argc > 1 && std::strcmp(argv[1], "--test") == 0
		? run_test_file(argc, argv) : run_machine_groups(argc, argv);
}
