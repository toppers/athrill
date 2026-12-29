// SPDX-License-Identifier: MIT
#include "store.h"
#include "athrill_version.h"

namespace snapshot {
namespace {
std::string system_name()
{
#if defined(_WIN32)
	std::string os = "windows";
#elif defined(__APPLE__)
	std::string os = "macos";
#elif defined(__linux__)
	std::string os = "linux";
#else
	std::string os = "unknown";
#endif
#if defined(__aarch64__) || defined(_M_ARM64)
	return os + "-arm64";
#elif defined(__x86_64__) || defined(_M_X64)
	return os + "-x86_64";
#elif defined(__i386__) || defined(_M_IX86)
	return os + "-x86";
#elif defined(__arm__)
	return os + "-arm";
#else
	return os + "-unknown";
#endif
}

std::string encode(const std::string &bytes)
{
	const char *digits = "0123456789abcdef";
	std::string result;
	for (unsigned char byte : bytes) {
		result += digits[byte >> 4];
		result += digits[byte & 15];
	}
	return result;
}

std::string decode(const std::string &text)
{
	require(text.size() % 2 == 0, "invalid test bytes");
	std::string result;
	for (size_t i = 0; i < text.size(); i += 2) {
		result += static_cast<char>(integer(std::string_view(text).substr(i, 2), 16));
	}
	return result;
}

Json write_test(const TestState &test)
{
	if (test.consoles.empty()) {
		return {};
	}
	Json result(Json::object);
	result.members["limit_ns"] = Json(test.limit);
	auto &machines = result.members["machines"];
	machines.kind = Json::array;
	for (const auto &console : test.consoles) {
		Json item(Json::object);
		item.members["output"] = Json(encode(console.output));
		item.members["line"] = Json(encode(console.line));
		item.members["recorded"] = Json(console.recorded);
		machines.list.push_back(std::move(item));
	}
	return result;
}

TestState read_test(Json value, size_t count)
{
	TestState result;
	if (value.kind == Json::null) {
		return result;
	}
	result.limit = value.take("limit_ns").u64();
	for (auto &item : value.take("machines").items()) {
		auto output = decode(item.take("output").str());
		auto line = decode(item.take("line").str());
		auto recorded = item.take("recorded").u64();
		require(recorded <= line.size() && line.find('\n') == line.npos && output.find('\r') == output.npos,
			"invalid test console");
		item.done();
		result.consoles.push_back({std::move(output), std::move(line), static_cast<size_t>(recorded)});
	}
	value.done();
	require(result.consoles.size() == count, "wrong number of test consoles");
	return result;
}

Json library(const std::string &digest)
{
	if (digest.empty()) {
		return {};
	}
	Json result(Json::object);
	result.members["sha256"] = Json(digest);
	return result;
}

std::string read_library(Json item)
{
	if (item.kind == Json::null) {
		return {};
	}
	auto digest = item.take("sha256").str();
	item.done();
	require(digest.size() == 64, "invalid library SHA-256");
	return digest;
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
			if (part.kind != "disk") {
				item.members["file"] = Json(part.file);
			}
			item.members["size"] = Json(part.size);
			item.members["sha256"] = Json(part.digest);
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
	auto &program = result.members["programs"];
	program.kind = Json::object;
	program.members["system"] = Json(system_name());
	program.members["core"] = Json(std::string(ATHRILL_CORE_VERSION));
	program.members["bus"] = library(programs.bus);
	program.members["physics"] = library(programs.physics);
	if (!programs.bus.empty()) {
		program.members["bus"].members["config"] = Json(programs.config);
	}
	if (!programs.physics.empty()) {
		program.members["physics"].members["cycle_ns"] = Json(programs.cycle);
	}
	auto &versions = program.members["machines"];
	versions.kind = Json::array;
	auto &machines = result.members["machines"];
	machines.kind = Json::array;
	for (const auto &id : programs.machines) {
		Json version(Json::object);
		version.members["arch"] = Json(id.arch);
		version.members["target"] = Json(id.target);
		version.members["core"] = Json(id.core);
		versions.list.push_back(std::move(version));
		Json item(Json::object);
		auto &inputs = item.members["inputs"];
		inputs.kind = Json::array;
		for (const auto &entry : id.inputs) {
			Json input(Json::object);
			input.members["what"] = Json(entry.first);
			input.members["sha256"] = Json(entry.second);
			inputs.list.push_back(std::move(input));
		}
		auto &settings = item.members["settings"];
		settings.kind = Json::object;
		for (const auto &entry : id.settings) {
			settings.members[entry.first] = Json(entry.second);
		}
		item.members["parts"] = write_parts(machines.list.size());
		machines.list.push_back(std::move(item));
	}
	result.members["parts"] = write_parts(shared);
	result.members["test"] = write_test(test);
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
				if (part.kind == "disk") {
					require(index != shared && !part.name.empty() && part.type == "image" && part.version == 1,
						"invalid disk part");
				}
				else {
					part.file = item.take("file").str();
				}
				part.size = item.take("size").u64();
				part.digest = item.take("sha256").str();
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
	auto program = value.take("programs");
	auto versions = program.take("machines").items();
	auto machines = value.take("machines").items();
	require(!machines.empty() && machines.size() == versions.size(), "wrong machine count");
	for (size_t i = 0; i < machines.size(); i++) {
		read_parts(i, machines[i].take("parts"));
	}
	read_parts(shared, value.take("parts"));
	verify_files();
	if (!ok()) {
		return;
	}
	require(program.take("system").str() == system_name(), "wrong system");
	auto core = program.take("core").str();
	require(core == ATHRILL_CORE_VERSION, "needs core " + core);
	auto bus = program.take("bus");
	auto physics = program.take("physics");
	if (bus.kind != Json::null) {
		programs.config = bus.take("config").str();
	}
	if (physics.kind != Json::null) {
		programs.cycle = physics.take("cycle_ns").u64();
	}
	programs.bus = read_library(std::move(bus));
	programs.physics = read_library(std::move(physics));
	program.done();
	for (size_t i = 0; i < machines.size(); i++) {
		auto &id = programs.machines.emplace_back();
		auto &version = versions[i];
		id.arch = version.take("arch").str();
		id.target = version.take("target").str();
		id.core = version.take("core").str();
		version.done();
		auto &machine = machines[i];
		for (auto &input : machine.take("inputs").items()) {
			auto name = input.take("what").str();
			require(id.inputs.emplace(name, input.take("sha256").str()).second, "duplicate input " + name);
			input.done();
		}
		auto settings = machine.take("settings");
		require(settings.kind == Json::object, "invalid settings");
		for (const auto &entry : settings.members) {
			id.settings[entry.first] = entry.second.str();
		}
		machine.done();
	}
	test = read_test(value.take("test"), machines.size());
	for (auto &item : value.take("outside").items()) {
		auto index = item.take("machine");
		require(index.kind == Json::null || index.u64() < machines.size(), "invalid outside machine");
		item.take("kind").str();
		item.take("need").str();
		item.done();
	}
	value.done();
}

Identity identity(const AthrillCpuModule &module, const AthrillCpuMachine *handle)
{
	Identity result;
	result.arch = module.arch;
	result.core = module.core_version;
	result.target = module.target_version;
	module.identity(handle, &result, [](void *context, const char *kind, const char *name,
		const void *value, size_t size) {
		auto &id = *static_cast<Identity *>(context);
		std::string key = kind;
		if (key == "setting") {
			require(id.settings.emplace(name, std::string(static_cast<const char *>(value), size)).second,
				"duplicate setting " + std::string(name));
			return;
		}
		if (key == "arch" || key == "core" || key == "target") {
			auto &field = key == "arch" ? id.arch : key == "core" ? id.core : id.target;
			field.assign(static_cast<const char *>(value), size);
		}
		else {
			if (*name != '\0') {
				key += " " + std::string(name);
			}
			require(id.inputs.emplace(key, hash(value, size)).second, "duplicate input " + key);
		}
	});
	return result;
}

bool Store::compare(const Programs &actual)
{
	machine = shared;
	auto compare = [&](const auto &a, const auto &b, const std::string &kind) {
		if (a != b) {
			refuse(kind, "", "different value");
		}
	};
	compare(programs.cycle, actual.cycle, "--physics-cycle-usec");
	compare(programs.bus, actual.bus, "bus");
	compare(programs.config, actual.config, "bus config");
	compare(programs.physics, actual.physics, "physics");
	compare(programs.machines.size(), actual.machines.size(), "machine count");
	for (size_t i = 0; i < std::min(programs.machines.size(), actual.machines.size()); i++) {
		machine = i;
		const auto &saved = programs.machines[i];
		const auto &now = actual.machines[i];
		auto version = [&](const std::string &a, const std::string &b, const char *kind) {
			if (a != b) {
				refuse(kind, "", "needs " + a + ", this is " + b);
			}
		};
		version(saved.arch, now.arch, "arch");
		version(saved.target, now.target, "target");
		version(saved.core, now.core, "core");
		auto entries = [&](const auto &a, const auto &b, const char *kind) {
			for (const auto &entry : a) {
				auto found = b.find(entry.first);
				if (found == b.end() || found->second != entry.second) {
					refuse(kind, entry.first, "different or missing");
				}
			}
			for (const auto &entry : b) {
				if (!a.count(entry.first)) {
					refuse(kind, entry.first, "additional");
				}
			}
		};
		entries(saved.inputs, now.inputs, "input");
		entries(saved.settings, now.settings, "setting");
	}
	return ok();
}
}
