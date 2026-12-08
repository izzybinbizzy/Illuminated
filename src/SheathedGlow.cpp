// Illuminated - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// The Flame Thrall's glow while the spell is put away (a player's ask): with the spell equipped and her hands
// down the game makes no casting art and no casting light at all (plugin coding 7, SelectSpellImpl queues the art only with the
// hands out), so with the switch on a light of ours hangs on the hand that holds the spell, in that spell's own casting light
// (its record, so the sliders reach it). It goes the moment her hands come out, where the game's own light takes over.
// No per-frame work: the pass wakes on what changes it - an equip, her hands drawn or put away (her slot 0xA6, which a spell's
// draw passes with no SKSE draw event), a camera change, a setting, a load - and rests again once her hands have settled. The
// light rides the hand bone, so the engine moves it. Never under the magic node: the game takes a light there over (GenDynamic).

#include "Plugin.h"

#include <array>
#include <atomic>
#include <string_view>

namespace Plugin
{
	namespace
	{
		constexpr std::string_view kSwitch = "IlluminatedThrallSheathed";
		constexpr RE::FormID       kFlameThrall = 0x0007E5D5;  // Skyrim.esm FlameThrall (the spell "Flame Thrall")
		constexpr const char*      kName = "IlluminatedSheathedGlow";
		// a draw or sheathe is noted as it starts: her hands are looked at each frame until they settle, never longer than this
		constexpr int kSettleLooks = 300;

		struct Held
		{
			RE::NiPointer<RE::NiNode>       node;
			RE::NiPointer<RE::NiPointLight> light;
			RE::NiPointer<RE::BSLight>      bs;
			const RE::TESObjectLIGH*        record{ nullptr };
		};
		std::array<Held, 2> gHeld{};  // the right hand, the left; main thread only
		std::atomic<int>    gLooks{ kSettleLooks };

		void Drop(Held& a_held, RE::ShadowSceneNode* a_scene)
		{
			LightKit::TakeOff(a_scene, a_held.bs);
			if (a_held.light && a_held.light->parent) {
				a_held.light->parent->DetachChild(a_held.light.get());
			}
			a_held = {};
		}

		// the casting light of the Flame Thrall held in this hand, or none
		[[nodiscard]] const RE::TESObjectLIGH* ThrallLight(RE::PlayerCharacter* a_her, bool a_left)
		{
			auto*       form = a_her->GetEquippedObject(a_left);
			const auto* spell = form ? form->As<RE::SpellItem>() : nullptr;
			if (!spell || spell->GetFormID() != kFlameThrall) {
				return nullptr;
			}
			for (const auto* effect : spell->effects) {
				if (effect && effect->baseEffect && effect->baseEffect->data.light) {
					return effect->baseEffect->data.light;
				}
			}
			return nullptr;
		}

		// the node the light hangs on: the third-person hand bone, or in first person the body's MagicEffectsNode - the third-person
		// arms are not posed there, and a light under the first-person skeleton lights nothing on ENB (ArtLights.cpp BodyNode)
		[[nodiscard]] RE::NiNode* HandNode(RE::NiAVObject* a_third, bool a_left, bool a_firstPerson)
		{
			static const RE::BSFixedString kRight{ "NPC R Hand [RHnd]" };
			static const RE::BSFixedString kLeft{ "NPC L Hand [LHnd]" };
			static const RE::BSFixedString kBody{ "MagicEffectsNode" };
			auto*                          node = a_third ? a_third->GetObjectByName(a_firstPerson ? kBody : a_left ? kLeft :
																													  kRight) :
			                                                nullptr;
			return node ? node->AsNode() : nullptr;
		}

		void Dress(Held& a_held)
		{
			const auto&       c = a_held.record->data.color;
			const RE::NiColor own{ c.red / 255.0f, c.green / 255.0f, c.blue / 255.0f };
			DressAsRecord(a_held.light.get(), a_held.record, own, a_held.record->fade);
		}

