// LightKit - small helpers Illuminated, RELight - Spell Lighting NG and Illuminated - Creature Lighting NG use
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see the LICENSE file and the notice at the top of main.cpp.
//
// Each plugin carries its own copy of this file, kept byte for byte the master's in Tools\Shared Plugin Code\ by
// PC Runner\shared code sync.py. A change is made in the master and synced to every copy. Nothing here knows which mod it is in.
//
//   Relaxed      a value one thread writes and another reads, with nothing else depending on it
//   NewForm      a form made in memory by the game's own factory; IsCallAt, a call site's check before it is hooked
//   Isl          the two words Community Shaders' inverse-square lighting reads off a light
//   CloneLight   a new light for the scene, and AddToScene to register it (ReLight's method, Truman's permission)
//   TakeOff      a light of ours out of the scene again, the way that leaves no promoted shadow caster behind
//   FleshFx      which flesh spells wear FleshFX's look, and the color their lights then take
//   ArtColor     an art model's color off its effect shaders (an automatic hand light's third source)
//   Guarded      runs a hook's or a frame's own work and lets no exception out into the game
// The plain-number helpers (Lower, CutoffFor, PlainOf, ToScreen, KeyAt ...) are in LightMath.h, tested off the game.

#pragma once

#include "PCH.h"

#include "LightMath.h"
#include "Pulse.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <system_error>

namespace LightKit
{
	// What each per-frame pass costs on the main thread, in microseconds: a pass wraps itself in one Cost::Scope with a fixed slot
	// and name, devbench reads Cost::Slots(); about the last 20 frames as the average, the worst since the last Reset (a load)
	namespace Cost
	{
		inline constexpr std::size_t kSlots = 24;

		struct Slot
		{
			std::atomic<const char*>   name{ nullptr };
			std::atomic<float>         usAvg{ 0.0f };
			std::atomic<float>         usMax{ 0.0f };
			std::atomic<std::uint32_t> calls{ 0 };  // runs since the last Reset: the idle proof wants 0 new ones with nothing lit
		};

		[[nodiscard]] inline std::array<Slot, kSlots>& Slots()
		{
			static std::array<Slot, kSlots> slots{};
			return slots;
		}

		inline void Note(std::size_t a_slot, const char* a_name, float a_us)
		{
			if (a_slot >= kSlots) {
				return;
			}
			auto&       s = Slots()[a_slot];
			const float avg = s.usAvg.load(std::memory_order_relaxed);
			s.calls.fetch_add(1, std::memory_order_relaxed);
			s.name.store(a_name, std::memory_order_relaxed);
			s.usAvg.store(avg <= 0.0f ? a_us : avg + (a_us - avg) * 0.05f, std::memory_order_relaxed);
			if (a_us > s.usMax.load(std::memory_order_relaxed)) {
				s.usMax.store(a_us, std::memory_order_relaxed);
			}
		}

		inline void Reset()
		{
			for (auto& s : Slots()) {
				s.usAvg.store(0.0f, std::memory_order_relaxed);
				s.usMax.store(0.0f, std::memory_order_relaxed);
				s.calls.store(0, std::memory_order_relaxed);
			}
		}

		// times its own lifetime into one slot
		class Scope
		{
		public:
			Scope(std::size_t a_slot, const char* a_name) noexcept : slot(a_slot), name(a_name), start(std::chrono::steady_clock::now()) {}
			~Scope() { Note(slot, name, std::chrono::duration<float, std::micro>(std::chrono::steady_clock::now() - start).count()); }
			Scope(const Scope&) = delete;
			Scope& operator=(const Scope&) = delete;

		private:
			std::size_t                           slot{ 0 };
			const char*                           name{ nullptr };
			std::chrono::steady_clock::time_point start{};
		};

		inline float gFrameUs = 0.0f;  // main thread: this frame's passes so far

		// a per-frame pass of ours, started after its own early return: with nothing to do it reads no clock and counts no call. Main thread only
		class Pass
		{
		public:
			Pass(std::size_t a_slot, const char* a_name) noexcept : slot(a_slot), name(a_name), start(std::chrono::steady_clock::now()) {}
			~Pass()
			{
				const float us = std::chrono::duration<float, std::micro>(std::chrono::steady_clock::now() - start).count();
				Note(slot, name, us);
				gFrameUs += us;
			}
			Pass(const Pass&) = delete;
			Pass& operator=(const Pass&) = delete;

		private:
			std::size_t                           slot{ 0 };
			const char*                           name{ nullptr };
			std::chrono::steady_clock::time_point start{};
		};

		// slot 0, on a frame a pass ran: what all of them cost that frame
		inline void FrameEnd()
		{
			if (gFrameUs > 0.0f) {
				Note(0, "player update, all of ours", gFrameUs);
				gFrameUs = 0.0f;
			}
		}
	}

	// A value read and written on different threads (the menu's render thread, the main thread, the game's loader threads)
	// with no other value depending on it: relaxed atomic loads and stores. Copyable, so it can live in a vector that is
	// built once at load.
	template <class T>
	class Relaxed
	{
	public:
		Relaxed(T a_value = T{}) noexcept : value(a_value) {}  // NOLINT(google-explicit-constructor): a drop-in for a plain T
		Relaxed(const Relaxed& a_other) noexcept : value(a_other.load()) {}
		Relaxed& operator=(const Relaxed& a_other) noexcept
		{
			store(a_other.load());
			return *this;
		}
		Relaxed& operator=(T a_value) noexcept
		{
			store(a_value);
			return *this;
		}
		Relaxed& operator++() noexcept
		{
			value.fetch_add(1, std::memory_order_relaxed);
			return *this;
		}
		// (no move of its own: a move copies, which is what a vector built at load needs)

