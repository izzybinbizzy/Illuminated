// HerShadow.cpp - the light of the player's hands and of what they hold casts one shadow through one torch style shadow light (the
// shared HandMerge.h), on every lighting. With Light Placer and a shader mod that gives many lights shadows of their own, that casts
// the other spell lights itself, from our Light Placer rows marked Shadow; the hand and weapon rows are plain there.
// A glowing weapon's light sits at the middle of the weapon, not in the fist at its grip: Light Placer 5.2.0 places our rows' lights
// so itself (CenterOnBounds), and the record route's own light is moved here (PlaceWeaponGlows).

#include "ArrowLanded.h"
#include "Plugin.h"
#include "GroundConfig.h"
#include "HandMerge.h"
#include "StrayLights.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string_view>
#include <vector>

namespace Plugin
{
	namespace
	{
		// the record route's own weapon and staff light (ArtLights.cpp)
		constexpr std::string_view kArtLightName = "IlluminatedArtLight";

		// a light of ours at her hand or staff: Light Placer's lights from our files, the ground twin, the record route's art light
		[[nodiscard]] bool HerOwnLight(RE::NiPointLight* a_light)
		{
			const char* name = a_light->name.c_str();
			if (!name) {
				return false;
			}
			const std::string_view n{ name };
			return StrayLights::IsOurs(n) || n == Ground::kLightName || n == kArtLightName;
		}

		// a spell light for the spell carrier (HandMerge.h): its kind by the reference it hangs under. Ours are Light Placer's lights
		// from our files and every light the plugin names; one of ours under no reference lies on the ground (a rune's, a wall's)
		[[nodiscard]] std::uint32_t SpellKindOf(RE::NiPointLight* a_light)
		{
			const char*            name = a_light->name.c_str();
			const std::string_view n{ name ? name : "" };
			const bool             ours = StrayLights::IsOurs(n) || n.starts_with("Illuminated");
			auto*                  owner = HandMerge::OwnerByParents(a_light);
			if (!owner) {
				return ours ? HandMerge::kGround : 0;
			}
			return HandMerge::KindByOwner(a_light, owner, ours);
		}

		// a glow of ours on a person that the shader mod casts itself (a row marked Shadow)
		[[nodiscard]] bool CastGlow(RE::NiPointLight* a_light)
		{
			const char* name = a_light->name.c_str();
			return ShadowSystem() && name && StrayLights::IsOurs(name) && !RecordRoute() && (SpellKindOf(a_light) & HandMerge::kGlows) != 0;
		}

		// Light Placer may attach a weapon glow's light some frames after the draw or equip that started its shader
		constexpr int kGlowLooks = 60;

		std::mutex              gGlowLock;
		std::vector<RE::FormID> gGlowQueue;  // actors whose weapon changed, noted by the sinks
		std::atomic<bool>       gGlowQueued{ false };
		// main thread: each noted actor, the looks it has left, and which of its four places (two views x WEAPON / SHIELD) were placed
		struct GlowWatch
		{
			RE::FormID   id{ 0 };
			int          looks{ kGlowLooks };
			std::uint8_t placed{ 0 };
		};
		constexpr std::uint8_t kAllPlaces = 0b1111;
		std::vector<GlowWatch> gGlowWatch;

		// a weapon drawn or equipped: only its actor's id is noted here (any thread); the player update places the light
		class GlowSinks final :
			public RE::BSTEventSink<SKSE::ActionEvent>,
			public RE::BSTEventSink<RE::TESEquipEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const SKSE::ActionEvent* a_event, RE::BSTEventSource<SKSE::ActionEvent>*) override
			{
				using T = SKSE::ActionEvent::Type;
				if (a_event && a_event->actor && (a_event->type.get() == T::kBeginDraw || a_event->type.get() == T::kEndDraw)) {
					Note(a_event->actor->GetFormID());
				}
				return RE::BSEventNotifyControl::kContinue;
			}
			RE::BSEventNotifyControl ProcessEvent(const RE::TESEquipEvent* a_event, RE::BSTEventSource<RE::TESEquipEvent>*) override
			{
				if (a_event && a_event->actor) {
					Note(a_event->actor->GetFormID());
				}
				return RE::BSEventNotifyControl::kContinue;
			}

