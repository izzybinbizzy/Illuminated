// Illuminated - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// SKSE's weapon draw events (the way RE::Light by Truman sees a draw - its disableLights.cpp, GPL-3.0, written here from SKSE's
// event, not copied): the actors with drawn hands are known as they draw, so the record route's per-actor passes (the
// drawn-weapon lights, ArtLights.cpp; the ground twins, GroundLights.cpp) look only at those, never at every actor near her each
// frame. A sink only notes the form id; the main thread acts. An actor that loads with its hands out comes through its own 3D
// slots, and every actor near her is looked at once when a game loads.

#include "Fade.h"
#include "Plugin.h"
#include "StreamRows.h"

namespace Plugin
{
	namespace
	{
		std::mutex              gDrawLock;
		std::vector<RE::FormID> gDrawQueue;              // gDrawLock
		std::atomic<bool>       gDrawsWatched{ false };  // the record route's: only it reads the queues
		// an actor's body came or went (any thread, often a loader thread): only these two words are written there
		std::atomic<bool> gBodiesMoved{ false };
		std::atomic<bool> gBodyLeft{ false };
		// a drawn actor whose body the game has not stored yet (a queued load) stays listed this many passes, as ArtLights' weapon waits
		constexpr int                       kNo3DPasses = 300;
		std::unordered_map<RE::FormID, int> gNo3D;      // the main thread's: passes waited for each one's body
		std::unordered_set<RE::FormID>      gDrawnIds;  // the main thread's
		std::vector<RE::Actor*>             gDrawn;     // this frame's, the main thread's
		bool                                gLookAround{ true };
		std::atomic<bool>                   gDrawWork{ false };  // a sink queued something since the last pass

		// a loading screen takes every light out of the scene's lists and a light of ours is not put back: kept, it lights nothing, and what it
		// lit keeps drawing it. So each is let go on the main thread and the passes make it again (Dynamic Wards' way). A sink only queues this
		void AfterLoadingScreen()
		{
			if (ReadShadowSystemAgain()) {
				ApplyGlobals();  // the Shadow rows' globals go to 0, so their plain twins show
			}
			DropArtLights();
			RenewGroundLights();
			DropHerShadow();       // her shadow carriers too: the next player update hangs new ones
			DropSheathedGlow();    // the Flame Thrall's glow while put away, hung again at the next player update
			DropBurningBanners();  // a loading screen took them out of the scene; a banner lights again at its next stage
			DropGroundWeapons(false);
		}

		// a menu closed: the shader mod's shadows may have been switched off and saved meanwhile. The lights it would now leave out are made
		// again as plain ones; the scene is as it was, so nothing else of ours goes
		void AfterMenu()
		{
			if (ShadowSystemSwitchedOff()) {
				ApplyGlobals();         // the Shadow rows' globals go to 0, so their plain twins show
				StreamRows::Refresh();  // a stream in the air gives its shadow light back for a plain one
				DropArtLights();
				DropHerShadow();
				DropSheathedGlow();
			}
		}

		// the shader mod's own window sends no event of the game as it closes: her next draw, cast or swing asks too. Any thread: only queued
		void AskShadows()
		{
			if (ShadowSystem()) {
				if (auto* tasks = SKSE::GetTaskInterface()) {
					tasks->AddTask([]() { LightKit::Guarded("her action", []() { AfterMenu(); }); });
				}
			}
		}

		class LoadingWatch final : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* a_event, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
			{
				LightKit::Guarded("loading watch", [a_event]() {
					if (a_event && !a_event->opening && std::string_view(a_event->menuName.c_str()) == RE::LoadingMenu::MENU_NAME) {
						if (auto* tasks = SKSE::GetTaskInterface()) {
							tasks->AddTask([]() { LightKit::Guarded("loading screen ended", []() { AfterLoadingScreen(); }); });
						}
					} else if (a_event && !a_event->opening) {
						AskShadows();
					}
				});
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		// may come from an animation thread: only the form id is handed on
		class Draws final : public RE::BSTEventSink<SKSE::ActionEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const SKSE::ActionEvent* a_event, RE::BSTEventSource<SKSE::ActionEvent>*) override
			{
				LightKit::Guarded("draw event", [a_event]() {
					using T = SKSE::ActionEvent::Type;
					const auto type = a_event && a_event->actor ? a_event->type.get() : T::kWeaponSwing;
					if (type == T::kBeginDraw || type == T::kEndDraw) {
						NoteWeaponLook();
						std::lock_guard lock(gDrawLock);
						gDrawQueue.push_back(a_event->actor->GetFormID());
						gDrawWork.store(true, std::memory_order_relaxed);
					}
				});
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		// A draw of any kind passes the actor's slot 0xA6 (DrawWeaponMagicHands, plugin coding 7a), and a spell's draw sends no SKSE draw event:
		// an NPC who draws only spells is noted here. She is always on the list. Any thread: only noted. Not on VR, whose slot is not read here
		struct MagicHands
		{
			static void thunk(RE::Character* a_this, bool a_draw)
			{
				func(a_this, a_draw);
				if (!a_draw) {
					return;
				}
				LightKit::Guarded("hands drawn", [a_this]() {
					NoteWeaponLook();
					std::lock_guard lock(gDrawLock);
					gDrawQueue.push_back(a_this->GetFormID());
					gDrawWork.store(true, std::memory_order_relaxed);
				});
			}
			static inline REL::Relocation<decltype(thunk)> func;
			static void                                    Install()
			{
				REL::Relocation<std::uintptr_t> vtbl{ RE::Character::VTABLE[0] };
				func = vtbl.write_vfunc(0xA6, thunk);
			}
		};

