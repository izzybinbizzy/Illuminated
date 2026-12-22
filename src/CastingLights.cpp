// Illuminated - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// Pass 1: a magic effect whose casting art is lit loses the game's own casting light - for as long as the menu's
// settings keep that art lit. Each effect's own light is remembered, so switching an option off gives it back.
// Without Light Placer (RecordLights.cpp) the effect is pointed at the record light made for its art instead of losing
// its light, and an effect that had no casting light gets one.
// AUTOMATIC LIGHTS, without Light Placer: a spell whose casting
// art no config lights - another mod's spell Illuminated has no patch for - gets a light of ours too, behind the setting
// "Spells without a patch", at the middle strength and reach of the tuned hand lights. Its color, for every spell:
// its own casting light's, else the light of the projectile it fires, else its art's (the emissive colors of the art's
// effect shaders, read once at load), else the color most of the tuned spells of its resistance group wear (every group).
// A spell with none of them keeps what it has: no color is guessed.

#include "CreatureSpells.h"
#include "EffectElements.h"
#include "HandRedress.h"
#include "NatureKind.h"
#include "Plugin.h"

namespace Plugin
{
	// ------------------------------------------------------------------ pass 1: casting lights
	namespace
	{
		constexpr std::size_t                     kMaxCounterEffects = 512;
		constexpr std::array<std::string_view, 5> kSkipPrefixes{ "trap", "hazard", "voice", "ench", "test" };

		bool SkippedPrefix(std::string_view a_editorID)
		{
			auto low = Lower(a_editorID);
			if (low.size() > 4 && low.starts_with("dlc")) {
				low = low.substr(4);
			}
			return std::ranges::any_of(kSkipPrefixes, [&](std::string_view p) { return low.starts_with(p); });
		}

		std::size_t CounterEffectCount(RE::EffectSetting* a_effect)
		{
			std::size_t listed = 0;
			for ([[maybe_unused]] auto* e : a_effect->counterEffects) {
				++listed;
			}
			const std::size_t declared = static_cast<std::uint16_t>(a_effect->data.numCounterEffects);
			// (std::max) in brackets: the Windows headers define a max macro
			return (std::max)(listed, declared);
		}

		struct CastingTarget
		{
			RE::EffectSetting* effect{ nullptr };
			RE::TESObjectLIGH* own{ nullptr };  // the light the effect had before this plugin touched it (after pass 0)
			std::string        model;
			RE::TESObjectLIGH* autoLight{ nullptr };  // no config lights its art: the automatic light it gets while the setting is on
			RE::TESObjectLIGH* follow{ nullptr };     // with Light Placer: the casting light it keeps while its art is lit (FollowLight)
			bool               enbLight{ false };     // ENB Light changed the effect or its casting art: it steps aside on ENB
		};

		// With Light Placer a lit art's hand lights are Light Placer's, and the effect's own casting light used to come off. It keeps one
		// of ours instead, that lights nothing: a mod that dims the game's casting light (Baked Goods) then finds a light to dim, and
		// the fading module gives the hand's lights the same share (FadeLights.cpp CasterShare). One per effect light, made at data load
		constexpr float kFollowFade = 0.01f;  // so small it is never the hand's brightest light (the bars' color reads that one)

		RE::TESObjectLIGH* FollowLight(const RE::TESObjectLIGH* a_own)
		{
			static std::unordered_map<const RE::TESObjectLIGH*, RE::TESObjectLIGH*> made;
			auto [it, added] = made.try_emplace(a_own, nullptr);
			if (added) {
				auto* light = LightKit::NewForm<RE::TESObjectLIGH>();
				if (light) {
					if (a_own) {
						light->data = a_own->data;
					}
					light->data.radius = 1;  // never 0: no attenuation divides by zero
					light->data.flags = static_cast<RE::TES_LIGHT_FLAGS>(light->data.flags.underlying() & ~LightKit::kRecordInverseSquare);
					// a light that lights nothing takes none of the scene's few shadow slots
					light->data.flags.reset(RE::TES_LIGHT_FLAGS::kSpotShadow, RE::TES_LIGHT_FLAGS::kHemiShadow, RE::TES_LIGHT_FLAGS::kOmniShadow);
					light->fade = kFollowFade;
				}
				it->second = light;
			}
			return it->second;
		}
		constexpr std::string_view kAutoSetting = "IlluminatedAutoLights";
		std::vector<CastingTarget> gCastingTargets;
		const Coverage*            gCastingCoverage = nullptr;
	}

	// a model of a nature kind whose switch is off (NatureKind.h, the same five as the rows' and RELight's): its spell stays unlit
	bool NatureOff(std::string_view a_model)
	{
		const int i = NatureKind::IndexOf(NatureKind::KindFor(a_model, EffectElements::Of(a_model)));
		return i >= 0 && SettingValue(std::string("Illuminated") + std::string(NatureKind::kSettingKeys[static_cast<std::size_t>(i)]), 1) == 0;
	}

