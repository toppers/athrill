#ifndef ATHRILL_PROCESS_COPY_H
#define ATHRILL_PROCESS_COPY_H

#include <string>
#include <vector>

class ProcessCopy {
public:
	ProcessCopy();
	// The parent owns the communication files it opens after the initial list.
	void inherit(int fd) { inherited.push_back(fd); }
	// An empty reason means the process can be copied.
	std::string refusal(size_t threads) const;
	// In the child, before any other thread starts. A failure is fatal to this copy.
	std::string own_files() const;

private:
	std::vector<int> inherited;
	std::string error;
};

#endif
