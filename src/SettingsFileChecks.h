// Shared by our plugins (the master: Tools\Shared Plugin Code\SettingsFileChecks.h): SettingsFile's off-game checks
// GPL-3.0-or-later; see each plugin's LICENSE.txt.

#pragma once

#include "SettingsFile.h"

#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <system_error>

namespace SettingsFileChecks
{
	using Check = void (*)(bool a_ok, const char* a_what, int a_line);

	inline constexpr int kCount = 23;

#define SETTINGSFILE_CHECK(x) a_check((x), #x, __LINE__)

	inline void Run(Check a_check)
	{
		using SettingsFile::State;
		// UTF-16 is read as text, by either mark or with none; its mark is left out
		SETTINGSFILE_CHECK(SettingsFile::Judge(std::string("\xFF\xFE[\0S\0]\0", 8)).text == "[S]");
		SETTINGSFILE_CHECK(SettingsFile::Judge(std::string("\xFE\xFF\0[\0S\0]", 8)).text == "[S]");
		SETTINGSFILE_CHECK(SettingsFile::Judge(std::string("[\0S\0]\0\r\0\n\0A\0=\0"
														   "1\0",
												   16))
							   .text == "[S]\nA=1");
		// with no mark, a letter whose low byte is zero (U+0100) puts one zero on the other side and the file is still read
		SETTINGSFILE_CHECK(SettingsFile::Judge(std::string("A\0=\0"
														   "1\0;\0\0\x01",
												   10))
							   .text == "A=1;\xC4\x80");
		// a broken pair (a lone high surrogate) is a damaged file, and a stray zero in UTF-8 is no text: both unreadable
		SETTINGSFILE_CHECK(SettingsFile::Judge(std::string("\xFF\xFE[\0\x00\xD8", 6)).Unreadable());
		SETTINGSFILE_CHECK(SettingsFile::Judge(std::string("[S]\nA=1\0", 8)).Unreadable());
		// a UTF-8 mark is read; a letter past ASCII and a pair past the first plane come out as UTF-8
		SETTINGSFILE_CHECK(SettingsFile::Judge("\xEF\xBB\xBF[S]\nA=1").state == State::kRead);
		SETTINGSFILE_CHECK(SettingsFile::Judge(std::string("\xFF\xFE\xE9\0", 4)).text == "\xC3\xA9");
		SETTINGSFILE_CHECK(SettingsFile::Judge(std::string("\xFF\xFE\x3D\xD8\x00\xDE", 6)).text == "\xF0\x9F\x98\x80");
		// CR LF reads as LF; a lone CR stays
		SETTINGSFILE_CHECK(SettingsFile::Judge("[S]\r\nA=1\r\nB=2\r").text == "[S]\nA=1\nB=2\r");
		SETTINGSFILE_CHECK(SettingsFile::Judge("").state == State::kRead && SettingsFile::Judge("").text.empty());
		// a zero unit inside UTF-16 is no text; bytes that are not UTF-8 are the old 8-bit Windows text, read into UTF-8; UTF-8 stays
		SETTINGSFILE_CHECK(SettingsFile::Judge(std::string("\xFF\xFE"
														   "A\0\0\0",
												   6))
				.Unreadable());
		SETTINGSFILE_CHECK(SettingsFile::Judge("A=\xE9").text == "A=\xC3\xA9");
		SETTINGSFILE_CHECK(SettingsFile::Judge("A=\xC3\xA9").text == "A=\xC3\xA9");
		SETTINGSFILE_CHECK(SettingsFile::Judge("A=\xC3").text == "A=\xC3\x83");
		// the 8-bit text is Windows-1252: 0x80 is the euro sign, an unused byte (0x81) keeps its code point; a UTF-8 mark on bytes
		// that are not UTF-8 is a damaged file, never read as 8-bit text
		SETTINGSFILE_CHECK(SettingsFile::Judge("A=\x80").text == "A=\xE2\x82\xAC");
		SETTINGSFILE_CHECK(SettingsFile::Judge("A=\x81\xE9").text == "A=\xC2\x81\xC3\xA9");
		SETTINGSFILE_CHECK(SettingsFile::Judge("\xEF\xBB\xBF[S]\n; \xC3").Unreadable());
		// on the disk: no file is absent, never unreadable; a file is read whole, UTF-16 too, at any size; a folder in its place is
		// unreadable. A folder this run made itself, so two runs at once never share or remove each other's files
		std::filesystem::path folder;
		std::error_code       ec;
		std::random_device    seed;
		for (int i = 0; i < 100 && folder.empty(); ++i) {
			const auto      tryFolder = std::filesystem::temp_directory_path() / ("settings file checks " + std::to_string(seed()));
			std::error_code made;
			if (std::filesystem::create_directory(tryFolder, made)) {
				folder = tryFolder;
			}
		}
		if (folder.empty()) {
			SETTINGSFILE_CHECK(!folder.empty());
			return;
		}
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
		SETTINGSFILE_CHECK(SettingsFile::Whole(folder / "wide.ini").text == "[S]");
		std::filesystem::create_directories(folder / "a folder.ini", ec);
		SETTINGSFILE_CHECK(SettingsFile::Whole(folder / "a folder.ini").Unreadable());
		const std::string big(std::size_t{ 3 } << 20, 'a');
		{
			std::ofstream out(folder / "big.ini", std::ios::binary);
			out << big;
		}
		const auto bigRead = SettingsFile::Whole(folder / "big.ini");
		SETTINGSFILE_CHECK(bigRead.state == State::kRead && bigRead.text == big);
		std::filesystem::remove_all(folder, ec);
	}

#undef SETTINGSFILE_CHECK
}