	namespace
	{
		struct CastingCounts
		{
			std::size_t nulled{ 0 }, restored{ 0 }, recorded{ 0 };
		};

		// without Light Placer: the record light its art's rows give it now (an automatic light while that setting is on), or
		// its own when no row lights the art; ENB Light's spells keep its light while Illuminated steps aside for it
		void ApplyRecordRoute(CastingTarget& a_t, bool a_hands, bool a_autoOn, bool a_yield, bool a_log, CastingCounts& a_n)
		{
			// a switched-off nature kind is dark: no automatic light, no row light, and not its own light back either
			const bool dark = !LightsOff() && NatureOff(a_t.model);
			const bool autoOn = a_autoOn && !(a_t.autoLight && dark);
			// Hand lights off: no light of ours on the hand, so the spell's own casting light comes back
			RE::TESObjectLIGH* lit = !a_hands ? nullptr : a_t.autoLight ? (autoOn ? a_t.autoLight : nullptr) :
			                                                              RecordLightFor(a_t.model);
			auto* const        record = a_t.enbLight && a_yield ? nullptr : lit;
			auto* const        want = record ? record : (dark ? nullptr : a_t.own);
			if (a_t.effect->data.light != want) {
				a_t.effect->data.light = want;
				++(record ? a_n.recorded : a_n.restored);
				if (a_log && record) {
					SKSE::log::info("[CAST-RECORD] {} | {} | {}", Label(a_t.effect), a_t.model, a_t.own ? "its own light replaced" : "had none");
				}
			}
		}

		// with Light Placer: a lit art's casting light becomes its follow light; its own is given back when no setting lights the art
		void ApplyLightPlacerRoute(CastingTarget& a_t, bool a_hands, bool a_log, CastingCounts& a_n)
		{
			// a switched-off nature kind keeps its follow light, which lights nothing, so the spell stays unlit; with Hand lights off
			// Light Placer draws none of our hand rows (lagen.py hand_lights_switch), so the spell's own light comes back
			const bool lit = (a_hands && gCastingCoverage && gCastingCoverage->ModelLit(a_t.model)) || (!LightsOff() && NatureOff(a_t.model));
			if (lit && a_t.effect->data.light != a_t.follow) {
				a_t.effect->data.light = a_t.follow;
				++a_n.nulled;
				if (a_log) {
					SKSE::log::info("[CAST-NULLED] {} | {}", Label(a_t.effect), a_t.model);
				}
			} else if (!lit && a_t.effect->data.light != a_t.own) {
				a_t.effect->data.light = a_t.own;
				++a_n.restored;
				if (a_log) {
					SKSE::log::info("[CAST-KEPT] {} | {} | no setting lights it now", Label(a_t.effect), a_t.model);
				}
			}
		}
	}

	void ApplyCastingLights(bool a_log)
	{
		CastingCounts n;
		// the route and the settings every target reads, once for the pass
		const bool record = RecordRoute();
		const bool autoOn = SettingValue(kAutoSetting, 1) != 0 && !LightsOff();
		const bool yield = record && YieldToENBLight();
		const bool hands = HandLightsOn();
		for (auto& t : gCastingTargets) {
			if (record) {
				ApplyRecordRoute(t, hands, autoOn, yield, a_log, n);
			} else {
				ApplyLightPlacerRoute(t, hands, a_log, n);
			}
		}
		if (n.nulled + n.recorded + n.restored > 0) {
			HandRedress::Note();  // a spell already out keeps the light it was readied with, or none: it is readied again
		}
		if (a_log) {
			SKSE::log::info("casting lights for the settings as they are: {} taken off, {} pointed at a record light, {} given back, {} effects followed",
				n.nulled, n.recorded, n.restored, gCastingTargets.size());
		}
	}

	// the player update, only after ApplyCastingLights asked: a hand whose light is not the one a cast readied now would give it is readied
	// again (HandRedress.h). Without Light Placer a lit hand follows its record's look by itself (RecordLights.cpp), so only a hand with no
	// light is one
	void ReadyOldHands()
	{
		HandRedress::Tick([](RE::Actor&, const RE::ActorMagicCaster& a_caster, const RE::TESObjectLIGH& a_record) {
			const auto* light = a_caster.light ? a_caster.light->light.get() : nullptr;
			if (!light || RecordRoute()) {
				return !light;
			}
			// a follow light's reach is 1, and the sliders at most double it; no light of the game's own is that small
			constexpr float kFollowReach = 4.0f;
			return (light->GetLightRuntimeData().radius.x < kFollowReach) != (static_cast<float>(a_record.data.radius) < kFollowReach);
		});
	}

