// Translation of the settings pages - the parts that need no game (shared by izzydoingit's SKSE plugins; master: Tools\Shared Plugin Code)
// Copyright (C) 2026 izzydoingit. GPL-3.0-or-later.
//
// The menu reads the standard Skyrim translation files (Translation.h does the game side). Here what the off-game tests reach: the
// placeholders a line carries and the check that lets a translation stand for its English line (a translation whose placeholders -
// %d, %s, %.0f ... or {} - differ would print garbage or crash, so it is not used), a line's key in the file (translationfiles.py
// makes the same sum), the file's written newline, and Fill.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace TranslationText
{
	// the printf conversions (%% excluded) and the {} fields of a line, in order. A '*' width or precision belongs to its
	// conversion ("%*s" is not "%s" - it takes one more argument). a_format: the line is printed through printf, so the
	// space and ' flags count too ("% d" takes an argument there); otherwise "100% is" stays plain text.
	inline std::vector<std::string> Placeholders(std::string_view a_s, bool a_format = false)
	{
		const std::string_view   flags = a_format ? std::string_view("-+#0123456789.lhzjtLIw* '") : std::string_view("-+#0123456789.lhzjtLIw*");
		std::vector<std::string> out;
		for (std::size_t i = 0; i < a_s.size(); ++i) {
			if (a_s[i] == '%') {
				if (i + 1 < a_s.size() && a_s[i + 1] == '%') {
					++i;
					continue;
				}
				// a conversion is flags/width/length then one conversion letter - MSVC's own %S, %C, %Z and its I, I32,
				// I64 and w sizes included ("%I64u" is one conversion, not "%I" and text)
				std::size_t j = i + 1;
				while (j < a_s.size() && flags.find(a_s[j]) != std::string_view::npos) {
					++j;
				}
				const bool known = j < a_s.size() && std::string_view("diouxXeEfFgGaAcspnSCZ").find(a_s[j]) != std::string_view::npos;
				// printf reads ANY '%' as a conversion: one it does not know (a translated "50 % r") or a '%' at the very
				// end counts too, so it never matches the English and never reaches printf
				if (known || a_format) {
					out.emplace_back(a_s.substr(i, j - i + 1));
					i = j;
				}
			} else if (a_s[i] == '{' && i + 1 < a_s.size() && a_s[i + 1] == '}') {
				// only an exact {} is a field (Fill fills nothing else); any other brace is text ("{profil}" in a translation)
				out.emplace_back("{}");
				++i;
			}
		}
		return out;
	}

	// how a line reaches the screen: as plain text (a "%s" argument), as a printf format, or not said - then a line with a
	// conversion or a "%%" counts as a format ("% d", a space flag alone, is read as text there; a caller that prints it says so)
	enum class Shown
	{
		kGuess,
		kText,
		kPrintf
	};

	// whether a digit ends at a_at: 0-9, or an Arabic, Persian, Hindi, Bengali, Thai or full-width one, by its UTF-8 bytes
	[[nodiscard]] inline bool DigitEnds(std::string_view a_s, std::size_t a_at)
	{
		const auto at = [&](std::size_t a_back) { return a_at >= a_back ? static_cast<unsigned char>(a_s[a_at - a_back]) : static_cast<unsigned char>(0); };
		const auto in = [c = at(0)](unsigned char a_lo) { return c >= a_lo && c <= a_lo + 9; };
		const bool two = (at(1) == 0xD9 && in(0xA0)) || (at(1) == 0xDB && in(0xB0));
		const bool three = (at(2) == 0xE0 && ((at(1) == 0xA5 && in(0xA6)) || (at(1) == 0xA7 && in(0xA6)) || (at(1) == 0xB9 && in(0x90)))) ||
		                   (at(2) == 0xEF && at(1) == 0xBC && in(0x90));
		return in('0') || two || three;
	}

	// whether the % at a_at stands before its number, as Turkish writes a percentage ("%100", with its suffix "%100'e"): whole digits of any
	// script DigitEnds knows and then the text's end, a space or a sign no conversion goes on with ("%100s" and "%100.5f" do; an apostrophe
	// is a flag, which stands before a width and never behind it)
	[[nodiscard]] inline bool PercentBefore(std::string_view a_s, std::size_t a_at)
	{
		// how many bytes the digit at a_from takes, 0 when none stands there
		const auto digit = [&a_s](std::size_t a_from) {
			const auto  byte = [&](std::size_t a_i) { return a_i < a_s.size() ? static_cast<unsigned char>(a_s[a_i]) : static_cast<unsigned char>(0); };
			std::size_t bytes = 1;  // as its first byte says
			if (byte(a_from) >= 0x80) {
				bytes = byte(a_from) < 0xE0 ? 2 : 3;
			}
			const bool whole = a_from + bytes <= a_s.size() && (bytes == 1 || byte(a_from + bytes - 1) >= 0x80);
			return whole && DigitEnds(a_s.substr(a_from, bytes), bytes - 1) ? bytes : std::size_t{ 0 };
		};
		std::size_t end = a_at + 1;
		while (const auto bytes = digit(end)) {
			end += bytes;
		}
		if (end == a_at + 1) {
			return false;
		}
		const char next = end < a_s.size() ? a_s[end] : ' ';
		const char after = end + 1 < a_s.size() ? a_s[end + 1] : ' ';
		if (next == '\'') {
			return (after >= 'a' && after <= 'z') || static_cast<unsigned char>(after) >= 0x80;
		}
		return (next != '.' || after == ' ' || after == '\r' || after == '\n') && (std::string_view(" )]},.;:!?\"\n\r\t").find(next) != std::string_view::npos || static_cast<unsigned char>(next) >= 0x80);
	}

	// a_s without its percentages ("100%", "0 %.", "[100 %]", "%100", "100%-"): a percent sign after a number, with no letter or sign of a
	// conversion right behind it, or one right before its number
	inline std::string NoPercentages(std::string_view a_s)
	{
		std::string out;
		bool        number = false;  // a digit, with nothing but spaces since
		for (std::size_t i = 0; i < a_s.size(); ++i) {
			const char c = a_s[i];
			const char next = i + 1 < a_s.size() ? a_s[i + 1] : ' ';
			const char after = i + 2 < a_s.size() ? a_s[i + 2] : ' ';
			// a dash behind it starts a conversion only when one follows ("%-5d"); at the end of the text or a line or before a space it is a dash
			const bool ends = std::string_view(" )]},.;:!?\"\n\r\t").find(next) != std::string_view::npos || static_cast<unsigned char>(next) >= 0x80 || (next == '-' && (after == ' ' || after == '\r' || after == '\n'));
			if (c == '%' && number && ends) {
				number = false;
				continue;
			}
			if (c == '%' && PercentBefore(a_s, i)) {
				continue;
			}
			// a no-break space (its UTF-8 bytes) counts as a space
			number = DigitEnds(a_s, i) || (number && (c == ' ' || c == '\xC2' || c == '\xA0' || c == '\xE2' || c == '\x80' || c == '\xAF'));
			out += c;
		}
		return out;
	}

	// a translation stands for its English line only when it says something else with the same placeholders; a line printed
	// through printf has both sides read by printf's own rules
	[[nodiscard]] inline bool Usable(std::string_view a_english, std::string_view a_translated, Shown a_shown = Shown::kGuess)
	{
		if (a_translated.empty() || a_translated == a_english) {
			return false;
		}
		const auto lenient = Placeholders(a_english);
		const bool format = a_shown == Shown::kPrintf ||
		                    (a_shown == Shown::kGuess && (a_english.find("%%") != std::string_view::npos ||
															 std::ranges::any_of(lenient, [](const std::string& a_p) { return a_p.starts_with('%'); })));
		if (!format) {
			// a plain line is shown as text, never printed through printf: only its {} fields must match. Unsure how the caller shows it
			// (kGuess), a translation that brings a conversion of its own (%s, %d) is refused: its English may be a printf line this scan
			// reads as plain ("% d", a space flag), and a conversion with no argument behind it reads garbage. Shown as text, a % is text
			// an English line with a percentage is text (printed through printf it would write "%%"), so a percentage in either is text too
			const auto plainEnglish = NoPercentages(a_english);
			const bool percentage = plainEnglish.size() != a_english.size();
			const auto plainTranslated = percentage ? NoPercentages(a_translated) : std::string(a_translated);
			const auto translated = Placeholders(plainTranslated);
			// read by printf's own rules for that refusal ("% d" is a conversion there, the space flag): as many as the English has
			// the same conversions in the same order, not only as many: "% f" for "% d" would hand printf the wrong type
			const auto conversions = [](std::string_view a_s) {
				auto all = Placeholders(a_s, true);
				std::erase_if(all, [](const std::string& a_p) { return !a_p.starts_with('%'); });
				return all;
			};
			if (a_shown == Shown::kGuess &&
				(conversions(plainTranslated) != conversions(plainEnglish) ||
					std::ranges::any_of(translated, [](const std::string& a_p) { return a_p.starts_with('%'); }))) {
				return false;
			}
			const auto fields = [](std::vector<std::string> a_all) {
				std::erase_if(a_all, [](const std::string& a_p) { return a_p.starts_with('%'); });
				return a_all;
			};
			return fields(lenient) == fields(translated);
		}
		return Placeholders(a_english, format) == Placeholders(a_translated, format);
	}

	// a line's key in the standard translation file: "$<name>_" and the FNV-1a 32-bit hash of its English text (UTF-8 bytes) in 8
	// hex digits - one short key whatever the line's length, so a line and its translation fit the 510 characters the game's reader
	// takes. translationfiles.py makes the same sum
	[[nodiscard]] inline std::string KeyOf(std::string_view a_name, std::string_view a_english)
	{
		std::uint32_t h = 0x811C9DC5u;
		for (const char c : a_english) {
			h = (h ^ static_cast<unsigned char>(c)) * 0x01000193u;
		}
		char hex[9]{};
		std::snprintf(hex, sizeof(hex), "%08X", static_cast<unsigned int>(h));
		return "$" + std::string(a_name) + "_" + hex;
	}

	// a line of the file holds no line break: the file writes one as \n, read back here
	[[nodiscard]] inline std::string Unescape(std::string_view a_text)
	{
		std::string out;
		out.reserve(a_text.size());
		for (std::size_t i = 0; i < a_text.size(); ++i) {
			if (a_text[i] == '\\' && i + 1 < a_text.size() && a_text[i + 1] == 'n') {
				out += '\n';
				++i;
			} else {
				out += a_text[i];
			}
		}
		return out;
	}

	// a menu page or section name as SKSE Menu Framework reads it: an unescaped '/' there splits a path, so a slash the translation brings
	// is marked with a backslash (its header's rule; any other backslash is a plain character to it, version 3's MenuPath.cpp Parse); an
	// English name with a slash of its own means a folder on purpose and stays as it is
	[[nodiscard]] inline std::string MenuName(std::string_view a_english, std::string_view a_shown)
	{
		// SKSE Menu Framework 2 prints the name as a printf format (3 does not): one that brings a percent sign is not used
		if (a_shown.find('%') != std::string_view::npos && a_english.find('%') == std::string_view::npos) {
			return MenuName(a_english, a_english);
		}
		if (a_english.find('/') != std::string_view::npos) {
			// a path on purpose: its levels are the English's - a translation that would add or lose one is not used
			// only the separators the framework splits on: "\/" is a slash in a name. -1: an empty part, a name it refuses whole
			const auto levels = [](std::string_view a_s) -> std::ptrdiff_t {
				std::ptrdiff_t n = 0;
				bool           empty = true;
				for (std::size_t i = 0; i < a_s.size(); ++i) {
					if (a_s[i] != '/') {
						i += a_s[i] == '\\' && i + 1 < a_s.size() && a_s[i + 1] == '/' ? 1u : 0u;
						empty = false;
					} else if (empty) {
						return -1;
					} else {
						++n;
						empty = true;
					}
				}
				return empty ? -1 : n;
			};
			return std::string(levels(a_shown) == levels(a_english) ? a_shown : a_english);
		}
		std::string out;
		out.reserve(a_shown.size());
		for (const char c : a_shown) {
			if (c == '/') {
				out += '\\';
			}
			out += c;
		}
		return out;
	}

	// a (translated) line's {} filled in order with the given words - never std::format on a translated line, where a stray
	// brace would throw. Usable already refused a translation whose {} count differs from its English.
	inline std::string Fill(std::string_view a_line, std::string_view a_one, std::string_view a_two = {})
	{
		std::string out;
		int         n = 0;
		for (std::size_t i = 0; i < a_line.size(); ++i) {
			if (a_line[i] == '{' && i + 1 < a_line.size() && a_line[i + 1] == '}') {
				out += n++ == 0 ? a_one : a_two;
				++i;
			} else {
				out += a_line[i];
			}
		}
		return out;
	}
}
