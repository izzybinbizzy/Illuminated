// Shared by Illuminated and RELight - Spell Lighting NG (the master: Tools\Shared Plugin Code\CreatureSpells.h)
// GPL-3.0-or-later; see each plugin's LICENSE.txt.
//
// All creature lighting is Creatures' (Illuminated - Creature Lighting NG): a spell only creatures cast - the Spriggan Matron's
// swarm, the Ice Wraith's bite - gets no automatic hand light from us. An effect counts as a creature's when every magic item
// that carries it is a spell held only by creatures (a race or an NPC with the Creature, Animal or Dwarven keyword, in its spell list or
// cast by one of its attacks): no person carries
// it, no book teaches it, no shout, scroll, staff, enchantment or potion holds it. A spell nothing carries (a quest's, a
// script's, a perk's) stays the player's. Read once at data load from the records: no hook and no pass.

#pragma once

#include "LightKit.h"

#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace CreatureSpells
{
	// Skyrim.esm's ActorTypeCreature, ActorTypeAnimal and ActorTypeDwarven (the automatons carry only the last)
	inline constexpr RE::FormID kCreatureKeyword = 0x13795;
	inline constexpr RE::FormID kAnimalKeyword = 0x13798;
	inline constexpr RE::FormID kDwarvenKeyword = 0x1397A;

	// a form with one of the three keywords above: its lights are Creatures'
	[[nodiscard]] inline bool CreatureKeyworded(const RE::BGSKeywordForm* a_form)
	{
		return a_form && (a_form->HasKeywordID(kCreatureKeyword) || a_form->HasKeywordID(kAnimalKeyword) || a_form->HasKeywordID(kDwarvenKeyword));
	}

	// a creature by its race's or its own keyword, the same test as the spells below: its lights are Creatures'
	[[nodiscard]] inline bool IsCreature(RE::Actor* a_actor)
	{
		return a_actor && !a_actor->IsPlayerRef() && (CreatureKeyworded(a_actor->GetRace()) || CreatureKeyworded(a_actor->GetActorBase()));
	}

	[[nodiscard]] inline std::unordered_set<const RE::EffectSetting*> CreatureOnlyEffects()
	{
		const auto                               isCreature = [](const RE::BGSKeywordForm* a_form) { return CreatureKeyworded(a_form); };
		std::unordered_set<const RE::SpellItem*> byCreature;
		std::unordered_set<const RE::SpellItem*> byPerson;
		const auto                               note = [&](const RE::TESSpellList::SpellData* a_list, bool a_creature) {
			if (!a_list) {
				return;
			}
			auto& into = a_creature ? byCreature : byPerson;
			for (std::uint32_t i = 0; a_list->spells && i < a_list->numSpells; ++i) {
				into.insert(a_list->spells[i]);
			}
			// a leveled list may hold further leveled lists: every spell at any depth counts, each list read once
			std::vector<const RE::TESLevSpell*>        open;
			std::unordered_set<const RE::TESLevSpell*> seen;
			for (std::uint32_t i = 0; a_list->levSpells && i < a_list->numlevSpells; ++i) {
				open.push_back(a_list->levSpells[i]);
			}
			while (!open.empty()) {
				const auto* lev = open.back();
				open.pop_back();
				if (!lev || !seen.insert(lev).second) {
					continue;
				}
				for (std::uint8_t k = 0; k < lev->numEntries; ++k) {
					auto* form = lev->entries[k].form;
					if (auto* spell = form ? form->As<RE::SpellItem>() : nullptr) {
						into.insert(spell);
					} else if (auto* inner = form ? form->As<RE::TESLevSpell>() : nullptr) {
						open.push_back(inner);
					}
				}
			}
		};
		// an attack can cast a spell of its own (ATKD): the Ice Wraith's bite lives in its race's attack data, not in its spell list
		const auto noteAttacks = [&](const RE::BGSAttackDataForm* a_form, bool a_creature) {
			const auto* map = a_form ? a_form->attackDataMap.get() : nullptr;
			if (!map) {
				return;
			}
			auto& into = a_creature ? byCreature : byPerson;
			for (const auto& entry : map->attackDataMap) {
				if (const auto& attack = entry.second; attack && attack->data.attackSpell) {
					into.insert(attack->data.attackSpell);
				}
			}
		};
		for (const auto* race : LightKit::FormsOf<RE::TESRace>()) {
			if (race) {
				note(race->actorEffects, isCreature(race));
				noteAttacks(race, isCreature(race));
			}
		}
		for (auto* npc : LightKit::FormsOf<RE::TESNPC>()) {
			if (npc) {
				const bool creatureNpc = isCreature(npc) || isCreature(npc->GetRace());
				note(npc->actorEffects, creatureNpc);
				noteAttacks(npc, creatureNpc);
			}
		}
		// a spell a perk gives (an ability entry) is a person's: perks are the player's
		for (const auto* perk : LightKit::FormsOf<RE::BGSPerk>()) {
			if (!perk) {
				continue;
			}
			for (const auto* entry : perk->perkEntries) {
				if (entry && entry->GetType() == RE::PERK_ENTRY_TYPE::kAbility) {
					byPerson.insert(static_cast<const RE::BGSAbilityPerkEntry*>(entry)->ability);
				}
			}
		}
		for (auto* book : LightKit::FormsOf<RE::TESObjectBOOK>()) {
			if (book && book->TeachesSpell()) {
				byPerson.insert(book->GetSpell());
			}
		}
		for (const auto* shout : LightKit::FormsOf<RE::TESShout>()) {
			if (!shout) {
				continue;
			}
			for (const auto& v : shout->variations) {
				byPerson.insert(v.spell);
			}
		}
		// true while every item seen carrying the effect is a creature's spell
		std::unordered_map<const RE::EffectSetting*, bool> theirs;
		const auto                                         weigh = [&](const RE::MagicItem* a_item, bool a_creature) {
			for (const auto* e : a_item->effects) {
				if (e && e->baseEffect) {
					auto [it, fresh] = theirs.try_emplace(e->baseEffect, a_creature);
					if (!fresh) {
						it->second = it->second && a_creature;
					}
				}
			}
		};
		for (const auto* spell : LightKit::FormsOf<RE::SpellItem>()) {
			if (spell) {
				weigh(spell, byCreature.contains(spell) && !byPerson.contains(spell));
			}
		}
		const auto weighAll = [&](const auto& a_forms) {
			for (const auto* item : a_forms) {
				if (item) {
					weigh(item, false);
				}
			}
		};
		weighAll(LightKit::FormsOf<RE::ScrollItem>());
		weighAll(LightKit::FormsOf<RE::EnchantmentItem>());
		weighAll(LightKit::FormsOf<RE::AlchemyItem>());
		weighAll(LightKit::FormsOf<RE::IngredientItem>());
		std::unordered_set<const RE::EffectSetting*> out;
		for (const auto& [effect, creatureOnly] : theirs) {
			if (creatureOnly) {
				out.insert(effect);
			}
		}
		return out;
	}

	// a projectile is Creatures' when every magic effect that fires it is a creature's (the set above): the Spriggan Matron's swarm
	// sprays; one a person's effect also fires stays ours
	[[nodiscard]] inline std::unordered_set<const RE::BGSProjectile*> CreatureOnlyProjectiles(
		const std::unordered_set<const RE::EffectSetting*>& a_creatureEffects)
	{
		std::unordered_map<const RE::BGSProjectile*, bool> theirs;
		for (const auto* effect : LightKit::FormsOf<RE::EffectSetting>()) {
			const auto* projectile = effect ? effect->data.projectileBase : nullptr;
			if (!projectile) {
				continue;
			}
			const bool creature = a_creatureEffects.contains(effect);
			auto [it, fresh] = theirs.try_emplace(projectile, creature);
			if (!fresh) {
				it->second = it->second && creature;
			}
		}
		std::unordered_set<const RE::BGSProjectile*> out;
		for (const auto& [projectile, creatureOnly] : theirs) {
			if (creatureOnly) {
				out.insert(projectile);
			}
		}
		return out;
	}

	// the explosions and hazards only creatures' spells reach: an explosion every effect and projectile naming it is a creature's (an
	// effect's own explosion, a projectile's explosion type), a hazard every effect that spawns it is. Any other user keeps it ours
	[[nodiscard]] inline std::unordered_set<const RE::TESForm*> CreatureOnlyBursts(const std::unordered_set<const RE::EffectSetting*>& a_effects,
		const std::unordered_set<const RE::BGSProjectile*>&                                                                            a_projectiles)
	{
		std::unordered_map<const RE::TESForm*, bool> theirs;
		const auto                                   note = [&theirs](const RE::TESForm* a_form, bool a_creature) {
			if (a_form) {
				auto [it, fresh] = theirs.try_emplace(a_form, a_creature);
				if (!fresh) {
					it->second = it->second && a_creature;
				}
			}
		};
		for (const auto* effect : LightKit::FormsOf<RE::EffectSetting>()) {
			if (!effect) {
				continue;
			}
			const bool creature = a_effects.contains(effect);
			note(effect->data.explosion, creature);
			if (effect->GetArchetype() == RE::EffectSetting::Archetype::kSpawnHazard && effect->data.associatedForm) {
				note(effect->data.associatedForm->As<RE::BGSHazard>(), creature);
			}
		}
		for (const auto* projectile : LightKit::FormsOf<RE::BGSProjectile>()) {
			if (projectile) {
				note(projectile->data.explosionType, a_projectiles.contains(projectile));
			}
		}
		// a hazard an explosion places on impact belongs to that explosion's users: noted beside its direct spawns, so a person's
		// use of either keeps it ours (CommonLib types the field as a reference; the record holds a base form)
		std::vector<std::pair<const RE::TESForm*, bool>> placed;
		for (const auto& [form, creatureOnly] : theirs) {
			const auto* explosion = form ? form->As<RE::BGSExplosion>() : nullptr;
			const auto* object = explosion ? reinterpret_cast<const RE::TESForm*>(explosion->data.impactPlacedObject) : nullptr;
			if (const auto* hazard = object ? object->As<RE::BGSHazard>() : nullptr) {
				placed.emplace_back(hazard, creatureOnly);
			}
		}
		for (const auto& [hazard, creatureOnly] : placed) {
			note(hazard, creatureOnly);
		}
		std::unordered_set<const RE::TESForm*> out;
		for (const auto& [form, creatureOnly] : theirs) {
			if (creatureOnly) {
				out.insert(form);
			}
		}
		return out;
	}

	struct CreatureForms
	{
		std::unordered_set<const RE::EffectSetting*> effects;
		std::unordered_set<const RE::BGSProjectile*> projectiles;
		std::unordered_set<const RE::TESForm*>       bursts;  // explosions and hazards
	};

	// the three sets, walked once and shared by every pass: call it only from data load on (the records are all read by then)
	[[nodiscard]] inline const CreatureForms& AtDataLoad()
	{
		static const CreatureForms forms = [] {
			CreatureForms f;
			f.effects = CreatureOnlyEffects();
			f.projectiles = CreatureOnlyProjectiles(f.effects);
			f.bursts = CreatureOnlyBursts(f.effects, f.projectiles);
			return f;
		}();
		return forms;
	}
}