	namespace
	{
		// the spells no config lights: an automatic light each, where a color can be read off the spell
		void AutoCastingLights(const Coverage& a_cov)
		{
			if (!RecordRoute()) {
				return;
			}
			// what the tuned spells wear in the data: each art's strongest row, the one RecordLightFor gives it with every setting on,
			// whatever the settings at load (a switch or "all lights off" then changes no group's color; CodeRabbit, RELight #27): the
			// hand lights in the middle of which an automatic light sits, and the color most of the tuned spells of each group wear
			std::vector<const RE::TESObjectLIGH*>                          tuned;
			std::map<RE::ActorValue, std::map<std::uint32_t, std::size_t>> byElement;
			const auto                                                     pack = [](const RE::Color& c) { return (static_cast<std::uint32_t>(c.red) << 16) | (static_cast<std::uint32_t>(c.green) << 8) | c.blue; };
			for (const auto& t : gCastingTargets) {
				if (auto* record = RecordLightOfData(t.model)) {
					tuned.push_back(record);
					++byElement[t.effect->data.resistVariable][pack(record->data.color)];
				}
			}
			// every resistance group's color, not fire, frost and shock only; a
			// spell no resistance applies to (healing, wards, utility) is in no group and keeps the game's own light
			const auto groupColor = [&](RE::ActorValue a_av) -> std::optional<RE::Color> {
				if (a_av == RE::ActorValue::kNone) {
					return std::nullopt;
				}
				const auto it = byElement.find(a_av);
				if (it == byElement.end() || it->second.empty()) {
					return std::nullopt;
				}
				const auto best = std::ranges::max_element(it->second, {}, [](const auto& kv) { return kv.second; })->first;
				return RE::Color(static_cast<std::uint8_t>(best >> 16), static_cast<std::uint8_t>(best >> 8), static_cast<std::uint8_t>(best), 0);
			};
			std::size_t own = 0, projectile = 0, art = 0, group = 0, noColor = 0, dark = 0, creature = 0;
			// a spell only creatures cast is Creatures' to light (the paired drop): it gets no automatic light here
			const auto& creatures = CreatureSpells::AtDataLoad().effects;
			for (auto* effect : LightKit::FormsOf<RE::EffectSetting>()) {
				if (!effect || !effect->data.castingArt) {
					continue;
				}
				const auto model = NormalPath(effect->data.castingArt->GetModel() ? effect->data.castingArt->GetModel() : "");
				// an unpatched Light-archetype spell gets no automatic light: a mod may keep its orb's light in that slot, and a hand
				// light in the orb's color would be new (Candlelight / Magelight are covered - CastingLights below follows them).
				// A ward (its effect raises Ward Power) and any spell on a ward's hand art (named wardinhandfx - the game's, Dynamic
				// Wards' per rank, ours) are the wards' own: Dynamic Wards dresses every ward when it is installed, Wards.cpp when it is
				// not (measured 2026-10-19 on a Vanilla copy: 32 ward effects on Dynamic Wards' art took its uncolored meshes' orange /
				// red - it recolors them in game)
				if (model.empty() || a_cov.models.contains(model) || effect->data.castingType == RE::MagicSystem::CastingType::kConstantEffect ||
					effect->data.archetype == RE::EffectArchetypes::ArchetypeID::kLight || SkippedPrefix(EditorID(effect)) ||
					CounterEffectCount(effect) > kMaxCounterEffects || effect->data.primaryAV == RE::ActorValue::kWardPower ||
					model.contains("wardinhandfx")) {
					continue;
				}
				if (creatures.contains(effect)) {
					++creature;
					SKSE::log::info("[CAST-CREATURE] {} | {} | only creatures cast it: left to Creatures", Label(effect), model);
					continue;
				}
				std::optional<RE::Color> color;
				std::string_view         from;
				const auto*              shot = effect->data.projectileBase ? effect->data.projectileBase->data.light : nullptr;
				if (const auto* l = effect->data.light) {
					color = l->data.color;
					from = "its own light";
					++own;
				} else if (shot) {
					color = shot->data.color;
					from = "its projectile's light";
					++projectile;
				} else if ((color = LightKit::ArtColor(effect->data.castingArt->GetModel()))) {
					from = "its art";
					++art;
				} else if ((color = groupColor(effect->data.resistVariable))) {
					from = "its resistance group";
					++group;
				} else {
					++noColor;
					continue;
				}
				// a black light is an author's dark on purpose (Colorful Bound Weapons' black summon): black stays dark
				if ((std::max)({ color->red, color->green, color->blue }) < LightKit::kDarkTop) {
					++dark;
					continue;
				}
				// a group's color comes off a record that already wears Vanilla's look
				auto* light = AutoLight(from == "its resistance group" ? *color : VanillaLook(*color), tuned);
				if (!light) {
					continue;
				}
				gCastingTargets.push_back({ effect, effect->data.light, model, light });
				SKSE::log::info("[CAST-AUTO] {} | {} | {},{},{} from {}", Label(effect), model, color->red, color->green, color->blue, from);
			}
			SKSE::log::info(
				"automatic lights: {} spell(s) no config lights - {} in their own light's color, {} in their projectile's, {} in their "
				"art's, {} in their resistance group's, {} left as they are (no color to read), {} left dark (a black color); {} light(s) made",
				own + projectile + art + group + noColor, own, projectile, art, group, noColor, dark, AutoLightCount());
			SKSE::log::info("automatic lights: {} spell(s) only creatures cast, left to Creatures", creature);
		}
	}

