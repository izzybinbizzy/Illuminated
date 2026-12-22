// The fading module (Illuminated and RELight - Spell Lighting NG carry identical copies; FadeConfig.h and FadeDevBench.cpp are each mod's own)
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see the LICENSE file and the notice at the top of main.cpp.
//
// The light's behaviour as plain numbers: no game types, so tests/test_fade.cpp builds and runs it on any compiler.
// A hand's charge fraction goes in; a brightness multiplier, a reach multiplier and a colour blend come out.
//
//   brightness = floor + (1 - floor) * curve(shown)      shown eases toward the real fraction
//              * sputter                                 below the threshold, stepped dips (not a smooth wave)
//              * (1 + pulse)                             a hit that spent charge
//              * (1 + flare)                             a soul gem that refilled it
//   colour     = lerp(base, cool target, amount)         below the threshold, toward grey or an ember tint

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <unordered_map>
#include <utility>

#include "FireColors.h"
#include "GlowScaled.h"

namespace Glow
{
	enum class Curve : int
	{
		kLinear = 0,
		kGentle = 1  // stays bright longer, drops near the end
	};

	enum class CoolTint : int
	{
		kGrey = 0,
		kEmber = 1
	};

	struct Tuning
	{
		float floor{ 0.10f };           // brightness left at 0% charge
		Curve curve{ Curve::kLinear };  // the light shrinks and dims evenly with the magicka, seen while casting
		float reachFollows{ 1.0f };     // 0: reach never changes, 1: reach follows the brightness curve fully
		float minReach{ 0.35f };        // reach never drops below this share of the light's own
		bool  sputter{ true };
		float sputterBelow{ 0.15f };    // fraction under which the light sputters
		float sputterStrength{ 0.6f };  // deepest dip, at the bottom of the sputter band
		bool  emptySteady{ true };      // at exactly 0 the light holds still at the floor
		bool  pulse{ true };
		float pulseStrength{ 0.6f };
		float pulseSeconds{ 0.30f };
		bool  flare{ true };
		float flareStrength{ 0.8f };
		float flareSeconds{ 0.70f };
		bool  cool{ true };
		float coolAmount{ 0.5f };    // toward grey, or ember for an orange fire light (TintFor)
		float fallSeconds{ 0.15f };  // how fast the shown level follows a drop
		float riseSeconds{ 0.35f };  // and a rise

		bool operator==(const Tuning&) const = default;
	};

	[[nodiscard]] inline float Clamp01(float a_v) noexcept { return std::clamp(a_v, 0.0f, 1.0f); }

	// how big the HUD elements draw on a screen this many lines tall: 1 at 1080, held between 0.6 and 2.5. The charge gems
	// take it, so the HUD grows with the screen - 1440p and 4K no smaller against the screen
	[[nodiscard]] inline float ScreenScale(float a_lines) noexcept
	{
		return std::isfinite(a_lines) ? std::clamp(a_lines / 1080.0f, 0.6f, 2.5f) : 1.0f;
	}

	// One gem's place as HUD NG's editor set it: moved by (dx, dy) in the HUD's own units, sized by (sx, sy) about its centre,
	// its opacity times alpha. Its answer comes in physical pixels, so the move is divided by the pixels per unit on each axis.
	// A number that cannot be used gives the gem's own place, so a bad answer never throws a gem off screen.
	struct Placement
	{
		float dx{ 0.0f }, dy{ 0.0f }, sx{ 1.0f }, sy{ 1.0f }, alpha{ 1.0f };
	};

	[[nodiscard]] inline Placement PlacementOf(double a_dx, double a_dy, double a_sx, double a_sy, double a_alpha, double a_pxX, double a_pxY) noexcept
	{
		const bool usable = std::isfinite(a_dx) && std::isfinite(a_dy) && std::isfinite(a_sx) && std::isfinite(a_sy) && std::isfinite(a_alpha) &&
		                    std::isfinite(a_pxX) && std::isfinite(a_pxY) && a_sx > 0.0 && a_sy > 0.0 && a_pxX > 0.0 && a_pxY > 0.0;
		if (!usable) {
			return {};
		}
		return { static_cast<float>(a_dx / a_pxX), static_cast<float>(a_dy / a_pxY), static_cast<float>(a_sx), static_cast<float>(a_sy),
			static_cast<float>(std::clamp(a_alpha, 0.0, 1.0)) };
	}

