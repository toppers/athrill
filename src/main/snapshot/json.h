// SPDX-License-Identifier: MIT
#pragma once

#include <charconv>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace snapshot {
inline void require(bool ok, const std::string &reason)
{
	if (!ok) {
		throw std::runtime_error(reason);
	}
}

inline bool digit(char c)
{
	return c >= '0' && c <= '9';
}

inline uint64_t integer(std::string_view text, int base = 10)
{
	uint64_t n = 0;
	auto end = text.data() + text.size();
	auto result = std::from_chars(text.data(), end, n, base);
	require(result.ec == std::errc() && result.ptr == end, "invalid integer");
	return n;
}

inline std::string hex(uint64_t n)
{
	char buffer[16];
	return {buffer, std::to_chars(buffer, buffer + sizeof(buffer), n, 16).ptr};
}

inline void utf8(std::string_view text)
{
	for (size_t i = 0; i < text.size();) {
		unsigned char c = text[i++];
		if (c < 128) {
			continue;
		}
		require(c >= 0xc2 && c <= 0xf4, "invalid UTF-8");
		unsigned length = c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
		unsigned value = c & (0x7f >> length);
		for (unsigned j = 1; j < length; j++) {
			require(i < text.size() && (text[i] & 0xc0) == 0x80, "invalid UTF-8");
			value = (value << 6) | (text[i++] & 63);
		}
		require((length != 3 || value >= 0x800) && (length != 4 || value >= 0x10000)
			&& (value < 0xd800 || value > 0xdfff) && value <= 0x10ffff, "invalid UTF-8");
	}
}

inline void quote(std::string &out, const std::string &text)
{
	utf8(text);
	out += '"';
	for (unsigned char c : text) {
		if (c < 32) {
			out += "\\u00";
			if (c < 16) {
				out += '0';
			}
			out += hex(c);
		}
		else {
			if (c == '"' || c == '\\') {
				out += '\\';
			}
			out += c;
		}
	}
	out += '"';
}

struct Json {
	enum Kind { null, number, string, array, object };
	Kind kind = null;
	std::string text;
	std::vector<Json> list;
	std::map<std::string, Json> members;

	Json() = default;
	explicit Json(Kind kind, std::string text = {}) : kind(kind), text(std::move(text)) {}
	explicit Json(uint64_t n) : kind(number), text(std::to_string(n)) {}
	explicit Json(std::string text) : kind(string), text(std::move(text)) {}

	Json take(const std::string &name)
	{
		auto item = members.extract(name);
		require(kind == object && !item.empty(), "missing " + name);
		return std::move(item.mapped());
	}

	void done() const
	{
		require(kind == object, "expected an object");
		if (!members.empty()) {
			throw std::runtime_error("unknown member " + members.begin()->first);
		}
	}

	std::string str() const
	{
		require(kind == string && text.find('\0') == text.npos, "expected text");
		return text;
	}

	uint64_t u64() const
	{
		require(kind == number, "expected a number");
		return integer(text);
	}

	std::vector<Json> items()
	{
		require(kind == array, "expected an array");
		return std::move(list);
	}

	void write(std::string &out) const
	{
		if (kind == string) {
			quote(out, text);
		}
		else if (kind == number || kind == null) {
			out += kind == null ? "null" : text;
		}
		else if (kind == array) {
			out += '[';
			for (const auto &item : list) {
				if (&item != &list.front()) {
					out += ',';
				}
				item.write(out);
			}
			out += ']';
		}
		else {
			out += '{';
			for (const auto &item : members) {
				if (&item != &*members.begin()) {
					out += ',';
				}
				quote(out, item.first);
				out += ':';
				item.second.write(out);
			}
			out += '}';
		}
	}
};

class Reader {
	std::string_view input;

	char peek() const { return input.empty() ? '\0' : input.front(); }

	bool eat(char c)
	{
		if (peek() != c) {
			return false;
		}
		input.remove_prefix(1);
		return true;
	}

	void space()
	{
		while (eat(' ') || eat('\n') || eat('\r') || eat('\t')) {}
	}

	unsigned code()
	{
		require(input.size() >= 4, "short Unicode escape");
		unsigned n = static_cast<unsigned>(integer(input.substr(0, 4), 16));
		input.remove_prefix(4);
		return n;
	}

	void escape(std::string &out)
	{
		const char *codes = "\"\\/bfnrt";
		auto pos = std::string_view(codes).find(peek());
		if (pos != std::string_view::npos) {
			out += "\"\\/\b\f\n\r\t"[pos];
			input.remove_prefix(1);
			return;
		}
		require(eat('u'), "invalid escape");
		unsigned n = code();
		if (n >= 0xd800 && n <= 0xdbff) {
			require(eat('\\') && eat('u'), "missing low surrogate");
			unsigned low = code();
			require(low >= 0xdc00 && low <= 0xdfff, "invalid low surrogate");
			n = 0x10000 + ((n - 0xd800) << 10) + low - 0xdc00;
		}
		if (n < 128) {
			out += static_cast<char>(n);
			return;
		}
		int shift = n < 0x800 ? 6 : n < 0x10000 ? 12 : 18;
		out += static_cast<char>((shift == 6 ? 0xc0 : shift == 12 ? 0xe0 : 0xf0) | (n >> shift));
		for (shift -= 6; shift >= 0; shift -= 6) {
			out += static_cast<char>(0x80 | ((n >> shift) & 63));
		}
	}

	std::string string()
	{
		require(eat('"'), "expected a string");
		std::string out;
		while (!eat('"')) {
			require(static_cast<unsigned char>(peek()) >= 32, "invalid string");
			if (eat('\\')) {
				escape(out);
			}
			else {
				out += peek();
				input.remove_prefix(1);
			}
		}
		utf8(out);
		return out;
	}

	void digits()
	{
		require(digit(peek()), "expected a digit");
		while (digit(peek())) {
			input.remove_prefix(1);
		}
	}

	Json value(unsigned depth)
	{
		require(depth <= 16, "JSON too deep");
		space();
		if (eat('{')) {
			Json result(Json::object);
			space();
			if (!eat('}')) {
				do {
					space();
					auto key = string();
					space();
					require(eat(':'), "expected colon");
					require(result.members.emplace(key, value(depth + 1)).second, "duplicate key " + key);
					space();
				} while (eat(','));
				require(eat('}'), "expected }");
			}
			return result;
		}
		if (eat('[')) {
			Json result(Json::array);
			space();
			if (!eat(']')) {
				do {
					result.list.push_back(value(depth + 1));
					space();
				} while (eat(','));
				require(eat(']'), "expected ]");
			}
			return result;
		}
		if (peek() == '"') {
			return Json(string());
		}
		if (input.substr(0, 4) == "null") {
			input.remove_prefix(4);
			return {};
		}
		auto start = input;
		eat('-');
		if (!eat('0')) {
			digits();
		}
		if (eat('.')) {
			digits();
		}
		if (eat('e') || eat('E')) {
			if (!eat('+')) {
				eat('-');
			}
			digits();
		}
		return Json(Json::number, std::string(start.substr(0, start.size() - input.size())));
	}

public:
	explicit Reader(std::string_view input) : input(input) {}

	Json read()
	{
		auto result = value(0);
		space();
		require(input.empty(), "trailing text");
		return result;
	}
};
}
