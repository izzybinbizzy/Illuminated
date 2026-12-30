// The fading module (Illuminated and RELight - Spell Lighting NG carry identical copies; FadeConfig.h and FadeDevBench.cpp are each mod's own)
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see the LICENSE file and the notice at the top of main.cpp.
//
// The lights on a weapon, and scaling them. This module makes no light: it dims the ones other mods hang on a weapon - Light Placer's, RE::Light's, lights inside Enchantment Art Extender art or a weapon's
// own mesh, anything that is a NiPointLight in the scene graph under the weapon.
//
// Where a hand's lights hang, all of which are searched every frame:
//   - the weapon's 3D in the actor's biped: the right hand's in its weapon-type slot, the left hand's in the shield slot
//     (the game puts a left-hand weapon there); the player's first-person biped too;
//   - the attach root of every enchantment effect on the weapon (WeaponEnchantmentController::attachRoot), handed over
//     by the reference-effect hooks (the plugin's one wrapper per hook). Light Placer hangs an enchantment art's lights
//     under that root - and for
//     the player in first person it moves them to the third-person weapon, which the biped search also covers.
//
// When: Light Placer rewrites a flickering or animated light's fade in ReferenceEffect::UpdatePosition and in the cell's
// animation pass; a steady light it sets once. So the scaling runs in three places a frame - right after each enchantment
// effect's update (AfterReferenceEffect), in the player's update (UpdateHands), and after each loaded cell's light animation
// (ReapplyAll, this frame's numbers again - every hand, as a light may be animated in a cell its actor has since left; RELight
// 2.2's code review) - and each light keeps Glow::Scaled's
// "what we wrote / what it was" pair, so running twice, or on a light nobody rewrites, never compounds. The Brightness
// slider scales the same lights just before (the plugin's Brightness pass): each fade, reach, cutoff and color written here is
// reported to it (Plugin::NoteFadeWrite and its kin), and it reports a slider change on a steady light back
// (Rebase), so neither takes the other's write for a new value. A pass that keeps a light's values for its own asks for
// a light it first meets whole (GiveBackHeld), or for its fade alone (OwnFadeHeld): this module may have scaled it before.
//
// When a light stops being under a tracked hand (weapon put away into the inventory, swapped, charge refilled on an
// exempt weapon) it is put back as we found it, unless someone else has written it since.
//
// "Dim the enchantment glow" does the same to the glow itself: the enchantment shader's fill and rim alpha
// (AfterShaderEffect) and the emissive scale of an enchantment art's glowing meshes (DimArt: VAER's swirls, EAE's art).

#include "Fade.h"
#include "FadeHudGem.h"
#include "HandMerge.h"
#include "Plugin.h"

#include <atomic>
#include <mutex>

namespace Fade
{
	namespace
	{
		constexpr std::uint32_t kKeepFrames = 2;    // a light, root or shader not seen for this many frames is let go
		constexpr std::uint32_t kForgetHand = 600;  // a hand not seen for this many frames (~10 s) is forgotten

		struct ColorKeep
		{
			RE::NiColor base{}, written{};  // written: what we wrote last (meaningful once `touched`)
			bool        touched{ false };

			[[nodiscard]] static bool Same(const RE::NiColor& a, const RE::NiColor& b) noexcept
			{
				return a.red == b.red && a.green == b.green && a.blue == b.blue;
			}
			// a_fire: the hand's magic is fire - an orange light cools to ember, every other to grey (Glow::TintFor)
			RE::NiColor Apply(const RE::NiColor& a_current, bool a_fire, float a_amount)
			{
				if (!touched || !Same(a_current, written)) {
					base = a_current;
				}
				const Glow::Rgb own{ base.red, base.green, base.blue };
				const auto      c = Glow::Cool(own, Glow::TintFor(a_fire, own), a_amount);
				written = { c.r, c.g, c.b };
				touched = true;
				return written;
			}
			[[nodiscard]] RE::NiColor Restore(const RE::NiColor& a_current) const
			{
				return touched && Same(a_current, written) ? base : a_current;
			}
		};

		// a light's color without the choice of Lights by Item on it: a_now, unless that is the choice's own write. Under gLock
		[[nodiscard]] RE::NiColor UnderChoice(RE::NiPointLight* a_light, const RE::NiColor& a_now)
		{
			const auto worn = Items::WornOn(a_light);
			return worn && ColorKeep::Same(a_now, worn->choice) ? worn->own : a_now;
		}

		// the hand's numbers a light's last write was made with (ApplyLight): every value ApplyLight reads off the hand belongs
		// here, as HoldsOurWrite skips a light only when all of them match
		struct LightInputs
		{
			float brightness{ 0.0f }, reach{ 0.0f }, cool{ 0.0f }, share{ 1.0f };
			bool  fire{ false }, reachFollows{ false };

			[[nodiscard]] bool operator==(const LightInputs&) const = default;
		};

		struct LightSeen
		{
			RE::NiPointer<RE::NiPointLight> light;
			Glow::Scaled                    fade, radius, cutoff;  // cutoff: an inverse-square light's, on Community Shaders
			ColorKeep                       color;
			std::uint32_t                   frame{ 0 };
			std::uint64_t                   hand{ 0 };                               // the hand whose numbers it last took, for ReapplyAll
			float                           shownFade{ 0.0f }, shownRadius{ 0.0f };  // what it held after our last write
			LightInputs                     from{};                                  // the hand's numbers that write was made with
			bool                            fromKnown{ false };                      // cleared by a write not ours (an item, a re-base)
		};

		// a glow is never held: the game detaches a finished effect at once and hands it to its collector, so a hold of ours could be
		// its last reference. Every effect leaving the game's list passes its Detach, which puts the glow back and drops the entry first
		// (BeforeShaderDetach), so an entry here always names a live effect and its add-ons
		struct ShaderSeen
		{
			RE::ShaderReferenceEffect*    effect{ nullptr };
			Glow::Scaled                  fill, rim;
			RE::NiPointer<RE::NiAVObject> enbGlow;  // ENB Lights For Effect Shaders' particle add-on node, held: the effect may rebuild its add-ons
			Glow::Scaled                  glowScale;
			bool                          enbSearched{ false };
			std::uint32_t                 frame{ 0 };
		};

		constexpr std::string_view kEnbGlowNode = "po3_ENBLightGlow";

		// an enchantment art's glowing mesh (VAER's swirls, EAE's art): its effect material's emissive scale, keyed by the
		// material, since two meshes may share one (two keys on one material would each take the other's write as a base)
		struct ArtSeen
		{
			RE::NiPointer<RE::BSShaderProperty> property;  // keeps the material alive while we hold its base
			Glow::Scaled                        scale;
			std::uint32_t                       frame{ 0 };
		};

		struct Root
		{
			RE::NiPointer<RE::NiAVObject> node;
			std::uint32_t                 frame{ 0 };
		};

		struct HandTrack
		{
			RE::ActorHandle  actor;
			std::uint64_t    key{ 0 };              // its own place in gHands (Key, or SpellKey for a spell hand)
			const RE::Actor* actorSeen{ nullptr };  // the actor as last read on the main thread: only compared, never used
			bool             left{ false };
			bool             spell{ false };  // a spell in hand (FadeSpells.cpp): follows magicka, keyed apart (SpellKey)
			bool             fire{ false };   // its strongest effect is fire: an orange light cools to ember (Glow::TintFor)
			bool             active{ false };
			std::uint32_t    frame{ 0 };
			// a spell hand's kind (KindOf), worked out again only when the spell in hand changes
			const RE::SpellItem* kindSpell{ nullptr };
			RE::FormID           kindID{ 0 };
			Kind                 kind{};
			const void*          weapon{ nullptr };
			const void*          instance{ nullptr };
			Glow::Hand           glow{};
			Glow::Output         out{};
			// another mod's dimmer on the hand's casting light (LightKit::ForeignDimShare): the hand's other lights take the same share;
			// the casting light itself, already dimmed by it, is shareSkip
			float                   share{ 1.0f };
			const RE::NiPointLight* shareSkip{ nullptr };
			Verdict                 verdict{};
			Reading                 reading{};
			// what the verdict was worked out for (it is kept until one of these changes)
			bool          verdictKnown{ false };
			const void*   verdictWeapon{ nullptr };
			const void*   verdictEnch{ nullptr };
			RE::FormID    verdictEnchID{ 0 };  // with the pointer: an enchantment freed and made again is another
			std::uint32_t verdictRules{ 0 };
			Settings      verdictSettings{};
			float         fraction{ 1.0f };
			// what the HUD shows: the charge, magicka, the preview - or a bound weapon's time left over its WHOLE spell, while its
			// light (fraction) holds full until the last seconds (Glow::BoundFraction)
			float             hudFraction{ 1.0f };
			std::vector<Root> effectRoots;  // enchantment effects' attach roots, from the reference-effect hooks
			std::size_t       lights{ 0 }, roots{ 0 };
			std::string       actorName;
			std::string       weaponLabel, enchLabel;  // made on the main thread, for the Debug page and DevBench
			bool              sheathed{ false };       // a weapon hand: put away, as of this pass
		};

		std::mutex                                       gLock;  // the player update and the effect hooks may be on different threads
		std::uint32_t                                    gFrame = 1;
		std::unordered_map<std::uint64_t, HandTrack>     gHands;
		std::unordered_map<RE::NiPointLight*, LightSeen> gLights;
		std::unordered_map<const void*, ShaderSeen>      gShaders;
		std::atomic<bool>                                gShaderDetachHooked{ false };  // the plugin's Detach (0x27) hook is in: see AfterShaderEffect
		std::unordered_map<const void*, ArtSeen>         gArt;
		// how many WEAPON hands are active (the only ones the effect hooks can use - ActiveHand), read without the lock by the
		// effect hooks: every art and shader effect in the world calls them each frame, and with no enchanted weapon out they need
		// not look up (RTTI) whose effect it is
		std::atomic<std::size_t> gActiveHands{ 0 };
		// last frame a gem of ours could draw (PublishHud): only then is the HUD's alpha read (UpdateHands)
		std::atomic<bool> gGemsShown{ false };
		// the same hands, in gHands' order, for ActiveHand: rebuilt with gActiveHands under gLock (a map's nodes never move, so
		// the pointers hold until the next rebuild or RestoreAll)
		std::vector<HandTrack*> gActiveList;
		// this frame's switches, for the effect hooks, which run for every effect in the world and must not lock and copy
		// the settings each time
		std::atomic<bool> gEnabled{ false }, gDimShader{ false };
		// spell hands followed this frame (a self-cast glow fades with them; gActiveHands counts weapon hands only)
		std::atomic<std::size_t> gActiveSpellHands{ 0 };
		// this frame's settings, for the effect hooks (under gLock)
		Settings gFrameSettings{};
		// Lights by Item's own record of each weapon hand's enchantment-effect roots, for a hand the fading pass does not follow
		// (Fading off, the weapon exempt): filled by the effect hooks, under gLock, only while Items asked for it the frame before
		// (gItemRootsWanted, set by EffectRootsOf, cleared by UpdateHands). Never filled by walking the game's own list of magic
		// effects from inside the pass - that takes the game's lock while gLock is held, the effect hooks take them the other way
		// round (RELight 2.2's code review: a freeze)
		std::unordered_map<std::uint64_t, std::vector<Root>> gItemRoots;
		std::atomic<bool>                                    gItemRootsWanted{ false };
		// the lights a plugin hung for a hand away from that hand's 3D (NoteHandLight), by ItemKey, under gLock
		std::unordered_map<std::uint64_t, std::vector<Root>> gNotedLights;
		// the HUD's copy (Fade.h HudState): written at the end of each UpdateHands, read by the render thread. Its own small
		// lock, held only while a few dozen bytes are copied - the render thread never waits on the per-frame pass (gLock)
		std::mutex gHudLock;
		HudState   gHud;
		// where the HUD draws its charge meters and bars, for the gems: a UI task writes it (AskHudBoxes), PublishHud copies it
		std::mutex                 gBoxLock;
		Glow::HudBoxes             gHudBoxes{};
		std::atomic<bool>          gBoxesAsked{ false };  // a read is queued and has not run yet
		std::atomic<std::uint32_t> gHudSession{ 0 };      // a game load starts a new one: a read queued for the old HUD is dropped
		std::atomic<bool>          gHudNew{ false };      // a new session's boxes are not read yet: the next frame with gems asks once

