#ifndef ATHRILL_CONSOLE_SERVER_H
#define ATHRILL_CONSOLE_SERVER_H

#ifndef _WIN32
#include <thread>
#include <atomic>
#include <vector>

#include "athrill_cpu_module.h"

struct MachineConsole {
	const AthrillConsoleOps *ops;
	void *instance;
};

class ConsoleServer final {
public:
	explicit ConsoleServer(std::vector<MachineConsole> endpoints);
	~ConsoleServer();
	bool start(unsigned port);

private:
	void run();
	const std::vector<MachineConsole> endpoints;
	int listener = -1;
	std::atomic<bool> stopping{false};
	std::thread worker;
};
#endif
#endif
