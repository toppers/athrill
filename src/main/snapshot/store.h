// SPDX-License-Identifier: MIT
#pragma once

#include "athrill_cpu_module.h"
#include "test/test_run.h"
#include "files.h"

#include <set>
#include <deque>

namespace snapshot {
constexpr size_t shared = SIZE_MAX;

struct Identity {
	std::string arch;
	std::string target;
	std::string core;
	std::map<std::string, std::string> inputs;
	std::map<std::string, std::string> settings;
};

struct Programs {
	std::vector<Identity> machines;
	std::string bus;
	std::string physics;
	std::string config;
	uint64_t cycle = 0;
};

struct Part {
	size_t machine;
	std::string kind;
	std::string name;
	std::string type;
	uint32_t version;
	std::string file;
	uint64_t size = 0;
	std::string digest;
	Json values{Json::object};
	bool used = false;
};

struct Disks {
	std::deque<std::string> paths;
	std::vector<AthrillStateDisk> entries;
	AthrillStateDisks view{};
};

class Store {
	fs::path root;
	Directory temporary;
	std::vector<Disks> disks;
	std::vector<Part> parts;
	std::map<std::pair<size_t, std::string>, std::string> disk_paths;
	Json outside{Json::array};
	size_t machine = shared;
	Part *current = nullptr;
	std::set<std::string> fields;
	std::ifstream input;
	std::ofstream output;
	bool failed = false;
	bool bad_part = false;
	AthrillStateIo io{};
	AthrillStateParts api{};

	void error(const Part &part, const std::string &reason);
	void read_parts(size_t index, Json array);
	Json write_parts(size_t index) const;
	void read_manifest(Json root);
	Json manifest() const;
	void verify_files();
	void unpack_disks();
	void save_disks();
	void begin(const char *kind, const char *name, const char *type, uint32_t version);
	void end();
	void memory(uint64_t start, uint8_t *data, uint64_t size);
	uint64_t value(const char *name, AthrillStateType type, void *field, uint64_t most);
	void bytes(const char *name, void *data, uint64_t size);
	void add_outside(const char *kind, const char *need);
	void disk(const char *setting, const char *path);

public:
	uint64_t time = 0;
	uint64_t window = 0;
	Programs programs;
	TestState test;

	Store();
	Store(const Store &) = delete;
	Store &operator=(const Store &) = delete;
	bool ok() const { return !failed; }
	void refuse(const std::string &kind, const std::string &name, const std::string &reason);
	void phase(AthrillStateMode mode);
	const AthrillStateParts *for_machine(size_t index);
	void complete();
	bool save(const std::string &dir, const std::function<void(AthrillStateMode)> &visit);
	bool open(const std::string &dir, const std::map<std::string, uint64_t> &seeds);
	const AthrillStateDisks *images(size_t index) const { return &disks[index].view; }
	bool compare(const Programs &actual);
};

Identity identity(const AthrillCpuModule &module, const AthrillCpuMachine *handle);
}
