// StreamRows - see StreamRows.h
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see the LICENSE file and the notice at the top of main.cpp.
//
// Moved unchanged out of Illuminated's StreamLights.cpp (its row half): every loader-thread 3D is queued for the main thread, every light
// is made, moved and taken off there, and nothing runs while no row, cloud or queued projectile is left (Awake).

#include "StreamRows.h"

#include "BeamRow.h"
#include "LightKit.h"
#include "RowPark.h"
#include "StaffFired.h"

#include <chrono>
#include <format>
#include <utility>

namespace StreamRows
{
	namespace
	{
		using LightKit::kK;
		constexpr float kLightSize = LightKit::kLightSize;

		Host                                   gHost{};
		std::unordered_map<RE::FormID, Recipe> gRows;                // projectile base -> its row (main thread after Claim)
		constexpr std::size_t                  kMostRowLights = 64;  // every row light in the scene together
		constexpr int                          kMakeRetries = 30;    // back-to-back frames a failed make is retried before waiting for a release
		constexpr std::size_t                  kMostPerRow = 20;
		// a row's shadow is one of its lights; at most this many row shadows from this plugin's rows (each carrier counts its own), so
		// flying spells never crowd the world's own shadow lights out of the lighting's few shadow slots
		constexpr std::size_t   kMostRowShadows = 2;
		constexpr std::size_t   kNoShadow = static_cast<std::size_t>(-1);
		constexpr float         kSeatSettle = 0.5f;   // seconds a seated row stays dark before it gives its shadow seat back
		constexpr std::uint32_t kSeatTries = 3;       // shadow lights asked for in all when the scene refuses, then left to the next seat event
		constexpr float         kRowPlain = 0.5f;     // every row off Community Shaders
		constexpr float         kRowHeight = 100.0f;  // a beam's usual height over the ground it lights
		constexpr int           kShaders = 0, kEnb = 1, kVanilla = 2;

		bool  InverseSquare() { return gHost.inverseSquare && gHost.inverseSquare(); }
		int   LightingNow() { return gHost.lighting ? gHost.lighting() : kVanilla; }
		float BrightnessNow() { return gHost.brightness ? gHost.brightness() : 1.0f; }
		float ReachNow() { return gHost.reach ? gHost.reach() : 1.0f; }
		bool  RowOn(const Recipe& a_rec) { return gHost.rowOn && gHost.rowOn(a_rec); }
		bool  CloudOn(RE::FormID a_base) { return gHost.cloudOn && gHost.cloudOn(a_base); }
		float OwnStrength(const Recipe& a_rec) { return gHost.strength && a_rec.strengthKey != 0 ? gHost.strength(a_rec.strengthKey) : 1.0f; }

		// the same row lifts the ground less on Vanilla and more on ENB than on Community Shaders: Vanilla brighter, ENB softer, so
		// all three match
		[[nodiscard]] float RowStrengthFor(int a_lighting)
		{
			switch (a_lighting) {
			case kVanilla:
				return BeamRow::gTune.vanilla.load(std::memory_order_relaxed);
			case kEnb:
				return BeamRow::gTune.enb.load(std::memory_order_relaxed);
			default:
				return 1.0f;
			}
		}
		// Community Shaders draws a row light at 4x its fade, so twice the reach laid; drawn plain a row reaches only that
		[[nodiscard]] float RowReachFor(int a_lighting) { return a_lighting == kShaders ? 1.0f : 2.0f; }

		std::string Label(const RE::TESForm* a_form)
		{
			if (!a_form) {
				return "(none)";
			}
			const char* id = a_form->GetFormEditorID();
			return std::format("{:08X} {}", a_form->GetFormID(), id && *id ? id : "");
		}

		bool OnMainThread()
		{
			const auto* main = RE::Main::GetSingleton();
			return main && REX::W32::GetCurrentThreadId() == main->threadID;
		}

		RE::NiColor ColorOf(const RE::TESObjectLIGH* a_light)
		{
			if (!a_light) {
				return { 1.0f, 1.0f, 1.0f };
			}
			return { a_light->data.color.red / 255.0f, a_light->data.color.green / 255.0f, a_light->data.color.blue / 255.0f };
		}

		std::size_t gRowLights = 0;   // row lights in the scene now (under gLiveLock)
		std::size_t gRowShadows = 0;  // rows whose shadow light is in the scene now (under gLiveLock)
		bool        RowShadowOn() { return gHost.rowShadow && gHost.rowShadow(); }

		// the staff that fired a projectile, read once its spell or weapon is set (StaffFired.h) and never again: a staff equipped later
		// never recolors its row, and a row parked by its switch keeps it until it hangs again (KeepFired)
		struct Fired
		{
			RE::FormID staff{ 0 };
			bool       read{ false };
		};

		// One lit projectile, keyed by its 3D ROOT, not its reference ID: a projectile's reference is temporary and the game hands its ID
		// to a new one. The root is held here, so its address is never another 3D's while it is listed.
		struct Live
		{
			RE::NiPointer<RE::NiAVObject>           root;
			RE::FormID                              base{ 0 };
			std::vector<RE::NiPointer<RE::BSLight>> lights;
			RE::NiPointer<RE::TESObjectREFR>        beam;                 // its projectile, read every frame for its length
			std::size_t                             want{ 0 };            // the lights its range asked for: fewer while the cap was full
			Fired                                   fired;                // the staff that fired it (KeepFired)
			std::size_t                             shadow{ kNoShadow };  // which of its lights casts the row's shadow (MoveRows lays it mid-row)
			bool                                    resting{ false };     // MoveRows: the row rests dark (no length, or no one casting it)
			// the rest state the seats go by: lit at the row's first lit pass, dark only once `resting` has held kSeatSettle seconds of the
			// game's frames, so a row that blinks dark never trades its shadow light back and forth
			bool          seatRest{ true };
			float         steady{ 0.0f };
			std::uint32_t seatTries{ 0 };  // shadow lights the scene refused this row since its seat state last moved
		};
		bool gShort = false;  // main thread: a live row has fewer lights than it asked for (TopUpRows)
		// the row-shadow seats should be looked at again (SeatRows on the next awake frame): a seat freed, a row came out of its rest or
		// went into it, the host's switch moved
		std::atomic<bool> gSeatsMoved{ false };
		std::atomic<bool> gSeatRetry{ false };  // a shadow light the scene refused: asked again on the next frame (kSeatTries)
		// a row let its lights go since the last awake frame: a short row is topped up, and a cap-parked projectile tried again, only then
		std::atomic<bool> gRoomFreed{ false };
		// the switches moved (Refresh): the rows a switch held back are tried once on the next frame, whether or not room was freed
		std::atomic<bool> gSwitchesMoved{ false };
		// a row with room under the cap got fewer lights than it had room for (no scene yet, the game refused one, no length yet): tried
		// again next frame, as no other row's release may ever come to free room for it
		std::atomic<bool> gMakeFailed{ false };
		// main thread: failed makes retried back to back; past kMakeRetries the rows wait for a release or a switch change (a light the game
		// keeps refusing is never retried every frame for the projectile's whole flight); a frame that hung fresh projectiles starts a new
		// run, so a new row whose first make failed always gets its retries
		int                                             gMakeRetryRun{ 0 };
		bool                                            gHungFresh{ false };
		std::unordered_map<const RE::NiAVObject*, Live> gLive;
		std::mutex                                      gLiveLock;
		// a projectile dropped under gLiveLock is let go only after it: its last reference running the game's release (our hooked
		// Release3DRelatedData) inside the lock would take it again on the same thread
		std::vector<RE::NiPointer<RE::TESObjectREFR>> gLetGo;
		// the projectiles a loader thread built, waiting for the main thread (under gLiveLock): by form id only, never the object, so no
		// note of ours keeps a projectile alive - one released, or the old world's after a save loads, is looked up as nothing (or as
		// the live projectile that took its id, judged like any other)
		std::vector<RE::FormID> gToHang;
		std::uint32_t           gSweepClock = 0;  // frames since the last sweep (main thread)
		// a projectile that flies while its row cannot hang (RowPark.h): held back by the cap, tried each frame; by its switch, tried
		// again only when the switches move (Refresh), so a row switched off keeps no pass awake (main thread)
		// a parked projectile, with the staff that fired it
		struct Waiting
		{
			RE::NiPointer<RE::TESObjectREFR> ref;
			Fired                            fired;

