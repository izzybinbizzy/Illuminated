// The fading module (Illuminated and RELight - Spell Lighting NG carry identical copies; FadeConfig.h and FadeDevBench.cpp are each mod's own)
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see the LICENSE file and the notice at the top of main.cpp.
//
// The settings file, Mod::kSettingsPath (FadeConfig.h; its lines: FadeSettingsText.h). Read once at data load, written
// whenever the menu changes a setting.
//
// Threads: the menu changes the settings on the render thread and DevBench on its own, while the main thread reads them
// every frame. The one copy here is behind a lock, and everyone else works on a copy (Config / SetConfig). The two
// switches hooks read per call are mirrored in atomics whenever the copy changes.

#include "Fade.h"
#include "SettingsFile.h"

#include <mutex>
#include <sstream>

namespace Fade
{
	namespace
	{
		std::mutex        gLock;
		Settings          gSettings;
		std::atomic<bool> gDebugLog{ false };
		std::atomic<bool> gAbsent{ false };   // this session's read found no file of the new name (a first start, or only the old name's)
		std::atomic<bool> gUnread{ false };   // the file is there and was not read whole: never written over this session
		std::atomic<bool> gDamaged{ false };  // held unread only for a few letters that are not UTF-8: its values are used

		void Mirror(const Settings& a_s) noexcept
		{
			gDebugLog.store(a_s.debugLog, std::memory_order_relaxed);
		}
	}

	Settings Config()
	{
		std::lock_guard lock(gLock);
		return gSettings;
	}

	void SetConfig(const Settings& a_settings)
	{
		std::lock_guard lock(gLock);
		gSettings = a_settings;
		Mirror(gSettings);
		WakeHands();
	}

	bool ApplySetting(std::string_view a_key, int a_value)
	{
		std::lock_guard lock(gLock);
		const bool      known = SettingsText::Apply(gSettings, a_key, a_value);
		Mirror(gSettings);
		WakeHands();
		return known;
	}

	bool DebugLogOn() noexcept { return gDebugLog.load(std::memory_order_relaxed); }

	Preview& PreviewState()
	{
		static Preview preview;
		return preview;
	}

	void LoadSettings()
	{
		SettingsFile::Reading    reading{ gUnread };
		Settings                 s;
		SettingsText::ReadResult read;
		const auto               from = SettingsText::ReadFrom(Mod::kSettingsPath, Mod::kOldSettingsPath);
		// a file that is there and could not be read whole keeps the defaults for this session (a damaged one its own values) and is
		// never written over. An old-name file is never written at all, so one that cannot be read leaves the new file free to be
		// made - but not a damaged one: its values are used, and a new file saved from them would keep its damaged values' defaults
		// and be read in its place once the old one is repaired
		const auto file = SettingsFile::Whole(from);
		gAbsent = from != Mod::kSettingsPath || file.state == SettingsFile::State::kAbsent;
		if (file.Unreadable()) {
			gUnread = from == Mod::kSettingsPath || file.Damaged();
			gDamaged = file.Damaged();
			SKSE::log::warn("settings: {} is there but {}: {} this session and the file is left as it is", from, file.why,
				file.Damaged() ? "its values are used" : "the defaults are used");
		}
		if (file.state == SettingsFile::State::kRead || file.Damaged()) {
			auto in = SettingsFile::Lines(file.text);
			read = SettingsText::Read(in, s, file.Damaged());
		}
		for (const auto& p : read.problems) {
			SKSE::log::warn("settings: {}", p);
		}
		SetConfig(s);
		reading.Done();
		if (read.moved) {
			SKSE::log::info("settings: brought to the current fading defaults (stamp {}) and saved", s.defaults);
			SaveSettings();
		}
		const auto& t = s.tuning;
		SKSE::log::info(
			"settings: {} line(s) read from {}; enabled {}, empty brightness {}%, curve {}, reach follows {}%, "
			"sputter {} below {}%, pulse {}, flare {}, cooling {}, staves {}, bound {} ({} s), who {}, dim glow {}",
			read.taken, from, s.enabled, SettingsText::ToPct(t.floor), static_cast<int>(t.curve), SettingsText::ToPct(t.reachFollows),
			t.sputter, SettingsText::ToPct(t.sputterBelow), t.pulse, t.flare, t.cool, s.staves, s.bound, s.boundFadeSeconds,
			static_cast<int>(s.who), s.dimShader);
	}

	bool FilesUnread() noexcept { return gUnread.load(std::memory_order_relaxed) || Items::Unread(); }

	bool FadingUnread() noexcept { return gUnread.load(std::memory_order_relaxed); }

	bool FadingDamaged() noexcept { return gDamaged.load(std::memory_order_relaxed); }

	void SaveSettings()
	{
		// the menu saves on the render thread, DevBench on its own: one at a time, so the first save's new file is never read as someone else's
		static std::mutex writing;
		std::scoped_lock  w{ writing };
		if (gUnread) {
			static std::atomic<bool> told{ false };
			if (!told.exchange(true)) {
				SKSE::log::warn("settings: not saved this session - {} was not read whole", Mod::kSettingsPath);
			}
			return;
		}
		std::ostringstream text;
		SettingsText::Write(text, Config());
		std::error_code ec;
		// the folder the installer ships; made here too, so a missing one never loses a setting
		std::filesystem::create_directories(std::filesystem::path(Mod::kSettingsPath).parent_path(), ec);
		// written beside the file, then moved over it: a crash or a full disk mid-write leaves the old settings, never half a file
		const int cause = SettingsFile::Save(Mod::kSettingsPath, text, gAbsent);
		if (cause == EEXIST) {
			gUnread = true;
			SKSE::log::warn("settings: {} was made after the game started and was never read - it is left as it is, nothing is saved this session", Mod::kSettingsPath);
		} else if (cause != 0) {
			SKSE::log::warn("settings: {} could not be written ({})", Mod::kSettingsPath, SettingsFile::Cause(cause));
		}
	}
}
