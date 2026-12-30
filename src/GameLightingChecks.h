// The off-game checks of GameLighting.h on made-up game folders (master: Tools\Shared Plugin Code): call Run with the test's check function
// and add kCount to its floor
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.

#pragma once

#ifndef NOMINMAX
#	define NOMINMAX
#endif
#include "GameLighting.h"

#include <chrono>
#include <ctime>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <optional>
#include <string>
#include <system_error>

namespace GameLightingChecks
{
	using Check = void (*)(bool a_ok, const char* a_what, int a_line);

	// the checks one Run makes (raise it when checks are added)
	inline constexpr int kCount = 80;

	namespace fs = std::filesystem;

	// the made-up games' folder, this run's own: two runs at once never share it
	inline const std::string kFolder = std::format("game lighting checks {}", ::GetCurrentProcessId());

#define GAMELIGHTING_CHECK(...) a_check((__VA_ARGS__), #__VA_ARGS__, __LINE__)

	inline void Put(const fs::path& a_file, const std::string& a_text)
	{
		fs::create_directories(a_file.parent_path());
		std::ofstream(a_file, std::ios::binary) << a_text;
	}

	// a shader mod's files: Open Shaders' demand shader, the cache shader, or both
	[[nodiscard]] inline fs::path Game(const char* a_name, bool a_demand, bool a_cache, const char* a_version = "4-0-0")
	{
		const auto root = fs::temp_directory_path() / kFolder / a_name;
		fs::remove_all(root);
		if (a_demand) {
			Put(root / "Data/Shaders/LightLimitFix/ShadowDemandCS.hlsl", "x");
		}
		if (a_cache) {
			Put(root / "Data/Shaders/LightLimitFix/LocalShadowCopyCS.hlsl", "x");
		}
		Put(root / "Data/Shaders/Features/LightLimitFix.ini", std::string("[Info]\nVersion = ") + a_version + "\n");
		return root;
	}

	// a file nobody can read: held open with no sharing
	struct Held
	{
		explicit Held(const fs::path& a_file) : handle(::CreateFileW(a_file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr)) {}
		Held(const Held&) = delete;
		Held& operator=(const Held&) = delete;
		~Held() { ::CloseHandle(handle); }
		HANDLE handle;
	};