			explicit operator bool() const noexcept { return static_cast<bool>(ref); }
		};
		RowPark::Parked<Waiting> gParked;

		[[nodiscard]] bool Ended(const Waiting& a_parked)
		{
			const auto* root = a_parked.ref ? a_parked.ref->Get3D() : nullptr;
			return !root || !root->parent;
		}

		void ParkRow(RE::TESObjectREFR* a_ref, RowPark::Why a_why, Fired a_fired = {})
		{
			gParked.Park(Waiting{ RE::NiPointer<RE::TESObjectREFR>(a_ref), a_fired }, a_why, Ended);
		}

		// a cone's cloud: its art leaves world-space particles along the path, so its one light hangs in the node the cone hangs in -
		// which stays when the cone's 3D goes - and is moved there every frame (main thread)
		struct Cloud
		{
			RE::NiPointer<RE::NiAVObject>    root;  // the cone's 3D, while it flies
			RE::NiPointer<RE::TESObjectREFR> ref;
			RE::NiPointer<RE::NiNode>        holder;  // the node the cone hung in, which holds the light
			RE::NiPointer<RE::BSLight>       light;
			RE::FormID                       base{ 0 };
			RE::FormID                       spell{ 0 };  // its chosen color, read after the cone is gone too
			RE::FormID                       staff{ 0 };  // the staff that fired it: its chosen color when the spell has none
			RE::NiPoint3                     launch;
			RE::NiPoint3                     spot;
			float                            sinceEnd{ -1.0f };  // seconds since the cone ended; below 0 while it flies
			bool                             read{ false };      // spell and staff read: once the cone carries its spell or weapon
		};
		std::vector<Cloud>    gClouds;
		constexpr std::size_t kMostClouds = 8;
		// a cone whose cloud light could not hang yet (its 3D not in the world when it loads): tried every frame for a while
		struct CloudWait
		{
			RE::NiPointer<RE::TESObjectREFR> ref;
			RE::FormID                       base{ 0 };
			RE::NiPoint3                     launch;  // where it was as its wait began: its path starts there, not where its light hangs at last
			Fired                            fired;   // the staff that fired it (KeepFired)
			std::uint32_t                    frames{ 0 };
		};
		std::vector<CloudWait>  gCloudWait;
		constexpr std::uint32_t kCloudTries = 600;  // about ten seconds of frames: a cone's cast and its cloud's life

		std::atomic<bool> gAwake{ true };
		// from a save's pre-load to its post-load: a projectile loaded on the main thread is noted by its id like a loader thread's and
		// hung after the load, when the world it belongs to is the live one
		std::atomic<bool> gSaveLoading{ false };
		// a 3D of ours was released: the parked projectiles are pruned on the next awake frame, not on every one
		std::atomic<bool> gReleased{ false };

		// ------------------------------------------------------------------ forgetting one live projectile
		// gLiveLock is held by every caller; the main thread's (the scene node is touched)
		void Forget(const RE::NiAVObject* a_root, RE::ShadowSceneNode* a_scene)
		{
			const auto it = gLive.find(a_root);
			if (it == gLive.end()) {
				return;
			}
			for (auto& bs : it->second.lights) {
				LightKit::TakeOff(a_scene, bs);
			}
			gRowLights -= (std::min)(gRowLights, it->second.lights.size());
			if (it->second.shadow != kNoShadow) {
				gRowShadows -= (std::min)(gRowShadows, std::size_t{ 1 });
				gSeatsMoved.store(true, std::memory_order_relaxed);  // a seat freed: another row may take it
			}
			if (!it->second.lights.empty()) {
				gRoomFreed.store(true, std::memory_order_relaxed);
			}
			// a row switched off while its projectile lives leaves no light node behind on it - a row hung again later starts clean
			for (auto& bs : it->second.lights) {
				if (auto* light = bs ? bs->light.get() : nullptr; light && light->parent) {
					light->parent->DetachChild(light);
				}
			}
			if (it->second.beam) {
				gLetGo.push_back(std::move(it->second.beam));
			}
			gLive.erase(it);  // the last reference to the projectile's 3D may go here, on the main thread
		}

		// every live 3D a test picks, let go: all collected first, as Forget erases from gLive. gLiveLock is held by the caller.
		template <class Pick>
		std::size_t ForgetIf(RE::ShadowSceneNode* a_scene, Pick a_pick)
		{
			std::vector<const RE::NiAVObject*> picked;
			for (const auto& [root, live] : gLive) {
				if (a_pick(live)) {
					picked.push_back(root);
				}
			}
			for (const auto* root : picked) {
				Forget(root, a_scene);
			}
			return picked.size();
		}

		// the sweep: a projectile 3D the game has taken out of the world (no parent) is not live. gLiveLock is held by the caller.
		std::size_t SweepGone(RE::ShadowSceneNode* a_scene)
		{
			return ForgetIf(a_scene, [](const Live& a_live) { return !a_live.root || !a_live.root->parent; });
		}

		// Community Shaders draws an inverse-square point light at four times its fade and writes back the reach that gives (2026-10-20
		// 18:15: every row light read twice the reach laid, 389 for 197) - so the cutoff is set for that
		constexpr float kDrawnTimes = 4.0f;

		float IslRoom(float a_radius) { return a_radius * a_radius + kK * kLightSize * kLightSize * 0.5f; }

		// the strongest fade a row light of this reach can take on Community Shaders before its cutoff passes its top
		float IslTop(float a_radius) { return LightKit::Isl::kHighestCutoff * IslRoom(a_radius) / (kDrawnTimes * kK); }

		// a light's strength, reach and color written whole - when it is made and again every frame a row moves
		void Dress(RE::NiPointLight* a_light, const RE::NiColor& a_color, float a_fade, float a_radius, bool a_isl)
		{
			const auto turn = LightKit::Turn();  // the light's fields have one writer at a time (LightKit.h); taken after gLiveLock
			auto&      data = a_light->GetLightRuntimeData();
			data.diffuse = a_color;
			data.fade = a_fade;
			data.radius = { a_radius, a_radius, kLightSize };
			a_light->SetLightAttenuation(a_radius);
			if (a_isl) {
				data.fade = (std::min)(a_fade, IslTop(a_radius));  // past its top the reach would grow instead
				LightKit::Isl::SetOwn(a_light);
				LightKit::Isl::SetCutoff(a_light, kDrawnTimes * kK * data.fade / IslRoom(a_radius));
			} else if (gHost.lightLimitFix && gHost.lightLimitFix()) {
				LightKit::Isl::SetOwnLinear(a_light);
			} else {
				data.ambient = LightKit::Tenth(a_color);
			}
		}

		// where a row starts and which way it runs: a bolt along its model's +Y from its root; a flame spray or cone along the
		// projectile's own aim from where it stands (a spray's model points another way: its forward is -X, sideways in third person)
		struct Axis
		{
			RE::NiPoint3 start;
			RE::NiPoint3 dir{ 0.0f, 1.0f, 0.0f };
		};

