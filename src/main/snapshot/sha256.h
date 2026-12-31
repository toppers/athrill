/* SPDX-License-Identifier: MIT */
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

#if (defined(__GNUC__) || defined(__clang__)) && !defined(_MSC_VER)
#if defined(__x86_64__)
#include <cpuid.h>
#include <immintrin.h>
#elif defined(__aarch64__) && (defined(__linux__) || defined(__APPLE__))
#include <arm_neon.h>
#if defined(__linux__)
#include <sys/auxv.h>
#endif
#endif
#endif

namespace snapshot {
namespace sha256 {
using Blocks = void (*)(uint32_t state[8], const uint8_t *data, size_t count);

inline constexpr uint32_t constants[64] = {
	0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
	0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
	0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
	0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U, 0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
	0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
	0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
	0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
	0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U, 0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U
};

inline uint32_t rotate(uint32_t value, unsigned int bits)
{
	return (value >> bits) | (value << (32U - bits));
}

inline uint32_t load32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8) | p[3];
}

inline void blocks_portable(uint32_t state[8], const uint8_t *data, size_t count)
{
	while (count-- != 0) {
		uint32_t w[64], a, b, c, d, e, f, g, last, t1, t2;
		unsigned int i;
		for (i = 0; i < 16; i++) {
			w[i] = load32(data + i * 4U);
		}
		for (; i < 64; i++) {
			uint32_t x = rotate(w[i - 15], 7) ^ rotate(w[i - 15], 18) ^ (w[i - 15] >> 3);
			uint32_t y = rotate(w[i - 2], 17) ^ rotate(w[i - 2], 19) ^ (w[i - 2] >> 10);
			w[i] = w[i - 16] + x + w[i - 7] + y;
		}
		a = state[0];
		b = state[1];
		c = state[2];
		d = state[3];
		e = state[4];
		f = state[5];
		g = state[6];
		last = state[7];
		for (i = 0; i < 64; i++) {
			uint32_t s1 = rotate(e, 6) ^ rotate(e, 11) ^ rotate(e, 25);
			uint32_t ch = (e & f) ^ (~e & g);
			uint32_t s0 = rotate(a, 2) ^ rotate(a, 13) ^ rotate(a, 22);
			uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
			t1 = last + s1 + ch + constants[i] + w[i];
			t2 = s0 + maj;
			last = g;
			g = f;
			f = e;
			e = d + t1;
			d = c;
			c = b;
			b = a;
			a = t1 + t2;
		}
		state[0] += a;
		state[1] += b;
		state[2] += c;
		state[3] += d;
		state[4] += e;
		state[5] += f;
		state[6] += g;
		state[7] += last;
		data += 64;
	}
}

#if (defined(__GNUC__) || defined(__clang__)) && !defined(_MSC_VER)
#if defined(__aarch64__) && (defined(__linux__) || defined(__APPLE__))
#if defined(__clang__)
__attribute__((target("sha2")))
#else
__attribute__((target("+sha2")))
#endif
inline void blocks_arm(uint32_t state[8], const uint8_t *data, size_t count)
{
	auto abcd = vld1q_u32(state);
	auto efgh = vld1q_u32(state + 4);
	while (count-- != 0) {
		const auto saved_abcd = abcd;
		const auto saved_efgh = efgh;
		uint32x4_t w[4];
		for (unsigned i = 0; i < 4; i++) {
			w[i] = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(data + 16 * i)));
		}
#pragma GCC unroll 16
		for (unsigned i = 0; i < 16; i++) {
			auto &word = w[i % 4];
			if (i >= 4) {
				word = vsha256su0q_u32(word, w[(i + 1) % 4]);
				word = vsha256su1q_u32(word, w[(i + 2) % 4], w[(i + 3) % 4]);
			}
			const auto rounds = vaddq_u32(word, vld1q_u32(constants + 4 * i));
			const auto old_abcd = abcd;
			abcd = vsha256hq_u32(abcd, efgh, rounds);
			efgh = vsha256h2q_u32(efgh, old_abcd, rounds);
		}
		abcd = vaddq_u32(abcd, saved_abcd);
		efgh = vaddq_u32(efgh, saved_efgh);
		data += 64;
	}
	vst1q_u32(state, abcd);
	vst1q_u32(state + 4, efgh);
}
#elif defined(__x86_64__)
__attribute__((target("sha,sse4.1,ssse3")))
inline void blocks_x86(uint32_t state[8], const uint8_t *data, size_t count)
{
	const auto reverse = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
	// SHA256RNDS2 takes ABEF and CDGH in high-to-low lane order.
	const auto badc = _mm_shuffle_epi32(_mm_loadu_si128((const __m128i *)state), 0xb1);
	const auto fehg = _mm_shuffle_epi32(_mm_loadu_si128((const __m128i *)(state + 4)), 0xb1);
	auto abef = _mm_unpacklo_epi64(fehg, badc);
	auto cdgh = _mm_unpackhi_epi64(fehg, badc);
	while (count-- != 0) {
		const auto saved_abef = abef;
		const auto saved_cdgh = cdgh;
		__m128i w[4];
		for (unsigned i = 0; i < 4; i++) {
			w[i] = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)(data + 16 * i)), reverse);
		}
