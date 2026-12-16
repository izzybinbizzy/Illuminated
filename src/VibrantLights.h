// Shared by Illuminated and RELight - Spell Lighting NG (the master: Tools\Shared Plugin Code\VibrantLights.h)
// GPL-3.0-or-later; see each plugin's LICENSE.txt.
//
// Vibrant Weapons EAE - Enchantment Lights (SeaSparrow, Nexus 136564) lights Vibrant Weapons EAE's enchantment art through Light
// Placer, from the light records of its own plugin. Beside our own lights on that art that is two lights on one blade, so by default
// ours light it and those records are written dark; the mod's switch gives the blades back to them (and our rows step aside there).
// Light Placer reads a record's strength each time it hangs the light (its LightData::GetFade), so this is done on the records at
// data load and on a setting change: no hook and no pass. A blade already drawn keeps the light it has until it is drawn again.
//
// Vibrant Weapons EAE's own art: Enchantment Art Extender (SeaSparrow) puts it into the weapon's enchantment controller, so a blade
// wears it exactly while that controller's art is one of the plugin's art records (OnBlade). Light Placer and RE::Light light such a
// blade by the enchantment's shader, as any other, and look no art up for it: each mod gives that light its Vibrant option.

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace VibrantLights
{
	inline constexpr const char* kPlugin = "VibrantWeaponsLightData.esp";
	inline constexpr const char* kArtPlugin = "Vibrant weapons EAE.esp";

	// Vibrant Weapons EAE's art records, sorted; made at data load and only read after it, from any thread
	[[nodiscard]] inline std::vector<const RE::BGSArtObject*>& Arts()
	{
		static std::vector<const RE::BGSArtObject*> arts;
		return arts;
	}

	// data load, main thread. -> how many
	inline std::size_t FindArts()
	{
		auto& arts = Arts();
		arts.clear();
		auto*       data = RE::TESDataHandler::GetSingleton();
		const auto* mod = data ? data->LookupModByName(kArtPlugin) : nullptr;
		if (!mod) {
			return 0;
		}
		for (const auto* art : data->GetFormArray<RE::BGSArtObject>()) {
			if (art && art->GetFile(0) == mod) {
				arts.push_back(art);
			}
		}
		std::ranges::sort(arts, std::less<>{});
		return arts.size();
	}

	// a weapon's enchantment controller whose blade wears that art
	[[nodiscard]] inline bool OnBlade(const RE::WeaponEnchantmentController* a_weapon)
	{
		return a_weapon && a_weapon->art && std::ranges::binary_search(Arts(), a_weapon->art, std::less<>{});
	}

	struct Kept
	{
		RE::TESObjectLIGH*                               light{ nullptr };
		float                                            fade{ 0.0f };
		std::uint32_t                                    radius{ 0 };
		REX::EnumSet<RE::TES_LIGHT_FLAGS, std::uint32_t> flags{};
	};

	// found once at data load, read and written on the main thread only
	[[nodiscard]] inline std::vector<Kept>& Lights()
	{
		static std::vector<Kept> lights;
		return lights;
	}

	// data load, main thread: every light record of the add-on's plugin (it holds nothing else), with its own values kept. -> how many
	inline std::size_t Find()
	{
		auto& lights = Lights();
		lights.clear();
		auto*       data = RE::TESDataHandler::GetSingleton();
		const auto* mod = data ? data->LookupModByName(kPlugin) : nullptr;
		if (!mod) {
			return 0;
		}
		for (auto* light : data->GetFormArray<RE::TESObjectLIGH>()) {
			if (light && light->GetFile(0) == mod) {
				lights.push_back({ light, light->fade, light->data.radius, light->data.flags });
			}
		}
		return lights.size();
	}

	[[nodiscard]] inline bool Loaded() { return !Lights().empty(); }

	// main thread: a_theirs = the records as the add-on made them; false = no strength, the smallest reach (1, never 0, so no
	// attenuation divides by zero) and no shadow, so a light Light Placer hangs from them lights nothing and takes no shadow slot
	inline void Apply(bool a_theirs)
	{
		for (const auto& kept : Lights()) {
			auto* light = kept.light;
			light->fade = a_theirs ? kept.fade : 0.0f;
			light->data.radius = a_theirs ? kept.radius : 1;
			light->data.flags = kept.flags;
			if (!a_theirs) {
				light->data.flags.reset(RE::TES_LIGHT_FLAGS::kSpotShadow, RE::TES_LIGHT_FLAGS::kHemiShadow, RE::TES_LIGHT_FLAGS::kOmniShadow);
			}
		}
	}
}
