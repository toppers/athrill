// SPDX-License-Identifier: MIT
#include "store.h"

#include <cmath>
#include <cstdio>
#include <iomanip>
#include <locale>
#include <sstream>

namespace snapshot {
namespace {
Json number(uint64_t value)
{
	return value > (1ULL << 53) ? Json(hex(value)) : Json(value);
}

template<class T>
Json real(uint64_t bits)
{
	T value;
	std::memcpy(&value, &bits, sizeof(value));
	if (!std::isfinite(value)) {
		return Json(hex(bits));
	}
	std::ostringstream out;
	out.imbue(std::locale::classic());
	out << std::setprecision(std::numeric_limits<T>::max_digits10) << value;
	return Json(Json::number, out.str());
}

template<class T>
uint64_t real_bits(const Json &value)
{
	if (value.kind == Json::string) {
		auto bits = integer(value.text, 16);
		require(sizeof(T) == 8 || bits <= UINT32_MAX, "float bits too large");
		T n{};
		std::memcpy(&n, &bits, sizeof(n));
		require(!std::isfinite(n), "expected nonfinite float");
		return bits;
	}
	std::istringstream in(value.text);
	in.imbue(std::locale::classic());
	T n{};
	require(value.kind == Json::number && bool(in >> n) && in.eof() && std::isfinite(n), "invalid float");
	uint64_t bits = 0;
	std::memcpy(&bits, &n, sizeof(n));
	return bits;
}

Json noise_value(AthrillStateType type, uint64_t bits)
{
	switch (type) {
	case ATHRILL_STATE_TYPE_F32: return real<float>(bits);
	case ATHRILL_STATE_TYPE_F64: return real<double>(bits);
	case ATHRILL_STATE_TYPE_S32: return Json(Json::number, std::to_string(static_cast<int32_t>(bits)));
	case ATHRILL_STATE_TYPE_S64:
		if (static_cast<int64_t>(bits) < 0) {
			return bits < UINT64_MAX - (1ULL << 53) + 1 ? Json(hex(bits))
				: Json(Json::number, std::to_string(static_cast<int64_t>(bits)));
		}
		break;
	default: break;
	}
	return number(bits);
}

uint64_t noise_bits(AthrillStateType type, const Json &value)
{
	if (type == ATHRILL_STATE_TYPE_F32) {
		return real_bits<float>(value);
	}
	if (type == ATHRILL_STATE_TYPE_F64) {
		return real_bits<double>(value);
	}
	if (value.kind == Json::string) {
		require(value.text.size() <= 16, "value out of range");
		return integer(value.text, 16);
	}
	if (type == ATHRILL_STATE_TYPE_S32 || type == ATHRILL_STATE_TYPE_S64) {
		int64_t n = 0;
		auto end = value.text.data() + value.text.size();
		auto result = std::from_chars(value.text.data(), end, n);
		require(result.ec == std::errc() && result.ptr == end, "invalid signed integer");
		if (type == ATHRILL_STATE_TYPE_S32) {
			require(n >= INT32_MIN && n <= INT32_MAX, "signed integer too large");
			return static_cast<uint32_t>(n);
		}
		return static_cast<uint64_t>(n);
	}
	return value.u64();
}

std::string filename(const Part &part, size_t index)
{
	std::string prefix = part.machine == shared ? "" : std::to_string(part.machine) + "/";
	if (part.kind == "memory" && part.type == "blocks" && part.name.substr(0, 2) == "0x"
		&& part.name.size() > 2 && part.name.find_first_not_of("0123456789abcdef", 2) == part.name.npos) {
		return prefix + part.name.substr(2) + ".mem";
	}
	if (part.kind == "disk") {
		return prefix + "disk-" + std::to_string(index) + ".mem";
	}
	if (part.name.empty() && (part.kind == "cpu" || part.kind == "clock" || part.kind == "console"
		|| part.kind == "runtime" || part.kind == "memory-map" || part.kind == "bus" || part.kind == "world")) {
		return prefix + part.kind + ".bin";
	}
	return prefix + "part-" + std::to_string(index) + ".bin";
}
}

void Store::refuse(const std::string &kind, const std::string &name, const std::string &reason)
{
	std::fprintf(stderr, "ERROR: snapshot: machine %s: %s%s%s: %s\n",
		machine == shared ? "shared" : std::to_string(machine).c_str(), kind.c_str(),
		name.empty() ? "" : " ", name.c_str(), reason.c_str());
	failed = true;
}

void Store::error(const Part &part, const std::string &reason)
{
	machine = part.machine;
	refuse(part.kind, part.name, reason);
}

Store::Store()
{
	api = {ATHRILL_STATE_ABI, sizeof(api), ATHRILL_STATE_ASK, this,
		[](void *ctx, const char *kind, const char *name, const char *type, uint32_t version) -> const AthrillStateIo * {
			auto &s = *static_cast<Store *>(ctx);
			s.begin(kind, name, type, version);
			return s.current == nullptr ? nullptr : &s.io;
		},
		[](void *ctx) { static_cast<Store *>(ctx)->end(); },
		[](void *ctx, uint64_t start, uint8_t *data, uint64_t size) {
			static_cast<Store *>(ctx)->memory(start, data, size);
		},
		[](void *ctx, const char *kind, const char *name, const char *reason) {
			static_cast<Store *>(ctx)->refuse(kind, name, reason);
		},
		[](void *ctx, const char *kind, const char *need) { static_cast<Store *>(ctx)->add_outside(kind, need); }};
	io = {ATHRILL_STATE_ABI, sizeof(io), ATHRILL_STATE_ASK, this,
		[](void *ctx, const char *name, AthrillStateType type, void *field, uint64_t most) {
			return static_cast<Store *>(ctx)->value(name, type, field, most);
		},
		[](void *ctx, const char *name, void *data, uint64_t size) {
			static_cast<Store *>(ctx)->bytes(name, data, size);
		},
		[](void *ctx, const char *reason) {
			auto &s = *static_cast<Store *>(ctx);
			s.error(*s.current, reason);
		},
		api.outside,
		[](void *ctx, const char *setting, const char *path) { static_cast<Store *>(ctx)->disk(setting, path); }};
}

void Store::phase(AthrillStateMode mode)
{
	api.mode = io.mode = mode;
	for (auto &part : parts) {
		part.used = part.kind == "disk";
	}
}

const AthrillStateParts *Store::for_machine(size_t index)
{
	machine = index;
	return &api;
}

void Store::complete()
{
	for (const auto &part : parts) {
		if (!part.used) {
			error(part, "unused part");
		}
	}
}

void Store::begin(const char *kind, const char *name, const char *type, uint32_t version)
{
	if (api.mode == ATHRILL_STATE_LOADED) {
		return;
	}
	auto it = std::find_if(parts.begin(), parts.end(), [&](const Part &part) {
		return part.machine == machine && part.kind == kind && part.name == name;
	});
	if (api.mode == ATHRILL_STATE_ASK) {
		if (it != parts.end() || !*kind || !*type || !version || std::strcmp(kind, "disk") == 0) {
			refuse(kind, name, "duplicate or invalid part");
			return;
		}
		Part part{};
		part.machine = machine;
		part.kind = kind;
		part.name = name;
		part.type = type;
		part.version = version;
		parts.push_back(std::move(part));
		it = parts.end() - 1;
	}
	if (it == parts.end()) {
		refuse(kind, name, "missing part");
		return;
	}
	if (it->used || it->type != type || it->version != version) {
		refuse(kind, name, it->used ? "duplicate part" : it->type != type ? "wrong type" : "wrong version");
		it->used = true;
		return;
	}
	it->used = true;
	current = &*it;
	fields.clear();
	bad_part = false;
	if (it->kind == "noise" || api.mode == ATHRILL_STATE_ASK) {
		return;
	}
	if (api.mode == ATHRILL_STATE_SAVE) {
		it->file = filename(*it, static_cast<size_t>(it - parts.begin()));
		output.open(root / it->file, std::ios::binary);
		bad_part = !output;
	}
	else {
		input.open(root / it->file, std::ios::binary);
		bad_part = !input;
	}
	if (bad_part) {
		error(*it, "cannot open part");
	}
}

void Store::end()
{
	auto &part = *current;
	current = nullptr;
	try {
		if (part.kind == "noise") {
			if (api.mode == ATHRILL_STATE_SAVE) {
				require(part.values.members.count("seed") != 0, "missing seed");
			}
			if (api.mode == ATHRILL_STATE_CHECK) {
				require(fields.size() == part.values.members.size(), "unknown noise value");
			}
		}
		else if (api.mode == ATHRILL_STATE_SAVE) {
			if (output.is_open()) {
				close(output);
				part.size = fs::file_size(root / part.file);
				part.digest = hash_file(root / part.file);
			}
		}
		else if (input.is_open()) {
			bool exact = input.peek() == EOF && !input.bad();
			input.close();
			require(exact, "extra bytes");
		}
	}
	catch (const std::exception &e) {
		error(part, e.what());
	}
}

uint64_t Store::value(const char *name, AthrillStateType type, void *field, uint64_t most)
{
	if (bad_part) {
		return 0;
	}
	try {
		constexpr unsigned sizes[] = {1, 2, 4, 8, 4, 8, 4, 8, 1};
		require(static_cast<unsigned>(type) < sizeof(sizes) / sizeof(*sizes), "invalid type");
		unsigned width = sizes[type];
		unsigned bytes = type == ATHRILL_STATE_TYPE_BOOL ? sizeof(int) : width;
		bool saving = api.mode == ATHRILL_STATE_ASK || api.mode == ATHRILL_STATE_SAVE;
		uint64_t bits = 0;
		if (saving) {
			require(field != nullptr, "missing field");
			std::memcpy(&bits, field, bytes);
		}
		if (current->kind == "noise") {
			require(fields.insert(name).second, "duplicate noise value");
			auto &values = current->values.members;
			if (api.mode == ATHRILL_STATE_SAVE) {
				values[name] = noise_value(type, bits);
			}
			else if (!saving) {
				require(values.count(name) != 0, "missing noise value");
				bits = noise_bits(type, values.at(name));
			}
		}
		else if (api.mode == ATHRILL_STATE_SAVE) {
			put(output, bits, width);
		}
		else if (!saving) {
			bits = get(input, width);
		}
		require(bits <= most && (width == 8 || bits < (1ULL << (width * 8)))
			&& (type != ATHRILL_STATE_TYPE_BOOL || bits <= 1), "value out of range");
		if (api.mode == ATHRILL_STATE_LOAD && field != nullptr) {
			std::memcpy(field, &bits, bytes);
		}
		return type == ATHRILL_STATE_TYPE_F32 || type == ATHRILL_STATE_TYPE_F64 ? 0 : bits;
	}
	catch (const std::exception &e) {
		error(*current, std::string(name) + ": " + e.what());
		bad_part = true;
		return 0;
	}
}

void Store::bytes(const char *name, void *data, uint64_t size)
{
	if (bad_part) {
		return;
	}
	try {
		require(current->kind != "noise", "bytes in noise");
		if (size == 0) {
			return;
		}
		if (api.mode == ATHRILL_STATE_SAVE || api.mode == ATHRILL_STATE_ASK) {
			require(data != nullptr, "missing bytes");
			if (api.mode == ATHRILL_STATE_SAVE) {
				write(output, data, size);
			}
		}
		else if (api.mode == ATHRILL_STATE_LOAD && data != nullptr) {
			read(input, data, size);
		}
		else {
			require(size <= current->size && size <= INT64_MAX, "too many bytes");
			input.seekg(static_cast<std::streamoff>(size), std::ios::cur);
			require(bool(input) && static_cast<uint64_t>(input.tellg()) <= current->size, "short file");
		}
	}
	catch (const std::exception &e) {
		error(*current, std::string(name) + ": " + e.what());
		bad_part = true;
	}
}

void Store::memory(uint64_t start, uint8_t *data, uint64_t size)
{
	if (api.mode == ATHRILL_STATE_LOADED
		|| (data == nullptr && (api.mode == ATHRILL_STATE_ASK || api.mode == ATHRILL_STATE_SAVE))) {
		return;
	}
	auto name = "0x" + hex(start);
	begin("memory", name.c_str(), "blocks", 1);
	if (current == nullptr) {
		return;
	}
	try {
		require(size <= SIZE_MAX, "memory too large");
		require(api.mode != ATHRILL_STATE_LOAD || data != nullptr, "missing memory");
		if (api.mode == ATHRILL_STATE_SAVE) {
			pack(output, size, data);
		}
		else if (api.mode == ATHRILL_STATE_CHECK || api.mode == ATHRILL_STATE_LOAD) {
			unpack(input, api.mode == ATHRILL_STATE_LOAD ? data : nullptr, size);
		}
	}
	catch (const std::exception &e) {
		error(*current, e.what());
	}
	end();
}

void Store::add_outside(const char *kind, const char *need)
{
	if (api.mode == ATHRILL_STATE_ASK) {
		Json item(Json::object);
		item.members["machine"] = machine == shared ? Json() : Json(machine);
		item.members["kind"] = Json(kind);
		item.members["need"] = Json(need);
		outside.list.push_back(std::move(item));
		std::fprintf(stderr, "INFO: snapshot: machine %s: %s outside, needs %s\n",
			machine == shared ? "shared" : std::to_string(machine).c_str(), kind, need);
	}
}

void Store::disk(const char *setting, const char *path)
{
	if (api.mode != ATHRILL_STATE_ASK) {
		return;
	}
	if (machine == shared || !setting || !*setting || !path || !*path) {
		refuse("disk", "", "invalid disk");
		return;
	}
	if (!disk_paths.emplace(std::make_pair(machine, setting), path).second) {
		refuse("disk", setting, "duplicate disk");
		return;
	}
	std::error_code error;
	if (!fs::is_regular_file(path, error)) {
		refuse("disk", setting, "cannot read disk");
	}
}

void Store::save_disks()
{
	for (const auto &entry : disk_paths) {
		machine = entry.first.first;
		const auto &name = entry.first.second;
		try {
			require(std::none_of(parts.begin(), parts.end(), [&](const Part &part) {
				return part.machine == machine && part.kind == "disk" && part.name == name;
			}), "duplicate disk");
			Part part{};
			part.machine = machine;
			part.kind = "disk";
			part.name = name;
			part.type = "blocks";
			part.version = 1;
			part.file = filename(part, parts.size());
			std::ifstream in(entry.second, std::ios::binary);
			require(in.is_open(), "cannot open disk");
			std::ofstream out(root / part.file, std::ios::binary);
			pack(out, fs::file_size(entry.second), nullptr, &in);
			close(out);
			part.size = fs::file_size(root / part.file);
			part.digest = hash_file(root / part.file);
			parts.push_back(std::move(part));
		}
		catch (const std::exception &e) {
			refuse("disk", name, e.what());
		}
	}
}

void Store::verify_files()
{
	std::set<std::string> files;
	for (const auto &part : parts) {
		if (part.kind == "noise") {
			continue;
		}
		try {
			require(part.file != "snapshot.json" && files.insert(part.file).second, "duplicate file");
			check_path(root, part.file);
			require(fs::file_size(root / part.file) == part.size, "wrong file size");
			require(hash_file(root / part.file) == part.digest, "wrong SHA-256");
		}
		catch (const std::exception &e) {
			error(part, e.what());
		}
	}
}

void Store::unpack_disks()
{
	disks.resize(programs.machines.size());
	for (const auto &part : parts) {
		if (part.kind != "disk") {
			continue;
		}
		try {
			require(part.machine != shared && !part.name.empty() && part.type == "blocks" && part.version == 1,
				"invalid disk part");
			if (temporary.path.empty()) {
				temporary.temporary();
			}
			auto &images = disks[part.machine];
			auto path = temporary.path / (std::to_string(part.machine) + "-" + std::to_string(images.entries.size()));
			std::ifstream in(root / part.file, std::ios::binary);
			std::ofstream out(path, std::ios::binary);
			require(out.is_open(), "cannot create private disk");
			auto size = unpack(in, nullptr, 0, &out);
			close(out);
			fs::resize_file(path, size);
			images.paths.push_back(path.string());
			images.entries.push_back({part.name.c_str(), images.paths.back().c_str()});
		}
		catch (const std::exception &e) {
			error(part, e.what());
		}
	}
	for (auto &images : disks) {
		images.view = {static_cast<uint32_t>(images.entries.size()), images.entries.data()};
	}
}

bool Store::open(const std::string &dir, const std::map<std::string, uint64_t> &seeds)
{
	try {
		root = dir;
		check_path(root, "snapshot.json");
		std::ifstream in(root / "snapshot.json", std::ios::binary);
		require(in.is_open(), "cannot open snapshot.json");
		std::string text;
		char buffer[8192];
		while (in.read(buffer, sizeof(buffer)) || in.gcount() != 0) {
			text.append(buffer, static_cast<size_t>(in.gcount()));
		}
		require(in.eof() && !in.bad(), "cannot read snapshot.json");
		read_manifest(Reader(text).read());
		if (!ok()) {
			return false;
		}
		for (const auto &seed : seeds) {
			bool found = false;
			for (auto &part : parts) {
				if (part.kind == "noise" && (seed.first.empty() || seed.first == part.name)) {
					found = true;
					if (!part.values.members.count("seed")) {
						error(part, "missing seed");
					}
					else {
						part.values.members["seed"] = number(seed.second);
					}
				}
			}
			if (!found) {
				refuse("noise", seed.first, "no such noise part");
			}
		}
		if (ok()) {
			unpack_disks();
		}
	}
	catch (const std::exception &e) {
		refuse("snapshot.json", dir, e.what());
	}
	return ok();
}

bool Store::save(const std::string &dir, const std::function<void(AthrillStateMode)> &visit)
{
	Directory partial;
	try {
		visit(ATHRILL_STATE_ASK);
		if (!ok()) {
			return false;
		}
		fs::path target(dir);
		while (target.has_relative_path() && target.filename().empty()) {
			target = target.parent_path();
		}
		require(!target.filename().empty() && fs::symlink_status(target).type() == fs::file_type::not_found,
			"directory exists");
		partial.create(target.string() + ".partial");
		root = partial.path;
		for (size_t i = 0; i < programs.machines.size(); i++) {
			fs::create_directory(root / std::to_string(i));
		}
		visit(ATHRILL_STATE_SAVE);
		if (ok()) {
			save_disks();
		}
		if (!ok()) {
			return false;
		}
		std::string text;
		manifest().write(text);
		text += '\n';
		std::ofstream out(root / "snapshot.json", std::ios::binary);
		write(out, text.data(), text.size());
		close(out);
		require(fs::symlink_status(target).type() == fs::file_type::not_found, "directory exists");
		fs::rename(root, target);
		partial.path.clear();
	}
	catch (const std::exception &e) {
		if (output.is_open()) {
			output.close();
		}
		refuse("save", dir, e.what());
	}
	return ok();
}
}
