// Translation of the settings pages - shared by izzydoingit's SKSE plugins (master: Tools\Shared Plugin Code).
// Copyright (C) 2026 izzydoingit. GPL-3.0-or-later.
//
// The standard Skyrim translation files: each mod ships Data\Interface\Translations\<name>_ENGLISH.txt (UTF-16 little-endian with a
// byte order mark, one "$Key<TAB>text" line per menu line, made by translationfiles.py from the menu's own lines). A translator copies it to
// <name>_<LANGUAGE>.txt - the game's own language word: GERMAN, FRENCH, RUSSIAN ... - and changes the text after the tab. SKSE
// reads such a file only for an enabled plugin of the same name (skse64 Translation.cpp ImportTranslationFiles) and these mods ship
// none, so the file of the game's language is read here, line by line as the game reads one, into the mod's own table from one
// main-thread task after data load - the game's translator is never written (an insert into that shared table crashed a player's
// start, 2026-12-09) - and a menu line is looked up there by its key on the main thread the first time it is shown. A missing file or
// line keeps the English; a translation whose placeholders do not match its English line is not used and the log names it
// (TranslationText.h Usable). "The main thread" here is wherever the game empties SKSE's task queue: at the end of its own update, or
// in the job right after it - never both at once.
#pragma once

#include "TranslationText.h"

