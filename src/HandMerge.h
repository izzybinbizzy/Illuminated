#pragma once

// HandMerge.h - the light of the hands and of what they hold casts one shadow of the player, the way a torch does: through one ordinary
// shadow light (Illuminated HerShadow.cpp, RELight Hooks.cpp), on every lighting. A light becomes a shadow caster only when it is added to
// the scene as one (ShadowSceneNode::AddLight's shadowLight, the call the game's own GenDynamic makes for a light record with the omni
// shadow flag). It hangs on the root of the third-person body, in front of the chest (Stand), so the game moves it and draws the shadow,
// and no draw, swing or put away moves it. It stands above raised hands, which from below throw wings bigger than the body, and its front
// axis points at the body: the game splits an omni shadow in two halves on the plane square to that axis (Signatures rows 231, 232), and the body lies
// wholly in one. Each frame, after every writer, it takes the light of every lit light at the hands and in a held weapon: their colors
// mixed by fade, the largest radius, the cutoff of the farthest reach, as strong as they light the ground together. Those lights are dark
// and hidden for the frame, so one light is drawn where there were a dozen, with one shadow, whichever hand is lit.
// The spell carrier takes the one spell light of the mod that lights the player most this frame (a stream's lead light, an explosion, a rune
// or wall, a glow on someone, another's enchanted weapon - each kind behind its own tick on the Shadows page) and the lights of its kind
// beside it (both hands' sprays): the same carry with those lights, hung on the same root and shifted at the engine's shadow step
// (BSShadowLight::UpdateCamera, slot 0x10 of the omni shadow light, Signatures 108625 / 1.5.97 101622) to where they hang now (Aim). The
// engine tests three omni shadow lights a frame (Signatures row 79), so one shadow for the spells, never more. It looks only while the
// hands are out or in combat. A glow on a body leaves that body out (ShadowCut.h). Where the shader mod casts the mod's spell lights
// itself no spell carrier runs (the mods' own PlaceHerShadow).
// Every value written to the player's lights here is taken back at the start of the next player update (TakeBack), before any other pass
// writes them: a writer that keeps its own last value (the fading module, the sliders, a steady light nobody rewrites) finds that
// value, never ours. A value someone else wrote since ours is theirs and stays. Main thread only.
//
// CREDIT: the carrier is made and registered the way ReLight by Truman does it (github.com/TrumanGIT/ReLight,
// GPL-3.0-or-later, used with his permission): a master NiPointLight cloned (LightKit::CloneLight), hung and updated once, then
// handed to the shadow scene node (LightKit::Hang).

#include "CreatureSpells.h"
#include "HandWalk.h"
#include "LightKit.h"
#include "ShadowCut.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <iterator>
#include <limits>
#include <utility>
#include <vector>

namespace HandMerge
{
	inline constexpr std::size_t kHeld = 0;   // the one light of the hands and what they hold
	inline constexpr std::size_t kSpell = 1;  // the spell carrier
	inline constexpr std::size_t kCarriers = 2;

	// the kinds of spell light a mod's spellKind answers with (0: no spell light of that mod); each is one tick on the Shadows page
	inline constexpr std::uint32_t kStreams = 1;     // sprays, streams and bolts: a projectile's lights
	inline constexpr std::uint32_t kExplosions = 2;  // an explosion's lights
	inline constexpr std::uint32_t kGround = 4;      // walls, runes, hazards and the mod's own ground lights
	inline constexpr std::uint32_t kGlows = 8;       // glows on people: cloaks, flesh spells, burning and frozen bodies, their hands
	inline constexpr std::uint32_t kEnchanted = 16;  // an enchanted weapon's glow

	struct Written
	{
		RE::NiPointer<RE::NiPointLight> light;
		float                           ownFade{ 0.0f };
		float                           ownRadius{ 0.0f };
		bool                            ownCulled{ false };
		bool                            marked{ false };   // wears our Disabled mark (gFlagWords)
		const RE::TESObjectREFR*        owner{ nullptr };  // the reference it hangs under, compared only (Lend)
		std::array<std::uint32_t, 4>    lent{};            // the Lends it has its own values back for, 0 for none: updates on two threads may overlap

		[[nodiscard]] bool Lent() const noexcept
		{
			return std::ranges::any_of(lent, [](std::uint32_t a_id) { return a_id != 0; });
		}
	};

	// the radius Light Limit Fix writes over an inverse-square light it draws at fade 0 (its CalculateRadius floor, in every
	// Community Shaders version): a darkened light comes back with this radius unless TakeBack puts its own back
	inline constexpr float kDarkRadius = 1.0f;

	// main thread only; the player's lights darkened this frame (held until the next player update's TakeBack)
	inline std::vector<Written> gWritten;
	// lights TakeBack took our mark off, by address (compared with the scene's own lights only): Light Placer, which writes that word on its
	// own threads, may have read it before and written the mark back after. looks: the player updates it is still asked about
	struct Unmarked
	{
		const RE::NiLight* light{ nullptr };
		int                looks{ 0 };
	};
	inline std::vector<Unmarked> gUnmarked;
	inline std::atomic<bool>     gHolding{ false };  // gWritten holds a light; set in a turn

	// one of the player's lights a carrier took this frame, with its fade before the carry darkened it
	struct Weighted
	{
		RE::NiPointer<RE::NiPointLight> light;
		float                           fade{ 0.0f };
	};

	// one carrier as this frame's carry left it, for the shadow step: written and read in a turn
	struct Aimed
	{
		std::vector<Weighted>           lights;  // the spell lights it carries (Aim); none for the held one, which its root moves
		RE::NiPointer<RE::NiPointLight> carrier;
		RE::NiPointer<RE::NiAVObject>   body;   // the person a spell light is kept out of, null for none
		RE::NiPointer<RE::NiAVObject>   torso;  // the third-person body in both views
		RE::NiPointer<RE::NiAVObject>   cut;    // the glowing body its shadow leaves out (ShadowCut.h)
	};

	// the lighting draws inverse square (each mod's InverseSquare, set before each Carry): only then are a light's first two runtime
	// words Light Limit Fix's flag and cutoff; on Vanilla and ENB they are its ambient color, whose red can carry the flag's bit
	inline std::atomic<bool> gInverseSquare{ false };
	// a shader mod reads the first runtime word of every light as its flags (each mod's LightLimitFix, set before each Carry). A light held
	// dark wears its Disabled bit there until TakeBack: Light Placer has it lit again for its own update (Lend) on a worker thread, and
	// when that fell into the frame's drawing the hand's light shone through the player's shadow for a frame
	inline std::atomic<bool>       gFlagWords{ false };
	inline constexpr std::uint32_t kDisabled = 1u << 9;
#ifdef FADE_DEBUG_PAGE
	inline std::atomic<bool> gMarkDark{ true };  // the testing DLL: off, a lent light can shine while the frame is drawn
#endif

	// in one step: Light Placer writes the same word on its own threads as a row's condition changes
	inline void MarkDisabled(RE::NiLight* a_light, bool a_on) noexcept
	{
		const std::atomic_ref<std::uint32_t> word{ reinterpret_cast<std::uint32_t&>(a_light->GetLightRuntimeData()) };
		if (a_on) {
			word.fetch_or(kDisabled, std::memory_order_relaxed);
		} else {
			word.fetch_and(~kDisabled, std::memory_order_relaxed);
		}
	}

#ifdef FADE_DEBUG_PAGE
	// the testing DLL: who leaves a held light hidden, with Light Placer's own hide mark (the top byte: 1 conditions, 2 game, 4 script)
	inline void SayHidden(const char* a_where, RE::NiLight* a_light, float a_fade)
	{
		SKSE::log::info("[HELD-HIDDEN] {} | {} {} | mark {} | fade {:.2f} | culled {}", a_where, static_cast<const void*>(a_light), a_light->name.c_str(),
			LightKit::Isl::Read(a_light)[0] >> 24, a_fade, a_light->GetAppCulled());
	}
#endif

	// where the shader mod casts the mod's glows on people itself, each a shadow light: whether a light is such a glow. Asked at every omni
	// shadow light's walk, so its cheapest test comes first; set at data load, null for none
	inline bool (*gBodyGlow)(RE::NiPointLight*){ nullptr };
	// which lights Light Placer hung from this mod's files (set once at load); null: the mod has none
	inline bool (*gPlaced)(const RE::NiLight*){ nullptr };

	// one per carrier (kCarriers); gAimAt names each one's shadow light while armed
	inline std::array<Aimed, kCarriers>                           gAimed;
	inline std::array<std::atomic<const RE::BSLight*>, kCarriers> gAimAt{};
	inline std::atomic<bool>                                      gAimArmed{ false };
	struct Mod;
	inline std::atomic<const Mod*> gStoodFor{ nullptr };  // whose held light stands in for the light of the hands this frame, until the shadow step has looked for late ones

	// what the shadow step did, for devbench (inspect "herShadow"); sums, so a test takes the mean of a stretch from two reads
	struct StepReading
	{
		std::atomic<std::uint32_t> shifts{ 0 };      // shadow steps that moved a carrier
		std::atomic<double>        shiftSum{ 0.0 };  // how far they moved it in all: the lag taken out, in game units
		std::atomic<float>         lastShift{ 0.0f };
		std::atomic<float>         worstShift{ 0.0f };
		std::atomic<std::uint32_t> gaps{ 0 };      // shadow cameras read after the game's own call
		std::atomic<double>        gapSum{ 0.0 };  // how far the camera stood from where the step put the carrier; 0 = it took our place
		std::atomic<float>         lastGap{ -1.0f };
		std::atomic<float>         worstGap{ -1.0f };
		std::atomic<float>         lastSeam{ -1.0f };  // degrees from the bone's front axis to the body before the turn; 90 = on the seam
		std::atomic<std::uint32_t> leftLit{ 0 };       // carries that left the player's lights lit, the game not drawing ours
	};
	inline StepReading gReading;

	inline void Record(std::atomic<std::uint32_t>& a_count, std::atomic<double>& a_sum, std::atomic<float>& a_last, std::atomic<float>& a_worst, float a_value)
	{
		a_count.fetch_add(1, std::memory_order_relaxed);
		a_sum.fetch_add(a_value, std::memory_order_relaxed);
		a_last.store(a_value, std::memory_order_relaxed);
		if (a_value > a_worst.load(std::memory_order_relaxed)) {
			a_worst.store(a_value, std::memory_order_relaxed);
		}
	}

	// a place no carrier holds: NaN never equals a place
	[[nodiscard]] inline RE::NiPoint3 Nowhere()
	{
		const float nan = std::numeric_limits<float>::quiet_NaN();
		return { nan, nan, nan };
	}

