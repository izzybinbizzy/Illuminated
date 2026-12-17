// Shared by our plugins (the master: Tools\Shared Plugin Code\SettingsFile.h)
// GPL-3.0-or-later; see each plugin's LICENSE.txt.
//
// A settings file read whole, or said to be unreadable - never taken for "no file". A file that is there but locked or cut short
// used to read as no settings at all, and the next save wrote the defaults over the player's file (the plugin framework, section 3).
// A file saved as UTF-16 (Notepad's "Unicode") is text like any other: it is turned into UTF-8 and read, and the next save writes
// it as UTF-8 with every value kept; so is one in the old 8-bit Windows text (Notepad's "ANSI", read as Windows-1252). A file marked
// as UTF-8 with bytes that are not UTF-8 (a Windows quote pasted into a note) is damaged: read, each such byte as U+FFFD, so its
// values hold, and never written over that session. A file of up to 16 MB is read (one larger is no settings file: unreadable, left
// as it is); when the memory for it cannot be had, that is the reason given. Every write goes through WriteText, which names the
// cause of a write that failed.
// A plugin that gets kUnreadable or kDamaged (Unreadable()) says so once and does not save that session. Game-free, tested off the
// game (SettingsFileChecks.h).

#pragma once

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <new>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#ifdef _WIN32
#	include <process.h>
#	include <share.h>
#else
#	include <unistd.h>
#endif

namespace SettingsFile
{
	enum class State
	{
		kAbsent,     // no file: the defaults, and a save may write one
		kRead,       // the whole file, in text
		kDamaged,    // marked as UTF-8 with bytes that are not: its text read (each such byte as U+FFFD), never written over this session
		kUnreadable  // a file is there and could not be read whole: never written over this session
	};

	struct Read
	{
		State            state{ State::kAbsent };
		std::string      text;  // kRead and kDamaged: the file as UTF-8, CR LF as LF
		std::string_view why;   // kUnreadable and kDamaged: what is wrong, in plain words (a fixed text, so giving it needs no memory)

