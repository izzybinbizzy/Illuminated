// The fading module (Illuminated and RELight - Spell Lighting NG carry identical copies; FadeConfig.h and FadeDevBench.cpp are each mod's own)
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see the LICENSE file and the notice at the top of main.cpp.
//
// THE ALL-IN-ONE ADVANCED SETTINGS FILE: ONE file per mod (Mod::kAdvancedPath), a section per
// category, holding the values worth tuning that the menu does NOT show - the menu's settings stay in the menu and its own files.
// The main download ships the file, every line explained (the generators write it from the Register calls). At data load it is
// read, then the player's own file beside it (Mod::kAdvancedCustomPath, in no download) whose lines win; a value out of range is
// clamped and said in the log. The file is written only when it is missing or older than this layout (its values kept); a value
// it lacks keeps its default, named in the log. A file saved as UTF-16 (Notepad's "Unicode") is read like any other, of any size. Read once: a
// change takes effect the next time the game starts.

#include "Fade.h"
#include "FadeTuningText.h"
#include "SettingsFile.h"

#include <atomic>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>

namespace Fade::Tuning
{
	namespace
	{
		struct Knob
		{
			TuningText::Knob    text;
			std::string         was;  // the key's old name, still read (empty: never renamed)
			std::atomic<float>* value{ nullptr };
		};
		// what the menu says of the two files: the names written once at data load, before the flag that publishes them
		std::string      gUnreadNames;
		std::atomic_bool gUnread{ false }, gDamaged{ false };

		std::vector<Knob>& Knobs()
		{
			static std::vector<Knob> knobs;
			return knobs;
		}

		// values an older version wrote ("section|key", lower case): passed over quietly and left out of a rewritten file - the
		// reticle's (no reticle of ours, and no setting for one)
		constexpr std::string_view kRetired[]{ "hud|reticlegap", "hud|reticlelength", "hud|crosshairbarwidth", "hud|crossfirebarwidth",
			"hud|crosshairbardrop", "hud|crossfirebardrop", "hud|emptypulsespeed", "hud|fullpulseseconds", "hud|reticleholdseconds" };

		// a_failed: the file is there but could not be read whole (locked, cut short, no text, damaged) - told apart from a missing file,
		// so a file that only failed to read is never taken for an empty one and written over; a_why says what stopped it. a_damaged: its
		// text is still handed back (bytes that are not UTF-8 read as U+FFFD), so its values hold. a_there: the read itself found a file
		[[nodiscard]] std::string ReadWhole(const std::string& a_path, bool& a_failed, bool& a_damaged, std::string& a_why, bool& a_there)
		{
			auto file = SettingsFile::Whole(std::filesystem::path(a_path));
			a_there = file.state != SettingsFile::State::kAbsent;
			a_failed = file.Unreadable();
			a_damaged = file.Damaged();
			a_why = file.why;
			return std::move(file.text);
		}

		// sections renamed for the player-ordered layout: a file written before still reads under its old name
		constexpr std::pair<std::string_view, std::string_view> kSectionWas[]{ { "General", "Lights" }, { "Fading with Magicka", "Fading" },
			{ "Streams and Rows", "Streams and sprays" } };

		// listed at the top of the file, under "most people only change these" ("section|key", lower case)
		constexpr std::string_view kCommon[]{ "streams and rows|rowspacing", "vanilla and enb|vanillabrightness", "vanilla and enb|vanillacolorstrength",
			"fading with magicka|minreach", "hud|gemdistance", "hud|gemheight" };

		// a knob's entry in a parsed file: its name, else its old key name, else either under its section's old name; the first found
		// wins and any other one is passed over quietly
		[[nodiscard]] TuningText::Entry* EntryOf(TuningText::Entries& a_found, const Knob& a_k, const std::vector<TuningText::Knob>& a_texts)
		{
			std::vector<std::string> names{ TuningText::KeyOf(a_k.text.section, a_k.text.key) };
			if (!a_k.was.empty()) {
				names.push_back(TuningText::KeyOf(a_k.text.section, a_k.was));
			}
			for (const auto& [now, old] : kSectionWas) {
				if (TuningText::Lower(now) == TuningText::Lower(a_k.text.section)) {
					names.push_back(TuningText::KeyOf(old, a_k.text.key));
					if (!a_k.was.empty()) {
						names.push_back(TuningText::KeyOf(old, a_k.was));
					}
				}
			}
			TuningText::Entry* first = nullptr;
			for (std::size_t i = 0; i < names.size(); ++i) {
				if (auto it = a_found.find(names[i]); it != a_found.end()) {
					if (!first) {
						first = &it->second;
						if (i > 0) {
							SKSE::log::info("advanced settings: {} is read as [{}] {} (its new name)", it->second.shown, a_k.text.section, a_k.text.key);
						}
					} else {
						it->second.used = true;
					}
				}
			}
			if (!first) {
				// under a section no value has (an older or misspelled one): read where it belongs when no other section has it
				if (const auto it = TuningText::Moved(a_found, a_k.text.key, a_k.was, a_texts); it != a_found.end()) {
					SKSE::log::info("advanced settings: {} is read as [{}] {}", it->second.shown, a_k.text.section, a_k.text.key);
					first = &it->second;
				}
			}
			return first;
		}

