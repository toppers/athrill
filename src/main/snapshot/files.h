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
#include <vector>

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
	std::vector<char> stream(1024 * 1024);
	std::ifstream in;
	in.rdbuf()->pubsetbuf(stream.data(), static_cast<std::streamsize>(stream.size()));
	in.open(path, std::ios::binary);
	require(in.is_open(), "cannot open file");
	Sha256 sha;
	char buffer[65536];
	while (in.read(buffer, sizeof(buffer)) || in.gcount() != 0) {
		sha.update(buffer, static_cast<size_t>(in.gcount()));
	}
	require(in.eof() && !in.bad(), "cannot read file");
	return sha.finish();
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

inline void pack(std::ostream &out, uint64_t size, const uint8_t *memory)
{
	put(out, size);
	for (uint64_t offset = 0; offset < size;) {
		size_t count = static_cast<size_t>(std::min<uint64_t>(4096, size - offset));
		const auto *block = memory + offset;
		if (std::any_of(block, block + count, [](uint8_t b) { return b != 0; })) {
			put(out, offset);
			write(out, memory + offset, count);
		}
		offset += count;
	}
}

inline void unpack(std::istream &in, uint8_t *memory, uint64_t size)
{
	auto saved = get(in);
	require(saved == size, "wrong memory size: needs " + std::to_string(saved) + ", this is " + std::to_string(size));
	uint64_t end = 0;
	uint8_t buffer[4096];
	while (in.peek() != EOF) {
		uint64_t offset = get(in);
		require(offset >= end && offset < size, "invalid block offset");
		if (memory) {
			std::memset(memory + end, 0, static_cast<size_t>(offset - end));
		}
		size_t count = static_cast<size_t>(std::min<uint64_t>(sizeof(buffer), size - offset));
		read(in, memory ? memory + offset : buffer, count);
		end = offset + count;
	}
	if (memory) {
		std::memset(memory + end, 0, static_cast<size_t>(size - end));
	}
}
}