	// emptied in place, so the player update allocates nothing once the lists have grown (in the caller's turn)
	inline void Forget(Aimed& a_aim)
	{
		a_aim.lights.clear();
		a_aim.carrier.reset();
		a_aim.body.reset();
		a_aim.torso.reset();
		a_aim.cut.reset();
	}

	// the shadow step leaves every carrier alone until the next carry (in the caller's turn)
	inline void Disarm()
	{
		gAimArmed.store(false, std::memory_order_relaxed);
		gStoodFor.store(nullptr, std::memory_order_relaxed);
		for (std::size_t k = 0; k < kCarriers; ++k) {
			gAimAt[k].store(nullptr, std::memory_order_relaxed);
			Forget(gAimed[k]);
		}
	}

	// a carrier's shadow light leaving the scene: forgotten first, so a light made later at its address is never taken for it
	inline void ForgetAim(const RE::BSLight* a_light)
	{
		if (!a_light) {
			return;
		}
		const auto turn = LightKit::Turn();
		for (std::size_t k = 0; k < kCarriers; ++k) {
			if (gAimAt[k].load(std::memory_order_relaxed) == a_light) {
				gAimAt[k].store(nullptr, std::memory_order_relaxed);
				Forget(gAimed[k]);
			}
		}
	}

	// the start of each player update: every light back to what it held before Carry, where nobody wrote it since; undone last
	// written first, so a light written twice ends with what it held before the first write
	inline void TakeBack()
	{
		const auto turn = LightKit::Turn();
		for (auto it = gWritten.rbegin(); it != gWritten.rend(); ++it) {
			auto& rt = it->light->GetLightRuntimeData();
			if (it->marked) {
				MarkDisabled(it->light.get(), false);
				std::erase_if(gUnmarked, [&](const Unmarked& a_one) { return a_one.light == it->light.get(); });
				gUnmarked.push_back({ .light = it->light.get(), .looks = 2 });
			}
			if (rt.fade == 0.0f) {
				rt.fade = it->ownFade;
			}
			// the renderer drew it dark and wrote it the dark radius from that fade 0 of ours; a radius anyone else wrote stays theirs
			if (rt.radius.x == kDarkRadius && it->ownRadius != kDarkRadius) {
				rt.radius.x = it->ownRadius;
			}
			// shown again whatever wrote it since: what hides it for good does so inside a Lend, which keeps that state, or in the caster
			// update, inside the player update after this; a pass of ours that runs between takes the carry back first
			if (it->light->GetAppCulled()) {
				it->light->SetAppCulled(it->ownCulled);
#ifdef FADE_DEBUG_PAGE
				if (it->ownCulled) {
					SayHidden("given back hidden", it->light.get(), rt.fade);
				}
#endif
			}
		}
		gWritten.clear();
		gHolding.store(false, std::memory_order_release);
		// ours stood in for them: dark until the next carry writes it anew. A menu change takes back outside the player update, and that
		// update may not run while the menu holds the game still
		for (const auto& aim : gAimed) {
			if (aim.carrier) {
				aim.carrier->GetLightRuntimeData().fade = 0.0f;
			}
		}
		Disarm();
	}

	// a light whose values this frame's carry wrote: the fading module and Lights by Item leave it until TakeBack (or a Lend) gives them back.
	// An effect update may ask from another thread: the list is read in a turn, as Carry and TakeBack write it
	[[nodiscard]] inline bool Holds(const RE::NiLight* a_light)
	{
		if (!gHolding.load(std::memory_order_acquire)) {
			return false;
		}
		const auto turn = LightKit::Turn();
		return std::ranges::any_of(gWritten, [a_light](const Written& a_w) { return !a_w.Lent() && a_w.light.get() == a_light; });
	}

	// Light Placer writes the lights it hung in the updates of what they hang on (an effect, an explosion, a hazard, a cell's objects)
	// and passes over a light it finds hidden: a light held dark would keep the strength, the flicker and the shown state it was
	// taken with. So such an update runs inside a Lend: the lights held under a_owner (every one when it is null, and one with no
	// reference above it always) have their own values back for it, and what they hold after it is what TakeBack gives them and the
	// next carry takes. Idle: one atomic word
	class Lend
	{
	public:
		explicit Lend(const RE::TESObjectREFR* a_owner)
		{
			if (!gHolding.load(std::memory_order_acquire)) {
				return;
			}
			static std::atomic<std::uint32_t> count{ 0 };
			const auto                        turn = LightKit::Turn();
			for (auto& held : gWritten) {
				const auto room = std::ranges::find(held.lent, 0u);
				if (room == held.lent.end() || (a_owner && held.owner && held.owner != a_owner)) {
					continue;
				}
				while (id_ == 0) {
					id_ = count.fetch_add(1, std::memory_order_relaxed) + 1;
				}
				// lent already by an update still running: what it holds now is its own
				const bool first = !held.Lent();
				*room = id_;
				if (!first) {
					continue;
				}
				auto& rt = held.light->GetLightRuntimeData();
				if (rt.fade == 0.0f) {
					rt.fade = held.ownFade;
				}
				if (rt.radius.x == kDarkRadius) {
					rt.radius.x = held.ownRadius;
				}
				if (held.light->GetAppCulled() != held.ownCulled) {
					held.light->SetAppCulled(held.ownCulled);
				}
			}
		}

		~Lend()
		{
			if (id_ == 0) {
				return;
			}
			const auto turn = LightKit::Turn();
			for (auto& held : gWritten) {
				const auto mine = std::ranges::find(held.lent, id_);
				if (mine == held.lent.end()) {
					continue;
				}
				*mine = 0;
				if (held.Lent()) {
					continue;  // another update still has it: dark again when the last one ends
				}
				auto& rt = held.light->GetLightRuntimeData();
				held.ownFade = rt.fade;
				held.ownRadius = rt.radius.x;
				held.ownCulled = held.light->GetAppCulled();
#ifdef FADE_DEBUG_PAGE
				if (held.ownCulled) {
					SayHidden("an update left it hidden", held.light.get(), held.ownFade);
				}
#endif
				rt.fade = 0.0f;
				held.light->SetAppCulled(true);
			}
		}

		Lend(const Lend&) = delete;
		Lend(Lend&&) = delete;
		Lend& operator=(const Lend&) = delete;
		Lend& operator=(Lend&&) = delete;

	private:
		std::uint32_t id_{ 0 };
	};

	// what one mod tells the carry: the carriers' name, and which lights besides the player's casting lights are that mod's own lights
	struct Mod
	{
		const char* name{ nullptr };
		bool (*ours)(RE::NiPointLight*){ nullptr };
		void (*mark)(RE::NiPointLight*){ nullptr };                // a carrier just made, marked as the mod marks a light of its own; may be null
		std::uint32_t (*spellKind)(RE::NiPointLight*){ nullptr };  // a light's kind bits above, 0 when it is no spell light of the mod
	};

	// the reference a_object belongs to: the first of it and its parents that carries one
	[[nodiscard]] inline RE::TESObjectREFR* OwnerByParents(const RE::NiAVObject* a_object)
	{
		for (const auto* at = a_object; at; at = at->parent) {
			if (auto* owner = at->GetUserData()) {
				return owner;
			}
		}
		return nullptr;
	}

	// a_light hangs in a held or carried weapon or shield (HandWalk.h WeaponPart)
	[[nodiscard]] inline bool InWeapon(const RE::NiAVObject* a_light)
	{
		return HandWalk::Above(a_light ? a_light->parent : nullptr, [](const RE::NiAVObject& a_node) { return HandWalk::WeaponPart(a_node.name.c_str()); });
	}

	// a light's kind by the reference it belongs to: a projectile's (no creature's), an explosion's, a hazard's, and on a person
	// an enchanted weapon's or a glow. a_ours: a light the mod made or claimed; of anyone else's lights on a person only a casting
	// light counts (a torch or a lantern is no spell). A creature's lights are Creatures' (rule file 6 1.3)
	[[nodiscard]] inline std::uint32_t KindByOwner(const RE::NiPointLight* a_light, RE::TESObjectREFR* a_owner, bool a_ours)
	{
		const auto* base = a_owner ? a_owner->GetBaseObject() : nullptr;
		if (!base) {
			return 0;
		}
		if (base->Is(RE::FormType::Explosion)) {
			return kExplosions;
		}
		if (base->Is(RE::FormType::Hazard)) {
			return kGround;
		}
		if (base->Is(RE::FormType::Projectile)) {
			// an arrow is no spray, stream or bolt, and a glowing one stands where it hit for minutes
			if (const auto* kind = base->As<RE::BGSProjectile>(); kind && kind->IsArrow()) {
				return 0;
			}
			const auto* projectile = skyrim_cast<RE::Projectile*>(a_owner);
			const auto  shooter = projectile ? projectile->GetProjectileRuntimeData().shooter.get() : RE::NiPointer<RE::TESObjectREFR>{};
			return shooter && CreatureSpells::IsCreature(shooter->As<RE::Actor>()) ? 0 : kStreams;
		}
		auto* actor = a_owner->As<RE::Actor>();
		if (!actor || CreatureSpells::IsCreature(actor)) {
			return 0;
		}
		if (!a_ours) {
			const auto& casters = actor->GetActorRuntimeData().magicCasters;
			const bool  casting = std::ranges::any_of(casters, [a_light](const RE::ActorMagicCaster* a_caster) {
				const auto* bs = a_caster ? a_caster->light.get() : nullptr;
				return bs && bs->light.get() == a_light;
			});
			if (!casting) {
				return 0;
			}
		}
		return InWeapon(a_light) ? kEnchanted : kGlows;
	}

	namespace Detail
	{
		struct Carrier
		{
			RE::NiPointer<RE::NiPointLight> light;
			RE::NiPointer<RE::BSLight>      bs;
			RE::NiPointer<RE::NiNode>       bone;
			int                             idle{ 0 };     // frames it carried nothing
			int                             rest{ 0 };     // frames before it may be made again (a light removed is not added the same frame)
			float                           rise{ 0.0f };  // the held one: how far it has come up since it was shown, 0 to 1
		};

		inline constexpr float kReadyFade = 0.06f;  // the game files no light under its rooms below 0.05

		// a carrier's lit lights this frame, summed
		struct Hand
		{
			std::vector<RE::NiPointLight*>  lights;
			float                           total{ 0.0f };
			float                           shown{ 0.0f };     // the strength its carrier takes where that is not the sum (Gather); 0: the sum
			float                           farthest{ 0.0f };  // the farthest reach of its lights (an inverse-square one's: LightMath.h DrawnReach)
			RE::NiColor                     mixed{};
			RE::NiPoint3                    radius{};
			RE::NiPoint3                    middle{};  // fade-weighted, in the world
			RE::NiPointLight*               strongest{ nullptr };
			RE::NiLight::LIGHT_RUNTIME_DATA base{};  // the strongest light's values: its words and ambient as its route wrote them
		};

