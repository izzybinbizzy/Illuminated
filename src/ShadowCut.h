#pragma once

// ShadowCut.h - a glowing thing throws no shadow of itself from its own glow (Illuminated, RELight, Soul Gem Hub, Creatures). A
// creature, a burning body or a gem gives off its light over its whole surface, so nothing of it stands between its glow and the
// ground; a point light set inside it would be walled in by its own shape, and only slivers of light get out. Everything around it
// still casts. This is what every renderer does with an emitter (the light's own mesh is left out of its shadow rays).
//
// How: the omni shadow light's walk (BSShadowLight::Accumulate, slot 9 - Signatures 108626 / 1.5.97 101623) starts from the light's
// own root list (sceneAccumArray) when it holds any, else from the fourth child of its scene's shadow scene node. For one call that
// list is given the same roots with only the branches down to the glowing thing opened up: it is left out, every other object is
// pushed whole. The method is the engine's own root list; main thread (the walk runs there - Signatures 107137). Not on VR, whose
// walk was not read.

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <exception>
#include <vector>

namespace ShadowCut
{
	// the things a light's shadow leaves out, each the root of its own 3D
	using Parts = std::array<RE::NiPointer<RE::NiAVObject>, 2>;

	// asked at every omni shadow light's walk: the parts its shadow leaves out, none for a light that is not the mod's. Its first
	// test costs one read for any other light
	using Ask = Parts (*)(const RE::BSLight*);

	// for devbench: the walks that left something out, and how many roots the last one started from
	inline std::atomic<std::uint32_t> gCuts{ 0 };
	inline std::atomic<std::uint32_t> gLastRoots{ 0 };

	namespace Detail
	{
		// the parents of the parts left out, and the roots and saved list of the walk under way; main thread only, kept so a walk
		// allocates nothing once they have grown
		inline std::vector<const RE::NiAVObject*>         gChain;
		inline std::vector<RE::NiAVObject*>               gRoots;
		inline std::vector<RE::NiPointer<RE::NiAVObject>> gSavedRoots;
		inline Ask                                        gAsk{ nullptr };

		// nothing leaves into the game: a fault (out of memory) costs this walk its cut and says so in the log
		template <class F>
		void Safely(F&& a_work) noexcept
		{
			try {
				a_work();
			} catch (const std::exception& e) {
				SKSE::log::error("shadows: a light's shadow walk: {}", e.what());
			}
		}

		// the culling call a node makes when the walk reaches it (NiAVObject::OnVisible, slot 0x34)
		[[nodiscard]] inline std::uintptr_t VisitOf(const RE::NiAVObject* a_object)
		{
			return (*reinterpret_cast<const std::uintptr_t* const*>(a_object))[0x34];
		}

		// a node of the chain whose own visit only visits its children, so handing the walk its children instead changes nothing:
		// a plain node, a multibound node, and a fade node that is drawn (its visit takes its children only while its fade is above
		// 0 - BSFadeNode::OnVisible, Signatures 105485 / 1.5.97 98848). Any other node goes to the walk whole
		[[nodiscard]] inline bool Splittable(RE::NiAVObject* a_object)
		{
			if (auto* fade = a_object->AsFadeNode()) {
				return fade->GetRuntimeData().currentFade > 0.0f && a_object->fadeAmount != 0.0f;
			}
			if (a_object->AsMultiBoundNode()) {
				return true;
			}
			if (a_object->AsSwitchNode()) {
				return false;
			}
			static const std::uintptr_t plain = [] {
				REL::Relocation<std::uintptr_t> table{ RE::VTABLE_NiNode[0] };
				return reinterpret_cast<const std::uintptr_t*>(table.address())[0x34];
			}();
			return VisitOf(a_object) == plain;
		}

		// a_object into gRoots, its branches down to a part opened up and the parts left out; true when a part was left out
		[[nodiscard]] inline bool CutOut(RE::NiAVObject* a_object, const Parts& a_parts)
		{
			if (!a_object) {
				return false;
			}
			if (a_object == a_parts[0].get() || a_object == a_parts[1].get()) {
				return true;
			}
			auto* node = a_object->AsNode();
			if (!node || std::ranges::find(gChain, a_object) == gChain.end() || a_object->GetAppCulled() || !Splittable(a_object)) {
				gRoots.push_back(a_object);
				return false;
			}
			bool cut = false;
			for (const auto& child : node->GetChildren()) {
				// the walk passes over a hidden child (her first-person arms in third person); as a root of its own it would be drawn
				if (child && !child->GetAppCulled() && CutOut(child.get(), a_parts)) {
					cut = true;
				}
			}
			return cut;
		}

