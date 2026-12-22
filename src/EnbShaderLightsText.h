// powerofthree's ENB Lights For Effect Shaders - the parts that need no game (master: Tools\Shared Plugin Code; shared code sync.py keeps the copies)
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see the LICENSE file and the notice at the top of main.cpp.
//
// ENB Lights For Effect Shaders (powerof3, GPL-3.0, credited; its source read: powerof3/ENBLightsForEffectShaders, Manager.cpp, Hooks.cpp)
// gives every particle-emitting effect shader a light at data load: the shader's addon models point at one of its debris records, each a
// small model under Effects\ENBLightForEffectShaders with a particle light in it (drawn by ENB's complex particle lights, or Light Limit
// Fix's). It is never a requirement of ours; our lights are the default where both light a shader (rule file 6 1.3), and a switch gives
// that shader back to it. EnbShaderLights.h does the game side; here its tests.

#pragma once

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <istream>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace EnbShaderLightsText
{
	// the text without the spaces at its two ends
	[[nodiscard]] inline std::string_view Trimmed(std::string_view a_text) noexcept
	{
		while (!a_text.empty() && std::isspace(static_cast<unsigned char>(a_text.front()))) {
			a_text.remove_prefix(1);
		}
		while (!a_text.empty() && std::isspace(static_cast<unsigned char>(a_text.back()))) {
			a_text.remove_suffix(1);
		}
		return a_text;
	}

	[[nodiscard]] inline bool SameName(std::string_view a_text, std::string_view a_lower) noexcept
	{
		return a_text.size() == a_lower.size() && std::equal(a_text.begin(), a_text.end(), a_lower.begin(), [](char a_c, char a_l) {
			return std::tolower(static_cast<unsigned char>(a_c)) == a_l;
		});
	}

	// its ini as it reads it (its Settings.cpp: CSimpleIni, then CLibUtil's ini::get_value hands the text to std::stoul): the key
	// "Valid Actors" in [Settings] only, names in any case with the spaces round them dropped, the last copy of the key winning; a
	// value keeps all of its text (CSimpleIni takes no note after it), and its leading number counts, whatever follows ("1 ; followers"
	// and "1oops" read 1, "0 1" reads 0). 0 the player (its default: a missing file, section or key), 1 and followers, 2 everyone; a
	// value with no leading number, or one past 32 bits, keeps the default (the plugin's own read throws there). A leading '-' wraps as
	// std::stoul wraps it ("-1" is 4294967295), and a value past an int's range reads as the largest int: the plugin's own test (its
	// Hooks.cpp is_valid) switches on 0 the player and 1 teammates and lights everyone for any other value. So a use compares with
	// ">= 1" (followers lit) or ">= 2" (everyone lit), never "== 2": then INT_MAX, 3 or a wrapped value answer as the plugin does
	[[nodiscard]] inline int ValidActors(std::istream& a_ini)
	{
		std::optional<std::string> value;
		bool                       first = true;
		bool                       settings = false;
		// a line ends at a CR, an LF or both, as CSimpleIni reads it
		const auto next = [&a_ini](std::string& a_line) {
			a_line.clear();
			for (char c = 0; a_ini.get(c); a_line += c) {
				if (c == '\r' || c == '\n') {
					return true;
				}
			}
			return !a_line.empty();
		};
		for (std::string line; next(line);) {
			// a UTF-8 mark at the file's start is no part of its first line
			if (std::exchange(first, false) && line.starts_with("\xEF\xBB\xBF")) {
				line.erase(0, 3);
			}
			const auto text = Trimmed(line);
			if (text.empty() || text.front() == ';' || text.front() == '#') {
				continue;
			}
			if (text.front() == '[') {
				const auto close = text.find(']');
				settings = close != std::string_view::npos && SameName(Trimmed(text.substr(1, close - 1)), "settings");
				continue;
			}
			const auto equals = text.find('=');
			if (settings && equals != std::string_view::npos && SameName(Trimmed(text.substr(0, equals)), "valid actors")) {
				value = std::string(Trimmed(text.substr(equals + 1)));
			}
		}
		// a read that broke off (not the file's end) may have missed a later copy of the key: the default, never a value read so far
		if (a_ini.bad()) {
			return 0;
		}
		if (!value) {
			return 0;
		}
		std::string_view digits = *value;
		const bool       negative = digits.starts_with('-');
		if (negative || digits.starts_with('+')) {
			digits.remove_prefix(1);
		}
		std::uint32_t v = 0;
		const auto [end, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), v);
		if (ec != std::errc{} || end == digits.data()) {
			return 0;
		}
		v = negative ? 0u - v : v;
		return v > static_cast<std::uint32_t>((std::numeric_limits<int>::max)()) ? (std::numeric_limits<int>::max)() : static_cast<int>(v);
	}

	// its own test for a shader it lights: the particle shader on, with persistent particles
	[[nodiscard]] inline bool TakesShader(bool a_particlesOff, float a_persistentParticles) noexcept
	{
		return !a_particlesOff && a_persistentParticles > 0.0f;
	}

	// one of its light models, as an addon's file name names it (any case, either slash): its folder at the model root, where its own
	// model map puts every one (its Manager.h, "effects\enblightforeffectshaders\<light>.nif"), with or without the meshes folder before it
	[[nodiscard]] inline bool IsItsModel(std::string_view a_path)
	{
		std::string p;
		for (const char c : a_path) {
			p += c == '/' ? '\\' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		}
		std::string_view rest = p;
		while (rest.starts_with('\\')) {
			rest.remove_prefix(1);
		}
		if (rest.starts_with("meshes\\")) {
			rest.remove_prefix(7);
		}
		return rest.starts_with("effects\\enblightforeffectshaders\\");
	}
}