	// Where the HUD draws one of its own parts, as shares of the screen (0..1 across, 0..1 down), read off the HUD's movie
	// (FadeLights.cpp ReadHudBoxes): the stage's visible frame maps the movie's units onto the screen. Empty, reversed, not a
	// number or mostly off the screen = not there (Flash reports an empty clip as a box millions of units wide)
	struct HudBox
	{
		float x0{ 0.0f }, y0{ 0.0f }, x1{ 0.0f }, y1{ 0.0f };
		bool  ok{ false };
		bool  operator==(const HudBox&) const = default;
	};

	[[nodiscard]] inline HudBox BoxOnScreen(double a_xMin, double a_yMin, double a_xMax, double a_yMax, double a_left, double a_top, double a_right,
		double a_bottom) noexcept
	{
		const double w = a_right - a_left, h = a_bottom - a_top;
		const bool   usable = std::isfinite(a_xMin) && std::isfinite(a_yMin) && std::isfinite(a_xMax) && std::isfinite(a_yMax) && std::isfinite(w) &&
		                      std::isfinite(h) && w > 0.0 && h > 0.0 && a_xMax > a_xMin && a_yMax > a_yMin;
		if (!usable) {
			return {};
		}
		const HudBox b{ static_cast<float>((a_xMin - a_left) / w), static_cast<float>((a_yMin - a_top) / h), static_cast<float>((a_xMax - a_left) / w),
			static_cast<float>((a_yMax - a_top) / h), true };
		const float  cx = (b.x0 + b.x1) * 0.5f, cy = (b.y0 + b.y1) * 0.5f;
		if (cx < 0.0f || cx > 1.0f || cy < 0.0f || cy > 1.0f || b.x1 - b.x0 > 1.0f || b.y1 - b.y0 > 1.0f) {
			return {};
		}
		return b;
	}

	// the HUD parts the gems sit by: [0] the left hand's charge meter, [1] the right's; the health, magicka and stamina bars
	struct HudBoxes
	{
		std::array<HudBox, 2> meters{};
		std::array<HudBox, 3> bars{};
		bool                  operator==(const HudBoxes&) const = default;
	};

	// the HUD page's Gem place: by the charge meters or by the health bars
	enum class GemPlace : int
	{
		kChargeMeters = 0,  // above each of the HUD's own charge meters
		kBars = 1           // at the right end of the health, magicka and stamina bars
	};

	struct GemSpot
	{
		float x{ 0.0f }, y{ 0.0f };
	};

