// Translation of the settings pages - shared by izzydoingit's SKSE plugins (master: Tools\Shared Plugin Code).
// Copyright (C) 2026 izzydoingit. GPL-3.0-or-later.
//
// The standard Skyrim translation files: each mod ships Data\Interface\Translations\<name>_ENGLISH.txt (UTF-16 with a byte order
// mark, one "$Key<TAB>text" line per menu line, made by translationfiles.py from the menu's own lines). A translator copies it to
// <name>_<LANGUAGE>.txt - the game's own language word: GERMAN, FRENCH, RUSSIAN ... - and changes the text after the tab. SKSE
// reads such a file only for an enabled plugin of the same name (skse64 Translation.cpp ImportTranslationFiles) and these mods ship
// none, so the game's own reader (CommonLib's ParseTranslation) writes the file of the game's language into the game's translator
// here, from one main-thread task after data load - never from data load's own thread, where it met the main thread's use of that
// table (the 3.1 launch crash) - and a menu line is asked of it (SKSE::Translation::Translate) by its key on the main thread the
// first time it is shown. A missing file or line keeps the English; a translation whose placeholders do not match its English line
// is not used and the log names it (TranslationText.h Usable).
#pragma once

#include "TranslationText.h"

#include <cstdint>
#include <format>
#include <functional>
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
			std::unordered_map<std::string, std::string, Hash, std::equal_to<>> lines;   // a line's cache key (CacheKey) -> what the menu shows
			std::thread::id                                                     main{};  // the game's main thread, the one place the translator is read
			std::unordered_set<std::string>                                     asked;   // cache keys asked for off it (copied: a caller's text may not outlive the call)
			std::vector<std::function<void()>>                                  later;   // WhenReady work waiting for the main thread
			bool                                                                queued{ false };
			bool                                                                read{ false };  // the main thread has run Load's task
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

		// CommonLib's SKSE::Translation::Translate (our pin, Translation.cpp 129) takes a reference on the game's translator and does
		// not give it back. It is not given back here either: the game keeps the translator for the whole
		// session, so a reference too many never reaches zero, while one Release too many - a path of the helper that took none, a
		// CommonLib that fixed its leak - frees the translator under the game

		// the file SKSE reads for this mod (CommonLib's ParseTranslation builds the same path, Translation.cpp 55-63), through the game's loader, so a file
		// packed in an archive is measured too; 0 when there is none. For the log only: a translation of any size is read, as the
		// game reads its own (holding every line is what a translation file is for)
		[[nodiscard]] inline std::uint64_t FileBytes(std::string_view a_name, std::string& a_path)
		{
			auto*       ini = RE::INISettingCollection::GetSingleton();
			const auto* setting = ini ? ini->GetSetting("sLanguage:General") : nullptr;
			const char* language = setting && setting->GetType() == RE::Setting::Type::kString && setting->data.s ? setting->data.s : "ENGLISH";
			a_path = std::format("Interface\\Translations\\{}_{}.txt", a_name, language);
			RE::BSResourceNiBinaryStream file{ a_path };
			return file.good() && file.stream ? static_cast<std::uint64_t>(file.stream->totalSize) : 0;
		}
	}

	namespace Detail
	{
		// on the main thread: the mod's file of the game's language into the game's translator (a key already there keeps its line)
		inline void ImportOnMain() noexcept
		{
			try {
				std::string name;
				{
					auto&           s = Get();
					std::lock_guard g{ s.lock };
					name = s.name;
				}
				if (!name.empty()) {
					SKSE::Translation::ParseTranslation(name);
				}
			} catch (...) {
			}
		}

		// on the main thread, once: from here the translator is read only on this thread, then the WhenReady work runs in its order
		inline void BecomeReady() noexcept
		{
			std::vector<std::function<void()>> work;
			try {
				auto&           s = Get();
				std::lock_guard g{ s.lock };
				s.main = std::this_thread::get_id();
				s.read = true;
				s.asked.clear();
				s.queued = false;
				work.swap(s.later);
			} catch (...) {
			}
			std::size_t ran = 0;
			for (auto& job : work) {
				try {
					job();
					++ran;
				} catch (...) {
				}
			}
			try {
				SKSE::log::info("translation: {} of {} menu registration(s) run on the main thread", ran, work.size());
			} catch (...) {
			}
		}
	}

	// at data load, before the menu is registered. Nothing is written to the translator from this thread: one task queued here
	// reads <a_name>_<the game's language>.txt into it on the main thread and then reads its lines there; the page names wait for
	// it through WhenReady, and data load does not. Returns what to log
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
		}
		std::string path;
		const auto  bytes = Detail::FileBytes(a_name, path);
		auto*       tasks = SKSE::GetTaskInterface();
		if (!tasks) {
			Detail::BecomeReady();
			return std::format("translation: no task interface - the menu stays English ({})", path);
		}
		tasks->AddTask([]() {
			Detail::ImportOnMain();
			Detail::BecomeReady();
		});
		if (bytes == 0) {
			return std::format("translation: no {} - the menu stays English", path);
		}
		return std::format("translation: the menu's lines come from {} ({} bytes, read into the game's translator on the main thread); a missing line stays English", path, bytes);
	}

	// work that names menu lines at data load - the page names given to SKSE Menu Framework: run on the main thread once Load's task
	// has run, in the order given, so every name comes from the translator without data load waiting for it. Before Load, or with
	// no task interface, it runs at once and its names stay English
	inline void WhenReady(std::function<void()> a_work)
	{
		auto& state = Detail::Get();
		{
			std::lock_guard l{ state.lock };
			if (!state.read && !state.name.empty()) {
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