		// both on the third-person root; main thread only
		inline std::array<Carrier, kCarriers> gCarriers;
		// a carrier that carried nothing this long goes out of the scene (kept that long, dark and hidden, so a flicker to nothing or
		// a quick swap of spells does not take it off and add it again)
		inline constexpr int   kIdleFrames = 90;
		inline constexpr float kRise = 0.3f;  // Open Shaders fades a light's first shadow in over 0.25 s: bright any sooner, it shines through the player
		// away no longer than this, it was a flicker to nothing: it comes back as bright as it was
		inline constexpr int kBlinkFrames = 10;
		inline constexpr int kRestFrames = 2;
		inline constexpr int kRefusedFrames = 60;  // the scene refused one (a full light list): not asked again every frame

		// THE GAME DRAWS FOUR SHADOW LIGHTS. It goes down the scene's shadow lights, asks each one's UpdateCamera and stops at the fourth that is
		// in view (Signatures 107137 +0x1A6, +0x1BF); a shadow light it did not take is drawn by nobody. So a carrier stands in for the player's lights
		// only while the game takes it: the carries since its UpdateCamera last answered yes, counted here, and past a few of them the player's own lights
		// stay lit. The shadow step answers for the game, the player update counts
		inline std::array<std::atomic<int>, kCarriers> gUntaken{};
		inline constexpr int                           kUntakenFrames = 3;

		// the count belongs to the light that hangs: one taken off, or that the scene refused, leaves none to the next in its place
		inline void ForgetTaken(const Carrier& a_carrier)
		{
			gUntaken[static_cast<std::size_t>(&a_carrier - gCarriers.data())].store(0, std::memory_order_relaxed);
		}

		// this carry's carrier is one the game draws
		[[nodiscard]] inline bool StandsIn(std::size_t a_index, const Mod& a_mod)
		{
			auto&     untaken = gUntaken[a_index];
			const int since = untaken.load(std::memory_order_relaxed);
			if (since < kUntakenFrames) {
				untaken.store(since + 1, std::memory_order_relaxed);
				return true;
			}
			if (gReading.leftLit.fetch_add(1, std::memory_order_relaxed) == 0) {
				SKSE::log::info("{}: the game draws no shadow light of ours here (four drawn already, or ours out of view), so the lights in the hands stay lit without its shadow (said once)", a_mod.name);
			}
			return false;
		}

		inline void TakeOff(Carrier& a_carrier, RE::ShadowSceneNode* a_scene)
		{
			if (!a_carrier.light) {
				return;
			}
			// its own turn, given back before the scene's removal is asked for
			ForgetAim(a_carrier.bs.get());
			LightKit::TakeOff(a_scene, a_carrier.bs);
			if (a_carrier.light->parent) {
				a_carrier.light->parent->DetachChild(a_carrier.light.get());
			}
			a_carrier = {};
			a_carrier.rest = kRestFrames;
			ForgetTaken(a_carrier);
		}

		inline void TakeOffAll()
		{
			auto* scene = LightKit::Scene();
			for (auto& carrier : gCarriers) {
				TakeOff(carrier, scene);
			}
		}

		inline void Clear(Hand& a_hand)
		{
			a_hand.lights.clear();
			a_hand.total = 0.0f;
			a_hand.shown = 0.0f;
			a_hand.farthest = 0.0f;
			a_hand.mixed = RE::NiColor{};
			a_hand.radius = {};
			a_hand.middle = {};
			a_hand.strongest = nullptr;
			a_hand.base = {};
		}

		// an inverse-square light: its flag word read only where the lighting draws inverse square (gInverseSquare)
		[[nodiscard]] inline bool IslOn(RE::NiLight* a_light) noexcept
		{
			return gInverseSquare.load(std::memory_order_relaxed) && LightKit::Isl::On(a_light);
		}

		// how far a light carries: a plain light its radius, an inverse-square one as far as its fade and cutoff carry it, as Light
		// Limit Fix draws an inverse-square light only to the reach its fade and cutoff give, whatever its radius says (the game's
		// spray light, radius 746, would otherwise light no farther than our rows); its cutoff word of exactly 1 is drawn at Light
		// Limit Fix's default (LightMath.h DrawnCutoff), not at 1
		[[nodiscard]] inline float ReachOf(RE::NiPointLight* a_light)
		{
			const auto& rt = a_light->GetLightRuntimeData();
			return IslOn(a_light) ? LightKit::DrawnReach(rt.fade, LightKit::Isl::DrawnCutoff(LightKit::Isl::Cutoff(a_light)), rt.radius.z) :
			                        rt.radius.x;
		}

		// the light a ground point gets from a light of a_fade and a_reach a_away from it, a_height above it (BeamRow.h's measure)
		// An inverse-square light (a_isl, of a_size) falls off as its shader draws it (LightMath.h), and is measured past its reach too: a
		// held light flickers over that edge and back, and the strength of two hands would jump with it
		[[nodiscard]] inline float GroundOf(float a_fade, float a_reach, float a_away, float a_height, bool a_isl, float a_size) noexcept
		{
			if (a_away <= 0.0f || (!a_isl && a_away >= a_reach)) {
				return 0.0f;
			}
			if (a_isl) {
				return LightKit::kK * a_fade / (a_away * a_away + LightKit::kReachOffset * a_size * a_size) * a_height / a_away;
			}
			const float f = 1.0f - a_away / a_reach;
			return a_fade * f * f * a_height / a_away;
		}

		// a light that reaches no farther than one unit lights nothing: no member, so it neither places a carrier nor counts as a
		// hand's own light (Illuminated's follow light, radius 1, stands in for a casting light Light Placer's rows replace), and
		// never the spell pick (PickSpellLight), which would leave the spell group empty while a lit light ranked below it
		[[nodiscard]] constexpr bool Reaches(float a_reach) noexcept { return a_reach > 1.0f; }

		// one light of the player's: lit this frame, reaching past its own place, and not already counted
		inline void Add(Hand& a_hand, RE::NiPointLight* a_light)
		{
			const auto& rt = a_light->GetLightRuntimeData();
			if (rt.fade <= 0.0f || a_light->GetAppCulled() || std::ranges::find(a_hand.lights, a_light) != a_hand.lights.end()) {
				return;
			}
			// the carrier keeps the farthest reach of its members (ReachOf)
			const bool  isl = IslOn(a_light);
			const float reach = ReachOf(a_light);
			if (!Reaches(reach)) {
				return;
			}
			a_hand.lights.push_back(a_light);
			a_hand.total += rt.fade;
			a_hand.mixed.red += rt.diffuse.red * rt.fade;
			a_hand.mixed.green += rt.diffuse.green * rt.fade;
			a_hand.mixed.blue += rt.diffuse.blue * rt.fade;
			a_hand.farthest = std::max(a_hand.farthest, reach);
			// an inverse-square light's radius is the renderer's, written from the fade it saw last frame (the dark radius after a fade
			// of 0): never below what its fade reaches now, so a light just lit gives the carrier no radius of 1
			const float radius = isl ? std::max(rt.radius.x, reach) : rt.radius.x;
			a_hand.radius = { std::max(a_hand.radius.x, radius), std::max(a_hand.radius.y, rt.radius.y), std::max(a_hand.radius.z, rt.radius.z) };
			a_hand.middle += a_light->world.translate * rt.fade;
			if (!a_hand.strongest || rt.fade > a_hand.base.fade) {
				a_hand.strongest = a_light;
				a_hand.base = rt;
			}
		}

		[[nodiscard]] inline bool HandNode(const RE::NiAVObject& a_node) { return HandWalk::HandPart(a_node.name.c_str()); }

		// the body a light at the player's hands or in a weapon, staff or shield of the player's hangs in, drawn or sheathed; null for any
		// other light. While a weapon is drawn or put away it still hangs, or hangs again, at its sheath
		[[nodiscard]] inline const RE::NiAVObject* HeldIn(const RE::NiPointLight* a_light, const RE::PlayerCharacter* a_player)
		{
			const RE::NiAVObject* body = a_player ? a_player->Get3D(false) : nullptr;
			const RE::NiAVObject* view = a_player ? a_player->Get3D(true) : nullptr;
			const RE::NiAVObject* from = a_light->parent;
			return HandWalk::BodyHolding(from, body, view, [](const RE::NiAVObject& a_node) { return HandNode(a_node) || HandWalk::WeaponPart(a_node.name.c_str()); });
		}

		// the lights the player holds, read off the scene's own lists: a distance first, then the few lights on the player by their parents
		inline void Held(RE::ShadowSceneNode* a_scene, const Mod& a_mod, const RE::PlayerCharacter* a_player, const RE::NiAVObject* a_body, const RE::NiAVObject* a_view, Hand& a_hand)
		{
			constexpr float                   kOnPlayer = 300.0f;  // nothing worn or held hangs farther from the root
			std::array<const RE::NiLight*, 2> casting{};
			for (std::size_t h = 0; h < 2; ++h) {
				const auto* caster = a_player->GetActorRuntimeData().magicCasters[h];
				const auto* bs = caster ? caster->light.get() : nullptr;
				casting[h] = bs ? bs->light.get() : nullptr;
			}
			const auto& at = a_body->world.translate;
			const auto  look = [&](const auto& a_list) {
				for (const auto& bs : a_list) {
					auto* object = bs ? bs->light.get() : nullptr;
					if (!object || object->GetAppCulled() || object->world.translate.GetSquaredDistance(at) > kOnPlayer * kOnPlayer) {
						continue;
					}
					auto* light = netimmerse_cast<RE::NiPointLight*>(object);
					if (!light || std::ranges::any_of(gCarriers, [light](const Carrier& a_c) { return a_c.light.get() == light; })) {
						continue;
					}
					// the light of the body in view, and in first person of the third-person one too: the ground twins hang there
					const auto* in = HeldIn(light, a_player);
					if (!in || (in != a_body && in != a_view)) {
						continue;
					}
					if (light == casting[0] || light == casting[1] || (a_mod.ours && a_mod.ours(light)) || (a_mod.spellKind && (a_mod.spellKind(light) & kEnchanted) != 0)) {
						Add(a_hand, light);
					}
				}
			};
			look(a_scene->GetRuntimeData().activeLights);
			look(a_scene->GetRuntimeData().activeShadowLights);
		}

		// a carrier's own turn on the root: its front axis (the X column) back toward the body, its side to the right, up as it is
		[[nodiscard]] inline RE::NiMatrix3 TowardBody()
		{
			RE::NiMatrix3 turn;
			turn.entry[0][0] = 0.0f;
			turn.entry[1][0] = -1.0f;
			turn.entry[2][0] = 0.0f;
			turn.entry[0][1] = 1.0f;
			turn.entry[1][1] = 0.0f;
			turn.entry[2][1] = 0.0f;
			turn.entry[0][2] = 0.0f;
			turn.entry[1][2] = 0.0f;
			turn.entry[2][2] = 1.0f;
			return turn;
		}

