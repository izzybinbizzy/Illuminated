// Shared by our plugins (the master: Tools\Shared Plugin Code\SettingsFileChecks.h): SettingsFile's off-game checks
// GPL-3.0-or-later; see each plugin's LICENSE.txt.

#pragma once

#include "SettingsFile.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>

namespace SettingsFileChecks
{
	using Check = void (*)(bool a_ok, const char* a_what, int a_line);

	inline constexpr int kCount = 82;

	// text as UTF-16 with no mark, in either byte order
	[[nodiscard]] inline std::string Wide(std::u16string_view a_text, bool a_big)
	{
		std::string out;
		for (const char16_t c : a_text) {
			const char lo = static_cast<char>(c & 0xFF), hi = static_cast<char>(c >> 8);
			out += a_big ? hi : lo;
			out += a_big ? lo : hi;
		}
		return out;
	}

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
		// one stray zero in a short file is no UTF-16: never read as text that a save could replace
		SETTINGSFILE_CHECK(SettingsFile::Judge(std::string(";ab\0", 4)).state != State::kRead);
		// one short line as UTF-16 with no mark and no end of line, in either byte order, is read
		SETTINGSFILE_CHECK(SettingsFile::Judge(std::string("A\0=\0"
														   "1\0",
												   6))
							   .text == "A=1");
		SETTINGSFILE_CHECK(SettingsFile::Judge(std::string("\0A\0=\0"
														   "1",
												   6))
							   .text == "A=1");
		// a section's header alone, the same two ways
		SETTINGSFILE_CHECK(SettingsFile::Judge(std::string("[\0S\0]\0", 6)).text == "[S]");
		SETTINGSFILE_CHECK(SettingsFile::Judge(std::string("\0[\0S\0]", 6)).text == "[S]");
		// ... and a note alone
		SETTINGSFILE_CHECK(SettingsFile::Judge(std::string(";\0x\0\n\0", 6)).text == ";x\n");
		SETTINGSFILE_CHECK(SettingsFile::Judge(std::string("\0#\0x", 4)).text == "#x");
		// ... also in letters past ASCII, where only its mark and its end of line carry a zero byte
		SETTINGSFILE_CHECK(SettingsFile::Judge(std::string(";\0\x60\x4F\x7D\x59\n\0", 8)).text == ";\xE4\xBD\xA0\xE5\xA5\xBD\n");
		SETTINGSFILE_CHECK(SettingsFile::Judge(std::string("\0#\x4F\x60\x59\x7D\0\n", 8)).text == "#\xE4\xBD\xA0\xE5\xA5\xBD\n");
		// ... with an = in it
		SETTINGSFILE_CHECK(SettingsFile::Judge(std::string(";\0\x60\x4F=\0\x7D\x59\n\0", 10)).text == ";\xE4\xBD\xA0=\xE5\xA5\xBD\n");
		SETTINGSFILE_CHECK(SettingsFile::Judge(std::string("\0;\x4F\x60\0=\x59\x7D\0\n", 10)).text == ";\xE4\xBD\xA0=\xE5\xA5\xBD\n");
		// ... but an = only in a note never makes the plain settings after it UTF-16
		SETTINGSFILE_CHECK(SettingsFile::Judge(std::string(";\0x\0=\0\n\0Brightness=150\n ", 24)).Unreadable());
		SETTINGSFILE_CHECK(SettingsFile::Judge(std::string("\0;\0x\0=\0\nBrightness=150\n ", 24)).Unreadable());
		// ... but a stray zero after a UTF-8 note's mark is no UTF-16: the file is left as it is
		SETTINGSFILE_CHECK(SettingsFile::Judge(std::string(";\0note\nBrightness=150\n", 22)).Unreadable());
		// ... nor are two of them that fall on the note's mark and its line end, in a file that still holds a setting
		SETTINGSFILE_CHECK(SettingsFile::Judge(std::string(";\0abcdefgh\n\0Brightness=150\n\n", 28)).Unreadable());
		// a file of nothing but line ends and spaces, in either byte order, is an empty one; a lone space with a stray zero is not
		SETTINGSFILE_CHECK(SettingsFile::Judge(std::string("\r\0\n\0", 4)).text == "\n");
		SETTINGSFILE_CHECK(SettingsFile::Judge(std::string("\0\r\0\n\0 ", 6)).text == "\n ");
		SETTINGSFILE_CHECK(SettingsFile::Judge(std::string(" \0", 2)).Unreadable());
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
		// the 8-bit text is Windows-1252: 0x80 is the euro sign, an unused byte (0x81) keeps its code point
		SETTINGSFILE_CHECK(SettingsFile::Judge("A=\x80").text == "A=\xE2\x82\xAC");
		SETTINGSFILE_CHECK(SettingsFile::Judge("A=\x81\xE9").text == "A=\xC2\x81\xC3\xA9");
		// a UTF-8 mark on bytes that are not all UTF-8 (a Windows quote pasted into a note) is damaged: read, each such byte as U+FFFD,
		// its values used and never written over; never read as 8-bit text (its mark would turn into letters)
		const auto quoted = SettingsFile::Judge("\xEF\xBB\xBF[S]\n; \x93quoted\x94\nA=1");
		SETTINGSFILE_CHECK(quoted.Damaged() && quoted.Unreadable() && quoted.text == "\xEF\xBB\xBF[S]\n; \xEF\xBF\xBDquoted\xEF\xBF\xBD\nA=1");
		SETTINGSFILE_CHECK(SettingsFile::Judge("\xEF\xBB\xBF[S]\n; \xC3").text == "\xEF\xBB\xBF[S]\n; \xEF\xBF\xBD");
		SETTINGSFILE_CHECK(!SettingsFile::Judge("\xEF\xBB\xBF[S]\nA=\xC3\xA9").Unreadable());
		// a UTF-8 mark wins over the UTF-16 guess: its zero bytes, laid out the way UTF-16's fall, make it damaged, never UTF-16
		SETTINGSFILE_CHECK(SettingsFile::Judge(std::string("\xEF\xBB\xBF\x41\x00\x42", 6)).Unreadable());
		SETTINGSFILE_CHECK(SettingsFile::Judge(std::string("\xEF\xBB\xBF\x00\x41\x00\x3D\x00\x31\x00", 10)).Unreadable());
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
			// a program that still holds the file open for writing (an editor) does not keep it from being read
			std::ofstream held(folder / "plain.ini", std::ios::binary | std::ios::app);
			SETTINGSFILE_CHECK(held && SettingsFile::Whole(folder / "plain.ini").text == "[Settings]\nA=1\n");
		}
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
		// the cap this test holds the reader to, its own number: a limit moved in the reader fails here instead of moving the test
		constexpr std::uintmax_t kCap = std::uintmax_t{ 16 } << 20;
		SETTINGSFILE_CHECK(SettingsFile::kMostBytes == kCap);
		// exactly at the cap: read whole (with the one-byte-over case below, a limit set lower or one byte off fails)
		{
			std::ofstream     out(folder / "atcap.ini", std::ios::binary);
			const std::string block(std::size_t{ 1 } << 20, 'a');
			for (std::uintmax_t written = 0; written < kCap; written += block.size()) {
				out << block;
			}
		}
		const auto atCap = SettingsFile::Whole(folder / "atcap.ini");
		SETTINGSFILE_CHECK(atCap.state == State::kRead && atCap.text.size() == kCap);
		std::filesystem::remove(folder / "atcap.ini", ec);
		// past the cap: unreadable before anything is allocated, so it is never written over
		{
			// plain text one byte past the cap (no zero bytes, which would be refused as no text anyway): only the size can refuse it
			std::ofstream     out(folder / "huge.ini", std::ios::binary);
			const std::string block(std::size_t{ 1 } << 20, 'a');
			for (std::uintmax_t written = 0; out && written <= kCap; written += block.size()) {
				out.write(block.data(), static_cast<std::streamsize>((std::min)(static_cast<std::uintmax_t>(block.size()), kCap + 1 - written)));
			}
			out.close();
			// a fixture that could not be written is a failed check, never a throw past the cleanup below
			SETTINGSFILE_CHECK(static_cast<bool>(out));
		}
		const auto      huge = SettingsFile::Whole(folder / "huge.ini");
		std::error_code sizeError;
		const auto      hugeSize = std::filesystem::file_size(folder / "huge.ini", sizeError);
		// refused for its size and nothing else (the reader's own words for it)
		SETTINGSFILE_CHECK(!sizeError && hugeSize == kCap + 1 && huge.state == State::kUnreadable &&
						   huge.why.find("larger than 16 MB") != std::string_view::npos);
		// a text written whole: the bytes as they are, or each line end as two bytes in text mode; a folder that is not there gives the
		// failed step's cause, never 0
		const auto bytesOf = [](const std::filesystem::path& a_path) {
			std::ifstream in(a_path, std::ios::binary);
			return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
		};
		SETTINGSFILE_CHECK(SettingsFile::WriteText(folder / "lf.ini", "[S]\nA=1\n", false) == 0 && bytesOf(folder / "lf.ini") == "[S]\nA=1\n");
