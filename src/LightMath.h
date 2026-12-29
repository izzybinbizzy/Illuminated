// LightMath - the plain-number part of LightKit (Illuminated and RELight - Spell Lighting NG both use it)
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see the LICENSE file and the notice at the top of main.cpp.
//
// Nothing of the game in here, so tests/test_fade.cpp builds and checks it off the game (PC Runner\fade tests.py, against
// both mods' copies). LightKit.h includes it; the game-facing helpers stay there. Kept byte for byte the same in both mods
// by PC Runner\fade copies check.py, as LightKit.h is.
//
//   Lower, SameText    the one lower-casing helper and the one case-blind compare every file uses
//   StringMap          std::string keys looked up by std::string_view without a temporary string
//   CutoffFor          the cutoff of an inverse-square light (the build's K, as gen.py and relightgen.py write every config)
//   IslReach, PlainOf  how far such a light reaches, and the same light drawn by the game's own lighting (ENB, Vanilla);
//                      PlainAt, the same from a reach already worked out; LightPlacerSize, a record's size as Light Placer reads it;
//                      NeverDimmer, the fade a raised light keeps so it is never dimmer than the light it was raised from
//   ToScreen           linear light -> the screen's color (Dynamic Wards' wardgen.srgb); ToLinear the way back
//   KeyAt              a fade controller's value at a time (Truman's KeyframeSequence maths, RE::Light's controller.h)
//   kFleshLooks        the five flesh spells' light colors when FleshFX's look wins on them; AtStrengthOf, a color carried
//                      at another light's strength
//   ChromaMean         an art's color off its effect shaders' emissive colors (an automatic hand light's third source)
//   GroupColors        the color of a spell's resistance (its last source)

