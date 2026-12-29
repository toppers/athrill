// SPDX-License-Identifier: MIT
#pragma once

#include "json.h"
#include "sha256.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <random>

namespace snapshot {
namespace fs = std::filesystem;

inline std::string hash(const void *data, size_t size)
{
	Sha256 sha;
	sha.update(data, size);
	return sha.finish();
}

inline std::string hash_file(const fs::path &path)
{
	std::ifstream in(path, std::ios::binary);
	require(in.is_open(), "cannot open file");
	Sha256 sha;
	char buffer[65536];
	while (in.read(buffer, sizeof(buffer)) || in.gcount() != 0) {
		sha.update(buffer, static_cast<size_t>(in.gcount()));
	}
	require(in.eof() && !in.bad(), "cannot read file");
	return sha.finish();
}

inline void check_path(const fs::path &dir, const std::string &name)
{
	require(!name.empty() && name.find_first_of("\\:") == name.npos && name.find("..") == name.npos,
		"invalid file name");
	auto path = dir;
	size_t start = 0;
	for (;;) {
		size_t end = name.find('/', start);
		auto piece = name.substr(start, end - start);
		require(!piece.empty() && piece != "." && piece != ".." && piece.back() != '.'
			&& piece.back() != ' ', "invalid file name");
		path /= piece;
		auto type = fs::symlink_status(path).type();
		if (end == name.npos) {
			require(type == fs::file_type::regular, "missing or invalid file " + name);
			return;
		}
		require(type == fs::file_type::directory, "invalid directory " + name);
		start = end + 1;
	}
}

struct Directory {
	fs::path path;

	~Directory()
	{
		if (!path.empty()) {
			std::error_code error;
			fs::remove_all(path, error);
			if (error) {
				std::fprintf(stderr, "ERROR: cannot remove %s\n", path.string().c_str());
			}
		}
	}

	void create(const fs::path &dir)
	{
		auto candidate = dir;
		require(fs::create_directory(candidate), "directory exists");
		path.swap(candidate);
	}

	void temporary()
	{
		auto dir = fs::temp_directory_path();
		std::random_device random;
		for (int i = 0; i < 32; i++) {
			auto candidate = dir / ("athrill-" + hex(random()) + hex(random()));
			if (fs::create_directory(candidate)) {
				path.swap(candidate);
#ifndef _WIN32
				fs::permissions(path, fs::perms::owner_all, fs::perm_options::replace);
#endif
				return;
			}
		}
		throw std::runtime_error("cannot create temporary directory");
	}
};

inline void write(std::ostream &out, const void *data, uint64_t size)
{
	require(size <= std::numeric_limits<std::streamsize>::max(), "write too large");
	require(bool(out.write(static_cast<const char *>(data), static_cast<std::streamsize>(size))), "write failed");
}

inline void read(std::istream &in, void *data, uint64_t size)
{
	require(size <= std::numeric_limits<std::streamsize>::max(), "read too large");
	require(bool(in.read(static_cast<char *>(data), static_cast<std::streamsize>(size))), "short file");
}

inline void close(std::ofstream &out)
{
	out.close();
	require(!out.fail(), "cannot close file");
}

inline void put(std::ostream &out, uint64_t n, unsigned size = 8)
{
	uint8_t bytes[8];
	for (unsigned i = 0; i < size; i++) {
		bytes[i] = static_cast<uint8_t>(n >> (8 * i));
	}
	write(out, bytes, size);
}

inline uint64_t get(std::istream &in, unsigned size = 8)
{
	uint8_t bytes[8];
	read(in, bytes, size);
	uint64_t n = 0;
	for (unsigned i = 0; i < size; i++) {
		n |= uint64_t(bytes[i]) << (8 * i);
	}
	return n;
}

inline bool zero(const uint8_t *data, size_t size)
{
	return std::all_of(data, data + size, [](uint8_t b) { return b == 0; });
}

// Patch the length once per run. The input is read only once.
inline void pack(std::ostream &out, uint64_t size, const uint8_t *memory, std::istream *disk = nullptr)
{
	write(out, "ATHBLK01", 8);
	put(out, size);
	uint8_t buffer[4096];
	uint64_t length = 0;
	std::streampos position;
	auto finish = [&] {
		if (length != 0) {
			auto end = out.tellp();
			out.seekp(position);
			put(out, length);
			out.seekp(end);
			require(bool(out), "cannot seek in blocks");
			length = 0;
		}
	};
	for (uint64_t offset = 0; offset < size;) {
		size_t count = static_cast<size_t>(std::min<uint64_t>(sizeof(buffer), size - offset));
		const uint8_t *data = buffer;
		if (disk != nullptr) {
			read(*disk, buffer, count);
		}
		else {
			data = memory + offset;
		}
		if (zero(data, count)) {
			finish();
		}
		else {
			if (length == 0) {
				put(out, offset);
				position = out.tellp();
				put(out, 0);
			}
			write(out, data, count);
			length += count;
		}
		offset += count;
	}
	finish();
	put(out, size);
	put(out, 0);
}

inline uint64_t unpack(std::istream &in, uint8_t *memory, uint64_t expected, std::ostream *disk = nullptr)
{
	char magic[8];
	read(in, magic, 8);
	require(std::memcmp(magic, "ATHBLK01", 8) == 0, "invalid blocks header");
	uint64_t size = get(in);
	require(size <= INT64_MAX, "blocks too large");
	require(disk != nullptr || size == expected, "wrong memory size");
	uint64_t end = 0;
	uint8_t buffer[4096];
	for (;;) {
		uint64_t offset = get(in);
		uint64_t length = get(in);
		require(offset <= size && offset >= end && length <= size - offset, "invalid blocks range");
		if (memory != nullptr) {
			std::memset(memory + end, 0, static_cast<size_t>(offset - end));
		}
		if (length == 0) {
			require(offset == size && in.peek() == EOF && !in.bad(), "invalid blocks end");
			return size;
		}
		require((end == 0 || offset > end) && offset % 4096 == 0
			&& (offset + length == size || length % 4096 == 0), "invalid blocks run");
		if (disk != nullptr) {
			disk->seekp(static_cast<std::streamoff>(offset));
		}
		end = offset + length;
		while (offset < end) {
			size_t count = static_cast<size_t>(std::min<uint64_t>(sizeof(buffer), end - offset));
			uint8_t *data = memory == nullptr ? buffer : memory + offset;
			read(in, data, count);
			require(!zero(data, count), "zero block in run");
			if (disk != nullptr) {
				write(*disk, data, count);
			}
			offset += count;
		}
	}
}
}
