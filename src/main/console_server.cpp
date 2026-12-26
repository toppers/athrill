#include "console_server.h"

#ifndef _WIN32
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <system_error>
#include <utility>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {
using Clock = std::chrono::steady_clock;

bool nonblocking(int fd)
{
	return fcntl(fd, F_SETFL, O_NONBLOCK) == 0;
}

struct Connection {
	explicit Connection(int socket) : fd(socket) {}
	int fd;
	Clock::time_point deadline = Clock::now() + std::chrono::seconds(5);
	std::string line;
	std::string reply;
	size_t reply_sent = 0;
	const MachineConsole *endpoint = nullptr;
	bool closing = false;
	bool rejected = false;
	size_t discard_remaining = 64 * 1024;

	bool draining() const
	{
		return rejected && reply_sent == reply.size();
	}
};

void reject(Connection &client, const std::string &reason)
{
	client.reply = "error: " + reason + "\n";
	client.rejected = true;
	client.deadline = Clock::now() + std::chrono::seconds(5);
}

void attach(Connection &client, const std::vector<MachineConsole> &endpoints)
{
	const std::string prefix = "machine ";
	if (client.line.compare(0, prefix.size(), prefix) != 0 || client.line.size() == prefix.size()) {
		reject(client, "expected machine <index>");
		return;
	}
	size_t index = 0;
	for (size_t i = prefix.size(); i < client.line.size(); i++) {
		const char c = client.line[i];
		if (c < '0' || c > '9') {
			reject(client, "expected machine <index>");
			return;
		}
		// Saturate at endpoints.size() to avoid overflowing for long indices.
		if (index < endpoints.size()) {
			const size_t digit = static_cast<size_t>(c - '0');
			if (digit >= endpoints.size() || index > (endpoints.size() - 1 - digit) / 10) {
				index = endpoints.size();
			}
			else {
				index = index * 10 + digit;
			}
		}
	}
	const std::string name = "machine " + client.line.substr(prefix.size());
	if (index >= endpoints.size()) {
		reject(client, "no such " + name);
		return;
	}
	const auto *endpoint = &endpoints[index];
	switch (endpoint->ops->attach(endpoint->instance)) {
	case ATHRILL_CONSOLE_BUSY:
		reject(client, name + " is busy");
		break;
	case ATHRILL_CONSOLE_STOPPED:
		reject(client, name + " has stopped");
		break;
	case ATHRILL_CONSOLE_OK:
		client.endpoint = endpoint;
		client.reply = "ok\n";
		break;
	}
}

bool retry_io()
{
	return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
}

bool discard_input(Connection &client)
{
	char data[4096];
	const ssize_t count = recv(client.fd, data, std::min(sizeof(data), client.discard_remaining), 0);
	if (count <= 0) {
		return count < 0 && retry_io();
	}
	client.discard_remaining -= static_cast<size_t>(count);
	return client.discard_remaining != 0;
}

bool receive(Connection &client, const std::vector<MachineConsole> &endpoints)
{
	if (client.endpoint == nullptr) {
		// Read only the handshake; pipelined console input remains in the socket.
		while (client.line.size() < 32) {
			char c;
			const ssize_t count = recv(client.fd, &c, 1, 0);
			if (count <= 0) {
				return count < 0 && retry_io();
			}
			if (c == '\n') {
				attach(client, endpoints);
				return true;
			}
			client.line += c;
			if (client.line.size() == 32) {
				reject(client, "attach line too long");
				return true;
			}
		}
	}
	else {
		uint8_t data[4096];
		const auto &endpoint = *client.endpoint;
		const uint32_t size = std::min<uint32_t>(sizeof(data), endpoint.ops->input_capacity(endpoint.instance));
		if (size != 0) {
			const ssize_t count = recv(client.fd, data, size, 0);
			if (count <= 0) {
				return count < 0 && retry_io();
			}
			endpoint.ops->client_input(endpoint.instance, data, static_cast<uint32_t>(count));
		}
	}
	return true;
}

bool transmit(Connection &client)
{
	if (client.reply_sent < client.reply.size()) {
		const ssize_t count = send(client.fd, client.reply.data() + client.reply_sent,
			client.reply.size() - client.reply_sent, 0);
		if (count <= 0) {
			return count < 0 && retry_io();
		}
		client.reply_sent += static_cast<size_t>(count);
		if (client.draining()) {
			// Send EOF, then drain unread request bytes to avoid a TCP reset.
			if (shutdown(client.fd, SHUT_WR) < 0) {
				return false;
			}
			client.deadline = Clock::now() + std::chrono::seconds(1);
		}
		return true;
	}
	if (client.endpoint != nullptr) {
		uint8_t data[4096];
		const size_t size = client.endpoint->ops->copy_output(client.endpoint->instance, data, sizeof(data));
		if (size != 0) {
			const ssize_t count = send(client.fd, data, size, 0);
			if (count <= 0) {
				return count < 0 && retry_io();
			}
			client.endpoint->ops->consume_output(client.endpoint->instance, static_cast<size_t>(count));
		}
	}
	return true;
}