		// a knob's value from one file's entry: false (and the value untouched) when it is not a number
		bool Take(TuningText::Entry& a_e, const Knob& a_k, const char* a_file, float& a_value)
		{
			a_e.used = true;
			float v = 0.0f;
			if (!TuningText::Number(a_e.value, v)) {
				SKSE::log::warn("advanced settings: {} {}={} is not a number; it is passed over", a_file, a_e.shown, a_e.value);
				return false;
			}
			if (v < a_k.text.lo || v > a_k.text.hi) {
				SKSE::log::warn("advanced settings: {} {}={} is outside {} .. {}; clamped", a_file, a_e.shown, v, a_k.text.lo, a_k.text.hi);
				v = std::clamp(v, a_k.text.lo, a_k.text.hi);
			}
			a_value = v;
			return true;
		}

		// each line that is no value, named; a near spelling of one gets a hint
		void WarnUnused(const TuningText::Entries& a_found, const char* a_file, const std::vector<TuningText::Knob>& a_texts)
		{
			for (const auto& [key, e] : a_found) {
				if (e.used || std::ranges::find(kRetired, key) != std::ranges::end(kRetired)) {
					continue;
				}
				const auto bar = key.find('|');
				if (const auto i = TuningText::Nearest(key.substr(0, bar), key.substr(bar + 1), a_texts); i < a_texts.size()) {
					SKSE::log::warn("advanced settings: {} {} is not a setting; it is passed over - the nearest setting is [{}] {}", a_file, e.shown,
						a_texts[i].section, a_texts[i].key);
				} else {
					SKSE::log::warn("advanced settings: {} {} is not a setting; it is passed over", a_file, e.shown);
				}
			}
		}
	}

	void Register(std::string_view a_section, std::string_view a_key, float a_default, float a_lo, float a_hi, std::string_view a_note,
		std::atomic<float>& a_value, std::string_view a_was)
	{
		a_value.store(a_default, std::memory_order_relaxed);
		const bool common = std::ranges::find(kCommon, TuningText::KeyOf(a_section, a_key)) != std::ranges::end(kCommon);
		Knobs().push_back({ { std::string(a_section), std::string(a_key), std::string(a_note), a_default, a_lo, a_hi, common }, std::string(a_was), &a_value });
	}

	std::string Unread() { return gUnread.load(std::memory_order_acquire) ? gUnreadNames : std::string{}; }

	bool Damaged() noexcept { return gDamaged.load(std::memory_order_acquire); }