						operator T() const noexcept { return load(); }  // NOLINT(google-explicit-constructor)
		[[nodiscard]] T load() const noexcept { return value.load(std::memory_order_relaxed); }
		void            store(T a_value) noexcept { value.store(a_value, std::memory_order_relaxed); }

	private:
		std::atomic<T> value;
	};

	// A new form of type T, made in memory by the game's own factory: it never reaches a save, and the game owns it for the
	// session (nothing frees it). nullptr when the game could not make one. Create() is not const, so neither is the factory.
	template <class T>
	[[nodiscard]] T* NewForm()
	{
		auto* factory = RE::IFormFactory::GetConcreteFormFactoryByType<T>();
		return factory ? factory->Create() : nullptr;
	}

	// Another mod's dimmer on a light - Baked Goods dims the game's casting light with one, two linear keys: the share of full it
	// holds now (LightMath.h DimmerShare), 1 with none. A dimmer of another shape (the light's own model) is left alone, as Baked
	// Goods leaves it. One read when the light carries no controller (nearly every light)
	[[nodiscard]] inline float ForeignDimShare(const RE::NiLight* a_light)
	{
		if (!a_light || !a_light->controllers) {
			return 1.0f;
		}
		static REL::Relocation<const RE::NiRTTI*> rtti{ RE::NiRTTI_NiLightDimmerController };
		auto*                                     ctrl = static_cast<RE::NiInterpController*>(a_light->GetController(rtti.get()));
		auto*                                     interp = ctrl ? netimmerse_cast<RE::NiFloatInterpolator*>(ctrl->GetInterpolator(0)) : nullptr;
		auto*                                     data = interp ? interp->floatData.get() : nullptr;
		if (!data || !data->keys || data->numKeys != 2 || data->type != RE::NiFloatData::KeyType::kLink) {
			return 1.0f;
		}
		auto* const k0 = data->keys->GetKeyAt(0, data->keySize);
		auto* const k1 = data->keys->GetKeyAt(1, data->keySize);
		if (!k0 || !k1) {
			return 1.0f;
		}
		// Start marks a fresh run with lastTime at the lowest float; its run time is summed afresh only at the next update
		const bool fresh = ctrl->lastTime < -1.0e30f;
		return DimmerShare(k0->GetTime(), k0->GetValue(), k1->GetTime(), k1->GetValue(), ctrl->weightedLastTime, fresh);
	}

	// Every form of type T the game loaded, or an empty list when the data handler is not there (never a null read)
	template <class T>
	[[nodiscard]] RE::BSTArray<T*>& FormsOf()
	{
		static RE::BSTArray<T*> none;
		auto*                   dh = RE::TESDataHandler::GetSingleton();
		return dh ? dh->GetFormArray<T>() : none;
	}

	// the game's own files and the Creation Club's (named cc, three letters, SSE and a number: ccBGSSSE001-Fish.esm)
	[[nodiscard]] inline bool GameFile(const RE::TESFile* a_file)
	{
		constexpr std::array<std::string_view, 5> kGame{ "Skyrim.esm", "Update.esm", "Dawnguard.esm", "HearthFires.esm", "Dragonborn.esm" };
		const std::string_view                    name = a_file ? a_file->GetFilename() : std::string_view{};
		const bool                                club = name.size() > 11 && SameText(name.substr(0, 2), "cc") && SameText(name.substr(5, 3), "SSE") &&
		                                                 std::ranges::all_of(name.substr(8, 3), [](char a_c) { return a_c >= '0' && a_c <= '9'; });
		return club || std::ranges::any_of(kGame, [name](std::string_view a_name) { return SameText(a_name, name); });
	}

	// A 5-byte relative call (opcode E8) is at a_address - checked before a call site inside a game function is wrapped. A site
	// rewritten into anything but a call is left alone and the caller says so in the log; a call another plugin pointed at its own
	// code is still a call, and write_call chains to it (its target is the original our thunk calls), so both run.
	[[nodiscard]] inline bool IsCallAt(std::uintptr_t a_address) noexcept
	{
		std::uint8_t opcode = 0;
		std::memcpy(&opcode, reinterpret_cast<const void*>(a_address), sizeof(opcode));
		return opcode == 0xE8;
	}

	// that call goes to a_function, or to another plugin's hook of it (code outside the game's own, which write_call chains to); a call
	// to anything else of the game's is not the one that was read
	[[nodiscard]] inline bool IsCallTo(std::uintptr_t a_address, std::uintptr_t a_function) noexcept
	{
		if (!IsCallAt(a_address)) {
			return false;
		}
		std::int32_t rel = 0;
		std::memcpy(&rel, reinterpret_cast<const void*>(a_address + 1), sizeof(rel));
		const auto to = a_address + 5 + static_cast<std::uintptr_t>(static_cast<std::intptr_t>(rel));
		const auto text = REL::Module::get().segment(REL::Segment::textx);
		return to == a_function || to < text.address() || to >= text.address() + text.size();
	}

