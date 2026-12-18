#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <termios.h>
#include <unistd.h>

namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

volatile sig_atomic_t interrupted = 0;

void on_signal(int number)
{
	interrupted = number;
}

bool retry_io()
{
	return errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK;
}

void usage(FILE *stream)
{
	std::fprintf(stream, "Usage: athrill-console [--host 127.0.0.1] --port <port> --machine-id <n>\n");
}

int argument_error(const char *message)
{
	std::fprintf(stderr, "athrill-console: %s\n", message);
	usage(stderr);
	return 2;
}

int io_error(const char *operation)
{
	std::fprintf(stderr, "athrill-console: %s: %s\n", operation, std::strerror(errno));
	return 1;
}

bool decimal(const std::string &value)
{
	return !value.empty() && value.find_first_not_of("0123456789") == std::string::npos;
}

std::string canonical_number(const std::string &value)
{
	const auto first = value.find_first_not_of('0');
	return first == std::string::npos ? "0" : value.substr(first);
}

class Terminal {
public:
	bool setup()
	{
		if (isatty(STDIN_FILENO)) {
			if (tcgetattr(STDIN_FILENO, &saved) < 0) {
				return false;
			}
			termios raw = saved;
			cfmakeraw(&raw);
			raw.c_cc[VMIN] = 1;
			raw.c_cc[VTIME] = 0;
			if (tcsetattr(STDIN_FILENO, TCSANOW, &raw) < 0) {
				return false;
			}
			restore_mode = true;
		}
		// The output may be a pipe or a terminal whose reader is slow.
		output_flags = fcntl(STDOUT_FILENO, F_GETFL);
		return output_flags >= 0 && fcntl(STDOUT_FILENO, F_SETFL, output_flags | O_NONBLOCK) == 0;
	}

	~Terminal()
	{
		if (output_flags >= 0) {
			(void)fcntl(STDOUT_FILENO, F_SETFL, output_flags);
		}
		if (restore_mode) {
			while (tcsetattr(STDIN_FILENO, TCSANOW, &saved) < 0 && errno == EINTR) {
			}
		}
	}

private:
	termios saved{};
	bool restore_mode = false;
	int output_flags = -1;
};

class Connection {
public:
	Connection(const addrinfo *addresses, const std::string &host, const std::string &port,
		const std::string &machine)
		: addresses(addresses), machine(machine), request("machine " + machine + "\n"),
		  waiting_message("waiting for " + host + ":" + port)
	{
		status(waiting_message);
	}

	~Connection()
	{
		close_socket();
	}

	bool attached() const { return state == State::attached; }
	bool can_read_keyboard() const { return !attached() || pending.empty(); }

	void keyboard_byte(char byte)
	{
		if (attached()) {
			pending += byte;
		}
	}

	void advance()
	{
		if (Clock::now() < deadline) {
			return;
		}
		if (state == State::waiting) {
			next_address = addresses;
			connect_next();
		}
		else if (state == State::connecting) {
			connect_next();
		}
		else if (!attached()) {
			retry();
		}
	}

	int timeout() const
	{
		// Bound the wait even if a signal arrives just before poll().
		if (attached()) {
			return 1000;
		}
		const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now());
		if (remaining <= 0ms) {
			return 0;
		}
		return remaining > 1s ? 1000 : static_cast<int>(remaining.count());
	}

	pollfd poll_event(bool output_empty) const
	{
		short events = 0;
		if (state == State::connecting || !pending.empty()) {
			events |= POLLOUT;
		}
		if (state == State::reply || (attached() && output_empty)) {
			events |= POLLIN;
		}
		return {events == 0 ? -1 : fd, events, 0};
	}

	bool handle(short events, std::string &output)
	{
		if (events == 0) {
			return true;
		}
		if (state == State::connecting) {
			int error = 0;
			socklen_t length = sizeof(error);
			if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length) < 0 || error != 0) {
				connect_next();
			}
			else {
				connected();
			}
			return true;
		}
		if (events & POLLNVAL) {
			retry();
			return true;
		}
		if ((events & POLLOUT) && !pending.empty()) {
			const ssize_t count = send(fd, pending.data(), pending.size(), 0);
			if (count > 0) {
				pending.erase(0, static_cast<size_t>(count));
				if (state == State::request && pending.empty()) {
					state = State::reply;
				}
			}
			else if (count == 0 || !retry_io()) {
				retry();
				return true;
			}
		}
		if (events & (POLLIN | POLLHUP | POLLERR)) {
			if (state == State::reply) {
				return receive_reply(events);
			}
			if (attached() && output.empty()) {
				char bytes[4096];
				const ssize_t count = recv(fd, bytes, sizeof(bytes), 0);
				if (count > 0) {
					output.assign(bytes, static_cast<size_t>(count));
					return true;
				}
				if (count < 0 && retry_io() && !(events & (POLLHUP | POLLERR))) {
					return true;
				}
				retry();
			}
			else if (events & (POLLHUP | POLLERR)) {
				retry();
			}
		}
		return true;
	}

