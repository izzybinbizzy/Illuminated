// Shared by our plugins (the master: Tools\Shared Plugin Code\SettingsFileChecks.h): SettingsFile's off-game checks
// GPL-3.0-or-later; see each plugin's LICENSE.txt.

#pragma once

#include "SettingsFile.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

namespace SettingsFileChecks
{
	using Check = void (*)(bool a_ok, const char* a_what, int a_line);

	inline constexpr int kCount = 11;

#define SETTINGSFILE_CHECK(x) a_check((x), #x, __LINE__)

	inline void Run(Check a_check)
	{
		using SettingsFile::State;
		// UTF-16 by either mark, or a zero byte, is a file that could not be read; plain text and a UTF-8 mark are read
		SETTINGSFILE_CHECK(SettingsFile::Judge(std::string("\xFF\xFE[\0S\0", 6)).Unreadable());
		SETTINGSFILE_CHECK(SettingsFile::Judge(std::string("\xFE\xFF\0[", 4)).Unreadable());
		SETTINGSFILE_CHECK(SettingsFile::Judge(std::string("[S]\nA=1\0", 8)).Unreadable());
		SETTINGSFILE_CHECK(SettingsFile::Judge("\xEF\xBB\xBF[S]\nA=1").state == State::kRead);
		// CR LF reads as LF; a lone CR stays
		SETTINGSFILE_CHECK(SettingsFile::Judge("[S]\r\nA=1\r\nB=2\r").text == "[S]\nA=1\nB=2\r");
		SETTINGSFILE_CHECK(SettingsFile::Judge("").state == State::kRead && SettingsFile::Judge("").text.empty());
		// on the disk: no file is absent, never unreadable; a file is read whole; a folder in its place is unreadable
		const auto      folder = std::filesystem::temp_directory_path() / "settings file checks";
		std::error_code ec;
		std::filesystem::remove_all(folder, ec);
		std::filesystem::create_directories(folder, ec);
		SETTINGSFILE_CHECK(SettingsFile::Whole(folder / "none.ini").state == State::kAbsent);
		{
			std::ofstream out(folder / "plain.ini", std::ios::binary);
			out << "[Settings]\r\nA=1\r\n";
		}
		const auto plain = SettingsFile::Whole(folder / "plain.ini");
		SETTINGSFILE_CHECK(plain.state == State::kRead && plain.text == "[Settings]\nA=1\n");
		{
			std::ofstream out(folder / "wide.ini", std::ios::binary);
			out.write("\xFF\xFE[\0S\0]\0", 8);
		}
		SETTINGSFILE_CHECK(SettingsFile::Whole(folder / "wide.ini").Unreadable());
		std::filesystem::create_directories(folder / "a folder.ini", ec);
		SETTINGSFILE_CHECK(SettingsFile::Whole(folder / "a folder.ini").Unreadable());
		{
			std::ofstream out(folder / "big.ini", std::ios::binary);
			out << std::string(static_cast<std::size_t>(SettingsFile::kMostBytes) + 1, 'a');
		}
		SETTINGSFILE_CHECK(SettingsFile::Whole(folder / "big.ini").Unreadable());
		std::filesystem::remove_all(folder, ec);
	}

#undef SETTINGSFILE_CHECK
}
