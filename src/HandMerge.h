#pragma once

// HandMerge.h - her hand and staff lights cast their shadow through lights of our own (Illuminated HerShadow.cpp, RELight
// Hooks.cpp), on every lighting: Community Shaders in all its versions, Vanilla and ENB. A light becomes a shadow caster only when
// it is added to the scene as one (ShadowSceneNode::AddLight's shadowLight, the call the game's own GenDynamic makes for a light
// record with the omni shadow flag), so a flag set on a light already lit changes nothing. Each hand has a carrier light of
// ours, added as an omni shadow caster and hung on the hand bone of her third-person body, never under a magic node (the game's
// GenDynamic takes the first light under a caster's magic node - Signatures 34151, 17610, 17627). Each frame, after every writer,
// the carrier takes the light of her lit lights of that hand (her casting light, the mod's own hand lights, its ground twin and,
// while the hand holds a staff, the staff's lights): their fades added, their colors mixed by fade, the largest radius, the
// cutoff of the farthest reach, at the middle of the hand's glowing art. Those lights are dark and hidden for the frame, so she
// lights as before and casts one shadow per carrier. Two lit hands share one carrier between them, as strong as both light the
// ground: one shadow of her, never two beside each other.
// Hung on the bone, the carrier moves with the hand in the scene's own update.
// That update moves it with the one bone it hangs on, while its place was worked out from her lights' places of the frame before:
// at the engine's shadow step (BSShadowLight::UpdateCamera, slot 0x10 of the omni shadow light, Signatures 108625 / 1.5.97 101622),
// after this frame's world update, each carrier is shifted to where her lit lights hang now (Aim). Only its world place moves there,
// never its local place or values. At the same step its front axis is turned to her body (FaceHer): the game takes the two shadow
// halves' split from the node's world rotation, and the hand bone's own turn could lay her body on that seam. VR: compiled, never played.
// A third carrier, the spell carrier, takes the one spell light of the mod that lights her most this frame (a stream's lead light,
// an explosion, a rune or wall, a glow on someone, an enchanted weapon - each kind behind its own tick on the Shadows page) and the
// lights of its kind beside it (both hands' sprays): the same carry with those lights, hung on her third-person root and shifted
// at the shadow step to where they hang now. The
// engine tests three omni shadow lights a frame (Signatures row 79), so a light per spell light would take every slot: one shadow
// for the spells, never more. It looks only while her hands are out or she is in combat.
// Where the shader mod casts the mod's lights itself (Mod::castByShaders) each light keeps its own shadow, and only what stands side
// by side is carried: her two lit hands, both hands' sprays, and the lights of their impacts (a fourth carrier).
// A hand carrier's shadow leaves out the arm that holds it, from the elbow down, in any sleeve (ArmOut, at the light's shadow maps):
// a flame in her hand is as wide as that arm and throws no shadow of it, a point light that close throws it many times its size. A
// glow on a body leaves that body out (ShadowCut.h). Not on VR.
// Every value written to her lights here is taken back at the start of the next player update (TakeBack), before any other pass
// writes them: a writer that keeps its own last value (the fading module, the sliders, a steady light nobody rewrites) finds that
// value, never ours. A value someone else wrote since ours is theirs and stays. Main thread only.
//
// CREDIT: the carrier is made and registered the way ReLight by Truman does it (github.com/TrumanGIT/ReLight,
// GPL-3.0-or-later, used with his permission): a master NiPointLight cloned (LightKit::CloneLight), hung and updated once, then
// handed to the shadow scene node (LightKit::Hang).

#include "CreatureSpells.h"
#include "LightKit.h"
#include "ShadowCut.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <iterator>
#include <limits>
#include <string_view>
#include <utility>
#include <vector>

namespace HandMerge
{
	// [0] the left hand's carrier, [1] the right hand's (and both hands' one), [2] the spell carrier, [3] the one for the lights two spells
	// leave where they land, only where the shader mod casts (Mod::castByShaders)
	inline constexpr std::size_t kCarriers = 4;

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

	// main thread only; her lights darkened this frame (held until the next player update's TakeBack)
	inline std::vector<Written> gWritten;
	inline std::atomic<bool>    gHolding{ false };  // gWritten holds a light; set in a turn

	// one of her lights a carrier took this frame, with its fade before the carry darkened it
	struct Weighted
	{
		RE::NiPointer<RE::NiPointLight> light;
		float                           fade{ 0.0f };
	};

	// one carrier as this frame's carry left it, for the shadow step: written and read in a turn
	struct Aimed
	{
		std::array<std::vector<Weighted>, 2>         hands;
		RE::NiPointer<RE::NiPointLight>              carrier;
		RE::NiPointer<RE::NiNode>                    bone;
		RE::NiPointer<RE::NiAVObject>                body;       // null in first person, where nothing is pushed out of her body
		RE::NiPointer<RE::NiAVObject>                torso;      // her third-person body in both views: the carrier's front axis is turned to it
		RE::NiPoint3                                 carried{};  // its local place on the bone
		RE::NiPoint3                                 written{};  // its world place after the last shift; nowhere until shifted
		RE::NiPoint3                                 boundWritten{};
		std::array<RE::NiPointer<RE::NiAVObject>, 2> palms;  // the magic node of each hand it carries (Detail::PalmPoint)
		RE::NiPointer<RE::NiAVObject>                cut;    // the glowing body its shadow leaves out (the spell carrier, ShadowCut.h)
		bool                                         merged{ false };
	};

	// the Anchored shadow style: her hands' shadow is drawn from one place before her chest, so moving her arms never
	// reshapes her whole silhouette; the light still hangs at her hands. Off: the Dynamic style, drawn from where her hands hold the light
	inline std::atomic<bool> gAnchored{ false };

	// the lighting draws inverse square (each mod's InverseSquare, set before each Carry): only then are a light's first two runtime
	// words Light Limit Fix's flag and cutoff; on Vanilla and ENB they are its ambient color, whose red can carry the flag's bit
	inline std::atomic<bool> gInverseSquare{ false };

	// where the shader mod casts the mod's glows on people itself, each a shadow light: whether a light is such a glow. Asked at every omni
	// shadow light's walk, so its cheapest test comes first; set at data load, null for none
	inline bool (*gBodyGlow)(RE::NiPointLight*){ nullptr };

	// the Anchored style's place in her third-person root's frame: before her chest and out past her hands, so no part of her arms
	// stands close to it (at 40 out her forearms threw a magnified shadow onto the floor in front of her; at 60 none)
	inline constexpr RE::NiPoint3 kAnchor{ 0.0f, 60.0f, 95.0f };

	// one per carrier (kCarriers); gAimAt names each one's shadow light while armed

