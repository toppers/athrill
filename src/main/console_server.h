#ifndef ATHRILL_CONSOLE_SERVER_H
#define ATHRILL_CONSOLE_SERVER_H

#if defined(ATHRILL_ENABLE_MULTI_INSTANCE) && !defined(_WIN32)
#include <thread>
#include <atomic>
#include <vector>

class ConsoleEndpoint;

class ConsoleServer final {
public:
	explicit ConsoleServer(std::vector<ConsoleEndpoint *> endpoints);
	~ConsoleServer();
	bool start(unsigned port);

private:
	void run();
	const std::vector<ConsoleEndpoint *> endpoints;
	int listener = -1;
	std::atomic<bool> stopping{false};
	std::thread worker;
};
#endif
#endif
