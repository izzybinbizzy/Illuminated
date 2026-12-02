// Shared by our plugins (the master: Tools\Shared Plugin Code\SettingsFile.h)
// GPL-3.0-or-later; see each plugin's LICENSE.txt.
//
// A settings file read whole, or said to be unreadable - never taken for "no file". A file that is there but locked or cut short
// used to read as no settings at all, and the next save wrote the defaults over the player's file (the plugin framework, section 3).
// A file saved as UTF-16 (Notepad's "Unicode") is text like any other: it is turned into UTF-8 and read, and the next save writes
// it as UTF-8 with every value kept; so is one in the old 8-bit Windows text (Notepad's "ANSI", read as Windows-1252). A file marked
// as UTF-8 that is not whole UTF-8 is damaged and unreadable. A file of any size is read; when the memory for it cannot be had, that
// is the reason given.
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
		State            state{ State::kAbsent };
		std::string      text;  // kRead: the file as UTF-8, CR LF as LF
		std::string_view why;   // kUnreadable: what stopped it, in plain words (a fixed text, so giving it needs no memory)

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
		// of its units carry a zero byte, nearly all on the same side (a letter such as U+0100 puts one on the other side). A stray
		// zero in UTF-8 text is not that, and the file is no text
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
			// the other side's zeros at most a quarter of this side's: a few such letters, never a byte stream's even spread
			if (oddZero >= half && evenZero * 4 <= oddZero) {
				return Order::kLittle;
			}
			if (evenZero >= half && oddZero * 4 <= evenZero) {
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

		// whole UTF-8 sequences only: no stray continuation byte, no cut sequence, no overlong form, no surrogate, nothing past U+10FFFF
		[[nodiscard]] inline bool IsUtf8(std::string_view a_text) noexcept
		{
			std::size_t i = 0;
			while (i < a_text.size()) {
				const auto  c = static_cast<unsigned char>(a_text[i]);
				std::size_t n = 0;
				char32_t    cp = 0;
				if (c < 0x80) {
					++i;
					continue;
				} else if ((c & 0xE0) == 0xC0) {
					n = 1;
					cp = c & 0x1F;
				} else if ((c & 0xF0) == 0xE0) {
					n = 2;
					cp = c & 0x0F;
				} else if ((c & 0xF8) == 0xF0) {
					n = 3;
					cp = c & 0x07;
				} else {
					return false;
				}
				if (i + n >= a_text.size()) {
					return false;
				}
				for (std::size_t k = 1; k <= n; ++k) {
					const auto b = static_cast<unsigned char>(a_text[i + k]);
					if ((b & 0xC0) != 0x80) {
						return false;
					}
					cp = (cp << 6) | (b & 0x3F);
				}
				constexpr char32_t kLeast[4] = { 0, 0x80, 0x800, 0x10000 };
				if (cp < kLeast[n] || (cp >= 0xD800 && cp <= 0xDFFF) || cp > 0x10FFFF) {
					return false;
				}
				i += n + 1;
			}
			return true;
		}

		// the old 8-bit Windows text (Windows-1252, Notepad's "ANSI" on a Western Windows) into UTF-8: 0x80-0x9F are its own letters
		// (the euro sign, curly quotes ...), the five it leaves unused keep their code point as Windows' own conversion does, every
		// other byte is its own code point
		[[nodiscard]] inline std::string FromAnsi(std::string_view a_bytes)
		{
			constexpr char16_t k80To9F[32]{ 0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039,
				0x0152, 0x008D, 0x017D, 0x008F, 0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A,
				0x0153, 0x009D, 0x017E, 0x0178 };
			std::string        out;
			out.reserve(a_bytes.size() + a_bytes.size() / 8);
			for (const char ch : a_bytes) {
				const auto b = static_cast<unsigned char>(ch);
				PutUtf8(out, b >= 0x80 && b <= 0x9F ? static_cast<char32_t>(k80To9F[b - 0x80]) : static_cast<char32_t>(b));
			}
			return out;
		}
	}

	// what the bytes of a file that was read whole come to: UTF-8 or UTF-16 text is read, and a file in the old 8-bit Windows text
	// (an accented letter Notepad saved as "ANSI") is read as that text, so the text handed on is always UTF-8; anything else is said to
	// be unreadable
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
				// a zero unit in UTF-16 is no text either, as a zero byte is not in UTF-8 below
				if (text.find('\0') != std::string::npos) {
					return { State::kUnreadable, {}, "it holds bytes that are not text" };
				}
			} else if (a_text.find('\0') != std::string::npos) {
				return { State::kUnreadable, {}, "it holds bytes that are not text" };
			} else if (Detail::IsUtf8(a_text)) {
				text = std::move(a_text);
			} else if (a_text.starts_with("\xEF\xBB\xBF")) {
				// marked as UTF-8 and not whole UTF-8: damaged, never taken for the old 8-bit text (its mark would turn into letters)
				return { State::kUnreadable, {}, "it is saved as UTF-8 and part of it is damaged" };
			} else {
				text = Detail::FromAnsi(a_text);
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