private:
	enum class State { waiting, connecting, request, reply, attached };
	const addrinfo *addresses;
	const addrinfo *next_address = nullptr;
	const std::string machine;
	const std::string request;
	const std::string waiting_message;
	std::string last_status;
	std::string pending;
	std::string reply;
	State state = State::waiting;
	int fd = -1;
	bool was_attached = false;
	Clock::time_point deadline = Clock::now();

	void status(const std::string &message)
	{
		if (message != last_status) {
			std::fprintf(stderr, "athrill-console: %s\n", message.c_str());
			last_status = message;
		}
	}

	void close_socket()
	{
		if (fd >= 0) {
			close(fd);
			fd = -1;
		}
	}

	void retry(const std::string &message = "")
	{
		close_socket();
		pending.clear();
		reply.clear();
		state = State::waiting;
		deadline = Clock::now() + 1s;
		status(message.empty() ? (was_attached ? "disconnected, waiting" : waiting_message) : message);
	}

	void connected()
	{
		state = State::request;
		pending = request;
		deadline = Clock::now() + 5s;
	}

	void connect_next()
	{
		close_socket();
		while (next_address != nullptr && !interrupted) {
			const auto *address = next_address;
			next_address = address->ai_next;
			fd = socket(address->ai_family, address->ai_socktype, address->ai_protocol);
			if (fd >= 0 && fcntl(fd, F_SETFL, O_NONBLOCK) == 0) {
				if (connect(fd, address->ai_addr, address->ai_addrlen) == 0) {
					connected();
					return;
				}
				if (errno == EINPROGRESS || errno == EINTR) {
					state = State::connecting;
					deadline = Clock::now() + 5s;
					return;
				}
			}
			close_socket();
		}
		retry();
	}

	bool receive_reply(short events)
	{
		// Do not consume console bytes arriving in the same packet as the reply.
		char byte;
		const ssize_t count = recv(fd, &byte, 1, 0);
		if (count <= 0) {
			if (count == 0 || !retry_io() || (events & (POLLHUP | POLLERR))) {
				retry();
			}
			return true;
		}
		if (byte != '\n') {
			reply += byte;
			if (reply.size() <= 128) {
				return true;
			}
			status("invalid attach reply");
			return false;
		}
		if (reply == "ok") {
			state = State::attached;
			was_attached = true;
			status("attached to machine " + machine + " (Ctrl-] q to quit)");
			reply.clear();
			return true;
		}
		if (reply.compare(0, 7, "error: ") == 0) {
			status(reply);
			if (reply.find(" is busy") != std::string::npos ||
				reply.find(" has stopped") != std::string::npos || reply == "error: attach timeout") {
				// Copy the reply before retry() clears the handshake buffer.
				const std::string reason = reply;
				retry(reason);
				return true;
			}
		}
		else {
			status("invalid attach reply");
		}
		return false;
	}
};