	namespace Detail
	{
		// a shape under it the game draws: nothing culled on the way, and a particle system only while it holds live particles. A
		// model deeper than the search's bound is not searched to its end: counted as drawn, so a search cut short never puts a light out
		[[nodiscard]] inline bool ShapeDraws(RE::NiAVObject* a_object, std::size_t a_depth)
		{
			if (!a_object || a_object->GetAppCulled()) {
				return false;
			}
			if (auto* particles = a_object->AsParticlesGeom()) {
				const auto& data = particles->GetParticlesRuntimeData().particleData;
				return data && data->GetActiveVertexCount() > 0;
			}
			auto* node = a_object->AsNode();
			if (!node) {
				return a_object->AsGeometry() != nullptr;
			}
			// the bound cuts only a descent: the object at it was judged above like any other
			if (a_depth >= 32) {
				return true;
			}
			for (const auto& child : node->GetChildren()) {
				if (ShapeDraws(child.get(), a_depth + 1)) {
					return true;
				}
			}
			return false;
		}
	}

	// The game shows something of an art's 3D now: no node above it culled, and a shape of it drawn. A casting graph's idle
	// sequence stops an art's emitters with nothing culled (the Flame Thrall's ritual body art with her hands down), so the
	// root's flags alone say nothing.
	[[nodiscard]] inline bool ArtSeen(RE::NiAVObject* a_3d)
	{
		if (!a_3d || a_3d->GetAppCulled()) {
			return false;
		}
		std::size_t depth = 0;
		const auto* up = a_3d->parent;
		// a chain past the bound (deeper than any skeleton, or a broken one) is counted as shown, as ShapeDraws counts a cut search:
		// a look cut short never puts a light out
		for (; up && depth < 256; up = up->parent, ++depth) {
			if (up->GetAppCulled()) {
				return false;
			}
		}
		if (up) {
			return true;
		}
		return Detail::ShapeDraws(a_3d, 0);
	}

	// Community Shaders' inverse-square flag on a light RECORD (TESObjectLIGH): its falloff is then the cutoff
	inline constexpr std::uint32_t kRecordInverseSquare = 1u << 14;
	// the same record's Linear flag: its color is used as it is (Isl::kLinear on the light made from it)
	inline constexpr std::uint32_t kRecordLinear = 1u << 15;
	inline constexpr RE::NiPoint3  kHandPoint{ 0.0f, -40.0f, 0.0f };  // a hand light out of the palm, in the magic node's frame: in it the fingers throw long shadows

	// some casting animations hold a hand against her chest, and her own body then shadows its light out: a hand light nearer
	// her body's middle line than this is pushed level out to it
	inline constexpr float kBodyClear = 22.0f;

	// a hand light's place kept out of her torso; the middle line runs from the pelvis to the neck of her third-person body
	[[nodiscard]] inline RE::NiPoint3 OutOfBody(RE::NiAVObject* a_body, const RE::NiPoint3& a_point)
	{
		static const RE::BSFixedString pelvisName{ "NPC Pelvis [Pelv]" };
		static const RE::BSFixedString neckName{ "NPC Neck [Neck]" };
		const auto*                    pelvis = a_body ? a_body->GetObjectByName(pelvisName) : nullptr;
		const auto*                    neck = a_body ? a_body->GetObjectByName(neckName) : nullptr;
		if (!pelvis || !neck) {
			return a_point;
		}
		const auto& low = pelvis->world.translate;
		const auto& high = neck->world.translate;
		if (high.z <= low.z || a_point.z < low.z || a_point.z > high.z) {
			return a_point;
		}
		const RE::NiPoint3 axis = low + (high - low) * ((a_point.z - low.z) / (high.z - low.z));
		float              dx = a_point.x - axis.x;
		float              dy = a_point.y - axis.y;
		const float        away = std::sqrt(dx * dx + dy * dy);
		if (away >= kBodyClear) {
			return a_point;
		}
		if (away < 0.5f) {
			// on the line itself: out in front of her
			const auto& r = a_body->world.rotate;
			dx = r.entry[0][1];
			dy = r.entry[1][1];
			const float length = std::sqrt(dx * dx + dy * dy);
			if (length < 0.001f) {
				return a_point;
			}
			dx /= length;
			dy /= length;
		} else {
			dx /= away;
			dy /= away;
		}
		return { axis.x + dx * kBodyClear, axis.y + dy * kBodyClear, a_point.z };
	}

