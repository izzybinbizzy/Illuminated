// Illuminated - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// The Brightness and Reach sliders. A Light Placer light that states no fade, radius or cutoff of its own takes them
// from its light record, and reads them each time it makes a light (Light Placer's LightData.cpp: GetFade, GetRadius,
// GetCutoff). So every light the configs name is an in-memory copy made here - one per light record, fade, radius and
// cutoff the configs used - and the sliders set those three on the copy. A copy is found by its editor ID, which Light
// Placer looks up when it reads its configs, after this runs. The copies are listed in the settings files ([light]
// blocks), written by lagen.py. Pass 0's own copies of the game's magic lights (LightSettings.cpp) and pass 4's spray
// lights (SprayLights.cpp) join the list too, so every light this mod makes follows the sliders.
//
// How the two sliders reach a light:
//   Brightness  the fade.
//   Reach       the radius - and, for an inverse-square light, the cutoff. Community Shaders works such a light's reach
// out from its fade and its cutoff alone (measured: the stated radius changed nothing, and a
//               brighter light reached further). The cutoff is the made-with one moved by LightKit::ReachCutoffFactor, which moves the
//               reach by Reach and holds it still while Brightness changes.
//               On ENB and Vanilla (Lighting.cpp) an inverse-square copy is made plain when it is made: no cutoff, the
//               reach it had drawn as a radius, and Reach moves that radius.
//
// A light that is already lit follows at once: on the frame a slider changes, every lit light that names one of our
// copies takes its copy's cutoff, and a steady light's fade moves by the change (Frame, on the main thread).
//
// A flickering light (`flicker=1`) is the one kind the record cannot carry: Light Placer writes its fade from the
// config's keys every frame, never from the record. Those lights are kept in a list, and each is scaled by Brightness
// straight after Light Placer wrote it - Light Placer does that in five places, most of them on the game's worker
// threads (traced), and each is wrapped here, after Light Placer's own hook:
//   a caster's update        the hands of every actor (the player's among them)
//   an effect's update       enchantment and hit effects (and, on a flesh spell under FleshFX, its hue: FleshLights.cpp)
//   an explosion's update    } SE/AE only: these three are calls inside game functions, at the places Light Placer
//   a hazard's update        } (powerof3/LightPlacer, Hooks/Update.cpp) hooks them. In VR these lights keep
//   a cell's animations      } their made-with strength.
// Light Placer skips a culled or distant light, so a value it did not rewrite is never scaled twice. Nothing in this
// part runs while Brightness is 100%, nor without Light Placer (the record route has no Light Placer light to scale).
// Besides: on the record route (Vanilla / ENB, or no Light Placer - RecordLights.cpp DecideRecordRoute) the hazard's update
// places a hazard's own light (PlaceHazardLight - the game never places a light hung on a model's root, measured on the
// burning-ground fires) and the explosion's update lifts an explosion's light off its root (LiftExplosionLight); on every
// route a spell's explosion and hazard take the art pick's hand color (TintUnder, TintHazard). In VR those wraps are not
// made, so there those fires keep the game's unplaced light.
// Every hook's own work runs inside LightKit::Guarded: no exception may leave into the game.
//
// The fading module (Fade*.cpp) scales some of the same lights by charge and magicka, in the same three places (the
// player's update, an effect's update, the cell's animations). Each place has ONE wrapper, here: Brightness first,
// then the fading module, always in that order. The two never take the other's write for a new value from Light
// Placer: the fading module reports every fade it writes (NoteFadeWrite - taken only when it started from a value this
// pass had scaled, or a light never scaled yet would look done), and a slider change tells it how far a
// steady light moved (Fade::Rebase). Lock order is always the fading module's lock, then gFlickerLock - never the
// other way round (Frame and DressVibrantBlade take Fade::Writing before gFlickerLock and tell it by Fade::RebaseHeld;
// ApplyHandBudget takes it before gBudgetLock and asks for a light's own fade by Fade::OwnFadeHeld).