	// The two gems' centres in pixels on a screen a_w x a_h, each gem a_gemW x a_gemH with a_below pixels under it for its
	// percent; false when the HUD gave nothing to sit by (the caller keeps its fixed place). By the charge meters: each gem above
	// its hand's meter - one meter for both hands, or two meters close together, puts them side by side over the middle. By the
	// bars: side by side past the right end of the bars stacked with the health bar (or of any bar found, without it), level
	// with their middle. Always whole on the screen.
	[[nodiscard]] inline bool GemCentres(GemPlace a_place, const HudBoxes& a_b, float a_w, float a_h, float a_gemW, float a_gemH, float a_below,
		std::array<GemSpot, 2>& a_out) noexcept
	{
		const bool usable = std::isfinite(a_w) && std::isfinite(a_h) && std::isfinite(a_gemW) && std::isfinite(a_gemH) && std::isfinite(a_below) &&
		                    a_w > 0.0f && a_h > 0.0f && a_gemW > 0.0f && a_gemH > 0.0f && a_below >= 0.0f && a_gemW < a_w && a_gemH + a_below < a_h;
		if (!usable) {
			return false;
		}
		const float            gap = a_gemH * 0.25f, step = a_gemW * 1.9f;
		std::array<GemSpot, 2> out{};
		if (a_place == GemPlace::kChargeMeters) {
			const auto& l = a_b.meters[0];
			const auto& r = a_b.meters[1];
			if (!l.ok && !r.ok) {
				return false;
			}
			const auto above = [&](const HudBox& a_m) { return GemSpot{ (a_m.x0 + a_m.x1) * 0.5f * a_w, a_m.y0 * a_h - gap - a_below - a_gemH * 0.5f }; };
			out = { above(l.ok ? l : r), above(r.ok ? r : l) };
			if (std::abs(out[1].x - out[0].x) < step && std::abs(out[1].y - out[0].y) < a_gemH) {
				const float mid = (out[0].x + out[1].x) * 0.5f, top = std::min(out[0].y, out[1].y);
				out = { GemSpot{ mid - step * 0.5f, top }, GemSpot{ mid + step * 0.5f, top } };
			}
		} else {
			const auto& health = a_b.bars[0];
			// no health bar read but magicka and stamina apart (the vanilla HUD's layout, its health bar between them): the pair
			// sits over that gap, above the bars - level with them it sat on the health bar; their union would reach the screen's
			// right edge
			const auto& magicka = a_b.bars[1];
			const auto& stamina = a_b.bars[2];
			const bool  apart = !health.ok && magicka.ok && stamina.ok && (magicka.x1 < stamina.x0 || stamina.x1 < magicka.x0);
			const auto& l = magicka.x1 < stamina.x0 ? magicka : stamina;
			const auto& r = magicka.x1 < stamina.x0 ? stamina : magicka;
			// only a gap the pair fits in (a narrow one keeps the union's right end)
			if (apart && (r.x0 - l.x1) * a_w >= step + a_gemW) {
				const float mid = (l.x1 + r.x0) * 0.5f * a_w;
				const float y = std::min(l.y0, r.y0) * a_h - gap - a_below - a_gemH * 0.5f;
				out = { GemSpot{ mid - step * 0.5f, y }, GemSpot{ mid + step * 0.5f, y } };
			} else {
				HudBox u{};
				for (const auto& p : a_b.bars) {
					// with the health bar read, another bar counts only stacked with it (above or below, the same span); one in its row
					// is a side bar whose clip reaches under it (the vanilla HUD's magicka and stamina boxes overlap the health box)
					const bool other = health.ok && &p != &health;
					if (!p.ok || (other && (p.x1 < health.x0 || p.x0 > health.x1 || !(p.y1 <= health.y0 || p.y0 >= health.y1)))) {
						continue;
					}
					u = u.ok ? HudBox{ std::min(u.x0, p.x0), std::min(u.y0, p.y0), std::max(u.x1, p.x1), std::max(u.y1, p.y1), true } : p;
				}
				if (!u.ok) {
					return false;
				}
				const float x = u.x1 * a_w + gap + a_gemW * 0.5f, y = (u.y0 + u.y1) * 0.5f * a_h - a_below * 0.5f;
				out = { GemSpot{ x, y }, GemSpot{ x + step, y } };
			}
		}
		// whole on the screen, the pair moved together so one never covers the other: shifted in as a unit
		// when it fits side by side, else the second stacked above the first
		const float lo = a_gemW * 0.5f, hi = a_w - a_gemW * 0.5f;
		const float left = std::min(out[0].x, out[1].x), right = std::max(out[0].x, out[1].x);
		if (right - left <= hi - lo) {
			const float shift = left < lo ? lo - left : (right > hi ? hi - right : 0.0f);
			out[0].x += shift;
			out[1].x += shift;
		} else {
			out[0].x = out[1].x = std::clamp(out[0].x, lo, hi);
			out[1].y = out[0].y - a_gemH - a_below - gap;
		}
		for (auto& s : out) {
			s.y = std::clamp(s.y, a_gemH * 0.5f, a_h - a_gemH * 0.5f - a_below);
		}
		a_out = out;
		return true;
	}

	[[nodiscard]] inline float ApplyCurve(Curve a_curve, float a_f) noexcept
	{
		a_f = Clamp01(a_f);
		return a_curve == Curve::kGentle ? 1.0f - (1.0f - a_f) * (1.0f - a_f) : a_f;
	}

	// the steady brightness a fraction gives, before sputter, pulse and flare
	[[nodiscard]] inline float Level(const Tuning& a_t, float a_fraction) noexcept
	{
		const float floor = Clamp01(a_t.floor);
		return floor + (1.0f - floor) * ApplyCurve(a_t.curve, a_fraction);
	}

	// reach follows the level by `reachFollows`, never under `minReach`
	[[nodiscard]] inline float Reach(const Tuning& a_t, float a_level) noexcept
	{
		const float r = 1.0f + (Clamp01(a_level) - 1.0f) * Clamp01(a_t.reachFollows);
		return std::clamp(r, Clamp01(a_t.minReach), 1.0f);
	}