		// a_hand's light written onto a carrier at a_local on a_bone, where it hangs; false when there is none (resting after a
		// removal, or refused by the scene). Its local place and values are written only here, and the shadow step moves its world place
		// only between this frame's carry and the next TakeBack, so no turn is taken here; the scene's own locks (adding, removing)
		// are never asked for inside one
		inline bool Carry(Carrier& a_carrier, RE::NiNode* a_bone, const Hand& a_hand, const RE::NiPoint3& a_local, const Mod& a_mod, RE::ShadowSceneNode* a_scene)
		{
			if (a_carrier.light && a_carrier.bone.get() != a_bone) {
				TakeOff(a_carrier, a_scene);  // a new body or skeleton: hung again on the new bone
			}
			bool fresh = false;
			if (!a_carrier.light) {
				if (a_carrier.rest > 0) {
					return false;
				}
				auto* light = LightKit::CloneLight();
				if (!light) {
					return false;
				}
				light->name = a_mod.name;
				if (a_mod.mark) {
					a_mod.mark(light);
				}
				light->GetLightRuntimeData().radius.x = -1.0f;  // the first carry always sets the attenuation
				a_carrier.light.reset(light);
				a_carrier.bone.reset(a_bone);
				fresh = true;
			}
			auto* light = a_carrier.light.get();
			if (light->GetLightRuntimeData().radius.x != a_hand.radius.x) {
				// first: it writes the same two words Community Shaders reads its flag and cutoff from, which the copy below then sets
				light->SetLightAttenuation(a_hand.radius.x);
			}
			auto& rt = light->GetLightRuntimeData();
			if (a_hand.strongest) {
				rt = a_hand.base;
			}
			rt.fade = a_hand.shown > 0.0f ? a_hand.shown : a_hand.total;
			if (&a_carrier == &gCarriers[kHeld]) {
				a_carrier.rise = fresh || a_carrier.idle > kBlinkFrames ? 0.0f : std::min(a_carrier.rise + RE::GetSecondsSinceLastFrame() / kRise, 1.0f);
				if (a_hand.strongest) {
					rt.fade = std::max(rt.fade * a_carrier.rise * a_carrier.rise, std::min(rt.fade, kReadyFade));
				}
			}
			rt.diffuse = RE::NiColor{ a_hand.mixed.red / a_hand.total, a_hand.mixed.green / a_hand.total, a_hand.mixed.blue / a_hand.total };
			rt.radius = a_hand.radius;
			// the cutoff that gives the fade written above the farthest reach at the largest size, with the shader's own size term that Add measured
			// each member with; written as it is: Light Limit Fix reads a light's runtime cutoff unclamped and takes exactly 1 for "the
			// default", so the carry steps off 1 and keeps it above 0
			if (IslOn(light) && a_hand.farthest > 0.0f) {
				float cutoff = LightKit::kK * rt.fade / (a_hand.farthest * a_hand.farthest + LightKit::kReachOffset * a_hand.radius.z * a_hand.radius.z);
				if (cutoff == 1.0f) {
					cutoff = std::nextafter(1.0f, 0.0f);
				}
				LightKit::Isl::SetCutoff(light, cutoff, std::numeric_limits<float>::min(), std::numeric_limits<float>::max());
			}
#ifdef FADE_DEBUG_PAGE
			// the testing DLL only: each member's two words and reach, and the cutoff the carry wrote and reads back (the shadows instrument)
			static std::array<std::uint32_t, kCarriers> carried{};
			const auto                                  slot = static_cast<std::size_t>(&a_carrier - gCarriers.data());
			if (slot < kCarriers && carried[slot]++ % 60 == 0) {
				for (auto* member : a_hand.lights) {
					const auto& mrt = member->GetLightRuntimeData();
					const auto  words = LightKit::Isl::Read(member);
					const bool  isl = IslOn(member);
					const float reach = isl ? LightKit::DrawnReach(mrt.fade, LightKit::Isl::DrawnCutoff(LightKit::Isl::Cutoff(member)), mrt.radius.z) : mrt.radius.x;
					SKSE::log::info("[HAND-SHADOW] carrier {} member {} | flags {:08X} isl {} | cutoff {:.4f} | fade {:.2f} | radius {:.1f},{:.1f},{:.1f} | reach {:.1f}", slot,
						member->name.empty() ? "(unnamed)" : member->name.c_str(), words[0], isl, LightKit::Isl::Cutoff(member), mrt.fade, mrt.radius.x, mrt.radius.y,
						mrt.radius.z, reach);
				}
				const auto words = LightKit::Isl::Read(light);
				SKSE::log::info("[HAND-SHADOW] carrier {} wrote | flags {:08X} isl {} | total {:.2f} farthest {:.1f} radius z {:.1f} | cutoff read back {:.6f} | {} members", slot,
					words[0], IslOn(light), a_hand.total, a_hand.farthest, a_hand.radius.z, LightKit::Isl::Cutoff(light), a_hand.lights.size());
			}
#endif
			const bool moved = fresh || light->local.translate.GetSquaredDistance(a_local) > 0.01f;
			if (moved) {
				light->local = RE::NiTransform{};
				light->local.rotate = TowardBody();
				light->local.translate = a_local;
			}
			if (fresh) {
				// not portal strict: in front of the player it lights the player and the people near by indoors, as the ground twins do
				auto* bs = LightKit::Hang(a_bone, light, a_scene, 1.0f, false, true);
				if (!bs) {
					a_carrier = {};
					a_carrier.rest = kRefusedFrames;
					ForgetTaken(a_carrier);
					return false;
				}
				a_carrier.bs.reset(bs);
				// the shadow step reaches only an omni shadow light: once, which kind the scene made (a line only this build writes)
				static bool told = false;
				if (!told) {
					told = true;
					const bool omni = skyrim_cast<RE::BSShadowParabolicLight*>(bs) != nullptr;
					SKSE::log::info("{}: carrier hung as {}", a_mod.name, omni ? "an omni shadow light, moved at the shadow step" : "a light the shadow step does not reach");
				}
			} else if (moved) {
				RE::NiUpdateData update{};
				light->Update(update);
			}
			LightKit::ShowAgain(light);  // hidden while it carried nothing: filed under the rooms the player walked into since
			a_carrier.idle = 0;
			return true;
		}

		[[nodiscard]] inline bool WasOurs(const RE::NiLight* a_light) { return std::ranges::find(gUnmarked, a_light, &Unmarked::light) != gUnmarked.end(); }

		// right after TakeBack nothing is held, so a light of gUnmarked that wears the mark again got it back from Light Placer: off once more
		inline void TakeMarksOff(RE::ShadowSceneNode* a_scene)
		{
			if (gUnmarked.empty() || !gWritten.empty()) {
				return;
			}
			const auto look = [](const auto& a_list) {
				for (const auto& bs : a_list) {
					auto* light = bs ? bs->light.get() : nullptr;
					if (light && WasOurs(light) && (LightKit::Isl::Read(light)[0] & kDisabled) != 0) {
						MarkDisabled(light, false);
					}
				}
			};
			look(a_scene->GetRuntimeData().activeLights);
			look(a_scene->GetRuntimeData().activeShadowLights);
			std::erase_if(gUnmarked, [](Unmarked& a_one) { return --a_one.looks <= 0; });
		}

		// each of a_hand's lights dark and hidden for the frame, its own values kept for TakeBack (in the caller's turn)
		inline void Darken(const Hand& a_hand)
		{
#ifdef FADE_DEBUG_PAGE
			const bool words = gFlagWords.load(std::memory_order_relaxed) && gMarkDark.load(std::memory_order_relaxed);
#else
			const bool words = gFlagWords.load(std::memory_order_relaxed);
#endif
			for (auto* light : a_hand.lights) {
				// noted already: lit again only for an update still running (Lend), whose end darkens it. Noted twice, the two would give each
				// other the dark state for the light's own, and it would stay hidden
				if (std::ranges::any_of(gWritten, [light](const Written& a_one) { return a_one.light.get() == light; })) {
					continue;
				}
				// one marked already is another hold's to clear, but for a mark of ours Light Placer wrote back
				const bool mark = words && ((LightKit::Isl::Read(light)[0] & kDisabled) == 0 || WasOurs(light));
				auto&      rt = light->GetLightRuntimeData();
				gWritten.push_back({ .light = RE::NiPointer<RE::NiPointLight>(light), .ownFade = rt.fade, .ownRadius = rt.radius.x, .ownCulled = light->GetAppCulled(), .marked = mark, .owner = OwnerByParents(light), .lent = {} });
				rt.fade = 0.0f;
				light->SetAppCulled(true);
				if (mark) {
					MarkDisabled(light, true);
				}
			}
		}

		// The lights the held one stood in for last. A weapon put away leaves the body with its lights in it, and the scene has them a while longer:
		// given back they would light the room without the player's shadow. Hanging under nobody they are put out, and nothing here holds them: the
		// scene lets a light go only when nobody else does. Main thread only
		struct Stood
		{
			const RE::NiLight* light{ nullptr };  // compared with the scene's own lights only, read through those
			RE::BSFixedString  name;              // with it, so a light made later at that address is not taken for it
			float              fade{ 0.0f };      // its own values, once put out
			float              radius{ 0.0f };
			bool               out{ false };
#ifdef FADE_DEBUG_PAGE
			bool told{ false };
#endif
		};
		inline std::vector<Stood> gStood;

		inline void Note(const RE::NiLight* a_light)
		{
			if (std::ranges::find(gStood, a_light, &Stood::light) == gStood.end()) {
				gStood.push_back({ .light = a_light, .name = a_light->name });
			}
		}

