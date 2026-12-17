// Illuminated - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// The settings: what the player picks in the menu instead of in an installer.
//
// Every setting is a game global. Light Placer reads it in each light's conditions ("GetGlobalValue"), so a
// change shows in game within a second with no restart. The globals are made here, in memory, before Light Placer
// reads its configs. The player's picks live in Data\SKSE\Plugins\Illuminated\Illuminated.ini, beside the list of
// settings (*.txt, written by lagen.py).

#include "Fade.h"
#include "EnbShaderLights.h"
#include "HandMerge.h"
#include "Plugin.h"
#include "SettingsFile.h"
#include "StrangeRunes.h"
#include "VibrantLights.h"

#include <array>
#include <cstdint>
#include <fstream>
#include <utility>

namespace Plugin
{
	namespace
	{
		std::vector<Setting>            gSettings;
		Fade::StringMap<std::size_t>    gIndex;  // lower-case id -> index
		std::vector<MenuNote>           gNotes;
		std::vector<SprayMarker>        gMarkers;
		std::vector<LightCopy>          gLights;
		std::unordered_set<std::string> gLightIds;   // lower-case ids of gLights, for the duplicate check
		std::vector<char>               gAvailable;  // per setting: are the mods it needs loaded (worked out once, main thread)
		// THREADS: the lists above are filled once, by LoadSettings at data load on the main thread, before the menu is
		// registered or DevBench is answered; after that only each setting's value changes (a relaxed atomic), so readers
		// take no lock. The lock keeps two writers (the menu, DevBench on the main thread) from writing the file at once.
		std::recursive_mutex gSettingsLock;

		// the route global: every Light Placer row waits on it
		// first (lagen.py route_switch). Not a setting: no settings file names it, the menu never shows it, nothing saves it
		constexpr const char* kRouteGlobal = "IlluminatedLightPlacerRoute";
		RE::TESGlobal*        gRoute = nullptr;
		float                 gRouteValue = 0.0f;
		// 1 while a Praedy's Staves AIO plugin is loaded: the staves it re-models wear its gem light, so ours on them waits on 0
		// (gen.STAFF_LIGHTS_PRAEDY_FILE). Not a setting, like the route global
		constexpr const char* kPraedyGlobal = "IlluminatedPraedyStavesLoaded";
		RE::TESGlobal*        gPraedy = nullptr;
		std::atomic<bool>     gPraedyOn{ false };
		const std::string     kPraedyClause = LightKit::Lower(kPraedyGlobal);  // a clause's global is stored lower case
		// Strange Runes' switch (lagen.py strange_runes_switch): 1 = its runes light the casting hands and our hand rows wait on 0.
		// Read as 0 while Strange Runes is not loaded, so no row waits on a mod that is not there
		constexpr std::string_view kStrangeRunes = "IlluminatedStrangeRunesLight";
		// Lights > Hand lights (lagen.py strange_runes_switch puts our casting-art rows under it too): 0 = no hand light of ours
		constexpr std::string_view kHandLightsOn = "IlluminatedHandLightsOn";
		constexpr std::string_view kHerShadows = "IlluminatedHerShadows";
		constexpr std::string_view kHandShadows = "IlluminatedHandShadowStyle";
		// the Shadows page's Spells ticks, each with its kind bit (HandMerge.h)
		constexpr std::array<std::pair<std::string_view, std::uint32_t>, 5> kSpellShadows{ {
			{ "IlluminatedStreamShadows", HandMerge::kStreams },
			{ "IlluminatedExplosionShadows", HandMerge::kExplosions },
			{ "IlluminatedGroundShadows", HandMerge::kGround },
			{ "IlluminatedGlowShadows", HandMerge::kGlows },
			{ "IlluminatedEnchantedShadows", HandMerge::kEnchanted },
		} };
		constexpr std::string_view                                          kBurnEm = "IlluminatedBurnEmBannersLight";
		const std::string                                                   kStrangeClause = LightKit::Lower(kStrangeRunes);
		// powerofthree's ENB Lights For Effect Shaders' switch (lagen.py enbl_shaders_switch): 1 = its lights glow on FEC's bodies and
		// our rows there wait on 0 (EnbShaderLights.h gives its light back). Read as 0 while that DLL is not loaded
		constexpr std::string_view kEnbShaderLights = "IlluminatedENBShaderLights";
		const std::string          kEnbShaderClause = LightKit::Lower(kEnbShaderLights);
		// Vibrant Weapons EAE - Enchantment Lights' switch (lagen.py vibrant_switch): 1 = its own lights on Vibrant Weapons' art and our
		// rows there wait on 0 (VibrantLights.h writes its records dark while 0). Read as 0 while its plugin is not loaded
		constexpr std::string_view kVibrantLights = "IlluminatedVibrantLights";
		const std::string          kVibrantClause = LightKit::Lower(kVibrantLights);
		// the ward hand rows' switch: every ward is Dynamic Wards' when it loads, so this global reads 0 then
		const std::string                 kWardsClause = LightKit::Lower("IlluminatedWards");
		std::vector<RE::TESEffectShader*> gEnbOurs;  // our shaders it lit when the first game loaded (main thread)

