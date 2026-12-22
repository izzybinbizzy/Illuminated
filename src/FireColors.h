// The colors our flame and bound weapon lights are drawn in - shared by izzydoingit's lighting plugins (master: Tools\Shared Plugin Code).
// Copyright (C) 2026 izzydoingit. GPL-3.0-or-later.
//
// Such a light carries the color that draws its flame or blade where lighting is linear (Community Shaders' Linear Lighting: the color is
// used as it is). Vanilla and ENB draw a color as a screen shows it, so there each of these is turned back to its art's screen
// color. The list is made from the lighting data's own table (`lagen.py latables` checks it). Game-free.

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
		{ 1, 13, 255 },
		{ 2, 37, 255 },
		{ 2, 48, 255 },
		{ 2, 62, 255 },
		{ 3, 30, 255 },
		{ 3, 91, 255 },
		{ 3, 135, 64 },
		{ 3, 255, 12 },
		{ 4, 255, 3 },
		{ 5, 68, 255 },
		{ 5, 202, 235 },
		{ 7, 0, 196 },
		{ 9, 2, 140 },
		{ 9, 255, 24 },
		{ 13, 66, 255 },
		{ 15, 79, 255 },
		{ 16, 78, 255 },
		{ 20, 24, 255 },
		{ 23, 10, 255 },
		{ 26, 78, 255 },
		{ 27, 255, 138 },
		{ 28, 13, 255 },
		{ 29, 14, 255 },
		{ 29, 96, 255 },
		{ 30, 19, 255 },
		{ 34, 100, 255 },
		{ 35, 99, 255 },
		{ 35, 255, 133 },
		{ 40, 183, 255 },
		{ 41, 55, 255 },
		{ 41, 206, 255 },
		{ 45, 85, 255 },
		{ 51, 159, 255 },
		{ 51, 255, 6 },
		{ 59, 63, 255 },
		{ 71, 139, 255 },
		{ 78, 48, 194 },
		{ 78, 138, 255 },
		{ 78, 255, 166 },
		{ 87, 159, 255 },
		{ 90, 52, 255 },
		{ 94, 14, 220 },
		{ 95, 182, 222 },
		{ 116, 20, 255 },
		{ 116, 255, 19 },
		{ 128, 170, 255 },
		{ 144, 255, 66 },
		{ 146, 194, 255 },
		{ 146, 206, 255 },
		{ 147, 255, 206 },
		{ 154, 255, 11 },
		{ 161, 255, 124 },
		{ 175, 255, 9 },
		{ 184, 218, 255 },
		{ 185, 73, 42 },
		{ 186, 251, 30 },
		{ 190, 255, 84 },
		{ 204, 255, 190 },
		{ 210, 255, 212 },
		{ 225, 89, 51 },
		{ 228, 90, 52 },
		{ 232, 187, 89 },
		{ 242, 1, 59 },
		{ 246, 83, 30 },
		{ 255, 0, 2 },
		{ 255, 3, 3 },
		{ 255, 6, 8 },
		{ 255, 8, 1 },
		{ 255, 8, 8 },
		{ 255, 9, 11 },
		{ 255, 11, 1 },
		{ 255, 13, 0 },
		{ 255, 14, 1 },
		{ 255, 17, 3 },
		{ 255, 17, 13 },
		{ 255, 18, 2 },
		{ 255, 22, 3 },
		{ 255, 22, 6 },
		{ 255, 25, 4 },
		{ 255, 28, 1 },
		{ 255, 30, 24 },
		{ 255, 32, 10 },
		{ 255, 37, 5 },
		{ 255, 37, 9 },
		{ 255, 41, 0 },
		{ 255, 48, 5 },
		{ 255, 48, 15 },
		{ 255, 50, 14 },
		{ 255, 50, 15 },
		{ 255, 51, 16 },
		{ 255, 52, 16 },
		{ 255, 54, 17 },
		{ 255, 55, 0 },
		{ 255, 55, 16 },
		{ 255, 57, 19 },
		{ 255, 57, 43 },
		{ 255, 62, 22 },
		{ 255, 63, 12 },
		{ 255, 66, 25 },
		{ 255, 67, 1 },
		{ 255, 69, 25 },
		{ 255, 70, 30 },
		{ 255, 78, 22 },
		{ 255, 81, 8 },
		{ 255, 82, 34 },
		{ 255, 84, 20 },
		{ 255, 85, 38 },
		{ 255, 86, 53 },
		{ 255, 87, 3 },
		{ 255, 90, 20 },
		{ 255, 95, 8 },
		{ 255, 97, 32 },
		{ 255, 99, 13 },
		{ 255, 99, 32 },
		{ 255, 101, 29 },
		{ 255, 101, 58 },
		{ 255, 103, 22 },
		{ 255, 108, 13 },
		{ 255, 112, 40 },
		{ 255, 115, 54 },
		{ 255, 119, 71 },
		{ 255, 131, 84 },
		{ 255, 149, 147 },
		{ 255, 159, 91 },
		{ 255, 159, 111 },
		{ 255, 163, 41 },
		{ 255, 163, 93 },
		{ 255, 164, 101 },
		{ 255, 170, 149 },
		{ 255, 175, 99 },
		{ 255, 186, 152 },
		{ 255, 190, 108 },
		{ 255, 198, 77 },
		{ 255, 198, 115 },
		{ 255, 202, 66 },
		{ 255, 204, 72 },
		{ 255, 210, 179 },
		{ 255, 220, 3 },
		{ 255, 220, 190 },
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