		// the light's root list given the roots without the parts; a_swapped is set the moment the list is changed
		inline void Leave(RE::BSShadowLight* a_light, const Parts& a_parts, bool& a_swapped)
		{
			gChain.clear();
			gRoots.clear();
			gSavedRoots.clear();
			for (const auto& part : a_parts) {
				for (const auto* at = part ? part->parent : nullptr; at; at = at->parent) {
					if (std::ranges::find(gChain, at) == gChain.end()) {
						gChain.push_back(at);
					}
				}
			}
			auto& data = a_light->GetRuntimeData();
			for (const auto& root : data.sceneAccumArray) {
				gSavedRoots.push_back(root);
			}
			bool any = false;
			if (gSavedRoots.empty()) {
				// the engine's own root: the fourth child of the light's shadow scene node
				const auto index = data.sceneGraphIndex;
				auto*      scene = index < 4 ? RE::BSShaderManager::State::GetSingleton().shadowSceneNode[index] : nullptr;
				if (!scene || scene->GetChildren().size() <= 3) {
					return;
				}
				any = CutOut(scene->GetChildren()[3].get(), a_parts);
			} else {
				for (const auto& root : gSavedRoots) {
					if (CutOut(root.get(), a_parts)) {
						any = true;
					}
				}
			}
			if (!any) {
				return;
			}
			// the glowing thing was all there was: an empty list would send the walk back to the whole scene, so it is handed a node with
			// nothing under it
			if (gRoots.empty()) {
				static const RE::NiPointer<RE::NiNode> nothing{ RE::NiNode::Create(0) };
				if (!nothing) {
					return;
				}
				gRoots.push_back(nothing.get());
			}
			a_swapped = true;
			data.sceneAccumArray.clear();
			for (auto* root : gRoots) {
				data.sceneAccumArray.push_back(RE::NiPointer<RE::NiAVObject>(root));
			}
			gCuts.fetch_add(1, std::memory_order_relaxed);
			gLastRoots.store(static_cast<std::uint32_t>(gRoots.size()), std::memory_order_relaxed);
		}

		// the walk's lists let go, so no scene part is held past it
		inline void Forget() noexcept
		{
			gSavedRoots.clear();
			gRoots.clear();
			gChain.clear();
		}

		// the light's root list as it was
		inline void PutBack(RE::BSShadowLight* a_light)
		{
			auto& list = a_light->GetRuntimeData().sceneAccumArray;
			list.clear();
			for (const auto& root : gSavedRoots) {
				list.push_back(root);
			}
		}

		// BSShadowLight::Accumulate on the omni shadow light; a walk handed its own culling scene is left alone
		struct Walk
		{
			static void thunk(RE::BSShadowLight* a_this, std::uint32_t& a_count, std::uint32_t a_channel, RE::NiAVObject* a_cullingScene)
			{
				// one walk at a time uses the lists above: a walk begun inside another is left as the game makes it
				static bool walking = false;
				const Parts parts = a_cullingScene || walking ? Parts{} : gAsk(static_cast<const RE::BSLight*>(a_this));
				if (!parts[0] && !parts[1]) {
					return func(a_this, a_count, a_channel, a_cullingScene);
				}
				walking = true;
				bool swapped = false;
				Safely([a_this, &parts, &swapped]() { Leave(a_this, parts, swapped); });
				func(a_this, a_count, a_channel, a_cullingScene);
				if (swapped) {
					Safely([a_this]() { PutBack(a_this); });
				}
				Forget();
				walking = false;
			}

			static inline REL::Relocation<decltype(thunk)> func;
		};
	}

	// the whole 3D of the reference a light of the mod hangs under (a creature's body, a gem), none when it hangs under no reference
	[[nodiscard]] inline Parts OwnerOf(const RE::NiAVObject* a_light)
	{
		for (const auto* at = a_light ? a_light->parent : nullptr; at; at = at->parent) {
			if (auto* owner = at->GetUserData()) {
				return { RE::NiPointer<RE::NiAVObject>(owner->Get3D()), {} };
			}
		}
		return {};
	}

	// a slot of the omni shadow light's table is hooked while the loading screen draws its own shadow light on another thread: the game's function is
	// known before ours stands in the slot, or that thread calls nothing at all (crash-2026-12-28-07-53-24, Walk's func still 0)
	template <class Hook>
	void HookSlot(std::size_t a_slot)
	{
		REL::Relocation<std::uintptr_t> table{ RE::VTABLE_BSShadowParabolicLight[0] };
		Hook::func = reinterpret_cast<const std::uintptr_t*>(table.address())[a_slot];
		table.write_vfunc(a_slot, Hook::thunk);
	}

	// the walk's hook, once at load
	inline void Install(Ask a_ask)
	{
		if (REL::Module::IsVR()) {
			SKSE::log::info("shadows: a glowing thing stays in its own light's shadow on VR (its shadow walk was not read)");
			return;
		}
		Detail::gAsk = a_ask;
		HookSlot<Detail::Walk>(0x9);
		SKSE::log::info("shadows: a glowing thing is left out of its own light's shadow (the omni shadow light's Accumulate)");
	}
}