	// Community Shaders' inverse-square lighting reads a flag and the cutoff from the first eight bytes of a light's runtime
	// data (its ambient color's red and green, as the game lays them out); without Community Shaders those words are plain
	// ambient color. They are read and written as bytes (memcpy), never through a pointer of another type, and always AFTER
	// SetLightAttenuation, which writes the same two words.
	namespace Isl
	{
		[[nodiscard]] inline std::array<std::uint32_t, 2> Read(RE::NiLight* a_light) noexcept
		{
			std::array<std::uint32_t, 2> w{};
			std::memcpy(w.data(), reinterpret_cast<const std::byte*>(&a_light->GetLightRuntimeData()), sizeof(w));
			return w;
		}
		inline void Write(RE::NiLight* a_light, const std::array<std::uint32_t, 2>& a_words) noexcept
		{
			std::memcpy(reinterpret_cast<std::byte*>(&a_light->GetLightRuntimeData()), a_words.data(), sizeof(a_words));
		}
		[[nodiscard]] inline bool On(RE::NiLight* a_light) noexcept { return (Read(a_light)[0] & kFlag) != 0; }
		inline void               SetOn(RE::NiLight* a_light) noexcept
		{
			auto w = Read(a_light);
			w[0] |= kFlag;
			Write(a_light, w);
		}
		[[nodiscard]] inline float Cutoff(RE::NiLight* a_light) noexcept { return std::bit_cast<float>(Read(a_light)[1]); }
		inline void                SetCutoff(RE::NiLight* a_light, float a_cutoff, float a_lowest = kLowestCutoff,
			float a_highest = kHighestCutoff) noexcept
		{
			auto w = Read(a_light);
			w[1] = std::bit_cast<std::uint32_t>(std::clamp(a_cutoff, a_lowest, a_highest));
			Write(a_light, w);
		}
		// a light of our OWN (cloned, never made by the game's GenDynamic, so Community Shaders set none of its words), after
		// SetLightAttenuation: the flag word written whole - Initialised, as Light Limit Fix marks every light it makes, and
		// InverseSquare (the attenuation's float left there could read as Disabled: RELight 2.1's Bottled Shaders report) - and
		// the third word, Community Shaders' light-record id (a clone carries 1.0f there, which it would look up as a form),
		// cleared. Then SetCutoff. (Dynamic Wards' review, 2026-10-14; Open Shaders' LightLimitFix.cpp / PointLightFlags.h)
		inline void SetOwn(RE::NiLight* a_light) noexcept
		{
			Write(a_light, { kFlag | kInitialised | kLinear, 0u });
			a_light->GetLightRuntimeData().ambient.blue = 0.0f;
		}
		// the same light where Community Shaders draws every light linear: Light Limit Fix still reads the flag word, so it is
		// Initialised and Linear alone, no cutoff and no record id - an ambient color there would read as flags (Dynamic Wards' LlfWords)
		inline void SetOwnLinear(RE::NiLight* a_light) noexcept
		{
			Write(a_light, { kInitialised | kLinear, 0u });
			a_light->GetLightRuntimeData().ambient.blue = 0.0f;
		}
	}

	// THE TURN (one turn-taking rule for every light write): every pass that writes a light's
	// fields does it inside a turn, so a game thread and the main thread never write one light at the same moment. Its order:
	// the dim locks, then the fading module's, then the turn, then the small list locks (the handshakes, the flicker
	// list). Inside a turn nothing waits on a game lock, and nothing after it asks for it or for an earlier lock - a turn can
	// never close a freeze. Recursive: a writer may call another inside its own turn.
	[[nodiscard]] inline std::unique_lock<std::recursive_mutex> Turn()
	{
		static std::recursive_mutex turn;
		return std::unique_lock<std::recursive_mutex>{ turn };
	}

	// Runs a_work and lets no exception out: inside a hook, a game callback or per-frame code one would end the game (his C++
	// rule). The first failure at each place is logged, later ones there are skipped quietly. One flag per call site - each
	// a_work is a lambda of its own type, so each call site has its own instance of this function.
	template <class F>
	inline void Guarded(const char* a_where, F&& a_work) noexcept
	{
		static std::atomic<bool> told{ false };
		// the log line itself can throw (low memory, the very case that threw), and a throw out of this noexcept function ends the
		// game: each line is guarded too
		try {
			std::forward<F>(a_work)();
		} catch (const std::exception& e) {
			if (!told.exchange(true)) {
				try {
					SKSE::log::error("{}: stopped by an error ({}); later ones here are skipped quietly", a_where, e.what());
				} catch (...) {
				}
			}
		} catch (...) {
			if (!told.exchange(true)) {
				try {
					SKSE::log::error("{}: stopped by an unknown error; later ones here are skipped quietly", a_where);
				} catch (...) {
				}
			}
		}
	}

	// An SKSE Menu Framework page or HUD element, registered as GuardedDraw<Draw>: it is drawn inside that DLL on the render
	// thread, where no exception of ours may land (each instance's lambda is its own type, so each page has its own flag)
	template <void (*Draw)()>
	void __stdcall GuardedDraw() noexcept
	{
		Guarded("menu draw", [] { Draw(); });
	}

	// A new light for the scene, cloned from one master light made once: ReLight found that a freshly made light, attached
	// straight away, crashes. nullptr when the game could not make one. Main thread.
	[[nodiscard]] inline RE::NiPointLight* CloneLight()
	{
		static RE::NiPointer<RE::NiPointLight> master;
		if (!master) {
			const RE::NiPointer<RE::NiPointLight> fresh(RE::NiPointLight::Create());  // let go once cloned
			auto*                                 clone = fresh ? netimmerse_cast<RE::NiPointLight*>(fresh->Clone()) : nullptr;
			if (!clone) {
				return nullptr;
			}
			master.reset(clone);
		}
		return netimmerse_cast<RE::NiPointLight*>(master->Clone());
	}

	// the game's shadow scene node, which every light of ours is registered with (none before the world is up)
	[[nodiscard]] inline RE::ShadowSceneNode* Scene() { return RE::BSShaderManager::State::GetSingleton().shadowSceneNode[0]; }