	// how far below the sputter threshold a fraction sits: 0 at the threshold, 1 at empty
	[[nodiscard]] inline float Depth(const Tuning& a_t, float a_fraction) noexcept
	{
		if (a_t.sputterBelow <= 0.0f || a_fraction >= a_t.sputterBelow) {
			return 0.0f;
		}
		return Clamp01((a_t.sputterBelow - a_fraction) / a_t.sputterBelow);
	}

	// a small deterministic generator, so a hand's sputter needs no shared state and tests are repeatable
	struct Rng
	{
		std::uint32_t       state{ 0x9E3779B9u };
		[[nodiscard]] float Next() noexcept  // [0, 1)
		{
			state ^= state << 13;
			state ^= state >> 17;
			state ^= state << 5;
			return static_cast<float>(state >> 8) * (1.0f / 16777216.0f);
		}
	};

	// Everything one hand remembers from frame to frame.
	struct Hand
	{
		float shown{ -1.0f };  // the eased fraction; < 0 until the first frame
		float lastFraction{ -1.0f };
		float pulseAge{ 1e9f };
		float pulseSize{ 0.0f };
		float flareAge{ 1e9f };
		float fallRate{ 0.0f };  // the fastest the charge has fallen lately, per second (let go over kFallRateSeconds)
		float maxFall{ 0.0f };   // the largest single fall lately (let go the same way)
		float lastDt{ 0.0f };    // the frame before this one, in seconds
		float lastDt2{ 0.0f };   // and the one before that
		// sputter: time into the current step, how long it lasts, the level it holds
		float stepAge{ 0.0f }, stepLength{ 0.0f }, stepLevel{ 1.0f };
		Rng   rng{};

		// the menu's preview buttons: the same pulse a spending hit starts, the same flare a refill starts
		void TriggerPulse(const Tuning& a_t) noexcept
		{
			pulseAge = 0.0f;
			pulseSize = a_t.pulseStrength * (std::max)(shown < 0.0f ? 1.0f : shown, 0.25f);
		}
		void TriggerFlare() noexcept { flareAge = 0.0f; }

		// a new weapon (or none): no pulse, no flare, the level jumps straight to the new fraction
		void Reset(float a_fraction, std::uint32_t a_seed) noexcept
		{
			shown = a_fraction;
			lastFraction = a_fraction;
			pulseAge = flareAge = 1e9f;
			fallRate = maxFall = lastDt = lastDt2 = 0.0f;
			pulseSize = 0.0f;
			stepAge = stepLength = 0.0f;
			stepLevel = 1.0f;
			rng.state = a_seed ? a_seed : 0x9E3779B9u;
		}
	};

	struct Output
	{
		float brightness{ 1.0f };  // multiplies the light's fade
		float reach{ 1.0f };       // multiplies its radius
		float cool{ 0.0f };        // 0..1 blend toward the cool colour
		bool  pulsed{ false };     // this frame started a pulse
		bool  flared{ false };     // this frame started a flare
	};

	// a hand at full whose numbers cannot move until the game says so: the fading pass may sleep on it. A staff out spends its charge with the cast, a
	// bound weapon's time runs on
	[[nodiscard]] inline bool RestsAtFull(bool a_spell, bool a_bound, bool a_staffOut, float a_fraction, const Output& a_out) noexcept
	{
		constexpr float kSlack = 0.002f;
		return (a_spell || (!a_bound && !a_staffOut)) && a_fraction >= 0.999f && std::fabs(a_out.brightness - 1.0f) < kSlack &&
		       std::fabs(a_out.reach - 1.0f) < kSlack && a_out.cool <= 0.0f;
	}

	// the hand casters lit at their last update (a casting light or hand art on), by address, never read through. The caller holds a lock
	class LitCasters
	{
	public:
		// lit anew: not lit on the player update before this one, or with another light or art than then - a draw, an equip, an arrival
		[[nodiscard]] bool Anew(const void* a_caster, const void* a_light, const void* a_art, std::uint32_t a_update)
		{
			const Seen now{ a_light, a_art, a_update };
			const auto it = seen.find(a_caster);
			if (it == seen.end()) {
				if (seen.size() >= kMany) {
					std::erase_if(seen, [a_update](const auto& a_kv) { return a_update - a_kv.second.update > 1; });
				}
				seen.emplace(a_caster, now);
				return true;
			}
			const Seen was = std::exchange(it->second, now);
			return a_update - was.update > 1 || was.light != a_light || was.art != a_art;
		}