		Axis AxisOf(const RE::TESObjectREFR* a_ref, const RE::NiAVObject* a_root, bool a_beam)
		{
			if (a_beam) {
				return { a_root->world.translate, a_root->world.rotate * RE::NiPoint3{ 0.0f, 1.0f, 0.0f } };
			}
			const float pitch = a_ref->GetAngleX(), yaw = a_ref->GetAngleZ();
			return { a_ref->GetPosition(), { std::sin(yaw) * std::cos(pitch), std::cos(yaw) * std::cos(pitch), -std::sin(pitch) } };
		}

		// how far along the row's axis the drawn art reaches (its geometry's bounds, our row lights not counted); 0 when nothing is
		// drawn. Main thread.
		float DrawnLength(RE::NiAVObject* a_root, const Axis& a_axis)
		{
			float reach = 0.0f;
			RE::BSVisit::TraverseScenegraphGeometries(a_root, [&](RE::BSGeometry* a_geometry) {
				const auto& bound = a_geometry->worldBound;
				if (bound.radius > 0.0f) {
					reach = (std::max)(reach, (bound.center - a_axis.start).Dot(a_axis.dir) + bound.radius);
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			return std::isfinite(reach) ? reach : 0.0f;
		}

		// where a row runs right now and how long it is: a bolt that hit something runs straight from its root to that impact, one in
		// the open along its model as far as its art is drawn; a flame spray or cone along its aim, never past its newest impact. Never
		// past the range. Main thread.
		struct Path
		{
			Axis  axis;
			float length{ 0.0f };
		};

		Path PathOf(RE::TESObjectREFR* a_ref, RE::NiAVObject* a_root, bool a_beam)
		{
			Path  path{ AxisOf(a_ref, a_root, a_beam) };
			auto* proj = a_ref ? a_ref->As<RE::Projectile>() : nullptr;
			if (!proj) {
				return path;
			}
			auto&       rt = proj->GetProjectileRuntimeData();
			const auto* base = proj->GetProjectileBase();
			// a cone flies: what is left of its range runs from where it is now
			path.length = base && base->IsCone() ? (std::max)(rt.range - rt.distanceMoved, 0.0f) : rt.range;
			// only a bolt stops where its art is drawn: a spray's geometry reads far shorter than its flames (Flames 230 of 768)
			if (a_beam) {
				if (const float drawn = DrawnLength(a_root, path.axis); drawn > 1.0f && drawn < path.length) {
					path.length = drawn;
				}
			}
			for (const auto* impact : rt.impacts) {  // the newest impact comes first
				if (impact) {
					const auto  hit = impact->desiredTargetLoc - path.axis.start;
					const float d = a_beam ? hit.Length() : hit.Dot(path.axis.dir);  // a spray along its aim: a passed impact is behind it
					if (d > 1.0f && d < rt.range && (a_beam || d < path.length)) {
						path.length = d;
						if (a_beam) {
							path.axis.dir = hit / d;
						}
					}
					break;
				}
			}
			if (!std::isfinite(path.length)) {
				path.length = 0.0f;
			}
			return path;
		}

		// a concentration stream whose caster no longer casts it (a weapon equipped mid-cast leaves the spray behind): its row rests
		// dark. A fire-and-forget bolt outlives its cast and is never cut. Main thread.
		[[nodiscard]] bool CasterStopped(RE::TESObjectREFR* a_ref)
		{
			auto* proj = a_ref ? a_ref->As<RE::Projectile>() : nullptr;
			if (!proj) {
				return false;
			}
			auto& rt = proj->GetProjectileRuntimeData();
			if (!rt.spell || rt.spell->GetCastingType() != RE::MagicSystem::CastingType::kConcentration) {
				return false;
			}
			// only a hand's cast is judged: a scripted cast goes through the instant caster, which never holds the spell
			if (rt.castingSource != RE::MagicSystem::CastingSource::kLeftHand && rt.castingSource != RE::MagicSystem::CastingSource::kRightHand) {
				return false;
			}
			const auto shooter = rt.shooter.get();
			auto*      actor = shooter ? shooter->As<RE::Actor>() : nullptr;
			if (!actor) {
				return false;
			}
			auto* caster = actor->GetMagicCaster(rt.castingSource);
			return !caster || caster->state.get() == RE::MagicCaster::State::kNone || caster->currentSpell != rt.spell;
		}

		std::optional<RE::NiColor> SpellColor(RE::FormID a_spell)
		{
			return a_spell && gHost.spellColor ? gHost.spellColor(a_spell) : std::nullopt;
		}

		// the color chosen for what fired it: its spell's, else the staff's (a staff fires its enchantment)
		std::optional<RE::NiColor> FiredColor(RE::FormID a_spell, RE::FormID a_staff)
		{
			const auto own = SpellColor(a_spell);
			return own ? own : SpellColor(a_staff);
		}

		[[nodiscard]] RE::FormID StaffOf(const RE::Projectile* a_proj)
		{
			const auto* staff = StaffFired::Of(a_proj);
			return staff ? staff->GetFormID() : 0;
		}

		// the staff read once its projectile carries its spell or weapon, never again (main thread)
		[[nodiscard]] Fired KeepFired(const RE::Projectile* a_proj, Fired a_fired)
		{
			if (!a_fired.read && a_proj && (a_proj->GetProjectileRuntimeData().spell || a_proj->GetProjectileRuntimeData().weaponSource)) {
				a_fired = { StaffOf(a_proj), true };
			}
			return a_fired;
		}

		// every row spread over its length, strength and reach laid again for that length (BeamRow::Lay), once a frame (a_frame: the frame's
		// own pass, the only one that adds the game's seconds to a row's dark time; a row hung or topped up is laid out at once too). Main thread,
		// gLiveLock held by the caller.
		void MoveRows(bool a_frame = false)
		{
			const bool  isl = InverseSquare();
			const float rowBright = BrightnessNow(), bright = rowBright * RowStrengthFor(LightingNow()), reachPct = ReachNow();
			// the row flickers by itself while the host's Flicker is on - in its spell's shape when the host asks for it
			static const auto start = std::chrono::steady_clock::now();
			const double      seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
			const bool        flickers = gHost.flicker && gHost.flicker();
			const bool        shaped = gHost.shaped && gHost.shaped();
			// the game's own time since the last frame (none while paused), only for the frame's own pass and only with row shadows on
			const bool       shadowOn = RowShadowOn();
			const float      frameSeconds = a_frame && shadowOn ? std::clamp(RE::GetSecondsSinceLastFrame(), 0.0f, 0.25f) : 0.0f;
			RE::NiUpdateData update{};
			for (auto& [root, live] : gLive) {
				if (!live.beam || !live.root || live.lights.empty()) {
					continue;
				}
				const auto rec = gRows.find(live.base);
				if (rec == gRows.end()) {
					continue;
				}
				const bool                        beam = rec->second.beam;
				const auto                        path = PathOf(live.beam.get(), live.root.get(), beam);
				const auto&                       axis = path.axis;
				const float                       length = path.length;
				static std::vector<BeamRow::Spot> row;  // main thread; its storage kept from row to row and frame to frame
				const bool                        stopped = length <= 1.0f || CasterStopped(live.beam.get());
				if (!stopped) {
					BeamRow::Lay(row, length, static_cast<int>(live.lights.size()), rec->second.reach, kRowHeight);
				}
				RE::NiColor color = rec->second.colorFrom ? ColorOf(rec->second.colorFrom) : rec->second.color;
				auto*       fired = live.beam ? live.beam->As<RE::Projectile>() : nullptr;
				auto*       spell = fired ? fired->GetProjectileRuntimeData().spell : nullptr;
				live.fired = KeepFired(fired, live.fired);
				if (const auto own = FiredColor(spell ? spell->GetFormID() : 0, live.fired.staff)) {
					color = *own;  // the spell's or staff's chosen color reaches its row too
				}
				const float own = OwnStrength(rec->second);
				// a row the player switched off (black, or no strength) gives no light, so it holds no shadow seat either
				// a row whose output is zero (its recipe's own fade, or Brightness at 0) is dark the same way
				const bool dark = own <= 0.0f || !(rec->second.fade * bright > 0.0f) ||
				                  (color.red <= 0.0f && color.green <= 0.0f && color.blue <= 0.0f);
				// nothing drawn, no one casting it, no spot at all (a row with no reach) or switched off: the row rests dark
				const bool rests = stopped || row.empty() || dark;
				// a lit row asks for a seat at once (a bolt may live less than the settle); one dark kSeatSettle seconds gives it back, so a
				// row that blinks dark keeps its shadow light (SeatRows, outside this pass). The state is kept even with no row shadow (no
				// time adds up then), so a switch turned on later finds it right; SeatRows is asked only with row shadows on or a seat held
				const float held = live.steady;
				if (rests != live.resting) {
					live.steady = 0.0f;
				} else if (a_frame) {
					live.steady += frameSeconds;
				}
				const bool lit = !rests && live.seatRest;
				const bool settledDark = rests && !live.seatRest && held < kSeatSettle && live.steady >= kSeatSettle;
				if (lit || settledDark) {
					live.seatRest = rests;
					live.seatTries = 0;
					if (shadowOn || live.shadow != kNoShadow) {
						gSeatsMoved.store(true, std::memory_order_relaxed);
					}
				} else if (!rests && live.resting && live.shadow == kNoShadow && shadowOn) {
					// back from a short rest without a seat: a seat freed meanwhile passed it by (SeatRows skips a resting row)
					gSeatsMoved.store(true, std::memory_order_relaxed);
				}
				live.resting = rests;
				if (rests) {
					// dark at the hand, as a spare light rests, never left out along the old path
					for (auto& bs : live.lights) {
						if (auto* light = bs ? netimmerse_cast<RE::NiPointLight*>(bs->light.get()) : nullptr) {
							Dress(light, rec->second.color, 0.0f, 1.0f, isl);
							light->local.translate = {};
							light->Update(update);
						}
					}
					continue;
				}
				const auto kind = flickers && shaped ? LightKit::PulseKindOfSpell(spell) : Pulse::Kind::kNone;
				const auto seed = static_cast<std::uint32_t>(std::hash<const void*>{}(live.root.get()));
				const auto toLocal = live.root->world.Invert();
				// the shadow light takes the row's middle spot (whatever its place in the list - a row topped up later grows past it) and
				// the light that would stand there takes its spot
				const std::size_t mid = row.size() / 2;
				const bool        swapped = live.shadow != kNoShadow;
				for (std::size_t i = 0; i < live.lights.size(); ++i) {
					auto* bs = live.lights[i].get();
					auto* light = bs ? netimmerse_cast<RE::NiPointLight*>(bs->light.get()) : nullptr;
					if (!light) {
						continue;
					}
					std::size_t at = i;
					if (swapped && i == live.shadow) {
						at = mid;
					} else if (swapped && i == mid) {
						at = live.shadow;
					}
					if (at >= row.size()) {  // a beam cut so short it needs fewer: the spare lights rest dark at the hand
						Dress(light, color, 0.0f, 1.0f, isl);
						light->local.translate = {};
						continue;
					}
					const auto& s = row[at];
					// the radius is the scene's own units - the root's scale moves a child light's place, never its radius
					const float reach = s.reach * reachPct * RowReachFor(LightingNow());
					// at full strength five lights wash a stream out white off Community Shaders
					const float want = rec->second.fade * s.strength * bright * own * (isl ? 1.0f : kRowPlain);
					// a dimmer Brightness lowers the cap too, so the sliders still reach a capped row
					const float steady = BeamRow::Steady(want, isl ? IslTop(reach) * (std::min)(rowBright * own, 1.0f) : 0.0f);
					Dress(light, color, steady * (flickers ? BeamRow::Pulsing(kind, seconds, at, seed) : 1.0f), reach, isl);
					light->local.translate = toLocal * (axis.start + axis.dir * (s.along * length));  // on the path, in the root's units
					light->Update(update);
				}
			}
		}

		void DropCloud(Cloud& a_cloud, RE::ShadowSceneNode* a_scene)
		{
			if (!a_cloud.light) {
				return;
			}
			LightKit::TakeOff(a_scene, a_cloud.light);
			if (auto* light = a_cloud.light->light.get(); light && light->parent) {
				light->parent->DetachChild(light);
			}
		}

		// one light where a cone's cloud is, hung beside the cone and dark until MoveClouds places it; false: not now, try again (its
		// 3D not in the world yet - a cone has no parent node when its 3D loads). Main thread.
		[[nodiscard]] bool HangCloud(RE::TESObjectREFR* a_ref, RE::NiNode* a_root, RE::FormID a_base, const RE::NiPoint3& a_launch, Fired a_fired)
		{
			auto*      scene = LightKit::Scene();
			auto*      holder = a_root->parent;
			const bool listed = std::ranges::any_of(gClouds, [a_root](const Cloud& a_c) { return a_c.root.get() == a_root; });
			if (listed) {
				return true;
			}
			if (!scene || !holder || gClouds.size() >= kMostClouds || !CloudOn(a_base)) {
				return false;
			}
			auto* light = LightKit::CloneLight();
			// a light that could not be made is tried again while the cone waits, as RELight's own copy does
			if (!light) {
				return false;
			}
			light->name = gHost.cloudName;
			Dress(light, { 1.0f, 1.0f, 1.0f }, 0.0f, 1.0f, InverseSquare());
			light->local.translate = holder->world.Invert() * a_ref->GetPosition();
			light->local.scale = 1.0f;
			auto* bs = LightKit::Hang(holder, light, scene, 2.0f);
			if (!bs) {
				return false;
			}
			const auto* proj = a_ref->As<RE::Projectile>();
			const auto* spell = proj ? proj->GetProjectileRuntimeData().spell : nullptr;
			const auto  fired = KeepFired(proj, a_fired);
			gClouds.push_back({ RE::NiPointer<RE::NiAVObject>(a_root), RE::NiPointer<RE::TESObjectREFR>(a_ref), RE::NiPointer<RE::NiNode>(holder),
				RE::NiPointer<RE::BSLight>(bs), a_base, spell ? spell->GetFormID() : 0, fired.staff, a_launch, a_ref->GetPosition(),
				-1.0f, fired.read });
			if (static std::size_t told = 0; told < 6) {
				++told;
				SKSE::log::info("[STREAM-CLOUD] {} | one light where its cloud is, held {:.1f} s after the cone ends", Label(a_ref->GetBaseObject()),
					BeamRow::kCloudLife);
			}
			return true;
		}

		// one cloud's light this frame: on its cone's path while the cone flies, then where it was, fading out over the cloud's life;
		// dark while its switch is off; false once it has faded or the node holding it left the world
		[[nodiscard]] bool MoveCloud(Cloud& a_c, float a_delta)
		{
			if (a_c.root && a_c.root->parent && a_c.ref && a_c.ref->Get3D() == a_c.root.get()) {
				a_c.spot = a_c.launch + (a_c.ref->GetPosition() - a_c.launch) * BeamRow::kCloudAlong;
				if (const auto* proj = a_c.read ? nullptr : a_c.ref->As<RE::Projectile>()) {
					const auto& rt = proj->GetProjectileRuntimeData();
					if (rt.spell || rt.weaponSource) {  // hung before its launch data was set: read once it is
						a_c.spell = rt.spell ? rt.spell->GetFormID() : 0;
						a_c.staff = StaffOf(proj);
						a_c.read = true;
					}
				}
			} else if (a_c.sinceEnd < 0.0f) {
				a_c.sinceEnd = 0.0f;
				a_c.root.reset();  // the cone is let go: only where its cloud is stays
				a_c.ref.reset();
			} else {
				a_c.sinceEnd += a_delta;
			}
			auto*       light = a_c.light ? netimmerse_cast<RE::NiPointLight*>(a_c.light->light.get()) : nullptr;
			const auto  rec = gRows.find(a_c.base);
			const float left = BeamRow::CloudFade(a_c.sinceEnd, BeamRow::kCloudLife);
			if (!light || !a_c.holder || !a_c.holder->parent || rec == gRows.end() || left <= 0.0f) {
				return false;
			}
			const bool isl = InverseSquare();
			// one light, not a row: where the inverse-square cap holds, its reach (and with it that cap) is its own
			const float cloudReach = isl ? BeamRow::gTune.cloudReachShaders.load(std::memory_order_relaxed) : RowReachFor(LightingNow());
			const float reach = rec->second.reach * ReachNow() * cloudReach;
			const float rowBright = BrightnessNow() * OwnStrength(rec->second);
			const float want = rec->second.fade * rowBright * RowStrengthFor(LightingNow());
			const float steady = BeamRow::Steady(want, isl ? IslTop(reach) * (std::min)(rowBright, 1.0f) : 0.0f);
			RE::NiColor color = rec->second.color;
			if (const auto own = FiredColor(a_c.spell, a_c.staff)) {
				color = *own;
			}
			Dress(light, color, CloudOn(a_c.base) ? steady * left : 0.0f, reach, isl);
			light->local.translate = a_c.holder->world.Invert() * a_c.spot;
			RE::NiUpdateData update{};
			light->Update(update);
			return true;
		}

		void MoveClouds()
		{
			auto*       scene = LightKit::Scene();
			const float delta = std::clamp(RE::GetSecondsSinceLastFrame(), 0.0f, 0.25f);
			for (auto it = gClouds.begin(); it != gClouds.end();) {
				if (MoveCloud(*it, delta)) {
					++it;
				} else {
					DropCloud(*it, scene);
					it = gClouds.erase(it);
				}
			}
		}

		// ------------------------------------------------------------------ who draws a beam
		// the carriers in their fixed rank: Creatures first (every creature light is Creatures'), then Illuminated,
		// then RELight - the first loaded one that claims a base draws it
		constexpr std::array<const wchar_t*, 3> kCarriers{ L"IlluminatedCreatureLightingNG.dll", L"Illuminated.dll", L"RELightSpellLightingNG.dll" };
		constexpr std::array<const char*, 3>    kCarrierNames{ "IlluminatedCreatureLightingNG.dll", "Illuminated.dll", "RELightSpellLightingNG.dll" };
		std::unordered_map<RE::FormID, bool>    gMine;  // a base hung once: whether this plugin draws it (main thread; cleared by Claim)

		HMODULE SelfModule()
		{
			HMODULE self = nullptr;
			GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
				reinterpret_cast<LPCWSTR>(&SelfModule), &self);
			return self;
		}

		[[nodiscard]] bool Mine(RE::FormID a_base)
		{
			if (const auto it = gMine.find(a_base); it != gMine.end()) {
				return it->second;
			}
			const auto owner = Owner(a_base);
			const bool mine = owner == "self";
			gMine.emplace(a_base, mine);
			if (!mine) {
				SKSE::log::info("[STREAM-ROW] {:08X} is drawn by {} - this plugin stands down for it", a_base, owner);
			}
			return mine;
		}

		// one row light, dark until MoveRows lays it out, hung under a_root and registered (a shadow light when asked); nullptr when it could
		// not be made (a_made false: the loops stop there, as no later one would be) or the scene refused it. Main thread.
		RE::BSLight* HangRowLight(RE::NiNode* a_root, RE::ShadowSceneNode* a_scene, const RE::NiColor& a_color, bool a_isl, bool a_shadow,
			bool* a_made = nullptr)
		{
			auto* light = LightKit::CloneLight();  // ReLight's master-and-clone (LightKit.h)
			if (a_made) {
				*a_made = light != nullptr;
			}
			if (!light) {
				return nullptr;
			}
			light->name = gHost.rowName;
			Dress(light, a_color, 0.0f, 1.0f, a_isl);
			light->local.translate = {};
			light->local.scale = 1.0f;
			return LightKit::Hang(a_root, light, a_scene, 2.0f, true, a_shadow);
		}

		// one light of a row taken off the scene and its node
		void TakeRowLight(RE::ShadowSceneNode* a_scene, const RE::NiPointer<RE::BSLight>& a_bs)
		{
			LightKit::TakeOff(a_scene, a_bs);
			if (auto* light = a_bs ? a_bs->light.get() : nullptr; light && light->parent) {
				light->parent->DetachChild(light);
			}
		}

		// a row's place in the queue for a seat (Host::seatRank): below 0 none, 0 the player's, higher after
		int SeatRank(const Live& a_live) { return gHost.seatRank ? gHost.seatRank(a_live.beam.get()) : 1; }

		// a row's seat given back in place, a plain light for the shadow one, so its room is never taken by another row meanwhile; only
		// when the plain light cannot hang is the shadow light taken off alone and the row left short for the top-up. gLiveLock held.
		void Unseat(Live& a_live, RE::ShadowSceneNode* a_scene, bool a_isl)
		{
			if (a_live.shadow < a_live.lights.size()) {
				auto*      node = a_live.root && a_live.root->parent ? a_live.root->AsNode() : nullptr;
				const auto rec = gRows.find(a_live.base);
				auto*      plain = node && rec != gRows.end() ? HangRowLight(node, a_scene, rec->second.color, a_isl, false) : nullptr;
				TakeRowLight(a_scene, a_live.lights[a_live.shadow]);
				if (plain) {
					a_live.lights[a_live.shadow].reset(plain);
				} else {
					a_live.lights.erase(a_live.lights.begin() + static_cast<std::ptrdiff_t>(a_live.shadow));
					gRowLights -= (std::min)(gRowLights, std::size_t{ 1 });
					gShort = true;
					gRoomFreed.store(true, std::memory_order_relaxed);  // the top-up hangs its plain light next frame
					// a row left with no light starts over as dark: its first lit pass after the top-up asks for a seat again
					if (a_live.lights.empty()) {
						a_live.seatRest = true;
						a_live.resting = true;
					}
				}
			}
			a_live.shadow = kNoShadow;
			gRowShadows -= (std::min)(gRowShadows, std::size_t{ 1 });
		}

		// the row-shadow seats given out again by swapping one light of a row in place, so its count and layout stay as they are: a row
		// settled dark (or every row, the switch off, or one the host ranks out) gives its seat back, a lit row takes a free one - the
		// player's rows first, and one of hers takes a seat another caster's row holds. Main thread.
		void SeatRows(bool a_event)
		{
			auto* scene = LightKit::Scene();
			if (!scene) {
				gSeatsMoved.store(true, std::memory_order_relaxed);  // no scene now (a load): looked at again on the next awake frame
				return;
			}
			const bool on = RowShadowOn();
			const bool isl = InverseSquare();
			bool       retry = false;
			{
				std::lock_guard l{ gLiveLock };
				for (auto& [root, live] : gLive) {
					if (a_event) {
						live.seatTries = 0;
					}
					if (live.shadow != kNoShadow && (!on || live.seatRest || SeatRank(live) < 0)) {
						Unseat(live, scene, isl);
					}
				}
				std::vector<std::pair<int, Live*>> wanting;
				for (auto& [root, live] : gLive) {
					const bool hung = live.root && live.root->parent && live.root->AsNode() && gRows.contains(live.base);
					if (!on || live.shadow != kNoShadow || live.seatRest || live.resting || live.seatTries >= kSeatTries || live.lights.empty() ||
						!hung) {
						continue;
					}
					if (CasterStopped(live.beam.get())) {
						continue;  // let go since the last layout, which has not darkened it yet; lit again, it asks anew
					}
					if (const int rank = SeatRank(live); rank >= 0) {
						wanting.emplace_back(rank, &live);
					}
				}
				std::ranges::stable_sort(wanting, {}, &std::pair<int, Live*>::first);
				for (auto& [rank, want] : wanting) {
					// full: one of hers takes the seat of another caster's row, a resting one first; that row gives it back only once
					// her shadow light has hung, so a refused hang never costs it its shadow
					Live* from = nullptr;
					if (gRowShadows >= kMostRowShadows) {
						if (rank != 0) {
							break;
						}
						int fromRank = 0;
						for (auto& [other, seated] : gLive) {
							const int r = seated.shadow != kNoShadow ? SeatRank(seated) : 0;
							if (r != 0 && (!from || (seated.resting && !from->resting) || (seated.resting == from->resting && r > fromRank))) {
								from = &seated;
								fromRank = r;
							}
						}
						if (!from) {
							break;
						}
					}
					auto&      live = *want;
					auto*      node = live.root->AsNode();
					const auto rec = gRows.find(live.base);
					const auto at = live.lights.size() / 2;
					if (auto* bs = HangRowLight(node, scene, rec->second.color, isl, true)) {
						if (from) {
							Unseat(*from, scene, isl);
						}
						TakeRowLight(scene, live.lights[at]);
						live.lights[at].reset(bs);
						live.shadow = at;
						++gRowShadows;
					} else {
						retry = ++live.seatTries < kSeatTries || retry;
					}
				}
				// the new lights are laid out by this frame's own pass (Frame calls MoveRows after this)
			}
			if (retry) {
				gSeatRetry.store(true, std::memory_order_relaxed);
			}
		}

		// a bolt's, flame's or cone's row: as many small lights as its range needs (BeamRow::Lay), hung off its root, within the scene's
		// budget. Main thread.
		// a_fired: the staff that fired it, kept while it was parked (none yet for a fresh one)
		void HangRow(RE::TESObjectREFR* a_ref, RE::NiNode* a_root, RE::FormID a_base, const Recipe& a_rec, Fired a_fired = {})
		{
			auto* scene = LightKit::Scene();
			auto* proj = a_ref->As<RE::Projectile>();
			if (!scene || !proj || !Mine(a_base)) {
				return;
			}
			a_fired = KeepFired(proj, a_fired);
			if (a_rec.cloud) {
				// one light where its cloud is, not a row along the cone; not hangable yet: tried every frame for a while
				if (!HangCloud(a_ref, a_root, a_base, a_ref->GetPosition(), a_fired) && gCloudWait.size() < kMostClouds * 4) {
					gCloudWait.push_back({ RE::NiPointer<RE::TESObjectREFR>(a_ref), a_base, a_ref->GetPosition(), a_fired });
				}
				return;
			}
			if (!RowOn(a_rec)) {
				ParkRow(a_ref, RowPark::Why::kHeldBack, a_fired);
				return;
			}
			std::size_t n = 0;
			std::size_t wanted = 0;
			{
				std::lock_guard l{ gLiveLock };
				if (gLive.contains(a_root)) {
					return;
				}
				if (gRowLights >= kMostRowLights) {
					SweepGone(scene);
				}
				const auto most = InverseSquare() ? kMostPerRow : static_cast<std::size_t>(BeamRow::PlainLights());
				const auto want = BeamRow::Lay(proj->GetProjectileRuntimeData().range, static_cast<int>(most), a_rec.reach, kRowHeight);
				n = (std::min)(want.size(), kMostRowLights - (std::min)(gRowLights, kMostRowLights));
				wanted = want.size();
			}
			if (!n) {
				ParkRow(a_ref, RowPark::Why::kCap, a_fired);  // the light cap is full: tried again when a row lets its lights go
				if (!wanted) {
					// no length to light yet, not the cap: no release would ever free room for it
					gMakeFailed.store(true, std::memory_order_relaxed);
				}
				return;
			}
			const bool                              isl = InverseSquare();
			std::vector<RE::NiPointer<RE::BSLight>> made;
			for (std::size_t i = 0; i < n; ++i) {
				// plain lights: the row takes a shadow seat once it is lit (SeatRows)
				bool cloned = true;
				if (auto* bs = HangRowLight(a_root, scene, a_rec.color, isl, false, &cloned)) {
					made.emplace_back(bs);
				} else if (!cloned) {
					break;
				}
			}
			static std::size_t told = 0;
			if (told < 8 && !made.empty()) {
				++told;
				SKSE::log::info("[STREAM-ROW] {} | {} light(s) along {:.0f} | reach target {:.0f} | fade {:.2f}", Label(a_ref->GetBaseObject()),
					made.size(), proj->GetProjectileRuntimeData().range, a_rec.reach, a_rec.fade);
			}
			if (made.empty()) {
				ParkRow(a_ref, RowPark::Why::kCap, a_fired);
				gMakeFailed.store(true, std::memory_order_relaxed);
				return;
			}
			if (made.size() < n) {
				gMakeFailed.store(true, std::memory_order_relaxed);  // some lights it had room for were not made: topped up next frame
			}
			std::lock_guard l{ gLiveLock };
			gRowLights += made.size();
			gShort = gShort || made.size() < wanted;
			gLive.emplace(a_root, Live{ RE::NiPointer<RE::NiAVObject>(a_root), a_base, std::move(made), RE::NiPointer<RE::TESObjectREFR>(a_ref), wanted, a_fired });
			MoveRows();  // laid out at once, not a frame late
		}

		// a row hung with fewer lights than its range asked for (the cap was full) gets the rest once room frees: never past the cap,
		// never replacing a light it has. Main thread
		void TopUpRows()
		{
			auto* scene = LightKit::Scene();
			if (!scene) {
				return;
			}
			struct Short
			{
				const RE::NiAVObject* root{ nullptr };
				RE::NiNode*           node{ nullptr };
				RE::FormID            base{ 0 };
				std::size_t           missing{ 0 };
			};
			std::vector<Short> shorts;
			{
				std::lock_guard l{ gLiveLock };
				std::size_t     room = kMostRowLights - (std::min)(gRowLights, kMostRowLights);
				gShort = false;
				for (auto& [root, live] : gLive) {
					if (live.lights.size() >= live.want || !live.root || !live.root->parent || !live.root->AsNode()) {
						continue;
					}
					const auto missing = (std::min)(live.want - live.lights.size(), room);
					gShort = gShort || missing < live.want - live.lights.size();
					if (missing) {
						room -= missing;
						shorts.push_back({ root, live.root->AsNode(), live.base, missing });
					}
				}
			}
			const bool isl = InverseSquare();
			for (const auto& s : shorts) {
				const auto rec = gRows.find(s.base);
				if (rec == gRows.end()) {
					continue;
				}
				std::vector<RE::NiPointer<RE::BSLight>> made;
				for (std::size_t i = 0; i < s.missing; ++i) {
					// plain lights: a row's shadow seat is SeatRows' to give
					bool cloned = true;
					if (auto* bs = HangRowLight(s.node, scene, rec->second.color, isl, false, &cloned)) {
						made.emplace_back(bs);
					} else if (!cloned) {
						break;
					}
				}
				std::lock_guard l{ gLiveLock };
				if (const auto it = gLive.find(s.root); it != gLive.end()) {
					gRowLights += made.size();
					it->second.lights.insert(it->second.lights.end(), made.begin(), made.end());
					// a light that could not be made or hung leaves the row short: tried again next frame, not only after a release
					if (made.size() < s.missing) {
						gShort = true;
						gMakeFailed.store(true, std::memory_order_relaxed);
					}
					continue;
				}
				for (auto& bs : made) {
					TakeRowLight(scene, bs);
				}
			}
			if (!shorts.empty()) {
				std::lock_guard l{ gLiveLock };
				MoveRows();
			}
		}

		void HangFor(RE::TESObjectREFR* a_ref, RE::NiAVObject* a_object)
		{
			auto* base = a_ref ? a_ref->GetBaseObject() : nullptr;
			if (!base || !a_object || !a_object->AsNode()) {
				return;
			}
			if (const auto row = gRows.find(base->GetFormID()); row != gRows.end()) {
				HangRow(a_ref, a_object->AsNode(), base->GetFormID(), row->second);
			}
		}

		// called before the game releases the reference's 3D, so its root is still there to find the entry by
		void DropFor(RE::TESObjectREFR* a_ref)
		{
			auto* root = a_ref ? a_ref->Get3D() : nullptr;
			if (!root) {
				return;
			}
			std::lock_guard l{ gLiveLock };
			if (gLive.contains(root)) {
				Forget(root, LightKit::Scene());  // main thread only (the release hook)
			}
		}

		// ------------------------------------------------------------------ the hooks
		// Load3D builds a reference's 3D (vtable slot 0x6A); Release3DRelatedData takes it apart (0x6B). The idle path is the original
		// call and one lookup of the base in this plugin's rows.
		template <class T>
		struct Load3D
		{
			static RE::NiAVObject* thunk(T* a_this, bool a_backgroundLoading)
			{
				auto* object = original(a_this, a_backgroundLoading);
				if (!object || !a_this) {
					return object;
				}
				if (OnMainThread() && !gSaveLoading.load(std::memory_order_relaxed)) {
					const auto* base = a_this->GetBaseObject();
					if (base && gRows.contains(base->GetFormID())) {
						LightKit::Guarded("stream row (3D load)", [&]() { HangFor(a_this, object); });
						gHungFresh = true;
						gAwake.store(true, std::memory_order_relaxed);  // after the work: the pass goes to sleep only under gLiveLock
					}
					return object;
				}
				// off the main thread (or while a save loads) nothing of the game is read: its form id is noted, and the main thread looks it up
				// and asks its record (HangFor)
				const auto id = a_this->GetFormID();
				LightKit::Guarded("stream row (3D load)", [id]() {
					std::lock_guard l{ gLiveLock };
					gToHang.push_back(id);
					gAwake.store(true, std::memory_order_relaxed);
				});
				return object;
			}

			static inline REL::Relocation<decltype(thunk)> original;

			static void Install() { original = REL::Relocation<std::uintptr_t>(T::VTABLE[0]).write_vfunc(0x6A, thunk); }
		};

		template <class T>
		struct Release3D
		{
			static void thunk(T* a_this)
			{
				// the row goes here on the main thread only; off it nothing of the game is read and the flag below has the next awake frame
				// sweep the rows whose 3D left the world (SweepGone, per entry)
				const bool main = OnMainThread();
				bool       ours = false;
				if (main) {
					const auto* base = a_this ? a_this->GetBaseObject() : nullptr;
					ours = base && gRows.contains(base->GetFormID());
					if (ours) {
						LightKit::Guarded("stream row (3D release)", [a_this]() { DropFor(a_this); });
						gAwake.store(true, std::memory_order_relaxed);
					}
				}
				ours = ours || !main;
				original(a_this);
				// noted after the game's release, so the next frame's prune already reads this projectile as ended
				// under gLiveLock with the wake, as the pass decides to sleep: a release can never land between that decision and the flag
				if (ours) {
					std::lock_guard l{ gLiveLock };
					gReleased.store(true, std::memory_order_relaxed);
					gAwake.store(true, std::memory_order_relaxed);
				}
			}

			static inline REL::Relocation<decltype(thunk)> original;

			static void Install() { original = REL::Relocation<std::uintptr_t>(T::VTABLE[0]).write_vfunc(0x6B, thunk); }
		};
	}

	void Install(const Host& a_host)
	{
		gHost = a_host;
		StaffFired::Note();
		Load3D<RE::BeamProjectile>::Install();  // a bolt's row of lights (BeamRow.h)
		Release3D<RE::BeamProjectile>::Install();
		Load3D<RE::FlameProjectile>::Install();  // a flame spray's and a cone's row, along their aim
		Release3D<RE::FlameProjectile>::Install();
		Load3D<RE::ConeProjectile>::Install();
		Release3D<RE::ConeProjectile>::Install();
	}

	std::size_t Claim(std::unordered_map<RE::FormID, Recipe> a_rows)
	{
		gRows = std::move(a_rows);
		gMine.clear();
		const auto beams = std::ranges::count_if(gRows, [](const auto& a_r) { return a_r.second.beam; });
		SKSE::log::info("stream rows: {} bolt(s) and {} spray(s) / cone(s) wear a row of lights along their real length (at most {} per row, {} in the scene)",
			beams, gRows.size() - static_cast<std::size_t>(beams), kMostPerRow, kMostRowLights);
		return gRows.size();
	}

	void Recolor(RE::FormID a_base, const Recipe& a_recipe)
	{
		if (const auto it = gRows.find(a_base); it != gRows.end()) {
			it->second = a_recipe;
		}
	}

	void Refresh()
	{
		// a row goes with its switch at once; it is hung again when the switch comes back while its projectile still flies: every row a
		// switch held back is tried once on the next frame
		gParked.Wake(Ended);
		// parked after the lock: parking lets ended projectiles go, and a last reference let go under gLiveLock runs the game's release
		// (our hooked Release3DRelatedData), which takes the lock again on this thread
		std::vector<Waiting> heldBack;
		{
			auto*           scene = LightKit::Scene();
			std::lock_guard l{ gLiveLock };
			ForgetIf(scene, [&heldBack](const Live& a_live) {
				const auto rec = gRows.find(a_live.base);
				const bool off = rec == gRows.end() || !RowOn(rec->second);
				if (off && rec != gRows.end()) {
					heldBack.push_back({ a_live.beam, a_live.fired });
				}
				return off;
			});
		}
		for (const auto& w : heldBack) {
			ParkRow(w.ref.get(), RowPark::Why::kHeldBack, w.fired);
		}
		// the host's row shadow switch may have moved: the rows in the air give their shadow light back or take one (SeatRows)
		gSeatsMoved.store(true, std::memory_order_relaxed);
		gSwitchesMoved.store(true, std::memory_order_relaxed);
		gAwake.store(true, std::memory_order_relaxed);
	}

	bool Awake() { return gAwake.load(std::memory_order_relaxed); }

	void Frame()
	{
		if (!gAwake.load(std::memory_order_relaxed)) {
			return;
		}
		{
			// what the last frame dropped under gLiveLock, let go here with the lock free
			std::vector<RE::NiPointer<RE::TESObjectREFR>> letGo;
			{
				std::lock_guard l{ gLiveLock };
				letGo.swap(gLetGo);
			}
		}
		// a projectile parked by its switch that has ended is let go on the awake frame after its release, not held until the switches
		// move (the lock is free); a frame with no release looks at none of them
		if (gReleased.exchange(false, std::memory_order_relaxed)) {
			gParked.Prune(Ended);
			std::lock_guard l{ gLiveLock };
			SweepGone(LightKit::Scene());  // a row whose projectile was released off the main thread
		}
		// read once for both retries below, so neither consumes it before the other has looked; a release later in this frame sets it again
		const bool roomFreed = gRoomFreed.exchange(false, std::memory_order_relaxed);
		const bool switchesMoved = gSwitchesMoved.exchange(false, std::memory_order_relaxed);
		const bool madeShort = gMakeFailed.exchange(false, std::memory_order_relaxed);
		if (roomFreed || switchesMoved || !madeShort || gHungFresh) {
			gMakeRetryRun = 0;
		}
		gHungFresh = false;
		const bool makeFailed = madeShort && ++gMakeRetryRun <= kMakeRetries;
		// a row hung short: topped up once a row has let its lights go, or next frame when lights it had room for were not made
		if (gShort && (roomFreed || switchesMoved || makeFailed)) {
			bool room = false;
			{
				std::lock_guard l{ gLiveLock };
				room = gRowLights < kMostRowLights;
			}
			if (room) {
				TopUpRows();
			}
		}
		// a row the light cap held back: tried again only once a row has let its lights go, a switch change woke it or its lights could
		// not be made - never every frame while the cap stays full; let go when its projectile ends
		if (gParked.KeepsAwake() && (roomFreed || switchesMoved || makeFailed)) {
			bool room = false;
			{
				std::lock_guard l{ gLiveLock };
				room = gRowLights < kMostRowLights;
			}
			for (const auto& w : gParked.TakeRetries()) {
				const auto& ref = w.ref;
				auto*       root = ref ? ref->Get3D() : nullptr;
				auto*       base = ref ? ref->GetBaseObject() : nullptr;
				const auto  rec = base ? gRows.find(base->GetFormID()) : gRows.end();
				if (!root || !root->parent || !root->AsNode() || rec == gRows.end()) {
					continue;
				}
				if (room) {
					HangRow(ref.get(), root->AsNode(), base->GetFormID(), rec->second, w.fired);  // parks it again, by its cause, when it still cannot hang
				} else {
					ParkRow(ref.get(), RowPark::Why::kCap, w.fired);
				}
			}
		}
		// the row-shadow seats, only when one moved: a frame with none looks at no row for it
		if (gSeatsMoved.exchange(false, std::memory_order_relaxed)) {
			gSeatRetry.store(false, std::memory_order_relaxed);
			SeatRows(true);
		} else if (gSeatRetry.exchange(false, std::memory_order_relaxed)) {
			SeatRows(false);
		}
		std::erase_if(gCloudWait, [](CloudWait& a_w) {
			auto* root = a_w.ref ? a_w.ref->Get3D() : nullptr;
			a_w.fired = KeepFired(a_w.ref ? a_w.ref->As<RE::Projectile>() : nullptr, a_w.fired);
			return !root || !root->AsNode() || HangCloud(a_w.ref.get(), root->AsNode(), a_w.base, a_w.launch, a_w.fired) || ++a_w.frames >= kCloudTries;
		});
		if (!gClouds.empty()) {
			MoveClouds();  // a cone's cloud light: on its path, then where the cloud is, fading out
		}
		std::vector<RE::FormID> hang;
		{
			std::lock_guard l{ gLiveLock };
			// about every five seconds, the lights whose 3D is gone are let go even when no cap was reached
			if (++gSweepClock >= 300 && !gLive.empty()) {
				gSweepClock = 0;
				SweepGone(LightKit::Scene());
			}
			if (gRowLights) {
				MoveRows(true);  // every row follows its real length this frame
			}
			if (gToHang.empty()) {
				if (gLive.empty() && gLetGo.empty() && !gParked.KeepsAwake() && gCloudWait.empty() && gClouds.empty() &&
					!gReleased.load(std::memory_order_relaxed)) {
					gAwake.store(false, std::memory_order_relaxed);
				}
				return;
			}
			hang.swap(gToHang);
		}
		gHungFresh = gHungFresh || !hang.empty();
		for (const auto id : hang) {
			// looked up now: a projectile released since its note, or one of a world a save load replaced, is no reference or another
			// one; a live one is lit only when its base still wears a row and the 3D it holds now is in the world, and once
			const RE::NiPointer<RE::TESObjectREFR> ref(RE::TESForm::LookupByID<RE::TESObjectREFR>(id));
			const auto*                            base = ref ? ref->GetBaseObject() : nullptr;
			auto*                                  root = base && gRows.contains(base->GetFormID()) ? ref->Get3D() : nullptr;
			if (!root || !root->parent) {
				continue;
			}
			bool lit = false;
			{
				std::lock_guard l{ gLiveLock };
				lit = gLive.contains(root);
			}
			if (!lit) {
				HangFor(ref.get(), root);
			}
		}
	}

	// the projectiles noted while a save loaded are hung on the first frame after it (main thread)
	void SaveLoading(bool a_loading) noexcept
	{
		gSaveLoading.store(a_loading, std::memory_order_relaxed);
		if (!a_loading) {
			gAwake.store(true, std::memory_order_relaxed);
		}
	}

	void DropAll()
	{
		auto* scene = LightKit::Scene();
		// every projectile this drops is let go after the lock: declared before it, so it goes last
		std::vector<RE::NiPointer<RE::TESObjectREFR>> letGo;
		decltype(gParked.TakeAll())                   parked;
		std::lock_guard                               l{ gLiveLock };
		ForgetIf(scene, [](const Live&) { return true; });
		gToHang.clear();
		for (auto& cloud : gClouds) {
			DropCloud(cloud, scene);
			letGo.push_back(std::move(cloud.ref));
		}
		gClouds.clear();
		for (auto& wait : gCloudWait) {
			letGo.push_back(std::move(wait.ref));
		}
		gCloudWait.clear();
		parked = gParked.TakeAll();
		letGo.insert(letGo.end(), std::make_move_iterator(gLetGo.begin()), std::make_move_iterator(gLetGo.end()));
		gLetGo.clear();
		gRowLights = 0;
		gRowShadows = 0;
		gRoomFreed.store(true, std::memory_order_relaxed);  // the next awake frame clears a stale gShort
	}

	bool Claims(RE::FormID a_base) { return gRows.contains(a_base); }

	std::string_view Owner(RE::FormID a_base)
	{
		const HMODULE self = SelfModule();
		for (std::size_t i = 0; i < kCarriers.size(); ++i) {
			const HMODULE module = GetModuleHandleW(kCarriers[i]);
			if (!module) {
				continue;
			}
			if (module == self) {
				if (Claims(a_base)) {
					return "self";
				}
				continue;
			}
			using ClaimsFn = bool (*)(std::uint32_t);
			if (const auto claims = reinterpret_cast<ClaimsFn>(GetProcAddress(module, "OurStreamRowsClaims"))) {
				if (claims(a_base)) {
					return kCarrierNames[i];
				}
			} else if (gHost.oldCarrier && gHost.oldCarrier(kCarrierNames[i], a_base)) {
				return kCarrierNames[i];  // an older carrier with no export still draws this beam itself
			}
		}
		return Claims(a_base) ? "self" : "";
	}

	bool IsRowLight(const RE::NiLight* a_light)
	{
		return a_light && (a_light->name == gHost.rowName || a_light->name == gHost.cloudName);
	}

	Counts Stats()
	{
		std::lock_guard l{ gLiveLock };
		return { gLive.size(), gRowLights, gParked.Size(), gClouds.size() };
	}
}

// the claim table's way in for the other carriers (StreamRows::Owner): true when this plugin claimed the base
extern "C" __declspec(dllexport) bool OurStreamRowsClaims(std::uint32_t a_base)
{
	return StreamRows::Claims(a_base);
}