	// The shadow lights of ours, each with the place it was last filed under the rooms round it (Look). In a turn
	namespace Rooms
	{
		struct Filed
		{
			const RE::BSLight* light{ nullptr };  // compared only
			RE::NiPoint3       at{};
			bool               filed{ false };  // false: it did not shine when its turn came, so it lies under no room yet
		};
		inline constexpr std::size_t kMost = 256;  // past it the oldest goes: one that left the scene by another road is never let go of here
		// its whole room is taken as the DLL loads: a push that throws would lose a light the scene already holds
		inline std::vector<Filed> gFiled = [] {
			std::vector<Filed> room;
			room.reserve(kMost);
			return room;
		}();
		inline std::atomic<bool> gAny{ false };
		inline constexpr float   kStep = 64.0f;

		// the game files no hidden light and none below this fade (Signatures 106342)
		[[nodiscard]] inline bool Files(RE::NiLight* a_light) { return a_light && !a_light->GetAppCulled() && a_light->GetLightRuntimeData().fade >= 0.05f; }

		inline void Forget(const RE::BSLight* a_light)
		{
			const auto turn = Turn();
			std::erase_if(gFiled, [a_light](const Filed& a_one) { return a_one.light == a_light; });
			gAny.store(!gFiled.empty(), std::memory_order_relaxed);
		}

		inline void Keep(const RE::BSLight* a_light, const RE::NiPoint3& a_at)
		{
			const auto turn = Turn();
			Forget(a_light);
			if (gFiled.size() >= kMost) {
				gFiled.erase(gFiled.begin());
			}
			gFiled.push_back({ .light = a_light, .at = a_at, .filed = Files(a_light->light.get()) });
			gAny.store(true, std::memory_order_relaxed);
		}

		// one kept here was filed again, at that place; a_filed false: it no longer shone when its turn came
		inline void Refiled(const RE::BSLight* a_light, const RE::NiPoint3& a_at, bool a_filed)
		{
			const auto turn = Turn();
			if (const auto it = std::ranges::find(gFiled, a_light, &Filed::light); it != gFiled.end()) {
				it->at = a_at;
				it->filed = a_filed;
			}
		}
	}

	// Registers a light already attached under a node and updated once: a dynamic light, as ReLight registers its own. a_shadow:
	// an omni shadow caster, added as the game's GenDynamic adds a light
	// record with the omni shadow flag (her hand and staff shadow carriers, HandMerge.h; RELight's Candlelight with the Bottled
	// Shaders shadow download). a_portalStrict false: a row that lets its light through portals. nullptr when the scene refused
	// it - the caller then detaches it. Main thread.
	[[nodiscard]] inline RE::BSLight* AddToScene(RE::ShadowSceneNode* a_scene, RE::NiPointLight* a_light, float a_falloff = 1.0f,
		bool a_portalStrict = true, bool a_shadow = false)
	{
		RE::ShadowSceneNode::LIGHT_CREATE_PARAMS params{};
		params.dynamic = true;
		params.shadowLight = a_shadow;
		params.portalStrict = a_portalStrict;
		params.affectLand = true;
		params.affectWater = true;
		params.neverFades = true;
		// in radians, read only for a shadow light (AddLight, Signatures 106326): two pi, so a shadow caster sees all round
		params.fov = 6.2831855f;
		params.falloff = a_falloff;
		params.nearDistance = 5.0f;
		params.depthBias = 1.0f;
		params.sceneGraphIndex = 0;
		params.restrictedNode = nullptr;
		params.lensFlareData = nullptr;
		auto* bs = a_scene && a_light ? a_scene->AddLight(a_light, params) : nullptr;
		if (bs && a_shadow) {
			Rooms::Keep(bs, a_light->world.translate);
		}
		return bs;
	}

	// A new light hung under a_parent, updated once (its world place now, not when the parent next updates) and registered
	// (AddToScene); nullptr when the scene refused it, which then takes it off again - freed as Hang returns. Main thread.
	[[nodiscard]] inline RE::BSLight* Hang(RE::NiNode* a_parent, RE::NiPointLight* a_light, RE::ShadowSceneNode* a_scene, float a_falloff = 1.0f,
		bool a_portalStrict = true, bool a_shadow = false)
	{
		const RE::NiPointer<RE::NiPointLight> hold(a_light);  // first, so a light with no scene to go to is freed as well
		if (!a_parent || !a_light || !a_scene) {
			return nullptr;
		}
		a_parent->AttachChild(a_light, true);
		RE::NiUpdateData update{};
		a_light->Update(update);
		auto* bs = AddToScene(a_scene, a_light, a_falloff, a_portalStrict, a_shadow);
		if (!bs) {
			a_parent->DetachChild(a_light);
		}
		return bs;
	}