#pragma GCC unroll 16
		for (unsigned i = 0; i < 16; i++) {
			auto &word = w[i % 4];
			if (i >= 4) {
				const auto last = w[(i + 3) % 4];
				word = _mm_sha256msg1_epu32(word, w[(i + 1) % 4]);
				word = _mm_add_epi32(word, _mm_alignr_epi8(last, w[(i + 2) % 4], 4));
				word = _mm_sha256msg2_epu32(word, last);
			}
			const auto k = _mm_loadu_si128((const __m128i *)(constants + 4 * i));
			const auto rounds = _mm_add_epi32(word, k);
			cdgh = _mm_sha256rnds2_epu32(cdgh, abef, rounds);
			abef = _mm_sha256rnds2_epu32(abef, cdgh, _mm_srli_si128(rounds, 8));
		}
		abef = _mm_add_epi32(abef, saved_abef);
		cdgh = _mm_add_epi32(cdgh, saved_cdgh);
		data += 64;
	}
	_mm_storeu_si128((__m128i *)state, _mm_shuffle_epi32(_mm_unpackhi_epi64(abef, cdgh), 0xb1));
	_mm_storeu_si128((__m128i *)(state + 4), _mm_shuffle_epi32(_mm_unpacklo_epi64(abef, cdgh), 0xb1));
}
#endif
#endif

struct Implementation {
	Blocks blocks;
	const char *name;
};

inline Implementation detected()
{
	static const Implementation selected = []() -> Implementation {
#if (defined(__GNUC__) || defined(__clang__)) && !defined(_MSC_VER)
#if defined(__x86_64__)
		unsigned eax, ebx, ecx, edx;
		constexpr unsigned required = (1U << 9) | (1U << 19);
		if (__get_cpuid_count(7, 0, &eax, &ebx, &ecx, &edx) && (ebx & (1U << 29)) &&
		    __get_cpuid_count(1, 0, &eax, &ebx, &ecx, &edx) && (ecx & required) == required) {
			return {blocks_x86, "x86-64 SHA"};
		}
#elif defined(__aarch64__) && defined(__APPLE__)
		return {blocks_arm, "Arm SHA2"};
#elif defined(__aarch64__) && defined(__linux__)
		if (getauxval(AT_HWCAP) & HWCAP_SHA2) {
			return {blocks_arm, "Arm SHA2"};
		}
#endif
#endif
		return {blocks_portable, "portable"};
	}();
	return selected;
}
}

class Sha256 {
	sha256::Blocks blocks;
	uint32_t h[8] = {
		0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
		0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U
	};
	uint64_t bits = 0;
	uint8_t block[64]{};
	size_t used = 0;

public:
	Sha256() : Sha256(sha256::detected().blocks) {}
	explicit Sha256(sha256::Blocks function) : blocks(function) {}

	void update(const void *source, size_t size)
	{
		const auto *data = static_cast<const uint8_t *>(source);
		bits += uint64_t(size) * 8U;
		if (size == 0) {
			return;
		}
		if (used != 0) {
			const size_t take = size < 64 - used ? size : 64 - used;
			memcpy(block + used, data, take);
			used += take;
			if (used < 64) {
				return;
			}
			blocks(h, block, 1);
			used = 0;
			data += take;
			size -= take;
		}
		if (size >= 64) {
			const size_t count = size / 64;
			blocks(h, data, count);
			data += count * 64;
			size %= 64;
		}
		if (size != 0) {
			memcpy(block, data, size);
			used = size;
		}
	}

	std::string finish()
	{
		block[used++] = 0x80U;
		if (used > 56U) {
			memset(block + used, 0, 64U-used);
			blocks(h, block, 1);
			used = 0U;
		}
		memset(block + used, 0, 56U-used);
		for (unsigned i = 0; i < 8; i++) {
			block[63U-i] = (uint8_t)(bits >> (i * 8U));
		}
		blocks(h, block, 1);
		const char *hex = "0123456789abcdef";
		std::string digest;
		for (uint32_t word : h) {
			for (int shift = 28; shift >= 0; shift -= 4) {
				digest += hex[(word >> shift) & 15];
			}
		}
		return digest;
	}
};
}
