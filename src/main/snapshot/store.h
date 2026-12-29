// SPDX-License-Identifier: MIT
#pragma once

#include "athrill_cpu_module.h"
#include "files.h"

#include <deque>
#include <functional>
#include <set>

namespace snapshot {
constexpr size_t shared = SIZE_MAX;

using Matches = std::map<std::string, std::string>;

struct Part {
	size_t machine;
	std::string kind;
	std::string name;
	std::string type;
	uint32_t version;
	std::string file;
	uint64_t size = 0;
	std::string digest;
	std::set<std::string> own_settings;	// what this part compares itself
	Json values{Json::object};
	bool used = false;

	bool is_test() const { return machine == shared && kind == "test" && name.empty(); }
};

class Store {
	fs::path root;
	std::deque<Part> parts;
	Json outside{Json::array};
	size_t machine = shared;
	Part *current = nullptr;
	std::set<std::string> fields;
	std::set<std::string> own_settings;	// of the current part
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
	std::vector<Matches> must_match;

	Store();
	Store(const Store &) = delete;
	Store &operator=(const Store &) = delete;
	bool ok() const { return !failed; }
	void refuse(const std::string &kind, const std::string &name, const std::string &reason);
	void phase(AthrillStateMode mode);
	const AthrillStateParts *for_machine(size_t index);
	bool has_test() const;
	void complete();
	bool save(const std::string &dir, const std::function<void(AthrillStateMode)> &visit);
	bool open(const std::string &dir, const std::map<std::string, uint64_t> &seeds);
	bool compare(const std::vector<Matches> &actual);
};

const char *system_name();
}