		// not read whole: never written over this session (a damaged file's text is still there to read)
		[[nodiscard]] bool Unreadable() const noexcept { return state == State::kUnreadable || state == State::kDamaged; }
		[[nodiscard]] bool Damaged() const noexcept { return state == State::kDamaged; }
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
			// two files joined, one of them no UTF-16: whole plain lines with a setting in them before the first zero byte, or after the line end
			// that holds the last one. Only there: between two zeros the letters of a Chinese note may hold a line end's byte and an = sign's
			const auto plainSettings = [](std::string_view a_part) {
				if (!std::ranges::all_of(a_part, [](char a_c) { return (a_c >= ' ' && a_c <= '~') || a_c == '\t' || a_c == '\r' || a_c == '\n'; })) {
					return false;
				}
				for (std::size_t at = 0; at < a_part.size();) {
					const auto end = (std::min)(a_part.find('\n', at), a_part.size());
					const auto equals = a_part.substr(at, end - at).find('=');
					if (equals != std::string_view::npos && equals > 0) {
						return true;
					}
					at = end + 1;
				}
				return false;
			};
			const auto firstZero = a_bytes.find('\0'), lastZero = a_bytes.rfind('\0');
			const auto head = a_bytes.substr(0, firstZero);
			const bool little = lastZero % 2 == 1 && a_bytes[lastZero - 1] == '\n';
			const bool big = lastZero % 2 == 0 && a_bytes[lastZero + 1] == '\n';
			if (plainSettings(head.substr(0, head.rfind('\n') + 1)) || ((little || big) && plainSettings(a_bytes.substr(lastZero + (little ? 1 : 2))))) {
				return Order::kNone;
			}
			std::size_t evenZero = 0, oddZero = 0;
			for (std::size_t i = 0; i < a_bytes.size(); ++i) {
				if (a_bytes[i] == '\0') {
					++(i % 2 == 0 ? evenZero : oddZero);
				}
			}
			// half of the units, and never fewer than four zeros: a short file with a stray zero byte is no UTF-16 text
			const std::size_t half = (std::max)(a_bytes.size() / 4, std::size_t{ 4 });
			// the other side's zeros at most a quarter of this side's: a few such letters, never a byte stream's even spread
			if (oddZero >= half && evenZero * 4 <= oddZero) {
				return Order::kLittle;
			}
			if (evenZero >= half && oddZero * 4 <= evenZero) {
				return Order::kBig;
			}
			// a short file whose long note is in letters past ASCII (a Chinese comment) has fewer zeros than half its units: every zero
			// on one side and an = sign as a whole unit on that side still say UTF-16 - a byte stream's stray zeros never pair so
			// ... and that sign in a setting, not in a note: the note of a file that is not UTF-16 may hold it with zeros beside it. a_low: the
			// letter's place in its unit (0 little-endian, 1 big)
			const auto assigns = [a_bytes](std::size_t a_low) {
				bool start = true, note = false;
				for (std::size_t i = 0; i + 1 < a_bytes.size(); i += 2) {
					const char c = a_bytes[i + 1 - a_low] == '\0' ? a_bytes[i + a_low] : '\x7F';
					if (c == '\n' || c == '\r') {
						start = true;
						note = false;
						continue;
					}
					if (start && c != ' ' && c != '\t') {
						start = false;
						note = c == ';' || c == '#';
					}
					if (c == '=' && !note) {
						return true;
					}
				}
				return false;
			};
			// an = byte that is no whole unit, past the first line (a note: its letters may hold that byte): the setting of a file that is not
			// UTF-16
			const auto looseEquals = [a_bytes](std::size_t a_low) {
				std::size_t i = 0;
				while (i + 1 < a_bytes.size() && (a_bytes[i + a_low] != '\n' || a_bytes[i + 1 - a_low] != '\0')) {
					i += 2;
				}
				for (; i < a_bytes.size(); ++i) {
					if (a_bytes[i] == '=' && (i % 2 != a_low || a_bytes[i + 1 - 2 * a_low] != '\0')) {
						return true;
					}
				}
				return false;
			};
			const auto unitAt = [a_bytes](char a_first, char a_second) {
				for (std::size_t i = 0; i + 1 < a_bytes.size(); i += 2) {
					if (a_bytes[i] == a_first && a_bytes[i + 1] == a_second) {
						return true;
					}
				}
				return false;
			};
			if (evenZero == 0 && oddZero >= 4 && assigns(0)) {
				return Order::kLittle;
			}
			if (oddZero == 0 && evenZero >= 4 && assigns(1)) {
				return Order::kBig;
			}
			// a short note in letters past ASCII has only its mark and its end of line in zeros: both as whole units say UTF-16, the mark
			// alone does not (a stray zero after a UTF-8 note's mark). An = byte that is no whole unit is a setting of a UTF-8 file, two of
			// whose stray zeros have only fallen the same way
			if (!looseEquals(0) && evenZero == 0 && unitAt('\n', '\0') && (a_bytes.starts_with(std::string_view(";\0", 2)) || a_bytes.starts_with(std::string_view("#\0", 2)))) {
				return Order::kLittle;
			}
			if (!looseEquals(1) && oddZero == 0 && unitAt('\0', '\n') && (a_bytes.starts_with(std::string_view("\0;", 2)) || a_bytes.starts_with(std::string_view("\0#", 2)))) {
				return Order::kBig;
			}
			// one short line: every unit a plain letter, and an = between a key and a value ("A=1"), a section's brackets round it ("[S]") or a
			// note's mark before it ("; x")
			const std::size_t units = a_bytes.size() / 2;
			const auto        inside = a_bytes.substr(2, units > 2 ? a_bytes.size() - 4 : 0);
			// ... the note may stand behind spaces
			const auto noted = [a_bytes](std::size_t a_low) {
				std::size_t i = a_low;
				while (i < a_bytes.size() && (a_bytes[i] == ' ' || a_bytes[i] == '\t')) {
					i += 2;
				}
				return i < a_bytes.size() && (a_bytes[i] == ';' || a_bytes[i] == '#');
			};
			// ... or a file of nothing but spaces and line ends
			const auto blank = [a_bytes](std::size_t a_low) {
				for (std::size_t i = a_low; i < a_bytes.size(); i += 2) {
					if (const char c = a_bytes[i]; c != ' ' && c != '\t' && c != '\r' && c != '\n') {
						return false;
					}
				}
				return true;
			};
			const auto line = [&](std::size_t a_low) {
				return units > 1 && (blank(a_low) || noted(a_low) || inside.find('=') != std::string_view::npos ||
										(a_bytes[a_low] == '[' && a_bytes[a_bytes.size() - 2 + a_low] == ']'));
			};
			if (evenZero == 0 && oddZero == units && line(0)) {
				return Order::kLittle;
			}
			if (oddZero == 0 && evenZero == units && line(1)) {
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

		// the length of the whole UTF-8 sequence at a_at, or 0 when none starts there: a stray continuation byte, a cut sequence, an
		// overlong form, a surrogate, anything past U+10FFFF
		[[nodiscard]] inline std::size_t SequenceAt(std::string_view a_text, std::size_t a_at) noexcept
		{
			const auto  c = static_cast<unsigned char>(a_text[a_at]);
			std::size_t n = 0;
			char32_t    cp = 0;
			if (c < 0x80) {
				return 1;
			}
			if ((c & 0xE0) == 0xC0) {
				n = 1;
				cp = c & 0x1F;
			} else if ((c & 0xF0) == 0xE0) {
				n = 2;
				cp = c & 0x0F;
			} else if ((c & 0xF8) == 0xF0) {
				n = 3;
				cp = c & 0x07;
			} else {
				return 0;
			}
			if (a_at + n >= a_text.size()) {
				return 0;
			}
			for (std::size_t k = 1; k <= n; ++k) {
				const auto b = static_cast<unsigned char>(a_text[a_at + k]);
				if ((b & 0xC0) != 0x80) {
					return 0;
				}
				cp = (cp << 6) | (b & 0x3F);
			}
			constexpr char32_t kLeast[4] = { 0, 0x80, 0x800, 0x10000 };
			if (cp < kLeast[n] || (cp >= 0xD800 && cp <= 0xDFFF) || cp > 0x10FFFF) {
				return 0;
			}
			return n + 1;
		}

		// whole UTF-8 sequences only
		[[nodiscard]] inline bool IsUtf8(std::string_view a_text) noexcept
		{
			for (std::size_t i = 0; i < a_text.size();) {
				const auto n = SequenceAt(a_text, i);
				if (n == 0) {
					return false;
				}
				i += n;
			}
			return true;
		}

		// UTF-8 with each byte that starts no whole sequence written as U+FFFD (the replacement mark), so the rest of the file reads
		[[nodiscard]] inline std::string Utf8Lossy(std::string_view a_text)
		{
			std::string out;
			out.reserve(a_text.size() + a_text.size() / 8);
			for (std::size_t i = 0; i < a_text.size();) {
				if (const auto n = SequenceAt(a_text, i); n != 0) {
					out.append(a_text.substr(i, n));
					i += n;
				} else {
					out.append("\xEF\xBF\xBD");
					++i;
				}
			}
			return out;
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
	// be unreadable - but a file marked as UTF-8 with a few bytes that are not is read as damaged (kDamaged)
	[[nodiscard]] inline Read Judge(std::string&& a_text)
	{
		try {
			std::string text;
			bool        damaged = false;
			if (a_text.starts_with("\xEF\xBB\xBF")) {
				// marked as UTF-8: its zero bytes never make it UTF-16, and a mark on text that is not whole UTF-8 is damage, never
				// the old 8-bit text (its mark would turn into letters). A zero byte is no text; a few bytes that are not UTF-8 (a Windows
				// quote pasted into a note) are read as U+FFFD, so the player's values hold, and the file is never written over
				if (a_text.find('\0') != std::string::npos) {
					return { State::kUnreadable, {}, "it is saved as UTF-8 and part of it is damaged" };
				}
				damaged = !Detail::IsUtf8(a_text);
				text = damaged ? Detail::Utf8Lossy(a_text) : std::move(a_text);
			} else if (const auto order = Detail::WideOrder(a_text); order != Detail::Order::kNone) {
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
			if (damaged) {
				return { State::kDamaged, std::move(out), "it is saved as UTF-8 and a few of its letters are not UTF-8 (they read as question marks)" };
			}
			return { State::kRead, std::move(out), {} };
		} catch (const std::bad_alloc&) {
			return { State::kUnreadable, {}, "there was not enough memory to read it" };
		} catch (const std::length_error&) {
			return { State::kUnreadable, {}, "there was not enough memory to read it" };
		}
	}

	// held while a file's text is read into what the menu saves: a read that throws part way leaves a_unread set, so the part it read is
	// never saved over the whole file
	class Reading
	{
	public:
		explicit Reading(std::atomic_bool& a_unread) noexcept : unread(a_unread) {}
		Reading(const Reading&) = delete;
		Reading& operator=(const Reading&) = delete;
		~Reading()
		{
			if (!done) {
				unread.store(true, std::memory_order_relaxed);
			}
		}
		void Done() noexcept { done = true; }

	private:
		std::atomic_bool& unread;
		bool              done{ false };
	};

	// a text to read line by line whose failures throw: getline keeps a lack of memory to itself and answers as at the text's end, and a
	// part read so would be saved back as the whole file
	[[nodiscard]] inline std::istringstream Lines(const std::string& a_text)
	{
		std::istringstream in(a_text);
		in.exceptions(std::ios::badbit);
		return in;
	}

	inline constexpr std::uintmax_t kMostBytes = std::uintmax_t{ 16 } << 20;

	[[nodiscard]] inline Read Whole(const std::filesystem::path& a_path)
	{
		std::error_code ec;
		const bool      there = std::filesystem::exists(a_path, ec);
		if (!there && !ec) {
			// a link whose target is gone is still there: unreadable, so no save replaces the link with a file of its own
			std::error_code linkLook;
			if (std::filesystem::is_symlink(std::filesystem::symlink_status(a_path, linkLook)) && !linkLook) {
				return { State::kUnreadable, {}, "it is a link to a file that is not there" };
			}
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
		// a settings file is kilobytes: one past 16 MiB is no settings file of ours, and is never read into memory (nor written over)
		if (size > kMostBytes) {
			return { State::kUnreadable, {}, "it is larger than 16 MB, which no settings file is" };
		}
		// the C runtime's own file: ferror tells a read error from the file's end, where a stream's eof answers both alike
		std::FILE* opened = nullptr;
#ifdef _WIN32
		// shared with a program that still writes it, as a stream opens a file: _wfopen_s refuses one an editor holds open for writing
		opened = _wfsopen(a_path.c_str(), L"rb", _SH_DENYNO);
		const bool openFailed = !opened;
#else
		opened = std::fopen(a_path.c_str(), "rb");
		const bool openFailed = !opened;
#endif
		// owned before the check, so no path leaves a file open (a null one is never closed)
		const std::unique_ptr<std::FILE, int (*)(std::FILE*)> file{ opened, &std::fclose };
		if (openFailed) {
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
		if (std::fread(text.data(), 1, text.size(), file.get()) != text.size()) {
			return { State::kUnreadable, {}, std::ferror(file.get()) ? "it could not be read to its end" : "it stopped part way" };
		}
		// a file that grew after its size was read (another program writing it) is not whole yet; a read error at this last look is no
		// proof of the end either
		if (std::fgetc(file.get()) != EOF) {
			return { State::kUnreadable, {}, "it was being written while it was read" };
		}
		if (std::ferror(file.get())) {
			return { State::kUnreadable, {}, "it could not be read to its end" };
		}
		return Judge(std::move(text));
	}

	// a text written whole through the C runtime's own file, so a step that fails hands back its cause (a full disk, no
	// permission) for the log, where a stream says only that it failed: 0, or the cause of the first step that failed (EIO when
	// the runtime gave none). a_lineEnds: text mode, each line end two bytes on the disk as Notepad writes; else the bytes as
	// they are. a_replace false: put in place only while no file has that name (a file made meanwhile is never written over; the
	// cause is then that it exists)
	namespace Detail
	{
		// the platform's three calls the writer needs (the Windows C runtime's on Windows, POSIX's elsewhere - the off-game tests)
		[[nodiscard]] inline unsigned long ProcessId() noexcept
		{
#ifdef _WIN32
			return static_cast<unsigned long>(_getpid());
#else
			return static_cast<unsigned long>(getpid());
#endif
		}

		// a new file, made exclusively (an existing name fails with EEXIST): 0, or the cause
		[[nodiscard]] inline int OpenNew(std::FILE*& a_file, const std::filesystem::path& a_path, bool a_lineEnds) noexcept
		{
#ifdef _WIN32
			// text mode named, never the C runtime's default: its CR before each LF is what the size check budgets
			return _wfopen_s(&a_file, a_path.c_str(), a_lineEnds ? L"wtx" : L"wbx");
#else
			errno = 0;
			a_file = std::fopen(a_path.c_str(), a_lineEnds ? "wx" : "wbx");
			return a_file ? 0 : (errno != 0 ? errno : EIO);
#endif
		}

		// a rename that never replaces a file already there: 0, or the cause
		[[nodiscard]] inline int RenameNew(const std::filesystem::path& a_from, const std::filesystem::path& a_to) noexcept
		{
			errno = 0;
#ifdef _WIN32
			// the C runtime's rename never replaces a file that is there
			if (_wrename(a_from.c_str(), a_to.c_str()) != 0) {
				return errno != 0 ? errno : EIO;
			}
#else
			// POSIX rename replaces: a hard link fails on an existing name, then the temporary name goes
			if (::link(a_from.c_str(), a_to.c_str()) != 0) {
				return errno != 0 ? errno : EIO;
			}
			if (::unlink(a_from.c_str()) != 0) {
				// the new file is in place: only its staging name is left over, so this is no failed write
				std::fprintf(stderr, "the staging file %s could not be removed\n", a_from.c_str());
			}
#endif
			return 0;
		}
	}

	[[nodiscard]] inline int WriteText(const std::filesystem::path& a_path, std::string_view a_text, bool a_lineEnds, bool a_replace = true)
	{
		// never past what Whole reads back (kMostBytes): Windows' text mode writes a CR before every LF. Past it the old file stays
		std::uintmax_t onDisk = a_text.size();
#ifdef _WIN32
		if (a_lineEnds) {
			for (const char c : a_text) {
				onDisk += c == '\n' ? 1u : 0u;
			}
		}
#endif
		if (onDisk > kMostBytes) {
			return EFBIG;
		}
		// written beside it first and put in its place only once closed whole: a full disk or a failed close leaves the old file as it
		// was, never emptied
		// a name of this process's and this call's own, made exclusively: two saves of one file, in one game or two, never write, rename
		// or remove each other's, and a name already there is passed for the next, never opened over
		static std::atomic<std::uint32_t> calls{ 0 };
		std::filesystem::path             temp;
		std::FILE*                        file = nullptr;
		int                               opened = EEXIST;
		for (int tries = 0; tries < 16 && opened == EEXIST; ++tries) {
			try {
				temp = a_path;
				temp += L".writing." + std::to_wstring(Detail::ProcessId()) + L"." + std::to_wstring(calls.fetch_add(1, std::memory_order_relaxed));
			} catch (...) {
				return ENOMEM;
			}
			opened = Detail::OpenNew(file, temp, a_lineEnds);
		}
		if (opened != 0 || !file) {
			// EEXIST says a_path itself is there: every staging name taken is another cause
			return opened == EEXIST ? EBUSY : (opened != 0 ? opened : EIO);
		}
		errno = 0;
		const bool whole = std::fwrite(a_text.data(), 1, a_text.size(), file) == a_text.size();
		int        cause = whole ? 0 : (errno != 0 ? errno : EIO);
		errno = 0;
		if (std::fclose(file) != 0 && cause == 0) {
			cause = errno != 0 ? errno : EIO;
		}
		std::error_code ec;
		if (cause == 0 && !a_replace) {
			cause = Detail::RenameNew(temp, a_path);
		} else if (cause == 0) {
			std::filesystem::rename(temp, a_path, ec);
			if (ec) {
				// the replace's own cause where it maps to one (no permission, a file held open), else EIO
				const auto plain = ec.default_error_condition();
				cause = plain.category() == std::generic_category() && plain.value() != 0 ? plain.value() : EIO;
			}
		}
		if (cause != 0) {
			std::filesystem::remove(temp, ec);
		}
		return cause;
	}

	// a menu's save of a settings file. a_fresh: this session's read found no file there (a first start), so one there by now was made by
	// someone else since and was never read: it is kept, and the save refused with EEXIST. The first save that lands ends that
	[[nodiscard]] inline int Save(const std::filesystem::path& a_path, std::string_view a_text, std::atomic_bool& a_fresh)
	{
		const int cause = WriteText(a_path, a_text, true, !a_fresh.load(std::memory_order_relaxed));
		if (cause == 0) {
			a_fresh.store(false, std::memory_order_relaxed);
		}
		return cause;
	}

	// the same from the stream the text was written into: one that ran out of memory keeps that to itself and holds only a part, and a part is
	// never saved as the whole file
	[[nodiscard]] inline int Save(const std::filesystem::path& a_path, const std::ostringstream& a_text, std::atomic_bool& a_fresh)
	{
		return a_text ? Save(a_path, a_text.view(), a_fresh) : ENOMEM;
	}

	// a cause WriteText gave, in words for the log
	[[nodiscard]] inline std::string Cause(int a_cause) { return std::generic_category().message(a_cause); }
}
