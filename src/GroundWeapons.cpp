// Illuminated - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// Glowing staves and weapons lying in the world, without Light Placer (Vanilla and ENB): the light their row gives them in the
// hand, hung on their own model while the switch "Weapons on the ground" is on. With Light Placer its own rows do it
// (lagen.ground_switch). An enchanted weapon's light comes off its enchantment's shader and stays with the hand.
//
// The game says when a reference's 3D is built and when it goes (vtable slots 0x6A and 0x6B, the way RE::Light and Light Placer
// learn of a placed object; the game's own loaded event is sent for scripted references only, Signatures 19731 +0xA0). A hook only
// notes the reference: the player update hangs and drops the light, and does nothing at all while nothing was noted.

#include "Plugin.h"

#include <atomic>
#include <limits>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

namespace Plugin
{
	namespace
	{
		constexpr const char* kName = "IlluminatedGroundWeapon";
		constexpr const char* kSetting = "IlluminatedGroundWeapons";
		// a model built on a loader thread is stored on its reference a moment later, and nothing says so
		constexpr int kLooks = 300;

		struct Lit
		{
			RE::NiPointer<RE::NiPointLight> light;
			RE::NiPointer<RE::BSLight>      bs;
			std::optional<RE::NiPoint3>     at;  // its row's point, or none: the model's middle
		};

		enum class Said : std::uint8_t
		{
			kBuilt,
			kGone
		};

		std::mutex                               gNotedLock;
		std::vector<std::pair<RE::FormID, Said>> gNoted;  // gNotedLock
		std::atomic<bool>                        gWork{ false };
		std::atomic<bool>                        gLookAll{ false };  // a setting moved: every one of them is judged again
		std::atomic<bool>                        gFull{ false };     // one stays dark for the limit: judged again as the player comes to another cell
		// the main thread's
		std::unordered_map<RE::FormID, int> gHere;  // the weapons in the loaded world a row can light -> looks left for their 3D
		std::unordered_map<RE::FormID, Lit> gLit;

		void Note(const RE::TESObjectREFR* a_ref, Said a_said)
		{
			const auto* base = a_ref ? a_ref->GetBaseObject() : nullptr;
			if (!base || !base->IsWeapon()) {
				return;
			}
			const std::lock_guard l(gNotedLock);
			gNoted.emplace_back(a_ref->GetFormID(), a_said);
			gWork.store(true, std::memory_order_relaxed);
		}

		struct Load3D
		{
			static RE::NiAVObject* thunk(RE::TESObjectREFR* a_this, bool a_backgroundLoading)
			{
				auto* object = original(a_this, a_backgroundLoading);
				if (object) {
					LightKit::Guarded("weapon in the world (3D load)", [a_this]() { Note(a_this, Said::kBuilt); });
				}
				return object;
			}
			static inline REL::Relocation<decltype(thunk)> original;
		};

		struct Release3D
		{
			static void thunk(RE::TESObjectREFR* a_this)
			{
				LightKit::Guarded("weapon in the world (3D release)", [a_this]() { Note(a_this, Said::kGone); });
				original(a_this);
			}
			static inline REL::Relocation<decltype(thunk)> original;
		};

		// a row on the weapon's own record before one on its model, as for a held one (ArtLights.cpp CollectWeapons)
		[[nodiscard]] RE::TESObjectLIGH* RecordOf(const RE::TESObjectWEAP& a_weapon, std::optional<RE::NiPoint3>& a_at)
		{
			auto* record = RecordLightFor(FormIdKey(a_weapon.GetFormID()), false, &a_at);
			if (!record) {
				const char* model = a_weapon.GetModel();
				record = model && *model ? ModelLightFor(a_weapon, NormalPath(model), false, &a_at) : nullptr;
			}
			return record;
		}

		void Dress(RE::NiPointLight* a_light, const RE::TESObjectLIGH* a_record)
		{
			const auto& c = a_record->data.color;
			DressAsRecord(a_light, a_record, { c.red / 255.0f, c.green / 255.0f, c.blue / 255.0f }, a_record->fade);
		}

		void PutOut(RE::FormID a_id)
		{
			const auto it = gLit.find(a_id);
			if (it == gLit.end()) {
				return;
			}
			LightKit::TakeOff(LightKit::Scene(), it->second.bs);
			if (auto* parent = it->second.light ? it->second.light->parent : nullptr) {
				parent->DetachChild(it->second.light.get());
			}
			gLit.erase(it);
		}

		[[nodiscard]] float AwaySquared(RE::FormID a_id)
		{
			const auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_id);
			const auto* player = RE::PlayerCharacter::GetSingleton();
			return ref && player ? ref->GetPosition().GetSquaredDistance(player->GetPosition()) : (std::numeric_limits<float>::max)();
		}

