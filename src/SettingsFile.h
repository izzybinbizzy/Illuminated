// Shared by our plugins (the master: Tools\Shared Plugin Code\SettingsFile.h)
// GPL-3.0-or-later; see each plugin's LICENSE.txt.
//
// A settings file read whole, or said to be unreadable - never taken for "no file". A file that is there but locked, saved as
// UTF-16 (Notepad's "Unicode"), too big or cut short used to read as no settings at all, and the next save wrote the defaults over
// the player's file (the plugin framework, section 3). A plugin that gets kUnreadable says so once and does not save that session.
// Game-free, tested off the game (SettingsFileChecks.h).

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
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
		std::string text;  // kRead: the file, CR LF as LF
		std::string why;   // kUnreadable: what stopped it, in plain words

		[[nodiscard]] bool Unreadable() const noexcept { return state == State::kUnreadable; }
	};

	// no settings file of ours comes near this; a bigger one is not ours to read or replace
	inline constexpr std::uintmax_t kMostBytes = std::uintmax_t{ 1 } << 20;

	// text saved as UTF-16 reads as no line at all: told apart by its mark or a zero byte, which no UTF-8 settings file holds
	[[nodiscard]] inline bool Wide(std::string_view a_text) noexcept
	{
		return a_text.starts_with("\xFF\xFE") || a_text.starts_with("\xFE\xFF") || a_text.find('\0') != std::string_view::npos;
	}

	// what the bytes of a file that was read whole come to
	[[nodiscard]] inline Read Judge(std::string&& a_text)
	{
		if (Wide(a_text)) {
			return { State::kUnreadable, {}, "it is saved as UTF-16 (\"Unicode\"); save it as UTF-8 to have it read" };
		}
		std::string out;
		out.reserve(a_text.size());
		for (std::size_t i = 0; i < a_text.size(); ++i) {
			if (a_text[i] != '\r' || i + 1 >= a_text.size() || a_text[i + 1] != '\n') {
				out.push_back(a_text[i]);
			}
		}
		return { State::kRead, std::move(out), {} };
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
		if (size > kMostBytes) {
			return { State::kUnreadable, {}, "it is larger than any settings file of this mod" };
		}
		std::ifstream in(a_path, std::ios::binary);
		if (!in) {
			return { State::kUnreadable, {}, "it could not be opened (another program may hold it)" };
		}
		std::string text(static_cast<std::size_t>(size), '\0');
		in.read(text.data(), static_cast<std::streamsize>(size));
		if (in.gcount() != static_cast<std::streamsize>(size)) {
			return { State::kUnreadable, {}, "it stopped part way" };
		}
		return Judge(std::move(text));
	}
}
