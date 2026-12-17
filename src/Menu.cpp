// Illuminated - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// The Illuminated pages in SKSE Menu Framework's Mod Control Panel: one page per settings page, a heading per
// group, a checkbox or a pick-one list per setting. A change is saved and shows in game within a second. The look is
// the shared MenuStyle.h in candle gold.

#ifndef WIN32_LEAN_AND_MEAN
#	define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#	define NOMINMAX  // the build defines it too (xmake.lua)
#endif
#include <algorithm>
#include <atomic>
#include <string>
#include <utility>
#include <vector>

#include "Fade.h"
#include "Plugin.h"
#include "SettingsFile.h"

// SKSE Menu Framework's own header (theirs, MIT): its warnings are not ours, and ours are errors (xmake.lua) - under
// MSVC and under clang-cl, which checks every file too
#pragma warning(push, 0)
#if defined(__clang__)
#	pragma clang diagnostic push
#	pragma clang diagnostic ignored "-Weverything"
#endif
#include "SKSEMenuFramework.h"
#if defined(__clang__)
#	pragma clang diagnostic pop
#endif
#pragma warning(pop)
#include "Translation.h"
#include "MenuStyle.h"

namespace Plugin
{
	namespace
	{
		constexpr std::size_t    kMaxPages = 24;
		std::vector<std::string> gPages;
		// each page's settings in the order they are drawn: a group's settings together, the groups where each first appears
		// (the settings files list an author's mods by mod name, among the other authors', so drawn in file order an author's
		// heading came back for each run of its mods - his "yes, fix it" 2026-10-18)
		std::array<std::vector<std::size_t>, kMaxPages> gOrder;
		// Performance the last page, Choose Your Own Color right below Lights - the pages
		// up to Praedy's Staves are added in the settings files' order (RegisterMenu), Performance after the fading module's
		// pages (RegisterMenuTail); lagen.py names them
		constexpr std::string_view kPraedyPage = "Praedy's Staves";
		constexpr std::string_view kItemsPage = "Choose Your Own Color";
		constexpr std::string_view kPerformancePage = "Performance";
		std::string                gCSLight;  // the CS Light plugin that is loaded, if one is

		const ImGuiMCP::ImVec4 kWarn{ 1.0f, 0.72f, 0.3f, 1.0f };
		// every shown line goes through T(): Translation.json beside Settings.txt (lagen.py writes the English one)
		using Translation::T;

		// "Default to ENB Light Settings" sits under the Version heading, greyed where it does nothing: ENB Light not loaded, or
		// Vanilla, which draws no ENB light
		constexpr std::string_view kYieldENBId = "IlluminatedYieldENBLight";
		// the hand shadow style means nothing while her lights cast no shadow
		constexpr std::string_view kHandShadowsId = "IlluminatedHandShadowStyle";
		constexpr std::string_view kVersionGroup = "Version";  // lagen.py: the first heading on Lights

		bool YieldUsable() { return ENBLightLoaded() && LightingFound() != Lighting::kVanilla; }

		// a pick-one combo whose every choice shows its own tip while the list is open
		bool ChoiceCombo(const char* a_label, int& a_value, const std::vector<const char*>& a_items, const std::vector<const char*>& a_tips)
		{
			bool       changed = false;
			const auto n = static_cast<int>(a_items.size());
			if (ImGuiMCP::BeginCombo(a_label, a_value >= 0 && a_value < n ? a_items[a_value] : "")) {
				for (int i = 0; i < n; ++i) {
					const bool selected = i == a_value;
					if (ImGuiMCP::Selectable(a_items[i], selected)) {
						a_value = i;
						changed = true;
					}
					if (i < static_cast<int>(a_tips.size()) && a_tips[i] && *a_tips[i]) {
						MenuStyle::Tip(a_tips[i]);
					}
					if (selected) {
						ImGuiMCP::SetItemDefaultFocus();
					}
				}
				ImGuiMCP::EndCombo();
			}
			return changed;
		}

		void DrawVersion()
		{
			ImGuiMCP::Text("%s", T("Lighting"));
			ImGuiMCP::SameLine();
			ImGuiMCP::TextColored(ImGuiMCP::ImVec4{ 1.0f, 0.86f, 0.55f, 1.0f }, T("Automatic - %s"), T(LightingName(LightingFound())));
			MenuStyle::Tip(T("Found by itself when the game starts: Community Shaders, ENB or Vanilla. Each keeps its own presets."));
		}

#ifdef FADE_DEBUG_PAGE
		// THE STATUS CARD AND THE DIAGNOSTICS PAGE - only in the TESTING DLL (built with FADE_DEBUG_PAGE, shipped in the PDB
		// and Source download): what the plugin found and made, for a bug report
		void DrawStatusCard()
		{
			const auto& cov = LastCoverage();
			MenuStyle::Status(true, std::format("{} - {} config file(s), {} lit model(s)", RecordRoute() ? T("Lights through the game's own light records") : T("Lights through Light Placer"),
										cov.files, cov.models.size())
										.c_str());
		}