int run(Connection &connection)
{
	std::string output;
	bool escape = false;
	bool input_eof = false;
	while (!interrupted) {
		if (input_eof && output.empty()) {
			return 0;
		}
		if (!input_eof) {
			connection.advance();
		}
		pollfd events[] = {
			{!input_eof && connection.can_read_keyboard() ? STDIN_FILENO : -1, POLLIN, 0},
			input_eof ? pollfd{-1, 0, 0} : connection.poll_event(output.empty()),
			{output.empty() ? -1 : STDOUT_FILENO, POLLOUT, 0}
		};
		if (poll(events, 3, input_eof ? 1000 : connection.timeout()) < 0) {
			if (errno == EINTR) {
				continue;
			}
			return io_error("poll");
		}
		if (interrupted) {
			break;
		}
		if (events[0].revents != 0) {
			char bytes[4096];
			const ssize_t count = read(STDIN_FILENO, bytes, sizeof(bytes));
			if (count == 0) {
				// Stdin is polled only after previously queued input has been sent.
				input_eof = true;
			}
			if (count < 0 && !retry_io()) {
				return io_error("stdin");
			}
			for (ssize_t i = 0; i < count; i++) {
				const char byte = bytes[i];
				if (escape) {
					escape = false;
					if (byte == 'q') {
						return 0;
					}
					connection.keyboard_byte(byte);
				}
				else if (byte == '\x1d') {
					escape = true;
				}
				else {
					connection.keyboard_byte(byte);
				}
			}
		}
		if (events[2].revents != 0) {
			const ssize_t count = write(STDOUT_FILENO, output.data(), output.size());
			if (count > 0) {
				output.erase(0, static_cast<size_t>(count));
			}
			else if (count == 0 || !retry_io()) {
				return io_error("stdout");
			}
		}
		if (!input_eof && !connection.handle(events[1].revents, output)) {
			return 1;
		}
	}
	return 128 + interrupted;
}
}

int main(int argc, char **argv)
{
	if (argc == 2 && std::strcmp(argv[1], "--help") == 0) {
		usage(stdout);
		std::fprintf(stdout, "Keys go to the machine as typed, including Ctrl-C, Ctrl-Z and arrow keys.\n");
		std::fprintf(stdout, "To quit, press Ctrl-] then q. Ctrl-] twice sends one Ctrl-] to the machine.\n");
		return 0;
	}
	std::string host = "127.0.0.1";
	std::string port;
	std::string machine;
	bool host_set = false;
	for (int i = 1; i < argc; i++) {
		const std::string option = argv[i];
		if (option != "--host" && option != "--port" && option != "--machine-id") {
			return argument_error("unknown option");
		}
		if (++i == argc) {
			return argument_error("missing option value");
		}
		const std::string value = argv[i];
		if (option == "--host" && !host_set) {
			if (value.empty() || value[0] == '-') {
				return argument_error("--host requires a hostname or address");
			}
			host = value;
			host_set = true;
		}
		else if (option == "--port" && port.empty()) {
			if (!decimal(value)) {
				return argument_error("--port must be in the range 1-65535");
			}
			port = canonical_number(value);
			if (port.size() > 5 || port == "0" || std::strtoul(port.c_str(), nullptr, 10) > 65535) {
				return argument_error("--port must be in the range 1-65535");
			}
		}
		else if (option == "--machine-id" && machine.empty()) {
			if (!decimal(value)) {
				return argument_error("--machine-id must be a nonnegative integer");
			}
			machine = canonical_number(value);
			// The attach line is limited to 32 bytes, including the newline.
			if (machine.size() > 23) {
				return argument_error("--machine-id is too long");
			}
		}
		else {
			return argument_error("duplicate option");
		}
	}
	if (port.empty() || machine.empty()) {
		return argument_error("--port and --machine-id are required");
	}

	struct sigaction action{};
	action.sa_handler = on_signal;
	sigemptyset(&action.sa_mask);
	for (int number : {SIGTERM, SIGHUP, SIGINT, SIGQUIT}) {
		if (sigaction(number, &action, nullptr) < 0) {
			return io_error("sigaction");
		}
	}
	action.sa_handler = SIG_IGN;
	if (sigaction(SIGPIPE, &action, nullptr) < 0) {
		return io_error("sigaction");
	}

	addrinfo hints{};
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	addrinfo *resolved = nullptr;
	const int result = getaddrinfo(host.c_str(), port.c_str(), &hints, &resolved);
	if (result != 0) {
		std::fprintf(stderr, "athrill-console: %s: %s\n", host.c_str(), gai_strerror(result));
		return 1;
	}
	std::unique_ptr<addrinfo, decltype(&freeaddrinfo)> addresses(resolved, freeaddrinfo);
	Terminal terminal;
	if (!terminal.setup()) {
		return io_error("terminal setup");
	}
	Connection connection(addresses.get(), host, port, machine);
	return run(connection);
}
