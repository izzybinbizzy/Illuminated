#pragma once

// HandMerge.h - "A shadow from each hand" off: both hands' lights stand at one point between her hands (Illuminated
// HerShadow.cpp, RELight Hooks.cpp). A shader that makes every light a shadow caster (Open Shaders' Promote, the shadow
// downloads) then draws one shadow map per light at that point - two for one shadow. Here ONE light of the point carries the
// light of all of them (their fades added, their colors mixed by fade, the farthest reach and radius of any of them) and the
// others are dark and hidden for the frame (a hidden light is no shadow candidate), so the point lights as before and casts
// once.
// Every value written here is taken back at the start of the next player update (TakeBack), before any other pass writes these
// lights: a writer that keeps its own last value (the fading module, the sliders, a steady light nobody rewrites) finds that
// value, never ours. A value someone else wrote since ours is theirs and stays. Main thread only.

#include "LightKit.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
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
		bool                            ownCulled{ false };
		bool                            culled{ false };  // a dark one held out of the scene's casters for the frame (Merge)
	};

	inline constexpr std::size_t kGroups = 4;

	// main thread only; the lights written this frame (held until the next player update's TakeBack), and per group the one that
	// carried its last merge - compared by address only, never read - so the shadow stays on one light instead of moving with a flicker
	inline std::vector<Written>                         gWritten;
	inline std::array<const RE::NiPointLight*, kGroups> gCarriers{};
	inline std::atomic<bool>                            gHolding{ false };  // gWritten holds a light; set in a turn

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
			// shown again whatever wrote the words since: nothing hides a merged light before this call (Light Placer culls only in
			// the caster update, inside the player update after it; a pass of ours that runs between takes the merge back first)
			if (it->culled && it->light->GetAppCulled()) {
				it->light->SetAppCulled(it->ownCulled);
			}
			if (it->isl && LightKit::Isl::Read(it->light.get()) == it->words) {
				LightKit::Isl::Write(it->light.get(), it->ownWords);
			}
		}
		gWritten.clear();
		gHolding.store(false, std::memory_order_release);
	}

	// a load or a new game: every merged value given back first (a load that fails resumes the old game), then forgotten
	inline void Drop()
	{
		TakeBack();
		gCarriers.fill(nullptr);
	}

	// a light whose values this frame's merge wrote: the fading module and Lights by Item leave it until TakeBack gives them back.
	// An effect update may ask from another thread: the list is read in a turn, as Merge and TakeBack write it
	[[nodiscard]] inline bool Holds(const RE::NiLight* a_light)
	{
		if (!gHolding.load(std::memory_order_acquire)) {
			return false;
		}
		const auto turn = LightKit::Turn();
		return std::ranges::any_of(gWritten, [a_light](const Written& a_w) { return a_w.light.get() == a_light; });
	}

	// after every pass wrote this frame's values: the lights of group a_group standing at one point (their places already set)
	// merged into one
	inline void Merge(std::size_t a_group, std::span<RE::NiPointLight* const> a_lights)
	{
		if (a_lights.size() < 2 || a_group >= kGroups) {
			return;
		}
		const auto        turn = LightKit::Turn();
		auto&             kept = gCarriers[a_group];
		RE::NiPointLight* carrier = nullptr;
		float             total = 0.0f;
		float             farthest = 0.0f;  // the farthest reach of the merged inverse-square lights (LightMath.h IslReach)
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
			if (LightKit::Isl::On(light)) {
				farthest = std::max(farthest, LightKit::IslReach(rt.fade, LightKit::Isl::Cutoff(light), rt.radius.z));
			}
			if (light == kept || !carrier || (carrier != kept && rt.fade > carrier->GetLightRuntimeData().fade)) {
				carrier = light;
			}
		}
		if (!carrier || total <= 0.0f) {
			return;
		}
		// the cutoff that gives the summed fade the farthest reach at the largest size, written as it is: Light Limit Fix reads a
		// light's runtime cutoff unclamped and takes exactly 1 for "the default" (Open Shaders RadiusMath.h CalculateRadius), so the
		// 0.01-0.99 of a made light is only ours - the merge steps off 1 and keeps it above 0
		float cutoff = 0.0f;
		if (LightKit::Isl::On(carrier) && farthest > 0.0f) {
			cutoff = LightKit::kK * total / (farthest * farthest + radius.z * radius.z);
			if (cutoff == 1.0f) {
				cutoff = std::nextafter(1.0f, 0.0f);
			}
		}
		kept = carrier;
		gWritten.reserve(gWritten.size() + a_lights.size());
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
				.isl = LightKit::Isl::On(light),
				.ownCulled = light->GetAppCulled(),
				.culled = false };
			if (light == carrier) {
				if (cutoff > 0.0f) {
					LightKit::Isl::SetCutoff(light, cutoff, std::numeric_limits<float>::min(), std::numeric_limits<float>::max());
				}
				rt.fade = total;
				rt.diffuse = RE::NiColor{ mixed.red / total, mixed.green / total, mixed.blue / total };
				rt.radius = radius;
			} else {
				// dark and hidden for the frame: a promoting shader keeps every light of the scene's shadow list a candidate, a dark one
				// too (its slot held at the smallest tile and redrawn every 240 frames - Open Shaders ShadowScheduler.cpp), a hidden one not
				rt.fade = 0.0f;
				light->SetAppCulled(true);
				w.culled = true;
			}
			w.fade = rt.fade;
			w.diffuse = rt.diffuse;
			w.radius = rt.radius;
			w.words = LightKit::Isl::Read(light);
			gWritten.push_back(std::move(w));
		}
		gHolding.store(true, std::memory_order_release);
	}
}
