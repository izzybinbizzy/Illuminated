// Translation of the settings pages - shared by izzydoingit's SKSE plugins (master: Tools\Shared Plugin Code).
// Copyright (C) 2026 izzydoingit. GPL-3.0-or-later.
//
// The standard Skyrim translation files: each mod ships Data\Interface\Translations\<name>_ENGLISH.txt (UTF-16 with a byte order
// mark, one "$Key<TAB>text" line per menu line, made by translationfiles.py from the menu's own lines). A translator copies it to
// <name>_<LANGUAGE>.txt - the game's own language word: GERMAN, FRENCH, RUSSIAN ... - and changes the text after the tab. SKSE
// reads such a file only for an enabled plugin of the same name (skse64 Translation.cpp ImportTranslationFiles) and these mods ship
// none, so the game's own reader (GetCachedString, line by line as SKSE runs it) writes the file of the game's language into the
// game's translator here, from one main-thread task after data load - never from data load's own thread, where it met the main thread's use of that
// table (the 3.1 launch crash) - and a menu line is asked of it (SKSE::Translation::Translate) by its key on the main thread the
// first time it is shown. A missing file or line keeps the English; a translation whose placeholders do not match its English line
// is not used and the log names it (TranslationText.h Usable).
#pragma once

#include "TranslationText.h"