		void __stdcall RenderDiagnostics()
		{
			const MenuStyle::Page style;
			const auto&           cov = LastCoverage();
			MenuStyle::Header(MenuStyle::Icon::kBulb, T("Found"));
			ImGuiMCP::Text(T("Lighting: %s (inverse square lights: %s)"), T(LightingName(LightingFound())), InverseSquare() ? T("yes") : T("no"));
			// Vanilla and ENB always take the game's own records, Light Placer or not
			ImGuiMCP::Text(T("Route: %s (%s)"), RecordRoute() ? T("the game's own light records") : T("Light Placer"), RecordRouteWhy());
			ImGuiMCP::Text(T("CS Light: %s"), gCSLight.empty() ? T("not loaded") : gCSLight.c_str());
			ImGuiMCP::Text(T("Configs: %zu file(s), %zu lit model(s), %zu shader name(s)"), cov.files, cov.models.size(), cov.shaders.size());
			MenuStyle::Header(MenuStyle::Icon::kBulb, T("Made"));
			ImGuiMCP::Text(T("Automatic lights: %zu, for %zu spell(s) without a patch"), AutoLightCount(), AutoCastingCount());
			ImGuiMCP::Text(T("Ground lights: %zu now, %zu made"), GroundLightCount(), GroundLightsMade());
			ImGuiMCP::Text(T("Art lights: %zu lit, %zu kept, %zu made"), ArtLightsLitNow(), ArtLightCount(), ArtLightsMade());
			MenuStyle::Header(MenuStyle::Icon::kBulb, T("Hands and the log"));
			ImGuiMCP::TextWrapped("%s", T("Each hand's lights right now and the debug log switch are on the Fading - debug page."));
		}
#endif

		// the hover text: the setting's own tip, and a restart-only setting says so there (no line of text under it - his
		// word: "all of the subtext in lights menu is not needed")
		void SettingTip(const Setting& a_s, std::size_t a_tip)
		{
			const char* tip = a_tip < a_s.tips.size() && !a_s.tips[a_tip].empty() ? T(a_s.tips[a_tip].c_str()) : "";
			if (a_s.restart) {
				MenuStyle::Tip(std::format("{}{}{}", tip, *tip ? "\n" : "", T("(takes effect the next time the game starts)")).c_str());
			} else if (*tip) {
				MenuStyle::Tip(tip);
			}
		}

		void SetById(std::string_view a_id, int a_value);

		constexpr std::string_view kDynamicLightingId = "IlluminatedDynamicLighting";
		constexpr std::string_view kPulseShapesId = "IlluminatedPulseShapes";

		// Dynamic Lighting as one pick of three: Off, Regular (the pulsing as before), Cinematic (a shape per kind of spell)
		void DrawDynamicLighting(const Setting& a_s)
		{
			const std::vector<const char*> items{ T("Off"), T("Regular"), T("Cinematic") };
			const std::vector<const char*> tips{ T("Steady lights, no pulse or flicker."),
				T("Lights pulse the classic way: fire crackles, absorb spells beat, the rest breathe gently."),
				T("Each kind of spell pulses its own way (fire flickers, shock snaps); with Light Placer it pulses like Regular.") };
			int                            v = a_s.value.load() == 0 ? 0 : SettingValue(kPulseShapesId, 0) != 0 ? 2 :
			                                                                                                      1;
			if (ChoiceCombo(T(a_s.label.c_str()), v, items, tips)) {
				SetById(kPulseShapesId, v == 2 ? 1 : 0);
				SetById(kDynamicLightingId, v == 0 ? 0 : 1);
			}
			MenuStyle::Tip(tips[static_cast<std::size_t>(v)]);
		}

