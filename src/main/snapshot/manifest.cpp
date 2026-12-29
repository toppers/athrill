// SPDX-License-Identifier: MIT
#include "store.h"

namespace snapshot {
const char *system_name()
{
#if defined(_WIN32)
	return "windows"
#elif defined(__APPLE__)
	return "macos"
#elif defined(__linux__)
	return "linux"
#else
	return "other"
#endif
#if defined(__aarch64__) || defined(_M_ARM64)
		"-arm64";
#elif defined(__x86_64__) || defined(_M_X64)
		"-x86_64";
#else
		"-other";
#endif
}

namespace {
Json write_matches(const Matches &matches)
{
	Json result(Json::object);
	for (const auto &[name, value] : matches) {
		result.members[name] = Json(value);
	}
	return result;
}

Matches read_matches(Json table)
{
	require(table.kind == Json::object, "expected must_match object");
	Matches result;
	for (const auto &[name, value] : table.members) {
		require(value.kind == Json::string && value.text.find('\0') == value.text.npos,
			"expected text for " + name);
		result[name] = value.text;
	}
	return result;
}
}

Json Store::write_parts(size_t index) const
{
	Json result(Json::array);
	for (const auto &part : parts) {
		if (part.machine != index) {
			continue;
		}
		Json item(Json::object);
		item.members["kind"] = Json(part.kind);
		item.members["name"] = Json(part.name);
		item.members["type"] = Json(part.type);
		item.members["version"] = Json(part.version);
		if (part.kind == "noise") {
			item.members["values"] = part.values;
		}
		else {
			item.members["file"] = Json(part.file);
			item.members["size"] = Json(part.size);
			item.members["sha256"] = Json(part.digest);
			if (!part.own_settings.empty()) {
				auto &own = item.members["own_settings"];
				own.kind = Json::array;
				for (const auto &setting : part.own_settings) {
					own.list.push_back(Json(setting));
				}
			}
		}
		result.list.push_back(std::move(item));
	}
	return result;
}

Json Store::manifest() const
{
	Json result(Json::object);
	result.members["format"] = Json(1);
	result.members["time_ns"] = Json(time);
	result.members["window_ns"] = Json(window);
	auto &machines = result.members["machines"];
	machines.kind = Json::array;
	for (size_t i = 0; i + 1 < must_match.size(); i++) {
		Json item(Json::object);
		item.members["must_match"] = write_matches(must_match[i]);
		item.members["parts"] = write_parts(i);
		machines.list.push_back(std::move(item));
	}
	result.members["must_match"] = write_matches(must_match.back());
	result.members["parts"] = write_parts(shared);
	result.members["outside"] = outside;
	return result;
}

void Store::read_parts(size_t index, Json array)
{
	std::set<std::pair<std::string, std::string>> keys;
	for (auto &item : array.items()) {
		Part part{};
		part.machine = index;
		try {
			part.kind = item.take("kind").str();
			part.name = item.take("name").str();
			require(!part.kind.empty() && keys.emplace(part.kind, part.name).second, "invalid or duplicate part");
			require(!item.members.count("base"), "base snapshots are not supported");
			part.type = item.take("type").str();
			auto version = item.take("version").u64();
			require(version <= UINT32_MAX, "version too large");
			part.version = static_cast<uint32_t>(version);
			if (part.kind == "noise") {
				part.values = item.take("values");
				require(part.values.kind == Json::object, "expected noise values");
			}
			else {
				part.file = item.take("file").str();
				part.size = item.take("size").u64();
				part.digest = item.take("sha256").str();
				if (item.members.count("own_settings")) {
					for (const auto &setting : item.take("own_settings").items()) {
						part.own_settings.insert(setting.str());
					}
				}
			}
			item.done();
			parts.push_back(std::move(part));
		}
		catch (const std::exception &e) {
			error(part, e.what());
		}
	}
}

void Store::read_manifest(Json value)
{
	require(value.take("format").u64() == 1, "wrong snapshot format");
	time = value.take("time_ns").u64();
	window = value.take("window_ns").u64();
	require(window != 0 && time % window == 0 && time <= UINT64_MAX - window, "invalid boundary");
	auto machines = value.take("machines").items();
	require(!machines.empty(), "wrong machine count");
	for (size_t i = 0; i < machines.size(); i++) {
		machine = i;
		must_match.push_back(read_matches(machines[i].take("must_match")));
		read_parts(i, machines[i].take("parts"));
		machines[i].done();
	}
	machine = shared;
	must_match.push_back(read_matches(value.take("must_match")));
	read_parts(shared, value.take("parts"));
	if (ok()) {
		verify_files();
	}
	value.take("outside");
	value.done();
}

bool Store::compare(const std::vector<Matches> &actual)
{
	for (size_t i = 0; i < must_match.size(); i++) {
		machine = i + 1 == must_match.size() ? shared : i;
		const auto &saved = must_match[i];
		const auto &now = actual[i];
		std::set<std::string> own;
		for (const auto &part : parts) {
			if (part.machine == machine) {
				for (const auto &setting : part.own_settings) {
					own.insert("setting " + setting);
				}
			}
		}
		for (const auto &[name, value] : saved) {
			if (own.count(name)) {
				continue;
			}
			auto found = now.find(name);
			if (found == now.end()) {
				refuse(name, "", "missing");
			}
			else if (found->second != value) {
				refuse(name, "", "needs " + value + ", this is " + found->second);
			}
		}
		for (const auto &entry : now) {
			if (!saved.count(entry.first) && !own.count(entry.first)) {
				refuse(entry.first, "", "additional");
			}
		}
	}
	return ok();
}
}