#include <cstdint>
#include <cstring>
#include <format>
#include <functional>
#include <memory>
#include <mutex>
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
			std::unordered_map<std::string, std::string, Hash, std::equal_to<>> lines;   // a line's cache key (CacheKey) -> what the menu shows
			std::thread::id                                                     main{};  // the game's main thread, the one place the translator is read
			std::unordered_set<std::string>                                     asked;   // cache keys asked for off it (copied: a caller's text may not outlive the call)
			std::vector<std::function<void()>>                                  later;   // WhenReady work waiting for the main thread
			bool                                                                queued{ false };
			bool                                                                read{ false };      // the main thread has run Load's task
			bool                                                                drained{ false };   // every WhenReady work queued before it has run
			bool                                                                readable{ false };  // a file the game's reader takes was found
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

		// CommonLib's SKSE::Translation::Translate (our pin, Translation.cpp 129) takes a reference on the game's translator and does not
		// give it back; that one is left as it is (the game keeps the translator for the whole session). ImportOnMain gives back
		// exactly the one it takes itself

		// what Load finds of the file the game's reader would take for this mod
		struct Found
		{
			std::string   path;
			std::uint64_t bytes{ 0 };
			bool          language{ false };  // sLanguage names one (the file's name needs it)
			bool          marked{ false };    // starts with the UTF-16 mark the reader needs
			std::uint32_t cut{ 0 };           // lines the reader cuts (longer than the 511 units it reads at once, its CR counted)
			std::uint32_t stop{ 0 };          // the line the reader stops at (it takes an empty read as the end of the file), 0 = none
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
			std::uint16_t unit = 0;
			std::uint64_t got = 0;
			file.stream->DoRead(&unit, sizeof(unit), got);
			found.marked = got == sizeof(unit) && unit == 0xFEFF;
			if (!found.marked) {
				return found;
			}
			// CommonLib's ReadLine_w: up to 511 units before the newline, CR included; a read of 0 units ends the whole import, so an
			// empty line stops it, and so does a line of any whole number of 511-unit reads (the next read meets its bare newline)
			std::uint32_t length = 0;
			std::uint32_t line = 1;
			for (;;) {
				file.stream->DoRead(&unit, sizeof(unit), got);
				const bool end = got != sizeof(unit);
				if (end || unit == u'\n') {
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
		// a line pooled by GetCachedString, taken as it is. BSFixedStringW's own constructor pools its text again through the wide
		// lookup, which matches without capitals (Signatures 69176 +0xA2, 69202 +0x70), so a "Reach" came back as another mod's
		// "REACH"; GetCachedString keeps the capitals (443410) and raised the entry's count, which the string made here owns
		[[nodiscard]] inline RE::BSFixedStringW Pooled(wchar_t* a_cached) noexcept
		{
			RE::BSFixedStringW out;
			static_assert(sizeof(out) == sizeof(a_cached));
			std::memcpy(static_cast<void*>(std::addressof(out)), std::addressof(a_cached), sizeof(a_cached));
			return out;
		}

		// the game's reader as SKSE runs it (skse64 Translation.cpp ImportTranslationFiles; CommonLib's ParseTranslation reads the
		// same lines, Translation.cpp 83-118): each "$key<TAB>text" line pooled by GetCachedString, its text kept as pooled, so a line
		// keeps its own capitals. The key is made as CommonLib makes it, the lookup the game's Translate finds. A key already there
		// keeps its line
		inline void ReadInto(RE::BSScaleformTranslator& a_translator, const std::string& a_path)
		{
			RE::BSResourceNiBinaryStream file{ a_path };
			if (!file.good() || !file.stream) {
				return;
			}
			std::uint16_t unit = 0;
			std::uint64_t got = 0;
			file.stream->DoRead(&unit, sizeof(unit), got);
			if (got != sizeof(unit) || unit != 0xFEFF) {
				return;
			}
			for (;;) {
				// ReadLine_w's rule: up to 511 units before the newline; a read of none ends the file
				wchar_t       buf[512]{};
				std::uint32_t len = 0;
				while (len < 511) {
					file.stream->DoRead(&unit, sizeof(unit), got);
					if (got != sizeof(unit) || unit == u'\n') {
						break;
					}
					buf[len++] = static_cast<wchar_t>(unit);
				}
				if (len == 0) {
					return;
				}
				if (len < 4 || buf[0] != L'$') {
					continue;
				}
				if (buf[len - 1] == L'\r') {
					--len;
				}
				buf[len] = 0;
				std::uint32_t tab = 0;
				for (std::uint32_t i = 0; i < len; ++i) {
					if (buf[i] == L'\t') {
						tab = i;
					}
				}
				if (tab < 2) {
					continue;
				}
				buf[tab] = 0;
				wchar_t* key = nullptr;
				wchar_t* text = nullptr;
				RE::BSScaleformTranslator::GetCachedString(&key, buf, 0);
				RE::BSScaleformTranslator::GetCachedString(&text, &buf[tab + 1], 0);
				// each pooled pointer came with a count raised: one owner each gives it back, whether or not the line is stored
				const auto keyOwner = key ? Pooled(key) : RE::BSFixedStringW{};
				auto       textOwner = text ? Pooled(text) : RE::BSFixedStringW{};
				if (key && text) {
					// the map key made from the key's own text, as CommonLib makes it, so the game's Translate finds it
					a_translator.translator.translationMap.emplace(RE::BSFixedStringW(keyOwner.c_str()), std::move(textOwner));
				}
			}
		}

		// on the main thread: the mod's file of the game's language into the game's translator (a key already there keeps its line)
		inline void ImportOnMain() noexcept
		{
			std::string name;
			try {
				bool        readable = false;
				std::string path;
				{
					auto&           s = Get();
					std::lock_guard g{ s.lock };
					name = s.name;
					readable = s.readable;
					path = s.path;
				}
				auto* manager = readable && !name.empty() ? RE::BSScaleformManager::GetSingleton() : nullptr;
				auto* loader = manager ? manager->loader : nullptr;
				auto* state = loader ? loader->GetStateAddRef<RE::GFxTranslator>(RE::GFxState::StateType::kTranslator) : nullptr;
				// the reference GetStateAddRef took is held here and given back when the import ends, as CommonLib's GetState does
				const RE::GPtr<RE::GFxTranslator> held{ state };
				if (state) {
					state->Release();
				}
				if (auto* translator = skyrim_cast<RE::BSScaleformTranslator*>(state)) {
					ReadInto(*translator, path);
				} else if (readable && !name.empty()) {
					SKSE::log::warn("translation: the game's translator was not found - {}'s menu stays English", name);
				}
			} catch (...) {
				try {
					SKSE::log::warn("translation: {}'s file could not be read into the game's translator - the menu stays English", name);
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
			if (!a_found.language) {
				return std::format("translation: the game names no language - {} is not read, the menu stays English", a_found.path);
			}
			if (!a_found.marked) {
				return std::format("translation: {} is not saved as UTF-16 with a byte order mark - the game's reader refuses it, the menu stays English",
					a_found.path);
			}
			return std::format("translation: {} ({} bytes) is read into the game's translator on the main thread{}{}; a missing line stays English",
				a_found.path, a_found.bytes,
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
				const auto found = FindFile(name);
				{
					std::lock_guard g{ s.lock };
					s.readable = found.bytes > 0 && found.language && found.marked;
					s.path = found.path;
				}
				SKSE::log::info("{}", Described(found));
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
	// <a_name>_<the game's language>.txt, reads it into the translator on the main thread and logs what it found; the page names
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
		} catch (...) {
		}
	}

	namespace Detail
	{
		// under state.lock, on the main thread only: the game's translator read for one line, kept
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

	// the line in the reader's language, or the English itself. Each line is asked of the game's translator once, on the main
	// thread: asked first from another thread (the menu draws on the render thread) it shows its English until one task has read it.
	// a_shown: how the caller shows it (a printf format, plain text), else guessed from the line
	inline const char* T(const char* a_english, Shown a_shown = Shown::kGuess)
	{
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
	}

	// a page or section name for SKSE Menu Framework: the line in the reader's language with a slash it brings marked
	// (TranslationText::MenuName), so a translated name never splits into two menu levels
	inline std::string MenuName(const char* a_english) { return TranslationText::MenuName(a_english, T(a_english)); }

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
		const bool        translated = SKSE::Translation::Translate(key, read);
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