		void Clear() noexcept { seen.clear(); }

	private:
		struct Seen
		{
			const void*   light{ nullptr };
			const void*   art{ nullptr };
			std::uint32_t update{ 0 };
		};

		static constexpr std::size_t kMany = 64;  // past this many, the casters no longer lit are let go first

		std::unordered_map<const void*, Seen> seen;
	};

	// charge that fell by more than this counts as spent on a hit; rose by more, as a recharge
	inline constexpr float kSpendStep = 0.0005f;
	inline constexpr float kRefillStep = 0.01f;
	// A hit is a fall that stands out. A charge drained steadily (a concentration staff, a mod that drains charge over time)
	// falls every frame, by more on a long frame, a frame late after a hitch (when the game spends it after our read), or
	// in steps a few times a second, on its own clock; none of that is a hit. So a fall past kSpendStep is a hit only when
	// it is kHitRatio times both
	//   - the largest single fall lately, and
	//   - what the recent drain rate takes over this frame and the one before (a fall may be a frame late),
	// both let go over kFallRateSeconds (the rate faster while the charge holds still). A steady drain is one pulse when it starts; a hit while a drain runs still stands
	// out when hits are well apart (0.8 s is tested). What cannot be told apart by the numbers: two like hits within about
	// a third of a second are one pulse (the first raises the bar) - within about half a second while a drain runs, as
	// the drain keeps the first hit's rate from being let go quickly; a drain in steps further apart than about a third of
	// a second pulses on each step; and a hitch that swallows two or more of a stepped drain's steps can read as one hit.
	inline constexpr float kHitRatio = 4.0f;
	inline constexpr float kFallRateSeconds = 0.25f;  // how long the recent drain is remembered (a hit counts too)
	inline constexpr float kStillSeconds = 0.05f;     // how fast the drain rate is let go while the charge holds still

	[[nodiscard]] inline float Ease(float a_from, float a_to, float a_dt, float a_seconds) noexcept
	{
		if (a_seconds <= 0.0f) {
			return a_to;
		}
		const float k = 1.0f - std::exp(-a_dt / a_seconds);
		return a_from + (a_to - a_from) * k;
	}