#include "Plugin.h"
#include "Fade.h"
#include "StrangeRunes.h"
#include "HandMerge.h"
#include "StrayLights.h"
#include "VibrantLights.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace Plugin
{
	namespace
	{
		constexpr std::string_view kBrightness = "IlluminatedBrightness";
		constexpr std::string_view kReach = "IlluminatedReach";
		constexpr float            kLowestCutoff = 0.01f, kHighestCutoff = 1.0f;  // what Light Placer keeps a cutoff within
		constexpr std::uint32_t    kInverseSquare = LightKit::kRecordInverseSquare;

		std::atomic<bool>  gRefresh{ false };  // a setting changed: the passes again (RefreshLights)
		std::atomic<float> gBrightness{ 1.0f };
		// Brightness x each kind's own strength, by LightKind: what a copy of that kind takes (ApplyLightStrength)
		std::array<std::atomic<float>, kLightKinds> gKindScale{ 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
		std::atomic<bool>                           gScaled{ false };  // one of them is not 1: Light Placer's flickering lights are scaled as drawn

		[[nodiscard]] float KindScale(LightKind a_kind)
		{
			return gKindScale[static_cast<std::size_t>(a_kind)].load(std::memory_order_relaxed);
		}

		// a light budget
		constexpr std::string_view kHandLights = "IlluminatedHandLights";  // 0 everyone, 1 nearby, 2 + followers, 3 player only
		// "about forty paces" in game units: the advanced settings file's [Lights] NearbyDistance (gNearby, Plugin.h)
		std::atomic<int> gHandBudget{ 0 };  // the Hand lights for choice, read by every caster's update

		// the casting lights the budget put out, by the fade they had: the game sets a steady one's fade once, when the spell
		// is readied, so one left out keeps 0 until its caster is kept again (walks near) and it is given back. Keyed by its caster
		// (the actor's form id and the hand), never by the light's address alone: a light freed with its caster left an entry a new
		// light at the same address took for its own (the audit's I4). The light's address rides along only to tell whether the hand
		// still wears that light; one the game made anew has its own fade and the entry goes. One entry per caster and hand at most
		struct PutOutLight
		{
			const RE::NiLight* light{ nullptr };
			float              fade{ 0.0f };
		};
		[[nodiscard]] std::uint64_t BudgetKey(RE::FormID a_actor, RE::MagicSystem::CastingSource a_source) noexcept
		{
			return (static_cast<std::uint64_t>(a_actor) << 8) | static_cast<std::uint8_t>(a_source);
		}
		std::mutex                                     gBudgetLock;
		std::unordered_map<std::uint64_t, PutOutLight> gPutOut;
		std::unordered_map<std::uint64_t, PutOutLight> gPutOutParked;        // the old world's, while a save loads (ParkHandBudget)
		std::atomic<bool>                              gAnyPutOut{ false };  // gPutOut holds a light: the caster hook reads it without the lock

		void NotePutOut()  // under gBudgetLock, after every change of gPutOut
		{
			gAnyPutOut.store(!gPutOut.empty(), std::memory_order_relaxed);
		}

		// the light budget: a hand light the Hand lights for choice leaves out is put out after the game wrote it this frame.
		// only WITHOUT Light Placer (the record route), as its hover text says - with Light Placer the
		// game's casting light on a far caster's unpatched spell is left as the game makes it
		void ApplyHandBudget(RE::ActorMagicCaster* a_caster)
		{
			const int budget = gHandBudget.load(std::memory_order_relaxed);
			// everyone: only the lights put out before the choice moved are left to give back
			if ((budget == 0 && !gAnyPutOut.load(std::memory_order_relaxed)) || !a_caster || !RecordRoute()) {
				return;
			}
			auto* actor = a_caster->GetCasterAsActor();
			auto* light = a_caster->light ? a_caster->light->light.get() : nullptr;
			if (!actor || !light || actor->IsPlayerRef()) {
				return;
			}
			bool keep = budget == 0;
			if (budget == 1) {
				const auto* player = RE::PlayerCharacter::GetSingleton();
				const float nearby = gNearby.load(std::memory_order_relaxed);
				keep = player && actor->GetPosition().GetDistance(player->GetPosition()) <= nearby;
			} else if (budget == 2) {
				keep = actor->IsPlayerTeammate();
			}
			const auto key = BudgetKey(actor->GetFormID(), a_caster->GetCastingSource());
			// the fading lock, the turn, then gBudgetLock (LightKit.h's order); the first only to put a light out, which asks for its own fade
			std::unique_lock<std::mutex> fading;
			if (!keep) {
				fading = Fade::Writing();
			}
			const auto       turn = LightKit::Turn();
			auto&            fade = light->GetLightRuntimeData().fade;
			std::scoped_lock lock{ gBudgetLock };
			if (!keep) {
				if (fade > 0.0f) {
					// what the game or RecordFlicker gave it, never the fade the fading module scaled it to: given back, that would be scaled again
					gPutOut[key] = { light, Fade::OwnFadeHeld(netimmerse_cast<RE::NiPointLight*>(light), fade) };
				}
				fade = 0.0f;
			} else if (const auto it = gPutOut.find(key); it != gPutOut.end()) {
				// nobody wrote it since we put it out, and the hand still wears that light
				if (fade == 0.0f && it->second.light == light) {
					fade = it->second.fade;
				}
				gPutOut.erase(it);
			}
			NotePutOut();
		}

		// what a lit light of a config's copy needs, by the copy's editor ID. Written at data load and on the main thread.
		struct Lit
		{
			bool                   flicker{ false };
			float                  cutoff{ 0.0f };             // 0: not an inverse-square light
			LightKind              kind{ LightKind::kOther };  // the strength beside Brightness its lights take
			GroundElement::Element element{};                  // a ground spell's element: its [Ground Effects] strength
			OptionSet              options{};                  // the options' Strength sliders it answers to
			float                  optionNow{ 1.0f };          // their product as ApplyLightStrength last applied it
			float                  optionBefore{ 1.0f };       // and before a slider moved: a steady light's ratio (Frame)
		};
		Fade::StringMap<Lit> gLit;

		// the flickering lights lit now. The light is held, so its address is never another light's while it is listed.
		struct Flicker
		{
			RE::NiPointer<RE::NiPointLight> light;
			RE::FormID                      owner{ 0 };                 // the reference it hangs on
			const RE::TESObjectCELL*        cell{ nullptr };            // where that reference was when the light was found
			LightKind                       kind{ LightKind::kOther };  // its copy's: the strength it is scaled by
			GroundElement::Element          element{};                  // its copy's ground element
			const Lit*                      lit{ nullptr };             // its copy's entry: the option strengths applied
			float                           written{ -1.0f };           // what the light held after our last write
		};
		std::unordered_map<const RE::NiPointLight*, Flicker> gFlickers;
		// the same lights by owner and by cell, so a caster's or a cell's update scales only its own (it runs for every caster
		// every frame); a light joins them when it is listed, and they are remade only when lights leave the list
		std::unordered_map<RE::FormID, std::vector<Flicker*>>               gByOwner;
		std::unordered_map<const RE::TESObjectCELL*, std::vector<Flicker*>> gByCell;
		std::mutex                                                          gFlickerLock;

		// gFlickerLock is held by every caller. A map node never moves, so the pointers stay good until the entry goes.
		void Index(Flicker& a_flicker)
		{
			gByOwner[a_flicker.owner].push_back(&a_flicker);
			gByCell[a_flicker.cell].push_back(&a_flicker);
		}

		void Reindex()
		{
			gByOwner.clear();
			gByCell.clear();
			for (auto& flicker : gFlickers | std::views::values) {
				Index(flicker);
			}
		}

		// Light Placer names a light "LP_Light[<config>|<light record's editor ID>]...". Read with no allocation: a prefix
		// test turns away every other light, and the editor ID is looked up as a view (a cache by the light's address
		// would still need a lookup per light, and a check that the address is the same light)
		const Lit* LitOf(const RE::NiPointLight& a_light)
		{
			const std::string_view name = a_light.name.c_str();
			if (!name.starts_with("LP_Light[")) {
				return nullptr;
			}
			const auto bar = name.find('|');
			const auto end = bar == std::string_view::npos ? bar : name.find(']', bar);
			if (end == std::string_view::npos) {
				return nullptr;
			}
			const auto it = gLit.find(name.substr(bar + 1, end - bar - 1));
			return it == gLit.end() ? nullptr : &it->second;
		}

		const RE::TESObjectREFR* OwnerOf(const RE::NiAVObject* a_object)
		{
			for (; a_object; a_object = a_object->parent) {
				if (const auto* ref = a_object->GetUserData()) {
					return ref;
				}
			}
			return nullptr;
		}

		// the actor a weapon enchantment's effect is on, read off its controller by vtable (no RTTI cast on every effect, and no
		// handle off the main thread); nullptr for any other effect
		const RE::WeaponEnchantmentController* WeaponOf(const RE::ReferenceEffectController* a_ctrl)
		{
			if (!a_ctrl) {
				return nullptr;
			}
			static const REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_WeaponEnchantmentController[0] };
			std::uintptr_t                               first = 0;
			std::memcpy(&first, static_cast<const void*>(a_ctrl), sizeof(first));
			return first == vtbl.address() ? static_cast<const RE::WeaponEnchantmentController*>(a_ctrl) : nullptr;
		}

		const RE::TESObjectREFR* WeaponTargetOf(const RE::ReferenceEffectController* a_ctrl)
		{
			const auto* weapon = WeaponOf(a_ctrl);
			return weapon ? weapon->target : nullptr;
		}

		// gFlickerLock is held by every caller
		void Scale(Flicker& a_flicker)
		{
			if (HandMerge::Holds(a_flicker.light.get())) {
				return;  // dark for the shadow carrier: that 0 is no value of Light Placer's
			}
			auto& fade = a_flicker.light->GetLightRuntimeData().fade;
			if (fade != a_flicker.written) {
				// this frame's own value from Light Placer; a ground spell's element strength too
				fade *= KindScale(a_flicker.kind) * (a_flicker.kind == LightKind::kGround ? GroundElement::StrengthOf(a_flicker.element) : 1.0f) *
				        (a_flicker.lit ? a_flicker.lit->optionNow : 1.0f);
			}
			a_flicker.written = fade;
		}

		// every use is about Light Placer's own lights: none without it
		bool Scaling()
		{
			return gScaled.load(std::memory_order_relaxed) && !RecordRoute();
		}

		// straight after Light Placer wrote the lights of one reference, or of one cell
		template <class Map, class Key>
		void ScaleIn(const Map& a_map, const Key& a_key)
		{
			const auto      turn = LightKit::Turn();
			std::lock_guard l{ gFlickerLock };
			if (const auto it = a_map.find(a_key); it != a_map.end()) {
				for (auto* flicker : it->second) {
					Scale(*flicker);
				}
			}
		}

		void ScaleOwned(const RE::TESObjectREFR* a_owner)
		{
			if (a_owner && Scaling()) {
				ScaleIn(gByOwner, a_owner->GetFormID());
			}
		}

		void ScaleCell(const RE::TESObjectCELL* a_cell)
		{
			if (a_cell && Scaling()) {
				ScaleIn(gByCell, a_cell);
			}
		}

		// an explosion's or a hazard's lights are found here as well, so even their first frame is at the slider's strength
		void ScaleUnder(RE::TESObjectREFR* a_owner)
		{
			auto* root = a_owner && Scaling() ? a_owner->Get3D() : nullptr;
			if (!root) {
				return;
			}
			const auto      turn = LightKit::Turn();
			std::lock_guard l{ gFlickerLock };
			RE::BSVisit::TraverseScenegraphLights(root, [&](RE::NiPointLight* a_light) {
				if (const auto* lit = a_light ? LitOf(*a_light) : nullptr; lit && lit->flicker) {
					auto [it, added] = gFlickers.try_emplace(a_light);
					if (added) {
						it->second = { RE::NiPointer<RE::NiPointLight>(a_light), a_owner->GetFormID(), a_owner->GetParentCell(), lit->kind, lit->element, lit };
						Index(it->second);
					}
					Scale(it->second);
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
		}

		// a steady light a slider moved: its fade now and the ratio it moved by, for the fading module
		struct Moved
		{
			RE::NiPointLight* light{ nullptr };
			float             now{ 0.0f };
			float             ratio{ 1.0f };
		};
		// each kind's scale now over before, by LightKind and ground element (a ground light also takes its element's strength)
		using KindRatios = std::array<std::array<float, GroundElement::kElements>, kLightKinds>;

		// what a steady light of this kind and element is scaled by now, as ApplyLightStrength writes its copy's fade
		[[nodiscard]] float ScaleOf(std::size_t a_kind, std::size_t a_element)
		{
			const float kind = gKindScale[a_kind].load(std::memory_order_relaxed);
			return static_cast<LightKind>(a_kind) == LightKind::kGround ? kind * GroundElement::gTune.strength[a_element].load(std::memory_order_relaxed) : kind;
		}

		// the main thread's look at the scene's lights: new flickering lights are listed; on the frame a slider changed
		// (each kind by its a_ratio) every lit light takes its copy's cutoff and a steady light's fade moves with it - those
		// go into a_moved, for the fading module to hear about once gFlickerLock is let go
		template <class List>
		void VisitList(const List& a_list, bool a_changed, const KindRatios& a_ratio, std::vector<Moved>& a_moved)
		{
			for (const auto& bsLight : a_list) {
				auto*      light = bsLight ? netimmerse_cast<RE::NiPointLight*>(bsLight->light.get()) : nullptr;
				const Lit* lit = light ? LitOf(*light) : nullptr;
				if (!lit) {
					continue;
				}
				auto& data = light->GetLightRuntimeData();
				if (a_changed && lit->cutoff > 0.0f) {
					LightKit::Isl::SetCutoff(light, lit->cutoff, kLowestCutoff, kHighestCutoff);  // where Light Placer put it
				}
				if (!lit->flicker) {
					// a light both lit and queued is scaled once (only on the frame a slider moved - a short list)
					if (a_changed && std::ranges::find(a_moved, light, &Moved::light) == a_moved.end()) {
						const float ratio = a_ratio[static_cast<std::size_t>(lit->kind)][static_cast<std::size_t>(lit->element)] *
						                    (lit->optionBefore > 0.0f ? lit->optionNow / lit->optionBefore : 1.0f);
						data.fade *= ratio;
						a_moved.push_back({ light, data.fade, ratio });
					}
				} else if (auto [it, added] = gFlickers.try_emplace(light); added) {
					const auto* owner = OwnerOf(light);
					it->second = { RE::NiPointer<RE::NiPointLight>(light), owner ? owner->GetFormID() : 0, owner ? owner->GetParentCell() : nullptr, lit->kind, lit->element, lit };
					Index(it->second);
				}
			}
		}

		// THE DYNAMIC LIGHTING SWITCH AT ONCE, not a second late.
		// Light Placer tests a light's conditions once a second (its PlacedLights.cpp, UpdateTimer(a_delta, 1.0f)), so the
		// switch showed up to a second late. On the frame the setting moves, each Dynamic Lighting light in the scene and its
		// steady twin - the light of the same config hanging at the same place, the k-th of each kind there by Light Placer's own
		// numbering (ConfigText.h) - are shown / hidden here the way Light Placer's next test will (SwapTwins); only what is drawn:
		// Light Placer's own verdict (the ambient red's top byte) is never written. Light Placer rewrites a light only when its
		// verdict changes, so a light shown here whose other conditions turned false first would stay shown; after
		// kHandBack seconds of game time (and once more a second later) every light touched here is given Light Placer's own
		// verdict back (HandBack) - a no-op where its test agreed. A place whose two kinds do not come in equal numbers, or a pair hidden for another reason, is left
		// to Light Placer's test.
		constexpr std::string_view                   kDynamicLighting = "IlluminatedDynamicLighting";
		constexpr float                              kHandBack = 1.5f;  // Light Placer tests each light once a second of its own update time
		constexpr float                              kHandBackAgain = 1.0f;
		int                                          gDynamicSeen = -1;  // the value the scene's lights were last swapped for; main thread only
		std::vector<RE::NiPointer<RE::NiPointLight>> gSwapped;           // shown or hidden ahead of Light Placer, held until handed back
		float                                        gSwapClock = 0.0f;

		[[nodiscard]] std::uint32_t HideBits(RE::NiPointLight& a_light)
		{
			return std::bit_cast<std::uint32_t>(a_light.GetLightRuntimeData().ambient.red);
		}

		// every light touched by the last swap drawn as Light Placer holds it (hidden while any of its hide bits is set). Light
		// Placer culls a light on its worker threads (bits, then the drawn state) while this runs on the main thread, so one
		// read here can meet the bits from just before its write: the lights are handed back a second time a second later
		// (kHandBackAgain), and only then let go
		void HandBack(bool a_letGo)
		{
			for (const auto& light : gSwapped) {
				if (const bool hidden = (HideBits(*light) & ConfigText::kHidden) != 0; light->GetAppCulled() != hidden) {
					hidden ? light->SetAppCulled(true) : LightKit::ShowAgain(light.get());
				}
			}
			if (a_letGo) {
				gSwapped.clear();
			}
		}

		// the player's update, on the main thread: the game's own time, so a paused game (a menu) waits too
		void TickSwapped(float a_delta)
		{
			if (gSwapped.empty()) {
				return;
			}
			const LightKit::Cost::Pass pass{ 5, "dynamic lighting swap" };
			const float                before = gSwapClock;
			gSwapClock += a_delta;
			if (before < kHandBack && gSwapClock >= kHandBack) {
				HandBack(false);
			} else if (gSwapClock >= kHandBack + kHandBackAgain) {
				HandBack(true);
			}
		}

		// where a light hangs, the same numbers for both twins: a light Light Placer counts as static (no position / rotation
		// controller, no offset - a Dynamic Lighting row has only color / fade controllers) at a zero point hangs straight on the
		// model's node; any other gets a node of its own at the row's point (point + offset - the same floats for both twins) under
		// the model's node (its LightData.cpp GetOrCreateNode)
		[[nodiscard]] std::string PlaceOf(const RE::NiPointLight& a_light)
		{
			const auto* parent = a_light.parent;
			const bool  made = std::string_view(parent->name.c_str()).starts_with("LP_Node[");
			const auto  at = made ? parent->local.translate : RE::NiPoint3{};
			return std::format("{}|{}|{}|{}", static_cast<const void*>(made ? parent->parent : parent), std::bit_cast<std::uint32_t>(at.x),
				std::bit_cast<std::uint32_t>(at.y), std::bit_cast<std::uint32_t>(at.z));
		}

		// A BLADE IN VIBRANT WEAPONS EAE'S ART (VibrantLights.h): Light Placer lights it by its enchantment's shader, with the row every
		// weapon of that enchantment has, so the Vibrant Weapons EAE option's strength goes onto that light here, after Light Placer and
		// the pass above wrote it; with the option off, or the add-on's own lights on that art, it is hidden.
		constexpr std::string_view kVibrantOption = "IlluminatedVibrantWeaponsEAE";
		constexpr std::string_view kVibrantStrength = "IlluminatedVibrantWeaponsEAEStrength";
		constexpr std::string_view kVibrantTheirs = "IlluminatedVibrantLights";

		// one such light and the strength it carries: a steady one is moved by the ratio when the slider moves, one Light Placer writes
		// every update takes it on each new value
		struct Blade
		{
			RE::NiPointer<RE::NiPointLight> light;
			float                           strength{ 1.0f };
			float                           written{ -1.0f };  // a flickering one: what it held after our last write
			bool                            hidden{ false };   // by us: the option off, or the add-on's own light on that art
		};
		std::unordered_map<const RE::NiPointLight*, Blade> gBlades;  // under gFlickerLock

		// where an enchantment's shader hangs its art and whether its lights there were found: the nodes are walked on the main thread alone,
		// where they change, and the effect's own update (a worker's) only writes the lights found. Light Placer may hang them a moment after
		// the shader starts, so a look that finds none is made again at a later update, kBladeLooks times at most
		struct BladeRoot
		{
			const RE::NiAVObject* root{ nullptr };  // its address alone, never read: held, it would keep its lights from ever being gone
			int                   looks{ 0 };
			bool                  asked{ false };  // a task is on its way
			bool                  found{ false };
		};
		constexpr int                                kBladeLooks = 30;
		std::unordered_map<std::uint32_t, BladeRoot> gBladeRoots;  // by effect ID, under gFlickerLock

		// this effect's own lights are named "LP_Light[<config>|<light>](<effect ID>)#<n>"
		[[nodiscard]] std::string BladeMark(std::uint32_t a_effect) { return std::format("]({})#", a_effect); }

		// a blade light only we hold (here, and as a flickering one above) is gone; under gFlickerLock
		bool BladeGone(const std::pair<const RE::NiPointLight* const, Blade>& a_blade)
		{
			return a_blade.second.light->GetRefCount() <= (gFlickers.contains(a_blade.first) ? 2u : 1u);
		}

		// an enchantment's shader leaves its weapon: the blade lights it had are let go here, the flickering note of each with it - two lists
		// held one, so neither would ever read it as gone. Light Placer takes them off the scene itself. Any thread
		void ForgetBlade(const RE::ShaderReferenceEffect* a_effect)
		{
			const auto         own = BladeMark(a_effect->effectID);
			std::vector<Blade> gone;  // let go after the lock
			std::lock_guard    l{ gFlickerLock };
			gBladeRoots.erase(a_effect->effectID);
			std::erase_if(gBlades, [&](auto& a_kv) {
				if (!std::string_view{ a_kv.second.light->name.c_str() }.contains(own)) {
					return false;
				}
				gone.push_back(std::move(a_kv.second));
				return true;
			});
		}

		// main thread, a task: the lights Light Placer hung for this effect, under its art's root and, for hers, under the third-person node of
		// the same name (where it hangs them in first person; anyone else's art hangs on the one body he has)
		void FindBladeLights(const RE::NiPointer<RE::NiAVObject>& a_root, std::uint32_t a_effect, bool a_hers)
		{
			const auto                                   own = BladeMark(a_effect);
			std::vector<RE::NiPointer<RE::NiPointLight>> found;
			const auto                                   note = [&](RE::NiPointLight* a_light) {
				if (a_light && std::string_view{ a_light->name.c_str() }.contains(own) && LitOf(*a_light)) {
					found.emplace_back(a_light);
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			};
			RE::BSVisit::TraverseScenegraphLights(a_root.get(), note);
			auto* player = a_hers ? RE::PlayerCharacter::GetSingleton() : nullptr;
			auto* body = player ? player->Get3D(false) : nullptr;
			if (auto* same = body ? body->GetObjectByName(a_root->name) : nullptr; same && same != a_root.get()) {
				RE::BSVisit::TraverseScenegraphLights(same, note);
			}
			std::lock_guard l{ gFlickerLock };
			const auto      it = gBladeRoots.find(a_effect);
			if (it == gBladeRoots.end()) {
				return;  // the shader left its weapon meanwhile
			}
			it->second.asked = false;
			if (it->second.root != a_root.get()) {
				return;  // it moved to another skeleton (first person, third person): its next update asks for that one
			}
			it->second.found = !found.empty();
			for (const auto& light : found) {
				gBlades.try_emplace(light.get()).first->second.light = light;
			}
		}

		// a look that found nothing to run on, or failed part way: the effect's next update may ask again
		void BladeLookFailed(std::uint32_t a_effect)
		{
			std::lock_guard l{ gFlickerLock };
			if (const auto it = gBladeRoots.find(a_effect); it != gBladeRoots.end()) {
				it->second.asked = false;
			}
		}

		void DressVibrantBlade(RE::ShaderReferenceEffect* a_effect)
		{
			const auto* weapon = RecordRoute() ? nullptr : WeaponOf(a_effect->controller);
			if (!VibrantLights::OnBlade(weapon)) {
				return;
			}
			const bool         theirs = VibrantLights::Loaded() && SettingValue(kVibrantTheirs, 0) != 0;
			const bool         out = theirs || SettingValue(kVibrantOption, 1) == 0;
			const float        strength = static_cast<float>((std::max)(SettingValue(kVibrantStrength, 100), 1)) / 100.0f;
			const auto         own = BladeMark(a_effect->effectID);
			std::vector<Moved> moved;
			const auto         dress = [&](Blade& blade) {
				auto* const a_light = blade.light.get();
				const auto* lit = LitOf(*a_light);
				if (!lit) {
					return;
				}
				if (out) {
					blade.hidden = true;
					a_light->SetAppCulled(true);
				} else if (std::exchange(blade.hidden, false) && (HideBits(*a_light) & ConfigText::kHidden) == 0) {
					LightKit::ShowAgain(a_light);  // as Light Placer holds it
				}
				if (a_light->GetAppCulled()) {
					return;
				}
				auto& fade = a_light->GetLightRuntimeData().fade;
				if (lit->flicker) {
					if (fade != blade.written) {
						const float before = fade;
						fade *= strength;
						if (const auto f = gFlickers.find(a_light); f != gFlickers.end() && f->second.written == before) {
							f->second.written = fade;
						}
					}
					blade.written = fade;
				} else if (blade.strength != strength) {
					const float ratio = strength / blade.strength;
					fade *= ratio;
					moved.push_back({ a_light, fade, ratio });
				}
				blade.strength = strength;
				// the cutoff moves with the strength, so the reach holds, as for every strength slider
				if (lit->cutoff > 0.0f) {
					if (const float cutoff = std::clamp(lit->cutoff * strength, kLowestCutoff, kHighestCutoff); LightKit::Isl::Cutoff(a_light) != cutoff) {
						LightKit::Isl::SetCutoff(a_light, cutoff, kLowestCutoff, kHighestCutoff);
					}
				}
			};
			const RE::NiPointer<RE::NiAVObject> root(a_effect->GetAttachRoot());
			if (!root) {
				return;
			}
			bool ask = false;
			{
				const auto      fading = Fade::Writing();  // before the turn, and that before gFlickerLock (LightKit.h's order)
				const auto      turn = LightKit::Turn();
				std::lock_guard l{ gFlickerLock };
				std::erase_if(gBlades, BladeGone);
				bool any = false;
				for (auto& blade : gBlades | std::views::values) {
					if (std::string_view{ blade.light->name.c_str() }.contains(own)) {
						any = true;
						dress(blade);
					}
				}
				for (const auto& m : moved) {
					Fade::RebaseHeld(m.light, m.ratio, m.now);
				}
				auto& at = gBladeRoots[a_effect->effectID];
				if (at.root != root.get() || (at.found && !any)) {
					// another skeleton's node (first person, third person), or every light found is gone
					at.root = root.get();
					at.looks = 0;
					at.found = false;
				}
				if (!at.found && !at.asked && at.looks < kBladeLooks) {
					at.asked = ask = true;
					++at.looks;
				}
			}
			if (!ask) {
				return;
			}
			const auto id = a_effect->effectID;
			bool       queued = false;
			LightKit::Guarded("blade lights asked for", [&]() {
				if (const auto* tasks = SKSE::GetTaskInterface()) {
					tasks->AddTask([root, id, hers = weapon->target && weapon->target->IsPlayerRef()]() {
						bool looked = false;
						LightKit::Guarded("blade lights found", [&]() {
							FindBladeLights(root, id, hers);
							looked = true;
						});
						if (!looked) {
							BladeLookFailed(id);
						}
					});
					queued = true;
				}
			});
			if (!queued) {
				BladeLookFailed(id);
			}
		}

		// on the main thread, on the frame a setting changed
		void SwapDynamicTwins()
		{
			const int now = SettingValue(kDynamicLighting, 1);
			const int before = std::exchange(gDynamicSeen, now);
			auto*     scene = LightKit::Scene();
			if (before < 0 || before == now || RecordRoute() || !scene) {
				return;
			}
			HandBack(true);                                                             // a switch back within the window: the last one's lights as Light Placer holds them first
			using Numbered = std::vector<std::pair<std::uint32_t, RE::NiPointLight*>>;  // Light Placer's number, the light
			struct Place
			{
				Numbered dynamic;
				Numbered steady;
			};
			std::unordered_map<std::string, Place> places;  // by config and place
			std::unordered_set<RE::NiPointLight*>  seen;    // a light both lit and queued is counted once
			std::size_t                            left = 0;
			const auto                             look = [&](const auto& a_list) {
				for (const auto& bsLight : a_list) {
					auto*      light = bsLight ? netimmerse_cast<RE::NiPointLight*>(bsLight->light.get()) : nullptr;
					const auto name = light && light->parent ? ConfigText::LightPlacerKey(light->name.c_str()) : std::string_view{};
					if (name.empty() || !seen.insert(light).second) {
						continue;
					}
					const auto key = ConfigText::TwinKey(name);
					const auto twin = DynamicTwinOf(key);
					const auto number = ConfigText::LightPlacerIndex(light->name.c_str());
					if (twin == ConfigText::Twin::kNeither) {
						continue;
					}
					if (!number) {
						left += twin == ConfigText::Twin::kDynamic ? 1 : 0;
						continue;
					}
					auto& p = places[std::string(std::string_view(key).substr(0, key.find('|'))) + '|' + PlaceOf(*light)];
					(twin == ConfigText::Twin::kDynamic ? p.dynamic : p.steady).emplace_back(*number, light);
				}
			};
			const auto& lists = scene->GetRuntimeData();
			look(lists.activeLights);
			look(lists.activeShadowLights);  // a shadow caster (Open Shaders' Promote, the shadow download) sits here instead
			look(QueuedLights(scene));
			const bool  on = now != 0;
			std::size_t swapped = 0;
			const auto  draw = [](RE::NiPointLight& a_light, std::uint32_t a_bits) {
				const bool hidden = (a_bits & ConfigText::kHidden) != 0;
				if (a_light.GetAppCulled() != hidden) {
					hidden ? a_light.SetAppCulled(true) : LightKit::ShowAgain(&a_light);
					gSwapped.emplace_back(&a_light);
				}
			};
			for (auto& p : places | std::views::values) {
				if (p.dynamic.size() != p.steady.size()) {
					left += p.dynamic.size();
					continue;
				}
				std::ranges::sort(p.dynamic);
				std::ranges::sort(p.steady);
				for (std::size_t k = 0; k < p.dynamic.size(); ++k) {
					auto&      dynamic = *p.dynamic[k].second;
					auto&      steady = *p.steady[k].second;
					const auto next = ConfigText::SwapTwins({ HideBits(dynamic), HideBits(steady) }, on);
					if (!next) {
						++left;
						continue;
					}
					draw(dynamic, next->dynamic);
					draw(steady, next->steady);
					++swapped;
				}
			}
			gSwapClock = 0.0f;
			SKSE::log::info(
				"[DYNAMIC-SWITCH] Dynamic Lighting {}: {} light pair(s) at once ({} light(s) drawn ahead of Light Placer), {} "
				"dynamic light(s) left to its next test",
				on ? "on" : "off", swapped, gSwapped.size(), left);
		}

		// once a frame, on the main thread
		void Frame()
		{
			if (!gRefresh.load(std::memory_order_relaxed) && !StreamLightsAwake() && !Scaling()) {
				return;
			}
			const LightKit::Cost::Pass pass{ 4, "frame (light copies)" };
			const bool                 changed = gRefresh.exchange(false);
			KindRatios                 before{};
			for (std::size_t k = 0; k < before.size(); ++k) {
				for (std::size_t e = 0; e < before[k].size(); ++e) {
					before[k][e] = ScaleOf(k, e);
				}
			}
			if (changed) {
				// each copy's option strengths as applied before this change: VisitList moves a steady light by now over before
				for (auto& lit : gLit | std::views::values) {
					lit.optionBefore = lit.optionNow;
				}
				RefreshLights();
				ApplyWardLook();     // the Ward look pick: the next ward raised wears it
				SwapDynamicTwins();  // the Dynamic Lighting switch shows now, not at Light Placer's next test
			}
			StreamLightsFrame();
			auto* scene = LightKit::Scene();
			if (!scene || (!changed && !Scaling())) {
				return;
			}
			const auto& lights = scene->GetRuntimeData();
			KindRatios  ratio{};
			for (std::size_t k = 0; k < ratio.size(); ++k) {
				for (std::size_t e = 0; e < ratio[k].size(); ++e) {
					ratio[k][e] = before[k][e] > 0.0f ? ScaleOf(k, e) / before[k][e] : 1.0f;
				}
			}
			std::vector<Moved> moved;
			// copied under the game's queue lock BEFORE the turn: inside a turn nothing waits on a game lock (LightKit.h)
			const auto queued = QueuedLights(scene);
			{
				const auto      fading = Fade::Writing();  // before the turn (LightKit.h's order), so the hand pass reads no light moved and not yet rebased
				const auto      turn = LightKit::Turn();
				std::lock_guard l{ gFlickerLock };
				VisitList(lights.activeLights, changed, ratio, moved);
				VisitList(lights.activeShadowLights, changed, ratio, moved);  // a shadow caster sits here instead
				VisitList(queued, changed, ratio, moved);                     // added before the next draw
				std::erase_if(gBlades, BladeGone);
				if (!Scaling()) {
					gFlickers.clear();  // Light Placer's own values stand from here on
					Reindex();
				} else if (std::erase_if(gFlickers, [](const auto& a_kv) { return a_kv.second.light->GetRefCount() <= 1; }) > 0) {  // only we hold it: gone
					Reindex();                                                                                                      // the gone entries' pointers leave the two maps
				}
				for (const auto& m : moved) {
					Fade::RebaseHeld(m.light, m.ratio, m.now);  // the scene's lists hold each light, so it is alive this frame
				}
			}
		}

		// ------------------------------------------------------------------ the hooks
		// All installed at data load, long after Light Placer installed its own at plugin load, so each wraps Light
		// Placer's: ours runs after it, on the values it just wrote. The fading module's work in the same places is
		// called from here, after Brightness (the header has why).
		// an art starting on anything (Light Placer's Init way - powerof3, GPL-3.0, used with his permission): the art lights
		// (ArtLights.cpp) and the flesh roots (FleshLights.cpp) hear of a new effect here. Any thread: flags only, never the effect kept
		template <class T>
		struct ArtInit
		{
			// the game acts on what Init returns, though CommonLib declares it void: a thunk that loses it drops the effect
			static bool thunk(T* a_this)
			{
				const bool started = func(a_this);
				NoteArtLook();
				if (StrangeRunes::Yielding().load(std::memory_order_relaxed)) {
					Fade::WakeHands();  // a rune's art starts with its light: the hands' pass looks whose hand it is
				}
				if constexpr (std::is_same_v<T, RE::ShaderReferenceEffect>) {
					NoteFleshStarted(a_this);
				}
				return started;
			}
			static inline REL::Relocation<decltype(thunk)> func;
			static void                                    Install()
			{
				func = REL::Relocation<std::uintptr_t>(T::VTABLE[0]).write_vfunc(0x36, thunk);  // ReferenceEffect::Init
			}
		};

		// an effect coming back from its cell's suspension is not started again, and one that ends lets go of its noted lights
		template <class T>
		struct ArtResume
		{
			static void thunk(T* a_this)
			{
				func(a_this);
				NoteArtLook();
				if constexpr (std::is_same_v<T, RE::ShaderReferenceEffect>) {
					NoteFleshStarted(a_this);
				}
			}
			static inline REL::Relocation<decltype(thunk)> func;
			static void                                    Install()
			{
				func = REL::Relocation<std::uintptr_t>(T::VTABLE[0]).write_vfunc(0x38, thunk);  // ReferenceEffect::Resume
			}
		};

		// an effect leaving the game's list (the exe's 41463 detaches a finished one the same frame): the art lights walk again, so the
		// lit list between walks only ever names effects still in the game's list (ArtLights.cpp TickArtLights)
		template <class T>
		struct ArtDetach
		{
			static void thunk(T* a_this)
			{
				if constexpr (std::is_same_v<T, RE::ShaderReferenceEffect>) {
					NoteFleshStarted(a_this);
					// the fading module puts a dimmed glow back while the effect is whole, and keeps no note of it past here
					LightKit::Guarded("fading: effect shader detach", [a_this]() { Fade::BeforeShaderDetach(a_this); });
					LightKit::Guarded("blade lights let go", [a_this]() { ForgetBlade(a_this); });
				}
				NoteArtLook();  // a shader taken off the game's list by this call is never marked finished: its body light goes at the walk
				func(a_this);
			}
			static inline REL::Relocation<decltype(thunk)> func;
			static void                                    Install()
			{
				func = REL::Relocation<std::uintptr_t>(T::VTABLE[0]).write_vfunc(0x27, thunk);  // BSTempEffect::Detach
			}
		};

		struct PlayerUpdate
		{
			static void thunk(RE::PlayerCharacter* a_this, float a_delta)
			{
				// her hand lights darkened for the shadow carriers (HerShadow.cpp) back to their own values before anything of this frame reads them
				if (!HandMerge::gWritten.empty()) {
					LightKit::Guarded("her hands merged, taken back", []() { HandMerge::TakeBack(); });
				}
				func(a_this, a_delta);
				LightKit::Guarded("player update", [a_delta]() {
					// each pass times itself after its own early return (LightKit::Cost::Pass)
					Frame();
					TickSwapped(a_delta);  // the Dynamic Lighting swap's lights back to Light Placer's own verdict
					TakeBodyNotes();       // the bodies that came or went on the game's loader threads (Events.cpp)
					ReadyOldHands();       // hands readied before a light switch moved, only after ApplyCastingLights asked
					if (RecordRoute()) {
						RefreshDrawn();
					}
					TickArtLights();     // before the fading module, which finds and fades them on the weapons (ArtLights.cpp)
					TickSheathedGlow();  // the Flame Thrall's glow while put away, only after an equip, a draw or a setting (SheathedGlow.cpp)
					if (!RecordRoute()) {
						NoteFleshRoots();  // for the flesh spells' Light Placer lights, recolored on the worker threads (FleshLights.cpp)
					}
					Fade::UpdateHands(a_delta);
					TickGroundLights();    // the hand lights' numbers of this frame are written (GroundLights.cpp)
					PlaceHerShadow();      // after every writer of her hand lights: their shadow carried by lights of ours (HerShadow.cpp)
					TickBurningBanners();  // a banner the game said started or stopped burning (BurningBanners.cpp)
					TickGroundWeapons();   // a glowing weapon in the world whose 3D came or went (GroundWeapons.cpp)
					LightKit::Cost::FrameEnd();
				});
			}
			static inline REL::Relocation<decltype(thunk)> func;
			static void                                    Install()
			{
				REL::Relocation<std::uintptr_t> vtbl{ RE::PlayerCharacter::VTABLE[0] };
				func = vtbl.write_vfunc(REL::Relocate(0xAD, 0xAD, 0xAF), thunk);  // Actor::Update
			}
		};

		struct CasterUpdate
		{
			static void thunk(RE::ActorMagicCaster* a_this, float a_delta)
			{
				func(a_this, a_delta);
				// a caster with no light and no casting art has nothing of ours on it: every caster in the loaded world comes through here
				if (!a_this->light && a_this->flags.none(RE::ActorMagicCaster::Flags::kCastingArtAttached)) {
					return;
				}
				LightKit::Guarded("caster update", [a_this]() {
					{
						auto* actor = a_this->GetCasterAsActor();
						ScaleOwned(actor);
						RecordFlicker(a_this);  // without Light Placer: the hand light's flicker (RecordLights.cpp), before the fading module scales it
						ApplyHandBudget(a_this);
						Fade::AfterCaster(a_this);  // Lights by Item over Light Placer's animation of the casting lights
					}
					if (!RecordRoute()) {
						TintWardHands(a_this);
					}
				});
			}
			static inline REL::Relocation<decltype(thunk)> func;
			static void                                    Install()
			{
				REL::Relocation<std::uintptr_t> vtbl{ RE::ActorMagicCaster::VTABLE[0] };
				func = vtbl.write_vfunc(REL::Relocate(0x1D, 0x1D, 0x1F), thunk);  // MagicCaster::Update
			}
		};

		template <class T>
		struct EffectUpdate
		{
			// no handle off the main thread: a weapon enchantment's owner is its controller's plain target (in first person
			// its art hangs in the first-person skeleton, which names no reference), anything else's is found by its 3D
			[[nodiscard]] static const RE::TESObjectREFR* Owner(T* a_this)
			{
				const RE::TESObjectREFR* owner = WeaponTargetOf(a_this->controller);
				return owner ? owner : OwnerOf(a_this->Get3D());
			}

			static void thunk(T* a_this)
			{
				// a light the shadow carrier holds is Light Placer's again for this update
				const HandMerge::Lend lend{ HandMerge::gHolding.load(std::memory_order_relaxed) ? Owner(a_this) : nullptr };
				func(a_this);
				// every effect in the loaded world comes through here, so the common case returns at once: nothing a slider moved, nothing
				// the fading module wants and no flesh spell noted (Scaling is false on the record route, where nothing rewrites a light here)
				constexpr bool shader = std::is_same_v<T, RE::ShaderReferenceEffect>;
				const bool     vibrant = shader && !VibrantLights::Arts().empty() && VibrantLights::OnBlade(WeaponOf(a_this->controller));
				if (!Scaling() && !Fade::EffectsWanted() && !(shader && !RecordRoute() && FleshNoted()) && !vibrant) {
					return;
				}
				LightKit::Guarded("effect update", [a_this]() {
					if (Scaling()) {
						ScaleOwned(Owner(a_this));
					}
					if constexpr (shader) {
						DressVibrantBlade(a_this);
					}
					if constexpr (shader) {
						if (!RecordRoute() && FleshNoted()) {
							const auto      turn = LightKit::Turn();  // before gFlickerLock (LightKit.h's order)
							std::lock_guard l{ gFlickerLock };        // the slider pass writes the same fade
							FleshLightPlacer(a_this);                 // a flesh spell under FleshFX: Light Placer's light just written takes its hue
						}
					}
					Fade::AfterReferenceEffect(a_this, std::is_same_v<T, RE::ModelReferenceEffect>);  // an art model, not a shader's actor
				});
			}
			static inline REL::Relocation<decltype(thunk)> func;
			static void                                    Install()
			{
				REL::Relocation<std::uintptr_t> vtbl{ T::VTABLE[0] };
				func = vtbl.write_vfunc(0x3B, thunk);  // ReferenceEffect::UpdatePosition
			}
		};

		// a 5-byte call inside a game function, wrapped where it stands; left alone if the call is not there
		template <class Thunk>
		void WrapCall(REL::Relocation<std::uintptr_t> a_site, std::string_view a_what, std::string_view a_lost)
		{
			if (a_site.address() == 0 || !LightKit::IsCallAt(a_site.address())) {
				SKSE::log::warn("{}: the expected call is not there (another plugin rewrote it?); {}", a_what, a_lost);
				return;
			}
			// trampoline sites: 5 (explosion update, hazard update, cell animations, an explosion's and a hazard's light call)
			Thunk::func = SKSE::GetTrampoline().write_call<5>(a_site.address(), Thunk::thunk);
		}

		// the explosions a magic effect sets off, itself or through its projectile: a creature's death or attack explosion is not one
		[[nodiscard]] bool SpellExplosion(const RE::BGSExplosion* a_expl)
		{
			static const auto spells = [] {
				std::unordered_set<const RE::BGSExplosion*> out;
				for (const auto* mgef : LightKit::FormsOf<RE::EffectSetting>()) {
					if (!mgef) {
						continue;
					}
					out.insert(mgef->data.explosion);
					if (const auto* proj = mgef->data.projectileBase) {
						out.insert(proj->data.explosionType);
					}
				}
				out.erase(nullptr);
				return out;
			}();
			return spells.contains(a_expl);
		}

		// the element of a form wearing the game's own art, Family::kNone for any other; atronach and wraith models are left
		// alone (their lights belong to the elementals' own mods)
		[[nodiscard]] Family ArtFamily(const RE::TESForm* a_form, const char* a_model, bool a_hazard = false)
		{
			if (!a_model || !*a_model) {
				return Family::kNone;
			}
			const auto model = NormalPath(a_model);
			const auto file = std::string_view(model).substr(model.find_last_of('\\') + 1);
			if (!VanillaArtModel(model, a_hazard) || file.contains("atronach") || file.contains("wraith")) {
				return Family::kNone;
			}
			// the game keeps no editor ID for an explosion or a hazard, so the model's file name tells the element when the ID is gone
			const auto family = FamilyOf(EditorID(a_form), true);
			return family != Family::kNone ? family : FamilyOf(file, true);
		}

		[[nodiscard]] Family ExplosionFamily(const RE::BGSExplosion* a_expl)
		{
			// a record our rows blacklist is Creatures' (its death bursts): its light is never tinted by our art pick - unless a row on its
			// own model still lights it (only what every row on the model leaves out stays out, as EffectLights.cpp reads it)
			const auto& cov = LastCoverage();
			const auto  id = a_expl->GetFormID();
			if (cov.leftOut.contains(id)) {
				const auto it = cov.blackByModel.find(NormalPath(a_expl->GetModel() ? a_expl->GetModel() : ""));
				if (it == cov.blackByModel.end() || it->second.contains(id)) {
					return Family::kNone;
				}
			}
			return SpellExplosion(a_expl) ? ArtFamily(a_expl, a_expl->GetModel()) : Family::kNone;
		}

		[[nodiscard]] RE::Color ByteColor(const RE::NiColor& a_c)
		{
			const auto byte = [](float a_v) { return static_cast<std::uint8_t>(std::lround(std::clamp(a_v, 0.0f, 1.0f) * 255.0f)); };
			return RE::Color(byte(a_c.red), byte(a_c.green), byte(a_c.blue), 255);
		}

		// every light under a_root in a_color; how many
		std::size_t PaintLightsUnder(RE::NiAVObject* a_root, const RE::Color& a_color)
		{
			const RE::NiColor diffuse{ a_color.red / 255.0f, a_color.green / 255.0f, a_color.blue / 255.0f };
			std::size_t       painted = 0;
			const auto        turn = LightKit::Turn();
			if (a_root) {
				RE::BSVisit::TraverseScenegraphLights(a_root, [&](RE::NiPointLight* a_light) {
					if (a_light) {
						a_light->GetLightRuntimeData().diffuse = diffuse;
						++painted;
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				});
			}
			return painted;
		}

		// an explosion of the game's own art wears its element's hand color for the art pick, as the rest of its spell does
		void TintUnder(RE::Explosion* a_explosion)
		{
			auto*       root = a_explosion->Get3D();
			const auto* base = a_explosion->GetBaseObject();
			const auto* expl = base ? base->As<RE::BGSExplosion>() : nullptr;
			if (!root || !expl || LightsOff()) {  // all lights off: the explosion keeps the game's own color
				return;
			}
			static std::mutex                             lock;
			static std::unordered_map<RE::FormID, Family> families;
			Family                                        family = Family::kNone;
			{
				std::lock_guard l{ lock };
				auto [it, added] = families.try_emplace(expl->GetFormID(), Family::kNone);
				if (added) {
					it->second = ExplosionFamily(expl);
				}
				family = it->second;
			}
			// Radiant Bow's Hallowed Bolt burst wears its Sky impact pick (RadiantBowColors.cpp)
			if (const auto pick = RadiantBowSkyColor(expl->GetModel() ? expl->GetModel() : "", false)) {
				PaintLightsUnder(root, ByteColor(*pick));
				return;
			}
			const auto                  color = family == Family::kNone ? std::nullopt : ArtHandLook(family);
			[[maybe_unused]] const auto tinted = color ? PaintLightsUnder(root, *color) : 0;
#ifdef FADE_DEBUG_PAGE
			if (static std::atomic<int> told = 0; family != Family::kNone && told < 12 && ++told) {
				SKSE::log::info("[EXPLOSION-TINT] {} | model {} | family {} | color {} | {} light(s) tinted", Label(expl),
					expl->GetModel() ? expl->GetModel() : "", static_cast<int>(family),
					color ? std::format("{},{},{}", color->red, color->green, color->blue) : std::string("none"), tinted);
			}
#endif
		}

		// the element of a hazard a spell leaves, Family::kNone for a trap's or any other: the burning ground a spell explosion
		// places, the hazard a Spawn Hazard effect makes, and the wall pieces an effect's impact data places (Wall of Flames
		// and the other walls - MAGFlamesBarrierImpact -> FireBarrierHazard; no explosion names them)
		[[nodiscard]] Family HazardFamily(const RE::BGSHazard* a_hazard)
		{
			static const auto families = [] {
				std::unordered_map<const RE::BGSHazard*, Family> out;
				const auto                                       add = [&out](const RE::TESForm* a_form) {
					if (const auto* hazard = a_form ? a_form->As<RE::BGSHazard>() : nullptr) {
						out.try_emplace(hazard, ArtFamily(hazard, hazard->GetModel(), true));
					}
				};
				for (const auto* expl : LightKit::FormsOf<RE::BGSExplosion>()) {
					if (expl && SpellExplosion(expl)) {
						add(expl->data.impactPlacedObject);
					}
				}
				for (const auto* mgef : LightKit::FormsOf<RE::EffectSetting>()) {
					if (!mgef) {
						continue;
					}
					if (mgef->HasArchetype(RE::EffectSetting::Archetype::kSpawnHazard)) {
						add(mgef->data.associatedForm);
					}
					if (const auto* set = mgef->data.impactDataSet) {
						for (const auto& entry : set->impactMap) {
							add(entry.second ? entry.second->hazard : nullptr);
						}
					}
				}
				return out;
			}();
			const auto it = families.find(a_hazard);
			return it == families.end() ? Family::kNone : it->second;
		}

		// a spell's hazard of the game's own art wears its element's hand color for the art pick, as its explosion does; every
		// update, so a pick changed while it burns reaches it
		void TintHazard(RE::Hazard* a_hazard)
		{
			const auto* base = a_hazard->GetBaseObject();
			const auto* form = base ? base->As<RE::BGSHazard>() : nullptr;
			// Light Placer's lights under it: their color controllers write the diffuse every update (LightControllers.cpp), so they are
			// painted every update after it; on the record route no Light Placer light hangs there and the walk is skipped
			const auto paintUnder = [a_hazard](const RE::Color& a_color) {
				if (!RecordRoute()) {
					PaintLightsUnder(a_hazard->Get3D(), a_color);
				}
			};
			// Radiant Bow's Sky Rune flames wear its Sky impact pick (RadiantBowColors.cpp); with no pick, or all lights off, its own light
			// back in its record's color, so a pick taken back while it burns leaves no stale tint
			if (const char* model = form && form->GetModel() ? form->GetModel() : ""; form && RadiantBowSkyModel(model, true)) {
				auto*      own = netimmerse_cast<RE::NiPointLight*>(a_hazard->GetHazardRuntimeData().light.get());
				const auto pick = LightsOff() ? std::nullopt : RadiantBowSkyColor(model, true);
				if (!pick && !form->data.light) {
					return;
				}
				const RE::NiColor color = pick ? *pick : RE::NiColor{ form->data.light->data.color.red / 255.0f, form->data.light->data.color.green / 255.0f, form->data.light->data.color.blue / 255.0f };
				if (own) {
					const auto turn = LightKit::Turn();
					own->GetLightRuntimeData().diffuse = color;
				}
				paintUnder(ByteColor(color));
				return;
			}
			const auto family = form ? HazardFamily(form) : Family::kNone;
			if (family == Family::kNone) {
				return;
			}
			auto*      own = netimmerse_cast<RE::NiPointLight*>(a_hazard->GetHazardRuntimeData().light.get());
			const auto color = LightsOff() ? std::nullopt : ArtHandLook(family);
			if (!color) {
				// all lights off, or a pick with no color: its own light back in its record's color (a hazard lives long enough to keep a stale tint)
				if (form->data.light) {
					const auto& record = form->data.light->data.color;
					if (own) {
						const auto turn = LightKit::Turn();
						own->GetLightRuntimeData().diffuse = { record.red / 255.0f, record.green / 255.0f, record.blue / 255.0f };
					}
					paintUnder(record);
				}
				return;
			}
			if (own) {
				const auto turn = LightKit::Turn();
				own->GetLightRuntimeData().diffuse = { color->red / 255.0f, color->green / 255.0f, color->blue / 255.0f };
			}
			paintUnder(*color);
#ifdef FADE_DEBUG_PAGE
			if (static std::atomic<int> told = 0; told < 12 && ++told) {
				const char* model = form->GetModel();
				SKSE::log::info("[HAZARD-TINT] {} | model {} | family {} | color {},{},{}", Label(form), model ? model : "(none)", static_cast<int>(family),
					color->red, color->green, color->blue);
			}
#endif
		}

		// Without Light Placer an explosion's light is the game's own. On a model with no AttachLight node (the fire storms'
		// FireStormAreaEffect) the game hangs it on the model's root, level with the ground the explosion sits on, and it lit the
		// floor edge-on: listed with fade 0.8 and radius 732, the room unchanged (four storms, Vanilla). So it is raised above the root.
		constexpr float kExplosionLift = 128.0f;  // world units above the root

		void LiftExplosionLight(RE::Explosion* a_explosion)
		{
			if (!RecordRoute()) {
				return;
			}
			auto*       light = a_explosion->GetExplosionRuntimeData().light.get();
			const auto* root = a_explosion->Get3D();
			if (!light || !light->parent || !root) {
				return;
			}
			for (const auto* up = light->parent; up != root; up = up->parent) {
				if (!up || std::string_view(up->name.c_str()).starts_with("AttachLight")) {
					return;
				}
			}
			// the storms' root is scaled (about 3.4): the lift is in world units
			const float scale = light->parent->world.scale > 0.01f ? light->parent->world.scale : 1.0f;
			const float lift = kExplosionLift / scale;
			if (light->local.translate.z >= lift) {
				return;
			}
			light->local.translate.z = lift;
			light->world = light->parent->world * light->local;
		}

		// the update call hands on the time step in XMM1 (the plugin framework, section 7): a wrap takes it and passes it on
		struct ExplosionUpdate
		{
			static bool thunk(RE::Explosion* a_this, float a_delta)
			{
				const HandMerge::Lend lend{ a_this };
				const bool            result = func(a_this, a_delta);
				LightKit::Guarded("explosion update", [a_this]() {
					LiftExplosionLight(a_this);
					ScaleUnder(a_this);
					TintUnder(a_this);
				});
				return result;
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		// Without Light Placer a hazard's light is the game's own, made from the record light pass 2 gave it (EffectLights.cpp).
		// MEASURED (fire hazards lit nothing; a testing-DLL probe of the hazard lights on a Vanilla copy):
		// on a model with no AttachLight node (the burning-ground fires, Effects\FXFire01New.nif /
		// 02New, and the copies mods make of them) the game hangs the light on the model's root and never works out where it is -
		// 90 frames on it was in the scene's light list, under the fire, at the world's origin (0,0,0), lighting nothing; on the
		// fire walls (an AttachLight node) it sat on the wall. So each update the light is put where its parent is.
		void PlaceHazardLight(RE::Hazard* a_hazard)
		{
			if (!RecordRoute()) {
				return;
			}
			auto* light = a_hazard->GetHazardRuntimeData().light.get();
			auto* parent = light ? light->parent : nullptr;
			if (parent) {
				light->world = parent->world * light->local;
			}
		}

		// the time step rides in XMM1 here too, as in the explosion's update
		struct HazardUpdate
		{
			static bool thunk(RE::Hazard* a_this, float a_delta)
			{
				const HandMerge::Lend lend{ a_this };
				const bool            result = func(a_this, a_delta);
				LightKit::Guarded("hazard update", [a_this]() {
					PlaceHazardLight(a_this);
					ScaleUnder(a_this);
					TintHazard(a_this);
				});
				return result;
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		// the call that makes an explosion's (0) or a hazard's (1) own light, from its record (Signatures 43869 +0x286, 43967 +0x3D)
		template <int Kind>
		struct RecordLightCall
		{
			static RE::NiLight* thunk(RE::TESObjectLIGH* a_light, RE::TESObjectREFR* a_ref, RE::NiNode* a_node, bool a_forceDynamic, bool a_useLightRadius,
				bool a_affectRequesterOnly)
			{
				return MakePastLightPlacer(func, a_light, a_ref, a_node, a_forceDynamic, a_useLightRadius, a_affectRequesterOnly);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		// the game's light call inside a_function, read off its code: its place moved between game versions (1.6.1170 +0x286, 1.7.104
		// +0x29B in the same function). 0 when it is not in the first a_length bytes
		[[nodiscard]] std::uintptr_t LightCallIn(std::uintptr_t a_function, std::size_t a_length)
		{
			static const REL::Relocation<std::uintptr_t> make{ RELOCATION_ID(17208, 17610) };  // TESObjectLIGH::GenDynamic
			for (std::uintptr_t at = a_function; at + 5 <= a_function + a_length; ++at) {
				std::int32_t offset = 0;
				std::memcpy(&offset, reinterpret_cast<const void*>(at + 1), sizeof(offset));
				if (*reinterpret_cast<const std::uint8_t*>(at) == 0xE8 && at + 5 + static_cast<std::intptr_t>(offset) == make.address()) {
					return at;
				}
			}
			return 0;
		}

		struct CellAnimations
		{
			static void thunk(RE::TESObjectCELL* a_cell)
			{
				const HandMerge::Lend lend{ nullptr };
				func(a_cell);
				// every loaded cell comes through here: nothing a slider moved and nothing to reapply is the common case (Scaling is false on
				// the record route, where nothing rewrites a light in this call)
				if (!Scaling() && !Fade::ReapplyWanted()) {
					return;
				}
				LightKit::Guarded("cell animations", [a_cell]() {
					ScaleCell(a_cell);
					if (Fade::ReapplyWanted()) {
						Fade::ReapplyAll();  // this frame's fading numbers again for every hand's lights, without advancing any timer
					}
				});
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		void InstallHooks()
		{
			PlayerUpdate::Install();
			// installed on every lighting: the route is decided after this, and with no carrier moved (HerShadow.cpp) its hooks pass through
			HandMerge::Install();
			CasterUpdate::Install();
			EffectUpdate<RE::ShaderReferenceEffect>::Install();
			EffectUpdate<RE::ModelReferenceEffect>::Install();
			ArtInit<RE::ShaderReferenceEffect>::Install();
			ArtInit<RE::ModelReferenceEffect>::Install();
			ArtResume<RE::ShaderReferenceEffect>::Install();
			ArtResume<RE::ModelReferenceEffect>::Install();
			ArtDetach<RE::ShaderReferenceEffect>::Install();
			ArtDetach<RE::ModelReferenceEffect>::Install();
			Fade::ShaderDetachHooked();  // the fading module keeps a glow by address only once every shader effect's end passes our hook
			if (REL::Module::IsVR()) {
				return;
			}
			// the trampoline is made once, in main.cpp's SKSE::Init: room for these five (trampoline check.py)
			constexpr std::string_view kFlickerLost = "its flickering lights keep their made-with strength";
			WrapCall<ExplosionUpdate>(REL::Relocation<std::uintptr_t>{ RELOCATION_ID(42664, 43836), 0x11 }, "explosion update", kFlickerLost);
			WrapCall<HazardUpdate>(REL::Relocation<std::uintptr_t>{ RELOCATION_ID(42791, 43959), REL::VariantOffset(0x11, 0x1F, 0x11) }, "hazard update",
				"its flickering lights keep their made-with strength, and on the record route (Vanilla / ENB, or no Light Placer) a hazard "
				"light hung on its model's root (the burning-ground fires) stays where the game left it - lighting nothing");
			WrapCall<CellAnimations>(REL::Relocation<std::uintptr_t>{ RELOCATION_ID(18458, 18889), 0x52 }, "cell animations", kFlickerLost);
			constexpr std::string_view kDarkLost = "with Light Placer installed on Vanilla or ENB these give no light";
			WrapCall<RecordLightCall<0>>(REL::Relocation<std::uintptr_t>{ LightCallIn(REL::Relocation<std::uintptr_t>{ RELOCATION_ID(42685, 43869) }.address(), REL::Relocate<std::size_t>(0x80, 0x760, 0x80)) },
				"an explosion's light call", kDarkLost);
			WrapCall<RecordLightCall<1>>(REL::Relocation<std::uintptr_t>{ LightCallIn(REL::Relocation<std::uintptr_t>{ RELOCATION_ID(42799, 43967) }.address(), 0x60) },
				"a hazard's light call", kDarkLost);
		}
	}

	// The game's own call for an object's light takes the first light it finds under the object for the one it makes (Signatures 17610
	// +0x20A, 17627). With Light Placer installed on Vanilla or ENB that is the light it hung there for our file and keeps hidden, because
	// our rows are off on this route: the record's values went into a light nobody shows, and a burst or a burning ground lit nothing. So
	// Light Placer's hidden lights are off the object for that one call. The game hangs its own light on the same object in it, on this thread
	RE::NiLight* MakePastLightPlacer(const REL::Relocation<RecordLightFn>& a_next, RE::TESObjectLIGH* a_light, RE::TESObjectREFR* a_ref, RE::NiNode* a_node,
		bool a_forceDynamic, bool a_useLightRadius, bool a_affectRequesterOnly)
	{
		std::vector<std::pair<RE::NiPointer<RE::NiPointLight>, RE::NiPointer<RE::NiNode>>> aside;
		if (a_node && RecordRoute()) {
			LightKit::Guarded("Light Placer's hidden lights, set aside", [&]() {
				RE::BSVisit::TraverseScenegraphLights(a_node, [&aside](RE::NiPointLight* a_found) {
					const char* const      text = a_found->name.c_str();
					const std::string_view name = text ? text : "";
					if (a_found->parent && name.starts_with("LP_Light[") && (a_found->GetAppCulled() || StrayLights::IsOurs(name))) {
						aside.emplace_back(RE::NiPointer<RE::NiPointLight>(a_found), RE::NiPointer<RE::NiNode>(a_found->parent));
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				});
				for (const auto& [light, parent] : aside) {
					parent->DetachChild(light.get());
				}
			});
		}
		auto* made = a_next(a_light, a_ref, a_node, a_forceDynamic, a_useLightRadius, a_affectRequesterOnly);
		for (const auto& [light, parent] : aside) {
			if (!light->parent) {
				parent->AttachChild(light.get(), true);
			}
		}
		return made;
	}

	void NoteSpellHazards()
	{
		(void)HazardFamily(nullptr);  // builds the table now, not in the first hazard's update
	}

	// a portal-strict patcher (Portal Strict Lights Patcher Framework flags every light record a Light Placer row names, at its own
	// data load, after ours) would make our copies strict again and her hand lights dark indoors. Light Placer adds each row's own
	// PortalStrict on top of the record's, so the copies stay without it and every row decides for itself. Once, before a game loads
	void KeepCopiesOutOfPortals()
	{
		static bool done = false;
		if (done || RecordRoute()) {
			return;
		}
		done = true;
		std::size_t cleared = 0;
		for (auto& c : LightCopies()) {
			if (c.form && (c.form->data.flags.underlying() & kRecordPortalStrict)) {
				c.form->data.flags = static_cast<RE::TES_LIGHT_FLAGS>(c.form->data.flags.underlying() & ~kRecordPortalStrict);
				++cleared;
			}
		}
		SKSE::log::info("light copies: {} were portal strict after every mod's data load - cleared (each Light Placer row keeps its own)", cleared);
	}

	void DropHandBudget()
	{
		std::scoped_lock lock{ gBudgetLock };
		gPutOut.clear();
		gPutOutParked.clear();
		NotePutOut();
	}

	// while a save loads the list waits aside until the load is known - a failed one gets it back (a far caster's light comes back
	// when he walks near), a good one drops it (the new world's casters wear lights of their own)
	void ParkHandBudget()
	{
		std::scoped_lock lock{ gBudgetLock };
		gPutOutParked = std::move(gPutOut);
		gPutOut.clear();
		NotePutOut();
	}

	void UnparkHandBudget()
	{
		std::scoped_lock lock{ gBudgetLock };
		gPutOut = std::move(gPutOutParked);
		gPutOutParked.clear();
		NotePutOut();
	}

	// a body left: a caster no longer in the world keeps no fade on the list (its next light is the game's anew), so the list holds
	// only the casters around her and never grows over a long session
	void ForgetGoneCasters()
	{
		std::scoped_lock lock{ gBudgetLock };
		std::erase_if(gPutOut, [](const auto& a_entry) {
			const auto* actor = RE::TESForm::LookupByID<RE::Actor>(static_cast<RE::FormID>(a_entry.first >> 8));
			return !actor || !actor->Is3DLoaded();
		});
		NotePutOut();
	}

	// the configs name their base lights by editor ID, found in the game's own table: powerofthree's Tweaks (required) fills it
	void MakeLightCopies()
	{
		std::size_t made = 0, flickers = 0, missing = 0, failed = 0, plained = 0;
		for (auto& c : LightCopies()) {
			if (c.form) {
				continue;  // one of pass 0's own magic lights, made already (LightSettings.cpp)
			}
			auto* base = RE::TESForm::LookupByEditorID<RE::TESObjectLIGH>(c.base);
			if (!base) {
				++missing;
				SKSE::log::warn("[LIGHTCOPY-MISSING] {} | its light {} is not in this load order; the lights that name it stay dark", c.id, c.base);
				continue;
			}
			auto* copy = CopyLight(base);
			if (!copy || !RegisterEditorID(copy, c.id) || RE::TESForm::LookupByEditorID<RE::TESObjectLIGH>(c.id) != copy) {
				++failed;
				SKSE::log::warn("[LIGHTCOPY-FAILED] {} | could not make a findable copy of {}", c.id, c.base);
				continue;
			}
			// a copy of one of the game's 20 magic lights takes pass 0's dynamic flag and flicker strength, which its rows cannot state
			if (const auto* look = PassZeroLookOf(base)) {
				const auto dynamic = static_cast<std::uint32_t>(RE::TES_LIGHT_FLAGS::kDynamic);
				const auto flags = copy->data.flags.underlying();
				copy->data.flags = static_cast<RE::TES_LIGHT_FLAGS>(look->dynamic ? flags | dynamic : flags & ~dynamic);
				copy->data.flickerIntensityAmplitude = look->flickerIntensity;
				copy->data.flickerMovementAmplitude = look->flickerMovement;
			}
			c.form = copy;
			c.startFade = c.fade > 0.0f ? c.fade : base->fade;
			c.startRadius = c.radius > 0 ? static_cast<std::uint32_t>(c.radius) : base->data.radius;
			// the config's own cutoff, or the record's when the record itself is an inverse-square light
			c.startCutoff = c.cutoff > 0.0f ? c.cutoff : (base->data.flags.underlying() & kInverseSquare) ? base->data.fallofExponent :
			                                                                                                0.0f;
			if (!InverseSquare() && c.startCutoff > 0.0f) {
				// ENB and Vanilla (Lighting.cpp): the reach it has under Community Shaders, drawn plain; Reach moves the radius
				const auto plain = LightKit::PlainOf(c.startFade, static_cast<float>(c.startRadius), c.startCutoff,
					LightKit::LightPlacerSize(base->data.fov));
				c.startFade = plain.fade;
				c.startRadius = static_cast<std::uint32_t>(std::lround(plain.radius));
				c.startCutoff = 0.0f;
				copy->data.flags = static_cast<RE::TES_LIGHT_FLAGS>(copy->data.flags.underlying() & ~kInverseSquare);
				++plained;
			}
			gLit[c.id] = { c.flicker, 0.0f, c.kind, c.element, c.strengths };
			flickers += c.flicker;
			++made;
		}
		SKSE::log::info("light copies: {} made ({} flicker, {} drawn plain for {}), {} whose light is not in this load order, {} failed", made,
			flickers, plained, LightingName(LightingFound()), missing, failed);
		gDynamicSeen = SettingValue(kDynamicLighting, 1);  // the scene's lights start as the settings file has it
		InstallHooks();
		ApplyLightStrength(true);
	}

	void RequestRefresh()
	{
		gRefresh = true;
	}

	float BrightnessNow()
	{
		return gBrightness.load(std::memory_order_relaxed);
	}

	bool IsOurLightPlacerLight(const RE::NiPointLight& a_light)
	{
		return LitOf(a_light) != nullptr;
	}

	void NoteFadeWrite(const RE::NiPointLight* a_light, float a_before, float a_after)
	{
		std::lock_guard l{ gFlickerLock };
		// Only when the fading module started from OUR scaled value: then its write carries Brightness already and must
		// not be scaled again. Measured: noting every write froze two steady lights of a flickering copy at full
		// strength - on the frame Brightness changed the fading module wrote before this pass had ever scaled them, and
		// the note made them look done.
		if (const auto it = gFlickers.find(a_light); it != gFlickers.end() && it->second.written == a_before) {
			it->second.written = a_after;
		}
		if (const auto it = gBlades.find(a_light); it != gBlades.end() && it->second.written == a_before) {
			it->second.written = a_after;
		}
	}

	// The fading module reports each reach it writes, as it reports each fade (the shared FadeLights.cpp, from RELight - Spell
	// Addon's 2026-10-14 audit). RELight - Spell Addon's Reach slider rescales a light's reach every frame and needs the report
	// so the two never compound; here Reach moves the light records' radius once (ApplyLightStrength), never a light in the
	// scene, so there is nothing to note
	void NoteReachWrite(const RE::NiPointLight*, float, float) {}
	void NoteCutoffWrite(const RE::NiPointLight*, float, float) {}  // no pass here takes a cutoff it did not write for its base
	// nor a color: what colors a hand's light here writes its record's or its pick's outright and keeps none it read (ArtLights.cpp, RecordLights.cpp, Wards.cpp)
	void NoteColorWrite(const RE::NiPointLight*, const RE::NiColor&, const RE::NiColor&) {}

	bool FlickerOn()
	{
		return SettingValue(kDynamicLighting, 1) != 0;
	}

	void ApplyLightStrength(bool a_log, bool a_quiet)
	{
		const int brightness = SettingValue(kBrightness, 100);
		const int reach = SettingValue(kReach, 100);
		// Performance: hand lights stay with the player and followers at most
		gHandBudget = PerformanceMode() ? (std::max)(SettingValue(kHandLights, 0), 2) : SettingValue(kHandLights, 0);
		// Vanilla's lights a third brighter, under the slider
		const float vanilla = LightingFound() == Lighting::kVanilla ? gVanillaStrength.load(std::memory_order_relaxed) : 1.0f;
		const float scale = static_cast<float>(brightness) / 100.0f * vanilla;
		const float stretch = (std::max)(static_cast<float>(reach) / 100.0f, 0.01f);
		gBrightness = scale;
		bool scaled = false;
		for (std::size_t k = 0; k < gKindScale.size(); ++k) {
			const float kindScale = scale * KindStrength(static_cast<LightKind>(k));
			gKindScale[k] = kindScale;
			scaled = scaled || kindScale != 1.0f;
		}
		// a ground element's own strength (the Advanced Settings file's [Ground Effects]) scales Light Placer's flickering ground lights too
		for (const auto& strength : GroundElement::gTune.strength) {
			scaled = scaled || strength.load(std::memory_order_relaxed) != 1.0f;
		}
		const bool off = LightsOff();
		// the look is put back only when "all lights off" turns: written on every strength step it undid HoldFlicker's steady
		// flags (the audit's M3)
		static bool wasOff = false;
		const bool  turned = off != wasOff;
		wasOff = off;
		std::size_t set = 0;
		for (auto& c : LightCopies()) {
			if (!c.form) {
				continue;
			}
			if (c.original) {
				// pass 0's copy of a game magic light: with every Illuminated light off it wears the game's own look
				if (turned) {
					c.form->data = off ? c.original->data : c.madeData;
				}
				if (off) {
					c.form->fade = c.original->fade;
					continue;
				}
			}
			// a ground spell's light: its element's strength and reach on top ([Ground Effects], GroundElement.h); and its options' own
			const bool  ground = c.kind == LightKind::kGround;
			const float option = OptionScale(c.strengths);
			const float kindScale = KindScale(c.kind) * (ground ? GroundElement::StrengthOf(c.element) : 1.0f) * option;
			scaled = scaled || option != 1.0f;
			const auto lit = gLit.find(c.id);
			if (lit != gLit.end()) {
				// the caster and effect hooks read it in Scale under gFlickerLock, on their own threads
				std::lock_guard l{ gFlickerLock };
				lit->second.optionNow = option;
			}
			const float reachHere = ground ? GroundElement::ReachOf(c.element) : 1.0f;
			c.form->fade = c.flicker ? c.startFade : c.startFade * kindScale;  // a flicker's Brightness is applied as it is written
			c.form->data.radius = static_cast<std::uint32_t>(std::lround(static_cast<double>(c.startRadius) * reach / 100.0 * reachHere));
			if (c.startCutoff > 0.0f) {
				// a record that leaves its cutoff to the shader (exactly 1) is scaled from the cutoff the shader draws it at, and keeps
				// its 1 while the sliders rest; a cutoff worked out stays under 1, which the shader would read as "none of its own"
				const float made = LightKit::Isl::DrawnCutoff(c.startCutoff);
				const float factor = LightKit::ReachCutoffFactor(kindScale, stretch * reachHere, c.startFade, made, LightKit::LightPlacerSize(c.form->data.fov));
				const float cutoff = c.startCutoff == LightKit::Isl::kUnsetCutoff && factor == 1.0f ?
				                         c.startCutoff :
				                         std::clamp(made * factor, kLowestCutoff, LightKit::Isl::kHighestCutoff);
				c.form->data.fallofExponent = cutoff;
				if (InverseSquare()) {
					// a shadow light just hung states this for its first frame: never less than it is drawn with, or that frame shows a square (FadeLights.cpp)
					const float drawn = LightKit::DrawnReach(c.startFade * kindScale, LightKit::Isl::DrawnCutoff(cutoff), LightKit::LightPlacerSize(c.form->data.fov));
					c.form->data.radius = (std::max)(c.form->data.radius, static_cast<std::uint32_t>(std::ceil(drawn)));
				}
				if (lit != gLit.end()) {
					std::lock_guard l{ gFlickerLock };
					lit->second.cutoff = cutoff;
				}
			}
			++set;
		}
		gScaled = scaled;        // a flickering light of Light Placer's is scaled as drawn when any of these is not 1
		RetuneBurningBanners();  // the burning banners' fire lights under the same sliders (BurningBanners.cpp)
		LookAtGroundWeapons();   // and the glowing weapons in the world (GroundWeapons.cpp)
		if (!a_quiet) {
			SKSE::log::info("light strength: brightness {}% = {:.2f} with the lighting's own strength, reach {}%, strengths: explosions {:.2f} glows {:.2f} enchanted {:.2f} ground {:.2f} streams {:.2f}, hand lights for {}, on {} light copies", brightness,
				BrightnessNow(), reach, KindStrength(LightKind::kExplosion), KindStrength(LightKind::kGlow), KindStrength(LightKind::kEnchanted), KindStrength(LightKind::kGround),
				StreamStrength(), gHandBudget.load(), set);
		}
		if (a_log) {
			for (const auto& c : LightCopies()) {
				if (c.form) {
					SKSE::log::info("[LIGHTCOPY] {} | {}{} | fade {} radius {} cutoff {}", c.id, c.base, c.flicker ? " | flicker" : "", c.form->fade,
						c.form->data.radius, c.startCutoff > 0.0f ? c.form->data.fallofExponent : 0.0f);
				}
			}
		}
	}
}