	inline void Run(Check a_check)
	{
		using GameLighting::Detail::ShadowSystem;
		const std::optional<bool> on(true), off(false), unknown;
		const fs::path            cs = "Data/SKSE/Plugins/CommunityShaders";
		const std::string         demandOff = R"({"Light Limit Fix":{"ShadowSettings":{"Enabled":false}}})", demandOn = R"({"Light Limit Fix":{"ShadowSettings":{"Enabled":true}}})";
		const auto                ask = [](const fs::path& a_root, bool* a_unread = nullptr) {
			bool       unread = false;
			const auto said = ShadowSystem(a_root, unread);
			if (a_unread) {
				*a_unread = unread;
			}
			return said;
		};

		GAMELIGHTING_CHECK(ask(Game("none", false, false)) == off);
		GAMELIGHTING_CHECK(ask(Game("open", true, false)) == on);
		GAMELIGHTING_CHECK(ask(Game("cache", false, true)) == off);
		{
			const auto root = Game("player off", true, false);
			Put(root / cs / "SettingsUser.json", demandOff);
			GAMELIGHTING_CHECK(ask(root) == off);
			Put(root / cs / "SettingsUser.json", demandOn);
			GAMELIGHTING_CHECK(ask(root) == on);
			// 75cd7fae5b: a mod's override for the feature, laid over the player's own yes
			Put(root / cs / "Overrides/Test_LightLimitFix.json", R"({"ShadowSettings":{"Enabled":false}})");
			GAMELIGHTING_CHECK(ask(root) == off);
			Put(root / cs / "Overrides/Test_LightLimitFix.json", R"({"_metadata":{"enabled":false},"ShadowSettings":{"Enabled":false}})");
			GAMELIGHTING_CHECK(ask(root) == on);
			// 545b386eb9: the player's own values over an override, for the feature or for every one
			Put(root / cs / "Overrides/User/LightLimitFix.user.json", R"({"ShadowSettings":{"Enabled":false}})");
			GAMELIGHTING_CHECK(ask(root) == off);
			Put(root / cs / "Overrides/User/LightLimitFix.user.json", R"({"ShadowSettings":{"Enabled":true}})");
			GAMELIGHTING_CHECK(ask(root) == on);
			Put(root / cs / "Overrides/User/Global.user.json", demandOff);
			GAMELIGHTING_CHECK(ask(root) == off);
		}
		{
			// 4fde1c283d: the player's no counts though an override cannot be read
			const auto root = Game("unread beside off", true, false);
			Put(root / cs / "SettingsUser.json", demandOff);
			Put(root / cs / "Overrides/Other_Global.json", "{}");
			const Held held(root / cs / "Overrides/Other_Global.json");
			GAMELIGHTING_CHECK(ask(root) == off);
		}
		{
			// a boot switch an older override file left behind: whether the feature is loaded was asked before
			const auto root = Game("left behind", true, false);
			Put(root / cs / "SettingsUser.json", demandOn);
			Put(root / cs / "Overrides/Old_Global.json", R"({"Disable at Boot":{"LightLimitFix":true}})");
			GAMELIGHTING_CHECK(ask(root) == on);
		}
		{
			// 496efa4908: nothing says whether the cache side is on, and an override cannot be read: no answer, never a no
			const auto root = Game("layer unread", false, true);
			Put(root / cs / "Overrides/Other_Global.json", "{}");
			const Held held(root / cs / "Overrides/Other_Global.json");
			bool       unread = false;
			GAMELIGHTING_CHECK(ask(root, &unread) == unknown && unread);
			// ... nor does the default under it decide
			Put(root / cs / "SettingsDefault.json", R"({"Light Limit Fix":{"EnableLocalShadows":false}})");
			GAMELIGHTING_CHECK(ask(root) == unknown);
		}
		{
			// the player's file itself held: no answer
			const auto root = Game("player unread", true, false);
			Put(root / cs / "SettingsUser.json", demandOff);
			const Held held(root / cs / "SettingsUser.json");
			bool       unread = false;
			GAMELIGHTING_CHECK(ask(root, &unread) == unknown && unread);
		}
		{
			// 2b0c59ed73: an older mod's cache shader left behind, the demand side off in the default settings
			const auto root = Game("both", true, true);
			Put(root / cs / "SettingsDefault.json", R"({"Light Limit Fix":{"EnableLocalShadows":true,"ShadowSettings":{"Enabled":false}}})");
			GAMELIGHTING_CHECK(ask(root) == off);
			Put(root / cs / "SettingsDefault.json", R"({"Light Limit Fix":{"EnableLocalShadows":true,"ShadowSettings":{"Enabled":true}}})");
			GAMELIGHTING_CHECK(ask(root) == on);
		}
		{
			// Community Shaders 2.0 and newer: a preset pack in use switches local shadows on, and the player's file only names the pack (Lumina's own file)
			const auto root = Game("pack", false, true);
			const auto lumina = root / cs / "Presets/Lumina/Baseline/LightLimitFix.json";
			Put(lumina, R"({"EnableLocalShadows":true,"LocalShadowFilterScale":1.0,"LocalShadowResolution":0,"LocalShadowSamples":8,"LocalShadowSlots":16})");
			Put(root / cs / "SettingsUser.json", R"({"Presets":{"baselinePackIds":[]}})");
			GAMELIGHTING_CHECK(ask(root) == off);
			Put(root / cs / "SettingsUser.json", R"({"Presets":{"baselinePackIds":["Lumina"]}})");
			GAMELIGHTING_CHECK(ask(root) == on);
			{
				const Held held(lumina);
				bool       unread = false;
				GAMELIGHTING_CHECK(ask(root, &unread) == unknown && unread);
			}
			// the last of two packs counts, one not in use never, the player's own value before them all, an old override not at all
			Put(root / cs / "Presets/Other/Baseline/Some_LightLimitFix.json", R"({"EnableLocalShadows":false})");
			GAMELIGHTING_CHECK(ask(root) == on);
			// a file of a pack its loader refuses says nothing, whatever stands in it
			Put(root / cs / "Presets/Lumina/Baseline/Z_LightLimitFix.json", R"({"_metadata":{"enabled":"true"},"EnableLocalShadows":false})");
			GAMELIGHTING_CHECK(ask(root) == on);
			Put(root / cs / "Overrides/Test_LightLimitFix.json", R"({"EnableLocalShadows":false})");
			GAMELIGHTING_CHECK(ask(root) == on);
			Put(root / cs / "SettingsUser.json", R"({"Presets":{"baselinePackIds":["Lumina","Other"]}})");
			GAMELIGHTING_CHECK(ask(root) == off);
			Put(root / cs / "SettingsUser.json", R"({"Presets":{"baselinePackIds":["Other","Lumina"]}})");
			GAMELIGHTING_CHECK(ask(root) == on);
			// bb5555c46b: a pack named twice counts where it stands first
			Put(root / cs / "SettingsUser.json", R"({"Presets":{"baselinePackIds":["Lumina","Other","Lumina"]}})");
			GAMELIGHTING_CHECK(ask(root) == off);
			Put(root / cs / "SettingsUser.json", R"({"Light Limit Fix":{"EnableLocalShadows":false},"Presets":{"baselinePackIds":["Lumina"]}})");
			GAMELIGHTING_CHECK(ask(root) == off);
		}
		{
			// 0a3233a285 and the architecture points: asked again after a read that failed, not asked again after one that did not
			const std::string cacheOn = R"({"Light Limit Fix":{"EnableLocalShadows":true}})", cacheOff = R"({"Light Limit Fix":{"EnableLocalShadows":false}})";
			const auto        root = Game("saved", false, true);
			Put(root / cs / "SettingsUser.json", cacheOn);
			GameLighting::gGameFolderForChecks = root;
			GameLighting::gSettingsWritten.reset();
			GAMELIGHTING_CHECK(GameLighting::SettingsSaved());
			GAMELIGHTING_CHECK(GameLighting::ShadowSystemStill());
			GAMELIGHTING_CHECK(!GameLighting::SettingsSaved());
			Put(root / cs / "SettingsUser.json", cacheOff);
			fs::last_write_time(root / cs / "SettingsUser.json", fs::file_time_type::clock::now() + std::chrono::seconds(5));
			GAMELIGHTING_CHECK(GameLighting::SettingsSaved());
			{
				const Held held(root / cs / "SettingsUser.json");
				GAMELIGHTING_CHECK(GameLighting::ShadowSystemStill());
				GAMELIGHTING_CHECK(GameLighting::SettingsSaved());
			}
			GAMELIGHTING_CHECK(!GameLighting::ShadowSystemStill());
			GAMELIGHTING_CHECK(!GameLighting::SettingsSaved());
			// Open Shaders' switch counts from its next start: switched off while the game runs, its shadows go on
			const auto open = Game("saved open", true, false);
			Put(open / cs / "SettingsUser.json", demandOff);
			GameLighting::gGameFolderForChecks = open;
			GAMELIGHTING_CHECK(GameLighting::ShadowSystemStill());
			GAMELIGHTING_CHECK(ask(open) == off);
			GameLighting::gGameFolderForChecks.clear();
			std::error_code ec;
			GAMELIGHTING_CHECK(fs::is_directory(GameLighting::GameFolder(ec)) && !ec);
		}
		{
			// the shader mod saved with its shaders off: the player's General section alone when there is one, else an override, else the default
			const auto root = Game("shaders off", true, false);
			bool       unread = false;
			using GameLighting::Detail::Order;
			const auto shadersOff = [&](Order a_order = Order::kPlayerLast) { return GameLighting::Detail::ShadersOff(root, a_order, unread); };
			GAMELIGHTING_CHECK(!shadersOff());
			Put(root / cs / "SettingsDefault.json", R"({"General":{"Enable Shaders":false}})");
			GAMELIGHTING_CHECK(shadersOff());
			Put(root / cs / "Overrides" / "Some Mod_Global.json", R"({"General":{"Enable Shaders":true}})");
			GAMELIGHTING_CHECK(!shadersOff());
			// b482ad9dac: a value that is no switch takes the default's place all the same, and the shader mod passes over it
			Put(root / cs / "Overrides" / "Some Mod_Global.json", R"({"General":{"Enable Shaders":0}})");
			GAMELIGHTING_CHECK(!shadersOff());
			// 4171fef1dd: a null, or a section that is no section, takes its place too; a section without the switch leaves it
			for (const char* odd : { R"({"General":{"Enable Shaders":null}})", R"({"General":[]})", R"({"General":null})" }) {
				Put(root / cs / "Overrides" / "Some Mod_Global.json", odd);
				GAMELIGHTING_CHECK(!shadersOff() && !shadersOff(Order::kOverridesLast) && shadersOff(Order::kPlayerAlone) && !shadersOff(Order::kNoDefault));
			}
			Put(root / cs / "Overrides" / "Some Mod_Global.json", R"({"General":{"Enable Async":true}})");
			GAMELIGHTING_CHECK(shadersOff() && shadersOff(Order::kOverridesLast));
			Put(root / cs / "SettingsDefault.json", R"({"General":{"Enable Shaders":true}})");
			Put(root / cs / "Overrides" / "Some Mod_Global.json", R"({"General":{"Enable Shaders":false}})");
			GAMELIGHTING_CHECK(shadersOff() && !shadersOff(Order::kPlayerAlone));
			Put(root / cs / "SettingsUser.json", R"({"General":{"Enable Async":true}})");
			GAMELIGHTING_CHECK(!shadersOff());
			// 22b45290d3: from 1.4.7 on the overrides lie over the player's file, and the player's own changes over them
			GAMELIGHTING_CHECK(shadersOff(Order::kOverridesLast));
			Put(root / cs / "Overrides" / "User" / "Global.user.json", R"({"General":{"Enable Shaders":true}})");
			GAMELIGHTING_CHECK(!shadersOff(Order::kOverridesLast));
			// with no override there, the shader mod does not look at the player's changes over them
			fs::remove(root / cs / "Overrides" / "Some Mod_Global.json");
			Put(root / cs / "Overrides" / "User" / "Global.user.json", R"({"General":{"Enable Shaders":false}})");
			GAMELIGHTING_CHECK(!shadersOff(Order::kOverridesLast));
			// e8edd73c16: nor when all that lies there is an empty file, which its loader passes over
			Put(root / cs / "Overrides" / "Some Mod_LightLimitFix.json", "");
			GAMELIGHTING_CHECK(!shadersOff(Order::kOverridesLast) && !unread);
			// ... nor is one its loader refuses: nothing said, only what begins with "_", a "_metadata" that is none, a switch that is a text
			for (const char* refused : { "{}", R"({"_metadata":{"enabled":true}})", R"({"_metadata":1,"EnableLocalShadows":true})", R"({"_metadata":{"enabled":"false"},"EnableLocalShadows":true})" }) {
				Put(root / cs / "Overrides" / "Some Mod_LightLimitFix.json", refused);
				GAMELIGHTING_CHECK(!shadersOff(Order::kOverridesLast) && !unread);
			}
			Put(root / cs / "Overrides" / "Some Mod_LightLimitFix.json", R"({"EnableLocalShadows":true})");
			GAMELIGHTING_CHECK(shadersOff(Order::kOverridesLast));
			fs::remove_all(root / cs / "Overrides");
			Put(root / cs / "SettingsDefault.json", R"({"General":{"Enable Shaders":false}})");
			GAMELIGHTING_CHECK(!shadersOff());
			Put(root / cs / "SettingsUser.json", R"({"General":{"Enable Shaders":true}})");
			GAMELIGHTING_CHECK(!shadersOff());
			Put(root / cs / "SettingsUser.json", R"({"General":{"Enable Shaders":false}})");
			Put(root / cs / "SettingsDefault.json", R"({"General":{"Enable Shaders":true}})");
			GAMELIGHTING_CHECK(shadersOff() && !unread);
			for (const char* odd : { R"({"General":{"Enable Shaders":0}})", R"({"General":[]})", "{}" }) {
				Put(root / cs / "SettingsUser.json", odd);
				GAMELIGHTING_CHECK(!shadersOff() && !unread);
			}
			Put(root / cs / "SettingsUser.json", R"({"General":)");
			GAMELIGHTING_CHECK(!shadersOff() && unread);
			Put(root / cs / "SettingsDefault.json", R"({"General":{"Enable Shaders":false}})");
			unread = false;
			GAMELIGHTING_CHECK(!shadersOff() && unread);
		}
		{
			using GameLighting::Detail::DisabledAtBoot;
			using GameLighting::Detail::ForEveryFeature;
			// b99a8a319d
			GAMELIGHTING_CHECK(ForEveryFeature(L"LightingPatch_") && ForEveryFeature(L"A_Global") && ForEveryFeature(L"Plain") && !ForEveryFeature(L"LightingPatch_LightLimitFix"));
			const auto root = Game("boot", true, false);
			const auto override = std::string("{\r\n\"Disable at Boot\": {\"InverseSquareLighting\": true}\r\n}");
			bool       unread = false;
			const auto asked = [&] { return DisabledAtBoot(root, "InverseSquareLighting", GameLighting::Detail::Order::kPlayerLast, &unread); };
			GAMELIGHTING_CHECK(!asked());
			Put(root / cs / "Overrides/LightingPatch_.json", override);
			GAMELIGHTING_CHECK(asked());
			// 54a90bf854: passed over only when the record is of this very content
			const auto record = [&](const std::string& a_text) {
				const auto long_ago = std::to_string(std::time(nullptr) - 100000);
				Put(root / cs / "AppliedOverrides.json",
					std::format(R"({{"LightingPatch_Global":{{"hash":"{:x}","firstApplied":{},"lastApplied":{}}}}})", std::hash<std::string>{}(a_text), long_ago, long_ago));
			};
			record(override);
			GAMELIGHTING_CHECK(!asked());
			record("{\n\"Disable at Boot\": {\"InverseSquareLighting\": true}\n}");
			GAMELIGHTING_CHECK(!asked());
			record("another content");
			GAMELIGHTING_CHECK(asked());
			Put(root / cs / "SettingsDefault.json", override);
			Put(root / cs / "Overrides/LightingPatch_.json", R"({"Disable at Boot": {"InverseSquareLighting": 0}})");
			GAMELIGHTING_CHECK(!asked());
			GAMELIGHTING_CHECK(!unread);
			// a caller that must not be wrong takes the word of either order
			Put(root / cs / "Overrides/LightingPatch_.json", override);
			Put(root / cs / "SettingsUser.json", R"({"Disable at Boot": {"InverseSquareLighting": false}})");
			GAMELIGHTING_CHECK(!asked() && DisabledAtBoot(root, "InverseSquareLighting", std::nullopt, &unread));
		}
		{
			using GameLighting::Detail::Order;
			using GameLighting::Detail::OrderOf;
			using GameLighting::Detail::Version;
			GAMELIGHTING_CHECK(OrderOf(Version{ 1, 4, 6, 0 }, false) == Order::kPlayerLast && OrderOf(Version{ 1, 4, 7, 0 }, false) == Order::kOverridesLast);
			// its State::Load of 1.8.3 still lays the override files over the player's; from 2.0.0 on it reads none
			GAMELIGHTING_CHECK(OrderOf(Version{ 1, 8, 3, 0 }, false) == Order::kOverridesLast && OrderOf(Version{ 1, 9, 0, 0 }, false) == Order::kPlayerAlone && OrderOf(Version{ 2, 0, 0, 0 }, false) == Order::kNoDefault);
			GAMELIGHTING_CHECK(OrderOf(Version{ 2, 20, 0, 0 }, true) == Order::kOverridesLast && OrderOf(Version{ 2, 21, 0, 0 }, true) == Order::kPlayerAlone);
			GAMELIGHTING_CHECK(OrderOf(std::nullopt, false) == Order::kOverridesLast && OrderOf(std::nullopt, true) == Order::kOverridesLast);
			// Windows' own kernel32.dll names its version; no module, none
			const auto windows = GameLighting::Detail::ModuleVersion(::GetModuleHandleW(L"kernel32.dll"));
			GAMELIGHTING_CHECK(windows && (*windows)[0] >= 6 && !GameLighting::Detail::ModuleVersion(nullptr));
			// a log this game wrote, one an earlier game left, none at all; and no shader mod, no folder of its own
			const auto log = fs::temp_directory_path() / kFolder / "log/OpenShaders.log";
			Put(log, "x");
			const bool now = GameLighting::Detail::OfThisGame(log);
			fs::last_write_time(log, fs::file_time_type::clock::now() - std::chrono::hours(24));
			GAMELIGHTING_CHECK(now && !GameLighting::Detail::OfThisGame(log) && !GameLighting::Detail::OfThisGame({}) && GameLighting::Detail::OwnFolder().empty());
		}
		std::error_code ec;
		fs::remove_all(fs::temp_directory_path() / kFolder, ec);
	}

#undef GAMELIGHTING_CHECK
}
