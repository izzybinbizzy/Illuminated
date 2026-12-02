// EffectElements - the element the game's own records give each model a magic effect shows (master: Tools\Shared Plugin Code)
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see the LICENSE file and the notice at the top of main.cpp.
//
// The cause, not a patch over it: a spell's element was guessed from its model's name, and a not-word
// list ("apprentice", "novice") hid the guesses that went wrong while the guessing stayed. The game says it itself: a destruction
// effect carries the keyword MagicDamageFire, MagicDamageFrost or MagicDamageShock, and its resist value is FireResist, FrostResist or
// ElectricResist. At data load every magic effect that says one gives it to each model it shows - its casting, hit and enchant art,
// its projectile, the projectile's explosion, the explosion's placed hazard, its own explosion, the hazard a Spawn Hazard effect makes
// and the hazards its impact data places; a model two effects give different
// elements gets none (its name decides, GroundElement::OfRecorded). Read once on the main thread, read-only after.

#pragma once

#include "GroundElement.h"

#include <string>
#include <string_view>
#include <unordered_map>

namespace EffectElements
{
	namespace Detail
	{
		using GroundElement::Element;

		struct Entry
		{
			Element element{ Element::kOther };
		};

		[[nodiscard]] inline std::unordered_map<std::string, Entry>& Map()
		{
			static std::unordered_map<std::string, Entry> map;
			return map;
		}

		inline void Note(const char* a_model, Element a_element)
		{
			if (!a_model || !*a_model) {
				return;
			}
			auto [it, added] = Map().try_emplace(GroundElement::ModelKey(a_model));
			it->second.element = GroundElement::Merge(it->second.element, a_element, added);
		}

		// the effect's own word: a keyword first, its resist value when it carries none
		[[nodiscard]] inline Element ElementOf(const RE::EffectSetting& a_effect)
		{
			static const auto* const fire = RE::TESForm::LookupByEditorID<RE::BGSKeyword>("MagicDamageFire");
			static const auto* const frost = RE::TESForm::LookupByEditorID<RE::BGSKeyword>("MagicDamageFrost");
			static const auto* const shock = RE::TESForm::LookupByEditorID<RE::BGSKeyword>("MagicDamageShock");
			const bool               isFire = fire && a_effect.HasKeyword(fire), isFrost = frost && a_effect.HasKeyword(frost), isShock = shock && a_effect.HasKeyword(shock);
			if (static_cast<int>(isFire) + static_cast<int>(isFrost) + static_cast<int>(isShock) == 1) {
				return isFire ? Element::kFire : isFrost ? Element::kFrost :
				                                           Element::kShock;
			}
			if (isFire || isFrost || isShock) {
				return Element::kOther;  // two elements on one effect: no single word
			}
			switch (a_effect.data.resistVariable) {
			case RE::ActorValue::kResistFire:
				return Element::kFire;
			case RE::ActorValue::kResistFrost:
				return Element::kFrost;
			case RE::ActorValue::kResistShock:
				return Element::kShock;
			default:
				return Element::kOther;
			}
		}

		inline void NoteExplosion(const RE::BGSExplosion* a_explosion, Element a_element)
		{
			if (!a_explosion) {
				return;
			}
			Note(a_explosion->GetModel(), a_element);
			// the explosion's placed object (a wall's or a storm's hazard): typed as a reference in CommonLib, a base form in the record
			const auto* placed = reinterpret_cast<const RE::TESForm*>(a_explosion->data.impactPlacedObject);
			if (const auto* hazard = placed ? placed->As<RE::BGSHazard>() : nullptr) {
				Note(hazard->GetModel(), a_element);
			}
		}
	}

	// data load, main thread, once: every magic effect's word on each model it shows. Returns how many models have one element
	inline std::size_t Build()
	{
		using Detail::Element;
		Detail::Map().clear();
		auto* dh = RE::TESDataHandler::GetSingleton();
		if (!dh) {
			return 0;
		}
		for (const auto* effect : dh->GetFormArray<RE::EffectSetting>()) {
			const auto element = effect ? Detail::ElementOf(*effect) : Element::kOther;
			if (element == Element::kOther) {
				continue;
			}
			const auto& d = effect->data;
			for (const auto* art : { d.castingArt, d.hitEffectArt, d.enchantEffectArt }) {
				if (art) {
					Detail::Note(art->GetModel(), element);
				}
			}
			if (const auto* projectile = d.projectileBase) {
				Detail::Note(projectile->GetModel(), element);
				Detail::NoteExplosion(projectile->data.explosionType, element);
			}
			Detail::NoteExplosion(d.explosion, element);
			// a hazard the effect spawns itself (a Spawn Hazard effect's own form), and one its impact data places on each surface
			if (effect->HasArchetype(RE::EffectSetting::Archetype::kSpawnHazard)) {
				if (const auto* hazard = d.associatedForm ? d.associatedForm->As<RE::BGSHazard>() : nullptr) {
					Detail::Note(hazard->GetModel(), element);
				}
			}
			if (const auto* set = d.impactDataSet) {
				for (const auto& entry : set->impactMap) {
					if (const auto* hazard = entry.second ? entry.second->hazard : nullptr) {
						Detail::Note(hazard->GetModel(), element);
					}
				}
			}
		}
		std::size_t one = 0;
		for (const auto& [model, entry] : Detail::Map()) {
			one += entry.element != Element::kOther;
		}
		return one;
	}

	// the records' element for a model path (any case or slashes), kOther when no record names one or two disagree
	[[nodiscard]] inline GroundElement::Element Of(std::string_view a_model)
	{
		const auto& map = Detail::Map();
		const auto  it = map.find(GroundElement::ModelKey(a_model));
		return it == map.end() ? GroundElement::Element::kOther : it->second.element;
	}
}