	// Off the scene by its NiLight, the engine's own removal: a light Open Shaders' Promote made a shadow caster stays when removed
	// by its BSLight. One still in the add queue, which the lookup by NiLight does not search, goes by its BSLight. Main thread. The
	// scene's light-queue lock is held over the look and the removal: every writer of the scene's lists takes it first (AddLight, the
	// light pass, the queue processing - Signatures 106326 +0x94, 106335 +0x29, 106336), it is reentrant, so the removal takes it again
	// on this thread, and no other thread moves the light from the queue into a list between the two
	inline void TakeOff(RE::ShadowSceneNode* a_scene, const RE::NiPointer<RE::BSLight>& a_bs)
	{
		if (!a_scene || !a_bs) {
			return;
		}
		Rooms::Forget(a_bs.get());
		auto&                     data = a_scene->GetRuntimeData();
		const RE::BSSpinLockGuard guard(data.lightQueueLock);
		const auto                is = [&](const auto& a_one) { return a_one.get() == a_bs.get(); };
		// new or filed again, and not looked at yet: the game may empty its removal queue alone (106336, a body's 3D or equipment
		// changing), and an entry left in the add queue would then bring the light back with no owner
		for (auto it = std::ranges::find_if(data.lightQueueAdd, is); it != data.lightQueueAdd.end(); it = std::ranges::find_if(data.lightQueueAdd, is)) {
			data.lightQueueAdd.erase(it);
		}
		if (std::ranges::any_of(data.lightQueueRemove, is)) {
			return;
		}
		const bool active = std::ranges::any_of(data.activeLights, is) || std::ranges::any_of(data.activeShadowLights, is);
		if (auto* light = a_bs->light.get(); light && active) {
			a_scene->RemoveLight(light);
		} else {
			a_scene->RemoveLight(a_bs);
		}
	}

	// a light held by the scene, found by its address alone: any thread. A pointer to it read off something another thread may be letting
	// go of is only compared; the scene's own hold is copied under the lock its lists change under. Null: the scene has no such light
	[[nodiscard]] inline RE::NiPointer<RE::BSLight> HeldByScene(const RE::BSLight* a_light)
	{
		RE::NiPointer<RE::BSLight> held;
		auto*                      scene = a_light ? Scene() : nullptr;
		if (scene) {
			auto&                     data = scene->GetRuntimeData();
			const RE::BSSpinLockGuard guard(data.lightQueueLock);
			const auto                look = [&](const auto& a_list) {
				const auto it = std::ranges::find_if(a_list, [&](const auto& a_one) { return static_cast<const RE::BSLight*>(a_one.get()) == a_light; });
				if (!held && it != a_list.end()) {
					held.reset(it->get());
				}
			};
			look(data.activeLights);
			look(data.activeShadowLights);
			look(data.lightQueueAdd);
		}
		return held;
	}

	// Filed under the rooms round it: the game files a shadow light only as it is added or picked, never while it is hidden, and picks
	// only one filed under a room in view, so one shown or moved without this stays dark in a cell with rooms. Put in the scene's add
	// queue once more it is not added twice: the light pass finds it in its list and files it anew (Signatures 106335 +0x101). From a
	// task of its own, outside every lock of ours a caller may hold; the queue takes its own lock on any thread
	inline void FileAgain(RE::NiLight* a_light)
	{
		const auto* tasks = a_light ? SKSE::GetTaskInterface() : nullptr;
		if (!tasks) {
			return;
		}
		tasks->AddTask([shown = RE::NiPointer<RE::NiLight>(a_light)]() {
			Guarded("a light's rooms", [&shown]() {
				auto* scene = Scene();
				if (!scene) {
					return;
				}
				const auto         at = shown->world.translate;
				const bool         files = Rooms::Files(shown.get());
				const RE::BSLight* asked = nullptr;  // compared only
				{
					auto&                     data = scene->GetRuntimeData();
					const RE::BSSpinLockGuard guard(data.lightQueueLock);
					const auto                it = std::ranges::find_if(data.activeShadowLights, [&shown](const auto& a_one) { return a_one && a_one->light.get() == shown.get(); });
					// one taken off since stays in the list until the game empties its removal queue: filed now, it would come back with no owner
					const auto going = [&](const auto& a_one) { return a_one.get() == it->get(); };
					// one Open Shaders has turned plain answers no: before its 2.28.0 the light pass would add it to the plain lights as well, and
					// Open Shaders enables such a light itself
					if (it != data.activeShadowLights.end() && (*it)->IsShadowLight() && std::ranges::none_of(data.lightQueueRemove, going)) {
						if (files) {
							scene->AddLight(it->get());
						}
						asked = it->get();
					}
				}
				// after the queue's lock: the turn is never asked for inside it
				if (asked) {
					Rooms::Refiled(asked, at, files);
				}
			});
		});
	}

	inline void ShowAgain(RE::NiLight* a_light)
	{
		if (a_light && a_light->GetAppCulled()) {
			a_light->SetAppCulled(false);
			FileAgain(a_light);
		}
	}

	namespace Rooms
	{
		// at the game's camera call on a shadow light (BSShadowLight::UpdateCamera, asked of every one each frame, a refused one too): a
		// light of ours on something that walks is filed again a step from where it was. Nothing in the game says that a light left a room
		inline void Look(const RE::BSLight* a_light)
		{
			if (!gAny.load(std::memory_order_relaxed)) {
				return;
			}
			Guarded("a walking light's rooms", [a_light]() {
				RE::NiPointer<RE::NiLight> moved;
				{
					const auto turn = Turn();
					const auto it = std::ranges::find(gFiled, a_light, &Filed::light);
					if (it == gFiled.end() || !Files(a_light->light.get()) || (it->filed && a_light->light->world.translate.GetSquaredDistance(it->at) < kStep * kStep)) {
						return;
					}
					it->at = a_light->light->world.translate;  // asked for once a step; the task sets the place it files it at
					it->filed = true;
					moved = a_light->light;
				}
				FileAgain(moved.get());
			});
		}
	}

