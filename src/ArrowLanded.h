// Shared by Illuminated and RELight - Spell Lighting NG (the master: Tools\Shared Plugin Code\ArrowLanded.h)
// GPL-3.0-or-later; see each plugin's license file.
//
// A glowing arrow goes dark once it has hit: stuck in a wall it stands there for minutes, and its light with it. The game tells of a hit
// through Projectile::AddImpact, the arrow's own slot 0xBD (VR 0xBE), on any thread: only the arrow's form id is handed on, and a task
// puts out the lights of ours that hang on it. In flight nothing changes.

#pragma once

#include "LightKit.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <unordered_set>

namespace ArrowLanded
{
	// the bound arrow in flight: the one arrow model our files light
	inline constexpr std::string_view kModel = "weapons\\boundweapons\\boundarrowflight.nif";

	// the projectiles that wear it, written once before the hook goes in; and which light on one is the mod's own
	inline std::unordered_set<RE::FormID> gArrows;
	inline bool (*gOurs)(RE::NiPointLight*){ nullptr };

	// Light Placer keeps why it hides a light in the top byte of its first runtime word (its LIGHT_CULL_FLAGS): with this one set its own
	// conditions no longer show the light again. Added in one step, as Light Placer writes that word on its own threads
	inline constexpr std::uint32_t kHiddenByScript = 4u << 24;

	inline void PutOut(RE::FormID a_arrow)
	{
		const RE::NiPointer<RE::TESObjectREFR> ref(RE::TESForm::LookupByID<RE::TESObjectREFR>(a_arrow));
		const auto*                            base = ref ? ref->GetBaseObject() : nullptr;
		auto*                                  root = base && gArrows.contains(base->GetFormID()) ? ref->Get3D() : nullptr;
		// its number may be another arrow's by now: one still in flight has hit nothing
		const auto* arrow = root ? ref->As<RE::Projectile>() : nullptr;
		if (!arrow || arrow->GetProjectileRuntimeData().impacts.empty()) {
			return;
		}
		const auto turn = LightKit::Turn();
		RE::BSVisit::TraverseScenegraphLights(root, [](RE::NiPointLight* a_light) {
			if (a_light && gOurs(a_light)) {
				if (const char* name = a_light->name.c_str(); name && std::string_view(name).starts_with("LP_Light[")) {
					std::atomic_ref<std::uint32_t>(reinterpret_cast<std::uint32_t&>(a_light->GetLightRuntimeData())).fetch_or(kHiddenByScript, std::memory_order_relaxed);
				}
				a_light->SetAppCulled(true);
			}
			return RE::BSVisit::BSVisitControl::kContinue;
		});
	}

	struct AddImpact
	{
		// it returns the impact it added, or none, and its caller asks; CommonLib declares it void
		static RE::Projectile::ImpactData* thunk(RE::ArrowProjectile* a_this, RE::TESObjectREFR* a_ref, const RE::NiPoint3& a_target, const RE::NiPoint3& a_velocity,
			RE::hkpCollidable* a_collidable, std::int32_t a_arg6, std::uint32_t a_arg7)
		{
			auto*       impact = func(a_this, a_ref, a_target, a_velocity, a_collidable, a_arg6, a_arg7);
			const auto* base = impact ? a_this->GetBaseObject() : nullptr;
			if (base && gArrows.contains(base->GetFormID())) {
				LightKit::Guarded("an arrow that hit", [a_this]() {
					if (const auto* tasks = SKSE::GetTaskInterface()) {
						tasks->AddTask([id = a_this->GetFormID()]() { LightKit::Guarded("a landed arrow's light", [id]() { PutOut(id); }); });
					}
				});
			}
			return impact;
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	// data load, main thread, once. a_ours: whether a light on such an arrow is the mod's
	inline void Watch(bool (*a_ours)(RE::NiPointLight*))
	{
		auto* data = RE::TESDataHandler::GetSingleton();
		if (!data || gOurs) {
			return;
		}
		gOurs = a_ours;
		for (const auto* form : data->GetFormArray(RE::FormType::Projectile)) {
			const auto* arrow = form ? form->As<RE::BGSProjectile>() : nullptr;
			const char* model = arrow ? arrow->GetModel() : nullptr;
			if (!model || !arrow->IsArrow()) {
				continue;
			}
			auto path = LightKit::Lower(model);
			for (auto& c : path) {
				c = c == '/' ? '\\' : c;
			}
			if (path.starts_with("meshes\\")) {
				path.erase(0, 7);
			}
			if (path == kModel) {
				gArrows.insert(arrow->GetFormID());
			}
		}
		if (gArrows.empty()) {
			return;
		}
		AddImpact::func = REL::Relocation<std::uintptr_t>(RE::ArrowProjectile::VTABLE[0]).write_vfunc(REL::Relocate(0xBD, 0xBD, 0xBE), AddImpact::thunk);
		SKSE::log::info("glowing arrows: {} kind(s) go dark once they have hit", gArrows.size());
	}
}