		// asked after every SKSE plugin has loaded, so the answer never changes
		[[nodiscard]] bool EnbShadersHere()
		{
			static const bool here = EnbShaderLights::Installed();
			return here;
		}
		// his Performance switch: "a toggle to turn off lights completely for the entire mod" - Light Placer then
		// draws none of ours (the route global held at 0) and every pass treats every config as unlit (Coverage::ModelLit)
		constexpr std::string_view kLightsOff = "IlluminatedLightsOff";
		constexpr std::string_view kQuality = "IlluminatedQuality";  // 0 Quality, 1 Performance
		// the glows on people a spell has hit (lagen hit_glow_switch): a light per burning or frozen person, out on Performance
		constexpr std::string_view kHitGlows = "IlluminatedHitGlows";
		const std::string          kHitGlowsClause = LightKit::Lower(kHitGlows);
		// the strengths beside the main sliders (lagen.STRENGTH_IDS), 25-200 %
		constexpr std::string_view kExplosionStrength = "IlluminatedExplosionStrength";
		constexpr std::string_view kStreamStrength = "IlluminatedStreamStrength";
		constexpr std::string_view kGlowStrength = "IlluminatedBodyGlowStrength";
		constexpr std::string_view kEnchantedStrength = "IlluminatedEnchantedStrength";
		constexpr std::string_view kGroundStrength = "IlluminatedGroundStrength";

		// a light copy's kind= line (lagen.row_kind): none named is Brightness alone
		[[nodiscard]] LightKind KindOf(std::string_view a_text)
		{
			if (a_text == "explosion") {
				return LightKind::kExplosion;
			}
			if (a_text == "glow") {
				return LightKind::kGlow;
			}
			if (a_text == "ground" || a_text.starts_with("ground-")) {
				return LightKind::kGround;
			}
			return a_text == "enchanted" ? LightKind::kEnchanted : LightKind::kOther;
		}

		[[nodiscard]] float RouteNow() { return LightsOff() ? 0.0f : gRouteValue; }

		constexpr std::string_view kSettingsSection = "Settings";
		constexpr std::string_view kDetectedSection = "Detected";
		constexpr std::string_view kDetectedKey = "sPlugins";

		fs::path SettingsFolder() { return OurFolder(); }
		fs::path IniPath() { return SettingsFolder() / (std::string(kOurFolder) + ".ini"); }

		std::string Unescape(std::string_view a_text)
		{
			std::string out;
			for (std::size_t i = 0; i < a_text.size(); ++i) {
				if (a_text[i] == '\\' && i + 1 < a_text.size()) {
					++i;
					out.push_back(a_text[i] == 'n' ? '\n' : a_text[i]);
				} else {
					out.push_back(a_text[i]);
				}
			}
			return out;
		}

		void ReadSettingsFile(const fs::path& a_file)
		{
			std::ifstream in(a_file, std::ios::binary);
			if (!in) {
				SKSE::log::warn("[SETTINGS-UNREADABLE] {} | could not be opened; its settings are not counted", Fade::PathText(a_file.filename()));
				return;
			}
			std::map<std::string, std::string> block;
			std::string                        kind;
			const auto                         flush = [&]() {
				if (kind == "setting") {
					Setting s;
					s.id = block["id"];
					s.ini = block["ini"];
					s.page = block["page"];
					s.group = block["group"];
					s.label = block["label"];
					s.isChoice = block["kind"] == "choice";
					s.isSlider = block["kind"] == "slider";
					s.choices = Split(block["choices"], '|');
					ParseInt(block["default"], s.defaultValue);
					if (s.isSlider) {
						ParseInt(block["min"], s.minValue);
						ParseInt(block["max"], s.maxValue);
						ParseInt(block["step"], s.stepValue);
					}
					s.restart = block["restart"] == "1";
					s.needs = Split(block["requires"], '|');
					s.follows = block["follows"];
					s.sub = block["sub"];
					const auto& autoText = block["auto"];
					if (const auto colon = autoText.find(':'); colon != std::string::npos) {
						s.autoAll = autoText.substr(0, colon) == "and";
						s.autoPlugins = Split(std::string_view(autoText).substr(colon + 1), '|');
					}
					for (std::size_t i = 0; i < (std::max)(s.choices.size(), std::size_t{ 1 }); ++i) {
						s.tips.push_back(Unescape(block["tip" + std::to_string(i)]));
					}
					const bool shapeOk = s.isChoice ? s.choices.size() >= 2 :
					                     s.isSlider ? s.stepValue > 0 && s.minValue < s.maxValue && (std::int64_t{ s.maxValue } - s.minValue) % s.stepValue == 0 :
					                                  true;
					if (!s.id.empty() && !gIndex.contains(Lower(s.id)) && shapeOk) {
						s.value = s.defaultValue;
						gIndex[Lower(s.id)] = gSettings.size();
						gSettings.push_back(std::move(s));
					} else if (!s.id.empty() && !shapeOk) {
						SKSE::log::warn("[SETTING-SKIPPED] {} in {} | its choices or slider range do not fit", s.id, Fade::PathText(a_file.filename()));
					} else if (!s.id.empty()) {
						SKSE::log::info("[SETTING-SKIPPED] {} in {} | another settings file read first has this setting", s.id, Fade::PathText(a_file.filename()));
					}
				} else if (kind == "light") {
					LightCopy c;
					c.id = block["id"];
					c.base = block["base"];
					if (!ParseFloat(block["fade"], c.fade) || !std::isfinite(c.fade)) {
						c.fade = 0.0f;  // not given, or not a finite number
					}
					ParseInt(block["radius"], c.radius);
					if (!ParseFloat(block["cutoff"], c.cutoff) || !std::isfinite(c.cutoff)) {
						c.cutoff = 0.0f;
					}
					c.flicker = block["flicker"] == "1";
					c.kind = KindOf(block["kind"]);
					c.element = GroundElement::OfKind(block["kind"]);
					c.strengthIds = block["strengths"];
					if (!c.id.empty() && !c.base.empty() && gLightIds.insert(Lower(c.id)).second) {
						gLights.push_back(std::move(c));
					}
				} else if (kind == "note") {
					gNotes.push_back({ block["page"], block["group"], block["label"], Unescape(block["text"]) });
				} else if (kind == "marker") {
					SprayMarker m;
					m.name = Lower(block["name"]);
					m.when = ParseConditions(Split(block["when"], ';'));
					m.values = block["values"];
					gMarkers.push_back(std::move(m));
				}
				block.clear();
				kind.clear();
			};
			std::string line;
			bool        first = true;
			while (std::getline(in, line)) {
				if (std::exchange(first, false) && line.starts_with("\xEF\xBB\xBF")) {
					line.erase(0, 3);
				}
				const auto t = Trim(line);
				if (t.empty() || t[0] == '#') {
					continue;
				}
				if (t.front() == '[' && t.back() == ']') {
					flush();
					kind = t.substr(1, t.size() - 2);
					continue;
				}
				const auto eq = t.find('=');
				if (eq != std::string::npos) {
					block[t.substr(0, eq)] = t.substr(eq + 1);
				}
			}
			flush();
		}

