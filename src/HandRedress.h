// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.
//
// A hand readied before a light switch moved. The game makes a caster's casting light once, as the hand art is attached (Signatures
// 38784, 34151), from the light record the spell's costliest effect wears at that moment. When a menu change points that effect at
// another record, a hand already out keeps its old light, or none, until the spell is readied again. So such a hand is readied again
// by the two calls an equip makes: its caster's DeselectSpellImpl takes the art and the light off (34158, 34152), SelectSpellImpl
// attaches both anew (34157). Nothing here runs until Note() says a record moved, and it ends once every such hand is done.
#pragma once

#include "RE/Skyrim.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <vector>

namespace HandRedress
{
	struct Hand
	{
		RE::ActorHandle actor;
		std::size_t     slot{ 0 };
		int             waited{ 0 };  // player updates it has waited for its draw or its cast to end
	};

	inline std::atomic<bool>    gAsked{ false };
	inline std::vector<Hand>    gHands;              // main thread
	inline std::atomic<int>     gDone{ 0 };          // hands readied again since the game started (devbench)
	inline constexpr int        kWaitForCast = 900;  // about fifteen seconds of a held stream
	inline constexpr std::array kSlots{ static_cast<std::size_t>(RE::Actor::SlotTypes::kLeftHand), static_cast<std::size_t>(RE::Actor::SlotTypes::kRightHand) };

	// a magic effect was pointed at another casting light, or a caster is now allowed or refused one: any thread
	inline void Note() { gAsked.store(true, std::memory_order_relaxed); }

	// the record a hand of this actor would get its light from now, when its art is on it and the hand is out or coming out (and for the
	// player no menu holds the game); nullptr otherwise, and when the spell has no light
	[[nodiscard]] inline const RE::TESObjectLIGH* RecordNow(RE::Actor& a_actor, const RE::ActorMagicCaster& a_caster, std::size_t a_slot)
	{
		const auto weapon = a_actor.AsActorState()->GetWeaponState();
		if (!a_caster.magicNode || a_caster.flags.none(RE::ActorMagicCaster::Flags::kCastingArtAttached) || weapon < RE::WEAPON_STATE::kWantToDraw ||
			weapon > RE::WEAPON_STATE::kDrawn) {
			return nullptr;
		}
		if (auto* ui = a_actor.IsPlayerRef() ? RE::UI::GetSingleton() : nullptr; ui && ui->GameIsPaused()) {
			return nullptr;
		}
		const auto* spell = a_actor.GetActorRuntimeData().selectedSpells[a_slot];
		const auto* effect = spell ? spell->GetAVEffect() : nullptr;
		return effect ? effect->data.light : nullptr;
	}

	// main thread, once a player update. a_old(actor, caster, record): this hand's light is not the one that record gives now
	template <class Old>
	void Tick(const Old& a_old)
	{
		if (!gAsked.load(std::memory_order_relaxed) && gHands.empty()) {
			return;
		}
		const auto old = [&a_old](RE::Actor& a_actor, std::size_t a_slot) {
			const auto* caster = a_actor.GetActorRuntimeData().magicCasters[a_slot];
			const auto* record = caster ? RecordNow(a_actor, *caster, a_slot) : nullptr;
			return record && a_old(a_actor, *caster, *record);
		};
		if (gAsked.exchange(false, std::memory_order_relaxed)) {
			gHands.clear();
			const auto look = [&old](RE::Actor* a_actor) {
				for (const auto slot : kSlots) {
					if (a_actor && a_actor->Is3DLoaded() && old(*a_actor, slot)) {
						gHands.push_back({ a_actor->GetHandle(), slot });
					}
				}
			};
			look(RE::PlayerCharacter::GetSingleton());
			if (auto* lists = RE::ProcessLists::GetSingleton()) {
				for (auto& handle : lists->highActorHandles) {
					look(handle.get().get());
				}
			}
		}
		std::erase_if(gHands, [&old](Hand& a_hand) {
			const auto actor = a_hand.actor.get();
			if (!actor || !old(*actor, a_hand.slot)) {
				return true;  // gone, put away, or readied again meanwhile
			}
			auto* caster = actor->GetActorRuntimeData().magicCasters[a_hand.slot];
			// a spell in the middle of a cast keeps its art until the cast is over, and SelectSpellImpl does nothing before the hand is out
			const bool out = actor->AsActorState()->GetWeaponState() == RE::WEAPON_STATE::kDrawn;
			if ((!out || caster->state.get() != RE::MagicCaster::State::kNone) && ++a_hand.waited < kWaitForCast) {
				return false;
			}
			if (!out) {
				return true;
			}
			caster->DeselectSpellImpl();
			caster->SelectSpellImpl();
			gDone.fetch_add(1, std::memory_order_relaxed);
			return true;
		});
	}
}