		// the farthest lit one, when it lies farther from the player than a_id; 0: none does
		[[nodiscard]] RE::FormID FartherThan(RE::FormID a_id)
		{
			float      most = AwaySquared(a_id);
			RE::FormID out = 0;
			for (const auto& [id, lit] : gLit) {
				if (const float away = AwaySquared(id); away > most) {
					most = away;
					out = id;
				}
			}
			return out;
		}

		class CellWatch final : public RE::BSTEventSink<RE::BGSActorCellEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::BGSActorCellEvent*, RE::BSTEventSource<RE::BGSActorCellEvent>*) override
			{
				if (gFull.load(std::memory_order_relaxed)) {
					LookAtGroundWeapons();
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		// false: nothing hangs on it yet and another look is worth it
		bool Light(RE::FormID a_id)
		{
			auto*       ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_id);
			const auto* base = ref ? ref->GetBaseObject() : nullptr;
			const auto* weapon = base ? base->As<RE::TESObjectWEAP>() : nullptr;
			if (!weapon) {
				return true;
			}
			std::optional<RE::NiPoint3> at;
			const auto*                 record = SettingValue(kSetting, 1) != 0 ? RecordOf(*weapon, at) : nullptr;
			if (!record) {
				PutOut(a_id);
				return true;
			}
			if (const auto it = gLit.find(a_id); it != gLit.end()) {
				if (it->second.at == at) {
					Dress(it->second.light.get(), record);
					return true;
				}
				PutOut(a_id);  // the row that lights it now has another point
			}
			auto* root = ref->Is3DLoaded() ? ref->Get3D() : nullptr;
			auto* node = root ? root->AsNode() : nullptr;
			auto* scene = LightKit::Scene();
			if (!node || !node->parent || !scene) {
				return false;
			}
			if (gLit.size() >= GlowLimit()) {
				gFull.store(true, std::memory_order_relaxed);
				const auto other = FartherThan(a_id);
				if (other == 0) {
					return true;  // looked at again when one of the lit ones goes, or in another cell
				}
				PutOut(other);
			}
			auto* light = LightKit::CloneLight();
			if (!light) {
				return false;
			}
			light->name = kName;
			light->local.translate = at ? *at : node->world.Invert() * node->worldBound.center;
			light->local.scale = 1.0f;
			light->GetLightRuntimeData().radius.x = -1.0f;  // the clone's own may equal the record's: the dress attenuates it at once
			Dress(light, record);
			auto* bs = LightKit::Hang(node, light, scene, 1.0f, false);
			if (!bs) {
				return false;
			}
			gLit.emplace(a_id, Lit{ RE::NiPointer<RE::NiPointLight>(light), RE::NiPointer<RE::BSLight>(bs), at });
			return true;
		}
	}

	void WatchGroundWeapons()
	{
		REL::Relocation<std::uintptr_t> vtbl{ RE::TESObjectREFR::VTABLE[0] };
		Load3D::original = vtbl.write_vfunc(0x6A, Load3D::thunk);
		Release3D::original = vtbl.write_vfunc(0x6B, Release3D::thunk);
		static CellWatch watch;
		if (auto* player = RE::PlayerCharacter::GetSingleton()) {
			player->AsBGSActorCellEventSource()->AddEventSink(&watch);
		}
	}

	void LookAtGroundWeapons()
	{
		gLookAll.store(true, std::memory_order_relaxed);
		gWork.store(true, std::memory_order_relaxed);
	}

	void TickGroundWeapons()
	{
		if (!gWork.load(std::memory_order_relaxed) || !gWork.exchange(false, std::memory_order_relaxed)) {
			return;
		}
		std::vector<std::pair<RE::FormID, Said>> noted;
		{
			const std::lock_guard l(gNotedLock);
			noted.swap(gNoted);
		}
		bool all = gLookAll.exchange(false, std::memory_order_relaxed);
		if (all) {
			gFull.store(false, std::memory_order_relaxed);  // said again below by one that finds no place
		}
		for (const auto& [id, said] : noted) {
			all = all || gLit.contains(id);  // its place is free for one that waits
			PutOut(id);                      // its 3D is another one now, or gone
			if (said == Said::kBuilt) {
				gHere.insert_or_assign(id, kLooks);
			} else {
				gHere.erase(id);
			}
		}
		bool again = false;
		bool freed = false;
		for (auto& [id, looks] : gHere) {
			if (looks <= 0 && !all) {
				continue;
			}
			const auto lit = gLit.size();
			looks = Light(id) ? 0 : (all ? kLooks : looks) - 1;
			again = again || looks > 0;
			freed = freed || gLit.size() < lit;
		}
		if (freed) {
			LookAtGroundWeapons();  // one that waited for a place may stand before the one that left
		}
		if (again) {
			gWork.store(true, std::memory_order_relaxed);
		}
	}

	// the weapons stay known: one of a world that goes says so itself, and after a save that did not load they are lit again
	void DropGroundWeapons()
	{
		while (!gLit.empty()) {
			PutOut(gLit.begin()->first);
		}
		LookAtGroundWeapons();
	}

	std::size_t GroundWeaponsLit() { return gLit.size(); }
}