		// after TakeBack: the ones that hang under nobody go dark; one that hangs under somebody again has its own values back. One put out that
		// leaves the scene is remembered: an effect suspended while its weapon goes from the hip to the hand resumes with the very same light,
		// and Light Placer, which never hid it, never shows it again
		inline void PutOutLoose(RE::ShadowSceneNode* a_scene, const RE::PlayerCharacter* a_player)
		{
			if (gStood.empty()) {
				return;
			}
			static std::vector<RE::NiPointLight*> there;
			there.clear();
			const auto look = [](const auto& a_list) {
				for (const auto& bs : a_list) {
					auto* light = bs ? bs->light.get() : nullptr;
					if (light && std::ranges::find(gStood, light, &Stood::light) != gStood.end()) {
						if (auto* point = netimmerse_cast<RE::NiPointLight*>(light)) {
							there.push_back(point);
						}
					}
				}
			};
			look(a_scene->GetRuntimeData().activeLights);
			look(a_scene->GetRuntimeData().activeShadowLights);
			std::erase_if(gStood, [&](Stood& a_one) {
				const auto it = std::ranges::find_if(there, [&](const RE::NiPointLight* a_light) { return a_light == a_one.light; });
				if (it == there.end()) {
#ifdef FADE_DEBUG_PAGE
					if (a_one.out && !std::exchange(a_one.told, true)) {
						SKSE::log::info("[HELD-HIDDEN] put out, then gone from the scene's lists: remembered | {}", static_cast<const void*>(a_one.light));
					}
#endif
					return !a_one.out;
				}
				auto* light = *it;
				if (light->name != a_one.name) {
					return true;
				}
				auto& rt = light->GetLightRuntimeData();
				if (HeldIn(light, a_player) || OwnerByParents(light)) {
					if (a_one.out) {
						rt.fade = rt.fade == 0.0f ? a_one.fade : rt.fade;
						rt.radius.x = rt.radius.x == kDarkRadius ? a_one.radius : rt.radius.x;
						// Light Placer keeps why it hides a light in the top byte of this word; 0: it shows it
						const bool hidden = gFlagWords.load(std::memory_order_relaxed) && gPlaced && gPlaced(light) && (LightKit::Isl::Read(light)[0] >> 24) != 0;
						light->SetAppCulled(hidden);
#ifdef FADE_DEBUG_PAGE
						SayHidden("hangs under somebody again, given back", light, rt.fade);
#endif
					}
					return true;
				}
				if (!a_one.out) {
#ifdef FADE_DEBUG_PAGE
					SayHidden("hangs under nobody, put out", light, rt.fade);
#endif
					a_one = { .light = light, .name = light->name, .fade = rt.fade, .radius = rt.radius.x, .out = true };
				}
				rt.fade = 0.0f;
				light->SetAppCulled(true);
				return false;
			});
		}

		// the player's body the camera sees
		[[nodiscard]] inline RE::NiAVObject* ViewOf(const RE::PlayerCharacter* a_player)
		{
			const auto* camera = RE::PlayerCamera::GetSingleton();
			return a_player->Get3D(REL::Module::IsVR() || (camera && camera->IsInFirstPerson()));
		}

		// a light that hangs only after this frame's carry: Light Placer hangs a weapon's or a spell's as its model arrives, and it would shine this
		// one frame without the player's shadow. The frame's first shadow step comes after it and darkens it as the carry did the others
		inline void DarkenLate()
		{
			const auto* mod = gStoodFor.exchange(nullptr, std::memory_order_relaxed);
			if (!mod) {
				return;
			}
			const auto* player = RE::PlayerCharacter::GetSingleton();
			const auto* body = player && player->Is3DLoaded() ? player->Get3D(false) : nullptr;
			auto*       scene = LightKit::Scene();
			if (!body || !scene) {
				return;
			}
			const LightKit::Cost::Scope cost{ 12, "the player's shadow at the shadow step" };
			static Hand                 late;
			const auto                  turn = LightKit::Turn();
			Clear(late);
			// the body in view, as Carry asks: a light in the one out of view would go dark with none of ours to stand in for it
			Held(scene, *mod, player, body, ViewOf(player), late);
			for (auto* light : late.lights) {
				Note(light);
			}
			Darken(late);
			gHolding.store(!gWritten.empty(), std::memory_order_release);
		}

		// what the shadow step needs of a carrier (in the caller's turn). a_moved: the lights it follows there, read before Darken; null for
		// the held one, which its root moves. a_cut: what its shadow leaves out
		inline void Keep(std::size_t a_index, const Carrier& a_carrier, const Hand* a_moved, RE::NiAVObject* a_body, RE::NiAVObject* a_torso, RE::NiAVObject* a_cut)
		{
			auto& aim = gAimed[a_index];
			aim.lights.clear();
			if (a_moved) {
				for (auto* light : a_moved->lights) {
					aim.lights.push_back({ .light = RE::NiPointer<RE::NiPointLight>(light), .fade = light->GetLightRuntimeData().fade });
				}
			}
			aim.carrier = a_carrier.light;
			aim.body.reset(a_body);
			aim.torso.reset(a_torso);
			aim.cut.reset(a_cut);
			gAimAt[a_index].store(a_carrier.bs.get(), std::memory_order_relaxed);
		}

		// the fade-weighted middle of a_lights where their parents hang now (the lights themselves are culled for the frame, the
		// parents never are); false when none still hangs
		[[nodiscard]] inline bool MiddleNow(const std::vector<Weighted>& a_lights, RE::NiPoint3& a_out)
		{
			RE::NiPoint3 sum{};
			float        total = 0.0f;
			for (const auto& weighted : a_lights) {
				const auto* parent = weighted.light ? weighted.light->parent : nullptr;
				if (!parent || weighted.fade <= 0.0f) {
					continue;
				}
				sum += (parent->world * weighted.light->local.translate) * weighted.fade;
				total += weighted.fade;
			}
			if (total <= 0.0f) {
				return false;
			}
			a_out = sum * (1.0f / total);
			return true;
		}

		// the body's middle, halfway between the two bones LightKit::OutOfBody keeps the carrier off; false without them
		[[nodiscard]] inline bool BodyMiddle(RE::NiAVObject* a_torso, RE::NiPoint3& a_out)
		{
			static const RE::BSFixedString pelvisName{ "NPC Pelvis [Pelv]" };
			static const RE::BSFixedString neckName{ "NPC Neck [Neck]" };
			const auto*                    pelvis = a_torso ? a_torso->GetObjectByName(pelvisName) : nullptr;
			const auto*                    neck = a_torso ? a_torso->GetObjectByName(neckName) : nullptr;
			if (!pelvis || !neck) {
				return false;
			}
			a_out = (pelvis->world.translate + neck->world.translate) * 0.5f;
			return true;
		}

		// the carrier's world rotation with its front axis (the X column) from a_point to the body's middle: the game splits the omni
		// shadow into two halves on the plane square to that axis (Signatures rows 231, 232), so the body lies in the middle of one half
		inline void FaceFrom(RE::NiPointLight* a_carrier, const RE::NiPoint3& a_point, const RE::NiPoint3& a_toward)
		{
			RE::NiPoint3 front = a_toward - a_point;
			if (front.Unitize() < 1.0f) {
				return;
			}
			RE::NiPoint3 side = RE::NiPoint3{ 0.0f, 0.0f, 1.0f }.Cross(front);
			if (side.Unitize() < 0.001f) {
				// straight above or below the body: any side square to the front axis
				side = RE::NiPoint3{ 0.0f, 1.0f, 0.0f }.Cross(front);
				side.Unitize();
			}
			const RE::NiPoint3 up = front.Cross(side);
			auto&              rotate = a_carrier->world.rotate;
			const RE::NiPoint3 was{ rotate.entry[0][0], rotate.entry[1][0], rotate.entry[2][0] };
			const float        along = std::clamp(was.Dot(front) / std::max(was.Length(), 0.0001f), -1.0f, 1.0f);
			gReading.lastSeam.store(std::acos(std::abs(along)) * 57.29578f, std::memory_order_relaxed);
			const std::array<RE::NiPoint3, 3> axes{ front, side, up };
			for (std::size_t c = 0; c < 3; ++c) {
				rotate.entry[0][c] = axes[c].x;
				rotate.entry[1][c] = axes[c].y;
				rotate.entry[2][c] = axes[c].z;
			}
		}

		inline void FaceHer(RE::NiPointLight* a_carrier, RE::NiAVObject* a_torso, const RE::NiPoint3& a_point)
		{
			RE::NiPoint3 middle{};
			if (BodyMiddle(a_torso, middle)) {
				FaceFrom(a_carrier, a_point, middle);
			}
		}

		// the shadow step of a_light, after this frame's world update: the spell carrier put where its lights hang now, from where the root took
		// it. Returns that place, nowhere when it found no carrier of this light to move; asked again in the same frame it moves nothing
		[[nodiscard]] inline RE::NiPoint3 Aim(const RE::BSLight* a_light)
		{
			const auto turn = LightKit::Turn();
			auto&      aim = gAimed[kSpell];
			if (gAimAt[kSpell].load(std::memory_order_relaxed) != a_light || !aim.carrier) {
				return Nowhere();
			}
			const LightKit::Cost::Scope cost{ 12, "the player's shadow at the shadow step" };
			RE::NiPoint3                point{};
			if (!MiddleNow(aim.lights, point)) {
				return Nowhere();
			}
			if (aim.body) {
				point = LightKit::OutOfBody(aim.body.get(), point);
			}
			auto*              carrier = aim.carrier.get();
			const RE::NiPoint3 shift = point - carrier->world.translate;
			carrier->world.translate = point;
			carrier->worldBound.center += shift;
			if (shift.SqrLength() > 0.0001f) {  // asked again in one frame it stands there already
				Record(gReading.shifts, gReading.shiftSum, gReading.lastShift, gReading.worstShift, shift.Length());
			}
			if (aim.torso) {
				FaceHer(carrier, aim.torso.get(), point);
			}
#ifdef FADE_DEBUG_PAGE
			// the testing DLL only: the spell carrier and the lights it took as the shadow step finds them, after every writer
			static std::uint32_t told = 0;
			if (told++ % 60 == 0) {
				const auto& rt = carrier->GetLightRuntimeData();
				SKSE::log::info("[SPELL-CARRIER] at the shadow step: carrier radius {:.1f}", rt.radius.x);
				for (const auto& weighted : aim.lights) {
					if (weighted.light) {
						SKSE::log::info("[SPELL-CARRIER] at the shadow step: took {} radius {:.1f} scale world {:.3f}", weighted.light->name.empty() ? "(unnamed)" : weighted.light->name.c_str(),
							weighted.light->GetLightRuntimeData().radius.x, weighted.light->world.scale);
					}
				}
			}
#endif
			return point;
		}

		// after the game's own call: how far its first shadow camera stands from a_point, where the step put the carrier (the call
		// copies the light node's world place into the camera's local place - Signatures row 231)
		inline void NoteGap(RE::BSShadowParabolicLight* a_light, const RE::NiPoint3& a_point)
		{
			const RE::NiCamera* camera = nullptr;
			if (REL::Module::IsVR()) {
				for (auto& descriptor : a_light->GetVRRuntimeData().shadowmapDescriptors) {
					camera = camera ? camera : descriptor.camera[0].get();
				}
			} else {
				for (auto& descriptor : a_light->GetRuntimeData().shadowmapDescriptors) {
					camera = camera ? camera : descriptor.camera.get();
				}
			}
			if (camera) {
				Record(gReading.gaps, gReading.gapSum, gReading.lastGap, gReading.worstGap, camera->local.translate.GetDistance(a_point));
			}
		}