	std::size_t AutoCastingCount()
	{
		return static_cast<std::size_t>(std::ranges::count_if(gCastingTargets, [](const CastingTarget& t) { return t.autoLight != nullptr; }));
	}

	const RE::TESObjectLIGH* CastingLightNow(const RE::EffectSetting* a_effect)
	{
		auto* const light = a_effect ? a_effect->data.light : nullptr;
		if (!light) {
			return nullptr;
		}
		const auto it = std::ranges::find(gCastingTargets, a_effect, &CastingTarget::effect);
		if (it == gCastingTargets.end() || light != it->follow) {
			return light;
		}
		// the follow light lights nothing: while a setting lights the art, Light Placer's rows light the hand and the effect's own
		// light stands for them; a switched-off nature kind wears the follow light so the spell stays unlit
		const bool lit = HandLightsOn() && gCastingCoverage && gCastingCoverage->ModelLit(it->model);
		return lit ? it->own : nullptr;
	}

	void CastingLights(const Coverage& a_cov)
	{
		gCastingCoverage = &a_cov;
		gCastingTargets.clear();
		std::size_t scanned = 0, constant = 0, archetype = 0, prefix = 0, clean = 0, bloated = 0;
		for (auto* effect : LightKit::FormsOf<RE::EffectSetting>()) {
			if (!effect || !effect->data.castingArt) {
				continue;
			}
			const auto model = NormalPath(effect->data.castingArt->GetModel() ? effect->data.castingArt->GetModel() : "");
			if (model.empty() || !a_cov.models.contains(model)) {
				continue;
			}
			++scanned;
			if (effect->data.castingType == RE::MagicSystem::CastingType::kConstantEffect) {
				++constant;
				continue;
			}
			// A Light-archetype spell (Candlelight, Magelight) summons its orb through the archetype's association; its own light
			// slot is the HAND's casting light like any spell's (read 2026-10-12: Candlelight's casting light is
			// MAG_LightSpellHand01, reach 32, its orb ODN_Alt_Light_Light_MagicalLight). Skipped, it kept that 32-unit light on
			// Vanilla / ENB and its ground light lit nothing (measured: ground +0 where every other spell lifted
			// +125 .. +700). So on the record route it is followed like any spell; with Light
			// Placer it stays skipped as before.
			if (effect->data.archetype == RE::EffectArchetypes::ArchetypeID::kLight && !RecordRoute()) {
				++archetype;
				continue;
			}
			if (SkippedPrefix(EditorID(effect))) {
				++prefix;
				continue;
			}
			if (!effect->data.light) {
				// followed too: without Light Placer its art's record light is the first casting light it ever had, with Light Placer
				// its follow light is
				++clean;
			}
			if (CounterEffectCount(effect) > kMaxCounterEffects) {
				++bloated;
				continue;
			}
			// an effect with no casting light of its own gets no follow light either: there is nothing for another mod to dim
			auto* follow = RecordRoute() || !effect->data.light ? nullptr : FollowLight(effect->data.light);
			gCastingTargets.push_back({ effect, effect->data.light, model, nullptr, follow });
		}
		SKSE::log::info(
			"casting lights: {} lit effects seen; {} followed ({} of them Light spells), {} had none of their own, skipped: {} "
			"constant effect, {} light archetype, {} editor ID prefix, {} oversized",
			scanned, gCastingTargets.size(),
			std::ranges::count_if(gCastingTargets, [](const CastingTarget& t) { return t.effect->data.archetype == RE::EffectArchetypes::ArchetypeID::kLight; }),
			clean, constant, archetype, prefix, bloated);
		AutoCastingLights(a_cov);
		if (RecordRoute()) {
			for (auto& t : gCastingTargets) {
				t.enbLight = TouchedByENBLight(t.effect) || TouchedByENBLight(t.effect->data.castingArt);
			}
		}
		ApplyCastingLights(true);
	}
}
