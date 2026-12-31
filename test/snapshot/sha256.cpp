// SPDX-License-Identifier: MIT
#include "snapshot/sha256.h"

#include <algorithm>
#include <cstdio>
#include <iterator>

using snapshot::sha256::Blocks;

static std::string digest(Blocks blocks, const void *data, size_t size)
{
	snapshot::Sha256 sha(blocks);
	sha.update(data, size);
	return sha.finish();
}

static bool check(Blocks blocks, const char *name)
{
	const struct {
		std::string input;
		const char *expected;
	} vectors[] = {
		{"", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"},
		{"abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"},
		{"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq",
		 "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"},
		{std::string(1000000, 'a'),
		 "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"}
	};
	for (const auto &v : vectors) {
		if (digest(blocks, v.input.data(), v.input.size()) != v.expected) {
			std::fprintf(stderr, "%s failed the %zu-byte test vector\n", name, v.input.size());
			return false;
		}
	}

	const size_t pieces[] = {1, 3, 55, 56, 57, 63, 64, 65, 127, 128, 129, 0};
	const size_t mixed[] = {3, 129, 1, 55, 64};
	alignas(16) uint8_t buffer[264];
	for (size_t i = 0; i < sizeof(buffer); i++) {
		buffer[i] = static_cast<uint8_t>(i * 37 + i / 7);
	}
	for (size_t offset = 0; offset < 4; offset++) {
		const auto *data = buffer + offset;
		for (size_t size = 0; size <= 260; size++) {
			const auto expected = digest(snapshot::sha256::blocks_portable, data, size);
			if (blocks != snapshot::sha256::blocks_portable && digest(blocks, data, size) != expected) {
				std::fprintf(stderr, "%s mismatch at size %zu, offset %zu\n", name, size, offset);
				return false;
			}
			for (size_t piece : pieces) {
				snapshot::Sha256 sha(blocks);
				for (size_t pos = 0, i = 0; pos < size; i++) {
					size_t take = std::min(size - pos, piece ? piece : mixed[i % std::size(mixed)]);
					sha.update(data + pos, take);
					pos += take;
				}
				if (sha.finish() != expected) {
					std::fprintf(stderr, "%s mismatch at size %zu, offset %zu, piece %zu (0 = mixed)\n",
					             name, size, offset, piece);
					return false;
				}
			}
		}
	}
	return true;
}

int main()
{
	const auto selected = snapshot::sha256::detected();
	std::printf("SHA-256 uses %s\n", selected.name);
	if (!check(snapshot::sha256::blocks_portable, "portable")) {
		return 1;
	}
	if (selected.blocks == snapshot::sha256::blocks_portable) {
		std::puts("Hardware comparison skipped because the CPU lacks the required instructions.");
		return 0;
	}
	return check(selected.blocks, selected.name) ? 0 : 1;
}