#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <limits>
#include <cstdint>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace LightKit
{
	// std::string keys looked up by std::string_view without a temporary string
	struct StringHash
	{
		using is_transparent = void;
		[[nodiscard]] std::size_t operator()(std::string_view a_text) const noexcept { return std::hash<std::string_view>{}(a_text); }
	};
	template <class T>
	using StringMap = std::unordered_map<std::string, T, StringHash, std::equal_to<>>;

	// a lower-case copy (ASCII: editor IDs, keys, file names)
	[[nodiscard]] inline std::string Lower(std::string_view a_text)
	{
		std::string out(a_text);
		std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return out;
	}

	// the same text whatever its case
	[[nodiscard]] inline bool SameText(std::string_view a, std::string_view b) noexcept
	{
		return a.size() == b.size() && std::ranges::equal(a, b, [](char x, char y) {
			return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
		});
	}

	// The build's cutoff constant (0.8 * 69.99², as gen.py and relightgen.py write every config's cutoff) and the size a
	// light made here carries in its radius' z
	inline constexpr float kK = 3918.88f;
	inline constexpr float kLightSize = 1.414f;

	namespace Isl
	{
		inline constexpr std::uint32_t kFlag = 1u << 10;
		inline constexpr std::uint32_t kInitialised = 1u << 8;  // Light Limit Fix marks every light it makes so (LightFlags::Initialised)
		// the color is used as it is: without it Open Shaders' Linear Lighting converts it once more and orange turns red
		inline constexpr std::uint32_t kLinear = 1u << 11;
		inline constexpr float         kLowestCutoff = 0.01f, kHighestCutoff = 0.99f;
		// a light the game made (a spell's spray light) carries cutoff exactly 1, which Light Limit Fix reads as "none of its own"
		// and draws at its default of 0.05, the value Open Shaders and Bottled Shaders document for a light that casts no shadow
		inline constexpr float        kUnsetCutoff = 1.0f, kUnsetCutoffDrawn = 0.05f;
		[[nodiscard]] constexpr float DrawnCutoff(float a_cutoff) noexcept { return a_cutoff == kUnsetCutoff ? kUnsetCutoffDrawn : a_cutoff; }
	}

	// cutoff = K * fade / (reach² + size²), kept where Community Shaders reads a cutoff
	[[nodiscard]] inline float CutoffFor(float a_fade, float a_reach, float a_size = kLightSize) noexcept
	{
		// in double: a huge fade or reach squared stays finite before the clamp
		const double cutoff = static_cast<double>(kK) * a_fade / (static_cast<double>(a_reach) * a_reach + static_cast<double>(a_size) * a_size);
		return static_cast<float>(std::clamp(cutoff, static_cast<double>(Isl::kLowestCutoff), static_cast<double>(Isl::kHighestCutoff)));
	}

	// How far an inverse-square light reaches (reach² = K x fade / cutoff - size²), and the same light drawn by the game's own
	// lighting (ENB, Vanilla): Dynamic Wards' house light - LTBG section 4's reach 133 drawn at radius 178 with fade 1.14
	// (wardgen.plain_light), never shorter than the radius the light already states. The one copy of this maths in both mods.
	[[nodiscard]] inline float IslReach(float a_fade, float a_cutoff, float a_size = kLightSize) noexcept
	{
		if (a_cutoff <= 0.0f || a_fade <= 0.0f) {
			return 0.0f;
		}
		return static_cast<float>(std::sqrt((std::max)(static_cast<double>(kK) * a_fade / a_cutoff - static_cast<double>(a_size) * a_size, 0.0)));
	}
	// What the shader takes off a light's fade over cutoff, per size²: reach² = K x fade / cutoff - kReachOffset x size². IslReach
	// above keeps the plain size² its shipped cutoffs were worked out with.
	inline constexpr float kReachOffset = kK / 2.0f;
	// Light Limit Fix draws an inverse-square light at four times its fade (its ProcessLight) and writes back the reach that gives
	inline constexpr float kDrawnTimes = 4.0f;
	// How far Light Limit Fix draws an inverse-square light (its CalculateRadius): a carrier solved with the same terms reaches as its
	// farthest member does whatever size each carries. A shadow light that states less is dark past what it states: the game draws its
	// shadow only inside the box of that radius, and all that is lit outside it reads as in shadow, a square on the screen
	[[nodiscard]] inline float DrawnReach(float a_fade, float a_cutoff, float a_size) noexcept
	{
		if (a_cutoff <= 0.0f || a_fade <= 0.0f) {
			return 0.0f;
		}
		return static_cast<float>(
			std::sqrt((std::max)(static_cast<double>(kDrawnTimes) * kK * a_fade / a_cutoff - static_cast<double>(kReachOffset) * a_size * a_size, 0.0)));
	}

	// The factor a light's cutoff takes while its fade takes a_brightness, so its reach (a_fade over a_cutoff, size a_size) shrinks
	// by a_reach and no more; the offset does not shrink with the fade, so brightness / reach² alone over-shrinks a small light.
	// Worked out without kDrawnTimes, so what is drawn shrinks less than a_reach says: with it every light below full strength is
	// drawn smaller than in the released versions, a look to be judged before it goes in.
	[[nodiscard]] inline float ReachCutoffFactor(float a_brightness, float a_reach, float a_fade, float a_cutoff, float a_size) noexcept
	{
		const float q2 = a_reach * a_reach;
		const float whole = a_cutoff > 0.0f ? kK * a_fade / a_cutoff : 0.0f;
		const float offset = kReachOffset * a_size * a_size;
		const float share = std::isfinite(whole + offset) && whole > 0.0f ? std::clamp(offset / whole, 0.0f, 1.0f) : 0.0f;
		return a_brightness / (std::max)(q2 + (1.0f - q2) * share, 1.0e-4f);
	}
	struct Plain
	{
		float fade{ 0.0f }, radius{ 0.0f };
	};
	// the plain light of a reach already worked out (a light that states its reach, not its cutoff)
	[[nodiscard]] inline Plain PlainAt(float a_fade, float a_radius, float a_reach) noexcept
	{
		constexpr float kPlainReach = 178.0f / 133.0f, kPlainFade = 1.14f;
		return { a_fade * kPlainFade, (std::max)(a_radius, a_reach * kPlainReach) };
	}
	[[nodiscard]] inline Plain PlainOf(float a_fade, float a_radius, float a_cutoff, float a_size = kLightSize) noexcept
	{
		return PlainAt(a_fade, a_radius, IslReach(a_fade, a_cutoff, a_size));
	}

	// the size an inverse-square light record carries in its field of view, as Light Placer reads it (its GetSize): 50 or
	// more is a real field of view, not a size, so the house size
	[[nodiscard]] inline float LightPlacerSize(float a_fov) noexcept
	{
		return a_fov >= 50.0f ? kLightSize : std::clamp(a_fov, 0.01f, 50.0f);
	}

	// the fade a raised light takes so it is never dimmer at its source than the light it was raised from (a bolt's raised light
	// is never dimmer than its own original). An inverse-square light's peak is
	// fade x K / size², so the original's fade is first carried to the raised light's size; a_ownSize 0 (a light not drawn
	// inverse square) compares the two fades as they are
	[[nodiscard]] inline float NeverDimmer(float a_raisedFade, float a_raisedSize, float a_ownFade, float a_ownSize) noexcept
	{
		if (!std::isfinite(a_ownFade) || a_ownFade <= 0.0f) {
			return a_raisedFade;
		}
		// in double: the size ratio first, so a fade float can hold never overflows on the way (1e37 at equal sizes stays 1e37)
		double own = a_ownFade;
		if (a_ownSize > 0.0f && a_raisedSize > 0.0f) {
			const double ratio = static_cast<double>(a_raisedSize) / static_cast<double>(a_ownSize);
			own = static_cast<double>(a_ownFade) * ratio * ratio;
		}
		constexpr double kTop = static_cast<double>((std::numeric_limits<float>::max)());
		return (std::max)(a_raisedFade, static_cast<float>((std::min)(own, kTop)));
	}

	// linear light -> the screen's color, per channel (0..1)
	[[nodiscard]] inline float ToScreen(float a_x) noexcept
	{
		const float x = std::clamp(a_x, 0.0f, 1.0f);
		return x <= 0.0031308f ? 12.92f * x : 1.055f * std::pow(x, 1.0f / 2.4f) - 0.055f;
	}
	// the screen's color -> linear light, per channel (0..1): ToScreen's way back
	[[nodiscard]] inline float ToLinear(float a_x) noexcept
	{
		const float x = std::clamp(a_x, 0.0f, 1.0f);
		return x <= 0.04045f ? x / 12.92f : std::pow((x + 0.055f) / 1.055f, 2.4f);
	}
	// the same for one 0..255 channel
	[[nodiscard]] inline std::uint8_t ScreenChannel(std::uint8_t a_linear) noexcept
	{
		const float v = ToScreen(static_cast<float>(a_linear) / 255.0f);
		return static_cast<std::uint8_t>(std::clamp(std::lround(v * 255.0f), 0L, 255L));
	}
	// ToLinear for one 0..255 channel
	[[nodiscard]] inline std::uint8_t LinearChannel(std::uint8_t a_screen) noexcept
	{
		const float v = ToLinear(static_cast<float>(a_screen) / 255.0f);
		return static_cast<std::uint8_t>(std::clamp(std::lround(v * 255.0f), 0L, 255L));
	}

	// A fade controller's value at a_time (inside its loop): Truman's KeyframeSequence::Interpolate (RE::Light,
	// controller.h, GPL-3.0; his permission for RELight's code, credited) - step (0), linear (1) or cubic Hermite (2; the
	// configs give no tangents, so they are 0). a_keys: (time, value), sorted by time; empty gives 0.
	[[nodiscard]] inline float KeyAt(const std::vector<std::pair<float, float>>& a_keys, int a_interpolation, float a_time) noexcept
	{
		if (a_keys.empty()) {
			return 0.0f;
		}
		const auto next = std::ranges::upper_bound(a_keys, a_time, {}, &std::pair<float, float>::first);
		if (next == a_keys.begin()) {
			return a_keys.front().second;
		}
		if (next == a_keys.end()) {
			return a_keys.back().second;
		}
		const auto& [t0, v0] = *std::prev(next);
		const auto& [t1, v1] = *next;
		const float dt = t1 - t0;
		if (dt <= 0.0f || a_interpolation == 0) {
			return v0;
		}
		const float u = (a_time - t0) / dt;
		if (a_interpolation == 1) {
			return (1.0f - u) * v0 + u * v1;
		}
		const float u2 = u * u, u3 = u2 * u;
		return (2.0f * u3 - 3.0f * u2 + 1.0f) * v0 + (-2.0f * u3 + 3.0f * u2) * v1;
	}

	// The five flesh spells, by their effect shader in Skyrim.esm, and the dim light color each takes when FleshFX's look wins
	// on it (LightKit.h FleshFx finds that in the load order). FleshFX turns the shader's glowing rim black and dresses the
	// skin in its own textures, laid OVER the skin, so a light in the vanilla rim's hue colors a glow that is not there. These
	// are the textures' own hues as the shader shows them, at the flesh rows' subtle top channel of 184 (the color rework's
	// findings, the flesh section): the dim light in the skin's own color.
	struct FleshLook
	{
		std::uint32_t               skyrimFormID{ 0 };  // the shader's form in Skyrim.esm
		std::string_view            editorID;           // as the configs claim it
		std::array<std::uint8_t, 3> rgb{};
	};
	inline constexpr std::array<FleshLook, 5> kFleshLooks{ {
		{ 0x094160, "MagicArmorOakFleshFXS", { 184, 156, 129 } },    // brown bark
		{ 0x094161, "MagicArmorStoneFleshFXS", { 170, 184, 178 } },  // grey stone
		{ 0x094163, "MagicArmorIronFleshFXS", { 179, 182, 184 } },   // grey metal
		{ 0x094162, "MagicArmorEbonyFleshFXS", { 92, 56, 184 } },    // dark violet
		{ 0x0E9AC8, "MagicArmorDragonFleshFXS", { 184, 119, 50 } },  // amber scales
	} };

	// a_hue at the strength of a_now (channels 0..1): scaled so its brightest channel is a_now's brightest. A light whose
	// strength moves (a Dynamic Lighting color key, the full-strength switch) keeps moving, in a_hue's color; given its own
	// result again it changes nothing, so it may be applied every frame over a value it wrote. A black a_hue stays black.
	[[nodiscard]] inline std::array<float, 3> AtStrengthOf(const std::array<float, 3>& a_hue, const std::array<float, 3>& a_now) noexcept
	{
		const float top = (std::max)({ a_hue[0], a_hue[1], a_hue[2] });
		const float want = (std::max)({ a_now[0], a_now[1], a_now[2], 0.0f });
		if (top <= 0.0f) {
			return a_hue;
		}
		// each channel's share of the top first: a hue near zero (1e-40) would overflow want / top
		return { a_hue[0] / top * want, a_hue[1] / top * want, a_hue[2] / top * want };
	}

	// an art's color off its effect shaders' emissive colors (0..1 each), for an automatic hand light (LightKit.h ArtColor): each
	// layer weighs by its chroma (top channel minus bottom one, on the 0..255 scale), so grey and white layers count for
	// nothing, and the mean is scaled so its top channel is 255. No colored layer = no color. The rule the 2026-10-19 research
	// measured (`Misc\Build work\auto light colors 2026-10-19\`): where it gives a color it points the way the author's own hand
	// light does on 75 of 80 effects.
	// a color whose top channel (0..255) is under this reads as black: an automatic light stays dark for it ("black stays dark")
	inline constexpr int kDarkTop = 16;

	[[nodiscard]] inline std::optional<std::array<std::uint8_t, 3>> ChromaMean(const std::vector<std::array<float, 3>>& a_layers)
	{
		std::array<double, 3> sum{};
		double                weight = 0.0;
		for (const auto& layer : a_layers) {
			std::array<double, 3> c{};
			for (std::size_t i = 0; i < 3; ++i) {
				c[i] = std::isfinite(layer[i]) ? std::round(std::clamp(layer[i], 0.0f, 1.0f) * 255.0) : 0.0;
			}
			// a nearly black layer counts for nothing: scaled to a top channel of 255 it would turn bright (CodeRabbit, RELight #27)
			const double w = std::ranges::max(c) - std::ranges::min(c);
			if (w <= 0.0 || std::ranges::max(c) < kDarkTop) {
				continue;
			}
			for (std::size_t i = 0; i < 3; ++i) {
				sum[i] += c[i] * w;
			}
			weight += w;
		}
		if (weight <= 0.0) {
			return std::nullopt;
		}
		const double                top = std::ranges::max(sum) / weight;  // > 0: a layer with chroma has a channel above 0
		std::array<std::uint8_t, 3> out{};
		for (std::size_t i = 0; i < 3; ++i) {
			out[i] = static_cast<std::uint8_t>((std::min)(255.0, std::round(sum[i] / weight * 255.0 / top)));
		}
		return out;
	}

	// The color an automatic light takes for a resistance: the one most tuned spells of that resistance wear. The game's own spells
	// decide where there are any, or one mod's set of violet fire spells turns every other mod's fire violet. An art has a say only for
	// the resistance most of its spells have: some of the game's poisons wear the fire hand
	class GroupColors
	{
	public:
		void Add(std::string_view a_art, int a_group, bool a_game, std::uint32_t a_color)
		{
			auto& art = arts[std::string(a_art)];
			art.color = a_color;
			++art.all[a_group];
			if (a_game) {
				++art.game[a_group];
			}
			settled.clear();
		}

		[[nodiscard]] std::optional<std::uint32_t> Of(int a_group)
		{
			const auto [it, fresh] = settled.try_emplace(a_group);
			if (fresh) {
				it->second = Most(a_group, &Art::game);
				if (!it->second) {
					it->second = Most(a_group, &Art::all);
				}
			}
			return it->second;
		}

	private:
		using Counts = std::map<int, std::size_t>;
		struct Art
		{
			std::uint32_t color{ 0 };
			Counts        game;
			Counts        all;
		};

		[[nodiscard]] std::optional<std::uint32_t> Most(int a_group, Counts Art::* a_spells) const
		{
			std::map<std::uint32_t, std::size_t> votes;
			for (const auto& art : arts | std::views::values) {
				const auto& spells = art.*a_spells;
				const auto  mine = spells.find(a_group);
				if (mine != spells.end() && std::ranges::none_of(spells, [&](const auto& a_kv) { return a_kv.second > mine->second; })) {
					votes[art.color] += mine->second;
				}
			}
			if (votes.empty()) {
				return std::nullopt;
			}
			return std::ranges::max_element(votes, {}, [](const auto& a_kv) { return a_kv.second; })->first;
		}

		StringMap<Art>                              arts;
		std::map<int, std::optional<std::uint32_t>> settled;
	};

	// another mod's two-key fade on a light, from (a_t0, a_v0) to (a_t1, a_v1): the share of its larger key it holds a_ranFor
	// seconds into its run, 0..1 - fading out it starts at 1, fading back in it ends at 1, whatever fade the light was made with.
	// A fresh run not yet updated counts as its first key; both keys 0 hold it dark; a bad number reads 1
	[[nodiscard]] inline float DimmerShare(float a_t0, float a_v0, float a_t1, float a_v1, float a_ranFor, bool a_fresh) noexcept
	{
		const float top = (std::max)(a_v0, a_v1);
		// a bad key time reads 1 as well: a NaN span would leave k at 1 and clamp a fading-out light to 0
		if (!std::isfinite(a_v0) || !std::isfinite(a_v1) || !std::isfinite(a_t0) || !std::isfinite(a_t1)) {
			return 1.0f;
		}
		if (!(top > 0.0f)) {
			return 0.0f;
		}
		if (!a_fresh && !std::isfinite(a_ranFor)) {
			return 1.0f;
		}
		// in double: two finite key times far apart overflow their difference in float
		const double span = static_cast<double>(a_t1) - static_cast<double>(a_t0);
		float        k = 1.0f;
		if (a_fresh) {
			k = 0.0f;
		} else if (span > 0.0 && std::isfinite(a_ranFor)) {
			k = static_cast<float>(std::clamp((static_cast<double>(a_ranFor) - static_cast<double>(a_t0)) / span, 0.0, 1.0));
		}
		// in double, and the last key's own value at its end: a fade from 1 to 1e-8 rounds its difference to -1 in float
		const double dv = k >= 1.0f ? static_cast<double>(a_v1) :
		                              static_cast<double>(a_v0) + (static_cast<double>(a_v1) - static_cast<double>(a_v0)) * static_cast<double>(k);
		const float  v = static_cast<float>(dv);
		return std::isfinite(v) ? std::clamp(v / top, 0.0f, 1.0f) : 1.0f;
	}
}