	// the ambient a light of ours wears off Community Shaders: a tenth of its color (RE::Light's rule, Truman)
	[[nodiscard]] inline RE::NiColor Tenth(const RE::NiColor& a_color) { return { a_color.red * 0.1f, a_color.green * 0.1f, a_color.blue * 0.1f }; }

	// FleshFX (LightMath.h kFleshLooks): which flesh spells wear its look in this load order. Find() runs once at data load, on
	// the main thread, before any light is drawn; HueOf and Shown only read after it, from any thread.
	namespace FleshFx
	{
		inline constexpr std::string_view kPlugin = "FleshFX.esp";

		[[nodiscard]] inline std::unordered_map<RE::FormID, RE::NiColor>& Hues()
		{
			static std::unordered_map<RE::FormID, RE::NiColor> hues;  // shader -> its dim color under FleshFX
			return hues;
		}

		// the five flesh shaders this load order has, FleshFX or not (Find() fills it; Illuminated's record route lights them all)
		[[nodiscard]] inline std::vector<std::pair<const RE::TESEffectShader*, const FleshLook*>>& Resolved()
		{
			static std::vector<std::pair<const RE::TESEffectShader*, const FleshLook*>> resolved;
			return resolved;
		}

		// A flesh shader wears FleshFX's look when FleshFX.esp is loaded and its record of that shader is the one that wins (it
		// blackens the rim and lays its own textures on the skin). A shader a later plugin wins keeps its light's own color.
		// Returns how many of the five wear the look; every answer is logged.
		inline std::size_t Find()
		{
			auto& hues = Hues();
			auto& resolved = Resolved();
			hues.clear();
			resolved.clear();
			auto* dh = RE::TESDataHandler::GetSingleton();
			for (const auto& look : kFleshLooks) {
				if (const auto* found = dh ? dh->LookupForm<RE::TESEffectShader>(look.skyrimFormID, "Skyrim.esm") : nullptr) {
					resolved.emplace_back(found, &look);
				} else {
					SKSE::log::warn("FleshFX: {} (Skyrim.esm {:06X}) is not in this load order", look.editorID, look.skyrimFormID);
				}
			}
			if (!dh || !(dh->LookupLoadedModByName(kPlugin) || dh->LookupLoadedLightModByName(kPlugin))) {
				SKSE::log::info("FleshFX: {} is not loaded - the flesh spells' lights keep their own colors", kPlugin);
				return 0;
			}
			for (const auto& [shader, lookOf] : resolved) {
				const auto& look = *lookOf;
				// FleshFX's look wins when the LAST file that changes the shader (the winning record) is FleshFX.esp or a patch made
				// for it (FleshFX.esp is one of its masters - e.g. a Mysticism FleshFX patch keeps FleshFX's look); the rim color is
				// only logged - measured 2026-10-12 23:11, the loaded edge color read non-zero in game while the winning record's
				// colors are all 0 (houseCARL), so it cannot decide this
				const auto* files = shader->sourceFiles.array;
				const auto* last = files && !files->empty() ? files->back() : nullptr;
				// case-blind, as the data handler's own lookup above is (a load order may store "fleshfx.esp")
				const auto isFleshFx = [](const RE::TESFile* a_file) { return a_file && SameText(a_file->GetFilename(), kPlugin); };
				const bool edited = files && std::ranges::any_of(*files, isFleshFx);
				bool       wins = isFleshFx(last);
				// a patch counts only when FleshFX itself edits this shader too: FleshFX.esp as a master for some other record is no proof
				for (std::uint32_t i = 0; !wins && edited && last && last->masterPtrs && i < last->masterCount; ++i) {
					wins = isFleshFx(last->masterPtrs[i]);
				}
				const auto& rim = shader->data.edgeEffectColor;
				if (!wins) {
					SKSE::log::info("FleshFX: {} keeps its light's own color ({}; rim {},{},{})", look.editorID,
						edited ? "a later plugin wins it" : "FleshFX does not edit it", rim.red, rim.green, rim.blue);
					continue;
				}
				hues.insert_or_assign(shader->GetFormID(), RE::NiColor{ look.rgb[0] / 255.0f, look.rgb[1] / 255.0f, look.rgb[2] / 255.0f });
				SKSE::log::info("FleshFX: {} wears FleshFX's look ({}) - its light is drawn in {},{},{} (rim as loaded {},{},{})",
					look.editorID, last->GetFilename(), look.rgb[0], look.rgb[1], look.rgb[2], rim.red, rim.green, rim.blue);
			}
			return hues.size();
		}

		// the dim color a light on this shader takes, or nullptr (not a flesh shader, or FleshFX's look does not win on it)
		[[nodiscard]] inline const RE::NiColor* HueOf(const RE::TESEffectShader* a_shader)
		{
			const auto& hues = Hues();
			if (hues.empty() || !a_shader) {
				return nullptr;
			}
			const auto it = hues.find(a_shader->GetFormID());
			return it != hues.end() ? &it->second : nullptr;
		}

		// what such a light shows: the hue at the strength the light carries now (LightMath.h AtStrengthOf)
		[[nodiscard]] inline RE::NiColor Shown(const RE::NiColor& a_hue, const RE::NiColor& a_now) noexcept
		{
			const auto c = AtStrengthOf({ a_hue.red, a_hue.green, a_hue.blue }, { a_now.red, a_now.green, a_now.blue });
			return { c[0], c[1], c[2] };
		}
	}