		// any thread: only noted
		class Sinks final :
			public RE::BSTEventSink<RE::TESEquipEvent>,
			public RE::BSTEventSink<SKSE::ActionEvent>,
			public RE::BSTEventSink<SKSE::CameraEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::TESEquipEvent* a_event, RE::BSTEventSource<RE::TESEquipEvent>*) override
			{
				if (a_event && a_event->actor && a_event->actor->IsPlayerRef()) {
					NoteSheathedGlow();
				}
				return RE::BSEventNotifyControl::kContinue;
			}
			RE::BSEventNotifyControl ProcessEvent(const SKSE::ActionEvent* a_event, RE::BSTEventSource<SKSE::ActionEvent>*) override
			{
				if (a_event && a_event->actor && a_event->actor->IsPlayerRef()) {
					NoteSheathedGlow();
				}
				return RE::BSEventNotifyControl::kContinue;
			}
			RE::BSEventNotifyControl ProcessEvent(const SKSE::CameraEvent*, RE::BSTEventSource<SKSE::CameraEvent>*) override
			{
				NoteSheathedGlow();
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		// every draw and sheathe of hers passes this slot, a spell's too (Dynamic Wards' HerDraw, plugin coding 7a). Not on VR, whose
		// slot is not read here: there an equip and SKSE's action events wake the pass
		struct HerHands
		{
			static void thunk(RE::PlayerCharacter* a_this, bool a_draw)
			{
				func(a_this, a_draw);
				NoteSheathedGlow();
			}
			static inline REL::Relocation<decltype(thunk)> func;
			static void                                    Install()
			{
				REL::Relocation<std::uintptr_t> vtbl{ RE::PlayerCharacter::VTABLE[0] };
				func = vtbl.write_vfunc(0xA6, thunk);
			}
		};
	}

	void NoteSheathedGlow() noexcept { gLooks.store(kSettleLooks, std::memory_order_relaxed); }

	void WatchHerHands()
	{
		static Sinks sinks;
		if (auto* events = RE::ScriptEventSourceHolder::GetSingleton()) {
			events->AddEventSink<RE::TESEquipEvent>(&sinks);
		}
		if (auto* actions = SKSE::GetActionEventSource()) {
			actions->AddEventSink(&sinks);
		}
		if (auto* cameras = SKSE::GetCameraEventSource()) {
			cameras->AddEventSink(&sinks);
		}
		if (!REL::Module::IsVR()) {
			HerHands::Install();
		}
	}

	void TickSheathedGlow()
	{
		int looks = gLooks.load(std::memory_order_relaxed);
		if (looks <= 0) {
			return;
		}
		const LightKit::Cost::Pass pass{ 18, "Flame Thrall put away" };
		auto*                      her = RE::PlayerCharacter::GetSingleton();
		auto*                      scene = LightKit::Scene();
		const auto*                state = her ? her->AsActorState() : nullptr;
		const auto                 weapon = state ? state->GetWeaponState() : RE::WEAPON_STATE::kDrawn;
		auto*                      third = her ? her->Get3D(false) : nullptr;
		const bool                 settled = third && (weapon == RE::WEAPON_STATE::kSheathed || weapon == RE::WEAPON_STATE::kDrawn);
		const bool                 on = scene && third && weapon == RE::WEAPON_STATE::kSheathed && !her->IsDead() && SettingValue(kSwitch, 0) != 0 && HandLightsOn() && !LightsOff();
		const auto*                camera = RE::PlayerCamera::GetSingleton();
		const bool                 firstPerson = camera && camera->IsInFirstPerson();
		// in first person both hands share the body node: one light there, not two at twice the strength
		const bool oneInFirst = on && firstPerson && ThrallLight(her, false) != nullptr;
		for (const bool left : { false, true }) {
			auto&       held = gHeld[left ? 1 : 0];
			const auto* record = on && !(left && oneInFirst) ? ThrallLight(her, left) : nullptr;
			auto*       node = record ? HandNode(third, left, firstPerson) : nullptr;
			if (held.light && (held.node.get() != node || held.record != record || held.light->parent != node)) {
				Drop(held, scene);
			}
			if (!node) {
				continue;
			}
			if (held.light) {
				Dress(held);  // a slider moved: the same light in the record's new numbers
				continue;
			}
			auto* light = LightKit::CloneLight();
			if (!light) {
				continue;
			}
			light->name = kName;
			light->GetLightRuntimeData().radius.x = -1.0f;  // the clone's own may equal the record's: Dress attenuates it at once
			held.light.reset(light);
			held.record = record;
			Dress(held);
			// a light on her goes through doorways with her (ArtLights.cpp)
			auto* bs = LightKit::Hang(node, light, scene, 1.0f, false);
			if (!bs) {
				held = {};
				continue;
			}
			held.node.reset(node);
			held.bs.reset(bs);
		}
		// a note in between keeps its count; settled hands rest the pass until the next note
		gLooks.compare_exchange_strong(looks, settled ? 0 : looks - 1, std::memory_order_relaxed);
	}

	void DropSheathedGlow()
	{
		auto* scene = LightKit::Scene();
		for (auto& held : gHeld) {
			Drop(held, scene);
		}
		NoteSheathedGlow();
	}
}