		// An actor's 3D in and out, at its own two slots: the game's load event names only a reference with a script or in an alias (read in
		// the 1.6.1170 exe). A queued load returns its body at the first on a loader thread and the game stores it later; a null at the
		// second is the body let go. These run on the game's loader and job threads inside its own 3D chain, so they only set a word: no
		// lock, no allocation, one null test of its body. The main thread takes the words once a frame (TakeBodyNotes)
		template <class T>
		struct Actor3D
		{
			static RE::NiAVObject* LoadThunk(T* a_this, bool a_backgroundLoading)
			{
				auto* root = load(a_this, a_backgroundLoading);
				if (root) {
					gBodiesMoved.store(true, std::memory_order_relaxed);
				}
				return root;
			}
			static void SetThunk(T* a_this, RE::NiAVObject* a_object, bool a_queue3DTasks)
			{
				const bool hadBody = a_this->Get3D() != nullptr;
				set(a_this, a_object, a_queue3DTasks);
				if constexpr (std::is_same_v<T, RE::PlayerCharacter>) {
					NoteSheathedGlow();  // the glow hangs on the old body's hand
				}
				// a load clears thousands of empty slots: nothing came and nothing went, so nothing is noted
				if (!a_object && !hadBody) {
					return;
				}
				if (!a_object) {
					gBodyLeft.store(true, std::memory_order_relaxed);
				}
				// release: the main thread that takes this sees gBodyLeft too
				gBodiesMoved.store(true, std::memory_order_release);
			}
			static inline REL::Relocation<decltype(LoadThunk)> load;
			static inline REL::Relocation<decltype(SetThunk)>  set;
			static void                                        Install()
			{
				REL::Relocation<std::uintptr_t> vtbl{ T::VTABLE[0] };
				load = vtbl.write_vfunc(0x6A, LoadThunk);
				set = vtbl.write_vfunc(0x6C, SetThunk);
			}
		};

		// what else changes which light a weapon in a hand wants. Only noted, any thread
		class HerActions final : public RE::BSTEventSink<SKSE::ActionEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const SKSE::ActionEvent* a_event, RE::BSTEventSource<SKSE::ActionEvent>*) override
			{
				if (a_event && a_event->actor && a_event->actor->GetFormID() == 0x14) {
					LightKit::Guarded("her action event", []() { AskShadows(); });
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		class WeaponChanges final :
			public RE::BSTEventSink<RE::TESEquipEvent>,
			public RE::BSTEventSink<SKSE::CameraEvent>,
			public RE::BSTEventSink<SKSE::NiNodeUpdateEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::TESEquipEvent*, RE::BSTEventSource<RE::TESEquipEvent>*) override
			{
				NoteWeaponLook();
				return RE::BSEventNotifyControl::kContinue;
			}
			RE::BSEventNotifyControl ProcessEvent(const SKSE::CameraEvent*, RE::BSTEventSource<SKSE::CameraEvent>*) override
			{
				NoteWeaponLook();
				return RE::BSEventNotifyControl::kContinue;
			}
			RE::BSEventNotifyControl ProcessEvent(const SKSE::NiNodeUpdateEvent*, RE::BSTEventSource<SKSE::NiNodeUpdateEvent>*) override
			{
				NoteWeaponLook();
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		[[nodiscard]] bool HandsDrawn(const RE::Actor* a_actor)
		{
			const auto* state = a_actor ? a_actor->AsActorState() : nullptr;
			return state && state->IsWeaponDrawn();
		}

		// a draw is noted as it starts (slot 0xA6, the draw event's begin): the hands are on their way out, not drawn yet
		[[nodiscard]] bool HandsComing(const RE::Actor* a_actor)
		{
			const auto* state = a_actor ? a_actor->AsActorState() : nullptr;
			const auto  weapon = state ? state->GetWeaponState() : RE::WEAPON_STATE::kSheathed;
			return weapon == RE::WEAPON_STATE::kWantToDraw || weapon == RE::WEAPON_STATE::kDrawing;
		}
	}

	// a save that did not load leaves the old game: what kPreLoadGame let go is made again, as after a loading screen, and every
	// pass that waits for the game's next event (the hands, the drawn weapons, a running flesh spell's lights) looks now (main thread)
	void RenewAfterFailedLoad()
	{
		AfterLoadingScreen();
		DropFleshRoots();
		NoteArtLook();
		NoteWeaponLook();
		RelightWards();  // a ward still up keeps its light
		Fade::WakeHands();
	}