		bool Loaded(std::string_view a_plugin)
		{
			// a setting may need an SKSE plugin with no plugin file of its own (ENB Lights For Effect Shaders): named by its DLL
			if (a_plugin.size() > 4 && LightKit::SameText(a_plugin.substr(a_plugin.size() - 4), ".dll")) {
				return REX::W32::GetModuleHandleA(std::string(a_plugin).c_str()) != nullptr;
			}
			auto* dh = RE::TESDataHandler::GetSingleton();
			return dh && (dh->LookupLoadedModByName(a_plugin) || dh->LookupLoadedLightModByName(a_plugin));
		}

		RE::TESGlobal* MakeGlobal(const std::string& a_id)
		{
			auto* g = NewForm<RE::TESGlobal>();
			if (!g) {
				return nullptr;
			}
			g->value = 0.0f;
			return RegisterEditorID(g, a_id) && RE::TESForm::LookupByEditorID<RE::TESGlobal>(a_id) == g ? g : nullptr;
		}

		// the file is there and was not read whole (locked, cut short, no text, damaged): never written over this session
		std::atomic_bool gIniUnread{ false };
		// every such read held only a few letters that are not UTF-8: its values are used
		std::atomic_bool gIniDamaged{ false };
		// the load's own read found no file (a first start)
		std::atomic_bool gIniAbsent{ false };

		// a_load: the load's own read, whose values go onto the settings (a save reads again only for the sections it does not own)
		std::map<std::string, std::map<std::string, std::string>> ReadIni(bool a_load = false)
		{
			std::map<std::string, std::map<std::string, std::string>> out;
			const auto                                                file = SettingsFile::Whole(IniPath());
			if (a_load) {
				gIniAbsent = file.state == SettingsFile::State::kAbsent;
			}
			if (file.Unreadable()) {
				const bool before = gIniUnread.exchange(true);
				gIniDamaged = file.Damaged() && (!before || gIniDamaged);
				if (!before) {
					SKSE::log::warn("settings: {} is there but {}: {} this session and the file is left as it is", Fade::PathText(IniPath()), file.why,
						file.Damaged() ? "its values are used" : "the defaults are used");
				}
			}
			auto        in = SettingsFile::Lines(file.text);
			std::string line, section;
			bool        first = true;
			while (std::getline(in, line)) {
				if (first && line.starts_with("\xEF\xBB\xBF")) {
					line.erase(0, 3);  // a file saved "UTF-8 with BOM" would lose its first section, then be saved over
				}
				first = false;
				const auto t = Trim(line);
				if (t.empty() || t[0] == ';' || t[0] == '#') {
					continue;
				}
				if (t.front() == '[' && t.back() == ']') {
					section = Lower(t.substr(1, t.size() - 2));
					continue;
				}
				const auto eq = t.find('=');
				if (eq != std::string::npos) {
					out[section][Lower(Trim(t.substr(0, eq)))] = Trim(t.substr(eq + 1));
				}
			}
			return out;
		}