	// One frame of one hand. `a_fraction` is the charge fraction (0..1), `a_dt` the frame time in seconds. `a_timed`: the
	// fraction is a clock running down (a bound weapon's spell), not a charge - it falls every frame, and a fall is not a
	// hit, nor a rise a refill, so it never pulses or flares.
	[[nodiscard]] inline Output Step(const Tuning& a_t, Hand& a_h, float a_fraction, float a_dt, bool a_timed = false) noexcept
	{
		Output out;
		// a NaN would pass through std::clamp and stay in the hand's eased level for good: a fraction the game could not
		// give counts as full (no dimming), a frame time it could not give as no time
		a_fraction = std::isfinite(a_fraction) ? Clamp01(a_fraction) : 1.0f;
		// the frame's real length for the drain's rate (up to 5 s: a hitch's fall is the hitch's), a quarter second at most
		// for the easing and the effects, so one long frame does not jump them
		const float realDt = std::isfinite(a_dt) ? std::clamp(a_dt, 0.0f, 5.0f) : 0.0f;
		a_dt = (std::min)(realDt, 0.25f);
		if (a_h.shown < 0.0f) {
			a_h.Reset(a_fraction, a_h.rng.state);
		}

		// what changed since last frame
		const float delta = a_fraction - a_h.lastFraction;
		// let go by time, but across a hitch (a frame more than twice the longer of the two before) by no more than that
		// one, and never more than 1/30 s: a hitch is not a pause in the drain, and what it owes comes due on the frame
		// after. The longer of two, so frames alternating one and two intervals (vsync, a missed deadline) are not hitches;
		// a steady low frame rate is let go in real time
		const float recent = (std::max)(a_h.lastDt, a_h.lastDt2);
		const bool  hitch = recent > 0.0f && realDt > 2.0f * recent;
		const float step = hitch ? (std::min)(recent, 1.0f / 30.0f) : realDt;
		a_h.maxFall *= std::exp(-step / kFallRateSeconds);
		// the rate is a drain's: it holds while the charge keeps falling, and is let go quickly on a frame where it does
		// not (hits come with still frames between them, a drain does not)
		a_h.fallRate *= std::exp(-step / (delta < 0.0f ? kFallRateSeconds : kStillSeconds));
		if (a_timed) {
			// a clock: no moments
		} else if (delta < -kSpendStep) {
			const float usual = (std::max)(a_h.maxFall, a_h.fallRate * (realDt + a_h.lastDt));
			if (a_t.pulse && -delta > kHitRatio * usual + kSpendStep) {
				a_h.pulseAge = 0.0f;
				a_h.pulseSize = a_t.pulseStrength * (std::max)(a_h.shown, 0.25f);  // a near-empty hit still shows
				out.pulsed = true;
			}
		} else if (delta > kRefillStep && a_t.flare) {
			a_h.flareAge = 0.0f;
			out.flared = true;
		}
		a_h.lastFraction = a_fraction;
		// every fall raises the largest fall and the rate at once (so the same fall again, a drain's second frame, is not a
		// hit). A clock's fall is neither
		if (delta < 0.0f && !a_timed) {
			a_h.maxFall = (std::max)(a_h.maxFall, -delta);
			a_h.fallRate = (std::max)(a_h.fallRate, -delta / (std::max)(realDt, 0.001f));
		}
		a_h.lastDt2 = a_h.lastDt;
		a_h.lastDt = realDt;

		a_h.shown = Ease(a_h.shown, a_fraction, a_dt, a_fraction < a_h.shown ? a_t.fallSeconds : a_t.riseSeconds);
		const float shown = a_h.shown;

		float level = Level(a_t, shown);

		// sputter: stepped dips, deeper the closer to empty; empty itself holds still if emptySteady
		const float depth = a_t.sputter ? Depth(a_t, shown) : 0.0f;
		const bool  empty = shown <= 0.001f;
		if (depth > 0.0f && !(empty && a_t.emptySteady)) {
			a_h.stepAge += a_dt;
			if (a_h.stepAge >= a_h.stepLength) {
				a_h.stepAge = 0.0f;
				// short, irregular steps: most near full, some deep - a failing enchantment, not a breathing one
				a_h.stepLength = 0.04f + 0.14f * a_h.rng.Next();
				const float roll = a_h.rng.Next();
				const float dip = roll < 0.35f ? (0.55f + 0.45f * a_h.rng.Next()) : 0.15f * a_h.rng.Next();
				a_h.stepLevel = 1.0f - Clamp01(a_t.sputterStrength) * depth * dip;
			}
			level *= a_h.stepLevel;
		} else {
			a_h.stepLevel = 1.0f;
			a_h.stepAge = a_h.stepLength = 0.0f;
		}

		// pulse: a quick spike that falls off (square of the time left)
		float boost = 0.0f;
		if (a_h.pulseAge < a_t.pulseSeconds) {
			const float left = 1.0f - a_h.pulseAge / a_t.pulseSeconds;
			boost += a_h.pulseSize * left * left;
			a_h.pulseAge += a_dt;
		}
		// flare: a swell and settle (half a sine)
		if (a_h.flareAge < a_t.flareSeconds) {
			boost += a_t.flareStrength * std::sin(std::numbers::pi_v<float> * a_h.flareAge / a_t.flareSeconds);
			a_h.flareAge += a_dt;
		}

		out.brightness = level * (1.0f + boost);
		out.reach = Reach(a_t, Level(a_t, shown));  // reach ignores the flicker and spikes: only the steady level
		out.cool = a_t.cool ? Clamp01(a_t.coolAmount) * Depth(Tuning{ .sputterBelow = a_t.sputterBelow }, shown) : 0.0f;
		return out;
	}

	// Bound weapons have no charge: the fraction is the time the spell has left, full until the last `a_fadeSeconds`.
	[[nodiscard]] inline float BoundFraction(float a_elapsed, float a_duration, float a_fadeSeconds) noexcept
	{
		if (a_duration <= 0.0f) {
			return 1.0f;  // no duration: it lasts until dispelled
		}
		const float left = a_duration - a_elapsed;
		if (a_fadeSeconds <= 0.0f) {
			return left > 0.0f ? 1.0f : 0.0f;
		}
		return Clamp01(left / a_fadeSeconds);
	}