	void WatchActors3D()
	{
		Actor3D<RE::Character>::Install();
		Actor3D<RE::PlayerCharacter>::Install();
		static LoadingWatch loading;
		if (auto* ui = RE::UI::GetSingleton()) {
			ui->AddEventSink<RE::MenuOpenCloseEvent>(&loading);
		}
		static HerActions hers;
		if (auto* actions = ShadowSystem() ? SKSE::GetActionEventSource() : nullptr) {
			actions->AddEventSink(&hers);
		}
	}

	void WatchDraws()
	{
		static Draws draws;
		auto*        actions = SKSE::GetActionEventSource();
		if (actions) {
			actions->AddEventSink(&draws);
		}
		static WeaponChanges changes;
		if (auto* events = RE::ScriptEventSourceHolder::GetSingleton()) {
			events->AddEventSink<RE::TESEquipEvent>(&changes);
		}
		if (auto* cameras = SKSE::GetCameraEventSource()) {
			cameras->AddEventSink(&changes);
		}
		if (auto* updates = SKSE::GetNiNodeUpdateEventSource()) {
			updates->AddEventSink(&changes);
		}
		if (!REL::Module::IsVR()) {
			MagicHands::Install();
		}
		gDrawsWatched.store(true, std::memory_order_relaxed);
		SKSE::log::info("events: weapon draws {}, spell draws {}", actions ? "watched" : "NOT watched", REL::Module::IsVR() ? "NOT watched (VR)" : "watched");
	}

	void RefreshDrawn()
	{
		// nothing queued and only she on the list, her hands read by whoever needs them
		if (!gLookAround && !gDrawWork.load(std::memory_order_relaxed) && gDrawnIds.empty() && gDrawn.size() == 1) {
			return;
		}
		const LightKit::Cost::Pass pass{ 17, "drawn hands (the record route's actors)" };
		// a body came or went (TakeBodyNotes): every near actor with hands out is listed; one that went is dropped below
		if (std::exchange(gLookAround, false)) {
			if (auto* lists = RE::ProcessLists::GetSingleton()) {
				for (auto* handles : { &lists->highActorHandles, &lists->middleHighActorHandles, &lists->middleLowActorHandles }) {
					for (auto& handle : *handles) {
						if (const auto actor = handle.get(); HandsDrawn(actor.get())) {
							gDrawnIds.insert(actor->GetFormID());
						}
					}
				}
			}
		}
		{
			std::lock_guard lock(gDrawLock);
			gDrawWork.store(false, std::memory_order_relaxed);
			gDrawnIds.insert(gDrawQueue.begin(), gDrawQueue.end());
			gDrawQueue.clear();
		}
		gDrawn.clear();
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (player) {
			gDrawn.push_back(player);
		}
		std::erase_if(gDrawnIds, [&](RE::FormID a_id) {
			auto* actor = RE::TESForm::LookupByID<RE::Actor>(a_id);
			// put away, gone or not an actor: looked at again when it draws or its body loads with the hands out (TakeBodyNotes). She needs no
			// place here: she is always on the list. Hands still coming out stay listed until they are drawn
			if (actor == player || (!HandsDrawn(actor) && !HandsComing(actor))) {
				gNo3D.erase(a_id);
				return true;
			}
			// its body not stored yet: kept a while (a queued load stores it later), then dropped until its body loads
			if (!actor->Is3DLoaded()) {
				if (++gNo3D[a_id] <= kNo3DPasses) {
					return false;
				}
				gNo3D.erase(a_id);
				return true;
			}
			gNo3D.erase(a_id);
			// a far actor stays listed and is looked at from the moment it comes near, as the passes always did
			const auto* process = actor->GetActorRuntimeData().currentProcess;
			if (process && process->InHighProcess() && HandsDrawn(actor)) {
				gDrawn.push_back(actor);
			}
			return false;
		});
	}

	const std::vector<RE::Actor*>& DrawnActors() { return gDrawn; }

	void TakeBodyNotes()
	{
		// each word taken on its own: a load's plain store may be the one gBodiesMoved shows, and it carries no gBodyLeft with it
		const bool moved = gBodiesMoved.exchange(false, std::memory_order_acquire);
		const bool left = gBodyLeft.load(std::memory_order_relaxed) && gBodyLeft.exchange(false, std::memory_order_acquire);
		if (!moved && !left) {
			return;
		}
		// on the main thread what the 3D slots once did on the game's loader threads: the fading hands look once, and the record route
		// lists who now has hands out
		Fade::WakeHands();
		if (left) {
			ForgetGoneCasters();
		}
		if (gDrawsWatched.load(std::memory_order_relaxed)) {
			NoteWeaponLook();
			gLookAround = true;
		}
	}

	void ForgetDrawn()
	{
		{
			std::lock_guard lock(gDrawLock);
			gDrawQueue.clear();
		}
		gDrawnIds.clear();
		gNo3D.clear();
		gDrawn.clear();
		gLookAround = true;
	}
}
