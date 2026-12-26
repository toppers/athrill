/*
 * A device bus for tests (--device-bus): serial lines with a delay of 1 ms, for any name but "none", whatever the JSON
 * file says. It looks whether athrill3 calls it as inc/athrill_device_bus.h says, and ends the process if not. The bus
 * for use is in athrill-device.
 */
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "athrill_device_bus.h"

struct AthrillDeviceBusPort {
	AthrillDeviceBus *all;
	uint32_t machine;
	std::string bus;
	uint64_t address;
	uint64_t last_told = 0;
	uint64_t line_free = 0;
	uint64_t requests = 0;
	std::deque<AthrillDeviceBusEvent> told;		// since the last boundary
	std::deque<AthrillDeviceBusEvent> events;
};

struct AthrillDeviceBus {
	uint64_t window;
	uint64_t boundary = 0;
	bool ready = false;
	std::mutex mutex;		// without a common time only
	std::deque<AthrillDeviceBusPort> ports;
};

namespace {
constexpr uint64_t DELAY = 1000000;

void expect(bool right, const char *what)
{
	if (!right) {
		std::fprintf(stderr, "BUSCHECK: %s\n", what);
		std::_Exit(3);
	}
}

AthrillDeviceBus *create(const char *config_path, uint32_t, uint64_t window_ns)
{
	if (std::string(config_path) == "wrong.json") {
		std::fputs("BUSCHECK: refused as asked\n", stderr);
		return nullptr;
	}
	auto *all = new AthrillDeviceBus();
	all->window = window_ns;
	return all;
}

AthrillDeviceBusPort *open(AthrillDeviceBus *all, uint32_t machine, const char *bus, uint64_t address,
	AthrillDeviceBusKind)
{
	for (auto &port : all->ports) {
		if (port.machine == machine && port.address == address) {
			expect(port.bus == bus, "a second open with another name");
			return &port;
		}
	}
	expect(!all->ready, "a new port while the machines run");
	if (std::string(bus) == "none") {
		return nullptr;
	}
	all->ports.push_back({all, machine, bus, address, 0, 0, 0, {}, {}});
	return &all->ports.back();
}

uint64_t bits_per_second(const AthrillDeviceBusPort *)
{
	return 1000000000;
}

void deliver(AthrillDeviceBusPort &sender, AthrillDeviceBusEvent event)
{
	for (auto &port : sender.all->ports) {
		if (&port != &sender && port.bus == sender.bus) {
			port.events.push_back(event);
		}
	}
}

uint64_t submit(AthrillDeviceBusPort *port, AthrillSimTime now, AthrillSimTime from, uint64_t length_ns,
	const AthrillDeviceBusFrame *)
{
	expect(port->all->ready, "used before ready()");
	expect(now.ns >= port->last_told, "a time went back");
	expect(port->all->window == 0U || now.ns < port->all->boundary + port->all->window, "a machine went too far");
	port->last_told = now.ns;
	const uint64_t start = std::max(from.ns, port->line_free);
	port->line_free = start + length_ns;
	AthrillDeviceBusEvent event{};
	event.kind = ATHRILL_DEVICE_BUS_RECEIVED;
	event.start.ns = start;
	event.end.ns = start + length_ns;
	event.request = port->requests++;
	if (port->all->window == 0U) {
		std::lock_guard<std::mutex> lock(port->all->mutex);
		deliver(*port, event);
	}
	else {
		event.time.ns = event.end.ns + DELAY;
		port->told.push_back(event);
	}
	return event.request;
}

void cancel(AthrillDeviceBusPort *, AthrillSimTime, uint64_t) {}
void set_state(AthrillDeviceBusPort *, AthrillSimTime, uint32_t) {}
void reset(AthrillDeviceBusPort *, AthrillSimTime) {}
void close(AthrillDeviceBusPort *, AthrillSimTime) {}

AthrillSimTime next_event(const AthrillDeviceBusPort *port)
{
	std::unique_lock<std::mutex> lock(port->all->mutex, std::defer_lock);

	if (port->all->window == 0U) {
		lock.lock();
	}
	return {port->events.empty() ? UINT64_MAX : port->events.front().time.ns};
}

int take(AthrillDeviceBusPort *port, AthrillSimTime now, AthrillDeviceBusEvent *event)
{
	std::unique_lock<std::mutex> lock(port->all->mutex, std::defer_lock);

	if (port->all->window == 0U) {
		lock.lock();
	}
	if (port->events.empty() || port->events.front().time.ns > now.ns) {
		return 0;
	}
	*event = port->events.front();
	port->events.pop_front();
	return 1;
}

int ready(AthrillDeviceBus *all)
{
	expect(!all->ready, "ready() twice");
	all->ready = true;
	return 1;
}

// No lock here and above: ThreadSanitizer finds a machine that does not wait.
void work(AthrillDeviceBus *all, AthrillSimTime boundary)
{
	expect(all->ready, "work() before ready()");
	expect(all->window != 0U, "work() without a common time");
	expect(boundary.ns == all->boundary + all->window, "a boundary is missing or came twice");
	all->boundary = boundary.ns;
	for (auto &port : all->ports) {
		expect(port.last_told < boundary.ns, "a machine did not wait");
		for (; !port.told.empty() && port.told.front().start.ns < boundary.ns; port.told.pop_front()) {
			deliver(port, port.told.front());
		}
	}
}

void destroy(AthrillDeviceBus *all)
{
	std::fprintf(stderr, "BUSCHECK: %zu ports, worked up to %llu ns\n", all->ports.size(),
		static_cast<unsigned long long>(all->boundary));
	delete all;
}

const AthrillDeviceBusOps ops = {
	open, bits_per_second, submit, cancel, set_state, reset, close, next_event, take,
};
const AthrillDeviceBusModule module = {
	ATHRILL_DEVICE_BUS_MODULE_MAGIC, ATHRILL_DEVICE_BUS_MODULE_ABI, create, &ops, ready, work, destroy,
};
}

extern "C" const AthrillDeviceBusModule *athrill_device_bus_module(void)
{
	return &module;
}