	void Load()
	{
		auto&             knobs = Knobs();
		const auto        from = SettingsText::ReadFrom(Mod::kAdvancedPath, Mod::kOldAdvancedPath);
		bool              mainFailed = false, mineFailed = false, mainDamaged = false, mineDamaged = false;
		std::string       mainWhy, mineWhy;
		bool              mainThere = false, mineThere = false;
		std::error_code   ec;
		const std::string mainText = ReadWhole(from, mainFailed, mainDamaged, mainWhy, mainThere);
		const std::string mineText = ReadWhole(Mod::kAdvancedCustomPath, mineFailed, mineDamaged, mineWhy, mineThere);
		// the read's own answer: a file that comes after it was never read, so the write below must not replace it
		const bool haveNew = from == Mod::kAdvancedPath && mainThere;
		if (mainFailed) {
			SKSE::log::warn("advanced settings: {} is there but was not read whole ({}); {} and it is not written again", from, mainWhy,
				mainDamaged ? "its values are read" : "its defaults hold");
		}
		if (mineFailed) {
			SKSE::log::warn("advanced settings: {} is there but was not read whole ({}); {}", Mod::kAdvancedCustomPath, mineWhy,
				mineDamaged ? "its values are read" : "it is not used");
		}
		const auto nameOf = [](const std::string& a_path) { return std::filesystem::path(a_path).filename().string(); };
		if (mainFailed && !mainDamaged) {
			gUnreadNames = nameOf(from);
		}
		if (mineFailed && !mineDamaged) {
			gUnreadNames += (gUnreadNames.empty() ? "" : ", ") + nameOf(Mod::kAdvancedCustomPath);
		}
		gDamaged.store(mainDamaged || mineDamaged, std::memory_order_release);
		gUnread.store(!gUnreadNames.empty(), std::memory_order_release);
		auto                          found = TuningText::Parse(mainText);
		auto                          mine = TuningText::Parse(mineText);
		std::vector<float>            fileValues;
		std::size_t                   taken = 0, takenMine = 0;
		std::vector<TuningText::Knob> texts;
		for (const auto& k : knobs) {
			texts.push_back(k.text);
		}
		const bool older = TuningText::FileVersion(mainText) < TuningText::kFileVersion;
		for (auto& k : knobs) {
			float v = k.text.def;
			if (auto* e = EntryOf(found, k, texts); e && Take(*e, k, "the file:", v)) {
				++taken;
			} else if (!e && haveNew && !mainFailed && !older) {
				SKSE::log::warn("advanced settings: [{}] {} is not in {}; its default {} is used unless the Custom file sets it", k.text.section, k.text.key, nameOf(from), k.text.def);
			}
			fileValues.push_back(v);
			if (auto* e = EntryOf(mine, k, texts); e && Take(*e, k, "Custom:", v)) {
				++takenMine;
			}
			k.value->store(v, std::memory_order_relaxed);
		}
		WarnUnused(found, "the file:", texts);
		WarnUnused(mine, "Custom:", texts);
		SKSE::log::info("advanced settings: {} value(s) of {} read from {}, {} from {}", taken, knobs.size(), from, takenMine, Mod::kAdvancedCustomPath);
		// for the log, so a bug report shows a player's own values: each value that differs from its default
		std::string changed;
		for (const auto& k : knobs) {
			if (const float v = k.value->load(std::memory_order_relaxed); v != k.text.def) {
				changed += std::format("{}[{}] {}={} (default {})", changed.empty() ? "" : ", ", k.text.section, k.text.key, v, k.text.def);
			}
		}
		SKSE::log::info("advanced settings: {}", changed.empty() ? std::string("every value at its default") : "changed from the default: " + changed);
		// written only when there is no file or one older than this layout (its own values kept, never the Custom file's); one that
		// lacks a value or could not be read is left alone
		if (mainFailed || (haveNew && !older)) {
			return;
		}
		// a file the player made read-only stays as it is: its defaults hold for what it lacks
		if (haveNew && (std::filesystem::status(Mod::kAdvancedPath, ec).permissions() & std::filesystem::perms::owner_write) == std::filesystem::perms::none) {
			SKSE::log::info("advanced settings: {} is read-only, so it is not written again", Mod::kAdvancedPath);
			return;
		}
		const auto customName = std::filesystem::path(Mod::kAdvancedCustomPath).filename().string();
		std::filesystem::create_directories(std::filesystem::path(Mod::kAdvancedPath).parent_path(), ec);
		// the bytes as they are (LF line ends); a failed step's cause goes into the log
		// the values above are taken already: a text that cannot be made (no memory) only leaves the file unwritten
		std::string rendered;
		try {
			rendered = TuningText::Render(Mod::kName, customName, texts, fileValues);
		} catch (const std::exception& e) {
			SKSE::log::warn("advanced settings: {} could not be written ({})", Mod::kAdvancedPath, e.what());
			return;
		}
		// an older file the player saved again since it was read above keeps what they saved
		if (haveNew) {
			bool        failed = false, damaged = false, there = false;
			std::string why;
			if (ReadWhole(Mod::kAdvancedPath, failed, damaged, why, there) != mainText || failed) {
				SKSE::log::info("advanced settings: {} changed since it was read, so it is not written again", Mod::kAdvancedPath);
				return;
			}
		}
		// a file made since the look above (there was none then) is never written over
		if (const int cause = SettingsFile::WriteText(Mod::kAdvancedPath, rendered, false, haveNew); cause != 0) {
			SKSE::log::warn("advanced settings: {} could not be written ({})", Mod::kAdvancedPath, SettingsFile::Cause(cause));
			return;
		}
		SKSE::log::info("advanced settings: {} written ({}), its values kept", Mod::kAdvancedPath,
			!haveNew ? "there was none" : "an older layout");
	}
}
