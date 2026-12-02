#pragma once

// HandMerge.h - "A shadow from each hand" off: both hands' lights stand at one point between her hands (Illuminated
// HerShadow.cpp, RELight Hooks.cpp). A shader that makes every light a shadow caster (Open Shaders' Promote, the shadow
// downloads) then draws one shadow map per light at that point - two for one shadow. Here ONE light of the point carries the
// light of all of them (their fades added, their colors mixed by fade, its inverse-square cutoff raised by the same share so
// its reach stays where the lights' reach was) and the others are dark for the frame (fade 0: the shader drops a light with no
// light from its casters), so the point lights as before and casts once.
// Every value written here is taken back at the start of the next player update (TakeBack), before any other pass writes these
// lights: a writer that keeps its own last value (the fading module, the sliders, a steady light nobody rewrites) finds that
// value, never ours. A value someone else wrote since ours is theirs and stays. Main thread only.

#include "LightKit.h"

#include <array>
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
		std::array<std::uint32_t, 2>    ownWords{};
		float                           fade{ 0.0f };
		RE::NiColor                     diffuse{};
		std::array<std::uint32_t, 2>    words{};
		bool                            isl{ false };
	};

	// main thread only; the lights written this frame (held until the next player update's TakeBack), and the one that carried
	// the last merge - compared by address only, never read - so the shadow stays on one light instead of moving with a flicker
	inline std::vector<Written>    gWritten;
	inline const RE::NiPointLight* gCarrier{ nullptr };

	[[nodiscard]] inline bool Same(const RE::NiColor& a_a, const RE::NiColor& a_b) noexcept
	{
		return a_a.red == a_b.red && a_a.green == a_b.green && a_a.blue == a_b.blue;
	}

	// the start of each player update: every light back to what it held before Merge, where nobody wrote it since
	inline void TakeBack()
	{
		if (gWritten.empty()) {
			return;
		}
		const auto turn = LightKit::Turn();
		for (const auto& w : gWritten) {
			auto& rt = w.light->GetLightRuntimeData();
			if (rt.fade == w.fade) {
				rt.fade = w.ownFade;
			}
			if (Same(rt.diffuse, w.diffuse)) {
				rt.diffuse = w.ownDiffuse;
			}
			if (w.isl && LightKit::Isl::Read(w.light.get()) == w.words) {
				LightKit::Isl::Write(w.light.get(), w.ownWords);
			}
		}
		gWritten.clear();
	}

	// a load or a new game: the lights are the old game's
	inline void Drop()
	{
		gWritten.clear();
		gCarrier = nullptr;
	}

	// after every pass wrote this frame's values: the lights standing at one point (their places already set) merged into one
	inline void Merge(std::span<RE::NiPointLight* const> a_lights)
	{
		if (a_lights.size() < 2) {
			return;
		}
		RE::NiPointLight* carrier = nullptr;
		float             total = 0.0f;
		RE::NiColor       mixed{};
		for (auto* light : a_lights) {
			const auto& rt = light->GetLightRuntimeData();
			if (rt.fade <= 0.0f) {
				continue;
			}
			total += rt.fade;
			mixed.red += rt.diffuse.red * rt.fade;
			mixed.green += rt.diffuse.green * rt.fade;
			mixed.blue += rt.diffuse.blue * rt.fade;
			if (light == gCarrier || !carrier || (carrier != gCarrier && rt.fade > carrier->GetLightRuntimeData().fade)) {
				carrier = light;
			}
		}
		if (!carrier || total <= 0.0f) {
			return;
		}
		gCarrier = carrier;
		const auto turn = LightKit::Turn();
		for (auto* light : a_lights) {
			auto&   rt = light->GetLightRuntimeData();
			Written w{ .light = RE::NiPointer<RE::NiPointLight>(light),
				.ownFade = rt.fade,
				.ownDiffuse = rt.diffuse,
				.ownWords = LightKit::Isl::Read(light),
				.fade = 0.0f,
				.diffuse = {},
				.words = {},
				.isl = LightKit::Isl::On(light) };
			if (light == carrier) {
				// reach from fade / cutoff (LightMath.h): the cutoff raised by the fade's own share keeps the lights' reach
				if (w.isl && rt.fade > 0.0f) {
					LightKit::Isl::SetCutoff(light, LightKit::Isl::Cutoff(light) * (total / rt.fade));
				}
				rt.fade = total;
				rt.diffuse = RE::NiColor{ mixed.red / total, mixed.green / total, mixed.blue / total };
			} else {
				rt.fade = 0.0f;
			}
			w.fade = rt.fade;
			w.diffuse = rt.diffuse;
			w.words = LightKit::Isl::Read(light);
			gWritten.push_back(std::move(w));
		}
	}
}
