// GroundElement - which element a spell left on the ground is, and its strength and reach from the Advanced Settings file
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see the LICENSE file and the notice at the top of main.cpp.
//
// Game-free (tests\test_fade.cpp), one file in Illuminated and RELight - Spell Lighting NG (master in Tools\Shared Plugin Code\).
// A ground spell's element is read off its model's (or record's) name: fire first, then frost, then shock, else other - so Fire
// Storm stays fire and Ice Storm frost. lagen.py reads the same word lists from this file for Illuminated's light copies; RELight
// asks it for each hazard's model. The values are the Advanced Settings file's [Ground Effects] section, on top of the menu's
// Ground effects strength and the Reach slider; a plugin that registers none keeps 1 everywhere.

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace GroundElement
{
	enum class Element : std::uint8_t
	{
		kOther,
		kFire,
		kFrost,
		kShock
	};
	inline constexpr std::size_t kElements = 4;

	inline constexpr std::array<std::string_view, 10> kFireWords{ "fire", "flame", "burn", "inferno", "ember", "magma", "lava", "blaze", "pyro", "immolat" };
	inline constexpr std::array<std::string_view, 8>  kFrostWords{ "frost", "ice", "cold", "snow", "blizzard", "freez", "chill", "glaci" };
	inline constexpr std::array<std::string_view, 8>  kShockWords{ "shock", "lightning", "spark", "storm", "thunder", "electr", "volt", "static" };
	// spell packs file their art in rank folders: "apprentice" and "novice" hold "ice" by chance
	inline constexpr std::array<std::string_view, 2> kFrostNot{ "apprentice", "novice" };

	// whether a lowered name holds one of a_words outside every a_not word: a not-word is blanked out first, never a veto on the
	// whole name, so "hailstonenovice" is no frost while "destructionfrost...novice" still is. No allocation (names past 260 keep
	// their end, where the words sit)
	[[nodiscard]] inline bool HoldsOutside(std::string_view a_low, std::span<const std::string_view> a_words, std::span<const std::string_view> a_not) noexcept
	{
		std::array<char, 260> masked{};
		const auto            keep = (std::min)(a_low.size(), masked.size());
		std::copy_n(a_low.end() - static_cast<std::ptrdiff_t>(keep), keep, masked.begin());
		const std::string_view view(masked.data(), keep);
		for (const auto w : a_not) {
			for (auto at = w.empty() ? std::string_view::npos : view.find(w); at != std::string_view::npos; at = view.find(w, at + w.size())) {
				std::fill_n(masked.begin() + static_cast<std::ptrdiff_t>(at), w.size(), '\x01');
			}
		}
		for (const auto w : a_words) {
			if (view.find(w) != std::string_view::npos) {
				return true;
			}
		}
		return false;
	}

	// the element a name says (a model path or an editor ID), case ignored: fire, then frost, then shock, else other
	[[nodiscard]] inline Element Of(std::string_view a_name)
	{
		std::string low(a_name);
		for (auto& c : low) {
			c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
		}
		if (HoldsOutside(low, kFireWords, {})) {
			return Element::kFire;
		}
		if (HoldsOutside(low, kFrostWords, kFrostNot)) {
			return Element::kFrost;
		}
		return HoldsOutside(low, kShockWords, {}) ? Element::kShock : Element::kOther;
	}

	// THE GAME'S OWN WORD FIRST (the audit's S17, his rule 1b): a model's element as the game's records give it - each magic effect's
	// MagicDamageFire / Frost / Shock keyword, else its resist value, carried to every model it shows (EffectElements.h, at data load;
	// lagen reads the same off typescan's [MGEF-ELEMENT] rows). The name is only a guess for a model no record names.
	// a_recorded: what the records say, kOther when none does or two say different ones

	// two records' word on one model: the same element, or kOther when they differ (a guess then falls to the name)
	[[nodiscard]] constexpr Element Merge(Element a_have, Element a_more, bool a_first) noexcept
	{
		return a_first ? a_more : (a_have == a_more ? a_have : Element::kOther);
	}

	// a model's element: the records' when they name one, else its name's
	[[nodiscard]] inline Element OfRecorded(std::string_view a_name, Element a_recorded)
	{
		return a_recorded != Element::kOther ? a_recorded : Of(a_name);
	}

	// a model path as the records and the configs both key it: lower case, backslashes, no leading backslash, "data\" or "meshes\"
	[[nodiscard]] inline std::string ModelKey(std::string_view a_path)
	{
		std::string key(a_path);
		for (auto& c : key) {
			c = c == '/' ? '\\' : (c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c);
		}
		const auto cut = [&key](std::string_view a_prefix) {
			if (std::string_view(key).starts_with(a_prefix)) {
				key.erase(0, a_prefix.size());
			}
		};
		while (std::string_view(key).starts_with("\\")) {
			key.erase(0, 1);
		}
		cut("data\\");
		cut("meshes\\");
		return key;
	}

	// a light copy's kind= text (lagen.row_kind): "ground-fire", "ground-frost", "ground-shock"; anything else is other
	[[nodiscard]] inline Element OfKind(std::string_view a_kind)
	{
		if (a_kind == "ground-fire") {
			return Element::kFire;
		}
		if (a_kind == "ground-frost") {
			return Element::kFrost;
		}
		return a_kind == "ground-shock" ? Element::kShock : Element::kOther;
	}

	// [Ground Effects] in the Advanced Settings file: one reach for every ground spell, then a strength and a reach per element
	struct Tune
	{
		std::atomic<float>                        reach{ 1.0f };
		std::array<std::atomic<float>, kElements> strength{ 1.0f, 1.0f, 1.0f, 1.0f };
		std::array<std::atomic<float>, kElements> elementReach{ 1.0f, 1.0f, 1.0f, 1.0f };
	};
	inline Tune gTune;

	[[nodiscard]] inline float StrengthOf(Element a_e) { return gTune.strength[static_cast<std::size_t>(a_e)].load(std::memory_order_relaxed); }

	[[nodiscard]] inline float ReachOf(Element a_e)
	{
		return gTune.reach.load(std::memory_order_relaxed) * gTune.elementReach[static_cast<std::size_t>(a_e)].load(std::memory_order_relaxed);
	}
}