		void DrawSetting(std::size_t a_index, Setting& a_s)
		{
			ImGuiMCP::PushID(static_cast<int>(a_index));
			if (!SettingAvailable(a_s)) {
				ImGuiMCP::TextDisabled(T("%s - not installed"), T(a_s.label.c_str()));
				ImGuiMCP::PopID();
				return;
			}
			const auto is = [&a_s](std::string_view a_id) { return LightKit::SameText(a_s.id, a_id); };
			if (is(kPulseShapesId) || (is(kDynamicLightingId) && SettingValue(kPulseShapesId, -1) >= 0)) {
				if (is(kDynamicLightingId)) {
					DrawDynamicLighting(a_s);
				}
				ImGuiMCP::PopID();
				return;
			}
			// on Community Shaders with Light Placer its own shadows cast from the hands: Dynamic only, the style cannot change it
			const bool csStyle = is(kHandShadowsId) && ShadowSystem() && !RecordRoute();
			const bool greyed = (is(kYieldENBId) && !YieldUsable()) || (is(kHandShadowsId) && (!HandAndStaffShadows() || csStyle));
			ImGuiMCP::BeginDisabled(greyed);
			if (a_s.isSlider) {
				// live while it is dragged, on its step, not only once the click is released - SetSetting queues one task however
				// many steps it moves
				int v = a_s.value.load();
				ImGuiMCP::SliderInt(T(a_s.label.c_str()), &v, a_s.minValue, a_s.maxValue, "%d%%");
				const bool released = ImGuiMCP::IsItemDeactivatedAfterEdit();
				if (v = AllowedValue(a_s, v); v != a_s.value) {
					SetSetting(a_index, v, false);  // applied at once, written when it is let go
				}
				if (released) {
					SetSetting(a_index, a_s.value.load());
				}
				SettingTip(a_s, 0);
			} else if (a_s.isChoice) {
				std::vector<const char*> items;
				for (const auto& c : a_s.choices) {
					items.push_back(T(c.c_str()));
				}
				// each choice its own tip in the open list when the settings file gives every choice one
				std::vector<const char*> tips;
				if (a_s.tips.size() == a_s.choices.size() && std::ranges::none_of(a_s.tips, &std::string::empty)) {
					for (const auto& t : a_s.tips) {
						tips.push_back(T(t.c_str()));
					}
				}
				// the style shows what is drawn there (Dynamic), not a saved pick it cannot honor
				int v = csStyle ? 0 : a_s.value.load();
				if (ChoiceCombo(T(a_s.label.c_str()), v, items, tips)) {
					SetSetting(a_index, v);
				}
				// the choice's own tip when the settings file gives one, else the setting's
				const auto choice = static_cast<std::size_t>((std::max)(csStyle ? 0 : a_s.value.load(), 0));
				SettingTip(a_s, choice < a_s.tips.size() && !a_s.tips[choice].empty() ? choice : 0);
			} else {
				bool on = a_s.value != 0;
				if (ImGuiMCP::Checkbox(T(a_s.label.c_str()), &on)) {
					SetSetting(a_index, on ? 1 : 0);
				}
				SettingTip(a_s, 0);
			}
			ImGuiMCP::EndDisabled();
			ImGuiMCP::PopID();
		}

		// one setting by its id, the way the menu sets it; a setting that is not installed or not there is left alone
		void SetById(std::string_view a_id, int a_value)
		{
			auto& settings = Settings();
			for (std::size_t i = 0; i < settings.size(); ++i) {
				if (LightKit::SameText(settings[i].id, a_id) && SettingAvailable(settings[i])) {
					if (const int v = AllowedValue(settings[i], a_value); v != settings[i].value) {
						SetSetting(i, v);
					}
					return;
				}
			}
		}

		// ------------------------------------------------------------------ the player's own presets, one set per lighting
		// a player's presets belong to the lighting they were made on, so a switch of lighting mid save keeps each set apart.
		// A preset is every setting's value, saved under a name in
		// Presets.ini beside the settings file, in a section of the lighting it was made on ([Vanilla|My preset]); the menu
		// shows only the presets of the lighting found now. The file is read once on the main thread (RegisterMenu) and
		// written by an SKSE task from a copy - never file work on the menu's thread; the list in memory is under a lock.
		struct UserPreset
		{
			std::string                        name;
			std::map<std::string, std::string> values;  // a setting's ini key (lower case) -> its value
		};
		using PresetList = std::vector<std::pair<std::string, UserPreset>>;  // by section "<lighting>|<name>", in file order
		std::mutex gPresetLock;
		PresetList gPresets;  // under gPresetLock

		fs::path PresetsPath() { return OurFolder() / "Presets.ini"; }

		// the file is there and was not read whole: a save of this session's presets would write over the player's others
		std::atomic_bool gPresetsUnread{ false };
		// every such read held only a few letters that are not UTF-8: its presets are read
		std::atomic_bool gPresetsDamaged{ false };
		// the start's read found no file (a first preset)
		std::atomic_bool gPresetsAbsent{ false };

		// every preset in the file, by section "<lighting>|<name>", in file order
		std::vector<std::pair<std::string, UserPreset>> ReadPresets()
		{
			std::vector<std::pair<std::string, UserPreset>> out;
			const auto                                      file = SettingsFile::Whole(PresetsPath());
			gPresetsAbsent = file.state == SettingsFile::State::kAbsent;
			if (file.Unreadable()) {
				const bool before = gPresetsUnread.exchange(true);
				gPresetsDamaged = file.Damaged() && (!before || gPresetsDamaged);
				if (!before) {
					SKSE::log::warn("presets: {} is there but {}: {}no preset is saved this session and the file is left as it is",
						Fade::PathText(PresetsPath()), file.why, file.Damaged() ? "its presets are read, but " : "");
				}
			}
			auto        in = SettingsFile::Lines(file.text);
			std::string line;
			for (bool first = true; std::getline(in, line); first = false) {
				if (first && line.starts_with("\xEF\xBB\xBF")) {
					line.erase(0, 3);  // a file saved "UTF-8 with BOM" would lose its first section
				}
				const auto t = Trim(line);
				if (t.empty() || t[0] == ';' || t[0] == '#') {
					continue;
				}
				if (t.front() == '[' && t.back() == ']') {
					const auto section = t.substr(1, t.size() - 2);
					const auto bar = section.find('|');
					if (bar != std::string::npos && bar + 1 < section.size()) {
						out.push_back({ section.substr(0, bar), UserPreset{ section.substr(bar + 1), {} } });
					}
					continue;
				}
				const auto eq = t.find('=');
				if (eq != std::string::npos && !out.empty()) {
					out.back().second.values[Lower(Trim(t.substr(0, eq)))] = Trim(t.substr(eq + 1));
				}
			}
			return out;
		}