		// a light the game makes from a record in a hand is added with a depth bias of 0 (read in game; AddLight stores it as it is, Signatures
		// 106326 +0x15B), and all that lies past such a light's stated radius then reads as in shadow: a spell in one hand lit a round patch of
		// the floor and nothing past it. It gets the bias every light of ours is added with, before its maps are drawn
		inline void GiveDepthBias(RE::BSShadowLight* a_light)
		{
			auto& bias = REL::Module::IsVR() ? a_light->GetVRRuntimeData().shadowBiasScale : a_light->GetRuntimeData().shadowBiasScale;
			if (bias == 0.0f) {
				bias = 1.0f;
			}
		}

		// one of the shadow lights Light Placer hangs from our files, and where it was last filed under its rooms
		struct Placed
		{
			const RE::BSLight* bs{ nullptr };  // compared only, with the next one
			const RE::NiLight* light{ nullptr };
			RE::NiPoint3       at{};
			bool               filed{ false };
			std::uint32_t      seen{ 0 };  // gUpdates as it was last asked of
		};
		inline std::vector<Placed>        gPlacedAt;
		inline std::atomic<std::uint32_t> gUpdates{ 0 };  // the player's updates so far (Carry)

		// Light Placer (5.2.0) gives a light to the scene before the light stands where it belongs, and never files it again: in a cell with
		// rooms it is under no room and stays dark. Filed once it shows and again a step on, as LightKit::Rooms does for the lights we add
		inline void FilePlaced(const RE::BSLight* a_light)
		{
			auto*       light = a_light->light.get();
			const auto* graph = a_light->portalGraph;
			if (!light || !graph || graph->rooms.empty() || !gPlaced(light)) {
				return;
			}
			LightKit::Guarded("a placed light's rooms", [a_light, light]() {
				{
					const auto turn = LightKit::Turn();
					// a light not asked of for a few updates left, and its address may be another's by now; one the game stopped short of is only filed again
					const auto now = gUpdates.load(std::memory_order_relaxed);
					const auto gone = [now](const Placed& a_one) { return now - a_one.seen > 2; };
					auto       it = std::ranges::find_if(gPlacedAt, [&](const Placed& a_one) { return a_one.bs == a_light && a_one.light == light; });
					if (it == gPlacedAt.end() || gone(*it)) {
						std::erase_if(gPlacedAt, [&](const Placed& a_one) { return a_one.bs == a_light || gone(a_one); });
						it = gPlacedAt.insert(gPlacedAt.end(), Placed{ .bs = a_light, .light = light, .at = {}, .filed = false, .seen = now });
					}
					it->seen = now;
					if (light->GetAppCulled()) {
						it->filed = false;  // shown again later, it is filed again
						return;
					}
					const auto& at = light->world.translate;
					// the game files none below this fade
					if (light->GetLightRuntimeData().fade < 0.05f || (it->filed && at.GetSquaredDistance(it->at) < LightKit::Rooms::kStep * LightKit::Rooms::kStep)) {
						return;
					}
					it->at = at;
					it->filed = true;
				}
				LightKit::FileAgain(light);
			});
		}

		// BSShadowLight::UpdateCamera on the omni shadow light: where a shadow light takes its node's place for its cameras, and where one
		// of ours that walked is filed under its rooms again. Idle: one float and two relaxed words, then the game's own call
		struct ShadowStep
		{
			static bool thunk(RE::BSShadowParabolicLight* a_this, const RE::NiCamera* a_camera)
			{
				GiveDepthBias(a_this);
				LightKit::Rooms::Look(a_this);
				if (gPlaced) {
					FilePlaced(a_this);
				}
				if (gStoodFor.load(std::memory_order_relaxed)) {
					LightKit::Guarded("a light hung late", []() { DarkenLate(); });
				}
				if (!gAimArmed.load(std::memory_order_relaxed)) {
					return func(a_this, a_camera);
				}
				const auto* light = static_cast<const RE::BSLight*>(a_this);
				if (std::ranges::none_of(gAimAt, [light](const auto& a_at) { return a_at.load(std::memory_order_relaxed) == light; })) {
					return func(a_this, a_camera);
				}
				RE::NiPoint3 point = Nowhere();
				LightKit::Guarded("the player's shadow step", [light, &point]() { point = Aim(light); });
				const bool result = func(a_this, a_camera);
				if (result) {
					for (std::size_t k = 0; k < kCarriers; ++k) {
						if (gAimAt[k].load(std::memory_order_relaxed) == light) {
							gUntaken[k].store(0, std::memory_order_relaxed);
						}
					}
				}
				if (!std::isnan(point.x)) {
					LightKit::Guarded("the player's shadow step's camera", [a_this, &point]() { NoteGap(a_this, point); });
				}
				return result;
			}

			static inline REL::Relocation<decltype(thunk)> func;
		};

#ifdef FADE_DEBUG_PAGE
		inline std::atomic<bool>          gBothSides{ true };  // the testing DLL: off shows the shadow as the game draws it
		inline std::atomic<std::uint32_t> gMarkedLast{ 0 };
#endif

		// The game draws only the outward side of a mesh into a shadow map unless the mesh is marked two-sided (a pass's group is picked by
		// that mark, Signatures 107636, and the one-sided groups cull the back, 107642). Clothes and armor are open shells: light from close
		// by comes in under a hem or a sleeve and out at the neck, and runs through the middle of the body's shadow. So the player's meshes
		// wear the mark while a light of ours is walked for its casters, and only then: while its map is drawn the game's jobs already file
		// the meshes of the view itself. Main thread, as the walk (ShadowCut.h)
		struct BothSides
		{
			static constexpr auto kMark = static_cast<std::uint64_t>(RE::BSShaderProperty::EShaderPropertyFlag::kTwoSided);
			// a mesh with this one goes to a one-sided group whatever its other mark says (Signatures 107661), so it is off for the walk
			static constexpr auto kOneGroup = static_cast<std::uint64_t>(RE::BSShaderProperty::EShaderPropertyFlag::kNoTransparencyMultiSample);

			struct Changed
			{
				RE::NiPointer<RE::BSShaderProperty> property;
				std::uint64_t                       set{ 0 };
				std::uint64_t                       cleared{ 0 };
			};
			static inline std::vector<Changed> marked;

			// other threads read these words while they draw, so the bit goes in and out in one step
			[[nodiscard]] static std::atomic_ref<std::uint64_t> WordOf(RE::BSShaderProperty& a_property) { return std::atomic_ref<std::uint64_t>{ reinterpret_cast<std::uint64_t&>(a_property.flags) }; }

			static void Mark()
			{
				const auto* player = RE::PlayerCharacter::GetSingleton();
				auto*       body = player && player->Is3DLoaded() ? player->Get3D(false) : nullptr;
				if (!body) {
					return;
				}
				RE::BSVisit::TraverseScenegraphGeometries(body, [](RE::BSGeometry* a_geometry) {
					auto* property = a_geometry ? netimmerse_cast<RE::BSLightingShaderProperty*>(a_geometry->GetGeometryRuntimeData().shaderProperty.get()) : nullptr;
					if (!property) {
						return RE::BSVisit::BSVisitControl::kContinue;
					}
					const auto    word = WordOf(*property).load(std::memory_order_relaxed);
					const Changed change{ .property = RE::NiPointer<RE::BSShaderProperty>(property), .set = kMark & ~word, .cleared = word & kOneGroup };
					if (change.set != 0 || change.cleared != 0) {
						marked.push_back(change);
						WordOf(*property).fetch_or(change.set, std::memory_order_relaxed);
						WordOf(*property).fetch_and(~change.cleared, std::memory_order_relaxed);
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				});
			}

			static void Unmark()
			{
				for (const auto& change : marked) {
					WordOf(*change.property).fetch_and(~change.set, std::memory_order_relaxed);
					WordOf(*change.property).fetch_or(change.cleared, std::memory_order_relaxed);
				}
				marked.clear();
			}

			[[nodiscard]] static bool Ours(const RE::BSLight* a_light)
			{
#ifdef FADE_DEBUG_PAGE
				if (!gBothSides.load(std::memory_order_relaxed)) {
					return false;
				}
#endif
				if (gPlaced && a_light->light && gPlaced(a_light->light.get())) {
					return true;
				}
				// every shadow light we added, the carriers too, is kept there
				if (!LightKit::Rooms::gAny.load(std::memory_order_relaxed)) {
					return false;
				}
				const auto turn = LightKit::Turn();
				return std::ranges::find(LightKit::Rooms::gFiled, a_light, &LightKit::Rooms::Filed::light) != LightKit::Rooms::gFiled.end();
			}

			static void thunk(RE::BSShadowLight* a_this, std::uint32_t& a_count, std::uint32_t a_channel, RE::NiAVObject* a_cullingScene)
			{
				// a walk begun inside another finds the mark on already
				if (!marked.empty() || !Ours(a_this)) {
					return func(a_this, a_count, a_channel, a_cullingScene);
				}
				LightKit::Guarded("the player's shadow from both sides", []() { Mark(); });
#ifdef FADE_DEBUG_PAGE
				gMarkedLast.store(static_cast<std::uint32_t>(marked.size()), std::memory_order_relaxed);
#endif
				func(a_this, a_count, a_channel, a_cullingScene);
				Unmark();
			}

			static inline REL::Relocation<decltype(thunk)> func;
		};

		// how bright the ground under a_point is from a_hand's lights where each really hangs: the game's smooth falloff and the ground's
		// cosine (BeamRow.h Ground, the measure a stream's row is laid by)
		[[nodiscard]] inline float GroundUnder(const Hand& a_hand, const RE::NiPoint3& a_point, float a_floor)
		{
			float total = 0.0f;
			for (auto* light : a_hand.lights) {
				const auto& at = light->world.translate;
				const float height = std::max(at.z - a_floor, 1.0f);
				const float x = at.x - a_point.x, y = at.y - a_point.y;
				const auto& rt = light->GetLightRuntimeData();
				total += GroundOf(rt.fade, ReachOf(light), std::sqrt(x * x + y * y + height * height), height, IslOn(light), rt.radius.z);
			}
			return total;
		}

		// one carrier for a row of lights: its reach takes in half of how far they stand apart, and its strength is the one that lights the
		// ground under it as the row does. The sum of the row's strengths at one place would be many times that and bleach the floor
		inline void Gather(Hand& a_hand, const RE::NiPoint3& a_point, float a_floor)
		{
			if (a_hand.lights.size() < 2 || !a_hand.strongest) {
				return;
			}
			// the carrier is drawn as its strongest member is: an inverse-square one by its cutoff (Carry), a plain one by its radius
			const bool isl = IslOn(a_hand.strongest);
			float      reach = isl ? a_hand.farthest : a_hand.radius.x;
			for (auto* light : a_hand.lights) {
				const float own = isl ? ReachOf(light) : light->GetLightRuntimeData().radius.x;
				reach = std::max(reach, own + 0.5f * light->world.translate.GetDistance(a_point));
			}
			const float height = std::max(a_point.z - a_floor, 1.0f);
			const float row = GroundUnder(a_hand, a_point, a_floor);
			const float one = GroundOf(1.0f, reach, height, height, isl, a_hand.radius.z);
			if (row > 0.0f && one > 0.0f) {
				a_hand.radius.x = std::max(a_hand.radius.x, reach);
				a_hand.farthest = std::max(a_hand.farthest, reach);
				a_hand.shown = std::clamp(row / one, a_hand.base.fade, a_hand.total);
			}
		}