		[[nodiscard]] std::uint64_t Key(RE::ActorHandle a_actor, bool a_left)
		{
			return (static_cast<std::uint64_t>(a_actor.native_handle()) << 1) | (a_left ? 1u : 0u);
		}

		// a hand holding a spell: never the same key as the weapon hand, which the effect hooks look up by Key
		[[nodiscard]] std::uint64_t SpellKey(RE::ActorHandle a_actor, bool a_left) { return Key(a_actor, a_left) | (1ull << 63); }

		// gItemRoots' key: the actor by its address (the effect hooks may run off the main thread, where no handle is made)
		[[nodiscard]] std::uint64_t ItemKey(const RE::Actor* a_actor, bool a_left)
		{
			return (static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(a_actor)) << 1) | (a_left ? 1u : 0u);
		}

		void NoteRoot(std::vector<Root>& a_roots, RE::NiAVObject* a_node)
		{
			auto kept = std::ranges::find_if(a_roots, [a_node](const Root& r) { return r.node.get() == a_node; });
			if (kept == a_roots.end()) {
				a_roots.push_back({ RE::NiPointer<RE::NiAVObject>(a_node), gFrame });
			} else {
				kept->frame = gFrame;
			}
		}

		[[nodiscard]] LightInputs InputsOf(const HandTrack& a_hand)
		{
			return { a_hand.out.brightness, a_hand.out.reach, a_hand.out.cool, a_hand.share, a_hand.fire, a_hand.verdict.tuning.reachFollows > 0.0f };
		}

		// the light still holds every value ApplyLight last wrote, with the hand's numbers it has now: ApplyLight would write the
		// same values again (Glow::Scaled / ColorKeep write base x factor when the value read is their own). Read under the turn
		[[nodiscard]] bool HoldsOurWrite(const LightSeen& a_seen, const HandTrack& a_hand)
		{
			if (!a_seen.fromKnown || !(a_seen.from == InputsOf(a_hand))) {
				return false;
			}
			auto*       light = a_seen.light.get();
			const auto& d = light->GetLightRuntimeData();
			if (!a_seen.fade.Written() || d.fade != a_seen.fade.written || d.radius.x != a_seen.shownRadius) {
				return false;
			}
			if (a_seen.radius.Written() && (d.radius.x != a_seen.radius.written || d.radius.y != a_seen.radius.written)) {
				return false;
			}
			if (a_seen.color.touched && !ColorKeep::Same(d.diffuse, a_seen.color.written)) {
				return false;
			}
			const float cutoff = Plugin::InverseSquare() && LightKit::Isl::On(light) ? LightKit::Isl::Cutoff(light) : 0.0f;
			return !(cutoff > 0.0f && std::isfinite(cutoff)) || (a_seen.cutoff.Written() && cutoff == a_seen.cutoff.written);
		}

		// a hand the fading pass does not follow (Fading or Spells off, its kind off, an actor outside Whose): another mod's dim on its
		// casting light still reaches its lights, here, from the caster's update (AfterCaster, which only Illuminated calls: RELight's
		// hand lights take that share where it writes them, Brightness.cpp Apply). Each light by the value not ours and
		// what we wrote, under gLock; one the pass takes up is handed back first (ApplyLight), so the two never compound
		// keyed by address only, never held: a light kept alive by us would stay lit on what it lit after its owner let go, so only a
		// light found live under a hand (or handed to ApplyLight) is ever read through its key
		struct ShareSeen
		{
			float         base{ 0.0f }, written{ -1.0f };
			std::uint32_t frame{ 0 };  // the last frame it was found under a hand
		};
		std::unordered_map<const RE::NiPointLight*, ShareSeen> gShared;
		constexpr std::size_t                                  kMostShared = 256;    // past this many, entries unseen a while are dropped
		constexpr std::uint32_t                                kSharedStale = 600;   // frames unseen before an entry may be dropped
		std::atomic<bool>                                      gAnyShared{ false };  // gShared holds a light: the caster hook reads it without gLock

		// a live light of gShared back as we found it, unless someone wrote it since (under gLock)
		void UnShare(RE::NiPointLight* a_light, const ShareSeen& a_seen)
		{
			const auto turn = LightKit::Turn();
			auto&      fade = a_light->GetLightRuntimeData().fade;
			if (fade == a_seen.written) {
				const float before = fade;
				fade = a_seen.base;
				Plugin::NoteFadeWrite(a_light, before, fade);
			}
		}

		// a_found: the light was found under the hand this frame (a re-apply of this frame's numbers does not count, or a
		// light that has left the weapon would never be let go)
		void ApplyLight(RE::NiPointLight* a_light, const HandTrack& a_hand, bool a_found = true)
		{
			// a light merged between her hands holds the merge's values until the next player update (HandMerge.h)
			if (HandMerge::Holds(a_light)) {
				return;
			}
			if (const auto shared = gShared.find(a_light); shared != gShared.end()) {
				// an entry unseen a while may be another light that lived at this address: forgotten, never restored from
				if (gFrame - shared->second.frame <= kSharedStale) {
					UnShare(a_light, shared->second);
				}
				gShared.erase(shared);
				gAnyShared.store(!gShared.empty(), std::memory_order_relaxed);
			}
			auto [it, added] = gLights.try_emplace(a_light);
			auto& seen = it->second;
			if (added) {
				seen.light.reset(a_light);
			}
			const auto turn = LightKit::Turn();  // its fields and the handshakes below in one turn (LightKit.h)
			// scaled already this frame for this hand (the casting light also hangs under the magic node the pass walked) and the light
			// still holds that write: a second call would only read our own write back. A value another mod wrote since (Light Placer's
			// animation after the hand pass) is scaled again
			if (a_found && !added && seen.frame == gFrame && seen.hand == a_hand.key && HoldsOurWrite(seen, a_hand)) {
				return;
			}
			if (a_found) {
				seen.frame = gFrame;
			}
			seen.hand = a_hand.key;  // a spell hand's own key: ReapplyAll must find the hand that scaled it, not the weapon hand
			auto&       data = a_light->GetLightRuntimeData();
			const auto& t = a_hand.verdict.tuning;
			const float brightness = a_hand.out.brightness * (a_light == a_hand.shareSkip ? 1.0f : a_hand.share);
			const float before = data.fade;
			if (!seen.fade.Written()) {
				// first met, it may hold an item's Off: its own fade is the one under that 0, and the 0 is taken for a write of ours
				(void)seen.fade.Apply(Items::UnderOff(a_light, before), 1.0f, gFrame);
				seen.fade.written = before;
			}
			// the frame number: each cell's pass may meet this light again in one frame, which is no quiet frame more
			data.fade = seen.fade.Apply(before, brightness, gFrame);
			Plugin::NoteFadeWrite(a_light, before, data.fade);
			const float cutoffBefore = Plugin::InverseSquare() && LightKit::Isl::On(a_light) ? LightKit::Isl::Cutoff(a_light) : 0.0f;
			const bool  byCutoff = cutoffBefore > 0.0f && std::isfinite(cutoffBefore);
			// not where the shader mod works out the reach itself and keeps the radius: a shadow light left with a smaller one than it is
			// drawn with has its shadow drawn in a box too small for it, and is dark past that box, a square on the screen
			if (!byCutoff && (t.reachFollows > 0.0f || seen.radius.Written())) {
				const float reachBefore = data.radius.x;
				const float r = seen.radius.Apply(reachBefore, a_hand.out.reach, gFrame);
				data.radius.x = r;  // x and y are the reach, z is the size
				data.radius.y = r;
				Plugin::NoteReachWrite(a_light, reachBefore, r);  // the reach handshake, as the fade's (a plugin's Reach slider)
			}
			// on Community Shaders the reach comes from the fade and the cutoff, never the radius above: the cutoff moves with the
			// fade (LightKit::ReachCutoffFactor) so the light reaches what "Reach follows" asks
			if (byCutoff) {
				// a light that leaves its cutoff to the shader (exactly 1) is scaled from the cutoff the shader draws it at, and keeps its
				// 1 at full strength; a cutoff worked out stays under 1, which the shader would read as "none of its own"
				const float q = (std::max)(a_hand.out.reach, 0.05f);
				const float base = seen.cutoff.BaseFor(cutoffBefore, gFrame);
				const bool  unset = base == LightKit::Isl::kUnsetCutoff;
				const float factor = LightKit::ReachCutoffFactor(brightness, q, seen.fade.base, LightKit::Isl::DrawnCutoff(base), data.radius.z);
				const bool  rest = unset && factor == 1.0f;
				const float toDrawn = unset && !rest ? LightKit::Isl::kUnsetCutoffDrawn / LightKit::Isl::kUnsetCutoff : 1.0f;
				const float next = seen.cutoff.Apply(cutoffBefore, factor * toDrawn, gFrame);
				LightKit::Isl::SetCutoff(a_light, rest ? base : next, LightKit::Isl::kLowestCutoff, rest ? LightKit::Isl::kUnsetCutoff : LightKit::Isl::kHighestCutoff);
				seen.cutoff.written = LightKit::Isl::Cutoff(a_light);  // as clamped: our own write, never read back as another's
				Plugin::NoteCutoffWrite(a_light, cutoffBefore, seen.cutoff.written);
			}
			if (a_hand.out.cool > 0.0f || seen.color.touched) {
				const RE::NiColor colorBefore = data.diffuse;
				if (!seen.color.touched) {
					// no color of this light was kept so far, so a choice put on it was not told here either: the base is the color under it
					seen.color = ColorKeep{ .base = UnderChoice(a_light, colorBefore), .written = colorBefore, .touched = true };
				}
				data.diffuse = seen.color.Apply(colorBefore, a_hand.fire, a_hand.out.cool);
				Plugin::NoteColorWrite(a_light, colorBefore, data.diffuse);
			}
			seen.shownFade = data.fade;  // for LightsNow, which must not read the game's light off the main thread
			seen.shownRadius = data.radius.x;
			seen.from = InputsOf(a_hand);
			seen.fromKnown = true;
		}

		void RestoreLight(LightSeen& a_seen)
		{
			if (!a_seen.light) {
				return;
			}
			const auto  turn = LightKit::Turn();
			auto&       data = a_seen.light->GetLightRuntimeData();
			const float before = data.fade;
			data.fade = a_seen.fade.Restore(before);
			Plugin::NoteFadeWrite(a_seen.light.get(), before, data.fade);
			if (a_seen.radius.Written()) {
				const float reachBefore = data.radius.x;
				const float r = a_seen.radius.Restore(reachBefore);
				data.radius.x = r;
				data.radius.y = r;
				Plugin::NoteReachWrite(a_seen.light.get(), reachBefore, r);
			}
			if (a_seen.cutoff.Written() && Plugin::InverseSquare() && LightKit::Isl::On(a_seen.light.get())) {
				const float cutoffBefore = LightKit::Isl::Cutoff(a_seen.light.get());
				// as it was, a cutoff of exactly 1 (the shader's own) included
				LightKit::Isl::SetCutoff(a_seen.light.get(), a_seen.cutoff.Restore(cutoffBefore), LightKit::Isl::kLowestCutoff, LightKit::Isl::kUnsetCutoff);
				Plugin::NoteCutoffWrite(a_seen.light.get(), cutoffBefore, LightKit::Isl::Cutoff(a_seen.light.get()));
			}
			if (a_seen.color.touched) {
				const RE::NiColor colorBefore = data.diffuse;
				data.diffuse = a_seen.color.Restore(colorBefore);
				Plugin::NoteColorWrite(a_seen.light.get(), colorBefore, data.diffuse);
			}
		}

		void RestoreShader(ShaderSeen& a_seen)
		{
			if (a_seen.enbGlow) {
				a_seen.enbGlow->local.scale = a_seen.glowScale.Restore(a_seen.enbGlow->local.scale);
			}
			// a finished effect's shader data may already be gone: nothing to put back on it
			auto* data = a_seen.effect && !a_seen.effect->finished ? a_seen.effect->effectShaderData : nullptr;
			if (data) {
				data->fillColor.alpha = a_seen.fill.Restore(data->fillColor.alpha);
				data->rimColor.alpha = a_seen.rim.Restore(data->rimColor.alpha);
			}
		}