		// the saved picks onto the settings; a setting the INI does not name keeps its default
		void ApplyIni()
		{
			const auto            ini = ReadIni(true);
			const auto            sec = ini.find(Lower(kSettingsSection));
			std::set<std::string> detectedBefore;
			// a list read with a damaged name (U+FFFD, SettingsFile's mark for a byte that was no UTF-8) cannot say which mods are new:
			// none counts as newly seen that session, so a switch keeps the player's saved value
			bool detectedDamaged = false;
			if (const auto d = ini.find(Lower(kDetectedSection)); d != ini.end()) {
				if (const auto k = d->second.find(Lower(kDetectedKey)); k != d->second.end()) {
					for (auto& p : Split(k->second, '|')) {
						detectedDamaged = detectedDamaged || p.find("\xEF\xBF\xBD") != std::string::npos;
						detectedBefore.insert(Lower(p));
					}
				}
			}
			for (auto& s : gSettings) {
				int  v = s.value;
				bool fromIni = false;
				if (sec != ini.end()) {
					if (const auto it = sec->second.find(Lower(s.ini)); it != sec->second.end()) {
						int parsed = 0;
						if (ParseInt(it->second, parsed)) {
							v = parsed;
							fromIni = true;
						}
					}
				}
				if (!s.autoPlugins.empty()) {
					std::size_t have = 0;
					bool        newlySeen = false;
					for (auto& p : s.autoPlugins) {
						if (Loaded(p)) {
							++have;
							newlySeen |= !detectedDamaged && !detectedBefore.contains(Lower(p));
						}
					}
					const bool met = s.autoAll ? have == s.autoPlugins.size() : have > 0;
					// the installer ticked a detected mod for you: so does this, unless the player already decided
					// while that mod was installed
					if (met && (!fromIni || newlySeen)) {
						v = 1;
					}
				}
				s.value = AllowedValue(s, v);
			}
		}
	}

	// ------------------------------------------------------------------ Dynamic Lighting: Off / Regular / Realistic
	// the data's Dynamic Lighting (0 Off, 1 On) and the plugin's pulse pick (0 Regular, 1 Realistic) are one menu pick; under
	// Realistic the hand lights and the rows along sprays, streams and bolts take their spell kind's shape (Pulse.h,
	// RecordLights.cpp, StreamLights.cpp MoveRows) and every other light keeps the Regular flicker, as in RELight
	namespace
	{
		constexpr std::string_view kDynamicId = "IlluminatedDynamicLighting";
		constexpr std::string_view kPulseId = "IlluminatedPulseShapes";
		constexpr std::size_t      kNoSetting = static_cast<std::size_t>(-1);
		std::size_t                gDynamicAt = kNoSetting, gPulseAt = kNoSetting;

		// the record route only for now: Light Placer's lights keep the Regular pulsing until our pass shapes them too
		[[nodiscard]] bool Realistic()
		{
			return RecordRoute() && gDynamicAt < gSettings.size() && gPulseAt < gSettings.size() && gSettings[gDynamicAt].value.load() != 0 &&
			       gSettings[gPulseAt].value.load() != 0;
		}

		// a new player starts on Realistic; one who saved Dynamic Lighting keeps it (On = Regular)
		void PulseCarryOver()
		{
			const auto at = [](std::string_view a_id) {
				const auto it = gIndex.find(Lower(a_id));
				return it == gIndex.end() ? kNoSetting : it->second;
			};
			gDynamicAt = at(kDynamicId);
			gPulseAt = at(kPulseId);
			if (gDynamicAt == kNoSetting || gPulseAt == kNoSetting) {
				return;
			}
			const auto ini = ReadIni();
			const auto sec = ini.find(Lower(kSettingsSection));
			const auto saved = [&](std::size_t a_index) { return sec != ini.end() && sec->second.contains(Lower(gSettings[a_index].ini)); };
			if (saved(gPulseAt)) {
				return;
			}
			if (saved(gDynamicAt)) {
				gSettings[gPulseAt].value = 0;
			} else {
				gSettings[gDynamicAt].value = 1;
				gSettings[gPulseAt].value = 1;
			}
		}
	}

	bool PulseRealistic() { return Realistic(); }

	// ------------------------------------------------------------------ conditions
	bool ConditionsHold(const std::vector<std::vector<Clause>>& a_tests, bool a_artifact)
	{
		// a setting no settings file names reads 0, as the game reads a missing global
		const auto holds = [a_artifact](const Clause& a_c) {
			if (a_c.global == kPraedyClause) {
				return (gPraedyOn.load() ? 1 : 0) == a_c.value;
			}
			if (a_c.global == kStrangeClause && !StrangeRunes::Loaded()) {
				return 0 == a_c.value;
			}
			if (a_c.global == kVibrantClause && !VibrantLights::Loaded()) {
				return 0 == a_c.value;
			}
			if (a_c.global == kEnbShaderClause && !EnbShadersHere()) {
				return 0 == a_c.value;
			}
			if (a_c.global == kWardsClause && DynamicWardsLoaded()) {
				return 0 == a_c.value;
			}
			if (a_c.global == ConfigText::kArtifactClause) {
				return (a_artifact ? 1 : 0) == a_c.value;
			}
			if (a_c.global == kHitGlowsClause && PerformanceMode()) {
				return 0 == a_c.value;
			}
			const auto it = gIndex.find(a_c.global);
			return (it == gIndex.end() ? 0 : gSettings[it->second].value.load()) == a_c.value;
		};
		return std::ranges::all_of(a_tests, [&](const std::vector<Clause>& a_test) { return std::ranges::any_of(a_test, holds); });
	}

