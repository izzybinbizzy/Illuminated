// The colors our flame and bound weapon lights are drawn in - shared by izzydoingit's lighting plugins (master: Tools\Shared Plugin Code).
// Copyright (C) 2026 izzydoingit. GPL-3.0-or-later.
//
// Such a light carries the color that draws its flame or blade where lighting is linear (Community Shaders' Linear Lighting: the color is
// used as it is). Vanilla and ENB draw a color as a screen shows it, so there each of these is turned back to its art's screen
// color: the fire looks, the bound blade and the game's own fire lights (gen.py fire_light_colors, checked by `lagen.py latables`). Game-free.

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <compare>
#include <cstdint>

namespace FireColors
{
	struct Rgb
	{
		std::uint8_t r{ 0 }, g{ 0 }, b{ 0 };
		auto         operator<=>(const Rgb&) const = default;
	};

	// sorted
	inline constexpr Rgb kDrawn[] = {
		{ 20, 24, 255 },
		{ 185, 73, 42 },
		{ 225, 89, 51 },
		{ 228, 90, 52 },
		{ 246, 83, 30 },
		{ 255, 95, 8 },
		{ 255, 101, 58 },
		{ 255, 119, 71 },
	};
	static_assert(std::ranges::is_sorted(kDrawn));

	// the color as Vanilla and ENB draw it: its art's own screen color, any other color as it is
	[[nodiscard]] inline Rgb OnScreen(Rgb a_color) noexcept
	{
		if (!std::ranges::binary_search(kDrawn, a_color)) {
			return a_color;
		}
		const float top = static_cast<float>((std::max)({ a_color.r, a_color.g, a_color.b }));
		const auto  encode = [top](std::uint8_t a_c) {
			const float v = static_cast<float>(a_c) / top;
			return static_cast<std::uint8_t>(std::lround(top * (v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f)));
		};
		return { encode(a_color.r), encode(a_color.g), encode(a_color.b) };
	}
}