		RE::BSEffectShaderMaterial* EffectMaterial(RE::BSShaderProperty* a_property)
		{
			auto* effect = netimmerse_cast<RE::BSEffectShaderProperty*>(a_property);
			return effect ? static_cast<RE::BSEffectShaderMaterial*>(effect->GetBaseMaterial()) : nullptr;
		}

		void RestoreArt(ArtSeen& a_seen)
		{
			if (auto* material = a_seen.property ? EffectMaterial(a_seen.property.get()) : nullptr) {
				material->baseColorScale = a_seen.scale.Restore(material->baseColorScale);
			}
		}

		// every glowing mesh of an enchantment art takes the hand's brightness (never past its own: a pulse or flare can
		// bring a dimmed glow back up, not over-brighten it)
		void DimArt(RE::NiAVObject* a_model, float a_brightness)
		{
			const float k = std::clamp(a_brightness, 0.0f, 1.0f);
			RE::BSVisit::TraverseScenegraphGeometries(a_model, [&](RE::BSGeometry* a_geometry) {
				auto* shader = a_geometry ? a_geometry->GetGeometryRuntimeData().shaderProperty.get() : nullptr;
				if (auto* material = EffectMaterial(shader)) {
					auto [it, added] = gArt.try_emplace(material);
					if (added) {
						it->second.property.reset(shader);
					}
					it->second.frame = gFrame;
					material->baseColorScale = it->second.scale.Apply(material->baseColorScale, k, gFrame);
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
		}

		// every NiPointLight under a root takes this hand's numbers; returns how many
		std::size_t ApplyUnder(RE::NiAVObject* a_root, const HandTrack& a_hand)
		{
			std::size_t n = 0;
			if (!a_root) {
				return n;
			}
			RE::BSVisit::TraverseScenegraphLights(a_root, [&](RE::NiPointLight* a_light) {
				if (a_light) {
					if (!gLights.contains(a_light) && DebugLogOn()) {
						std::string chain;
						for (auto* p = a_light->parent; p && chain.size() < 200; p = p->parent) {
							chain += std::format(" < {}", p->name.empty() ? "(unnamed)" : p->name.c_str());
						}
						SKSE::log::info("  new light under {}: {}{}", a_root->name.empty() ? "(unnamed)" : a_root->name.c_str(),
							a_light->name.empty() ? "(unnamed)" : a_light->name.c_str(), chain);
					}
					ApplyLight(a_light, a_hand);
					++n;
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			return n;
		}

		// an effect root that sits in a weapon part was searched with the part: searched again it would count its lights twice
		[[nodiscard]] bool UnderAny(const RE::NiAVObject* a_node, const std::array<RE::NiAVObject*, 2>& a_parts)
		{
			std::size_t depth = 0;
			for (const auto* n = a_node; n && depth < 64; n = n->parent, ++depth) {
				if (std::ranges::find(a_parts, n) != a_parts.end()) {
					return true;
				}
			}
			return false;
		}

		// the lights a plugin noted for this hand (NoteHandLight, before the pass): this frame's or last, still in the scene
		void ApplyNoted(const RE::Actor* a_actor, HandTrack& a_hand)
		{
			const auto it = gNotedLights.find(ItemKey(a_actor, a_hand.left));
			if (it == gNotedLights.end()) {
				return;
			}
			for (const auto& root : it->second) {
				if (root.node && root.node->parent && gFrame - root.frame <= 1) {
					++a_hand.roots;
					a_hand.lights += ApplyUnder(root.node.get(), a_hand);
				}
			}
		}

		void ApplyHand(RE::Actor* a_actor, HandTrack& a_hand)
		{
			a_hand.lights = a_hand.roots = 0;
			const auto*                    weapon = a_hand.reading.weapon;
			std::array<RE::NiAVObject*, 2> parts{ WeaponPart(a_actor, false, a_hand.left, weapon), nullptr };
			if (a_actor->IsPlayerRef()) {
				parts[1] = WeaponPart(a_actor, true, a_hand.left, weapon);
			}
			for (auto* part : parts) {
				if (part) {
					++a_hand.roots;
					a_hand.lights += ApplyUnder(part, a_hand);
				}
			}
			std::erase_if(a_hand.effectRoots, [](const Root& r) { return !r.node || gFrame - r.frame > kKeepFrames; });
			for (auto& root : a_hand.effectRoots) {
				if (!UnderAny(root.node.get(), parts)) {
					++a_hand.roots;
					a_hand.lights += ApplyUnder(root.node.get(), a_hand);
				}
			}
			ApplyNoted(a_actor, a_hand);
		}

		// the actors whose hands are read this frame, in a list kept from frame to frame (no allocation once it has grown)
		std::vector<RE::NiPointer<RE::Actor>> gActors;  // emptied by ReleaseAll, so no actor is held across a load

		std::vector<RE::NiPointer<RE::Actor>>& Actors(Who a_who)
		{
			auto& out = gActors;
			out.clear();
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (player && player->Is3DLoaded()) {
				out.emplace_back(player);
			}
			if (a_who != Who::kPlayer) {
				if (auto* lists = RE::ProcessLists::GetSingleton()) {
					for (auto& handle : lists->highActorHandles) {
						auto actor = handle.get();
						if (actor && actor.get() != player && (a_who == Who::kEveryone || actor->IsPlayerTeammate()) && actor->Is3DLoaded() && !actor->IsDead()) {
							out.push_back(std::move(actor));
						}
					}
				}
			}
			return out;
		}

		// the hands' pass sleeps on this (under gLock): no light or glow of ours left to put back, and no hand active but a spell with the
		// hands down, which has nothing to follow until its light is made again (HandLit, AfterCaster: a spell's draw sends no event)
		[[nodiscard]] bool NothingHeld()
		{
			return gLights.empty() && gShaders.empty() && gArt.empty() && std::ranges::none_of(gHands, [](const auto& a_hand) {
				const auto& h = a_hand.second;
				if (!h.active || !h.spell) {
					return h.active;
				}
				const auto  actor = h.actor.get();
				const auto* state = actor ? actor->AsActorState() : nullptr;
				return state && state->GetWeaponState() != RE::WEAPON_STATE::kSheathed;
			});
		}

		// a hand whose numbers cannot move, at full: a spell until the game writes magicka, a weapon until its holder's hit (TESHitEvent; a real hit
		// takes the charge with no write the slots below hear) or a write of its charge. Not a staff while out: its charge goes with the cast, with no
		// hit. Not a bound weapon: its time runs sheathed too
		[[nodiscard]] bool AtRest(const HandTrack& a_hand) noexcept
		{
			const auto* weapon = a_hand.reading.weapon;
			// a hand another mod dims is not at rest: Light Placer writes its flickering lights again every frame
			return a_hand.share >= 1.0f && Glow::RestsAtFull(a_hand.spell, a_hand.reading.bound, weapon && weapon->IsStaff() && !a_hand.sheathed, a_hand.fraction, a_hand.out);
		}

		// what can put something of ours in a hand: an equip, a draw, sheathe or cast (SKSE's action events), an actor loading, her cell
		// changing, a hand newly lit (a spell's draw sends no action event). Any thread: one flag, the main thread's pass reads the hands
		std::atomic<bool> gHandsAsleep{ false }, gHandsWake{ false };
		std::atomic<Who>  gWatched{ Who::kPlayer };   // Whose: another actor's value or leaving wakes the pass only when it follows others
		std::atomic<bool> gNothingToFollow{ false };  // asleep with nothing held: a value write has no hand to wake it for
		std::uint32_t     gRestPasses = 0;            // passes in a row with every hand at rest (main thread)

		std::atomic<std::uint32_t> gUpdates{ 0 };  // player updates, asleep or not: what "the update before" means to gLit
		std::mutex                 gLitLock;       // gLit's alone; nothing else is taken under it
		Glow::LitCasters           gLit;           // the followed hands' casters lit at their last update (AfterCaster)

		// an actor the pass follows (Whose): only its equip, action, hit or 3D can change a hand the pass reads. A Lights by Item choice reaches any
		// actor's light, whoever Whose names, and only a wake takes it there. Any thread
		[[nodiscard]] bool Followed(const RE::TESObjectREFR* a_ref) noexcept
		{
			if (!a_ref) {
				return false;
			}
			if (a_ref->IsPlayerRef() || Items::AnyChoice()) {
				return true;
			}
			const auto  who = gWatched.load(std::memory_order_relaxed);
			const auto* actor = who == Who::kPlayer ? nullptr : a_ref->As<RE::Actor>();
			return actor && (who == Who::kEveryone || actor->IsPlayerTeammate());
		}

		class HandWatch final :
			public RE::BSTEventSink<RE::TESEquipEvent>,
			public RE::BSTEventSink<RE::BGSActorCellEvent>,
			public RE::BSTEventSink<SKSE::ActionEvent>,
			public RE::BSTEventSink<RE::TESHitEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::TESEquipEvent* a_event, RE::BSTEventSource<RE::TESEquipEvent>*) override
			{
				if (a_event && Followed(a_event->actor.get())) {
					WakeHands();
				}
				return RE::BSEventNotifyControl::kContinue;
			}

			RE::BSEventNotifyControl ProcessEvent(const RE::TESHitEvent* a_event, RE::BSTEventSource<RE::TESHitEvent>*) override
			{
				if (a_event && Followed(a_event->cause.get())) {
					WakeHands();
				}
				return RE::BSEventNotifyControl::kContinue;
			}

			RE::BSEventNotifyControl ProcessEvent(const RE::BGSActorCellEvent*, RE::BSTEventSource<RE::BGSActorCellEvent>*) override
			{
				WakeHands();
				return RE::BSEventNotifyControl::kContinue;
			}

			RE::BSEventNotifyControl ProcessEvent(const SKSE::ActionEvent* a_event, RE::BSTEventSource<SKSE::ActionEvent>*) override
			{
				if (a_event && Followed(a_event->actor)) {
					WakeHands();
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		// a spell hand at rest has nothing to follow until its magicka is written (a weapon's: its item charge), and the game writes a value through
		// these four slots of its ActorValueOwner (Actor Value Generator and Valhalla Combat hook the same). Any thread: one flag
		template <class Owner>
		struct ValueWrites
		{
			static void Noted(RE::ActorValueOwner* a_this, RE::ActorValue a_value)
			{
				if ((a_value != RE::ActorValue::kMagicka && a_value != RE::ActorValue::kRightItemCharge && a_value != RE::ActorValue::kLeftItemCharge) ||
					gNothingToFollow.load(std::memory_order_relaxed)) {
					return;
				}
				if constexpr (!std::is_same_v<Owner, RE::PlayerCharacter>) {
					const auto  who = gWatched.load(std::memory_order_relaxed);
					const auto* actor = who == Who::kPlayer ? nullptr : skyrim_cast<RE::Actor*>(a_this);
					if (!actor || (who != Who::kEveryone && !actor->IsPlayerTeammate())) {
						return;
					}
				}
				WakeHands();
			}

			template <std::size_t Slot>
			struct Plain
			{
				static void thunk(RE::ActorValueOwner* a_this, RE::ActorValue a_value, float a_amount)
				{
					func(a_this, a_value, a_amount);
					Noted(a_this, a_value);
				}
				static inline REL::Relocation<decltype(thunk)> func;
			};

			static void Mod(RE::ActorValueOwner* a_this, RE::ACTOR_VALUE_MODIFIER a_modifier, RE::ActorValue a_value, float a_amount)
			{
				mod(a_this, a_modifier, a_value, a_amount);
				Noted(a_this, a_value);
			}
			static inline REL::Relocation<decltype(Mod)> mod;

			static void Install()
			{
				REL::Relocation<std::uintptr_t> vtbl{ Owner::VTABLE[5] };
				Plain<0x4>::func = vtbl.write_vfunc(0x4, Plain<0x4>::thunk);
				Plain<0x5>::func = vtbl.write_vfunc(0x5, Plain<0x5>::thunk);
				mod = vtbl.write_vfunc(0x6, Mod);
				Plain<0x7>::func = vtbl.write_vfunc(0x7, Plain<0x7>::thunk);
			}
		};

		void Sweep()
		{
			for (auto it = gLights.begin(); it != gLights.end();) {
				auto&      seen = it->second;
				const bool gone = !seen.light || seen.light->GetRefCount() <= 1;  // only we still hold it: it has left the game
				if (gone || gFrame - seen.frame > kKeepFrames) {
					if (!gone) {
						RestoreLight(seen);
					}
					it = gLights.erase(it);
				} else {
					++it;
				}
			}
			for (auto it = gShaders.begin(); it != gShaders.end();) {
				if (gFrame - it->second.frame > kKeepFrames) {
					RestoreShader(it->second);
					it = gShaders.erase(it);
				} else {
					++it;
				}
			}
			for (auto it = gArt.begin(); it != gArt.end();) {
				if (gFrame - it->second.frame > kKeepFrames) {
					RestoreArt(it->second);
					it = gArt.erase(it);
				} else {
					++it;
				}
			}
			std::erase_if(gHands, [](const auto& kv) { return gFrame - kv.second.frame > kForgetHand; });
		}

		// by the actor's address, not its handle: this runs on any thread (the effect hooks), and making or reading a handle is
		// the main thread's to do. A walk of this frame's active weapon hands only (gActiveList). Under gLock.
		HandTrack* ActiveHand(const RE::Actor* a_actor, bool a_left)
		{
			if (!a_actor) {
				return nullptr;
			}
			for (auto* h : gActiveList) {
				if (h->left == a_left && h->actorSeen == a_actor) {
					return h;
				}
			}
			return nullptr;
		}

		// this frame's spell hand of an actor, by its address (a self-cast glow; the effect hooks run on any thread). Under gLock.
		HandTrack* ActiveSpellHand(const RE::Actor* a_actor, bool a_left)
		{
			for (auto& [key, h] : gHands) {
				if (h.spell && h.active && h.left == a_left && h.actorSeen == a_actor && gFrame - h.frame <= 1) {
					return &h;
				}
			}
			return nullptr;
		}

		// the effect's weapon-enchantment controller by its vtable, no RTTI cast (the hooks ask this of every effect in the world);
		// no class of the game derives from it (its own type info), so it matches exactly what skyrim_cast matched
		[[nodiscard]] RE::WeaponEnchantmentController* WeaponEnchantmentOf(RE::ReferenceEffectController* a_ctrl)
		{
			if (!a_ctrl) {
				return nullptr;
			}
			static const REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_WeaponEnchantmentController[0] };
			std::uintptr_t                               first = 0;
			std::memcpy(&first, static_cast<const void*>(a_ctrl), sizeof(first));  // its vtable pointer, read as plain bytes
			return first == vtbl.address() ? static_cast<RE::WeaponEnchantmentController*>(a_ctrl) : nullptr;
		}

		// the hand an enchantment effect belongs to, and its actor; false when it is not a weapon enchantment's
		bool HandOfEffect(RE::ReferenceEffect* a_effect, RE::Actor*& a_actor, bool& a_left, RE::NiAVObject*& a_root)
		{
			auto* ctrl = a_effect ? WeaponEnchantmentOf(a_effect->controller) : nullptr;
			if (!ctrl || !ctrl->target || !ctrl->caster) {
				return false;
			}
			a_actor = ctrl->target;
			a_left = ctrl->caster->castingSource == RE::MagicSystem::CastingSource::kLeftHand;
			a_root = ctrl->attachRoot.get();
			return true;
		}

		[[nodiscard]] RE::ActiveEffectReferenceEffectController* SpellEffectOf(RE::ReferenceEffectController* a_ctrl)
		{
			if (!a_ctrl) {
				return nullptr;
			}
			static const REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_ActiveEffectReferenceEffectController[0] };
			std::uintptr_t                               first = 0;
			std::memcpy(&first, static_cast<const void*>(a_ctrl), sizeof(first));
			return first == vtbl.address() ? static_cast<RE::ActiveEffectReferenceEffectController*>(a_ctrl) : nullptr;
		}

		// a spell's glow on the one who cast it from a hand (a self heal): that hand, its caster and the glow's own spell; false
		// for anything else
		bool HandOfSelfSpell(RE::ReferenceEffect* a_effect, RE::Actor*& a_actor, bool& a_left, const RE::MagicItem*& a_spell)
		{
			using Source = RE::MagicSystem::CastingSource;
			auto* ctrl = a_effect ? SpellEffectOf(a_effect->controller) : nullptr;
			auto* effect = ctrl ? ctrl->effect : nullptr;
			if (!effect || (effect->castingSource != Source::kLeftHand && effect->castingSource != Source::kRightHand)) {
				return false;
			}
			// the actor's own override: the effect holds his MagicTarget part, and CommonLib's GetTargetActor at our pin returns that part as the actor
			auto*      stats = effect->target ? effect->target->GetTargetStatsObject() : nullptr;
			auto*      target = stats ? stats->As<RE::Actor>() : nullptr;
			const auto caster = effect->GetCasterActor();
			if (!target || caster.get() != target) {
				return false;
			}
			a_actor = target;
			a_left = effect->castingSource == Source::kLeftHand;
			a_spell = effect->spell;
			return true;
		}

		// with the debug log on, when a weapon starts being tracked: every light hanging anywhere on the actor, with the nodes
		// above it - so a hand that finds 0 lights says where the lights ARE (a lighting mod hanging them somewhere new)
		void LogActorLights(RE::Actor* a_actor)
		{
			std::size_t n = 0;
			for (const bool first : { false, true }) {
				auto* root = a_actor->Get3D(first);
				if (!root || (first && !a_actor->IsPlayerRef())) {
					continue;
				}
				RE::BSVisit::TraverseScenegraphLights(root, [&](RE::NiPointLight* a_light) {
					if (a_light && n < 16) {
						++n;
						std::string chain;
						for (auto* p = a_light->parent; p && chain.size() < 160; p = p->parent) {
							chain += std::format(" < {}", p->name.empty() ? "(unnamed)" : p->name.c_str());
						}
						const auto& d = a_light->GetLightRuntimeData();
						SKSE::log::info("  light {} ({} view): {}{} | fade {:.2f} radius {:.0f}", n, first ? "first" : "third",
							a_light->name.empty() ? "(unnamed)" : a_light->name.c_str(), chain, d.fade, d.radius.x);
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				});
			}
			SKSE::log::info("  {} light(s) on {} in all", n, a_actor->GetName());
		}

		// every light, shader and art mesh back as we found it, and let go
		void PutBack()
		{
			for (auto& [light, seen] : gLights) {
				RestoreLight(seen);
			}
			for (auto& [key, seen] : gShaders) {
				RestoreShader(seen);
			}
			for (auto& [key, seen] : gArt) {
				RestoreArt(seen);
			}
			gLights.clear();
			gShaders.clear();
			gArt.clear();
		}

		// and every hand forgotten (switched off, a load)
		void RestoreAll()
		{
			PutBack();
			gHands.clear();
			gActiveList.clear();
			gActiveHands = 0;
			gActiveSpellHands = 0;
		}

		// the share of full another mod holds a hand's casting light at: its dimmer's (LightKit::ForeignDimShare), else 0 when the light's
		// own value (OwnFadeHeld) is 0 - Baked Goods lights a spell drawn while sneaking at fade 0 with no dimmer. Under gLock
		[[nodiscard]] float CasterShareNow(RE::NiPointLight* a_light)
		{
			if (!a_light) {
				return 1.0f;
			}
			if (a_light->controllers) {
				return LightKit::ForeignDimShare(a_light);
			}
			return OwnFadeHeld(a_light, a_light->GetLightRuntimeData().fade) > 0.0f ? 1.0f : 0.0f;
		}

		// the lights under a hand's magic node that the pass does not hold take a_share of their own value; at full they are given
		// back and forgotten (under gLock)
		void ShareUnder(RE::NiAVObject* a_root, const RE::NiPointLight* a_skip, float a_share)
		{
			if (!a_root) {
				return;
			}
			RE::BSVisit::TraverseScenegraphLights(a_root, [&](RE::NiPointLight* a_light) {
				if (!a_light || a_light == a_skip || gLights.contains(a_light) || HandMerge::Holds(a_light)) {
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				auto it = gShared.find(a_light);
				// unseen a while: possibly another light at a reused address - its record is dropped, never read
				if (it != gShared.end() && gFrame - it->second.frame > kSharedStale) {
					gShared.erase(it);
					it = gShared.end();
				}
				if (a_share >= 1.0f) {
					if (it != gShared.end()) {
						UnShare(a_light, it->second);
						gShared.erase(it);
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				// an item's Off holds it at 0: nothing to share, and that 0 is not its own value. Its entry keeps the base for the Auto
				if (Items::OffHeld(a_light)) {
					if (it != gShared.end()) {
						it->second.frame = gFrame;
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				if (it == gShared.end()) {
					// never a clear: a live light still dimmed would be read back as its own value and dimmed again. Only entries
					// unseen for a while go (never read through, only forgotten); with none such, this light is left as it is
					if (gShared.size() >= kMostShared) {
						std::erase_if(gShared, [](const auto& a_entry) { return gFrame - a_entry.second.frame > kSharedStale; });
						if (gShared.size() >= kMostShared) {
							return RE::BSVisit::BSVisitControl::kContinue;
						}
					}
					it = gShared.emplace(a_light, ShareSeen{}).first;
				}
				auto& seen = it->second;
				seen.frame = gFrame;
				const auto turn = LightKit::Turn();
				auto&      fade = a_light->GetLightRuntimeData().fade;
				if (fade != seen.written) {
					seen.base = fade;  // Light Placer's (or the Brightness pass's) value this frame, not ours
				}
				const float before = fade;
				fade = seen.base * a_share;
				seen.written = fade;
				Plugin::NoteFadeWrite(a_light, before, fade);
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			gAnyShared.store(!gShared.empty(), std::memory_order_relaxed);
		}

		// one spell hand, one frame (from UpdateHands, under the lock)
		void UpdateSpellHand(RE::Actor* a_actor, bool a_left, const Settings& a_s, float a_delta, bool a_previewOn, bool a_previewToggled,
			float a_previewFraction)
		{
			auto& h = gHands[SpellKey(a_actor->GetHandle(), a_left)];
			h.actor = a_actor->GetHandle();
			h.key = SpellKey(h.actor, a_left);
			h.actorSeen = a_actor;
			h.left = a_left;
			h.spell = true;
			h.frame = gFrame;
			h.share = 1.0f;
			h.shareSkip = nullptr;
			SpellHand sp;
			if (!ReadSpellHand(a_actor, a_left, sp)) {
				h.active = false;
				h.weapon = nullptr;
				h.reading = {};
				return;
			}
			h.reading = {};
			h.reading.tracked = true;
			h.reading.current = sp.current;
			h.reading.max = sp.max;
			h.reading.fraction = sp.fraction;
			if (h.kindSpell != sp.spell || h.kindID != sp.spell->GetFormID()) {  // the kind changes only with the spell
				h.kindSpell = sp.spell;
				h.kindID = sp.spell->GetFormID();
				h.kind = KindOf(sp.spell);
			}
			const Kind kind = h.kind;
			h.fire = kind.element == Element::kFire;
			if (const auto off = KindOff(a_s, kind); !off.empty()) {
				if (h.active || h.weapon != sp.spell) {
					h.weaponLabel = Label(sp.spell);
					h.verdict.why = off;
					if (a_s.debugLog) {
						SKSE::log::info("{} {} hand: spell left alone | {} - {}", a_actor->GetName(), a_left ? "left" : "right", h.weaponLabel, off);
					}
				}
				h.active = false;
				h.weapon = sp.spell;
				return;
			}
			h.fraction = a_previewOn ? Glow::Clamp01(a_previewFraction) : sp.fraction;
			h.hudFraction = h.fraction;
			if (a_previewToggled) {
				h.glow.lastFraction = h.fraction;
			}
			h.verdict.tuning = a_s.tuning;
			h.verdict.mode = Mode::kCharge;
			h.verdict.why = "spell - follows magicka";
			if (!h.active || h.weapon != sp.spell) {
				h.weapon = sp.spell;
				h.glow.Reset(h.fraction, static_cast<std::uint32_t>(SpellKey(h.actor, a_left) * 2654435761u));
				h.actorName = a_actor->GetName();
				h.weaponLabel = Label(sp.spell);
				h.enchLabel = "(spell - follows magicka)";
				if (a_s.debugLog) {
					SKSE::log::info("{} {} hand: spell now tracked | {} - magicka {:.0f}/{:.0f}", h.actorName, a_left ? "left" : "right",
						h.weaponLabel, sp.current, sp.max);
				}
			}
			h.active = true;
			// magicka spent on a cast is not a hit, nor magicka coming back a soul gem: no pulse, no flare
			h.out = Glow::Step(a_s.tuning, h.glow, h.fraction, a_delta, true);
			// another mod dims the game's casting light (Baked Goods): the hand's lights of ours follow it by the same share
			h.share = CasterShareNow(sp.casterLight);
			h.shareSkip = sp.casterLight;
			h.lights = h.roots = 0;
			for (auto* node : sp.nodes) {
				if (!node) {
					continue;
				}
				++h.roots;
				h.lights += ApplyUnder(node, h);
				if (a_s.dimShader) {
					DimArt(node, h.out.brightness);  // the casting art's glow on the hand
				}
			}
			if (sp.casterLight) {
				// the game's casting light: it may hang under the magic node (then this is the same light again, which
				// Glow::Scaled never compounds) or elsewhere
				if (!gLights.contains(sp.casterLight) || gLights[sp.casterLight].frame != gFrame) {
					++h.lights;
				}
				ApplyLight(sp.casterLight, h);
			}
			ApplyNoted(a_actor, h);
		}

		// a hand's color as its lights are made or chosen (before any cooling): the brightest light the pass scaled for that hand this
		// frame, brought to a top channel of 1 - what Reticle Arcs' bars wear (FadeArcs.cpp). None: no lit light of the hand
		// found this frame. Main thread, under gLock
		std::optional<Glow::Rgb> HandColor(std::uint64_t a_key)
		{
			RE::NiColor best{};
			float       most = 0.0f;
			bool        chosen = false;  // the player's own color is shown as chosen
			for (const auto& [light, seen] : gLights) {
				if (!light || seen.hand != a_key || seen.frame != gFrame) {
					continue;
				}
				// Lights by Item writes after this: the color it chose is what the light shows, whatever the pass has just put under it
				const auto        worn = Items::WornOn(light);
				const RE::NiColor c = worn ? worn->choice : seen.color.touched ? seen.color.base :
				                                                                 light->GetLightRuntimeData().diffuse;
				const float       s = std::fabs(seen.shownFade) * (std::max)({ c.red, c.green, c.blue });
				if (std::isfinite(s) && s > most) {
					most = s;
					best = c;
					chosen = worn.has_value();
				}
			}
			const float top = (std::max)({ best.red, best.green, best.blue });
			if (!(top > 0.02f) || !std::isfinite(top)) {
				return std::nullopt;
			}
			const Glow::Rgb own{ best.red, best.green, best.blue };
			const auto      shown = chosen ? own : Glow::AsSeen(own);
			return Glow::Rgb{ shown.r / top, shown.g / top, shown.b / top };
		}

		// the shout the player has ready: the light its first word's spell wears - an effect's own light, else the light of
		// the projectile it fires (Reticle Arcs' shout bar in our color too). None for a power or a shout
		// with no light; on Illuminated a light the plugin replaced reads as its own copy, so the bar wears the color we draw.
		std::optional<Glow::Rgb> ShoutColor(RE::PlayerCharacter* a_player)
		{
			const auto* power = a_player ? a_player->GetActorRuntimeData().selectedPower : nullptr;
			const auto* shout = power ? power->As<RE::TESShout>() : nullptr;
			const auto* spell = shout ? shout->variations[0].spell : nullptr;
			if (!spell) {
				return std::nullopt;
			}
			const auto colorOf = [](const RE::TESObjectLIGH* a_light) -> std::optional<Glow::Rgb> {
				if (!a_light) {
					return std::nullopt;
				}
				const auto& c = a_light->data.color;
				const float top = static_cast<float>((std::max)({ c.red, c.green, c.blue }));
				if (top <= 5.0f) {
					return std::nullopt;
				}
				const auto shown = Glow::AsSeen({ c.red / 255.0f, c.green / 255.0f, c.blue / 255.0f });
				return Glow::Rgb{ shown.r * 255.0f / top, shown.g * 255.0f / top, shown.b * 255.0f / top };
			};
			for (const auto* effect : spell->effects) {
				const auto* base = effect ? effect->baseEffect : nullptr;
				if (!base) {
					continue;
				}
				if (const auto own = colorOf(base->data.light)) {
					return own;
				}
				if (const auto* proj = base->data.projectileBase) {
					if (const auto fired = colorOf(proj->data.light)) {
						return fired;
					}
				}
			}
			return std::nullopt;
		}

		// what the HUD shows this frame: the player's hands that fade (not one left alone), the switches, and whether her
		// weapons or spells are out (the gems and Reticle Arcs' bars show only then). Main thread, under gLock.
		// a HUD toggle mod (Toggle UI's F6) takes the HUD movie's root alpha to 0 and leaves the menus showing; read before gLock
		[[nodiscard]] bool HudMovieHidden()
		{
			auto*        ui = RE::UI::GetSingleton();
			const auto   menu = ui ? ui->GetMenu<RE::HUDMenu>() : nullptr;
			RE::GFxValue alpha;
			return menu && menu->uiMovie && menu->uiMovie->GetVariable(&alpha, "_root._alpha") && alpha.IsNumber() && alpha.GetNumber() < 1.0;
		}

		// where the HUD draws its own charge meters and its health / magicka / stamina bars, as shares of the screen: the game's
		// HUD movie and the HUDs that replace it (SkyHUD, Vel'dun UI, Norden UI) keep these members on their HUD object, and HUD NG
		// moves the parts themselves, so the gems follow both. UI thread (AskHudBoxes), asked when the gems appear and when a menu
		// closes (HUD NG's editor among them), never every frame
		[[nodiscard]] Glow::HudBoxes ReadHudBoxes()
		{
			Glow::HudBoxes out{};
			auto*          ui = RE::UI::GetSingleton();
			const auto     menu = ui ? ui->GetMenu<RE::HUDMenu>() : nullptr;
			auto*          movie = menu ? menu->uiMovie.get() : nullptr;
			RE::GFxValue   root;
			if (!movie || !movie->GetVariable(&root, "_root")) {
				return out;
			}
			const auto frame = movie->GetVisibleFrameRect();
			const auto box = [&](const char* a_path) {
				RE::GFxValue clip;
				RE::GFxValue bounds;
				if (!movie->GetVariable(&clip, a_path) || !clip.IsDisplayObject() || !clip.Invoke("getBounds", &bounds, &root, 1) || !bounds.IsObject()) {
					return Glow::HudBox{};
				}
				constexpr std::array<const char*, 4> kSides{ "xMin", "yMin", "xMax", "yMax" };
				std::array<double, 4>                side{};
				for (std::size_t i = 0; i < kSides.size(); ++i) {
					RE::GFxValue v;
					if (!bounds.GetMember(kSides[i], &v) || !v.IsNumber()) {
						return Glow::HudBox{};
					}
					side[i] = v.GetNumber();
				}
				return Glow::BoxOnScreen(side[0], side[1], side[2], side[3], frame.left, frame.top, frame.right, frame.bottom);
			};
			out.meters = { box("_root.HUDMovieBaseInstance.LeftChargeMeterAnim"), box("_root.HUDMovieBaseInstance.RightChargeMeterAnim") };
			out.bars = { box("_root.HUDMovieBaseInstance.Health"), box("_root.HUDMovieBaseInstance.Magica"), box("_root.HUDMovieBaseInstance.Stamina") };
			return out;
		}

		// the HUD movie is the UI thread's: its read runs as one UI task, at most one queued at a time
		void AskHudBoxes()
		{
			if (gBoxesAsked.exchange(true, std::memory_order_relaxed)) {
				return;
			}
			auto* tasks = SKSE::GetTaskInterface();
			if (!tasks) {
				gBoxesAsked.store(false, std::memory_order_relaxed);
				return;
			}
			tasks->AddUITask([session = gHudSession.load(std::memory_order_relaxed)] {
				bool read = false;
				LightKit::Guarded("fading: HUD boxes", [session, &read] {
					const auto             boxes = ReadHudBoxes();
					const std::scoped_lock lock{ gBoxLock };
					read = true;
					if (session != gHudSession.load(std::memory_order_relaxed)) {
						return;  // the old game's HUD: its boxes and its pending flag are not the new one's
					}
					gHudBoxes = boxes;
					gBoxesAsked.store(false, std::memory_order_relaxed);
				});
				// a read that threw is asked again by the next pass
				if (!read) {
					// the same session asks again on its next frame with gems; an old session's failed task leaves the new one's ask alone
					const std::scoped_lock lock{ gBoxLock };
					if (session == gHudSession.load(std::memory_order_relaxed)) {
						gHudNew.store(true, std::memory_order_relaxed);
						gBoxesAsked.store(false, std::memory_order_relaxed);
					}
				}
			});
		}

		void PublishHud(const Settings& a_s, bool a_hudHidden)
		{
			HudState hud;
			hud.hudHidden = a_hudHidden;
			hud.gems = a_s.enabled && a_s.hudGems;
			hud.gemSize = a_s.hudGemSize;
			hud.gemOpacity = a_s.hudGemOpacity;
			hud.gemPercent = a_s.hudGemPercent;
			hud.gemFull = a_s.hudGemFull;
			hud.gemPlace = a_s.hudGemPlace;
			{
				const std::scoped_lock lock{ gBoxLock };
				hud.boxes = gHudBoxes;
			}
			hud.low = a_s.tuning.sputterBelow;
			auto*       player = RE::PlayerCharacter::GetSingleton();
			const auto* state = player ? player->AsActorState() : nullptr;
			hud.drawn = state && state->IsWeaponDrawn();
			if (a_s.enabled) {
				for (const auto& [key, h] : gHands) {
					if (h.active && h.frame == gFrame && player && h.actorSeen == player) {
						auto& side = hud.hands[h.left ? 0 : 1];
						// a hand holds a spell OR a weapon: should both read active on one side this frame, the spell wins
						if (side.shown && side.spell && !h.spell) {
							continue;
						}
						side.shown = true;
						side.spell = h.spell;
						side.bound = h.reading.bound;
						side.fraction = Glow::Clamp01(h.hudFraction);
						side.weapon = h.reading.weapon ? h.reading.weapon->GetFormID() : 0;
						const auto color = HandColor(key);
						side.lit = color.has_value();
						side.color = color.value_or(Glow::Rgb{});
					}
				}
			}
			if (a_s.enabled) {
				const auto shout = ShoutColor(player);
				hud.shoutLit = shout.has_value();
				hud.shoutColor = shout.value_or(Glow::Rgb{});
			}
			gGemsShown.store(GemShows(hud, hud.hands[0]) || GemShows(hud, hud.hands[1]), std::memory_order_relaxed);
			std::lock_guard lock(gHudLock);
			gHud = hud;
		}

		void LogHand(const HandTrack& a_h, std::string_view a_what, bool a_on)
		{
			if (a_on) {
				SKSE::log::info("{} {} hand: {} | {} | {} - charge {:.0f}/{:.0f} ({:.0f}%) - {}", a_h.actorName, a_h.left ? "left" : "right",
					a_what, Label(a_h.reading.weapon), Label(a_h.reading.ench), a_h.reading.current, a_h.reading.max,
					a_h.fraction * 100.0f, a_h.verdict.why);
			}
		}
	}

	void WakeHands() noexcept
	{
		gHandsWake.store(true, std::memory_order_relaxed);
	}

	void HandLit(const RE::TESObjectREFR* a_ref) noexcept
	{
		if (Followed(a_ref)) {
			WakeHands();
		}
	}

	bool HandsAsleep() noexcept
	{
		return gHandsAsleep.load(std::memory_order_relaxed);
	}

	bool ShaderGlowsWanted() noexcept
	{
		return gActiveHands.load(std::memory_order_relaxed) > 0 || gActiveSpellHands.load(std::memory_order_relaxed) > 0;
	}

	bool ReapplyWanted() noexcept
	{
		return !gHandsAsleep.load(std::memory_order_relaxed) || Items::Holding();
	}

	void WatchHands()
	{
		static HandWatch watch;
		if (auto* events = RE::ScriptEventSourceHolder::GetSingleton()) {
			events->AddEventSink<RE::TESEquipEvent>(&watch);
			events->AddEventSink<RE::TESHitEvent>(&watch);
		}
		if (auto* actions = SKSE::GetActionEventSource()) {
			actions->AddEventSink(&watch);
		}
		if (auto* player = RE::PlayerCharacter::GetSingleton()) {
			player->AsBGSActorCellEventSource()->AddEventSink(&watch);
		}
		ValueWrites<RE::PlayerCharacter>::Install();
		ValueWrites<RE::Character>::Install();
	}

	bool EffectsWanted() noexcept
	{
		return gActiveHands.load(std::memory_order_relaxed) != 0 || gItemRootsWanted.load(std::memory_order_relaxed) || Items::Holding();
	}

	namespace
	{
		// what the fading preview asks of every hand this frame (read once, before the hands)
		struct FrameAsks
		{
			bool  previewOn{ false };
			bool  previewToggled{ false };
			bool  pulse{ false };
			bool  flare{ false };
			float previewFraction{ 0.0f };
		};

		// the HUD's alpha is a Flash read, dear for one number: only while a gem of ours can draw over the HUD, at once when
		// gems appear, then every fourth frame - the gem still hides with the HUD within a few frames. Never while the HUD's
		// own movie holds the gems (FadeHudGem.cpp): they hide and fade with it by themselves. Before gLock (a game read)
		bool HudHiddenNow(const Settings& a_s, bool& a_gems)
		{
			static bool          hudHiddenWas = false;
			static bool          gemsWere = false;
			static bool          menusWere = false;
			static std::uint32_t hudLook = 0;
			a_gems = a_s.enabled && a_s.hudGems && gGemsShown.load(std::memory_order_relaxed) && !HudGem::Live();
			bool hudHidden = false;
			if (a_gems) {
				const LightKit::Cost::Scope c{ 19, "fading: the HUD check" };
				hudHidden = !gemsWere || ++hudLook % 4 == 0 ? HudMovieHidden() : hudHiddenWas;
			}
			// the gems' place follows the HUD: read when they appear, when a menu closes (HUD NG may have moved its parts) and once
			// after a load, which left the gems showing and no menu seen closing
			const bool menus = MenusHideHud();
			const bool fresh = a_gems && gHudNew.exchange(false, std::memory_order_relaxed);
			if (a_gems && (fresh || !gemsWere || (menusWere && !menus))) {
				AskHudBoxes();
			}
			menusWere = menus;
			gemsWere = a_gems;
			hudHiddenWas = hudHidden;
			return hudHidden;
		}

		// under gLock: Lights by Item asks again this frame if it still needs its own roots (EffectRootsOf); a hand's roots not seen
		// for a few frames are let go (they hold the effects' 3D)
		void PruneRoots()
		{
			gItemRootsWanted.store(false, std::memory_order_relaxed);
			if (gFrame % 60 != 0) {
				return;
			}
			for (auto it = gItemRoots.begin(); it != gItemRoots.end();) {
				std::erase_if(it->second, [](const Root& r) { return !r.node || gFrame - r.frame > kKeepFrames; });
				it = it->second.empty() ? gItemRoots.erase(it) : std::next(it);
			}
			std::erase_if(gNotedLights, [](auto& a_kv) {
				std::erase_if(a_kv.second, [](const Root& r) { return !r.node || gFrame - r.frame > kKeepFrames; });
				return a_kv.second.empty();
			});
		}

		// under gLock: one weapon hand this frame - the reading taken before the lock, the verdict, the glow stepped onto its lights
		void UpdateWeaponHand(RE::Actor* a_actor, bool a_left, const Reading& a_reading, const Settings& a_s, float a_delta, const FrameAsks& a_asks)
		{
			auto& h = gHands[Key(a_actor->GetHandle(), a_left)];
			h.actor = a_actor->GetHandle();
			h.key = Key(h.actor, a_left);
			h.actorSeen = a_actor;
			h.left = a_left;
			h.frame = gFrame;
			h.reading = a_reading;
			if (!h.reading.tracked) {
				h.active = false;
				h.weapon = nullptr;
				h.effectRoots.clear();  // nothing of ours here: let go of the old effects' 3D
				return;
			}
			// the verdict changes only with the weapon, the settings or the rules: worked out again only then
			if (!h.verdictKnown || h.verdictWeapon != h.reading.weapon || h.verdictEnch != h.reading.ench ||
				h.verdictEnchID != (h.reading.ench ? h.reading.ench->GetFormID() : 0) || h.verdictRules != RulesGeneration() ||
				!(h.verdictSettings == a_s)) {
				h.verdict = Judge(h.reading.weapon, h.reading.ench, a_s);
				h.verdictKnown = true;
				h.verdictWeapon = h.reading.weapon;
				h.verdictEnch = h.reading.ench;
				h.verdictEnchID = h.reading.ench ? h.reading.ench->GetFormID() : 0;
				h.verdictRules = RulesGeneration();
				h.verdictSettings = a_s;
				h.weaponLabel = Label(h.reading.weapon);
				h.enchLabel = h.reading.ench ? Label(h.reading.ench) : std::string(h.reading.bound ? "(bound weapon)" : "(none)");
				h.fire = h.reading.ench && KindOf(h.reading.ench).element == Element::kFire;
			}
			if (const auto* state = a_actor->AsActorState()) {
				h.sheathed = state->GetWeaponState() == RE::WEAPON_STATE::kSheathed;
			}
			if (h.verdict.mode == Mode::kExempt) {
				if (h.active || h.weapon != h.reading.weapon) {
					h.actorName = a_actor->GetName();
					LogHand(h, "left alone", a_s.debugLog);
				}
				h.active = false;
				h.weapon = h.reading.weapon;
				h.effectRoots.clear();
				return;
			}
			const Glow::Follow follow = Glow::FollowOf(h.reading.bound, h.verdict.mode == Mode::kBound, h.reading.current,
				h.reading.max, h.verdict.boundFadeSeconds, h.reading.fraction);
			h.fraction = follow.fraction;
			if (a_asks.previewOn) {  // before a new weapon's reset, so the preview's charge is not taken as a hit or a refill
				h.fraction = Glow::Clamp01(a_asks.previewFraction);
			}
			// the gem of a bound weapon counts its spell's whole time down (the light's fraction stays full until the last seconds,
			// so a bound sword with half its time gone showed no gem)
			h.hudFraction = Glow::HudFraction(h.reading.bound, a_asks.previewOn, h.reading.current, h.reading.max, h.fraction);
			if (a_asks.previewToggled) {
				h.glow.lastFraction = h.fraction;  // the preview going on or off is not a hit or a refill either
			}
			if (!h.active || h.weapon != h.reading.weapon || h.instance != h.reading.instance) {
				h.weapon = h.reading.weapon;
				h.instance = h.reading.instance;
				h.glow.Reset(h.fraction, static_cast<std::uint32_t>(Key(h.actor, a_left) * 2654435761u));
				h.actorName = a_actor->GetName();
				LogHand(h, "now tracked", a_s.debugLog);
				if (a_s.debugLog) {
					LogActorLights(a_actor);
				}
			}
			if (a_asks.pulse) {
				h.glow.TriggerPulse(h.verdict.tuning);
			}
			if (a_asks.flare) {
				h.glow.TriggerFlare();
			}
			h.active = true;
			// a spell's time left is not a charge; nor is the preview's slider, which moves the charge by hand (its
			// buttons pulse and flare on purpose, above)
			h.out = Glow::Step(h.verdict.tuning, h.glow, h.fraction, a_delta, follow.timed || a_asks.previewOn);
			if ((h.out.pulsed || h.out.flared) && a_s.debugLog) {
				LogHand(h, h.out.pulsed ? "spent charge (pulse)" : "recharged (flare)", true);
			}
			ApplyHand(a_actor, h);
		}

		// under gLock, the frame's end: the hands not read this frame, the sweep, the lists, the HUD, Lights by Item, then rest and sleep
		void FinishFrame(const Settings& a_s, bool a_hudHidden, bool a_gems, bool a_previewOn)
		{
			// a hand not read this frame (a follower dismissed, an actor unloaded) is no longer active: the effect hooks must not
			// keep putting last frame's numbers on its lights
			for (auto& [key, hand] : gHands) {
				if (hand.frame != gFrame) {
					hand.active = false;
					hand.effectRoots.clear();  // its effects' 3D is not ours to keep
				}
			}
			const LightKit::Cost::Scope sweep{ 22, "fading: sweep, lists, HUD and Lights by Item" };
			Sweep();
			gActiveList.clear();
			std::size_t spells = 0;
			for (auto& [key, hand] : gHands) {
				if (hand.active && !hand.spell) {
					gActiveList.push_back(&hand);
				}
				spells += hand.active && hand.spell ? 1 : 0;
			}
			gActiveHands = gActiveList.size();
			gActiveSpellHands = spells;
			PublishHud(a_s, a_hudHidden);
			Items::Apply();  // last: an item's own choice wins over the fading (FadeItems.cpp)
			// asleep too with every hand at rest, once Sweep has had its passes; a gem on screen keeps the pass for its HUD check. Full is what the
			// lights already show, so the effect hooks have nothing to do either, and no actor is held
			const bool rest = !a_gems && !a_previewOn && !Items::Holding() && std::ranges::all_of(gHands, [](const auto& a_hand) { return !a_hand.second.active || AtRest(a_hand.second); });
			gRestPasses = rest ? gRestPasses + 1 : 0;
			const bool rested = gRestPasses > kKeepFrames;
			if (rested) {
				gActiveHands = 0;
				gActiveSpellHands = 0;
				gActors.clear();
				// asleep, no light of the game's is held: the scene takes a light out when its owner let go only if nothing else holds it, and one
				// that left a hand meanwhile would stay lit where it was. Found again at the next wake; the hands stay, their magicka still wakes it
				PutBack();
			}
			const bool nothing = NothingHeld();
			if ((rested || nothing) && !Items::Holding()) {
				for (auto& [key, hand] : gHands) {
					hand.effectRoots.clear();  // the effects' 3D
				}
				gItemRoots.clear();
				gNotedLights.clear();
			}
			gNothingToFollow.store(nothing, std::memory_order_relaxed);
			gHandsAsleep.store(rested || nothing, std::memory_order_relaxed);
		}
	}

	void UpdateHands(float a_delta)
	{
		// asleep: nothing of ours in any hand and nothing to put back, or every hand at rest; only what can change that wakes the pass
		// (HandWatch, ValueWrites, a hand newly lit, a setting, a load). A choice of Lights by Item or the fading preview keeps it awake
		gUpdates.fetch_add(1, std::memory_order_relaxed);
		if (gHandsAsleep.load(std::memory_order_relaxed) && !(gHandsWake.load(std::memory_order_relaxed) && gHandsWake.exchange(false, std::memory_order_relaxed)) &&
			!Items::Holding() && !PreviewState().on) {
			gActors.clear();  // asleep: nothing is read until a wake, and no actor is held meanwhile
			return;
		}
		const LightKit::Cost::Pass pass{ 15, "fading hands" };
		gHandsWake.store(false, std::memory_order_relaxed);
		if (gHandsAsleep.load(std::memory_order_relaxed)) {
			gRestPasses = 0;  // woken: what left a hand gets its passes to be let go
		}
		// every weapon hand read BEFORE the lock, on the main thread: ReadHand walks the actor's active effects, and the game's own
		// walk takes no lock (MagicTarget::VisitEffects, read in the exe), so it stays off the effect threads and out of gLock
		const auto     settingsStart = std::chrono::steady_clock::now();
		const Settings s = Config();  // one copy for the frame
		gWatched.store(s.who, std::memory_order_relaxed);
		LightKit::Cost::Note(23, "fading: the settings copy",
			std::chrono::duration<float, std::micro>(std::chrono::steady_clock::now() - settingsStart).count());
		static std::vector<std::array<Reading, 2>> readings;  // main thread; its storage kept between frames
		readings.clear();
		if (s.enabled) {
			const LightKit::Cost::Scope c{ 20, "fading: the hands read" };
			for (auto& actor : Actors(s.who)) {
				readings.push_back({ ReadHand(actor.get(), false), ReadHand(actor.get(), true) });
			}
		}
		bool            gems = false;
		const bool      hudHidden = HudHiddenNow(s, gems);
		std::lock_guard lock(gLock);
		++gFrame;
		gFrameSettings = s;
		PruneRoots();
		gEnabled = s.enabled;
		gDimShader = s.dimShader;
		if (!s.enabled) {
			RestoreAll();
			PublishHud(s, hudHidden);
			Items::Apply();  // Lights by Item works with Fading off too
			gNothingToFollow.store(NothingHeld(), std::memory_order_relaxed);
			gHandsAsleep.store(gNothingToFollow.load(std::memory_order_relaxed), std::memory_order_relaxed);
			return;
		}
		auto&       preview = PreviewState();
		const bool  pulseNow = preview.pulse.exchange(false);
		const bool  previewOn = preview.on;
		static bool previewWas = false;
		const bool  previewToggled = previewOn != previewWas;
		previewWas = previewOn;
		const FrameAsks asks{ previewOn, previewToggled, pulseNow, preview.flare.exchange(false), preview.fraction };
		for (std::size_t i = 0; i < gActors.size() && i < readings.size(); ++i) {
			for (const bool left : { false, true }) {
				UpdateWeaponHand(gActors[i].get(), left, readings[i][left ? 1 : 0], s, a_delta, asks);
			}
		}
		// the spells in hand: their lights and glow follow the caster's magicka
		if (s.spells) {
			const LightKit::Cost::Scope c{ 21, "fading: the spell hands" };
			for (auto& actor : gActors) {
				for (const bool left : { false, true }) {
					UpdateSpellHand(actor.get(), left, s, a_delta, previewOn, previewToggled, preview.fraction);
				}
			}
		}
		FinishFrame(s, hudHidden, gems, previewOn);
	}

#ifdef FADE_DEBUG_PAGE
	namespace
	{
		std::array<std::array<std::atomic<std::uint64_t>, 2>, static_cast<std::size_t>(HookSite::kCount)> gHookThreads{};
	}

	void NoteHookThread(HookSite a_site) noexcept
	{
		const auto* main = RE::Main::GetSingleton();
		const bool  other = !main || REX::W32::GetCurrentThreadId() != main->threadID;
		gHookThreads[static_cast<std::size_t>(a_site)][other ? 1 : 0].fetch_add(1, std::memory_order_relaxed);
	}

	HookCounts HookThreads() noexcept
	{
		HookCounts out{};
		for (std::size_t i = 0; i < out.size(); ++i) {
			out[i] = { gHookThreads[i][0].load(std::memory_order_relaxed), gHookThreads[i][1].load(std::memory_order_relaxed) };
		}
		return out;
	}
#endif

	void AfterReferenceEffect(RE::ReferenceEffect* a_effect, bool a_own3D)
	{
#ifdef FADE_DEBUG_PAGE
		NoteHookThread(HookSite::kReferenceEffect);
#endif
		if (!EffectsWanted()) {
			return;
		}
		const bool      items = gItemRootsWanted.load(std::memory_order_relaxed);
		RE::Actor*      actor = nullptr;
		bool            left = false;
		RE::NiAVObject* root = nullptr;
		if (!HandOfEffect(a_effect, actor, left, root)) {
			return;
		}
		std::lock_guard lock(gLock);
		// the root the effect hangs on (Light Placer hangs its lights there), and an art effect's own model. Not a shader
		// effect's own 3D: that is the whole actor it glows over, torch and armour lights and all
		std::array<RE::NiAVObject*, 2> nodes{ root, a_own3D ? a_effect->Get3D() : nullptr };
		if (items) {  // Lights by Item's own record, whatever the fading state (EffectRootsOf)
			auto& roots = gItemRoots[ItemKey(actor, left)];
			for (auto* node : nodes) {
				if (node) {
					const auto count = roots.size();
					NoteRoot(roots, node);
					// a new root: the pass takes its lights and puts the saved choice on them, Fading off too (CodeRabbit on #65)
					if (roots.size() != count) {
						WakeHands();
					}
				}
			}
		}
		if (auto* hand = gEnabled ? ActiveHand(actor, left) : nullptr) {
			for (auto* node : nodes) {
				if (!node) {
					continue;
				}
				NoteRoot(hand->effectRoots, node);
				ApplyUnder(node, *hand);  // right after Light Placer wrote this frame's values for this effect
			}
			const bool dim = gDimShader.load(std::memory_order_relaxed);
			if (nodes[1] && dim) {
				// the art's own glowing meshes: VAER's swirls, EAE's art
				DimArt(nodes[1], hand->out.brightness);
			}
		}
		for (auto* node : nodes) {
			Items::ReapplyUnder(node);  // last: an item's own choice over Light Placer's animation of this frame
		}
	}

	void AfterCaster(RE::ActorMagicCaster* a_caster)
	{
#ifdef FADE_DEBUG_PAGE
		NoteHookThread(HookSite::kCaster);
#endif
		using Source = RE::MagicSystem::CastingSource;
		if (!a_caster || (a_caster->castingSource != Source::kLeftHand && a_caster->castingSource != Source::kRightHand)) {
			return;
		}
		// a hand newly lit wakes the pass: a spell's draw sends no event, and its light and Light Placer's are both there once the art is on
		if (const auto* owner = a_caster->GetCasterAsActor(); Followed(owner)) {
			const std::lock_guard litLock(gLitLock);
			if (gLit.Anew(a_caster, a_caster->light ? a_caster->light->light.get() : nullptr, a_caster->castingArtData.attachedArt.get(), gUpdates.load(std::memory_order_relaxed))) {
				WakeHands();
			}
		}
		// another mod's dim on this casting light (Baked Goods): asleep, a dimmer starting wakes the hands (a light with no controller is
		// one read); a hand the pass does not follow takes the share here. Light Placer has just animated this hand's lights
		auto* const cast = a_caster->light ? netimmerse_cast<RE::NiPointLight*>(a_caster->light->light.get()) : nullptr;
		// a light with no controller dimmed to 0 (a spell drawn while sneaking) wakes them too; a full, unchanged hand stays asleep
		if (cast && gHandsAsleep.load(std::memory_order_relaxed) && Followed(a_caster->GetCasterAsActor()) &&
			(cast->controllers ? LightKit::ForeignDimShare(cast) < 1.0f : !(cast->GetLightRuntimeData().fade > 0.0f))) {
			WakeHands();
		}
		// a dimmer stays on its light after it ran (Baked Goods reuses it), so the share is read again as it comes back up
		// lit again with no controller, a hand whose siblings we dimmed still runs it once: ShareUnder at full gives their fade back
		if (cast && (cast->controllers || !(cast->GetLightRuntimeData().fade > 0.0f) || gAnyShared.load(std::memory_order_relaxed))) {
			auto* const     actor = a_caster->GetCasterAsActor();
			const bool      left = a_caster->castingSource == Source::kLeftHand;
			std::lock_guard lock(gLock);
			if (actor && !ActiveSpellHand(actor, left)) {
				RE::NiAVObject*   roots[2]{};
				RE::NiPointLight* light = nullptr;
				SpellHandLights(actor, left, roots, light);
				const float share = CasterShareNow(cast);
				for (auto* root : roots) {
					ShareUnder(root, cast, share);
				}
			}
		}
		if (!Items::Holding()) {
			return;
		}
		// Light Placer animates this hand's casting lights in the caster's update: only its own lights, as Items::Apply finds them
		RE::NiAVObject*   nodes[2]{};
		RE::NiPointLight* light = nullptr;
		SpellHandLights(a_caster->GetCasterAsActor(), a_caster->castingSource == Source::kLeftHand, nodes, light);
		std::lock_guard lock(gLock);
		for (auto* node : nodes) {
			Items::ReapplyUnder(node);
		}
		Items::ReapplyUnder(light);
	}

	void ShaderDetachHooked() noexcept { gShaderDetachHooked.store(true, std::memory_order_release); }

	void AfterShaderEffect(RE::ShaderReferenceEffect* a_effect)
	{
#ifdef FADE_DEBUG_PAGE
		NoteHookThread(HookSite::kShaderEffect);
#endif
		// the cheap test first: every effect shader in the loaded world comes through here every frame. A glow is kept by address only,
		// so none is dimmed until the plugin's Detach hook is in (a data load stopped part way may never install it)
		const bool weapons = gActiveHands.load(std::memory_order_relaxed) > 0;
		const bool spells = gActiveSpellHands.load(std::memory_order_relaxed) > 0;
		if ((!weapons && !spells) || !gDimShader.load(std::memory_order_relaxed) || !a_effect || !a_effect->effectShaderData ||
			!gShaderDetachHooked.load(std::memory_order_acquire)) {
			return;
		}
		RE::Actor*           actor = nullptr;
		bool                 left = false;
		RE::NiAVObject*      root = nullptr;
		const bool           enchantment = weapons && HandOfEffect(a_effect, actor, left, root);
		const RE::MagicItem* glowSpell = nullptr;
		if (!enchantment && !(spells && HandOfSelfSpell(a_effect, actor, left, glowSpell))) {
			return;
		}
		std::lock_guard lock(gLock);
		const auto*     hand = enchantment ? ActiveHand(actor, left) : ActiveSpellHand(actor, left);
		// a glow the pass no longer follows (its hand or kind switched off) goes back to its own strength at once, not at the Sweep;
		// so does one that outlived its spell's turn in the hand and whose own spell's kind is off, as the hand path decides
		if (!hand || (glowSpell && glowSpell != hand->kindSpell && !KindOff(gFrameSettings, KindOf(glowSpell)).empty())) {
			if (const auto it = gShaders.find(a_effect); it != gShaders.end()) {
				RestoreShader(it->second);
				gShaders.erase(it);
			}
			return;
		}
		auto [it, added] = gShaders.try_emplace(a_effect);
		auto& seen = it->second;
		if (added) {
			seen.effect = a_effect;
			WakeHands();  // the pass may sleep with this spell sheathed: this glow follows the hand from now on
		}
		seen.frame = gFrame;
		// a shader's alpha tops out at 1: a pulse or flare can brighten a dimmed glow back up, not past its own
		const float k = (std::min)(hand->out.brightness, 1.0f);
		auto*       data = a_effect->effectShaderData;
		data->fillColor.alpha = std::clamp(seen.fill.Apply(data->fillColor.alpha, k), 0.0f, 1.0f);
		data->rimColor.alpha = std::clamp(seen.rim.Apply(data->rimColor.alpha, k), 0.0f, 1.0f);
		// as clamped: our own write, never read back as another's (Restore then gives the base back)
		seen.fill.written = data->fillColor.alpha;
		seen.rim.written = data->rimColor.alpha;
		// ENB Lights For Effect Shaders lights a glow through a particle add-on; ENB's light follows the particles' size, late
		// and only once they are small (measured), so the size falls with the cube of the fade
		// an effect that made its add-ons anew let go of the old node: the new one is looked for, with a scale of its own
		if (seen.enbGlow && !seen.enbGlow->parent) {
			seen.enbGlow.reset();
			seen.glowScale = {};
			seen.enbSearched = false;
		}
		if (!seen.enbSearched) {
			seen.enbSearched = true;
			for (const auto& addon : a_effect->addonObjects) {
				if (auto* node = addon ? addon->GetObjectByName(kEnbGlowNode) : nullptr) {
					seen.enbGlow.reset(node);
					break;
				}
			}
		}
		if (seen.enbGlow) {
			seen.enbGlow->local.scale = seen.glowScale.Apply(seen.enbGlow->local.scale, (std::max)(k * k * k, 0.05f));
		}
	}

	void BeforeShaderDetach(RE::ShaderReferenceEffect* a_effect)
	{
		// called by the game's Detach (the plugin's hook, before the original): the effect and its add-ons are still whole here. The
		// game's own lock may be held, and the pass never takes that lock under gLock, so the order is the effect update's
		if (!a_effect) {
			return;
		}
		std::lock_guard lock(gLock);
		if (const auto it = gShaders.find(a_effect); it != gShaders.end()) {
			RestoreShader(it->second);
			gShaders.erase(it);
		}
	}

	void ReapplyAll()
	{
		std::lock_guard lock(gLock);
		if (gEnabled) {
			std::optional<std::unique_lock<std::recursive_mutex>> turn;  // one turn for the walk, taken at its first light
			for (auto& [light, seen] : gLights) {
				// a light merged between her hands holds the merge's values this frame (HandMerge.h): taking them as its own would make
				// them its base, so it is left until the next player update gives its own values back
				if (!seen.light || gFrame - seen.frame > 1 || HandMerge::Holds(light)) {
					continue;
				}
				// every cell's pass re-applies every hand: a light may be animated in a cell its actor has since left. One that still
				// holds the write made with its hand's numbers now is left alone: the write would put back the same values
				const auto it = gHands.find(seen.hand);
				if (it == gHands.end() || !it->second.active) {
					continue;
				}
				if (!turn) {
					turn.emplace(LightKit::Turn());
				}
				if (!HoldsOurWrite(seen, it->second)) {
					ApplyLight(light, it->second, false);
				}
			}
		}
		Items::Reapply();  // an item's own choice still wins after the lights were written again (fading on or off)
	}

	void NoteItemWrite(RE::NiPointLight* a_light, float a_fadeBefore, float a_fadeAfter, const RE::NiColor& a_colorBefore,
		const RE::NiColor& a_colorAfter)
	{
		Plugin::NoteFadeWrite(a_light, a_fadeBefore, a_fadeAfter);
		if (!ColorKeep::Same(a_colorBefore, a_colorAfter)) {
			Plugin::NoteColorWrite(a_light, a_colorBefore, a_colorAfter);
		}
		const auto it = gLights.find(a_light);
		if (it == gLights.end()) {
			// a light another mod's dimmer shares (ShareUnder): our write there moves along, so its base stays the light's own
			if (const auto shared = gShared.find(a_light); shared != gShared.end() && shared->second.written == a_fadeBefore) {
				shared->second.written = a_fadeAfter;
			}
			return;
		}
		auto& seen = it->second;
		seen.fromKnown = false;  // an item's write: the next pass writes this light again
		// its base stays the light's own: the next pass scales that, not the item's write. A value the light's owner wrote since the pass is
		// read here, as the pass would have: the item's write covers it, and the pass would take that write for it, or keep an old base
		if (seen.fade.touched && a_fadeBefore != a_fadeAfter) {
			if (seen.fade.written != a_fadeBefore) {
				(void)seen.fade.Apply(a_fadeBefore, 1.0f, gFrame);
			}
			seen.fade.written = a_fadeAfter;
			seen.shownFade = a_fadeAfter;
		}
		if (seen.color.touched && !ColorKeep::Same(a_colorBefore, a_colorAfter)) {
			if (!ColorKeep::Same(seen.color.written, a_colorBefore)) {
				seen.color.base = a_colorBefore;
			}
			seen.color.written = a_colorAfter;
		}
	}

	std::unique_lock<std::mutex> Writing() { return std::unique_lock(gLock); }

	float OwnFadeHeld(RE::NiPointLight* a_light, float a_now)
	{
		// an item's Off is told to the pass (NoteItemWrite), so its base answers for that 0 too; only a light it never took asks the item
		const auto it = gLights.find(a_light);
		return it != gLights.end() && it->second.fade.Written() ? it->second.fade.Restore(a_now) : Items::UnderOff(a_light, a_now);
	}

	void GiveBackHeld(RE::NiPointLight* a_light)
	{
		if (!a_light) {
			return;
		}
		// the choice was written last, so it comes off first
		Items::GiveBack(a_light);
		if (const auto it = gLights.find(a_light); it != gLights.end()) {
			RestoreLight(it->second);
			// let go, not kept: what the plugin's pass writes next is the new base, even where it happens to equal our last write
			gLights.erase(it);
		}
	}

	void Rebase(RE::NiPointLight* a_light, float a_ratio, float a_now)
	{
		std::lock_guard lock(gLock);
		RebaseHeld(a_light, a_ratio, a_now);
	}

	void RebaseHeld(RE::NiPointLight* a_light, float a_ratio, float a_now)
	{
		Items::RebaseUnder(a_light, a_ratio);
		// a light at another mod's dimmer's share moved from our own write: its base moves with it, or the share would count twice
		if (const auto shared = gShared.find(a_light); shared != gShared.end() && shared->second.written * a_ratio == a_now) {
			shared->second.base *= a_ratio;
			shared->second.written = a_now;
		}
		const auto it = gLights.find(a_light);
		if (it == gLights.end() || !it->second.fade.touched) {
			return;
		}
		auto& seen = it->second;
		seen.fromKnown = false;     // a new base: the next pass writes this light again
		seen.fade.Rebase(a_ratio);  // the Brightness slider moved the light's own value, not ours (the kept bases with it)
		seen.fade.written = a_now;
		seen.shownFade = a_now;
	}

	void ReleaseAll()
	{
		std::lock_guard lock(gLock);
		RestoreAll();
		Items::Release();
		WakeHands();
		{
			// the old HUD's boxes go with it (the gems take the fixed place until the new HUD is read); a read queued for it is dropped
			const std::scoped_lock boxLock{ gBoxLock };
			gHudBoxes = {};
			gHudSession.fetch_add(1, std::memory_order_relaxed);
			gBoxesAsked.store(false, std::memory_order_relaxed);  // a HUD read queued as the old game ended may never run
			gHudNew.store(true, std::memory_order_relaxed);
		}
		gActors.clear();
		gItemRoots.clear();  // the old game's effects' 3D
		gNotedLights.clear();
		gShared.clear();  // the old game's lights by address: never read again, so a light made later at one of them starts clean
		gAnyShared.store(false, std::memory_order_relaxed);
		{
			const std::lock_guard litLock(gLitLock);
			gLit.Clear();  // the old game's casters by address
		}
	}

	// a plugin's light for a hand that hangs away from the hand's 3D: the fading pass and Lights by Item take it as the hand's
	// (Illuminated's first-person weapon and art lights, ArtLights.cpp). Main thread, before the pass
	void NoteHandLight(const RE::Actor* a_actor, bool a_left, RE::NiPointLight* a_light)
	{
		if (!a_actor || !a_light) {
			return;
		}
		std::lock_guard lock(gLock);
		NoteRoot(gNotedLights[ItemKey(a_actor, a_left)], a_light);
	}

	// one buffer, refilled at each call (under gLock): read it before the next call
	const std::vector<RE::NiAVObject*>& NotedLightsOf(const RE::Actor* a_actor, bool a_left)
	{
		static std::vector<RE::NiAVObject*> out;
		out.clear();
		if (const auto it = gNotedLights.find(ItemKey(a_actor, a_left)); it != gNotedLights.end()) {
			for (const auto& root : it->second) {
				if (root.node && root.node->parent && gFrame - root.frame <= 1) {
					out.push_back(root.node.get());
				}
			}
		}
		return out;
	}

	RE::NiAVObject* WeaponPart(RE::Actor* a_actor, bool a_firstPerson, bool a_left, const RE::TESForm* a_weapon)
	{
		const auto& biped = a_actor ? a_actor->GetBiped(a_firstPerson) : nullptr;
		if (!biped || !a_weapon) {
			return nullptr;
		}
		using B = RE::BIPED_OBJECT;
		if (a_left) {
			const auto& shield = biped->objects[B::kShield];
			return shield.item == a_weapon && shield.partClone ? shield.partClone.get() : nullptr;
		}
		for (auto slot = static_cast<std::uint32_t>(B::kHandToHandMelee); slot <= static_cast<std::uint32_t>(B::kCrossbow); ++slot) {
			const auto& obj = biped->objects[slot];
			if (obj.item == a_weapon && obj.partClone) {
				return obj.partClone.get();
			}
		}
		return nullptr;
	}

	// an ACTIVE weapon hand's roots are the ones the fading pass keeps. While Fading is off or the weapon is exempt it keeps
	// none, so Lights by Item's own record is read instead (gItemRoots - the effect hooks fill it from the next frame on): an
	// item's choice reaches an enchantment's glow whatever the fading state (CodeRabbit on RELight #16). Main thread
	// (Items::Apply), under gLock.
	std::vector<RE::NiAVObject*> EffectRootsOf(const RE::Actor* a_actor, bool a_left)
	{
		std::vector<RE::NiAVObject*> out;
		if (const auto* hand = ActiveHand(a_actor, a_left); hand && !hand->effectRoots.empty()) {
			for (const auto& root : hand->effectRoots) {
				if (root.node) {
					out.push_back(root.node.get());
				}
			}
			return out;
		}
		gItemRootsWanted.store(true, std::memory_order_relaxed);
		if (const auto it = gItemRoots.find(ItemKey(a_actor, a_left)); it != gItemRoots.end()) {
			for (const auto& root : it->second) {
				if (root.node && gFrame - root.frame <= kKeepFrames) {
					out.push_back(root.node.get());
				}
			}
		}
		return out;
	}

	std::vector<HandView> Snapshot()
	{
		std::vector<HandView> out;
		std::lock_guard       lock(gLock);
		for (const auto& [key, h] : gHands) {
			if (!h.reading.tracked || gFrame - h.frame > kKeepFrames) {
				continue;
			}
			HandView v;
			v.actor = h.actorName;
			v.player = h.actorSeen && h.actorSeen == RE::PlayerCharacter::GetSingleton();  // a pointer compare, nothing read
			v.left = h.left;
			v.weapon = h.weaponLabel;
			v.enchantment = h.enchLabel;
			v.why = h.verdict.why;
			v.bound = h.reading.bound;
			v.spell = h.spell;
			v.exempt = !h.active;
			v.fraction = h.fraction;
			v.hudFraction = h.hudFraction;
			v.current = h.reading.current;
			v.max = h.reading.max;
			v.brightness = h.active ? h.out.brightness : 1.0f;
			v.reach = h.active ? h.out.reach : 1.0f;
			v.cool = h.active ? h.out.cool : 0.0f;
			v.lights = h.lights;
			v.roots = h.roots;
			out.push_back(std::move(v));
		}
		std::ranges::sort(out, {}, [](const HandView& v) { return std::make_pair(v.actor, v.left); });
		return out;
	}

	HudState Hud()
	{
		std::lock_guard lock(gHudLock);
		return gHud;
	}

	std::vector<LightNow> LightsNow()
	{
		std::vector<LightNow> out;
		std::lock_guard       lock(gLock);
		out.reserve(gLights.size());
		for (const auto& [light, seen] : gLights) {
			if (seen.light) {
				out.push_back({ seen.shownFade, seen.fade.base, seen.shownRadius, seen.fade.frozen });
			}
		}
		return out;
	}

	std::size_t DimmedGlowCount()
	{
		std::lock_guard lock(gLock);
		return gShaders.size() + gArt.size();
	}

	std::vector<std::pair<float, float>> ArtNow()
	{
		std::vector<std::pair<float, float>> out;
		std::lock_guard                      lock(gLock);
		for (const auto& [material, seen] : gArt) {
			out.emplace_back(seen.scale.base, seen.scale.Written() ? seen.scale.written : seen.scale.base);
		}
		return out;
	}

	std::size_t ScaledLightCount()
	{
		std::lock_guard lock(gLock);
		return gLights.size();
	}

	std::size_t FrozenLightCount()
	{
		std::lock_guard lock(gLock);
		return static_cast<std::size_t>(std::ranges::count_if(gLights, [](const auto& kv) { return kv.second.fade.frozen; }));
	}

}