	// An art model's color off the emissive colors of its effect shaders (LightMath.h ChromaMean), for an automatic hand light
	// whose spell has no light of its own and fires no lit projectile. The model is read through the
	// game's own model loader, once per model for the session, and only while a_load is true (the data load): later callers may
	// hold a lock a game thread waits on, so they get only what was read before. Main thread only. Not on VR: kept SE / AE
	// only, untested there - the loader itself resolves on VR (id 74040 is in the VR Address Library).
	[[nodiscard]] inline std::optional<RE::Color> ArtColor(const char* a_model, bool a_load = true)
	{
		static std::unordered_map<std::string, std::optional<RE::Color>> read;  // model -> its color, or none
		if (REL::Module::IsVR() || !a_model || !*a_model) {
			return std::nullopt;
		}
		if (!a_load) {
			const auto known = read.find(Lower(a_model));
			return known != read.end() ? known->second : std::nullopt;
		}
		auto key = Lower(a_model);
		if (const auto known = read.find(key); known != read.end()) {
			return known->second;
		}
		// cached only once the lookup has finished: a load or a read that fails part way is tried again next time
		RE::NiPointer<RE::NiNode> root;
		if (RE::BSModelDB::Demand(a_model, root, RE::BSModelDB::DBTraits::ArgsType{}) != RE::BSResource::ErrorCode::kNone || !root) {
			return std::nullopt;
		}
		std::vector<std::array<float, 3>> layers;
		RE::BSVisit::TraverseScenegraphGeometries(root.get(), [&](RE::BSGeometry* a_geometry) {
			auto* shader = netimmerse_cast<RE::BSEffectShaderProperty*>(a_geometry ? a_geometry->GetGeometryRuntimeData().shaderProperty.get() : nullptr);
			if (auto* material = shader ? static_cast<RE::BSEffectShaderMaterial*>(shader->GetBaseMaterial()) : nullptr) {
				layers.push_back({ material->baseColor.red, material->baseColor.green, material->baseColor.blue });
			}
			return RE::BSVisit::BSVisitControl::kContinue;
		});
		std::optional<RE::Color> color;
		if (const auto rgb = ChromaMean(layers)) {
			color = RE::Color((*rgb)[0], (*rgb)[1], (*rgb)[2], 0);
		}
		read.emplace(std::move(key), color);
		return color;
	}

	// which pulse shape a spell's light takes under Realistic, read off its magic effect, so a spell nobody patched gets one too
	[[nodiscard]] inline Pulse::Kind PulseKindOf(const RE::EffectSetting* a_effect)
	{
		using AV = RE::ActorValue;
		using Arch = RE::EffectArchetypes::ArchetypeID;
		if (!a_effect) {
			return Pulse::Kind::kNone;
		}
		const auto& d = a_effect->data;
		if (d.archetype == Arch::kAbsorb) {
			return d.primaryAV == AV::kMagicka ? Pulse::Kind::kAbsorbMagicka :
			       d.primaryAV == AV::kStamina ? Pulse::Kind::kAbsorbStamina :
			                                     Pulse::Kind::kAbsorbHealth;
		}
		if (d.primaryAV == AV::kWardPower) {
			return Pulse::Kind::kWard;
		}
		if (d.archetype == Arch::kLight) {
			return Pulse::Kind::kMagelight;
		}
		switch (d.resistVariable) {
		case AV::kResistFire:
			return Pulse::Kind::kFire;
		case AV::kResistFrost:
			return Pulse::Kind::kFrost;
		case AV::kResistShock:
			return Pulse::Kind::kShock;
		case AV::kPoisonResist:
			return Pulse::Kind::kPoison;
		default:
			break;
		}
		switch (d.associatedSkill) {
		case AV::kRestoration:
			return Pulse::Kind::kHealing;
		case AV::kIllusion:
			return Pulse::Kind::kIllusion;
		case AV::kConjuration:
			return Pulse::Kind::kConjuration;
		case AV::kAlteration:
			return Pulse::Kind::kAlteration;
		default:
			return Pulse::Kind::kNone;
		}
	}

	// the pulse kind of a spell: its costliest effect's (what a hand casts, or what a sprayed / fired projectile carries)
	[[nodiscard]] inline Pulse::Kind PulseKindOfSpell(const RE::MagicItem* a_spell)
	{
		const auto* item = a_spell ? a_spell->GetCostliestEffectItem() : nullptr;
		return PulseKindOf(item ? item->baseEffect : nullptr);
	}

	// the pulse kind of what a hand holds: the spell it casts now, else the one readied in it (a hand light is made, and pulses,
	// before any cast)
	[[nodiscard]] inline Pulse::Kind PulseKindOfHand(RE::Actor* a_actor, bool a_left)
	{
		// read straight off the actor: GetMagicCaster may make a missing caster, and the light hooks also run off the main thread
		const auto* caster = a_actor ? a_actor->GetActorRuntimeData().magicCasters[a_left ? RE::Actor::SlotTypes::kLeftHand : RE::Actor::SlotTypes::kRightHand] :
		                               nullptr;
		const auto* spell = caster ? caster->currentSpell : nullptr;
		if (!spell) {
			auto* equipped = a_actor ? a_actor->GetEquippedObject(a_left) : nullptr;
			spell = equipped ? equipped->As<RE::MagicItem>() : nullptr;
		}
		return PulseKindOfSpell(spell);
	}
}