#ifdef _WIN32
		SETTINGSFILE_CHECK(SettingsFile::WriteText(folder / "crlf.ini", "[S]\nA=1\n", true) == 0 && bytesOf(folder / "crlf.ini") == "[S]\r\nA=1\r\n");
#else
		// text mode adds no CR outside Windows (tests/run.sh)
		SETTINGSFILE_CHECK(SettingsFile::WriteText(folder / "crlf.ini", "[S]\nA=1\n", true) == 0 && bytesOf(folder / "crlf.ini") == "[S]\nA=1\n");
#endif
		SETTINGSFILE_CHECK(SettingsFile::WriteText(folder / "no folder" / "x.ini", "A=1\n", true) != 0);
		// a text the reader would refuse is never written: past the cap it is EFBIG and no file is made
		SETTINGSFILE_CHECK(SettingsFile::WriteText(folder / "toolong.ini", std::string(static_cast<std::size_t>(kCap) + 1, 'a'), false) == EFBIG &&
						   !std::filesystem::exists(folder / "toolong.ini"));
		// over a file already there: replaced whole, and no staging file of the write is left beside it
		{
			const bool      first = SettingsFile::WriteText(folder / "again.ini", "A=1\n", false) == 0;
			const bool      second = SettingsFile::WriteText(folder / "again.ini", "B=2\n", false) == 0;
			bool            leftover = false;
			std::error_code scan;
			// walked with increment(ec): an error part way ends the walk into scan, never a throw past the checks
			for (std::filesystem::directory_iterator it(folder, scan), end; !scan && it != end; it.increment(scan)) {
				leftover = leftover || it->path().filename().wstring().starts_with(L"again.ini.writing.");
			}
			// a folder that could not be listed proves nothing about staging files: the check fails
			SETTINGSFILE_CHECK(first && second && bytesOf(folder / "again.ini") == "B=2\n" && !scan && !leftover);
		}
		// a write that must not replace (a_replace false) onto a file already there fails, and the file keeps its bytes
		SETTINGSFILE_CHECK(SettingsFile::WriteText(folder / "again.ini", "C=3\n", false, false) == EEXIST && bytesOf(folder / "again.ini") == "B=2\n");
		// its lines in order, and a broken stream throws (never read as the text's end)
		{
			auto        in = SettingsFile::Lines("A=1\nB=2");
			std::string one, two, none;
			const bool  read = std::getline(in, one) && std::getline(in, two) && !std::getline(in, none);
			SETTINGSFILE_CHECK(read && one == "A=1" && two == "B=2" && in.exceptions() == std::ios::badbit);
		}
		for (const bool bigEnd : { false, true }) {
			// UTF-16 with no mark and plain settings after it: two files joined, left as they are
			SETTINGSFILE_CHECK(SettingsFile::Judge(Wide(u"A=1\n", bigEnd) + "[Settings]\nBrightness=150\n").Unreadable());
			SETTINGSFILE_CHECK(SettingsFile::Judge(Wide(u"; \u4f60\u597d\nA=1\n", bigEnd) + "Brightness=150\n").Unreadable());
			// ... as short as they come, and the plain one first
			SETTINGSFILE_CHECK(SettingsFile::Judge(Wide(u"A=1\n", bigEnd) + "B=2\n").Unreadable());
			SETTINGSFILE_CHECK(SettingsFile::Judge("B=2\n" + Wide(u"A=1\n", bigEnd)).Unreadable());
			// a note whose letters hold the bytes of a line end and of an = sign is still a note
			SETTINGSFILE_CHECK(SettingsFile::Judge(Wide(u";\u4f60\u597d\u4f60\u597d\u4f60\u597d\u4e0a\u4e3d\u4e0a\nA=1\n", bigEnd)).text ==
							   ";\xE4\xBD\xA0\xE5\xA5\xBD\xE4\xBD\xA0\xE5\xA5\xBD\xE4\xBD\xA0\xE5\xA5\xBD\xE4\xB8\x8A\xE4\xB8\xBD\xE4\xB8\x8A\nA=1\n");
			// a note alone whose letter holds the byte of an = sign, and one behind a space or a tab
			SETTINGSFILE_CHECK(SettingsFile::Judge(Wide(u";\u4e3d\n", bigEnd)).state == State::kRead);
			SETTINGSFILE_CHECK(SettingsFile::Judge(Wide(u" ;x", bigEnd)).text == " ;x");
			SETTINGSFILE_CHECK(SettingsFile::Judge(Wide(u"\t# x", bigEnd)).text == "\t# x");
			SETTINGSFILE_CHECK(SettingsFile::Judge(Wide(u"[Settings]\nBrightness=150\n", bigEnd)).text == "[Settings]\nBrightness=150\n");
		}
		// a read that throws part way leaves its file marked unread, one that ends does not
		{
			std::atomic_bool cut{ false }, ended{ false };
			try {
				SettingsFile::Reading reading{ cut };
				throw std::bad_alloc();
			} catch (const std::bad_alloc&) {
				SettingsFile::Reading reading{ ended };
				reading.Done();
			}
			SETTINGSFILE_CHECK(cut && !ended);
		}
		// a menu's save: a file that came since a first start is kept, one the session read or wrote is replaced
		std::atomic_bool fresh{ true };
		SETTINGSFILE_CHECK(SettingsFile::Save(folder / "again.ini", "D=4\n", fresh) == EEXIST && fresh);
		SETTINGSFILE_CHECK(SettingsFile::Whole(folder / "again.ini").text == "B=2\n");
		SETTINGSFILE_CHECK(SettingsFile::Save(folder / "saved.ini", "D=4\n", fresh) == 0 && !fresh);
		SETTINGSFILE_CHECK(SettingsFile::Save(folder / "saved.ini", "E=5\n", fresh) == 0 && SettingsFile::Whole(folder / "saved.ini").text == "E=5\n");
		// the text in a stream: saved whole, and one that broke while it was written is refused, the old file kept
		std::ostringstream shown;
		shown << "F=6\n";
		SETTINGSFILE_CHECK(SettingsFile::Save(folder / "saved.ini", shown, fresh) == 0 && SettingsFile::Whole(folder / "saved.ini").text == "F=6\n");
		shown << "G=7\n";
		shown.setstate(std::ios::badbit);
		SETTINGSFILE_CHECK(SettingsFile::Save(folder / "saved.ini", shown, fresh) == ENOMEM && SettingsFile::Whole(folder / "saved.ini").text == "F=6\n");
		std::filesystem::remove_all(folder, ec);
	}

#undef SETTINGSFILE_CHECK
}