		void WritePresets(const PresetList& a_all)
		{
			if (gPresetsUnread) {
				SKSE::log::warn("presets: not saved - {} was not read whole this session", Fade::PathText(PresetsPath()));
				return;
			}
			std::ostringstream text;
			text << "; " << kOurFolder << " - the presets saved in the menu, one set per lighting. Written by the menu.\n";
			for (const auto& [lighting, p] : a_all) {
				text << "\n[" << lighting << "|" << p.name << "]\n";
				for (const auto& [k, v] : p.values) {
					text << k << "=" << v << "\n";
				}
			}
			std::error_code ec;
			fs::create_directories(PresetsPath().parent_path(), ec);
			// written beside the file and moved over it: a crash or a full disk mid-write leaves the old presets
			const int cause = SettingsFile::Save(PresetsPath(), text, gPresetsAbsent);
			if (cause == EEXIST) {
				gPresetsUnread = true;
				SKSE::log::warn("presets: {} was made after the game started and was never read - it is left as it is, no preset is saved this session", Fade::PathText(PresetsPath()));
			} else if (cause != 0) {
				SKSE::log::warn("presets: {} could not be written ({})", Fade::PathText(PresetsPath()), SettingsFile::Cause(cause));
			}
		}

		// the caller holds gPresetLock: the file is written on the main thread from this copy
		void WritePresetsSoon()
		{
			if (auto* tasks = SKSE::GetTaskInterface()) {
				tasks->AddTask([all = gPresets]() { LightKit::Guarded("presets save", [&all]() { WritePresets(all); }); });
			}
		}

		void SavePreset(const std::string& a_name)
		{
			std::lock_guard   lock(gPresetLock);
			const std::string lighting = LightingName(LightingFound());
			UserPreset        p{ a_name, {} };
			for (const auto& s : Settings()) {
				p.values[Lower(s.ini)] = std::to_string(s.value.load());
			}
			std::erase_if(gPresets, [&](const auto& e) { return e.first == lighting && Lower(e.second.name) == Lower(a_name); });
			gPresets.push_back({ lighting, std::move(p) });
			WritePresetsSoon();
			SKSE::log::info("presets: '{}' saved for {}", a_name, lighting);
		}

		void LoadPreset(const UserPreset& a_preset)
		{
			auto& settings = Settings();
			for (std::size_t i = 0; i < settings.size(); ++i) {
				const auto it = a_preset.values.find(Lower(settings[i].ini));
				int        v = 0;
				if (it != a_preset.values.end() && ParseInt(it->second, v) && SettingAvailable(settings[i])) {
					if (const int allowed = AllowedValue(settings[i], v); allowed != settings[i].value) {
						SetSetting(i, allowed);
					}
				}
			}
			SKSE::log::info("presets: '{}' loaded", a_preset.name);
		}

		void DeletePreset(const std::string& a_name)
		{
			std::lock_guard   lock(gPresetLock);
			const std::string lighting = LightingName(LightingFound());
			// the same comparison as SavePreset (case left out), so a hand-edited name is found by both
			std::erase_if(gPresets, [&](const auto& e) { return e.first == lighting && Lower(e.second.name) == Lower(a_name); });
			WritePresetsSoon();
		}

		// presets: one click sets the sliders and the switches that shape the look together (Subtle, Default, Cinematic).
		// -1 leaves a setting as the player has it.
		// the HexRim collection ships no Illuminated settings of its own: its spell art and the HexRim patches, the rest as made
		void DrawConfigPresets()
		{
			MenuStyle::Header(MenuStyle::Icon::kBulb, T("Presets"));
			if (ImGuiMCP::Button(T("HexRim"))) {
				SetById("IlluminatedBrightness", 100);
				SetById("IlluminatedReach", 100);
				SetById("IlluminatedDynamicLighting", 1);
				SetById("IlluminatedHandLights", 0);
				SetById("IlluminatedStreamLights", 1);
				SetById("IlluminatedFireArt", 2);   // Embers XD
				SetById("IlluminatedFrostArt", 1);  // Kittytail
				SetById("IlluminatedHealingArt", 1);
				SetById("IlluminatedShockArt", 1);
				// the HexRim patches are data options (Configs: Kittytail, Other Mods)
				for (const char* id : { "IlluminatedAstralMagic2", "IlluminatedConstellationMagic", "IlluminatedFrostbittenDreamsMagic",
						 "IlluminatedHolyTemplarMagic", "IlluminatedWinterWonderlandMagic", "IlluminatedWildwakerMagic",
						 "IlluminatedDragonsUseThuum", "IlluminatedTheRestlessDead" }) {
					SetById(id, 1);
				}
			}
			MenuStyle::Tip(T("Set up for the HexRim collection: its spell art (Embers XD, Kittytail's VFX) and every HexRim patch on."));
		}

