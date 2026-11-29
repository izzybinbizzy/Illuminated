// Shared by our plugins (the master: Tools\Shared Plugin Code\SettingsFile.h)
// GPL-3.0-or-later; see each plugin's LICENSE.txt.
//
// A settings file read whole, or said to be unreadable - never taken for "no file". A file that is there but locked or cut short
// used to read as no settings at all, and the next save wrote the defaults over the player's file (the plugin framework, section 3).
// A file saved as UTF-16 (Notepad's "Unicode") is text like any other: it is turned into UTF-8 and read, and the next save writes
// it as UTF-8 with every value kept. A file of any size is read; when the memory for it cannot be had, that is the reason given.
// A plugin that gets kUnreadable says so once and does not save that session. Game-free, tested off the game (SettingsFileChecks.h).

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace SettingsFile
{
	enum class State
	{
		kAbsent,     // no file: the defaults, and a save may write one
		kRead,       // the whole file, in text
		kUnreadable  // a file is there and could not be read whole: never written over this session
	};

	struct Read
	{
		State       state{ State::kAbsent };
		std::string text;  // kRead: the file as UTF-8, CR LF as LF
		std::string why;   // kUnreadable: what stopped it, in plain words

		[[nodiscard]] bool Unreadable() const noexcept { return state == State::kUnreadable; }
	};

	namespace Detail
	{
		enum class Order
		{
			kNone,
			kLittle,
			kBig
		};

		// UTF-16 by its mark; with no mark, by where its zero bytes fall: a settings file is mostly ASCII, so in UTF-16 at least half
		// of its units carry a zero byte, always on the same side. A stray zero in UTF-8 text is not that, and the file is no text
		[[nodiscard]] inline Order WideOrder(std::string_view a_bytes) noexcept
		{
			if (a_bytes.starts_with("\xFF\xFE")) {
				return Order::kLittle;
			}
			if (a_bytes.starts_with("\xFE\xFF")) {
				return Order::kBig;
			}
			if (a_bytes.find('\0') == std::string_view::npos || a_bytes.size() % 2 != 0) {
				return Order::kNone;
			}
			std::size_t evenZero = 0, oddZero = 0;
			for (std::size_t i = 0; i < a_bytes.size(); ++i) {
				if (a_bytes[i] == '\0') {
					++(i % 2 == 0 ? evenZero : oddZero);
				}
			}
			const std::size_t half = a_bytes.size() / 4;  // half of the units
			if (oddZero >= half && evenZero == 0) {
				return Order::kLittle;
			}
			if (evenZero >= half && oddZero == 0) {
				return Order::kBig;
			}
			return Order::kNone;
		}

		inline void PutUtf8(std::string& a_out, char32_t a_c)
		{
			if (a_c < 0x80) {
				a_out.push_back(static_cast<char>(a_c));
			} else if (a_c < 0x800) {
				a_out.push_back(static_cast<char>(0xC0 | (a_c >> 6)));
				a_out.push_back(static_cast<char>(0x80 | (a_c & 0x3F)));
			} else if (a_c < 0x10000) {
				a_out.push_back(static_cast<char>(0xE0 | (a_c >> 12)));
				a_out.push_back(static_cast<char>(0x80 | ((a_c >> 6) & 0x3F)));
				a_out.push_back(static_cast<char>(0x80 | (a_c & 0x3F)));
			} else {
				a_out.push_back(static_cast<char>(0xF0 | (a_c >> 18)));
				a_out.push_back(static_cast<char>(0x80 | ((a_c >> 12) & 0x3F)));
				a_out.push_back(static_cast<char>(0x80 | ((a_c >> 6) & 0x3F)));
				a_out.push_back(static_cast<char>(0x80 | (a_c & 0x3F)));
			}
		}

		// UTF-16 into UTF-8, its mark left out; nothing when a pair is broken (a half surrogate, an odd last byte): such a file is
		// damaged, and a save must not write over what is left of it
		[[nodiscard]] inline std::optional<std::string> FromWide(std::string_view a_bytes, Order a_order)
		{
			if (a_bytes.size() % 2 != 0) {
				return std::nullopt;
			}
			const auto unit = [&](std::size_t a_at) {
				const auto lo = static_cast<unsigned char>(a_bytes[a_at + (a_order == Order::kLittle ? 0 : 1)]);
				const auto hi = static_cast<unsigned char>(a_bytes[a_at + (a_order == Order::kLittle ? 1 : 0)]);
				return static_cast<char16_t>(lo | (hi << 8));
			};
			std::string out;
			out.reserve(a_bytes.size() / 2);
			std::size_t at = 0;
			if (a_bytes.size() >= 2 && unit(0) == 0xFEFF) {
				at = 2;
			}
			for (; at < a_bytes.size(); at += 2) {
				const char16_t c = unit(at);
				if (c >= 0xD800 && c <= 0xDBFF) {
					if (at + 3 >= a_bytes.size()) {
						return std::nullopt;
					}
					const char16_t low = unit(at + 2);
					if (low < 0xDC00 || low > 0xDFFF) {
						return std::nullopt;
					}
					PutUtf8(out, 0x10000 + ((static_cast<char32_t>(c) - 0xD800) << 10) + (static_cast<char32_t>(low) - 0xDC00));
					at += 2;
				} else if (c >= 0xDC00 && c <= 0xDFFF) {
					return std::nullopt;
				} else {
					PutUtf8(out, c);
				}
			}
			return out;
		}
	}

	// what the bytes of a file that was read whole come to: UTF-8 or UTF-16 text is read; anything else is said to be unreadable
	[[nodiscard]] inline Read Judge(std::string&& a_text)
	{
		try {
			std::string text;
			if (const auto order = Detail::WideOrder(a_text); order != Detail::Order::kNone) {
				auto wide = Detail::FromWide(a_text, order);
				if (!wide) {
					return { State::kUnreadable, {}, "it is saved as UTF-16 (\"Unicode\") and part of it is damaged" };
				}
				text = std::move(*wide);
			} else if (a_text.find('\0') != std::string::npos) {
				return { State::kUnreadable, {}, "it holds bytes that are not text" };
			} else {
				text = std::move(a_text);
			}
			std::string out;
			out.reserve(text.size());
			for (std::size_t i = 0; i < text.size(); ++i) {
				if (text[i] != '\r' || i + 1 >= text.size() || text[i + 1] != '\n') {
					out.push_back(text[i]);
				}
			}
			return { State::kRead, std::move(out), {} };
		} catch (const std::bad_alloc&) {
			return { State::kUnreadable, {}, "there was not enough memory to read it" };
		} catch (const std::length_error&) {
			return { State::kUnreadable, {}, "there was not enough memory to read it" };
		}
	}

	[[nodiscard]] inline Read Whole(const std::filesystem::path& a_path)
	{
		std::error_code ec;
		const bool      there = std::filesystem::exists(a_path, ec);
		if (!there && !ec) {
			return {};
		}
		// a file that cannot even be looked at counts as there: an error must never let a save write over it
		if (ec) {
			return { State::kUnreadable, {}, "it could not be looked at" };
		}
		const auto size = std::filesystem::file_size(a_path, ec);
		if (ec) {
			return { State::kUnreadable, {}, "its size could not be read" };
		}
		std::ifstream in(a_path, std::ios::binary);
		if (!in) {
			return { State::kUnreadable, {}, "it could not be opened (another program may hold it)" };
		}
		std::string text;
		try {
			text.resize(static_cast<std::size_t>(size));
		} catch (const std::bad_alloc&) {
			return { State::kUnreadable, {}, "there was not enough memory to read it" };
		} catch (const std::length_error&) {
			return { State::kUnreadable, {}, "there was not enough memory to read it" };
		}
		in.read(text.data(), static_cast<std::streamsize>(size));
		if (in.gcount() != static_cast<std::streamsize>(size)) {
			return { State::kUnreadable, {}, "it stopped part way" };
		}
		// a file that grew after its size was read (another program writing it) is not whole yet
		if (in.peek() != std::char_traits<char>::eof()) {
			return { State::kUnreadable, {}, "it was being written while it was read" };
		}
		return Judge(std::move(text));
	}
}
