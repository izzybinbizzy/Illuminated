// Shared by Illuminated and RELight - Spell Lighting NG (the master: Tools\Shared Plugin Code\StrangeRunes.h)
// GPL-3.0-or-later; see each plugin's LICENSE.txt.
//
// Strange Runes (powerofthree, Nexus 19456) hangs a rune on a casting hand after a cast: a constant ability whose Light effect
// carries a light of its own for about 30 s. Beside our hand light that is two lights on one hand, so by default ours lights the
// hand and the rune's effect carries a dark copy of its light: done on the records at data load and on a setting change. The mod's
// switch gives a hand back to the rune while one is on it: ours lights it until then (FadeItems.cpp puts it out for that time).

#pragma once

#include "ActiveEffects.h"
#include "Fade.h"
#include "LightKit.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace StrangeRunes
{
	struct Rune
	{
		RE::EffectSetting* effect{ nullptr };
		RE::TESForm*       light{ nullptr };
		RE::TESObjectLIGH* dark{ nullptr };
		bool               ward{ false };  // a ward's own light (WardRuneEffect), not a hand rune's
	};

	// found once at data load, read and written on the main thread only
	[[nodiscard]] inline std::vector<Rune>& Runes()
	{
		static std::vector<Rune> runes;
		return runes;
	}

	// a hand rune is named po3_RUNE_<kind>EffectL / EffectR; the ritual runes (...EffectRitual) are left as they are - two rituals
	// share a hand rune's light, so the effect's name decides, not the light's
	[[nodiscard]] inline bool HandRuneEffect(const std::string& a_editorId)
	{
		const std::string id = LightKit::Lower(a_editorId);
		return id.starts_with("po3_rune_") && (id.ends_with("effectl") || id.ends_with("effectr"));
	}

	// a cast ward carries a second light of Strange Runes', on the caster (po3_RUNE_Ward<color>Dummy, ...DummyFF): blue or amber
	// whatever the ward's color, up before our ward light and a moment after it
	[[nodiscard]] inline bool WardRuneEffect(const std::string& a_editorId)
	{
		const std::string id = LightKit::Lower(a_editorId);
		return id.starts_with("po3_rune_ward") && id.contains("dummy");
	}

	// the hands an effect of Strange Runes puts its rune on, by its name: a hand's rune one, a ritual's both
	enum Hands : std::uint8_t
	{
		kNoHand = 0,
		kLeft = 1,
		kRight = 2,
		kBoth = kLeft | kRight
	};

	[[nodiscard]] inline Hands HandsOf(const std::string& a_editorId)
	{
		const std::string id = LightKit::Lower(a_editorId);
		if (!id.starts_with("po3_rune_")) {
			return kNoHand;
		}
		return id.ends_with("effectritual") ? kBoth : id.ends_with("effectl") ? kLeft :
		                                          id.ends_with("effectr")     ? kRight :
		                                                                        kNoHand;
	}

	// every rune effect with a light -> its hands; written at data load, read on the main thread
	[[nodiscard]] inline std::unordered_map<const RE::EffectSetting*, Hands>& EffectHands()
	{
		static std::unordered_map<const RE::EffectSetting*, Hands> hands;
		return hands;
	}

	// the switch on: a rune's hand is the rune's to light (any thread)
	[[nodiscard]] inline std::atomic<bool>& Yielding()
	{
		static std::atomic<bool> yielding{ false };
		return yielding;
	}

	// the runes on the player now: their hands, and the lights they made. A rune its own conditions hold back (sneaking, invisible)
	// is inactive and lights nothing, so its hand stays ours. Only hers: an NPC's rune carries no light (Strange Runes 3.5)
	struct OnPlayer
	{
		std::uint8_t                         hands{ kNoHand };
		std::array<const RE::NiAVObject*, 4> lights{};
		std::size_t                          count{ 0 };
		bool                                 waiting{ false };  // a rune is on her and its light is not made yet
		[[nodiscard]] bool                   Lit(bool a_left) const noexcept { return (hands & (a_left ? kLeft : kRight)) != 0; }
		[[nodiscard]] bool                   Made(const RE::NiAVObject* a_light) const noexcept { return std::find(lights.begin(), lights.begin() + count, a_light) != lights.begin() + count; }
	};

	[[nodiscard]] inline OnPlayer Now(RE::PlayerCharacter* a_player)
	{
		OnPlayer    out;
		const auto& known = EffectHands();
		ActiveEffects::ForEach(a_player && Yielding().load(std::memory_order_relaxed) ? a_player->AsMagicTarget() : nullptr, [&](RE::ActiveEffect& a_effect) {
			const auto it = known.find(a_effect.GetBaseObject());
			if (it == known.end() || a_effect.flags.any(RE::ActiveEffect::Flag::kInactive, RE::ActiveEffect::Flag::kDispelled)) {
				return true;
			}
			auto* const made = skyrim_cast<RE::LightEffect*>(&a_effect);
			if (!made || !made->light) {
				out.waiting = true;  // the hand stays ours until its light is there
				return true;
			}
			// one made from a dark copy (DarkCopy), the switch turned on since: it lights nothing to its end, so its hand stays ours
			const auto& shown = made->light->GetLightRuntimeData();
			if (shown.fade > 0.0f || shown.radius.x > 1.0f) {
				out.hands |= it->second;
			}
			if (out.count < out.lights.size()) {
				out.lights[out.count++] = made->light.get();
			}
			return true;
		});
		return out;
	}

	// the same light with no strength and the smallest reach: the rune's effect still finds a light to make, it lights nothing
	// (radius 1, never 0, so no attenuation divides by zero)
	[[nodiscard]] inline RE::TESObjectLIGH* DarkCopy(const RE::TESObjectLIGH* a_light)
	{
		auto* dark = LightKit::NewForm<RE::TESObjectLIGH>();
		if (dark) {
			dark->data = a_light->data;
			dark->data.radius = 1;
			dark->fade = 0.0f;
			// a light that lights nothing must not take one of the scene's few shadow slots either
			dark->data.flags.reset(RE::TES_LIGHT_FLAGS::kSpotShadow, RE::TES_LIGHT_FLAGS::kHemiShadow, RE::TES_LIGHT_FLAGS::kOmniShadow);
		}
		return dark;
	}

	// data load, main thread: every hand rune's Light effect of StrangeRunes.esp, with one dark copy per light. -> how many
	inline std::size_t Find()
	{
		auto& runes = Runes();
		runes.clear();
		EffectHands().clear();
		auto* data = RE::TESDataHandler::GetSingleton();
		if (!data || !data->LookupModByName("StrangeRunes.esp")) {
			return 0;
		}
		std::unordered_map<RE::TESForm*, RE::TESObjectLIGH*> darks;
		for (auto* effect : data->GetFormArray<RE::EffectSetting>()) {
			if (!effect || effect->GetArchetype() != RE::EffectSetting::Archetype::kLight) {
				continue;
			}
			const std::string id = Fade::EditorID(effect);
			auto*             form = effect->data.associatedForm;
			auto*             light = form ? form->As<RE::TESObjectLIGH>() : nullptr;
			if (const auto hands = light ? HandsOf(id) : kNoHand; hands != kNoHand) {
				EffectHands().emplace(effect, hands);
			}
			const bool ward = WardRuneEffect(id);
			if (!light || (!ward && !HandRuneEffect(id))) {
				continue;
			}
			auto [it, made] = darks.try_emplace(form, nullptr);
			if (made) {
				it->second = DarkCopy(light);
			}
			if (it->second) {
				runes.push_back({ effect, form, it->second, ward });
			}
		}
		return runes.size();
	}

	[[nodiscard]] inline bool Loaded() { return !Runes().empty(); }

	// the mod's load work stopped part way (main thread): its own lights may not be there, so the runes and the ward light keep theirs
	[[nodiscard]] inline bool& Stopped()
	{
		static bool stopped = false;
		return stopped;
	}

	// the switch for its hand rune lights asked of Strange Runes' author (no public repo, so asked through the mod page): once a
	// release has it, the global is set and his records are left alone - the dark copies are only the stopgap until then
	inline constexpr const char* kTheirSwitch = "po3_RUNE_HandLightsToggle";

	// main thread: a ward up as its record changed wears the light it was made with to its end, a dark copy's stays dark while no other
	// light is on that ward any more: it takes the strength, reach and color of the record as it is now
	inline void DressWardUp()
	{
		struct Visitor final : RE::MagicTarget::ForEachActiveEffectVisitor
		{
			RE::BSContainer::ForEachResult Accept(RE::ActiveEffect* a_effect) override
			{
				const auto* base = a_effect ? a_effect->GetBaseObject() : nullptr;
				const auto& runes = Runes();
				const auto  ward = std::ranges::find_if(runes, [base](const Rune& a_rune) { return a_rune.ward && a_rune.effect == base; });
				auto* const made = ward != runes.end() ? skyrim_cast<RE::LightEffect*>(a_effect) : nullptr;
				auto* const light = made ? made->light.get() : nullptr;
				auto* const form = light ? base->data.associatedForm : nullptr;
				if (const auto* record = form ? form->As<RE::TESObjectLIGH>() : nullptr) {
					const auto  turn = LightKit::Turn();
					const auto  words = LightKit::Isl::Read(light);
					const float radius = static_cast<float>(record->data.radius);
					light->SetLightAttenuation(radius);
					// a shader mod reads these two words as the light's flags, which the call above wrote over
					if (shaders) {
						LightKit::Isl::Write(light, words);
					}
					auto& shown = light->GetLightRuntimeData();
					shown.diffuse = { record->data.color.red / 255.0f, record->data.color.green / 255.0f, record->data.color.blue / 255.0f };
					shown.radius = { radius, radius, radius };
					shown.fade = record->fade;
				}
				return RE::BSContainer::ForEachResult::kContinue;
			}

			bool shaders{ REX::W32::GetModuleHandleW(L"CommunityShaders.dll") != nullptr };
		};
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (auto* target = player ? player->AsMagicTarget() : nullptr) {
			Visitor visitor;
			target->VisitEffects(visitor);
		}
	}

	// main thread: a_theirs = the runes light the hands as Strange Runes made them; false = their dark copies. A rune already
	// on a hand keeps the light it had until it ends. a_yield = the mod's switch: a hand with a rune on it is the rune's to light.
	// a_wards = this mod lights the wards now, so Strange Runes' ward light is dark; with Dynamic Wards loaded they are its, and so are their records
	inline void Apply(bool a_theirs, bool a_yield, bool a_wards)
	{
		if (Stopped()) {
			a_theirs = a_yield = true;
			a_wards = false;
		}
		Yielding().store(a_yield && Loaded(), std::memory_order_relaxed);
		if (!REX::W32::GetModuleHandleW(L"DynamicWards.dll")) {
			bool moved = false;
			for (const auto& rune : Runes()) {
				if (rune.ward) {
					RE::TESForm* const want = a_wards ? rune.dark : rune.light;
					moved = moved || rune.effect->data.associatedForm != want;
					rune.effect->data.associatedForm = want;
				}
			}
			// from a task of its own: the caller may hold a lock of ours, and the game's walk is never asked for inside one
			if (const auto* tasks = moved ? SKSE::GetTaskInterface() : nullptr) {
				tasks->AddTask([]() { LightKit::Guarded("a ward up as its rune's light changed", []() { DressWardUp(); }); });
			}
		}
		static bool told = false;
		if (auto* theirs = RE::TESForm::LookupByEditorID<RE::TESGlobal>(kTheirSwitch)) {
			if (!std::exchange(told, true)) {
				SKSE::log::info("Strange Runes has its own hand-light switch ({}): ours sets it, its records are left alone", kTheirSwitch);
			}
			theirs->value = a_theirs ? 1.0f : 0.0f;
			return;
		}
		if (!std::exchange(told, true)) {
			SKSE::log::info("Strange Runes has no hand-light switch of its own ({} not found): its hand runes wear our dark copies", kTheirSwitch);
		}
		for (const auto& rune : Runes()) {
			if (!rune.ward) {
				rune.effect->data.associatedForm = a_theirs ? rune.light : rune.dark;
			}
		}
	}

	inline void GiveBack()
	{
		Stopped() = true;
		Apply(true, true, false);
	}
}