	// ------------------------------------------------------------------ loading
	void LoadSettings()
	{
		std::lock_guard l{ gSettingsLock };
		gSettings.clear();
		gIndex.clear();
		gNotes.clear();
		gMarkers.clear();
		gLights.clear();
		gLightIds.clear();
		std::error_code       ec;
		std::vector<fs::path> files;
		if (fs::is_directory(SettingsFolder(), ec)) {
			// the error code form: stepping on through a folder that cannot be read ends the walk instead of throwing
			for (auto it = fs::directory_iterator(SettingsFolder(), ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
				std::error_code one;  // one unreadable entry is skipped, the walk goes on
				if (it->is_regular_file(one) && Lower(Fade::PathText(it->path().extension())) == ".txt") {
					files.push_back(it->path());
				}
			}
			if (ec) {
				SKSE::log::warn("settings: the folder could not be read to its end ({}); the files after that point were not read", ec.message());
			}
		}
		std::ranges::sort(files);  // Settings.txt (the main download) before Praedy's Staves Settings.txt
		// stable: the rest keep the order above (a plain sort left it unspecified, and the first file to name a setting wins)
		std::ranges::stable_sort(files, [](const fs::path& a, const fs::path& b) {
			return (Lower(Fade::PathText(a.filename())) != "settings.txt") < (Lower(Fade::PathText(b.filename())) != "settings.txt");
		});
		for (const auto& f : files) {
			ReadSettingsFile(f);
		}
		// a light's option strengths, once every file's settings are known
		for (auto& c : gLights) {
			c.strengths = OptionSetOf(c.strengthIds);
		}
		std::size_t made = 0;
		for (auto& s : gSettings) {
			s.global = MakeGlobal(s.id);
			if (s.global) {
				++made;
			} else {
				SKSE::log::warn("[SETTING-FAILED] {} | could not make its global; lights that read it stay at 0", s.id);
			}
		}
		// the route global: made here with the settings' globals, before Light Placer reads its configs'
		// conditions; DecideRecordRoute sets its value once the lighting is known (0 until then)
		if (!gRoute) {
			gRoute = MakeGlobal(kRouteGlobal);
			if (!gRoute) {
				SKSE::log::warn("[SETTING-FAILED] {} | could not make the route global; Illuminated lights the game's own records instead",
					kRouteGlobal);
			}
		}
		if (!gPraedy) {
			gPraedy = MakeGlobal(kPraedyGlobal);
		}
		gPraedyOn = PraedyStavesLoaded();
		if (gPraedy) {
			SKSE::log::info("[SETTING] {} = {}", kPraedyGlobal, gPraedyOn.load() ? 1 : 0);
		} else {
			SKSE::log::warn("[SETTING-FAILED] {} | could not make its global; with Praedy's Staves loaded its re-modelled staves may light twice",
				kPraedyGlobal);
		}
		SKSE::log::info("Strange Runes: {} hand rune light(s) found", StrangeRunes::Find());
		SKSE::log::info("Vibrant Weapons EAE - Enchantment Lights: {} light record(s) found", VibrantLights::Find());
		SKSE::log::info("Vibrant Weapons EAE: {} art record(s) found", VibrantLights::FindArts());
		// the load order is fixed after data load: the menu (render thread) reads this instead of the data handler
		gAvailable.assign(gSettings.size(), 1);
		for (std::size_t i = 0; i < gSettings.size(); ++i) {
			const auto& needs = gSettings[i].needs;
			gAvailable[i] = needs.empty() || std::ranges::any_of(needs, [](const std::string& p) { return Loaded(p); });
		}
		{
			SettingsFile::Reading reading{ gIniUnread };
			ApplyIni();
			reading.Done();
		}
		PulseCarryOver();
		ApplyGlobals();
		SaveSettings();  // so the file shows what the detected mods turned on
		SKSE::log::info("settings: {} read from {} file(s), {} notes, {} spray markers, {} light copies; {} globals made in memory",
			gSettings.size(), files.size(), gNotes.size(), gMarkers.size(), gLights.size(), made);
		for (const auto& s : gSettings) {
			const int v = s.value;
			SKSE::log::info("[SETTING] {} = {}{}", s.id, v,
				s.isChoice && v >= 0 && v < static_cast<int>(s.choices.size()) ? " (" + s.choices[static_cast<std::size_t>(v)] + ")" : s.isSlider ? "%" :
																																					"");
		}
	}

	void ApplyGlobals()
	{
		std::lock_guard l{ gSettingsLock };
		const bool      lean = PerformanceMode();
		for (auto& s : gSettings) {
			if (s.global) {
				// VR: a person's body is not left out of the shadow of a glow in it (ShadowCut.h), so the plain rows hold there too
				// Performance reads the hit glows as switched off; the player's own pick comes back with Quality
				// our Light Placer rows marked Shadow wait on these: with no shadow system in the shader mod they would go dark past the
				// game's four slots, so the plain rows hold there and the carrier casts (HerShadow.cpp reads the settings, not these)
				const bool out = (lean && LightKit::SameText(s.id, kHitGlows)) || (REL::Module::IsVR() && LightKit::SameText(s.id, "IlluminatedGlowShadows")) ||
				                 (!ShadowSystem() && (LightKit::SameText(s.id, kHerShadows) ||
														 std::ranges::any_of(kSpellShadows, [&s](const auto& a_kind) { return LightKit::SameText(s.id, a_kind.first); })));
				s.global->value = out ? 0.0f : static_cast<float>(s.value.load());
			}
		}
		if (gRoute) {
			gRoute->value = RouteNow();  // a save holds the globals as they were when it was made: the route found now wins
		}
		if (gPraedy) {
			gPraedy->value = gPraedyOn.load() ? 1.0f : 0.0f;
		}
		const int strange = StrangeRunes::Loaded() ? SettingValue(kStrangeRunes, 0) : 0;
		if (const auto it = gIndex.find(kStrangeClause); it != gIndex.end() && gSettings[it->second].global) {
			gSettings[it->second].global->value = static_cast<float>(strange);
		}
		// the runes' own light: back with the switch on, or with every light of ours off
		StrangeRunes::Apply(strange != 0 || LightsOff());
		const int vibrant = VibrantLights::Loaded() ? SettingValue(kVibrantLights, 0) : 0;
		if (const auto it = gIndex.find(kVibrantClause); it != gIndex.end() && gSettings[it->second].global) {
			gSettings[it->second].global->value = static_cast<float>(vibrant);
		}
		// its own lights on Vibrant Weapons' art: back with its switch on, or with every light of ours off
		// ... and where no light of ours takes their place: our own option off, or no Light Placer and the art lights off in the advanced file
		const bool ours = SettingValue("IlluminatedVibrantWeaponsEAE", 1) != 0 && (!RecordRoute() || gArtLightsOn.load(std::memory_order_relaxed) >= 0.5f);
		VibrantLights::Apply(vibrant != 0 || LightsOff() || !ours);
		const int enbShaders = EnbShadersHere() ? SettingValue(kEnbShaderLights, 0) : 0;
		if (const auto it = gIndex.find(kEnbShaderClause); it != gIndex.end() && gSettings[it->second].global) {
			gSettings[it->second].global->value = static_cast<float>(enbShaders);
		}
		// every ward is Dynamic Wards' when it loads: the ward hand rows wait on this global, so it reads 0 there
		if (DynamicWardsLoaded()) {
			if (const auto it = gIndex.find(kWardsClause); it != gIndex.end() && gSettings[it->second].global) {
				gSettings[it->second].global->value = 0.0f;
			}
		}
		// its lights on our shaders: back with its switch on, or with every light of ours off
		for (auto* shader : gEnbOurs) {
			if (enbShaders != 0 || LightsOff()) {
				EnbShaderLights::GiveBack(shader);
			} else {
				EnbShaderLights::TakeOff(shader);
			}
		}
	}

	void TakeEnbShaderLights()
	{
		static bool done = false;
		if (done || !EnbShadersHere()) {
			return;
		}
		done = true;
		const auto add = [](const RE::TESEffectShader* a_shader) {
			auto* shader = a_shader ? RE::TESForm::LookupByID<RE::TESEffectShader>(a_shader->GetFormID()) : nullptr;
			if (shader && EnbShaderLights::Lit(shader) && std::ranges::find(gEnbOurs, shader) == gEnbOurs.end()) {
				gEnbOurs.push_back(shader);
			}
		};
		for (const auto& entry : FecShaders()) {
			add(entry.first);
		}
		for (const auto& entry : LightKit::FleshFx::Resolved()) {
			add(entry.first);
		}
		ApplyGlobals();
		SKSE::log::info("ENB Lights For Effect Shaders lights {} shader(s) Illuminated lights too: ours is the default there", gEnbOurs.size());
	}

	bool SetLightPlacerRoute(bool a_lightPlacerDraws)
	{
		std::lock_guard l{ gSettingsLock };
		// without the global Light Placer reads 0 and draws none of our lights: the caller then takes the record route
		gRouteValue = a_lightPlacerDraws && gRoute ? 1.0f : 0.0f;
		if (gRoute) {
			gRoute->value = RouteNow();
		}
		SKSE::log::info("[SETTING] {} = {} (Light Placer {} Illuminated's lights)", kRouteGlobal, gRouteValue > 0.5f ? 1 : 0,
			gRouteValue > 0.5f ? "draws" : "draws none of");
		return gRoute != nullptr;
	}

	bool IniUnread() noexcept { return gIniUnread.load(std::memory_order_relaxed); }

	bool IniDamaged() noexcept { return gIniDamaged.load(std::memory_order_relaxed); }

	void SaveSettings()
	{
		if (gIniUnread) {
			static std::atomic_bool told{ false };
			if (!told.exchange(true)) {
				SKSE::log::warn("settings: not saved this session - {} was not read whole", Fade::PathText(IniPath()));
			}
			return;
		}
		// one save at a time; gSettingsLock only while the settings are read, so a menu step never waits for the disk
		static std::mutex saving;
		std::lock_guard   one{ saving };
		std::error_code   ec;
		fs::create_directories(IniPath().parent_path(), ec);
		// keep every line of a section this plugin does not own
		const auto old = ReadIni();
		// the re-read just now may have found the file unreadable: then it is not written over either
		if (gIniUnread) {
			SKSE::log::warn("settings: not saved this session - {} could not be read again before the save", Fade::PathText(IniPath()));
			return;
		}
		std::ostringstream out;  // written beside the file and moved over it (below)
		out << "[" << kSettingsSection << "]\n";
		{
			std::lock_guard l{ gSettingsLock };
			for (const auto& s : gSettings) {
				out << s.ini << "=" << s.value.load() << "\n";
			}
		}
		// the detected mods this save saw, so a mod installed later is ticked for the player the way the installer would
		std::set<std::string> seen;
		std::string           list;
		// a mod seen once stays on the list, so removing and reinstalling it does not undo the player's choice
		if (const auto d = old.find(Lower(kDetectedSection)); d != old.end()) {
			if (const auto k = d->second.find(Lower(kDetectedKey)); k != d->second.end()) {
				for (const auto& p : Split(k->second, '|')) {
					if (seen.insert(Lower(p)).second) {
						list += (list.empty() ? "" : "|") + p;
					}
				}
			}
		}
		{
			std::lock_guard l{ gSettingsLock };
			for (const auto& s : gSettings) {
				for (const auto& p : s.autoPlugins) {
					if (Loaded(p) && seen.insert(Lower(p)).second) {
						list += (list.empty() ? "" : "|") + p;
					}
				}
			}
		}
		out << "\n[" << kDetectedSection << "]\n"
			<< kDetectedKey << "=" << list;
		out << "\n";
		for (const auto& [section, keys] : old) {
			if (section == Lower(kSettingsSection) || section == Lower(kDetectedSection) || section.empty()) {
				continue;
			}
			out << "\n[" << section << "]\n";
			for (const auto& [k, v] : keys) {
				out << k << "=" << v << "\n";
			}
		}
		// a crash or a full disk mid-write leaves the old file, never half of one
		const int cause = SettingsFile::Save(IniPath(), out, gIniAbsent);
		if (cause == EEXIST) {
			gIniUnread = true;
			SKSE::log::warn("settings: {} was made after the game started and was never read - it is left as it is, nothing is saved this session", Fade::PathText(IniPath()));
		} else if (cause != 0) {
			SKSE::log::warn("settings: {} could not be written ({})", Fade::PathText(IniPath()), SettingsFile::Cause(cause));
		}
	}

	void SetSetting(std::size_t a_index, int a_value, bool a_save)
	{
		{
			std::lock_guard l{ gSettingsLock };
			if (a_index >= gSettings.size()) {
				return;
			}
			auto& s = gSettings[a_index];
			s.value = AllowedValue(s, a_value);  // a relaxed atomic: the menu shows it at once
			SKSE::log::info("[SETTING-CHANGED] {} = {}", s.id, s.value.load());
		}
		// The menu calls this on the RENDER thread: the game's globals, the file and the lit scene are the main thread's, so
		// they follow in ONE SKSE task - a slider dragged over many steps queues one task, not one per step (the re-score's
		// Illuminated issue 1)
		// a step of a slider still held is applied at once and written once it is let go (a_save false): the file is not rewritten
		// every frame of a drag
		static std::atomic<bool> queued{ false }, saveWanted{ false };
		if (a_save) {
			saveWanted = true;
		}
		if (queued.exchange(true)) {
			return;
		}
		const auto apply = [] {
			queued = false;
			LightKit::Guarded("setting change", []() {
				ApplyGlobals();
				if (saveWanted.exchange(false)) {
					SaveSettings();
				}
				RequestRefresh();
			});
		};
		if (auto* tasks = SKSE::GetTaskInterface()) {
			tasks->AddTask(apply);
		} else {
			// no way to reach the main thread: the globals are never written from the menu's thread; the new value
			// applies with the next refresh
			queued = false;
			SKSE::log::warn("[SETTING-CHANGED] no SKSE task interface - setting {} applies with the next refresh", a_index);
		}
	}

	int AllowedValue(const Setting& a_setting, int a_value)
	{
		if (a_setting.isSlider) {
			const std::int64_t step = (std::max)(a_setting.stepValue, 1);
			const std::int64_t v = std::clamp(a_value, a_setting.minValue, a_setting.maxValue);
			// a value between steps (an INI edited by hand) goes to the nearest step: the configs only name the steps (64-bit: a
			// hand-typed range may be any int)
			const std::int64_t k = (v - a_setting.minValue + step / 2) / step;
			return static_cast<int>(std::clamp<std::int64_t>(a_setting.minValue + k * step, a_setting.minValue, a_setting.maxValue));
		}
		const int top = a_setting.isChoice ? static_cast<int>(a_setting.choices.size()) - 1 : 1;
		return std::clamp(a_value, 0, top);
	}

	int SettingValue(std::string_view a_id, int a_fallback)
	{
		// called every frame: an id is lowered on the stack, no string made (every id is far shorter than this)
		std::array<char, 96> low{};
		if (a_id.size() > low.size()) {
			return a_fallback;
		}
		std::ranges::transform(a_id, low.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		const auto it = gIndex.find(std::string_view(low.data(), a_id.size()));
		return it == gIndex.end() ? a_fallback : gSettings[it->second].value.load();
	}

	bool StrangeRunesHands() { return StrangeRunes::Loaded() && SettingValue(kStrangeRunes, 0) != 0; }
	bool HandLightsOn() { return SettingValue(kHandLightsOn, 1) != 0; }
	bool HandAndStaffShadows() { return SettingValue(kHerShadows, 1) != 0; }
	bool HandShadowsAnchored() { return SettingValue(kHandShadows, 0) == 1; }

	std::uint32_t SpellShadowKinds()
	{
		std::uint32_t kinds = 0;
		for (const auto& [id, bit] : kSpellShadows) {
			if (SettingValue(id, 1) != 0) {
				kinds |= bit;
			}
		}
		return kinds;
	}
	bool BurnEmBannersLightsItself() { return SettingValue(kBurnEm, 0) != 0; }

	bool LightsOff()
	{
		return SettingValue(kLightsOff, 0) != 0;
	}

	bool PerformanceMode()
	{
		return SettingValue(kQuality, 0) != 0;
	}

	float KindStrength(LightKind a_kind)
	{
		std::string_view id;
		switch (a_kind) {
		case LightKind::kExplosion:
			id = kExplosionStrength;
			break;
		case LightKind::kGlow:
			id = kGlowStrength;
			break;
		case LightKind::kEnchanted:
			id = kEnchantedStrength;
			break;
		case LightKind::kGround:
			id = kGroundStrength;
			break;
		default:
			return 1.0f;
		}
		return static_cast<float>(SettingValue(id, 100)) / 100.0f;
	}

	float StreamStrength()
	{
		return static_cast<float>(SettingValue(kStreamStrength, 100)) / 100.0f;
	}

	OptionSet OptionSetOf(std::string_view a_ids)
	{
		OptionSet set;
		// Split leaves no empty piece: a light with no strengths= line answers to none
		for (const auto& id : Split(a_ids, '|')) {
			const auto it = gIndex.find(Lower(id));
			if (it == gIndex.end() || !gSettings[it->second].isSlider || it->second > 0xFFFF) {
				SKSE::log::warn("[SETTING-SKIPPED] strength {} | no such slider; the light keeps its other strengths", id);
				continue;
			}
			if (set.count == set.index.size()) {
				SKSE::log::warn("[SETTING-SKIPPED] strength {} | a light answers to {} option strengths at most", id, set.index.size());
				break;
			}
			set.index[set.count++] = static_cast<std::uint16_t>(it->second);
		}
		return set;
	}

	float OptionScale(const OptionSet& a_set)
	{
		float scale = 1.0f;
		for (std::size_t i = 0; i < a_set.count; ++i) {
			scale *= static_cast<float>(gSettings[a_set.index[i]].value.load()) / 100.0f;
		}
		return scale;
	}

	std::size_t GlowLimit()
	{
		// off Community Shaders the game lights a surface with only a few lights at once and switches the rest off (they flicker
		// as the camera moves): 5 there, as the rows; Light Limit Fix takes far more, and 16 keeps a big fight smooth
		return LightingFound() == Lighting::kShaders ? 16 : 5;
	}

	bool RegisterEditorID(RE::TESForm* a_form, const std::string& a_id)
	{
		if (!a_form) {
			return false;
		}
		a_form->SetFormEditorID(a_id.c_str());
		const auto& [map, lock] = RE::TESForm::GetAllFormsByEditorID();
		RE::BSWriteLockGuard guard{ lock };
		if (!map) {
			return false;
		}
		map->insert({ RE::BSFixedString(a_id.c_str()), a_form });
		return true;
	}

	std::vector<LightCopy>&         LightCopies() { return gLights; }
	std::vector<Setting>&           Settings() { return gSettings; }
	const std::vector<MenuNote>&    Notes() { return gNotes; }
	const std::vector<SprayMarker>& SprayMarkers() { return gMarkers; }
	bool                            PluginLoaded(std::string_view a_plugin) { return Loaded(a_plugin); }

	bool PraedyStavesLoaded()
	{
		// "Praedy's StavesAIO..." or a Patch Hub patch ("Praedystaves..."), which needs the AIO as a master
		return PluginLoadedStartingWith({ "praedy's stavesaio", "praedystaves" });
	}

	bool PluginLoadedStartingWith(std::initializer_list<std::string_view> a_lowerPrefixes)
	{
		const auto* dh = RE::TESDataHandler::GetSingleton();
		const auto  match = [&](const RE::TESFile* a_file) {
			const auto name = a_file ? LightKit::Lower(a_file->GetFilename()) : std::string();
			return std::ranges::any_of(a_lowerPrefixes, [&name](std::string_view p) { return !name.empty() && name.starts_with(p); });
		};
		for (std::uint8_t i = 0; dh && dh->GetLoadedMods() && i < dh->GetLoadedModCount(); ++i) {
			if (match(dh->GetLoadedMods()[i])) {
				return true;
			}
		}
		for (std::uint16_t i = 0; dh && dh->GetLoadedLightMods() && i < dh->GetLoadedLightModCount(); ++i) {
			if (match(dh->GetLoadedLightMods()[i])) {
				return true;
			}
		}
		return false;
	}

	bool SettingAvailable(const Setting& a_setting)
	{
		if (a_setting.needs.empty()) {
			return true;
		}
		if (!gSettings.empty() && &a_setting >= gSettings.data() && &a_setting < gSettings.data() + gSettings.size()) {
			const auto i = static_cast<std::size_t>(&a_setting - gSettings.data());
			if (i < gAvailable.size()) {
				return gAvailable[i] != 0;
			}
		}
		return std::any_of(a_setting.needs.begin(), a_setting.needs.end(), [](const std::string& p) { return Loaded(p); });
	}
}