	// What a hand's light follows, and whether it is a clock (see Step's a_timed). A bound weapon a rule treats as bound
	// follows its spell's time left, over the rule's fade window (a clock); a bound weapon a rule puts on charge has none,
	// so it stays full; anything else follows its charge.
	struct Follow
	{
		float fraction{ 1.0f };
		bool  timed{ false };
	};
	[[nodiscard]] inline Follow FollowOf(bool a_bound, bool a_boundRule, float a_current, float a_max, float a_fadeSeconds,
		float a_charge) noexcept
	{
		if (!a_bound) {
			return { a_charge, false };
		}
		if (!a_boundRule) {
			return { 1.0f, false };
		}
		return { BoundFraction(a_max - a_current, a_max, a_fadeSeconds), true };
	}

	// What the HUD's charge gem shows for a hand: the light's fraction (`a_light`: its charge, or the preview) - except a bound
	// weapon's, which counts its spell's WHOLE time down while its light holds full until the last seconds (else a bound
	// sword showed no gem). A bound weapon with no duration (it lasts until dispelled) shows the light's value
	[[nodiscard]] inline float HudFraction(bool a_bound, bool a_preview, float a_current, float a_max, float a_light) noexcept
	{
		if (a_preview || !a_bound || !(a_max > 0.0f)) {
			return a_light;
		}
		return Clamp01(a_current / a_max);
	}

	struct Rgb
	{
		float r{ 1.0f }, g{ 1.0f }, b{ 1.0f };
	};

	// the colour a light cools toward: its own brightness in grey, or that brightness in a dull ember
	[[nodiscard]] inline Rgb CoolTarget(const Rgb& a_c, CoolTint a_tint) noexcept
	{
		const float luma = 0.2126f * a_c.r + 0.7152f * a_c.g + 0.0722f * a_c.b;
		if (a_tint == CoolTint::kGrey) {
			return { luma, luma, luma };
		}
		return { std::min(luma * 1.45f, 1.0f), luma * 0.62f, luma * 0.30f };
	}

	[[nodiscard]] inline Rgb Cool(const Rgb& a_c, CoolTint a_tint, float a_amount) noexcept
	{
		const Rgb   t = CoolTarget(a_c, a_tint);
		const float k = Clamp01(a_amount);
		return { a_c.r + (t.r - a_c.r) * k, a_c.g + (t.g - a_c.g) * k, a_c.b + (t.b - a_c.b) * k };
	}

	// an orange light (any scale): its hue between 10 and 50 degrees, and not washed out
	[[nodiscard]] inline bool IsOrange(const Rgb& a_c) noexcept
	{
		const float top = (std::max)({ a_c.r, a_c.g, a_c.b }), low = (std::min)({ a_c.r, a_c.g, a_c.b });
		if (!(top > 0.0f) || !std::isfinite(top + low) || (top - low) / top < 0.35f || a_c.r < top) {
			return false;
		}
		const float hue = 60.0f * (a_c.g - a_c.b) / (top - low);  // red is the top channel: -60..60
		return hue >= 10.0f && hue <= 50.0f;
	}

	// a light's color (0 to 1) as the eye sees it: a flame's or bound blade's drawn color is deeper than what it shows (FireColors.h)
	[[nodiscard]] inline Rgb AsSeen(const Rgb& a_light) noexcept
	{
		const float top = (std::max)({ a_light.r, a_light.g, a_light.b });
		if (!std::isfinite(a_light.r + a_light.g + a_light.b) || top > 1.0f) {
			return a_light;
		}
		const auto            byte = [](float a_c) { return static_cast<std::uint8_t>(std::lround(Clamp01(a_c) * 255.0f)); };
		const FireColors::Rgb own{ byte(a_light.r), byte(a_light.g), byte(a_light.b) };
		const auto            shown = FireColors::OnScreen(own);
		return shown == own ? a_light : Rgb{ shown.r / 255.0f, shown.g / 255.0f, shown.b / 255.0f };
	}

	// a light cools toward grey, unless its magic is fire AND the light itself is seen as orange
	[[nodiscard]] inline CoolTint TintFor(bool a_fire, const Rgb& a_light) noexcept
	{
		return a_fire && IsOrange(AsSeen(a_light)) ? CoolTint::kEmber : CoolTint::kGrey;
	}
}