		// where the held light stands on the root: ahead of the chest and above raised hands, so the shadow is a person's; from belt height the
		// hands throw wings bigger than the body. A crouch brings the hands down with it, so it goes lower there, over kSettle seconds
#ifdef FADE_DEBUG_PAGE
		inline std::atomic<float> gAhead{ 60.0f }, gHeight{ 85.0f }, gSneakHeight{ 55.0f };  // the testing DLL: moved live to compare places
#else
		inline constexpr float gAhead = 60.0f, gHeight = 85.0f, gSneakHeight = 55.0f;
#endif
		inline constexpr float kSettle = 0.3f;
		// so near on the game's own lighting that no floor or wall gives it a place in its short light list, where a shadow light goes before the
		// lamps. A shader mod with inverse square has no such list and makes the shadow for the radius it finds
		inline constexpr float kReadyRadius = 16.0f, kReadyRadiusShaders = 256.0f;
		inline constexpr float kLinger = 0.5f;  // hands down, ours stands in this long at most for a light that shines on: a bound weapon's, until it is gone
		inline constexpr float kOffWall = 6.0f;
		// nearer than this Open Shaders takes the chest for a part of the light and leaves it out of the shadow; only a wall or a person nearer
		// than that brings it closer, kOffFace before them, never into the chest
		inline constexpr float kNearestStand = 30.0f, kOffFace = 2.0f, kChest = 12.0f;
		inline constexpr float kUnderNeck = 28.0f;  // on foot the light stands this far under the neck; in the saddle it is measured from there
		inline RE::NiPoint3    gStand{};            // where it stands now; ahead 0: the next place is taken at once

		// what a ray met: how far it got, 0 to 1, and whether a person or a mount stopped it
		struct Met
		{
			float share{ 1.0f };
			bool  body{ false };
		};

		// how far from a_from to a_to is free: the game's own ray, stopped by what stops a look, other people and mounts among it. It
		// carries the player's own group: a ray without one meets everything (Signatures 78553), water, triggers and the player's own bolts too
		[[nodiscard]] inline Met Free(RE::PlayerCharacter* a_player, const RE::NiPoint3& a_from, const RE::NiPoint3& a_to)
		{
			const auto* cell = a_player->GetParentCell();
			auto*       world = cell ? cell->GetbhkWorld() : nullptr;
			if (!world) {
				return {};
			}
			RE::bhkPickData pick;
			const float     scale = RE::bhkWorld::GetWorldScale();
			pick.rayInput.from = a_from * scale;
			pick.rayInput.to = a_to * scale;
			RE::CFilter own{};
			a_player->GetCollisionFilterInfo(own);
			pick.rayInput.filterInfo.SetSystemGroup(own.GetSystemGroup());
			pick.rayInput.filterInfo.SetCollisionLayer(RE::COL_LAYER::kLineOfSight);
			const RE::BSReadLockGuard lock(world->worldLock);
			world->PickObject(pick);
			if (!pick.rayOutput.HasHit()) {
				return {};
			}
			using enum RE::COL_LAYER;
			const auto layer = pick.rayOutput.rootCollidable->GetCollisionLayer();
			return { .share = std::clamp(pick.rayOutput.hitFraction, 0.0f, 1.0f), .body = layer == kBiped || layer == kDeadBip || layer == kBipedNoCC || layer == kCharController };
		}

		// the place this frame, on the root: short of a wall or a person the player stands at, since behind it the light would leave this side dark
		[[nodiscard]] inline RE::NiPoint3 Stand(RE::PlayerCharacter* a_player, RE::NiNode* a_root)
		{
			static const RE::BSFixedString neckName{ "NPC Neck [Neck]" };
			const float                    ahead = gAhead;
			float                          height = a_player->IsSneaking() ? static_cast<float>(gSneakHeight) : static_cast<float>(gHeight);
			// a walker's place lies in the horse's neck
			if (const auto* neck = a_player->IsOnMount() ? a_root->GetObjectByName(neckName) : nullptr) {
				height = (a_root->world.Invert() * neck->world.translate).z - kUnderNeck;
			}
			const float step = gStand.y > 0.0f ? std::clamp(RE::GetSecondsSinceLastFrame() / kSettle, 0.0f, 1.0f) : 1.0f;
			gStand.z += (height - gStand.z) * step;
			// at the height it has now: standing up behind a low wall it would pass through the wall on its way
			const auto  met = Free(a_player, a_root->world * RE::NiPoint3{ 0.0f, 0.0f, gStand.z }, a_root->world * RE::NiPoint3{ 0.0f, ahead + kOffWall, gStand.z });
			const float room = met.share * (ahead + kOffWall);
			const float reach = met.share < 1.0f ? std::max({ room - kOffWall, std::min(kNearestStand, room - kOffFace), std::min(kChest, 0.5f * room) }) : ahead;
			// toward a wall at once; toward a person, back out and up or down over kSettle
			gStand.y = reach < gStand.y && !met.body ? reach : gStand.y + (reach - gStand.y) * step;
			return gStand;
		}

		// a lit light in the scene and how much it lights the player
		struct Candidate
		{
			RE::NiPointLight* light{ nullptr };
			float             score{ 0.0f };
			std::uint32_t     kind{ 0 };       // its kinds among the ticked ones, once asked
			bool              asked{ false };  // the kind is asked only down the ranking, so a scene of lights asks few
		};

		inline std::vector<Candidate>  gCandidates;            // main thread only; kept so the pick allocates nothing once grown
		inline const RE::NiPointLight* gLastSpell{ nullptr };  // last frame's pick, compared only, never read
		inline constexpr float         kSpellReach = 2000.0f;  // a light farther from the player than this casts no shadow in view
		inline constexpr float         kNearest = 64.0f;       // nearer than this counts as this near
		inline constexpr float         kStickier = 1.5f;       // last frame's pick keeps the carrier until another lights the player clearly more
		inline constexpr float         kJoin = 256.0f;         // a light of the pick's kind this near it joins the pick: both hands' sprays

		// the spell light of the mod's kinds a_kinds that lights the player most at a_her: fade times its size squared over its distance
		// squared. The scene's non-shadow lights only (a shadow light already casts its own); what the player holds is never asked, ticked or not.
		// The ranking is asked its kinds from the top down to the first of a ticked kind, so a brighter light of an unticked kind never
		// hides the pick and lights below the pick are never asked
		[[nodiscard]] inline RE::NiPointLight* PickSpellLight(RE::ShadowSceneNode* a_scene, const Mod& a_mod, std::uint32_t a_kinds, const RE::NiPoint3& a_her, const RE::PlayerCharacter* a_player)
		{
			gCandidates.clear();
			for (const auto& bs : a_scene->GetRuntimeData().activeLights) {
				auto* light = bs ? netimmerse_cast<RE::NiPointLight*>(bs->light.get()) : nullptr;
				if (!light || light->GetAppCulled()) {
					continue;
				}
				const auto& rt = light->GetLightRuntimeData();
				const float away = light->world.translate.GetSquaredDistance(a_her);
				if (rt.fade <= 0.0f || rt.radius.x <= 0.0f || away > kSpellReach * kSpellReach) {
					continue;
				}
				if (std::ranges::any_of(gCarriers, [light](const Carrier& a_c) { return a_c.light.get() == light; })) {
					continue;
				}
				float score = rt.fade * rt.radius.x * rt.radius.x / std::max(away, kNearest * kNearest);
				if (light == gLastSpell) {
					score *= kStickier;
				}
				gCandidates.push_back({ .light = light, .score = score, .kind = 0, .asked = false });
			}
			std::ranges::sort(gCandidates, std::ranges::greater{}, &Candidate::score);
			for (auto& c : gCandidates) {
				c.kind = HeldIn(c.light, a_player) ? 0 : a_mod.spellKind(c.light) & a_kinds;
				c.asked = true;
				if (c.kind != 0 && Reaches(ReachOf(c.light))) {
					gLastSpell = c.light;
					return c.light;
				}
			}
			gLastSpell = nullptr;
			return nullptr;
		}

		// a glow on a person's body (a cloak, a burning body), not in a hand: that person's third-person body, which its shadow leaves
		// out: from inside it that body shadowed everything round it (a Flame Cloak). Null
		// for any other kind, a hand's glow and an enchanted weapon's, whose holder's body still casts
		[[nodiscard]] inline RE::NiAVObject* GlowBody(const RE::NiPointLight* a_light, std::uint32_t a_kind)
		{
			const RE::NiAVObject* from = a_light ? a_light->parent : nullptr;
			if ((a_kind & kGlows) == 0 || !from || HandWalk::Above(from, HandNode)) {
				return nullptr;
			}
			auto*       owner = from->GetUserData();
			const auto* actor = owner ? owner->As<RE::Actor>() : nullptr;
			return actor ? actor->Get3D(false) : nullptr;
		}

		// a place under a person's neck and within the width of the body: a light there is walled in by that body. One beside it or over the
		// shoulder (Candlelight) stands clear and casts the body's shadow
		[[nodiscard]] inline bool InBody(RE::NiAVObject* a_body, const RE::NiPoint3& a_at)
		{
			static const RE::BSFixedString neckName{ "NPC Neck [Neck]" };
			const auto*                    neck = a_body->GetObjectByName(neckName);
			RE::NiPoint3                   middle{};
			if (!neck || a_at.z >= neck->world.translate.z || !BodyMiddle(a_body, middle)) {
				return false;
			}
			const float x = a_at.x - middle.x, y = a_at.y - middle.y;
			return x * x + y * y < LightKit::kBodyClear * LightKit::kBodyClear;
		}

		// what a light's shadow leaves out (ShadowCut.h): a glowing body for the spell carrier, or the body a glow the shader mod casts itself
		// hangs in (gBodyGlow)
		[[nodiscard]] inline ShadowCut::Parts LeftOut(const RE::BSLight* a_light)
		{
			if (gAimArmed.load(std::memory_order_relaxed) && gAimAt[kSpell].load(std::memory_order_relaxed) == a_light) {
				const auto turn = LightKit::Turn();
				return { gAimed[kSpell].cut, {} };
			}
			auto* light = gBodyGlow ? netimmerse_cast<RE::NiPointLight*>(a_light->light.get()) : nullptr;
			auto* body = light && gBodyGlow(light) ? GlowBody(light, kGlows) : nullptr;
			return { RE::NiPointer<RE::NiAVObject>(body && InBody(body, light->world.translate) ? body : nullptr), {} };
		}