		void DrawPresets()
		{
			struct Preset
			{
				const char* name;
				const char* tip;
				int         brightness, reach, flicker, hands, streams;
			};
			// no color look with them (no Light colors pick): every light keeps its own color
			const Preset presets[] = {
				{ T("Subtle"), T("Softer lights that stay close to the spell."), 75, 80, 1, -1, -1 },
				{ T("Default"), T("Every light as it was made."), 100, 100, 1, 0, 1 },
				{ T("Cinematic"), T("Brighter lights that reach further."), 150, 120, 1, -1, -1 },
			};
			MenuStyle::Header(MenuStyle::Icon::kBulb, T("Presets"));
			for (std::size_t i = 0; i < std::size(presets); ++i) {
				const auto& p = presets[i];
				if (i) {
					ImGuiMCP::SameLine();
				}
				if (ImGuiMCP::Button(p.name)) {
					SetById("IlluminatedBrightness", p.brightness);
					SetById("IlluminatedReach", p.reach);
					SetById("IlluminatedDynamicLighting", p.flicker);
					if (p.hands >= 0) {
						SetById("IlluminatedHandLights", p.hands);
					}
					if (p.streams >= 0) {
						SetById("IlluminatedStreamLights", p.streams);
					}
				}
				MenuStyle::Tip(p.tip);
			}
			// the player's own presets, for the lighting found now
			static char name[48]{};
			ImGuiMCP::SetNextItemWidth(220.0f);
			ImGuiMCP::InputTextWithHint("##presetName", T("Name a preset"), name, sizeof(name));
			ImGuiMCP::SameLine();
			const std::string typed = Trim(name);
			ImGuiMCP::BeginDisabled(typed.empty() || typed.find_first_of("[]|=") != std::string::npos);
			if (ImGuiMCP::Button(T("Save as preset"))) {
				SavePreset(typed);
				name[0] = '\0';
			}
			ImGuiMCP::EndDisabled();
			const char* const saveFmt = T("Saves every setting as it is now under this name, for %s. Each lighting keeps its own presets.");
			const char* const lightingName = T(LightingName(LightingFound()));
			std::string       saveTip(static_cast<std::size_t>((std::max)(std::snprintf(nullptr, 0, saveFmt, lightingName), 0)) + 1, '\0');
			std::snprintf(saveTip.data(), saveTip.size(), saveFmt, lightingName);
			MenuStyle::Tip(saveTip.c_str());
			std::vector<UserPreset> mine;
			{
				std::lock_guard   lock(gPresetLock);
				const std::string lighting = LightingName(LightingFound());
				for (const auto& [l, p] : gPresets) {
					if (l == lighting) {
						mine.push_back(p);
					}
				}
			}
			for (std::size_t i = 0; i < mine.size(); ++i) {
				ImGuiMCP::PushID(static_cast<int>(1000 + i));
				if (ImGuiMCP::Button(mine[i].name.c_str())) {
					LoadPreset(mine[i]);
				}
				MenuStyle::Tip(T("Load this preset."));
				ImGuiMCP::SameLine();
				if (ImGuiMCP::SmallButton(T("Delete"))) {
					DeletePreset(mine[i].name);
				}
				ImGuiMCP::PopID();
			}
		}

		// (the soul gem pick - None / Vanilla / Praedy's - left with the soul gems: Soul Gem Hub lights them). An older install's
		// settings file may
		// still name its two settings: they are not drawn
		constexpr std::string_view kRetiredSettings[]{ "IlluminatedSoulGems", "IlluminatedPraedys" };

		[[nodiscard]] bool Retired(std::string_view a_id)
		{
			return std::ranges::contains(kRetiredSettings, a_id);
		}

		// the test window's ask (DevBench illuminated.control settingspopup): open the popup of the n-th Settings button drawn, once
		std::atomic_int gTestPopup{ -1 };
		bool            gInTestWindow = false;  // the render thread's: that window is being drawn
		int             gButtonsSeen = 0;

