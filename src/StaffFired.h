// The staff that fired a projectile - shared by izzydoingit's lighting plugins (master: Tools\Shared Plugin Code).
// Copyright (C) 2026 izzydoingit. GPL-3.0-or-later.
//
// The game's magic launch (1.6.1170 id 34452, the Signatures row) leaves the launch data's weapon empty for every cast, a staff's
// included, and hands on the staff's enchantment as the spell. So a projectile's weaponSource never names a staff: the staff is
// found by that enchantment - the one staff carrying it, else the staff in the casting hand that carries it.

#pragma once

#include <unordered_map>
#include <vector>

namespace StaffFired
{
	namespace Detail
	{
		// enchantment -> the staves carrying it: filled once at data load on the main thread, read only after
		inline std::unordered_map<RE::FormID, std::vector<const RE::TESObjectWEAP*>>& Staves()
		{
			static std::unordered_map<RE::FormID, std::vector<const RE::TESObjectWEAP*>> staves;
			return staves;
		}

		// the staff in the hand that cast it, when it carries this enchantment (a shared one, or a staff made in game)
		[[nodiscard]] inline const RE::TESObjectWEAP* InCastingHand(const RE::Projectile::PROJECTILE_RUNTIME_DATA& a_rt, const RE::MagicItem* a_ench)
		{
			using Source = RE::MagicSystem::CastingSource;
			if (a_rt.castingSource != Source::kLeftHand && a_rt.castingSource != Source::kRightHand) {
				return nullptr;
			}
			const auto  shooter = a_rt.shooter.get();
			const auto* actor = shooter ? shooter->As<RE::Actor>() : nullptr;
			const auto* held = actor ? actor->GetEquippedObject(a_rt.castingSource == Source::kLeftHand) : nullptr;
			const auto* staff = held ? held->As<RE::TESObjectWEAP>() : nullptr;
			return staff && staff->IsStaff() && staff->formEnchanting == a_ench ? staff : nullptr;
		}
	}

	// at data load, before any projectile flies
	inline void Note()
	{
		auto& staves = Detail::Staves();
		staves.clear();
		auto* dh = RE::TESDataHandler::GetSingleton();
		if (!dh) {
			return;
		}
		for (const auto* weapon : dh->GetFormArray<RE::TESObjectWEAP>()) {
			if (weapon && weapon->IsStaff() && weapon->formEnchanting) {
				staves[weapon->formEnchanting->GetFormID()].push_back(weapon);
			}
		}
	}

	// the staff behind a projectile, or none: the weapon the game set where it set one, else by the enchantment it fires.
	// Main thread only (it may read the caster's equipped hand); a caller keeps the answer, as a staff swapped later is not the firer
	[[nodiscard]] inline const RE::TESObjectWEAP* Of(const RE::Projectile* a_proj)
	{
		if (!a_proj) {
			return nullptr;
		}
		const auto& rt = a_proj->GetProjectileRuntimeData();
		if (rt.weaponSource && rt.weaponSource->IsStaff()) {
			return rt.weaponSource;
		}
		const auto* ench = rt.spell && rt.spell->GetSpellType() == RE::MagicSystem::SpellType::kStaffEnchantment ? rt.spell : nullptr;
		if (!ench) {
			return nullptr;
		}
		const auto& staves = Detail::Staves();
		const auto  found = staves.find(ench->GetFormID());
		if (found != staves.end() && found->second.size() == 1) {
			return found->second.front();
		}
		return Detail::InCastingHand(rt, ench);
	}
}