		// the root of the person a_light hangs on, for keeping the carrier out of that body; null when it hangs on no person or in
		// the first-person view (a_view), where no body stands at the light
		[[nodiscard]] inline RE::NiAVObject* PersonOf(RE::NiAVObject* a_light, const RE::NiAVObject* a_view)
		{
			const RE::NiAVObject* from = a_light ? a_light->parent : nullptr;
			if (HandWalk::Above(from, [a_view](const RE::NiAVObject& a_node) { return &a_node == a_view; })) {
				return nullptr;
			}
			auto*       owner = from ? from->GetUserData() : nullptr;
			const auto* person = owner ? owner->As<RE::Actor>() : nullptr;
			return person ? person->Get3D(false) : nullptr;
		}
	}

	// a load, a new game or a loading screen's end: every darkened light given back first (a load that fails resumes the old game),
	// then every carrier out of the scene (a loading screen takes lights out of the scene's lists; the next carry hangs new ones)
	inline void Drop()
	{
		TakeBack();
		Detail::TakeOffAll();
		Detail::gStood.clear();
		const auto turn = LightKit::Turn();
		Detail::gPlacedAt.clear();
	}

	// the shadow step's hook, once at load
	inline void Install()
	{
		REL::Relocation<std::uintptr_t> table{ RE::VTABLE_BSShadowParabolicLight[0] };
		Detail::ShadowStep::func = table.write_vfunc(0x10, Detail::ShadowStep::thunk);
		SKSE::log::info("the player's shadow: the shadow step hooked (the omni shadow light's UpdateCamera)");
		ShadowCut::Install(Detail::LeftOut);
		// after ShadowCut's own hook on the same walk; VR's walk was not read
		if (!REL::Module::IsVR()) {
			Detail::BothSides::func = table.write_vfunc(0x9, Detail::BothSides::thunk);
		}
	}

	// the player update, after every pass wrote this frame's values of the player's lights (the ground twins' copy included). a_held: the light of
	// the hands and of what they hold casts a shadow; a_spellKinds: the kinds of spell light that cast one (0: none)
	inline void Carry(const Mod& a_mod, bool a_held, std::uint32_t a_spellKinds)
	{
		using namespace Detail;
		gUpdates.fetch_add(1, std::memory_order_relaxed);
		auto*       player = RE::PlayerCharacter::GetSingleton();
		const auto* state = player ? player->AsActorState() : nullptr;
		auto*       scene = LightKit::Scene();
		if (scene) {
			const auto turn = LightKit::Turn();
			TakeMarksOff(scene);
			PutOutLoose(scene, player);
		}
		const bool drawn = state && state->GetWeaponState() != RE::WEAPON_STATE::kSheathed;
		// put away, a bound weapon shines on until it is gone: ours keeps standing in for it, or it would light the room without the player's shadow
		static float down = 0.0f;
		down = drawn ? 0.0f : down + RE::GetSecondsSinceLastFrame();
		const bool holds = a_held && (drawn || (gCarriers[kHeld].light && gCarriers[kHeld].idle == 0 && down < kLinger));
		const bool spells = a_spellKinds != 0 && a_mod.spellKind != nullptr;
		const bool armed = drawn || (spells && player && player->IsInCombat());
		const bool any = std::ranges::any_of(gCarriers, [](const Carrier& a_c) { return a_c.light || a_c.rest > 0; });
		// hands down, no fight and no carrier hung: nothing to do (a draw's first frames already light the hands)
		if (!any && !holds && !(spells && armed)) {
			gStood.clear();  // hands down: the next draw starts another effect with lights of its own
			return;
		}
		const LightKit::Cost::Pass pass{ 13, "the player's shadow" };
		for (auto& carrier : gCarriers) {
			carrier.rest = std::max(carrier.rest - 1, 0);
		}
		auto* body = player && player->Is3DLoaded() ? player->Get3D(false) : nullptr;
		auto* root = body ? body->AsNode() : nullptr;
		if (!scene || !root) {
			TakeOffAll();
			return;
		}
		if (!a_held) {
			TakeOff(gCarriers[kHeld], scene);
		}
		if (!spells) {
			TakeOff(gCarriers[kSpell], scene);
			if (!a_held) {
				return;
			}
		}
		auto*      camera = RE::PlayerCamera::GetSingleton();
		const bool first = REL::Module::IsVR() || (camera && camera->IsInFirstPerson());
		auto*      view = player->Get3D(first);
		// the carriers hang in the third-person body in both views: on ENB a light under the first-person nodes lights nothing in the
		// world (Dynamic Wards measured it; GroundLights.cpp ThirdPersonTwin)
		// kept between frames so the player update allocates nothing once they have grown
		static Hand                 held;
		const auto                  lit = [](const Hand& a_hand) { return a_hand.total > 0.0f && a_hand.strongest; };
		std::array<bool, kCarriers> used{};
		{
			const auto turn = LightKit::Turn();
			Clear(held);
			if (holds) {
				Held(scene, a_mod, player, body, view, held);
			}
		}
		bool ready = false;
		if (lit(held)) {
			// the strength of several lights is measured where they hang: the carrier stands ahead of them, and read there two hands count as one
			held.middle = held.middle * (1.0f / held.total);
			Gather(held, held.middle, body->world.translate.z);
			used[kHeld] = Carry(gCarriers[kHeld], root, held, Stand(player, root), a_mod, scene);
		} else {
			gStand = {};
			// a draw: ours hangs ready, black, before the light it stands in for arrives, or that one would shine until ours is in the scene
			ready = holds && (state->GetWeaponState() == RE::WEAPON_STATE::kWantToDraw || state->GetWeaponState() == RE::WEAPON_STATE::kDrawing);
			if (ready) {
				held.total = kReadyFade;
				const float reach = gInverseSquare.load(std::memory_order_relaxed) ? kReadyRadiusShaders : kReadyRadius;
				held.radius = { reach, reach, reach };
				used[kHeld] = Carry(gCarriers[kHeld], root, held, Stand(player, root), a_mod, scene);
				if (used[kHeld]) {
					gStoodFor.store(&a_mod, std::memory_order_relaxed);
				}
			}
		}
		if (used[kHeld]) {
			const auto turn = LightKit::Turn();
			Keep(kHeld, gCarriers[kHeld], nullptr, nullptr, body, nullptr);
			if (!ready && StandsIn(kHeld, a_mod)) {
				for (auto* light : held.lights) {
					Note(light);
				}
				Darken(held);
				gStoodFor.store(&a_mod, std::memory_order_relaxed);
			}
			gHolding.store(!gWritten.empty(), std::memory_order_release);
			gAimArmed.store(true, std::memory_order_relaxed);
		}
		// the spell carrier: the one spell light that lights the player most, carried as a hand of one light, out of its person's body
		if (spells && armed) {
			RE::NiPoint3 her = body->world.translate;
			static_cast<void>(BodyMiddle(body, her));
			auto*           pick = PickSpellLight(scene, a_mod, a_spellKinds, her, player);
			static Hand     spell;
			RE::NiAVObject* glowCut = nullptr;
			Clear(spell);
			if (pick) {
				Add(spell, pick);
				// the lights of the pick's kind beside it join it, one shadow from between them: with both hands
				// casting a spray, the spray light left out would light the player's shadow in
				const std::uint32_t kind = std::ranges::find(gCandidates, pick, &Candidate::light)->kind;
				glowCut = GlowBody(pick, kind);
				for (auto& other : gCandidates) {
					if (other.light == pick || other.light->world.translate.GetSquaredDistance(pick->world.translate) > kJoin * kJoin) {
						continue;
					}
					if (!other.asked) {
						other.kind = HeldIn(other.light, player) ? 0 : a_mod.spellKind(other.light) & a_spellKinds;
						other.asked = true;
					}
					if ((other.kind & kind) != 0) {
						Add(spell, other.light);
					}
				}
			}
			if (lit(spell)) {
				spell.middle = spell.middle * (1.0f / spell.total);
				auto*              person = PersonOf(pick, first ? view : nullptr);
				const RE::NiPoint3 point = person ? LightKit::OutOfBody(person, spell.middle) : spell.middle;
				Gather(spell, point, body->world.translate.z);
				used[kSpell] = Carry(gCarriers[kSpell], root, spell, root->world.Invert() * point, a_mod, scene);
#ifdef FADE_DEBUG_PAGE
				// the testing DLL only: what the carry read off its lights at the player update, to set beside what devbench reads later
				static std::uint32_t told = 0;
				if (used[kSpell] && told++ % 60 == 0) {
					for (auto* light : spell.lights) {
						const auto& rt = light->GetLightRuntimeData();
						SKSE::log::info("[SPELL-CARRIER] took {} | radius {:.1f},{:.1f},{:.1f} | fade {:.2f} | scale local {:.3f} world {:.3f} parent {:.3f} | {:.0f} from the player",
							light->name.empty() ? "(unnamed)" : light->name.c_str(), rt.radius.x, rt.radius.y, rt.radius.z, rt.fade, light->local.scale,
							light->world.scale, light->parent ? light->parent->world.scale : -1.0f, light->world.translate.GetDistance(her));
					}
					const auto& rt = gCarriers[kSpell].light->GetLightRuntimeData();
					SKSE::log::info("[SPELL-CARRIER] carrier | radius {:.1f},{:.1f},{:.1f} | fade {:.2f} | {} lights joined", rt.radius.x, rt.radius.y,
						rt.radius.z, rt.fade, spell.lights.size());
				}
#endif
				if (used[kSpell]) {
					const auto turn = LightKit::Turn();
					Keep(kSpell, gCarriers[kSpell], &spell, person, body, glowCut);
					if (StandsIn(kSpell, a_mod)) {
						Darken(spell);
					}
					gHolding.store(!gWritten.empty(), std::memory_order_release);
					gAimArmed.store(true, std::memory_order_relaxed);
				}
			}
		}
		// a carrier with nothing to carry this frame: dark and hidden, then out of the scene once it has been idle a while
		for (std::size_t k = 0; k < kCarriers; ++k) {
			auto& carrier = gCarriers[k];
			if (used[k] || !carrier.light) {
				continue;
			}
			if (++carrier.idle > kIdleFrames || carrier.bone.get() != root) {
				TakeOff(carrier, scene);
				continue;
			}
			carrier.light->GetLightRuntimeData().fade = 0.0f;
			if (!carrier.light->GetAppCulled()) {
				carrier.light->SetAppCulled(true);
			}
		}
	}
}