		void DrawPage(std::size_t a_page)
		{
			if (a_page >= gPages.size()) {
				return;
			}
			const MenuStyle::Page style;
			const auto&           page = gPages[a_page];
			// a settings file held unread, one line each: only what is saved to that file stays unsaved this session, the rest saves
			if (IniDamaged()) {
				MenuStyle::Warning(T("The settings file has a few letters that are not UTF-8 text (the log names it). Its readable values are used, and a damaged value is skipped, so that setting keeps the value it already had (its default when nothing set it before). Changes to the menu's settings work only for this session and are not saved, and the file is left as it was. Fix those letters, save the file as UTF-8 and restart the game to save changes again."));
			} else if (IniUnread()) {
				MenuStyle::Warning(T("The settings file could not be read (the log names it). Changes to the menu's settings work this session but are not saved, and the file is left as it was."));
			}
			if (gPresetsDamaged) {
				MenuStyle::Warning(T("The presets file has a few letters that are not UTF-8 text. Its readable presets are used. Presets saved or deleted here work only for this session and are not saved, and the file is left as it was. Fix those letters, save the file as UTF-8 and restart the game to save presets again."));
			} else if (gPresetsUnread) {
				MenuStyle::Warning(T("The presets file could not be read. Presets saved or deleted here work this session but are not saved, and the file is left as it was."));
			}
			if (Fade::FadingDamaged()) {
				MenuStyle::Warning(T("The Fading file has a few letters that are not UTF-8 text. Its readable values are used, and a damaged value is skipped, so that setting keeps the value it already had (its default when nothing set it before). Changes on the Fading and HUD pages work only for this session and are not saved, and the file is left as it was. Fix those letters, save the file as UTF-8 and restart the game to save changes again."));
			} else if (Fade::FadingUnread()) {
				MenuStyle::Warning(T("The Fading file could not be read. Changes on the Fading and HUD pages work this session but are not saved, and the file is left as it was."));
			}
			if (Fade::Items::Damaged()) {
				MenuStyle::Warning(T("The Choose Your Own Color file has a few letters that are not UTF-8 text. Its readable colors are used. Colors picked there work only for this session and are not saved, and the file is left as it was. Fix those letters, save the file as UTF-8 and restart the game to save colors again."));
			} else if (Fade::Items::Unread()) {
				MenuStyle::Warning(T("The Choose Your Own Color file could not be read. Colors picked there work this session but are not saved, and the file is left as it was."));
			}
			if (Fade::Tuning::Damaged()) {
				MenuStyle::Warning(T("An Advanced Settings file of this mod has a few letters that are not UTF-8 text (the log names it). Its readable values are used, and a damaged value is skipped, so that setting keeps the value it already had (its default when nothing set it before). The file is left as it was. Fix those letters, save the file as UTF-8 and restart the game to clear this."));
			}
			if (const auto unread = Fade::Tuning::Unread(); !unread.empty()) {
				MenuStyle::Warning(Translation::Fill(T("An Advanced Settings file of this mod could not be read: {}. Its values are not used this session, and the file is left as it was."), unread).c_str());
			}
			// no status lines here (the Version heading shows the lighting found; devbench and the log still say it); CS Light
			// loaded stays one warning line, its how-to in the hover text. The Version heading (the lighting found + "Default to
			// ENB Light Settings") comes first, then Presets, drawn when the first heading after Version starts
			bool       presetsDrawn = a_page != 0;
			const auto presets = [&] {
				if (presetsDrawn) {
					return;
				}
				presetsDrawn = true;
				DrawPresets();
				if (!gCSLight.empty()) {
					ImGuiMCP::TextColored(kWarn, T("%s is loaded."), gCSLight.c_str());
					MenuStyle::Tip(T(
						"CS Light is not needed. With it installed, untick its Magic FX, Mysticism, Bound Weapons, Praedy Staves and Misc Effects options."));
				}
			};
			std::string group;
			auto&       settings = Settings();
			for (const auto& n : Notes()) {
				if (n.page == page) {
					ImGuiMCP::TextColored(kWarn, "%s", T(n.label.c_str()));
					ImGuiMCP::TextWrapped("%s", T(n.text.c_str()));
				}
			}
			if (page == "Configs") {
				DrawConfigPresets();
			}
			std::string_view drawn;           // the setting drawn last: one that follows it goes on its line
			float            column{ 0.0f };  // where a dropdown beside its switch stands: a second one goes under it
			bool             beside{ false };
			std::string      sub;
			// on Configs a switch's sliders sit behind a Settings button on its line; a dropdown that follows one of them still
			// stands beside the button
			const bool                    behindButton = page == "Configs";
			std::vector<std::string_view> hidden;
			const auto&                   order = gOrder[a_page];
			for (std::size_t at = 0; at < order.size(); ++at) {
				const std::size_t i = order[at];
				auto&             s = settings[i];
				if (s.group != group) {
					if (s.group != kVersionGroup) {
						presets();
					}
					group = s.group;
					MenuStyle::Header(MenuStyle::Icon::kBulb, T(group.c_str()));
					if (group == kVersionGroup) {
						DrawVersion();
#ifdef FADE_DEBUG_PAGE
						DrawStatusCard();
#endif
					}
					sub.clear();
				}
				if (s.sub != sub) {
					sub = s.sub;
					if (!sub.empty()) {
						ImGuiMCP::TextDisabled("%s", T(sub.c_str()));
					}
				}
				const bool wasBeside = std::exchange(beside, false);
				if (s.follows.empty()) {
					hidden.clear();
				} else {
					if (!SettingAvailable(s)) {
						continue;
					}
					if (behindButton && s.isSlider && s.follows == drawn) {
						// this slider and the sliders right after it that follow the same switch or one of these sliders
						std::vector<std::size_t> inPopup{ i };
						hidden.assign({ std::string_view(s.id) });
						std::size_t next = at + 1;
						for (; next < order.size(); ++next) {
							const auto& n = settings[order[next]];
							// a slider under another heading leaves the popup, so the normal loop draws that heading above it
							if (!n.isSlider || n.group != s.group || n.sub != s.sub || (n.follows != drawn && !std::ranges::contains(hidden, std::string_view(n.follows)))) {
								break;
							}
							hidden.push_back(n.id);
							if (SettingAvailable(n)) {
								inPopup.push_back(order[next]);
							}
						}
						ImGuiMCP::SameLine(0.0f, 24.0f);
						ImGuiMCP::PushID(s.id.c_str());
						const int  wanted = gInTestWindow ? gTestPopup.load() : -1;
						const bool asked = wanted >= 0 && gButtonsSeen++ == wanted;
						if (ImGuiMCP::SmallButton(T("Settings")) || asked) {
							if (asked) {
								gTestPopup = -1;
							}
							ImGuiMCP::OpenPopup("sliders");
						}
						MenuStyle::Tip(T("Opens this option's brightness settings."));
						if (ImGuiMCP::BeginPopup("sliders")) {
							for (const std::size_t k : inPopup) {
								ImGuiMCP::SetNextItemWidth(220.0f);
								DrawSetting(k, settings[k]);
							}
							ImGuiMCP::EndPopup();
						}
						ImGuiMCP::PopID();
						at = next - 1;
						continue;  // drawn stays the switch: a dropdown after the sliders still stands beside the button
					}
					if (s.follows == drawn || std::ranges::contains(hidden, std::string_view(s.follows))) {  // beside the setting it follows; on its own line when that one is not installed
						if (wasBeside) {
							ImGuiMCP::SetCursorPosX(column);
						} else {
							ImGuiMCP::SameLine(0.0f, 24.0f);
							column = ImGuiMCP::GetCursorPosX();
						}
						ImGuiMCP::SetNextItemWidth(220.0f);
						beside = true;
					}
				}
				DrawSetting(i, s);
				drawn = SettingAvailable(s) ? std::string_view(s.id) : std::string_view{};  // nothing goes beside a "not installed" line
			}
			presets();
		}

