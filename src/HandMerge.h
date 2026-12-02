#pragma once

// HandMerge.h - "A shadow from each hand" off: both hands' lights stand at one point between her hands (Illuminated
// HerShadow.cpp, RELight Hooks.cpp). A shader that makes every light a shadow caster (Open Shaders' Promote, the shadow
// downloads) then draws one shadow map per light at that point - two for one shadow. Here ONE light of the point carries the
// light of all of them (their fades added, their colors mixed by fade, the farthest reach and radius of any of them) and the
// others are dark for the frame (fade 0: the shader drops a light with no light from its casters), so the point lights as
// before and casts once.
// Every value written here is taken back at the start of the next player update (TakeBack), before any other pass writes these
// lights: a writer that keeps its own last value (the fading module, the sliders, a steady light nobody rewrites) finds that
// value, never ours. A value someone else wrote since ours is theirs and stays. Main thread only.

#include "LightKit.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace HandMerge
{
	struct Written
	{
		RE::NiPointer<RE::NiPointLight> light;
		float                           ownFade{ 0.0f };
		RE::NiColor                     ownDiffuse{};
		RE::NiPoint3                    ownRadius{};
		std::array<std::uint32_t, 2>    ownWords{};
		float                           fade{ 0.0f };
		RE::NiColor                     diffuse{};
		RE::NiPoint3                    radius{};
		std::array<std::uint32_t, 2>    words{};
		bool                            isl{ false };
	};

	inline constexpr std::size_t kGroups = 4;

	// main thread only; the lights written this frame (held until the next player update's TakeBack), and per group the one that
	// carried its last merge - compared by address only, never read - so the shadow stays on one light instead of moving with a flicker
	inline std::vector<Written>                         gWritten;
	inline std::array<const RE::NiPointLight*, kGroups> gCarriers{};

	[[nodiscard]] inline bool Same(const RE::NiColor& a_a, const RE::NiColor& a_b) noexcept
	{
		return a_a.red == a_b.red && a_a.green == a_b.green && a_a.blue == a_b.blue;
	}

	[[nodiscard]] inline bool Same(const RE::NiPoint3& a_a, const RE::NiPoint3& a_b) noexcept
	{
		return a_a.x == a_b.x && a_a.y == a_b.y && a_a.z == a_b.z;
	}

	// the start of each player update: every light back to what it held before Merge, where nobody wrote it since; undone last
	// written first, so a light written twice ends with what it held before the first write
	inline void TakeBack()
	{
		const auto turn = LightKit::Turn();
		for (auto it = gWritten.rbegin(); it != gWritten.rend(); ++it) {
			auto& rt = it->light->GetLightRuntimeData();
			if (rt.fade == it->fade) {
				rt.fade = it->ownFade;
			}
			if (Same(rt.diffuse, it->diffuse)) {
				rt.diffuse = it->ownDiffuse;
			}
			if (Same(rt.radius, it->radius)) {
				rt.radius = it->ownRadius;
			}
			if (it->isl && LightKit::Isl::Read(it->light.get()) == it->words) {
				LightKit::Isl::Write(it->light.get(), it->ownWords);
			}
		}
		gWritten.clear();
	}

	// a load or a new game: the lights are the old game's
	inline void Drop()
	{
		gWritten.clear();
		gCarriers.fill(nullptr);
	}

	// after every pass wrote this frame's values: the lights of group a_group standing at one point (their places already set)
	// merged into one
	inline void Merge(std::size_t a_group, std::span<RE::NiPointLight* const> a_lights)
	{
		if (a_lights.size() < 2 || a_group >= kGroups) {
			return;
		}
		auto&             kept = gCarriers[a_group];
		RE::NiPointLight* carrier = nullptr;
		float             total = 0.0f;
		float             farthest = 0.0f;  // the largest fade over cutoff: reach² = K x fade / cutoff - size² (LightMath.h)
		RE::NiColor       mixed{};
		RE::NiPoint3      radius{};
		for (auto* light : a_lights) {
			const auto& rt = light->GetLightRuntimeData();
			if (rt.fade <= 0.0f) {
				continue;
			}
			total += rt.fade;
			mixed.red += rt.diffuse.red * rt.fade;
			mixed.green += rt.diffuse.green * rt.fade;
			mixed.blue += rt.diffuse.blue * rt.fade;
			radius = { std::max(radius.x, rt.radius.x), std::max(radius.y, rt.radius.y), std::max(radius.z, rt.radius.z) };
			if (LightKit::Isl::On(light) && LightKit::Isl::Cutoff(light) > 0.0f) {
				farthest = std::max(farthest, rt.fade / LightKit::Isl::Cutoff(light));
			}
			if (light == kept || !carrier || (carrier != kept && rt.fade > carrier->GetLightRuntimeData().fade)) {
				carrier = light;
			}
		}
		if (!carrier || total <= 0.0f) {
			return;
		}
		kept = carrier;
		const auto turn = LightKit::Turn();
		for (auto* light : a_lights) {
			auto&   rt = light->GetLightRuntimeData();
			Written w{ .light = RE::NiPointer<RE::NiPointLight>(light),
				.ownFade = rt.fade,
				.ownDiffuse = rt.diffuse,
				.ownRadius = rt.radius,
				.ownWords = LightKit::Isl::Read(light),
				.fade = 0.0f,
				.diffuse = {},
				.radius = {},
				.words = {},
				.isl = LightKit::Isl::On(light) };
			if (light == carrier) {
				// the cutoff that gives the summed fade the farthest reach of the merged lights
				if (w.isl && farthest > 0.0f) {
					LightKit::Isl::SetCutoff(light, total / farthest);
				}
				rt.fade = total;
				rt.diffuse = RE::NiColor{ mixed.red / total, mixed.green / total, mixed.blue / total };
				rt.radius = radius;
			} else {
				rt.fade = 0.0f;
			}
			w.fade = rt.fade;
			w.diffuse = rt.diffuse;
			w.radius = rt.radius;
			w.words = LightKit::Isl::Read(light);
			gWritten.push_back(std::move(w));
		}
	}
}