#include "RE/Skyrim.h"
#include "REX/W32/KERNEL32.h"
#include "SKSE/SKSE.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <format>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace Translation
{
	using TranslationText::Fill;
	using TranslationText::Shown;

	namespace Detail
	{
		struct Hash
		{
			using is_transparent = void;
			[[nodiscard]] std::size_t operator()(std::string_view a_text) const noexcept { return std::hash<std::string_view>{}(a_text); }
		};

		struct State
		{
			std::mutex                                                          lock;
			std::string                                                         name;
			std::string                                                         path;    // the file of the game's language, as Load's task found it
			std::u16string                                                      units;   // ... and its text after the mark, read once (FindFile)
			std::unordered_map<std::string, std::string, Hash, std::equal_to<>> lines;   // a line's cache key (CacheKey) -> what the menu shows
			std::thread::id                                                     main{};  // the game's main thread, the one place the translator is read
			std::unordered_set<std::string>                                     asked;   // cache keys asked for off it (copied: a caller's text may not outlive the call)
			std::vector<std::function<void()>>                                  later;   // WhenReady work waiting for the main thread
			bool                                                                queued{ false };
			bool                                                                read{ false };      // the main thread has run Load's task
			bool                                                                drained{ false };   // every WhenReady work queued before it has run
			bool                                                                readable{ false };  // a file the game's reader takes was found
			std::unordered_map<std::string, std::string>                        file;               // the file's "$key" -> its line (UTF-8); the game's translator is never written
		};

		[[nodiscard]] inline State& Get()
		{
			static State state;
			return state;
		}

		// a line the caller says how it shows is kept apart from the same line guessed (the verdict may differ): a control mark in
		// front, which no English line of ours starts with
		[[nodiscard]] inline std::string CacheKey(std::string_view a_english, Shown a_shown)
		{
			if (a_shown == Shown::kGuess) {
				return std::string(a_english);
			}
			return std::string(1, a_shown == Shown::kText ? '\x01' : '\x02') + std::string(a_english);
		}

		[[nodiscard]] inline std::pair<std::string_view, Shown> FromCacheKey(std::string_view a_key) noexcept
		{
			if (!a_key.empty() && (a_key.front() == '\x01' || a_key.front() == '\x02')) {
				return { a_key.substr(1), a_key.front() == '\x01' ? Shown::kText : Shown::kPrintf };
			}
			return { a_key, Shown::kGuess };
		}

		// what Load finds of the file the game's reader would take for this mod
		struct Found
		{
			std::string    path;
			std::uint64_t  bytes{ 0 };
			bool           language{ false };   // sLanguage names one (the file's name needs it)
			bool           marked{ false };     // starts with the UTF-16 mark the reader needs
			bool           tooBig{ false };     // past 8 MiB: not scanned or imported
			bool           shortRead{ false };  // fewer bytes came back than it holds: not imported
			std::u16string units;               // the file after its mark, as read once (the scan's and the import's)
			std::uint32_t  cut{ 0 };            // lines the reader cuts (longer than the 511 units it reads at once, its CR counted)
			std::uint32_t  stop{ 0 };           // the line the reader stops at (it takes an empty read as the end of the file), 0 = none
		};

		// the file of the game's language (CommonLib's ParseTranslation builds the same path, Translation.cpp 55-63), through the
		// game's loader, so a file packed in an archive is read too. A translation of any size is read, as the game reads its own
		[[nodiscard]] inline Found FindFile(std::string_view a_name)
		{
			Found       found;
			auto*       ini = RE::INISettingCollection::GetSingleton();
			const auto* setting = ini ? ini->GetSetting("sLanguage:General") : nullptr;
			found.language = setting && setting->GetType() == RE::Setting::Type::kString && setting->data.s;
			found.path = std::format("Interface\\Translations\\{}_{}.txt", a_name, found.language ? setting->data.s : "ENGLISH");
			RE::BSResourceNiBinaryStream file{ found.path };
			if (!file.good() || !file.stream) {
				return found;
			}
			found.bytes = static_cast<std::uint64_t>(file.stream->totalSize);
			// a translation file is at most a few hundred KB: one past 8 MiB is not scanned or imported (English stands)
			if (found.bytes > (std::uint64_t{ 8 } << 20)) {
				found.tooBig = true;
				return found;
			}
			// the whole file in one read: the log's scan and the import walk the same units, so the log describes what is imported
			std::u16string all(static_cast<std::size_t>((found.bytes + 1) / sizeof(char16_t)), u'\0');
			std::uint64_t  got = 0;
			// read until whole or a read gives nothing: an archive's stream may hand the file over in parts
			for (std::uint64_t step = 1; got < all.size() * sizeof(char16_t) && step > 0;) {
				step = 0;
				file.stream->DoRead(reinterpret_cast<std::byte*>(all.data()) + got, all.size() * sizeof(char16_t) - got, step);
				got += step;
			}
			// an uncompressed file in an archive that stores names counts its name in its size: a length byte and the name, with its folders or without.
			// UTF-16 comes in two-byte units: a file with a stray last byte is no whole file of them, and is not imported
			const auto missing = found.bytes - (std::min)(got, found.bytes);
			const bool whole = missing == 0 || missing == found.path.size() + 1 || missing == found.path.size() - found.path.rfind('\\');
			if (!whole || got % sizeof(char16_t) != 0 || (got == 0 && found.bytes > 0)) {
				found.shortRead = true;
				return found;
			}
			found.bytes = got;
			all.resize(static_cast<std::size_t>(got / sizeof(char16_t)));
			found.marked = !all.empty() && all.front() == 0xFEFF;
			if (!found.marked) {
				return found;
			}
			found.units = all.substr(1);
			// CommonLib's ReadLine_w: up to 511 units before the newline, CR included; a read of 0 units ends the whole import, so an
			// empty line stops it, and so does a line of any whole number of 511-unit reads (the next read meets its bare newline)
			std::uint32_t length = 0;
			std::uint32_t line = 1;
			for (std::size_t i = 0;; ++i) {
				const bool end = i >= found.units.size();
				if (end || found.units[i] == u'\n') {
					if (length > 511) {
						++found.cut;
					}
					if (!end && found.stop == 0 && length % 511 == 0) {
						found.stop = line;
					}
					if (end) {
						return found;
					}
					length = 0;
					++line;
				} else {
					++length;
				}
			}
		}
	}

	namespace Detail
	{
		// UTF-16 to UTF-8 for one line of the file. CommonLib's utf16_to_utf8 allocates inside noexcept, where a low-memory throw ends
		// the game; this one's allocation throws into ImportOnMain's catch, and the menu stays English
		[[nodiscard]] inline std::optional<std::string> Utf8(std::wstring_view a_in)
		{
			if (a_in.empty()) {
				return std::string{};
			}
			// the UTF-8 code page by its number: the Windows headers make CP_UTF8 a macro, which REX::W32::CP_UTF8 cannot name
			constexpr unsigned int kUtf8 = 65001;
			// WC_ERR_INVALID_CHARS: a line with an unpaired surrogate is refused, never shown with replacement characters
			constexpr unsigned long kStrict = 0x00000080;
			const auto              size = static_cast<int>(a_in.size());
			const int               length = REX::W32::WideCharToMultiByte(kUtf8, kStrict, a_in.data(), size, nullptr, 0, nullptr, nullptr);
			if (length <= 0) {
				return std::nullopt;
			}
			std::string out(static_cast<std::size_t>(length), '\0');
			if (REX::W32::WideCharToMultiByte(kUtf8, kStrict, a_in.data(), size, out.data(), length, nullptr, nullptr) != length) {
				return std::nullopt;
			}
			return out;
		}

		// the file read the way the game reads one (skse64 Translation.cpp ImportTranslationFiles: a UTF-16 mark, then "$key<TAB>text"
		// lines of up to 511 units, a read of none ends it) into the mod's own table - never into the game's translator. Inserting into
		// that shared table crashed a player's start (Nexus "Random CTD on Startup" 2026-12-09: Translation.h:214, BSTHashMap.h:504,
		// an entry's next pointer read 0xDEADBEEF - freed memory inside the game's table). A key written twice keeps its first line,
		// as the game's table keeps the first. a_units: the file after its mark, as FindFile read it once
		inline void ReadInto(std::u16string_view a_units, std::unordered_map<std::string, std::string>& a_out)
		{
			std::size_t at = 0;
			for (;;) {
				// ReadLine_w's rule: up to 511 units before the newline; a read of none ends the file
				std::wstring line;
				while (line.size() < 511 && at < a_units.size()) {
					const char16_t unit = a_units[at++];
					if (unit == u'\n') {
						break;
					}
					line.push_back(static_cast<wchar_t>(unit));
				}
				if (line.empty()) {
					return;
				}
				if (line.size() < 4 || line.front() != L'$') {
					continue;
				}
				if (line.back() == L'\r') {
					line.pop_back();
				}
				const auto tab = line.rfind(L'\t');
				if (tab == std::wstring::npos || tab < 2) {
					continue;
				}
				// a NUL inside a key or a text would end it early wherever it is shown as text: such a line is passed over
				if (line.find(L'\0') != std::wstring::npos) {
					continue;
				}
				auto key = Utf8(std::wstring_view(line).substr(0, tab));
				auto text = Utf8(std::wstring_view(line).substr(tab + 1));
				if (key && text) {
					a_out.emplace(std::move(*key), std::move(*text));
				}
			}
		}

		// on the main thread: the mod's file of the game's language into the mod's own table (a key written twice keeps its first line)
		inline void ImportOnMain() noexcept
		{
			std::string name;
			try {
				bool           readable = false;
				std::u16string units;
				{
					auto&           s = Get();
					std::lock_guard g{ s.lock };
					name = s.name;
					readable = s.readable;
					units = std::move(s.units);
				}
				if (readable && !name.empty()) {
					std::unordered_map<std::string, std::string> file;
					ReadInto(units, file);
					auto&           s = Get();
					std::lock_guard g{ s.lock };
					s.file = std::move(file);
				}
			} catch (...) {
				try {
					SKSE::log::warn("translation: {}'s file could not be read - the menu stays English", name);
				} catch (...) {
				}
			}
		}

		// the log line for the file looked for
		[[nodiscard]] inline std::string Described(const Found& a_found)
		{
			if (a_found.bytes == 0) {
				return std::format("translation: no {} - the menu stays English", a_found.path);
			}
			if (a_found.shortRead) {
				return std::format("translation: {} could not be read whole - the menu stays English", a_found.path);
			}
			if (a_found.tooBig) {
				return std::format("translation: {} is larger than 8 MB, which no translation file is - make it smaller; the menu stays English",
					a_found.path);
			}
			if (!a_found.marked) {
				return std::format("translation: {} is not saved as UTF-16 little-endian with a byte order mark - the game's reader refuses it, the menu stays English",
					a_found.path);
			}
			return std::format("translation: {} ({} bytes{}) is read into the mod's own table on the main thread{}{}; a missing line stays English",
				a_found.path, a_found.bytes, a_found.language ? "" : ", the game names no language: the English file, as SKSE reads it",
				a_found.cut ? std::format(" - {} line(s) of more than 511 characters are cut there", a_found.cut) : std::string{},
				a_found.stop ? std::format(" - the game's reader stops at line {} (an empty line, or one of a whole number of 511 characters), so the lines after it stay English",
								   a_found.stop) :
							   std::string{});
		}

		// on the main thread: the file of the game's language looked for (the game's ini setting and its file system are the main
		// thread's too), then read into the translator
		inline void FindAndImport() noexcept
		{
			try {
				auto&       s = Get();
				std::string name;
				{
					std::lock_guard g{ s.lock };
					name = s.name;
				}
				auto found = FindFile(name);
				SKSE::log::info("{}", Described(found));
				{
					std::lock_guard g{ s.lock };
					// with no sLanguage the English file is the one looked for, and read, as SKSE's own reader reads it
					s.readable = found.bytes > 0 && found.marked && !found.shortRead;
					s.path = found.path;
					s.units = std::move(found.units);
				}
			} catch (...) {
				try {
					SKSE::log::warn("translation: the file of the game's language could not be looked for - the menu stays English");
				} catch (...) {
				}
			}
			ImportOnMain();
		}

		// on the main thread, once: from here the translator is read only on this thread, then the WhenReady work runs in its order.
		// Work given while it runs joins the queue, and WhenReady runs work at once only after the queue is found empty, so no later
		// registration can overtake or run beside an earlier one. a_translator false (Load's task never comes): the queue runs on the
		// calling thread with the translator never read, so every name stays English
		inline void BecomeReady(bool a_translator = true) noexcept
		{
			std::size_t ran = 0, given = 0;
			try {
				auto& s = Get();
				{
					std::lock_guard g{ s.lock };
					if (a_translator) {
						s.main = std::this_thread::get_id();
						s.read = true;
					}
					s.asked.clear();
					s.queued = false;
				}
				for (;;) {
					std::vector<std::function<void()>> work;
					{
						std::lock_guard g{ s.lock };
						if (s.later.empty()) {
							s.drained = true;
							break;
						}
						work.swap(s.later);
					}
					given += work.size();
					for (auto& job : work) {
						try {
							job();
							++ran;
						} catch (...) {
						}
					}
				}
			} catch (...) {
				// the queue could not be taken (the lock or its memory): it is given up, so later work runs at once instead of waiting forever
				try {
					auto&           s = Get();
					std::lock_guard g{ s.lock };
					s.drained = true;
					s.later.clear();
					SKSE::log::warn("translation: the menu registrations still queued could not be run on the main thread and were given up");
				} catch (...) {
				}
			}
			try {
				SKSE::log::info("translation: {} of {} menu registration(s) run on the main thread", ran, given);
			} catch (...) {
			}
		}
	}

	// at data load, before the menu is registered. Nothing of the game is touched from this thread: one task queued here looks for
	// <a_name>_<the game's language>.txt, reads it into the mod's own table on the main thread and logs what it found; the page names
	// wait for it through WhenReady, and data load does not. Returns what to log
	inline std::string Load(std::string_view a_name)
	{
		auto& state = Detail::Get();
		{
			std::lock_guard l{ state.lock };
			state.name = a_name;
			state.lines.clear();
			state.asked.clear();
			state.later.clear();
			state.read = false;
			state.drained = false;
			state.readable = false;
		}
		auto* tasks = SKSE::GetTaskInterface();
		if (!tasks) {
			Detail::BecomeReady(false);
			return std::format("translation: no task interface - {}'s menu stays English", a_name);
		}
		// a task that could not be added (its memory) runs nothing: the queue is drained here and the names stay English, or every
		// WhenReady work after this would wait for a task that never comes
		try {
			tasks->AddTask([]() {
				Detail::FindAndImport();
				Detail::BecomeReady();
			});
		} catch (...) {
			Detail::BecomeReady(false);
			return std::format("translation: the main-thread task could not be queued - {}'s menu stays English", a_name);
		}
		return std::format("translation: {}'s file of the game's language is looked for and read on the main thread (its own line follows there)", a_name);
	}

	// work that names menu lines at data load - the page names given to SKSE Menu Framework: run on the main thread once Load's task
	// has run, in the order given, so every name comes from the translator without data load waiting for it. Before Load, or with
	// no task interface, it runs at once and its names stay English
	inline void WhenReady(std::function<void()> a_work)
	{
		auto& state = Detail::Get();
		{
			std::lock_guard l{ state.lock };
			if (!state.drained && !state.name.empty()) {
				state.later.push_back(std::move(a_work));
				return;
			}
		}
		try {
			a_work();
		} catch (const std::exception& e) {
			try {
				SKSE::log::warn("translation: a menu registration failed ({}) - its page keeps its English name", e.what());
			} catch (...) {
			}
		} catch (...) {
			try {
				SKSE::log::warn("translation: a menu registration failed - its page keeps its English name");
			} catch (...) {
			}
		}
	}

	namespace Detail
	{
		// under state.lock, on the main thread only: the mod's own table read for one line, kept
		inline const char* Resolve(State& a_state, std::string_view a_key);

		// on the main thread: every line asked for off it, each taken out only once it is read, so a line whose read throws stays
		// for the next task; no exception leaves the task (SKSE's queue runs it inside the game)
		inline void ResolveAsked() noexcept
		{
			auto& s = Get();
			try {
				std::lock_guard g{ s.lock };
				try {
					while (!s.asked.empty()) {
						const std::string key = *s.asked.begin();
						static_cast<void>(Resolve(s, key));
						s.asked.erase(key);
					}
				} catch (...) {
				}
				s.queued = false;
			} catch (...) {
			}
		}
	}

	// the line in the reader's language, or the English itself. Each line is looked up in the mod's own table once, on the main
	// thread: asked first from another thread (the menu draws on the render thread) it shows its English until one task has read it.
	// a_shown: how the caller shows it (a printf format, plain text), else guessed from the line
	inline const char* T(const char* a_english, Shown a_shown = Shown::kGuess) noexcept
	{
		// a draw or a callback asks for its line: a lookup or a task that cannot be made (low memory) shows the English, and the
		// line stays asked for the next draw to queue
		try {
			auto&           state = Detail::Get();
			std::lock_guard l{ state.lock };
			if (state.name.empty() || !state.read) {
				return a_english;
			}
			// a guessed line is looked up by its own text, so a draw makes no string
			const std::string      marked = a_shown == Shown::kGuess ? std::string{} : Detail::CacheKey(a_english, a_shown);
			const std::string_view key = a_shown == Shown::kGuess ? std::string_view(a_english) : std::string_view(marked);
			if (const auto it = state.lines.find(key); it != state.lines.end()) {
				return it->second.c_str();
			}
			if (std::this_thread::get_id() == state.main) {
				return Detail::Resolve(state, key);
			}
			state.asked.emplace(key);
			if (!state.queued) {
				if (auto* tasks = SKSE::GetTaskInterface()) {
					// marked only once the task is in: a task that could not be added leaves the lines asked for the next draw to queue
					tasks->AddTask([]() { Detail::ResolveAsked(); });
					state.queued = true;
				}
			}
			return a_english;
		} catch (...) {
			return a_english;
		}
	}

	// a page or section name for SKSE Menu Framework: the line in the reader's language with a slash it brings marked
	// (TranslationText::MenuName), so a translated name never splits into two menu levels
	inline std::string MenuName(const char* a_english) { return TranslationText::MenuName(a_english, T(a_english, Shown::kText)); }

	inline const char* Detail::Resolve(State& a_state, std::string_view a_key)
	{
		auto& state = a_state;
		if (const auto it = state.lines.find(a_key); it != state.lines.end()) {
			return it->second.c_str();
		}
		const auto [englishView, shownAs] = FromCacheKey(a_key);
		const std::string english(englishView);
		std::string       shown = english;
		std::string       read;
		const auto        key = TranslationText::KeyOf(state.name, english);
		const auto        found = state.file.find(key);
		const bool        translated = found != state.file.end();
		if (translated) {
			read = found->second;
		}
		if (translated && read != key) {
			read = TranslationText::Unescape(read);
			if (TranslationText::Usable(english, read, shownAs)) {
				shown = std::move(read);
			} else if (!read.empty() && read != english) {
				SKSE::log::warn("translation: placeholders differ, English kept: \"{}\"", english);
			}
		}
		return state.lines.emplace(std::string(a_key), std::move(shown)).first->second.c_str();
	}
}