		template <std::size_t I>
		void __stdcall Page()
		{
			LightKit::Guarded("menu page", [] { DrawPage(I); });
		}

		constexpr SKSEMenuFramework::Model::RenderFunction kPageFunctions[kMaxPages] = {
			Page<0>, Page<1>, Page<2>, Page<3>, Page<4>, Page<5>, Page<6>, Page<7>, Page<8>, Page<9>, Page<10>, Page<11>,
			Page<12>, Page<13>, Page<14>, Page<15>, Page<16>, Page<17>, Page<18>, Page<19>, Page<20>, Page<21>, Page<22>, Page<23>
		};

		// the settings file's Choose Your Own Color page (Spells Without a Patch), then the list of spells, staves and weapons
		std::size_t gItemsAt = kMaxPages;  // gPages' index of that page (kMaxPages: none)

		void __stdcall ItemsPage()
		{
			DrawPage(gItemsAt);
			Fade::Items::Render();
		}

		// devbench only, never saved: one page drawn in a window of its own, so a test draws (and the translator reads) its lines
		// without the framework's own list (Dynamic Wards' menuPage way); -1 closed
		std::atomic_int                            gTestPage{ -1 };
		SKSEMenuFramework::Model::WindowInterface* gTestWindow = nullptr;

		void __stdcall DrawTestWindow()
		{
			const auto page = gTestPage.load();
			gButtonsSeen = 0;
			ImGuiMCP::SetNextWindowPos(ImGuiMCP::ImVec2(40.0f, 20.0f), ImGuiMCP::ImGuiCond_Always);
			ImGuiMCP::SetNextWindowSize(ImGuiMCP::ImVec2(820.0f, 1040.0f), ImGuiMCP::ImGuiCond_Always);
			if (ImGuiMCP::Begin("Illuminated (test)", nullptr, ImGuiMCP::ImGuiWindowFlags_NoCollapse) && page >= 0 &&
				static_cast<std::size_t>(page) < gPages.size()) {
				// guarded inside Begin / End, so a throw never leaves the window open on ImGui's stack
				gInTestWindow = true;
				LightKit::Guarded("menu: test window", [page] {
					if (static_cast<std::size_t>(page) == gItemsAt) {
						ItemsPage();
					} else {
						DrawPage(static_cast<std::size_t>(page));
					}
				});
				gInTestWindow = false;
			}
			ImGuiMCP::End();
		}
	}

	bool ShowTestPopup(int a_button)
	{
		const bool open = gTestWindow && gTestPage.load() >= 0;
		gTestPopup = open && a_button >= 0 ? a_button : -1;
		return open;
	}

	std::string ShowTestPage(int a_page)
	{
		if (!gTestWindow) {
			return {};
		}
		const bool open = a_page >= 0 && static_cast<std::size_t>(a_page) < gPages.size();
		const int  next = open ? a_page : -1;
		if (gTestPage.exchange(next) != next) {
			gTestPopup = -1;  // one asked for on the page before is never opened on another; on the same page it stands
		}
		gTestWindow->IsOpen = open;
		return open ? gPages[static_cast<std::size_t>(a_page)] : std::string("closed");
	}