void close_client(Connection &client)
{
	if (client.endpoint != nullptr) {
		client.endpoint->ops->detach(client.endpoint->instance);
	}
	close(client.fd);
}
}

ConsoleServer::ConsoleServer(std::vector<MachineConsole> endpoints)
	: endpoints(std::move(endpoints))
{
}

ConsoleServer::~ConsoleServer()
{
	stopping.store(true, std::memory_order_relaxed);
	if (worker.joinable()) {
		worker.join();
	}
	if (listener >= 0) {
		close(listener);
	}
}

bool ConsoleServer::start(unsigned port)
{
	listener = socket(AF_INET, SOCK_STREAM, 0);
	int reuse = 1;
	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	address.sin_port = htons(static_cast<uint16_t>(port));
	if (listener < 0 || !nonblocking(listener)
		|| setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) < 0
		|| bind(listener, reinterpret_cast<sockaddr *>(&address), sizeof(address)) < 0
		|| listen(listener, SOMAXCONN) < 0) {
		std::fprintf(stderr, "ERROR: console port %u: %s\n", port, std::strerror(errno));
		return false;
	}
	try {
		worker = std::thread(&ConsoleServer::run, this);
	}
	catch (const std::system_error &error) {
		std::fprintf(stderr, "ERROR: console port %u: %s\n", port, error.what());
		return false;
	}
	return true;
}

void ConsoleServer::run()
{
	std::vector<Connection> clients;
	std::vector<pollfd> events;
	while (!stopping.load(std::memory_order_relaxed)) {
		events.clear();
		events.push_back({listener, POLLIN, 0});
		for (auto &client : clients) {
			if (client.closing) {
				// POLLHUP stays ready even without POLLIN. Wait for input space
				// on the next poll iteration instead of spinning on a full queue.
				const auto &endpoint = *client.endpoint;
				const int fd = endpoint.ops->input_capacity(endpoint.instance) != 0 ? client.fd : -1;
				events.push_back({fd, POLLIN, 0});
				continue;
			}
			short flags = 0;
			const auto *endpoint = client.endpoint;
			if (client.draining() || (!client.rejected
				&& (endpoint == nullptr || endpoint->ops->input_capacity(endpoint->instance) != 0))) {
				flags |= POLLIN;
			}
			if (client.reply_sent < client.reply.size()
				|| (endpoint != nullptr && endpoint->ops->has_output(endpoint->instance))) {
				flags |= POLLOUT;
			}
			events.push_back({client.fd, flags, 0});
		}
		if (poll(events.data(), static_cast<nfds_t>(events.size()), 10) < 0) {
			if (errno == EINTR) {
				continue;
			}
			break;
		}
		if (events[0].revents & (POLLERR | POLLHUP | POLLNVAL)) {
			break;
		}
		// Visit existing connections before accepting another one.
		for (size_t i = clients.size(); i > 0; i--) {
			auto &client = clients[i - 1];
			const short ready = events[i].revents;
			if (client.endpoint != nullptr && (ready & POLLHUP)) {
				// Data can arrive with the hangup; keep the endpoint attached until EOF.
				client.closing = true;
			}
			bool keep = !(ready & (POLLERR | POLLNVAL)) && (client.closing || client.draining() || !(ready & POLLHUP));
			if (client.endpoint != nullptr && client.endpoint->ops->stopped(client.endpoint->instance)) {
				keep = false;
			}
			if (client.endpoint == nullptr && Clock::now() >= client.deadline) {
				if (client.rejected) {
					keep = false;
				}
				else {
					reject(client, "attach timeout");
				}
			}
			if (keep && client.draining() && (ready & (POLLIN | POLLHUP))) {
				keep = discard_input(client);
			}
			else if (keep && !client.rejected && (client.closing || (ready & POLLIN))) {
				keep = receive(client, endpoints);
			}
			if (keep && !client.closing && (ready & POLLOUT)) {
				keep = transmit(client);
			}
			if (!keep) {
				close_client(client);
				clients.erase(clients.begin() + static_cast<std::ptrdiff_t>(i - 1));
			}
		}
		if (events[0].revents & POLLIN) {
			const int fd = accept(listener, nullptr, nullptr);
			if (fd >= 0) {
				if (nonblocking(fd)) {
					int enabled = 1;
					(void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &enabled, sizeof(enabled));
					clients.emplace_back(fd);
				}
				else {
					close(fd);
				}
			}
		}
	}
	for (auto &client : clients) {
		close_client(client);
	}
}
#endif