	inline std::array<Aimed, kCarriers>                           gAimed;
	inline std::array<std::atomic<const RE::BSLight*>, kCarriers> gAimAt{};
	inline std::atomic<bool>                                      gAimArmed{ false };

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
		std::atomic<float>         lastSeam{ -1.0f };  // degrees from the bone's front axis to her body before the turn; 90 = on the seam
		std::atomic<std::uint32_t> folds{ 0 };         // shadow maps drawn with the arm that holds the light folded at the elbow
		std::atomic<std::uint32_t> leftLit{ 0 };       // carries that left her lights lit, the game not drawing ours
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
		for (auto& hand : a_aim.hands) {
			hand.clear();
		}
		a_aim.carrier.reset();
		a_aim.bone.reset();
		a_aim.body.reset();
		a_aim.torso.reset();
		for (auto& palm : a_aim.palms) {
			palm.reset();
		}
		a_aim.cut.reset();
		a_aim.merged = false;
	}

	// the shadow step leaves every carrier alone until the next carry (in the caller's turn)
	inline void Disarm()
	{
		gAimArmed.store(false, std::memory_order_relaxed);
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
			}
		}
		gWritten.clear();
		gHolding.store(false, std::memory_order_release);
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

	// what one mod tells the carry: the carriers' name, and which lights besides her casting lights are that mod's own lights
	struct Mod
	{
		const char* name{ nullptr };
		bool (*ours)(RE::NiPointLight*){ nullptr };
		void (*mark)(RE::NiPointLight*){ nullptr };                // a carrier just made, marked as the mod marks a light of its own; may be null
		std::uint32_t (*spellKind)(RE::NiPointLight*){ nullptr };  // a light's kind bits above, 0 when it is no spell light of the mod
		bool (*castsOwn)(RE::NiPointLight*){ nullptr };            // the light casts its own shadow (a shadow light of the scene): carried only with another
		bool castByShaders{ false };                               // the shader mod casts the mod's lights itself: only lights side by side are joined
		bool onlyJoined{ false };                                  // a hand alone is left to the shader mod, its plain lights too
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

	// a_light hangs in a held or carried weapon or shield (WEAPON / SHIELD drawn, WeaponSword / ShieldBack and the like sheathed)
	[[nodiscard]] inline bool InWeapon(const RE::NiAVObject* a_light)
	{
		const auto starts = [](std::string_view a_name, std::string_view a_head) {
			return a_name.size() >= a_head.size() && std::ranges::equal(a_name.substr(0, a_head.size()), a_head, [](char a_a, char a_b) {
				return std::tolower(static_cast<unsigned char>(a_a)) == a_b;
			});
		};
		for (const auto* at = a_light ? a_light->parent : nullptr; at; at = at->parent) {
			const std::string_view name{ at->name.c_str() };
			if (starts(name, "weapon") || starts(name, "shield")) {
				return true;
			}
		}
		return false;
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
			int                             idle{ 0 };  // frames it carried nothing
			int                             rest{ 0 };  // frames before it may be made again (a light removed is not added the same frame)
		};

		// her lit lights of one hand this frame, summed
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

		// [0] the left hand bone's, [1] the right's, [2] and [3] the spell carriers on her third-person root; main thread only
		inline std::array<Carrier, kCarriers> gCarriers;
		// a carrier that carried nothing this long goes out of the scene (kept that long, dark and hidden, so a flicker to nothing or
		// a quick swap of spells does not take it off and add it again)
		inline constexpr int kIdleFrames = 90;
		inline constexpr int kRestFrames = 2;
		inline constexpr int kRefusedFrames = 60;  // the scene refused one (a full light list): not asked again every frame

		// THE GAME DRAWS FOUR SHADOW LIGHTS. It goes down the scene's shadow lights, asks each one's UpdateCamera and stops at the fourth that is
		// in view (Signatures 107137 +0x1A6, +0x1BF); a shadow light it did not take is drawn by nobody. So a carrier stands in for her lights
		// only while the game takes it: the carries since its UpdateCamera last answered yes, counted here, and past a few of them her own lights
		// stay lit. The shadow step answers for the game, the player update counts
		inline std::array<std::atomic<int>, kCarriers> gUntaken{};
		inline constexpr int                           kUntakenFrames = 3;

		// the count belongs to the light that hangs: one taken off, or that the scene refused, leaves none to the next in its place
		inline void ForgetTaken(const Carrier& a_carrier)
		{
			gUntaken[static_cast<std::size_t>(&a_carrier - gCarriers.data())].store(0, std::memory_order_relaxed);
		}

		// this carry's carrier is one the game draws. A shader mod that gives every light its own shadow keeps its own count
		[[nodiscard]] inline bool StandsIn(std::size_t a_index, const Mod& a_mod)
		{
			if (a_mod.castByShaders) {
				return true;
			}
			auto&     untaken = gUntaken[a_index];
			const int since = untaken.load(std::memory_order_relaxed);
			if (since < kUntakenFrames) {
				untaken.store(since + 1, std::memory_order_relaxed);
				return true;
			}
			if (gReading.leftLit.fetch_add(1, std::memory_order_relaxed) == 0) {
				SKSE::log::info("{}: the game draws no shadow light of ours here (four drawn already, or ours out of view), so her own lights stay lit without its shadow (said once)", a_mod.name);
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
		// An inverse-square light (a_isl, of a_size) falls off as its shader draws it (LightMath.h)
		[[nodiscard]] inline float GroundOf(float a_fade, float a_reach, float a_away, float a_height, bool a_isl, float a_size) noexcept
		{
			if (a_away >= a_reach || a_away <= 0.0f) {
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

		// one light of hers: lit this frame, reaching past its own place, and not already counted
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

		// the other hand's lights into a_into: one point between the hands
		inline void Join(Hand& a_into, const Hand& a_other)
		{
			a_into.lights.insert(a_into.lights.end(), a_other.lights.begin(), a_other.lights.end());
			a_into.total += a_other.total;
			a_into.farthest = std::max(a_into.farthest, a_other.farthest);
			a_into.mixed = { a_into.mixed.red + a_other.mixed.red, a_into.mixed.green + a_other.mixed.green, a_into.mixed.blue + a_other.mixed.blue };
			a_into.radius = { std::max(a_into.radius.x, a_other.radius.x), std::max(a_into.radius.y, a_other.radius.y), std::max(a_into.radius.z, a_other.radius.z) };
			if (!a_into.strongest || a_other.base.fade > a_into.base.fade) {
				a_into.strongest = a_other.strongest;
				a_into.base = a_other.base;
			}
		}

		// every light under a_object that is hers; the weapon and shield nodes are left to the staff look (a sword's glow is no hand light)
		inline void Walk(RE::NiAVObject* a_object, const Mod& a_mod, const std::array<const RE::NiLight*, 2>& a_casting, bool a_skipHeld, Hand& a_hand)
		{
			if (!a_object) {
				return;
			}
			if (auto* light = netimmerse_cast<RE::NiPointLight*>(a_object)) {
				const bool carrier = std::ranges::any_of(gCarriers, [light](const Carrier& a_c) { return a_c.light.get() == light; });
				if (!carrier && (light == a_casting[0] || light == a_casting[1] || (a_mod.ours && a_mod.ours(light)))) {
					Add(a_hand, light);
				}
				return;
			}
			auto* node = a_object->AsNode();
			if (!node) {
				return;
			}
			static const RE::BSFixedString weapon{ "WEAPON" }, shield{ "SHIELD" };
			if (a_skipHeld && (node->name == weapon || node->name == shield)) {
				return;
			}
			for (auto& child : node->GetChildren()) {
				Walk(child.get(), a_mod, a_casting, a_skipHeld, a_hand);
			}
		}

		// a_hand's light written onto a carrier at a_point (in the world), hung on a_bone; false when there is none (resting after a
		// removal, or refused by the scene). Its local place and values are written only here, and the shadow step moves its world place
		// only between this frame's carry and the next TakeBack, so no turn is taken here; the scene's own locks (adding, removing)
		// are never asked for inside one
		inline bool Carry(Carrier& a_carrier, RE::NiNode* a_bone, const Hand& a_hand, const RE::NiPoint3& a_point, const Mod& a_mod, RE::ShadowSceneNode* a_scene)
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
			rt = a_hand.base;
			rt.fade = a_hand.shown > 0.0f ? a_hand.shown : a_hand.total;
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
			light->local = RE::NiTransform{};
			light->local.translate = a_bone->world.Invert() * a_point;
			if (fresh) {
				// not portal strict: at her hand it lights her and the people beside her indoors, as the ground twins do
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
			} else {
				RE::NiUpdateData update{};
				light->Update(update);
			}
			if (light->GetAppCulled()) {
				light->SetAppCulled(false);
			}
			a_carrier.idle = 0;
			return true;
		}

		// each of a_hand's lights dark and hidden for the frame, its own values kept for TakeBack (in the caller's turn)
		inline void Darken(const Hand& a_hand)
		{
			for (auto* light : a_hand.lights) {
				auto& rt = light->GetLightRuntimeData();
				gWritten.push_back({ .light = RE::NiPointer<RE::NiPointLight>(light), .ownFade = rt.fade, .ownRadius = rt.radius.x, .ownCulled = light->GetAppCulled(), .owner = OwnerByParents(light), .lent = {} });
				rt.fade = 0.0f;
				light->SetAppCulled(true);
			}
		}

		// a hand carrier stands where a real light in her hand would be: the middle of the glowing art the magic node carries (its
		// shapes and particles, never the lights hung beside it), never at her hand lights' middle, which Light Placer hangs 40 out
		// along the node's axis. A hand with no art, or art spread far from the palm, takes a point kPalmLift out of the palm along
		// the node's -Y, the axis LightKit::kHandPoint names as out of the palm
		inline constexpr float kPalmLift = 8.0f;
		inline constexpr float kArtReach = 30.0f;

		inline void ArtBox(RE::NiAVObject* a_object, RE::NiPoint3& a_low, RE::NiPoint3& a_high, bool& a_any)
		{
			if (!a_object || a_object->GetAppCulled()) {
				return;
			}
			if (a_object->AsGeometry()) {
				const auto& bound = a_object->worldBound;
				if (bound.radius > 0.0f) {
					const RE::NiPoint3 r{ bound.radius, bound.radius, bound.radius };
					const RE::NiPoint3 low = bound.center - r;
					const RE::NiPoint3 high = bound.center + r;
					a_low = a_any ? RE::NiPoint3{ std::min(a_low.x, low.x), std::min(a_low.y, low.y), std::min(a_low.z, low.z) } : low;
					a_high = a_any ? RE::NiPoint3{ std::max(a_high.x, high.x), std::max(a_high.y, high.y), std::max(a_high.z, high.z) } : high;
					a_any = true;
				}
				return;
			}
			if (auto* node = a_object->AsNode()) {
				for (const auto& child : node->GetChildren()) {
					ArtBox(child.get(), a_low, a_high, a_any);
				}
			}
		}

		[[nodiscard]] inline RE::NiPoint3 PalmPoint(RE::NiAVObject* a_magic)
		{
			RE::NiPoint3 low{}, high{};
			bool         any = false;
			ArtBox(a_magic, low, high, any);
			if (any) {
				const RE::NiPoint3 middle = (low + high) * 0.5f;
				if (middle.GetDistance(a_magic->world.translate) <= kArtReach) {
					return middle;
				}
			}
			return a_magic->world * RE::NiPoint3{ 0.0f, -kPalmLift, 0.0f };
		}

		// what the shadow step needs to move a carrier again: its lights with their fades, read before Darken (in the caller's turn).
		// a_left / a_right: the hands it carries, null for a hand it does not; a_palms: each hand's magic node in the view she is seen in;
		// a_cut: the glowing body its shadow leaves out (the spell carrier, Detail::GlowBody)
		inline void Keep(std::size_t a_index, const Carrier& a_carrier, const Hand* a_left, const Hand* a_right, RE::NiAVObject* a_body, RE::NiAVObject* a_torso,
			const std::array<RE::NiAVObject*, 2>& a_palms, RE::NiAVObject* a_cut)
		{
			auto&                            aim = gAimed[a_index];
			const std::array<const Hand*, 2> sides{ a_left, a_right };
			for (std::size_t h = 0; h < 2; ++h) {
				aim.hands[h].clear();
				aim.palms[h].reset(sides[h] ? a_palms[h] : nullptr);
				if (!sides[h]) {
					continue;
				}
				for (auto* light : sides[h]->lights) {
					aim.hands[h].push_back({ .light = RE::NiPointer<RE::NiPointLight>(light), .fade = light->GetLightRuntimeData().fade });
				}
			}
			aim.carrier = a_carrier.light;
			aim.bone = a_carrier.bone;
			aim.body.reset(a_body);
			aim.torso.reset(a_torso);
			aim.cut.reset(a_cut);
			aim.carried = a_carrier.light->local.translate;
			aim.written = Nowhere();
			aim.boundWritten = Nowhere();
			aim.merged = a_left && a_right;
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

		// her body's middle, halfway between the two bones LightKit::OutOfBody keeps the carrier off; false without them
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

		// the one light of both her hands stands straight out in front of her, at least this far from her body's line: clear of her clothes
		inline constexpr float kFrontClear = 34.0f;

		// a_point, the middle of her two hands, brought out in front of her. It stands close to her body's line, where the nearest way out
		// turns from one side of her to the other as her arms sway, and her shadow with it. The line runs on below her hips and above her neck
		[[nodiscard]] inline RE::NiPoint3 OutInFront(RE::NiAVObject* a_body, const RE::NiPoint3& a_point)
		{
			static const RE::BSFixedString pelvisName{ "NPC Pelvis [Pelv]" };
			static const RE::BSFixedString neckName{ "NPC Neck [Neck]" };
			const auto*                    pelvis = a_body ? a_body->GetObjectByName(pelvisName) : nullptr;
			const auto*                    neck = a_body ? a_body->GetObjectByName(neckName) : nullptr;
			if (!pelvis || !neck) {
				return a_point;
			}
			const auto&  r = a_body->world.rotate;
			RE::NiPoint3 front{ r.entry[0][1], r.entry[1][1], 0.0f };
			const auto&  low = pelvis->world.translate;
			const auto&  high = neck->world.translate;
			if (high.z <= low.z || front.Unitize() < 0.001f) {
				return a_point;
			}
			const RE::NiPoint3 line = low + (high - low) * std::clamp((a_point.z - low.z) / (high.z - low.z), 0.0f, 1.0f);
			const RE::NiPoint3 off{ a_point.x - line.x, a_point.y - line.y, 0.0f };
			const RE::NiPoint3 side = off - front * off.Dot(front);
			const float        ahead = std::sqrt(std::max(kFrontClear * kFrontClear - side.SqrLength(), 0.0f));
			return off.SqrLength() >= kFrontClear * kFrontClear ? a_point : a_point - off + side + front * ahead;
		}

		// the carrier's world rotation with its front axis (the X column) from a_point to her body's middle: the game splits the omni
		// shadow into two halves on the plane square to that axis (Signatures rows 231, 232), so she sits in the middle of one half
		inline void FaceFrom(RE::NiPointLight* a_carrier, const RE::NiPoint3& a_point, const RE::NiPoint3& a_toward)
		{
			RE::NiPoint3 front = a_toward - a_point;
			if (front.Unitize() < 1.0f) {
				return;
			}
			RE::NiPoint3 side = RE::NiPoint3{ 0.0f, 0.0f, 1.0f }.Cross(front);
			if (side.Unitize() < 0.001f) {
				// straight above or below her: any side square to the front axis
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

		// the Anchored style's place in the world
		[[nodiscard]] inline RE::NiPoint3 AnchorPoint(const RE::NiAVObject* a_torso)
		{
			return a_torso->world * kAnchor;
		}

		// the shadow step of a_light, after this frame's world update: its carrier shifted from where its bone took it to where her lit
		// lights hang now, as the carry would place it. A shift, so a caller that gave the light its own origin first keeps it; once per
		// place and per bound, since the step may run more than once a frame and a caller may put the place back after it. Returns
		// where her lit lights hang now, nowhere when it found no carrier of this light to move
		[[nodiscard]] inline RE::NiPoint3 Aim(const RE::BSLight* a_light)
		{
			const auto turn = LightKit::Turn();
			for (std::size_t k = 0; k < kCarriers; ++k) {
				auto& aim = gAimed[k];
				if (gAimAt[k].load(std::memory_order_relaxed) != a_light || !aim.carrier || !aim.bone) {
					continue;
				}
				const LightKit::Cost::Scope cost{ 12, "her shadow at the shadow step" };
				std::array<RE::NiPoint3, 2> middles{};
				const std::array<bool, 2>   found{ MiddleNow(aim.hands[0], middles[0]), MiddleNow(aim.hands[1], middles[1]) };
				if (aim.merged ? !(found[0] && found[1]) : !(found[0] || found[1])) {
					return Nowhere();
				}
				for (std::size_t h = 0; h < 2; ++h) {
					if (found[h] && aim.palms[h]) {
						middles[h] = PalmPoint(aim.palms[h].get());
					}
				}
				RE::NiPoint3 point = aim.merged ? (middles[0] + middles[1]) * 0.5f : (found[0] ? middles[0] : middles[1]);
				if (aim.body) {
					point = aim.merged ? OutInFront(aim.body.get(), point) : LightKit::OutOfBody(aim.body.get(), point);
				}
				const RE::NiPoint3 shift = point - aim.bone->world * aim.carried;
				auto*              carrier = aim.carrier.get();
				if (carrier->world.translate != aim.written) {
					carrier->world.translate += shift;
					aim.written = carrier->world.translate;
					Record(gReading.shifts, gReading.shiftSum, gReading.lastShift, gReading.worstShift, shift.Length());
				}
				if (carrier->worldBound.center != aim.boundWritten) {
					carrier->worldBound.center += shift;
					aim.boundWritten = carrier->worldBound.center;
				}
				if (aim.torso) {
					FaceHer(carrier, aim.torso.get(), point);
				}
#ifdef FADE_DEBUG_PAGE
				// the testing DLL only: the spell carrier and the lights it took as the shadow step finds them, after every writer
				static std::uint32_t told = 0;
				if (k == 2 && told++ % 60 == 0) {
					const auto& rt = carrier->GetLightRuntimeData();
					SKSE::log::info("[SPELL-CARRIER] at the shadow step: carrier radius {:.1f}", rt.radius.x);
					for (const auto& weighted : aim.hands[0]) {
						if (weighted.light) {
							SKSE::log::info("[SPELL-CARRIER] at the shadow step: took {} radius {:.1f} scale world {:.3f}", weighted.light->name.empty() ? "(unnamed)" : weighted.light->name.c_str(),
								weighted.light->GetLightRuntimeData().radius.x, weighted.light->world.scale);
						}
					}
				}
#endif
				return point;
			}
			return Nowhere();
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

		// the Anchored style, after the game's own call, which copied the light node's world place into each shadow camera's local
		// place and updated it (Signatures row 237): a hand carrier's cameras moved to her anchor and updated again, their turn kept
		inline void Anchor(RE::BSShadowParabolicLight* a_light)
		{
			const auto* light = static_cast<const RE::BSLight*>(a_light);
			for (std::size_t k = 0; k < 2; ++k) {
				const auto& aim = gAimed[k];
				if (gAimAt[k].load(std::memory_order_relaxed) != light || !aim.torso) {
					continue;
				}
				const RE::NiPoint3 anchor = AnchorPoint(aim.torso.get());
				RE::NiUpdateData   data{};
				const auto         place = [&anchor, &data](RE::NiCamera* a_camera) {
					if (a_camera) {
						a_camera->local.translate = anchor;
						a_camera->Update(data);
					}
				};
				if (REL::Module::IsVR()) {
					for (auto& descriptor : a_light->GetVRRuntimeData().shadowmapDescriptors) {
						for (auto& camera : descriptor.camera) {
							place(camera.get());
						}
					}
				} else {
					for (auto& descriptor : a_light->GetRuntimeData().shadowmapDescriptors) {
						place(descriptor.camera.get());
					}
				}
				return;
			}
		}

		// a light the game makes from a record in her hand is added with a depth bias of 0 (read in game; AddLight stores it as it is, Signatures
		// 106326 +0x15B), and all that lies past such a light's stated radius then reads as in shadow: a spell in one hand lit a round patch of
		// the floor and nothing past it. It gets the bias every light of ours is added with, before its maps are drawn
		inline void GiveDepthBias(RE::BSShadowLight* a_light)
		{
			auto& bias = REL::Module::IsVR() ? a_light->GetVRRuntimeData().shadowBiasScale : a_light->GetRuntimeData().shadowBiasScale;
			if (bias == 0.0f) {
				bias = 1.0f;
			}
		}

		// BSShadowLight::UpdateCamera on the omni shadow light: where a shadow light takes its node's place for its cameras. Idle: one
		// float and one relaxed word, then the game's own call
		struct ShadowStep
		{
			static bool thunk(RE::BSShadowParabolicLight* a_this, const RE::NiCamera* a_camera)
			{
				GiveDepthBias(a_this);
				if (!gAimArmed.load(std::memory_order_relaxed)) {
					return func(a_this, a_camera);
				}
				const auto* light = static_cast<const RE::BSLight*>(a_this);
				if (std::ranges::none_of(gAimAt, [light](const auto& a_at) { return a_at.load(std::memory_order_relaxed) == light; })) {
					return func(a_this, a_camera);
				}
				RE::NiPoint3 point = Nowhere();
				LightKit::Guarded("her shadow step", [light, &point]() { point = Aim(light); });
				const bool result = func(a_this, a_camera);
				if (result) {
					for (std::size_t k = 0; k < kCarriers; ++k) {
						if (gAimAt[k].load(std::memory_order_relaxed) == light) {
							gUntaken[k].store(0, std::memory_order_relaxed);
						}
					}
				}
				if (!std::isnan(point.x)) {
					LightKit::Guarded("her shadow step's camera", [a_this, &point]() { NoteGap(a_this, point); });
					if (gAnchored.load(std::memory_order_relaxed)) {
						LightKit::Guarded("her anchored shadow", [a_this]() { Anchor(a_this); });
					}
				}
				return result;
			}

			static inline REL::Relocation<decltype(thunk)> func;
		};

		// HER ARM OUT OF ITS OWN FLAME'S SHADOW. A flame in her hand is about as wide as the arm that holds it and stands a hand's breadth
		// from it, so the arm's shadow is washed out before it reaches the ground (the penumbra of a light of width L behind something at
		// distance b is L (r - b) / b wide at r: for a flame 20 wide and a forearm 13 away, 118 at the floor). A point light has no
		// width and throws that arm and its sleeve many times their size. A sleeve is part of a robe, so no part can be left out: for this
		// light's own shadow maps the bones from the elbow down are drawn at the elbow, whatever she wears, and her body, her head, her
		// legs and her other arm cast as before.
		// How: the game makes a skin's matrices at its first draw of a frame from the world places of its bones (boneWorldTransforms) and
		// binds them once for a run of draws of that skin (Signatures 77461, 108322 / 1.5.97 101335). Around BSShadowLight::Render
		// (slot 0x0A, which draws at once, main thread) the arm's entries point at one place without size, the frame stamp is turned and
		// the last bound skin forgotten, so the maps are drawn folded; then everything is as it was, the matrices included
		struct Folded
		{
			RE::NiPointer<RE::NiSkinInstance>                             skin;
			std::uint32_t                                                 frame{ 0 };
			std::vector<std::byte>                                        now;
			std::vector<std::byte>                                        before;
			std::vector<std::pair<std::uint32_t, const RE::NiTransform*>> bones;
		};

		// main thread only, kept between frames so a fold allocates nothing once they have grown
		inline std::vector<Folded> gFolded;
		inline std::size_t         gFoldedNow{ 0 };
		// a bone from the elbow down, with its arm (0 the left, 1 the right)
		inline std::vector<std::pair<const RE::NiAVObject*, std::size_t>> gArm;
		inline std::array<RE::NiTransform, 2>                             gElbow;
		inline constexpr std::uint32_t                                    kNoFrame = 0xFFFFFFFF;  // a frame stamp no frame carries: made again at the next draw
		inline constexpr std::ptrdiff_t                                   kBoundSkin = 0x2A00;    // the thread's last bound skin (Signatures 108322 +0x4D)

		// the game builds whose skin code was read
		[[nodiscard]] inline bool SkinCodeRead()
		{
			const auto version = REL::Module::get().version();
			return !REL::Module::IsVR() &&
			       (version == REL::Version{ 1, 5, 97, 0 } || version == REL::Version{ 1, 6, 1170, 0 } || version == REL::Version{ 1, 7, 104, 0 });
		}

		inline void ForgetBoundSkin()
		{
			if (auto* thread = reinterpret_cast<std::byte*>(RE::GetStaticTLSData())) {
				*reinterpret_cast<const void**>(thread + kBoundSkin) = nullptr;
			}
		}

		inline void ArmBones(const RE::NiAVObject* a_object, std::size_t a_arm)
		{
			if (!a_object) {
				return;
			}
			gArm.emplace_back(a_object, a_arm);
			if (const auto* node = const_cast<RE::NiAVObject*>(a_object)->AsNode()) {
				for (const auto& child : node->GetChildren()) {
					ArmBones(child.get(), a_arm);
				}
			}
		}

		inline void Unfold()
		{
			for (std::size_t i = 0; i < gFoldedNow; ++i) {
				auto& one = gFolded[i];
				auto* skin = one.skin.get();
				for (const auto& [bone, world] : one.bones) {
					skin->boneWorldTransforms[bone] = world;
				}
				// the matrices the main picture drew or will draw with, and the ones of the frame before: made anew when the game had none yet
				const bool kept = !one.now.empty() && skin->boneMatrices && skin->prevBoneMatrices && skin->allocatedSize == one.now.size();
				if (kept) {
					std::memcpy(skin->boneMatrices, one.now.data(), one.now.size());
					std::memcpy(skin->prevBoneMatrices, one.before.data(), one.before.size());
				}
				skin->frameID = kept ? one.frame : kNoFrame;
				one.skin.reset();
				one.bones.clear();
			}
			if (gFoldedNow != 0) {
				ForgetBoundSkin();
			}
			gFoldedNow = 0;
		}

		// the bones of the arms that hold the light (a_arms: the left, the right), from the elbow down, drawn at their elbow from here to Unfold
		inline void Fold(RE::NiAVObject* a_body, const std::array<bool, 2>& a_arms)
		{
			static const std::array<RE::BSFixedString, 2> forearms{ "NPC L Forearm [LLar]", "NPC R Forearm [RLar]" };
			gArm.clear();
			for (std::size_t arm = 0; arm < 2; ++arm) {
				if (const auto* elbow = a_body && a_arms[arm] ? a_body->GetObjectByName(forearms[arm]) : nullptr) {
					ArmBones(elbow, arm);
					gElbow[arm] = elbow->world;
					gElbow[arm].scale = 0.0f;
				}
			}
			if (gArm.empty()) {
				return;
			}
			std::ranges::sort(gArm);
			RE::BSVisit::TraverseScenegraphGeometries(a_body, [](RE::BSGeometry* a_geometry) {
				auto& skin = a_geometry->GetGeometryRuntimeData().skinInstance;
				if (!skin || !skin->skinData || !skin->bones || !skin->boneWorldTransforms) {
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				// two shapes may share one skin: folded once, so its own places are never taken for folded ones
				for (std::size_t i = 0; i < gFoldedNow; ++i) {
					if (gFolded[i].skin == skin) {
						return RE::BSVisit::BSVisitControl::kContinue;
					}
				}
				const auto count = skin->skinData->GetBoneCount();
				Folded*    one = nullptr;
				for (std::uint32_t i = 0; i < count; ++i) {
					const auto* bone = static_cast<const RE::NiAVObject*>(skin->bones[i]);
					const auto  at = std::ranges::lower_bound(gArm, bone, {}, &std::pair<const RE::NiAVObject*, std::size_t>::first);
					if (!bone || at == gArm.end() || at->first != bone) {
						continue;
					}
					if (!one) {
						if (gFoldedNow == gFolded.size()) {
							gFolded.emplace_back();
						}
						one = &gFolded[gFoldedNow];
						const auto  size = skin->boneMatrices && skin->prevBoneMatrices ? skin->allocatedSize : 0;
						const auto* now = static_cast<const std::byte*>(skin->boneMatrices);
						const auto* before = static_cast<const std::byte*>(skin->prevBoneMatrices);
						one->now.assign(now, now + size);
						one->before.assign(before, before + size);
						// counted from here: a copy that ran out of memory leaves this skin as it was
						one->skin = skin;
						one->frame = skin->frameID;
						++gFoldedNow;
						skin->frameID = kNoFrame;
					}
					one->bones.emplace_back(i, skin->boneWorldTransforms[i]);
					skin->boneWorldTransforms[i] = &gElbow[at->second];
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			if (gFoldedNow != 0) {
				ForgetBoundSkin();
				gReading.folds.fetch_add(1, std::memory_order_relaxed);
			}
		}

		// BSShadowLight::Render on the omni shadow light. Idle: one relaxed word, then the game's own call. The Anchored style draws from
		// before her chest, clear of both arms, so it folds none
		struct ArmOut
		{
			static void thunk(RE::BSShadowLight* a_this, std::uint32_t& a_index)
			{
				if (!gAimArmed.load(std::memory_order_relaxed) || gAnchored.load(std::memory_order_relaxed)) {
					return func(a_this, a_index);
				}
				const auto* light = static_cast<const RE::BSLight*>(a_this);
				for (std::size_t k = 0; k < 2; ++k) {
					if (gAimAt[k].load(std::memory_order_relaxed) != light) {
						continue;
					}
					LightKit::Guarded("her arm out of its flame's shadow", [k]() {
						RE::NiPointer<RE::NiAVObject> body;
						bool                          both = false;
						{
							const auto turn = LightKit::Turn();
							body = gAimed[k].torso;
							both = gAimed[k].merged;
						}
						Fold(body.get(), { both || k == 0, both || k == 1 });
					});
					func(a_this, a_index);
					LightKit::Guarded("her arm back", []() { Unfold(); });
					return;
				}
				func(a_this, a_index);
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

		[[nodiscard]] inline bool HoldsStaff(RE::PlayerCharacter* a_player, bool a_left)
		{
			auto*       form = a_player->GetEquippedObject(a_left);
			const auto* weapon = form ? form->As<RE::TESObjectWEAP>() : nullptr;
			return weapon && weapon->IsStaff();
		}

		// a lit light in the scene and how much it lights her
		struct Candidate
		{
			RE::NiPointLight* light{ nullptr };
			float             score{ 0.0f };
			std::uint32_t     kind{ 0 };       // its kinds among the ticked ones, once asked
			bool              asked{ false };  // the kind is asked only down the ranking, so a scene of lights asks few
		};

		inline std::vector<Candidate>  gCandidates;            // main thread only; kept so the pick allocates nothing once grown
		inline const RE::NiPointLight* gLastSpell{ nullptr };  // last frame's pick, compared only, never read
		inline constexpr float         kSpellReach = 2000.0f;  // a light farther from her than this lights nothing she sees shadowed
		inline constexpr float         kNearest = 64.0f;       // nearer than this counts as this near
		inline constexpr float         kStickier = 1.5f;       // last frame's pick keeps the carrier until another lights her clearly more
		inline constexpr float         kJoin = 256.0f;         // a light of the pick's kind this near it joins the pick: both hands' sprays

		// the spell light of the mod's kinds a_kinds that lights her most at a_her: fade times its size squared over its distance
		// squared. The scene's non-shadow lights only (a shadow light already casts its own); her hand lights stay the hand carriers'.
		// The ranking is asked its kinds from the top down to the first of a ticked kind, so a brighter light of an unticked kind never
		// hides the pick and lights below the pick are never asked
		[[nodiscard]] inline RE::NiPointLight* PickSpellLight(RE::ShadowSceneNode* a_scene, const Mod& a_mod, std::uint32_t a_kinds, const RE::NiPoint3& a_her, const std::array<Hand, 2>& a_hands)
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
				const auto mine = [light](const auto& a_list) { return std::ranges::find(a_list, light) != a_list.end(); };
				if (mine(a_hands[0].lights) || mine(a_hands[1].lights) ||
					std::ranges::any_of(gCarriers, [light](const Carrier& a_c) { return a_c.light.get() == light; })) {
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
				c.kind = a_mod.castsOwn && a_mod.castsOwn(c.light) ? 0 : a_mod.spellKind(c.light) & a_kinds;
				c.asked = true;
				if (c.kind != 0 && Reaches(ReachOf(c.light))) {
					gLastSpell = c.light;
					return c.light;
				}
			}
			gLastSpell = nullptr;
			return nullptr;
		}

		inline constexpr float kSideBySide = 128.0f;  // two lights of one kind no farther apart than this throw one shadow

		// the lights the shader mod casts of the kinds a_kinds (the mod's own shadow lights in the scene) that stand side by side, round the
		// one of them that lights her most: into a_group when there are two or more, else it stays empty
		inline void SideBySide(RE::ShadowSceneNode* a_scene, const Mod& a_mod, std::uint32_t a_kinds, const RE::NiPoint3& a_her, const std::array<Hand, 2>& a_hands, Hand& a_group)
		{
			gCandidates.clear();
			if (a_kinds == 0) {
				return;
			}
			for (const auto& bs : a_scene->GetRuntimeData().activeShadowLights) {
				auto* light = bs ? netimmerse_cast<RE::NiPointLight*>(bs->light.get()) : nullptr;
				if (!light || light->GetAppCulled()) {
					continue;
				}
				const auto& rt = light->GetLightRuntimeData();
				const float away = light->world.translate.GetSquaredDistance(a_her);
				if (rt.fade <= 0.0f || rt.radius.x <= 0.0f || away > kSpellReach * kSpellReach) {
					continue;
				}
				const auto mine = [light](const auto& a_list) { return std::ranges::find(a_list, light) != a_list.end(); };
				if (mine(a_hands[0].lights) || mine(a_hands[1].lights) ||
					std::ranges::any_of(gCarriers, [light](const Carrier& a_c) { return a_c.light.get() == light; }) || (a_mod.spellKind(light) & a_kinds) == 0) {
					continue;
				}
				gCandidates.push_back({ .light = light, .score = rt.fade * rt.radius.x * rt.radius.x / std::max(away, kNearest * kNearest), .kind = a_kinds, .asked = true });
			}
			if (gCandidates.size() < 2) {
				return;
			}
			// the strongest that has another beside it: one standing alone keeps the shadow it casts itself
			const auto beside = [](const Candidate& a_a, const Candidate& a_b) {
				return a_a.light->world.translate.GetSquaredDistance(a_b.light->world.translate) <= kSideBySide * kSideBySide;
			};
			const Candidate* pick = nullptr;
			for (const auto& c : gCandidates) {
				if ((!pick || c.score > pick->score) && std::ranges::any_of(gCandidates, [&](const Candidate& a_o) { return a_o.light != c.light && beside(c, a_o); })) {
					pick = &c;
				}
			}
			if (!pick) {
				return;
			}
			for (const auto& c : gCandidates) {
				if (beside(c, *pick)) {
					Add(a_group, c.light);
				}
			}
			if (a_group.lights.size() < 2) {
				Clear(a_group);
			}
		}

		// a glow on a person's body (a cloak, a burning body), not in a hand: that person's third-person body, which its shadow leaves
		// out as a hand light leaves her hands out - from inside her, her own body shadowed all round her (a Flame Cloak). Null
		// for any other kind, a hand's glow and an enchanted weapon's, whose holder's body still casts
		[[nodiscard]] inline RE::NiAVObject* GlowBody(const RE::NiPointLight* a_light, std::uint32_t a_kind)
		{
			if ((a_kind & kGlows) == 0 || !a_light) {
				return nullptr;
			}
			static const RE::BSFixedString leftHand{ "NPC L Hand [LHnd]" }, rightHand{ "NPC R Hand [RHnd]" };
			for (const auto* at = a_light->parent; at; at = at->parent) {
				if (at->name == leftHand || at->name == rightHand) {
					return nullptr;
				}
				if (auto* owner = at->GetUserData()) {
					auto* actor = owner->As<RE::Actor>();
					return actor ? actor->Get3D(false) : nullptr;
				}
			}
			return nullptr;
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

		// the body a light's shadow leaves out (a glow on a person: ShadowCut.h): the spell carrier's, or the one a glow the shader mod casts
		// itself hangs in (gBodyGlow). None for her hands' carriers
		[[nodiscard]] inline ShadowCut::Parts LeftOut(const RE::BSLight* a_light)
		{
			if (gAimArmed.load(std::memory_order_relaxed) && gAimAt[2].load(std::memory_order_relaxed) == a_light) {
				const auto turn = LightKit::Turn();
				return { gAimed[2].cut, {} };
			}
			auto* light = gBodyGlow ? netimmerse_cast<RE::NiPointLight*>(a_light->light.get()) : nullptr;
			auto* body = light && gBodyGlow(light) ? GlowBody(light, kGlows) : nullptr;
			return { RE::NiPointer<RE::NiAVObject>(body && InBody(body, light->world.translate) ? body : nullptr), {} };
		}

		// the root of the person a_light hangs on, for keeping the carrier out of that body; null when it hangs on no person or in
		// her first-person view (a_view), where no body stands at the light
		[[nodiscard]] inline RE::NiAVObject* PersonOf(RE::NiAVObject* a_light, const RE::NiAVObject* a_view)
		{
			for (auto* at = a_light ? a_light->parent : nullptr; at; at = at->parent) {
				if (auto* owner = at->GetUserData()) {
					return owner->As<RE::Actor>() && at != a_view ? at : nullptr;
				}
			}
			return nullptr;
		}
	}

	// a load, a new game or a loading screen's end: every darkened light given back first (a load that fails resumes the old game),
	// then every carrier out of the scene (a loading screen takes lights out of the scene's lists; the next carry hangs new ones)
	inline void Drop()
	{
		TakeBack();
		Detail::TakeOffAll();
	}

	// the shadow step's hook, once at load
	inline void Install()
	{
		REL::Relocation<std::uintptr_t> table{ RE::VTABLE_BSShadowParabolicLight[0] };
		Detail::ShadowStep::func = table.write_vfunc(0x10, Detail::ShadowStep::thunk);
		SKSE::log::info("her shadow: the shadow step hooked (the omni shadow light's UpdateCamera)");
		ShadowCut::Install(Detail::LeftOut);
		if (!Detail::SkinCodeRead()) {
			SKSE::log::info("her shadow: her arm stays in its own flame's shadow (this game's skin code was not read)");
			return;
		}
		Detail::ArmOut::func = table.write_vfunc(0xA, Detail::ArmOut::thunk);
		SKSE::log::info("her shadow: the arm that holds a light left out of its shadow (the omni shadow light's Render)");
	}

	// the player update, after every pass wrote this frame's values of her lights (the ground twins' copy included). a_on: her
	// hand lights cast shadows; a_spellKinds: the kinds of spell light that cast one (0: none)
	inline void Carry(const Mod& a_mod, bool a_on, std::uint32_t a_spellKinds)
	{
		using namespace Detail;
		auto*       player = RE::PlayerCharacter::GetSingleton();
		const auto* state = player ? player->AsActorState() : nullptr;
		const bool  drawn = state && state->GetWeaponState() != RE::WEAPON_STATE::kSheathed;
		const bool  spells = a_spellKinds != 0 && a_mod.spellKind != nullptr;
		const bool  armed = drawn || (spells && player && player->IsInCombat());
		const bool  any = std::ranges::any_of(gCarriers, [](const Carrier& a_c) { return a_c.light || a_c.rest > 0; });
		// her hands down, no fight and no carrier hung: nothing to do (a draw's first frames already light her hands)
		if (!any && !(a_on && drawn) && !(spells && armed)) {
			return;
		}
		const LightKit::Cost::Pass pass{ 13, "her shadow" };
		for (auto& carrier : gCarriers) {
			carrier.rest = std::max(carrier.rest - 1, 0);
		}
		auto*       scene = LightKit::Scene();
		auto*       body = player && player->Is3DLoaded() ? player->Get3D(false) : nullptr;
		const auto* strings = RE::FixedStrings::GetSingleton();
		if (!scene || !body || !strings) {
			TakeOffAll();
			return;
		}
		if (!a_on) {
			TakeOff(gCarriers[0], scene);
			TakeOff(gCarriers[1], scene);
		}
		if (!spells) {
			TakeOff(gCarriers[2], scene);
			TakeOff(gCarriers[3], scene);
			if (!a_on) {
				return;
			}
		}
		auto*      camera = RE::PlayerCamera::GetSingleton();
		const bool first = REL::Module::IsVR() || (camera && camera->IsInFirstPerson());
		auto*      view = player->Get3D(first);
		// the carriers hang in her third-person body in both views: on ENB a light under the first-person nodes lights nothing in the
		// world (Dynamic Wards measured it; GroundLights.cpp ThirdPersonTwin)
		std::array<RE::NiNode*, 2>        bones{};
		std::array<RE::NiAVObject*, 2>    viewMagic{};
		std::array<const RE::NiLight*, 2> casting{};
		const auto&                       casters = player->GetActorRuntimeData().magicCasters;
		for (std::size_t h = 0; h < 2; ++h) {
			const auto& name = h == 0 ? strings->npcLMagicNode : strings->npcRMagicNode;
			auto*       magic = body->GetObjectByName(name);
			bones[h] = magic ? magic->parent : nullptr;
			viewMagic[h] = view ? view->GetObjectByName(name) : nullptr;
			const auto* bs = casters[h] ? casters[h]->light.get() : nullptr;
			casting[h] = bs ? bs->light.get() : nullptr;
		}
		// kept between frames so the player update allocates nothing once they have grown
		static std::array<Hand, 2>     hands;
		static Hand                    both;
		static const RE::BSFixedString weaponName{ "WEAPON" }, shieldName{ "SHIELD" };
		const auto                     lit = [](const Hand& a_hand) { return a_hand.total > 0.0f && a_hand.strongest; };
		const auto                     place = [&](const RE::NiPoint3& a_point) { return first ? a_point : LightKit::OutOfBody(body, a_point); };
		std::array<bool, kCarriers>    used{};
		// a hand whose only lit lights are its staff's: its carrier stands at the staff's glow, not at her palm
		std::array<bool, 2> staffOnly{};
		{
			const auto turn = LightKit::Turn();
			for (std::size_t h = 0; h < 2; ++h) {
				auto& hand = hands[h];
				Clear(hand);
				if (!drawn || !viewMagic[h] || !viewMagic[h]->parent) {
					continue;
				}
				// the hand bone of the view she is seen in: her casting light, the mod's hand lights and its ground twin beside the magic node
				Walk(viewMagic[h]->parent, a_mod, casting, true, hand);
				// in first person the ground twins hang in her third-person body (GroundLights.cpp ThirdPersonTwin), and off Community
				// Shaders they are what lights her hand there: that body's hand is carried too
				if (first && bones[h] && bones[h] != viewMagic[h]->parent) {
					Walk(bones[h], a_mod, casting, true, hand);
				}
				const std::size_t own = hand.lights.size();
				const bool        staff = HoldsStaff(player, h == 0);
				if (view && staff) {
					Walk(view->GetObjectByName(h == 0 ? shieldName : weaponName), a_mod, casting, false, hand);
				}
				if (first && staff) {
					Walk(body->GetObjectByName(h == 0 ? shieldName : weaponName), a_mod, casting, false, hand);
				}
				if (hand.total > 0.0f) {
					hand.middle = hand.middle * (1.0f / hand.total);
				}
				staffOnly[h] = own == 0 && !hand.lights.empty();
			}
		}
		const auto handPoint = [&](std::size_t a_h) { return staffOnly[a_h] ? hands[a_h].middle : PalmPoint(viewMagic[a_h]); };
		// the shadow step re-aims a palm's carrier at the palm, a staff-only one at its lights where they hang then
		const std::array<RE::NiAVObject*, 2> palms{ staffOnly[0] ? nullptr : viewMagic[0], staffOnly[1] ? nullptr : viewMagic[1] };
		// her hand lights are walked for the spell pick too, which leaves them to the hand carriers. Both hands lit: one carrier at the point
		// between them, as strong as the two light the ground, so she throws one shadow
		const bool together = a_on && lit(hands[0]) && lit(hands[1]);
		if (together) {
			Clear(both);
			Join(both, hands[1]);
			Join(both, hands[0]);
			const RE::NiPoint3 middle = (handPoint(0) + handPoint(1)) * 0.5f;
			const RE::NiPoint3 between = first ? middle : OutInFront(body, middle);
			Gather(both, between, body->world.translate.z);
			used[1] = bones[1] && Carry(gCarriers[1], bones[1], both, between, a_mod, scene);
		} else if (!a_mod.onlyJoined) {
			// a light that casts its own shadow keeps it while its hand is the only one lit
			if (a_mod.castsOwn) {
				static std::vector<RE::NiPointLight*> plain;  // kept between frames, as the hands are
				for (auto& hand : hands) {
					plain.clear();
					std::ranges::copy_if(hand.lights, std::back_inserter(plain), [&a_mod](auto* a_light) { return !a_mod.castsOwn(a_light); });
					if (plain.size() != hand.lights.size()) {
						Clear(hand);
						for (auto* light : plain) {
							Add(hand, light);
						}
						if (hand.total > 0.0f) {
							hand.middle = hand.middle * (1.0f / hand.total);
						}
					}
				}
			}
			for (std::size_t h = 0; h < 2; ++h) {
				used[h] = a_on && lit(hands[h]) && bones[h] && Carry(gCarriers[h], bones[h], hands[h], place(handPoint(h)), a_mod, scene);
			}
		}
		if (used[0] || used[1]) {
			const auto turn = LightKit::Turn();
			auto*      pushedFrom = first ? nullptr : body;
			if (together) {
				Keep(1, gCarriers[1], &hands[0], &hands[1], pushedFrom, body, palms, nullptr);
				if (StandsIn(1, a_mod)) {
					Darken(both);
				}
			} else {
				for (std::size_t h = 0; h < 2; ++h) {
					if (used[h]) {
						Keep(h, gCarriers[h], h == 0 ? &hands[0] : nullptr, h == 1 ? &hands[1] : nullptr, pushedFrom, body, palms, nullptr);
						if (StandsIn(h, a_mod)) {
							Darken(hands[h]);
						}
					}
				}
			}
			gHolding.store(!gWritten.empty(), std::memory_order_release);
			gAimArmed.store(true, std::memory_order_relaxed);
		}
		auto*        root = body->AsNode();
		RE::NiPoint3 her = body->world.translate;
		if (spells && armed && root) {
			static_cast<void>(BodyMiddle(body, her));
		}
		// the shader mod casts every spell light itself: what stands side by side is one light for the shadow, both hands' sprays and, where
		// they land, their bursts and fires
		if (a_mod.castByShaders && spells && armed && root) {
			static std::array<Hand, 2>                                     groups;
			constexpr std::array<std::pair<std::size_t, std::uint32_t>, 2> kinds{ { { 2, kStreams }, { 3, kExplosions | kGround } } };
			for (std::size_t g = 0; g < groups.size(); ++g) {
				const auto [slot, kind] = kinds[g];
				auto& group = groups[g];
				Clear(group);
				SideBySide(scene, a_mod, kind & a_spellKinds, her, hands, group);
				if (!lit(group)) {
					continue;
				}
				group.middle = group.middle * (1.0f / group.total);
				Gather(group, group.middle, body->world.translate.z);
				used[slot] = Carry(gCarriers[slot], root, group, group.middle, a_mod, scene);
				if (used[slot]) {
					const auto turn = LightKit::Turn();
					Keep(slot, gCarriers[slot], &group, nullptr, nullptr, body, {}, nullptr);
					Darken(group);
					gHolding.store(!gWritten.empty(), std::memory_order_release);
					gAimArmed.store(true, std::memory_order_relaxed);
				}
			}
		}
		// the spell carrier: the one spell light that lights her most, carried as a hand of one light, out of its person's body
		if (!a_mod.onlyJoined && !used[2] && spells && armed && root) {
			auto*           pick = PickSpellLight(scene, a_mod, a_spellKinds, her, hands);
			static Hand     spell;
			RE::NiAVObject* glowCut = nullptr;
			Clear(spell);
			if (pick) {
				Add(spell, pick);
				// the lights of the pick's kind beside it join it, one shadow from between them as her two hands give: with both hands
				// casting a spray, the spray light left out would light her shadow in
				const std::uint32_t kind = std::ranges::find(gCandidates, pick, &Candidate::light)->kind;
				glowCut = GlowBody(pick, kind);
				for (auto& other : gCandidates) {
					if (other.light == pick || other.light->world.translate.GetSquaredDistance(pick->world.translate) > kJoin * kJoin) {
						continue;
					}
					if (!other.asked) {
						other.kind = a_mod.castsOwn && a_mod.castsOwn(other.light) ? 0 : a_mod.spellKind(other.light) & a_spellKinds;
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
				used[2] = Carry(gCarriers[2], root, spell, point, a_mod, scene);
#ifdef FADE_DEBUG_PAGE
				// the testing DLL only: what the carry read off its lights at the player update, to set beside what devbench reads later
				static std::uint32_t told = 0;
				if (used[2] && told++ % 60 == 0) {
					for (auto* light : spell.lights) {
						const auto& rt = light->GetLightRuntimeData();
						SKSE::log::info("[SPELL-CARRIER] took {} | radius {:.1f},{:.1f},{:.1f} | fade {:.2f} | scale local {:.3f} world {:.3f} parent {:.3f} | {:.0f} from her",
							light->name.empty() ? "(unnamed)" : light->name.c_str(), rt.radius.x, rt.radius.y, rt.radius.z, rt.fade, light->local.scale,
							light->world.scale, light->parent ? light->parent->world.scale : -1.0f, light->world.translate.GetDistance(her));
					}
					const auto& rt = gCarriers[2].light->GetLightRuntimeData();
					SKSE::log::info("[SPELL-CARRIER] carrier | radius {:.1f},{:.1f},{:.1f} | fade {:.2f} | {} lights joined", rt.radius.x, rt.radius.y,
						rt.radius.z, rt.fade, spell.lights.size());
				}
#endif
				if (used[2]) {
					const auto turn = LightKit::Turn();
					Keep(2, gCarriers[2], &spell, nullptr, person, body, {}, glowCut);
					if (StandsIn(2, a_mod)) {
						Darken(spell);
					}
					gHolding.store(!gWritten.empty(), std::memory_order_release);
					gAimArmed.store(true, std::memory_order_relaxed);
				}
			}
		}
		// a carrier with nothing to carry this frame: dark and hidden, then out of the scene once it has been idle a while
		const std::array<RE::NiNode*, kCarriers> hangs{ bones[0], bones[1], root, root };
		for (std::size_t k = 0; k < kCarriers; ++k) {
			auto& carrier = gCarriers[k];
			if (used[k] || !carrier.light) {
				continue;
			}
			if (++carrier.idle > kIdleFrames || carrier.bone.get() != hangs[k]) {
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