	void RegisterMenu()
	{
		SKSE::log::info("{}", Translation::Load("Illuminated"));
		{
			std::lock_guard       lock(gPresetLock);
			SettingsFile::Reading reading{ gPresetsUnread };
			gPresets = ReadPresets();  // here on the main thread, once: the menu never reads a file on its own thread
			reading.Done();
		}
		// its file on the drive is not enough: a framework that did not load takes every page and shows none
		if (!SKSEMenuFramework::IsInstalled() || !GetMenuFrameworkModule()) {
			SKSE::log::warn("SKSE Menu Framework is not installed or did not load, so there is no settings page - the settings INI still applies");
			return;
		}
		for (const auto name : { "CS Light.esp", "CS Light.esl" }) {
			if (PluginLoaded(name)) {
				gCSLight = name;
			}
		}
		gPages.clear();
		const auto&                     settings = Settings();
		std::unordered_set<std::string> seen;  // the pages in the order they are first named, each once (a retired setting names none)
		for (const auto& s : settings) {
			if (!Retired(s.id) && seen.insert(s.page).second) {
				gPages.push_back(s.page);
			}
		}
		if (gPages.size() > kMaxPages) {
			SKSE::log::warn("settings name {} pages; the menu shows the first {}", gPages.size(), kMaxPages);
			gPages.resize(kMaxPages);
		}
		// Praedy's Staves right below Configs: its own settings file is read after Settings.txt, which names Shadows after Configs
		if (const auto praedy = std::ranges::find(gPages, kPraedyPage); praedy != gPages.end()) {
			if (const auto configs = std::ranges::find(gPages, std::string_view{ "Configs" }); configs != gPages.end() && configs + 1 < praedy) {
				std::rotate(configs + 1, praedy, praedy + 1);
			}
		}
		for (std::size_t p = 0; p < gPages.size(); ++p) {
			std::vector<std::size_t>      onPage;
			std::vector<std::string_view> groups;
			for (std::size_t i = 0; i < settings.size(); ++i) {
				if (settings[i].page == gPages[p] && !Retired(settings[i].id)) {
					onPage.push_back(i);
					groups.push_back(settings[i].group);
				}
			}
			gOrder[p].clear();
			for (const auto at : ConfigText::GroupedOrder(groups)) {
				gOrder[p].push_back(onPage[at]);
			}
		}
		MenuStyle::gTheme = MenuStyle::MakeTheme(0xFFC94D);  // candle gold
		// the framework may keep the pointer: the text lives for the whole session (a temporary's c_str() would dangle)
		static const std::string kSection(kOurFolder);
		// the pages are added on the main thread, where their names are read off the game's translator (Translation::WhenReady)
		std::vector<std::pair<const char*, SKSEMenuFramework::Model::RenderFunction>> added;
		// Praedy's Staves only with Praedy's Staves AIO loaded (its settings file ships in the main download since the merge, so
		// only its plugin says it is installed: "Praedy's StavesAIO..." - read off his install, the Legacy of the Dragonborn
		// version -, or a Patch Hub patch, "Praedystaves..." / "PraedyStaves...", which needs it as a master - his "yes, fix it"
		// 2026-10-18). It was moved right below Configs above
		const bool withPraedys = PraedyStavesLoaded();
		gItemsAt = kMaxPages;
		for (std::size_t i = 0; i < gPages.size(); ++i) {
			if (gPages[i] == kItemsPage) {
				gItemsAt = i;
				// a page of its own to search for a spell or weapon and change its lights (FadeItems.cpp)
				added.emplace_back(kItemsPage.data(), LightKit::GuardedDraw<ItemsPage>);
				continue;
			}
			if (gPages[i] == kPerformancePage) {
				continue;
			}
			if (gPages[i] == kPraedyPage && !withPraedys) {
				SKSE::log::info("menu: no Praedy's Staves AIO plugin loaded - its page is left out");
				continue;
			}
			added.emplace_back(gPages[i].c_str(), kPageFunctions[i]);
		}
		Translation::WhenReady([added = std::move(added)]() {
			SKSEMenuFramework::SetSection(Translation::MenuName(kSection.c_str()));
			for (const auto& [name, draw] : added) {
				SKSEMenuFramework::AddSectionItem(Translation::MenuName(name), draw);
			}
		});
		gTestWindow = SKSEMenuFramework::AddWindow(LightKit::GuardedDraw<DrawTestWindow>, false);
		SKSE::log::info("menu: {} page(s) added to SKSE Menu Framework {}", gPages.size(), SKSEMenuFramework::GetMenuFrameworkVersion());
	}

	// after the fading module's pages (HUD, Fading): Performance, the last page
	void RegisterMenuTail()
	{
		if (!SKSEMenuFramework::IsInstalled() || !GetMenuFrameworkModule()) {
			return;
		}
		static const std::string kSection(kOurFolder);
		Translation::WhenReady([]() {
			SKSEMenuFramework::SetSection(Translation::MenuName(kSection.c_str()));
			for (std::size_t i = 0; i < gPages.size(); ++i) {
				if (gPages[i] == kPerformancePage) {
					SKSEMenuFramework::AddSectionItem(Translation::MenuName(gPages[i].c_str()), kPageFunctions[i]);
				}
			}
#ifdef FADE_DEBUG_PAGE
			SKSEMenuFramework::SetSection(Translation::MenuName(kSection.c_str()));
			SKSEMenuFramework::AddSectionItem(Translation::MenuName("Diagnostics"), LightKit::GuardedDraw<RenderDiagnostics>);
#endif
		});
	}
}