		private:
			static void Note(RE::FormID a_id) { NoteWeaponGlow(a_id); }
		};

		// the weapon's own mesh under its hand node: the biggest visible triangle shape at its drawn size, never the swirls'
		// particles or a hidden shape (a blood overlay, a swirl's emitter source scaled four times)
		[[nodiscard]] const RE::BSGeometry* WeaponModel(RE::NiAVObject* a_hand)
		{
			const RE::BSGeometry* model = nullptr;
			float                 biggest = 0.0f;
			RE::BSVisit::TraverseScenegraphGeometries(a_hand, [a_hand, &model, &biggest](RE::BSGeometry* a_geometry) {
				const auto type = a_geometry->GetType().get();
				if (type != RE::BSGeometry::Type::kTriShape && type != RE::BSGeometry::Type::kDynamicTriShape) {
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				float radius = a_geometry->modelBound.radius;
				for (const RE::NiAVObject* object = a_geometry; object && object != a_hand; object = object->parent) {
					if (object->GetAppCulled()) {
						return RE::BSVisit::BSVisitControl::kContinue;
					}
					radius *= object->local.scale;
				}
				if (radius > biggest) {
					model = a_geometry;
					biggest = radius;
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			return model;
		}

		// the mesh's own bound centre carried through its local transforms up to the hand node, then into the world: always valid,
		// where a fresh model's world bound may not be updated yet
		[[nodiscard]] RE::NiPoint3 CentreOf(const RE::BSGeometry& a_model, const RE::NiAVObject& a_hand)
		{
			RE::NiPoint3 point = a_model.modelBound.center;
			for (const RE::NiAVObject* object = &a_model; object && object != &a_hand; object = object->parent) {
				point = object->local * point;
			}
			return a_hand.world * point;
		}

		// the record route's weapon light goes to the middle of the weapon: the glow comes from the blade, and a light in the fist at the
		// grip throws the fingers' shadow across the floor. Light Placer 5.2.0 places our rows' lights there itself (CenterOnBounds,
		// lagen.center_switch). True when a light of ours was placed.
		bool PlaceGlowsUnder(RE::NiAVObject* a_hand)
		{
			const auto* model = a_hand ? WeaponModel(a_hand) : nullptr;
			if (!model || model->modelBound.radius <= 0.0f) {
				return false;
			}
			const auto centre = CentreOf(*model, *a_hand);
			bool       placed = false;
			RE::BSVisit::TraverseScenegraphLights(a_hand, [&centre, &placed](RE::NiPointLight* a_light) {
				// the record route's own weapon light (ArtLights.cpp, hung at the part's origin)
				const char* name = a_light->name.c_str();
				if (!a_light->parent || !name || std::string_view(name) != kArtLightName) {
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				if (OnItsPoint(a_light)) {
					placed = true;
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				a_light->local.translate = a_light->parent->world.Invert() * centre;
				a_light->world.translate = centre;
				placed = true;
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			return placed;
		}

		// each actor whose weapon changed, both of his models, for a few frames or until every place has its light; a place already
		// placed never ends the look for a light another place gets later. Armed by the game's draw and equip events, ending itself
		void PlaceWeaponGlows()
		{
			if (gGlowQueued.exchange(false, std::memory_order_relaxed)) {
				const std::lock_guard lock(gGlowLock);
				for (const auto id : gGlowQueue) {
					if (const auto it = std::ranges::find(gGlowWatch, id, &GlowWatch::id); it != gGlowWatch.end()) {
						*it = GlowWatch{ .id = id, .looks = kGlowLooks, .placed = 0 };
					} else {
						gGlowWatch.push_back(GlowWatch{ .id = id, .looks = kGlowLooks, .placed = 0 });
					}
				}
				gGlowQueue.clear();
			}
			if (gGlowWatch.empty()) {
				return;
			}
			std::erase_if(gGlowWatch, [](GlowWatch& a_watch) {
				auto*       actor = RE::TESForm::LookupByID<RE::Actor>(a_watch.id);
				const auto* state = actor ? actor->AsActorState() : nullptr;
				// a weapon put away hangs no glow on its hand nodes; its next draw notes it again
				if (!state || state->GetWeaponState() == RE::WEAPON_STATE::kSheathed) {
					return true;
				}
				std::uint8_t place = 1;
				for (const bool first : { false, true }) {
					auto* root = actor && actor->Is3DLoaded() ? actor->Get3D(first) : nullptr;
					for (const char* node : { "WEAPON", "SHIELD" }) {
						if (root && (a_watch.placed & place) == 0 && PlaceGlowsUnder(root->GetObjectByName(node))) {
							a_watch.placed |= place;
						}
						place = static_cast<std::uint8_t>(place << 1);
					}
				}
				return a_watch.placed == kAllPlaces || --a_watch.looks <= 0;
			});
		}
	}

	void WatchWeaponGlows()
	{
		// the record route's light on an arrow is the game's own, made from our record; one on an arrow whose record is not ours, or that
		// Light Placer hung there for another mod, stays
		ArrowLanded::Watch([](RE::NiPointLight* a_light, const RE::Projectile& a_arrow) {
			const std::string_view name(a_light->name.c_str() ? a_light->name.c_str() : "");
			const auto*            base = a_arrow.GetBaseObject();
			const auto*            kind = base ? base->As<RE::BGSProjectile>() : nullptr;
			return StrayLights::IsOurs(name) || (RecordRoute() && !name.starts_with("LP_Light[") && kind && OurRecord(kind->data.light));
		});
		HandMerge::gBodyGlow = CastGlow;
		HandMerge::gPlaced = [](const RE::NiLight* a_light) { return a_light->name.c_str() && StrayLights::IsOurs(a_light->name.c_str()); };
		static GlowSinks sinks;
		if (auto* actions = SKSE::GetActionEventSource()) {
			actions->AddEventSink(&sinks);
		}
		if (auto* events = RE::ScriptEventSourceHolder::GetSingleton()) {
			events->AddEventSink<RE::TESEquipEvent>(&sinks);
		}
	}

	// from the game's event sinks: out of memory, the note is lost and nothing leaves into the game
	void NoteWeaponGlow(RE::FormID a_id)
	{
		LightKit::Guarded("weapon glow note", [a_id]() {
			const std::lock_guard lock(gGlowLock);
			gGlowQueue.push_back(a_id);
			gGlowQueued.store(true, std::memory_order_relaxed);
		});
	}

	void PlaceHerShadow()
	{
		// the record route's weapon lights hang inside WEAPON / SHIELD at the part's origin; on Light Placer's route its own
		// CenterOnBounds places ours, so the noted actors are let go there
		if (RecordRoute()) {
			PlaceWeaponGlows();
		} else if (gGlowQueued.exchange(false, std::memory_order_relaxed)) {
			const std::lock_guard lock(gGlowLock);
			gGlowQueue.clear();
		}
		// after the weapon glows are placed, so a staff's light is carried from its place this frame
		static constexpr HandMerge::Mod mod{ .name = "IlluminatedShadowLight", .ours = HerOwnLight, .mark = nullptr, .spellKind = SpellKindOf };
		const bool                      off = LightsOff();
		HandMerge::gInverseSquare.store(InverseSquare(), std::memory_order_relaxed);
		HandMerge::gFlagWords.store(LightLimitFix(), std::memory_order_relaxed);
		// a shader mod with a shadow system of its own casts the spell lights marked Shadow in our Light Placer files itself, so no spell
		// carrier of ours stands beside it. The record route has no such rows
		const bool castThere = ShadowSystem() && !RecordRoute();
		HandMerge::Carry(mod, HandAndStaffShadows() && !off, off || castThere ? 0 : SpellShadowKinds());
	}

	void DropHerShadow()
	{
		HandMerge::Drop();
	}
}
