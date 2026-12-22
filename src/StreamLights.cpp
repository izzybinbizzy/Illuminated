// Illuminated - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// Pass 6: the light of a spray, a stream or a bolt - and a ward dome's light.
//
// RELight's method: a spray, stream or bolt keeps the PROJECTILE'S OWN LIGHT RECORD;
// a row of small lights (below) lights its length. Each cone, beam and flamethrower projectile
// keeps its own light, Streams on or off; an in-memory copy of that light carries the color its row wears, picked again on
// every settings refresh: a BEAM's row in the Streams folder whose settings hold (the data's color - the build moves every beam
// row out of Light Placer, lagen move_beams, because on Community Shaders the data's six points stopped half way along Sparks,
// measured 2026-10-13), else the spray markers (frost, shock), else the record's own; a beam with no light of its own wears
// its row's light. A spray model pass 4 copied (the Spray Lights setting) is left to that setting alone: Streams off does
// not touch the sprays Spray Lights lights - two settings, each doing one thing.
// `PC Runner\stream rule check.py` fails a build that hangs lights on these projectiles anywhere but the shared StreamRows rows (BeamRow.h).
//
// A ward dome (Dynamic Wards absent) is the one projectile this pass still hangs a light on: its Load3D / Release3D hooks,
// the live list and the main-thread queue below are for that. CREDIT: how that light is made and registered follows ReLight
// by Truman (github.com/TrumanGIT/ReLight), GPL-3.0-or-later, with his permission and kept under the same license: one master
// NiPointLight made once and cloned for every use, the light's size carried in the radius' z, the create parameters a
// non-shadow light needs, and handing the light to the shadow scene node. The scene is only ever touched on the main thread
// (3D built or released on a loader thread is queued for the next frame - StreamLightsFrame).

#include "CreatureSpells.h"
#include "Fade.h"
#include "HandMerge.h"
#include "Plugin.h"
#include "StaffFired.h"
#include "StrangeRunes.h"
#include "StreamRows.h"

#include <atomic>
#include <map>
#include <mutex>
#include <ranges>
#include <utility>
#include <vector>

// One stretched light cannot be drawn inside our mods, so a bolt, a flame spray and a cone wear a ROW of small lights spread over their real length
// every frame (BeamRow.h: no two farther apart than BeamRow::kSpacing, spots under 5 %, the light staying near the beam), beside
// their own light at its own size; a cone the data lights as a cloud gets one light where its cloud is (HangCloud). The row's
// moving parts are the old ladder's (local branch beam-ladder): lights hung off the projectile's root along its path (PathOf: a
// bolt straight to what it hit), as long as its drawn art, never past its newest impact or its range.

namespace Plugin
{
	// a projectile of a switched-off nature kind wears a dark copy of its own light, made once (main thread): a form field the game
	// reads is never nulled. None to copy (a bolt with no light of its own) stays none, as the record has it
	RE::TESObjectLIGH* DarkLightOf(RE::TESObjectLIGH* a_light)
	{
		static std::unordered_map<const RE::TESObjectLIGH*, RE::TESObjectLIGH*> dark;
		if (!a_light) {
			return nullptr;
		}
		auto [it, fresh] = dark.try_emplace(a_light, nullptr);
		if (fresh) {
			it->second = StrangeRunes::DarkCopy(a_light);
		}
		return it->second;
	}

	namespace
	{
		// Choose Your Own Color on a spray's, stream's or bolt's own light: the spells and staves that fire each projectile (made
		// once at data load), and a copy of the light it wears in the color a player chose (the sliders reach it as they reach that light)
		std::unordered_map<const RE::BGSProjectile*, std::vector<RE::FormID>> gFiredBy;
		// one copy per projectile and light it wears, recolored in place: a copy per color grew with every slider step
		std::map<std::pair<const RE::BGSProjectile*, const RE::TESObjectLIGH*>, RE::TESObjectLIGH*> gChosenCopy;

		void NoteFiredBy(RE::FormID a_item, const RE::BSTArray<RE::Effect*>& a_effects)
		{
			for (const auto* effect : a_effects) {
				const auto* mgef = effect ? effect->baseEffect : nullptr;
				if (const auto* proj = mgef ? mgef->data.projectileBase : nullptr) {
					auto& items = gFiredBy[proj];
					if (std::ranges::find(items, a_item) == items.end()) {
						items.push_back(a_item);
					}
				}
			}
		}
	}

	void NoteProjectileItems()
	{
		auto* dh = RE::TESDataHandler::GetSingleton();
		if (!dh) {
			return;
		}
		gFiredBy.clear();
		for (auto* spell : dh->GetFormArray<RE::SpellItem>()) {
			if (spell) {
				NoteFiredBy(spell->GetFormID(), spell->effects);
			}
		}
		for (auto* weapon : dh->GetFormArray<RE::TESObjectWEAP>()) {
			if (weapon && weapon->IsStaff() && weapon->formEnchanting) {
				NoteFiredBy(weapon->GetFormID(), weapon->formEnchanting->effects);
			}
		}
		// the fading pass calls this inside its lock when the choices move: one main-thread task wears them after the pass
		Fade::Items::ListenChoices([]() {
			if (auto* tasks = SKSE::GetTaskInterface()) {
				tasks->AddTask([]() { LightKit::Guarded("choose your own color on sprays", WearChoices); });
			}
		});
		SKSE::log::info("choose your own color: {} projectiles know the spells and staves that fire them", gFiredBy.size());
	}

	std::optional<RE::NiColor> ProjectileChoice(const RE::BGSProjectile* a_projectile)
	{
		const auto it = a_projectile ? gFiredBy.find(a_projectile) : gFiredBy.end();
		if (it == gFiredBy.end()) {
			return std::nullopt;
		}
		for (const auto item : it->second) {
			if (auto choice = Fade::Items::ChoiceColor(item)) {
				return choice;
			}
		}
		return std::nullopt;
	}

	RE::TESObjectLIGH* ChosenLightOf(const RE::BGSProjectile* a_proj, RE::TESObjectLIGH* a_light, const RE::NiColor& a_color)
	{
		if (!a_light) {
			return nullptr;
		}
		if (a_color.red <= 0.0f && a_color.green <= 0.0f && a_color.blue <= 0.0f) {
			return DarkLightOf(a_light);  // Off
		}
		const auto         byte = [](float a_c) { return static_cast<std::uint8_t>(std::lround(std::clamp(a_c, 0.0f, 1.0f) * 255.0f)); };
		const std::uint8_t r = byte(a_color.red), g = byte(a_color.green), b = byte(a_color.blue);
		auto [it, fresh] = gChosenCopy.try_emplace({ a_proj, a_light }, nullptr);
		if (fresh) {
			it->second = CopyLight(a_light);
			if (const auto lc = std::ranges::find(LightCopies(), a_light, &LightCopy::form); it->second && lc != LightCopies().end()) {
				auto entry = *lc;
				entry.id = "chosen " + entry.id;
				entry.form = it->second;
				LightCopies().push_back(std::move(entry));
			}
		}
		if (auto* copy = it->second) {
			copy->data.color.red = r;
			copy->data.color.green = g;
			copy->data.color.blue = b;
			copy->data.flags = a_light->data.flags;  // its flicker bits as the light it copies holds them now (HoldFlicker)
		}
		return it->second ? it->second : a_light;
	}

	namespace
	{
		// projectiles whose spells and staves hold different picks: the shared record wears its plain light, and each light the
		// game makes for one in flight takes its own spell's or staff's pick (MadeLight). The picks are copied here on the main
		// thread, as the game's light call also runs on loader threads, where nothing of the fading module is read
		struct PickSplit
		{
			RE::NiColor                                 plain{};
			std::unordered_map<RE::FormID, RE::NiColor> picks;  // a firing item's pick (black for Off); none on Auto
		};
		std::mutex                                              gSplitLock;
		std::unordered_map<const RE::BGSProjectile*, PickSplit> gSplit;
		std::atomic<bool>                                       gAnySplit{ false };  // the light call's idle test

		[[nodiscard]] bool SameChoice(const std::optional<RE::NiColor>& a_one, const std::optional<RE::NiColor>& a_two)
		{
			if (!a_one || !a_two) {
				return !a_one && !a_two;
			}
			return a_one->red == a_two->red && a_one->green == a_two->green && a_one->blue == a_two->blue;
		}

		bool OnMainThread()
		{
			const auto* main = RE::Main::GetSingleton();
			return main && REX::W32::GetCurrentThreadId() == main->threadID;
		}

		// the game stores the NiPointLight GenDynamic made there, though CommonLib types the field BSLight (plugin framework section 7)
		[[nodiscard]] RE::NiPointLight* LightOf(RE::Projectile* a_flying)
		{
			return netimmerse_cast<RE::NiPointLight*>(reinterpret_cast<RE::NiObject*>(a_flying->GetProjectileRuntimeData().light.get()));
		}

		// the staff each split light's projectile was fired by, read at its first dress and kept, so a staff swapped while it flies
		// never repaints it (RepaintSplit at a settings refresh); keyed by the light, valid while its projectile still holds it.
		// Main thread, under gSplitLock
		struct FiredStaff
		{
			RE::FormID proj{ 0 };
			RE::FormID staff{ 0 };
		};
		std::unordered_map<const RE::NiLight*, FiredStaff> gFiredStaff;
		constexpr std::size_t                              kMostFiredStaves = 256;

		[[nodiscard]] RE::FormID StaffKept(RE::Projectile* a_flying, const RE::NiPointLight* a_light)
		{
			const auto id = a_flying->GetFormID();
			if (const auto it = gFiredStaff.find(a_light); it != gFiredStaff.end() && it->second.proj == id) {
				return it->second.staff;
			}
			const auto* staff = StaffFired::Of(a_flying);
			const auto& rt = a_flying->GetProjectileRuntimeData();
			if (!rt.spell && !rt.weaponSource) {
				return 0;  // nothing fired it yet: read again at the next dress
			}
			if (gFiredStaff.size() >= kMostFiredStaves) {
				std::erase_if(gFiredStaff, [](const decltype(gFiredStaff)::value_type& a_kept) {
					auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_kept.second.proj);
					auto* flying = ref ? ref->As<RE::Projectile>() : nullptr;
					return !flying || LightOf(flying) != a_kept.first;
				});
			}
			gFiredStaff.insert_or_assign(a_light, FiredStaff{ id, staff ? staff->GetFormID() : 0 });
			return staff ? staff->GetFormID() : 0;
		}

		// the pick for what fired this one: its spell's, else its staff's (a staff fires its enchantment); none when neither
		// is known yet. Main thread, under gSplitLock
		[[nodiscard]] std::optional<RE::NiColor> FiredPick(const PickSplit& a_split, RE::Projectile* a_flying, const RE::NiPointLight* a_light, bool& a_known)
		{
			const auto& rt = a_flying->GetProjectileRuntimeData();
			const auto  pickOf = [&a_split](RE::FormID a_item) -> std::optional<RE::NiColor> {
				const auto it = a_item ? a_split.picks.find(a_item) : a_split.picks.end();
				return it != a_split.picks.end() ? std::optional(it->second) : std::nullopt;
			};
			const auto staff = StaffKept(a_flying, a_light);
			a_known = staff != 0 || rt.spell;
			if (auto own = pickOf(rt.spell ? rt.spell->GetFormID() : 0)) {
				return own;
			}
			return pickOf(staff);
		}

		// a light the game made for one projectile, its own fields only. Main thread. -> false while its spell or staff is not set yet
		bool DressFired(RE::Projectile* a_flying, RE::NiPointLight* a_light)
		{
			const auto* base = a_flying->GetProjectileBase();
			RE::NiColor want{};
			{
				std::lock_guard l{ gSplitLock };
				const auto      split = base ? gSplit.find(base) : gSplit.end();
				if (split == gSplit.end()) {
					return true;
				}
				bool known = false;
				want = FiredPick(split->second, a_flying, a_light, known).value_or(split->second.plain);
				if (!known) {
					return false;
				}
			}
			auto& data = a_light->GetLightRuntimeData();
			if (data.diffuse.red != want.red || data.diffuse.green != want.green || data.diffuse.blue != want.blue) {
				const auto turn = LightKit::Turn();
				data.diffuse = want;
			}
			return true;
		}

		// a projectile's light made by the game's own call (44222 +0x36D, 1.5.97 42965 +0x58; Signatures rows 44222, 17610), the
		// projectile passed: on loader threads too, so one armed word first, and nothing is read or written there - the light is
		// dressed on the main thread, at once when the call runs there, else by one task (the caster's hand and our light words are
		// the main thread's)
		struct MadeLight
		{
			static RE::NiLight* thunk(RE::TESObjectLIGH* a_light, RE::TESObjectREFR* a_ref, RE::NiNode* a_node, bool a_forceDynamic,
				bool a_useLightRadius, bool a_affectRequesterOnly)
			{
				auto* made = MakePastLightPlacer(func, a_light, a_ref, a_node, a_forceDynamic, a_useLightRadius, a_affectRequesterOnly);
				if (!made || !gAnySplit.load(std::memory_order_relaxed)) {
					return made;
				}
				LightKit::Guarded("projectile light", [&]() {
					auto* flying = a_ref ? a_ref->As<RE::Projectile>() : nullptr;
					auto* light = netimmerse_cast<RE::NiPointLight*>(made);
					if (!flying || !light || (OnMainThread() && DressFired(flying, light))) {
						return;
					}
					if (auto* tasks = SKSE::GetTaskInterface()) {
						tasks->AddTask([id = flying->GetFormID()]() {
							LightKit::Guarded("projectile light later", [id]() {
								auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(id);
								auto* later = ref ? ref->As<RE::Projectile>() : nullptr;
								if (auto* own = later ? LightOf(later) : nullptr) {
									DressFired(later, own);
								}
							});
						});
					}
				});
				return made;
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};
	}

	RE::TESObjectLIGH* WornWithChoice(RE::BGSProjectile* a_proj, RE::TESObjectLIGH* a_plain)
	{
		const auto drop = [a_proj]() { ForgetSplit(a_proj); };
		const auto fired = a_plain && !LightsOff() ? gFiredBy.find(a_proj) : gFiredBy.end();
		if (fired == gFiredBy.end() || fired->second.size() < 2) {
			drop();
			const auto choice = a_plain && !LightsOff() ? ProjectileChoice(a_proj) : std::nullopt;
			return choice ? ChosenLightOf(a_proj, a_plain, *choice) : a_plain;
		}
		PickSplit  split{ .plain = { a_plain->data.color.red / 255.0f, a_plain->data.color.green / 255.0f, a_plain->data.color.blue / 255.0f }, .picks = {} };
		const auto first = Fade::Items::ChoiceColor(fired->second.front());
		bool       differ = false;
		for (const auto item : fired->second) {
			const auto pick = Fade::Items::ChoiceColor(item);
			differ = differ || !SameChoice(pick, first);
			if (pick) {
				split.picks.emplace(item, *pick);
			}
		}
		if (!differ) {
			drop();
			return first ? ChosenLightOf(a_proj, a_plain, *first) : a_plain;
		}
		// the record keeps its plain light: each light made from it takes its own firer's pick at the game's light call
		std::lock_guard l{ gSplitLock };
		gSplit.insert_or_assign(a_proj, std::move(split));
		gAnySplit.store(true, std::memory_order_relaxed);
		return a_plain;
	}

	void ForgetSplit(const RE::BGSProjectile* a_proj)
	{
		std::lock_guard l{ gSplitLock };
		gSplit.erase(a_proj);
		gAnySplit.store(!gSplit.empty(), std::memory_order_relaxed);
		if (gSplit.empty()) {
			gFiredStaff.clear();
		}
	}

	void RepaintSplit(RE::Projectile* a_flying)
	{
		if (auto* light = gAnySplit.load(std::memory_order_relaxed) && a_flying ? LightOf(a_flying) : nullptr) {
			DressFired(a_flying, light);
		}
	}

	void InstallMadeLight()
	{
		// SE and AE only: the site was read on both (Signatures 44222); a VR build leaves it, so a split pick wears the plain light there
		if (REL::Module::IsVR()) {
			SKSE::log::info("Choose Your Own Color: on VR a projectile shared by spells with different picks wears its own light");
			return;
		}
		const REL::Relocation<std::uintptr_t> site{ RELOCATION_ID(42965, 44222), REL::Relocate(0x58, 0x36D) };
		if (!LightKit::IsCallAt(site.address())) {
			SKSE::log::warn(
				"Choose Your Own Color: the projectile light call is not there (another plugin rewrote it?); a projectile "
				"shared by spells with different picks wears its own light");
			return;
		}
		MadeLight::func = SKSE::GetTrampoline().write_call<5>(site.address(), MadeLight::thunk);
	}

	void WearChoices()
	{
		ApplySprayColors();
		ApplyStreamLights(false);
	}

	namespace
	{
		constexpr std::string_view kStreamSetting = "IlluminatedStreamLights";
		constexpr std::string_view kWardSetting = "IlluminatedWardLights";
		constexpr std::string_view kWardStrength = "IlluminatedWardLightsStrength";    // Configs > Wards' own Strength
		constexpr std::string_view kSprayStrength = "IlluminatedSprayLightsStrength";  // Configs > Spray lights' own Strength
		constexpr float            kWardRadius = 220.0f;                               // a ward dome is about waist-high and an arm in front
		constexpr float            kWardFade = 1.0f;
		// a ward with no color of its own: the pale blue-white of the vanilla dome
		constexpr float       kWardRed = 0.62f, kWardGreen = 0.78f, kWardBlue = 1.0f;
		constexpr float       kShortestStream = 120.0f;
		constexpr const char* kLightName = "IlluminatedStream";
		constexpr float       kLightSize = LightKit::kLightSize;  // the light's size, which lives in the radius' z (from ReLight)
		// the projectile's own light, raised the way RE::Light's isPluginLight configs raise it in RELight - Spell Addon
		// (relightgen spray_record_config): brightness 1.72 at size 2.5 (the hand light's peak), reach the whole length plus
		// 15%, bounded by what one light carries at a cutoff of 0.01, never under the hand reach
		using LightKit::kK;
		constexpr float       kOwnSize = 2.5f;
		constexpr float       kOwnFade = 1077.69f * kOwnSize * kOwnSize / 3918.88f;
		constexpr float       kOwnEndReach = 1.15f;
		constexpr float       kOwnShortestReach = 133.0f;
		constexpr float       kOwnLowestCutoff = 0.01f;
		constexpr std::size_t kMaxLivePerBase = 4;

		// a ward dome's light: one, where the dome sits, under its own setting
		struct Recipe
		{
			float       radius{ 300.0f };
			float       fade{ 1.0f };
			float       falloff{ 2.0f };
			RE::NiColor color{ 1.0f, 1.0f, 1.0f };
		};

		std::unordered_map<RE::FormID, Recipe>             gRecipes;     // ward base form -> its light
		std::unordered_map<RE::FormID, RE::TESObjectLIGH*> gHandLight;   // a stream projectile's own light, to give back
		std::unordered_map<RE::FormID, RE::TESObjectLIGH*> gStreamCopy;  // its own light's raised copy, worn while the setting is on

		// what a raised copy's color is picked from, again on every settings refresh (the rows' and markers' settings change live)
		struct StreamColor
		{
			std::string              model;  // a beam's model: its Streams row
			Family                   family{ Family::kNone };
			bool                     beam{ false };
			RE::Color                own{};                // the color of the light it was raised from
			const RE::TESObjectLIGH* borrowed{ nullptr };  // a beam with no light of its own: the row's light it was raised from
			float                    range{ 0.0f };        // the projectile's range (the raised reach follows it)
			bool                     vanillaArt{ false };  // the game's own art, which the art picks recolor
			bool                     cloud{ false };       // a cone the data lights as a cloud (CloudModel): its Streams row, on every route
		};
		std::unordered_map<RE::FormID, StreamColor> gStreamColor;  // only copies this pass made (pass 4's keep their own)
		// a copy of a projectile's own light in the color its art pick gives - worn in place of the record, whose color is vanilla
		std::unordered_map<RE::FormID, RE::TESObjectLIGH*> gOwnTint;

		void SetColor(RE::TESObjectLIGH* a_light, const RE::Color& a_color)
		{
			// written whole: a light made from it meanwhile never takes half of one color and half of another
			a_light->data.color = RE::Color{ a_color.red, a_color.green, a_color.blue, a_light->data.color.alpha };
		}

		// a raised copy's color for the settings as they are now: on the game's own art, the color its element's hand wears for
		// the art pick (every light of a spell one color); else a beam's row whose settings hold (the data's
		// color), else the frost / shock spray marker, else the color of the light it was raised from
		RE::Color ColorFor(const StreamColor& a_c, const SprayChoice& a_sc)
		{
			if (a_c.vanillaArt) {
				if (const auto hand = ArtHandColor(a_c.family)) {
					return *hand;
				}
			}
			const auto* row = a_c.beam || a_c.cloud ? StreamRowFor(a_c.model) : nullptr;
			const auto  rgb = [](const Rgb& a_m) {
				return RE::Color(static_cast<std::uint8_t>(std::clamp(a_m.r, 0, 255)), static_cast<std::uint8_t>(std::clamp(a_m.g, 0, 255)),
					static_cast<std::uint8_t>(std::clamp(a_m.b, 0, 255)), 0);
			};
			if (row && row->hasColor) {
				return RE::Color(row->r, row->g, row->b, 0);
			}
			if (a_c.family == Family::kFrost && a_sc.frostSet) {
				return rgb(a_sc.frost);
			}
			if (a_c.family == Family::kShock && a_sc.shockSet) {
				return rgb(a_sc.shock);
			}
			return a_c.own;
		}

		void PickColor(const StreamColor& a_c, RE::TESObjectLIGH* a_copy, const SprayChoice& a_sc)
		{
			SetColor(a_copy, VanillaLook(ColorFor(a_c, a_sc)));
		}

		// the light a beam with none of its own borrows: its Streams row's light - one of our copies (pass 0's look), else the record
		const RE::TESObjectLIGH* RowLight(const ConfigLight* a_row)
		{
			if (!a_row || a_row->light.empty()) {
				return nullptr;
			}
			const auto c = std::ranges::find_if(LightCopies(), [&](const LightCopy& a_c) { return a_c.id == a_row->light; });
			return c != LightCopies().end() ? c->form : RE::TESForm::LookupByEditorID<RE::TESObjectLIGH>(a_row->light);
		}

		// the light record a beam with no light of its own borrows from its row, as the game can wear it
		RE::TESObjectLIGH* BorrowedLight(RE::FormID a_projectile)
		{
			const auto  c = gStreamColor.find(a_projectile);
			const auto* borrowed = c != gStreamColor.end() ? c->second.borrowed : nullptr;
			if (!borrowed) {
				return nullptr;
			}
			const auto copy = std::ranges::find(LightCopies(), borrowed, &LightCopy::form);
			return copy != LightCopies().end() ? copy->form : RE::TESForm::LookupByID<RE::TESObjectLIGH>(borrowed->GetFormID());
		}

		// a light's own fade and reach before the sliders: one of our copies' start (ApplyLightStrength scales the copy itself),
		// else the record's
		std::pair<float, float> StartOf(const RE::TESObjectLIGH* a_light)
		{
			const auto c = std::ranges::find(LightCopies(), a_light, &LightCopy::form);
			return c != LightCopies().end() ? std::pair{ c->startFade, static_cast<float>(c->startRadius) } :
			                                  std::pair{ a_light->fade, static_cast<float>(a_light->data.radius) };
		}

		// the option strengths one of our copies answers to; none for a record of the game's own
		OptionSet StrengthsOf(const RE::TESObjectLIGH* a_light)
		{
			const auto c = std::ranges::find(LightCopies(), a_light, &LightCopy::form);
			return c != LightCopies().end() ? c->strengths : OptionSet{};
		}

		struct Raised
		{
			float reach{ 0.0f };
			float fade{ 0.0f };
			float cutoff{ 0.0f };  // 0 off Community Shaders (drawn plain)
		};

		// a_copy (a copy of a_base) raised the RELight way - the numbers at the top; its color is PickColor's
		Raised Raise(RE::TESObjectLIGH* a_copy, const RE::TESObjectLIGH* a_base, float a_range)
		{
			// never dimmer than the light it was raised from: the numbers it was made with, before the
			// sliders (a copy's start fade; a record of the game's own is never scaled), its size where it is drawn inverse square
			const auto  made = std::ranges::find_if(LightCopies(), [&](const LightCopy& a_c) { return a_c.form == a_base; });
			const float ownFade = made != LightCopies().end() ? made->startFade : a_base->fade;
			const bool  ownIsl = (a_base->data.flags.underlying() & LightKit::kRecordInverseSquare) != 0;
			Raised      r;
			r.fade = LightKit::NeverDimmer(kOwnFade, kOwnSize, ownFade, ownIsl ? LightKit::LightPlacerSize(a_base->data.fov) : 0.0f);
			const float limit = std::sqrt((std::max)(kK * r.fade / kOwnLowestCutoff - kOwnSize * kOwnSize, 1.0f));
			r.reach = std::clamp(a_range * kOwnEndReach, kOwnShortestReach, limit);
			float radius = r.reach;
			if (InverseSquare()) {
				// Community Shaders draws a record carrying the inverse-square flag by its fade and cutoff - the record's falloff
				// field IS the cutoff then (LightCopies.cpp, pass 0), and its size is the field of view
				r.cutoff = kK * r.fade / (r.reach * r.reach + kOwnSize * kOwnSize);
				a_copy->data.flags = static_cast<RE::TES_LIGHT_FLAGS>(a_copy->data.flags.underlying() | LightKit::kRecordInverseSquare | LightKit::kRecordLinear);
				a_copy->data.fallofExponent = r.cutoff;
				a_copy->data.fov = kOwnSize;
			} else {
				// ENB and Vanilla (Lighting.cpp): the same reach drawn plain by the game's own lighting, its falloff left as the record
				// has it. (Until 2026-10-13 the cutoff went into the falloff field here too, where the game reads it as the falloff
				// exponent - a ~0.01 exponent is a flat disc of light that ends hard at the radius.)
				const auto plain = LightKit::PlainAt(r.fade, 0.0f, r.reach);
				r.fade = plain.fade;
				radius = plain.radius;
				const auto flags = a_copy->data.flags.underlying() & ~(LightKit::kRecordInverseSquare | LightKit::kRecordLinear);
				// Light Limit Fix reads the Linear flag off a plain record too
				a_copy->data.flags = static_cast<RE::TES_LIGHT_FLAGS>(flags | (LightLimitFix() ? LightKit::kRecordLinear : 0u));
			}
			a_copy->data.radius = static_cast<std::uint32_t>(std::lround(radius));
			a_copy->fade = r.fade;
			return r;
		}

		// the rows along bolts, flame sprays and cones live in the shared StreamRows module (Tools\Shared Plugin Code\); this pass
		// keeps their table - each projectile's row recipe, its raised copy and color - and hands it over (StreamRows::Claim)
		std::unordered_map<RE::FormID, StreamRows::Recipe> gRows;  // beam base form -> its row
		// the option strengths the rows answer to, each set once: a recipe's strengthKey is its place here + 1 (StreamRows' host)
		std::vector<OptionSet> gRowStrengths;

		[[nodiscard]] std::uint32_t RowStrengthKey(const OptionSet& a_set)
		{
			if (a_set.count == 0) {
				return 0;
			}
			const auto same = std::ranges::find_if(gRowStrengths, [&](const OptionSet& a_s) {
				return a_s.count == a_set.count && std::ranges::equal(a_s.index, a_set.index);
			});
			if (same != gRowStrengths.end()) {
				return static_cast<std::uint32_t>(same - gRowStrengths.begin()) + 1;
			}
			gRowStrengths.push_back(a_set);
			return static_cast<std::uint32_t>(gRowStrengths.size());
		}

		[[nodiscard]] float RowStrength(std::uint32_t a_key)
		{
			return a_key != 0 && a_key <= gRowStrengths.size() ? OptionScale(gRowStrengths[a_key - 1]) : 1.0f;
		}
		bool gSprayRows = false;  // pass 4's sprays wear a row: the Spray Lights setting holds and all lights are not off

		bool RowOn(const StreamRows::Recipe& a_rec)
		{
			return !PerformanceMode() && (a_rec.spray ? gSprayRows : StreamLightsOn());  // Performance: no rows
		}

		// One lit ward dome, keyed by its 3D ROOT, not its reference ID: a projectile's reference is temporary and the game hands its ID
		// to a new one. The root is held here, so its address is never another 3D's while it is listed.
		struct Live
		{
			RE::NiPointer<RE::NiAVObject>           root;
			RE::FormID                              ref{ 0 };  // its reference, by id: the root outlives it
			RE::FormID                              base{ 0 };
			std::vector<RE::NiPointer<RE::BSLight>> lights;
		};
		std::unordered_map<const RE::NiAVObject*, Live> gLive;
		// the live count, by projectile BASE rather than by reference: a ward raised again and again makes a new reference each time,
		// and it is the base that has to be capped
		std::unordered_map<RE::FormID, std::size_t> gLiveCount;
		std::mutex                                  gLiveLock;
		// what a loader thread built or released, waiting for the main thread (under gLiveLock). A load by the projectile's form id only:
		// no note of ours keeps a projectile alive, and one released (or of a world a save load replaced) is looked up as nothing. A
		// release by its root's address: gLive holds that root until the drop, so the address is the same 3D's when its turn comes
		std::vector<RE::FormID>            gToHang;
		std::vector<const RE::NiAVObject*> gToDrop;
		std::vector<RE::FormID>            gBeforeLoad;      // the wards lit when a save began to load: lit again when it fails and their world stays
		std::uint32_t                      gSweepClock = 0;  // frames since the last sweep (main thread)

		// every ward belongs to Dynamic Wards: when that mod is here, this pass does not light a ward
		bool WardLightsOn()
		{
			return SettingValue(kWardSetting, 0) != 0 && !DynamicWardsLoaded() && !LightsOff();
		}

		float Percent(std::string_view a_id)
		{
			return static_cast<float>(SettingValue(a_id, 100)) / 100.0f;
		}

		RE::NiColor ColorOf(const RE::TESObjectLIGH* a_light)
		{
			if (!a_light) {
				return { 1.0f, 1.0f, 1.0f };
			}
			return { a_light->data.color.red / 255.0f, a_light->data.color.green / 255.0f, a_light->data.color.blue / 255.0f };
		}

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
			if (const auto c = gLiveCount.find(it->second.base); c != gLiveCount.end() && c->second) {
				--c->second;
			}
			gLive.erase(it);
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

		// the sweep: a projectile 3D the game has taken out of the world (no parent) is not live, whether or not its release
		// reached this pass. gLiveLock is held by the caller.
		std::size_t SweepGone(RE::ShadowSceneNode* a_scene)
		{
			return ForgetIf(a_scene, [](const Live& a_live) { return !a_live.root || !a_live.root->parent; });
		}

		// ------------------------------------------------------------------ the light on one live ward
		// the first calls are logged with the step a ward light stopped at, rather than saying nothing at all
		std::size_t gCalls = 0;

		void Told(std::string_view a_what, const RE::TESObjectREFR* a_ref)
		{
			if (gCalls <= 10) {
				SKSE::log::info("[STREAM-HOOK] call {} | {} | base {}", gCalls, a_what,
					a_ref && a_ref->GetBaseObject() ? Label(a_ref->GetBaseObject()) : "(none)");
			}
		}

		// a cloud's light follows its Streams row's settings (its patch's switch) and All lights off - not Performance nor Streams:
		// it is the spell's one light, the one Light Placer hung on the cone before
		bool CloudOn(RE::FormID a_base)
		{
			const auto c = gStreamColor.find(a_base);
			return !LightsOff() && c != gStreamColor.end() && StreamRowFor(c->second.model);
		}

		// a ward's light in its recipe at the sliders as they are now: when it is made, and again on a settings refresh while it
		// lights its ward. ENB and Vanilla (Lighting.cpp): the reach asked for, drawn by the game's own lighting; Brightness and the
		// Wards strength as every light copy takes them (LightCopies.cpp)
		void DressWard(RE::NiPointLight* a_light, const Recipe& a_r)
		{
			// the slider's place is looked up once: a ward made in a fight does no text search
			static const OptionSet wardStrength = OptionSetOf(kWardStrength);
			const bool             isl = InverseSquare();
			const auto             plain = LightKit::PlainAt(a_r.fade, 0.0f, a_r.radius);
			const float            radius = (isl ? a_r.radius : plain.radius) * Percent("IlluminatedReach");
			const float            fade = (isl ? a_r.fade : plain.fade) * BrightnessNow() * OptionScale(wardStrength);
			auto&                  data = a_light->GetLightRuntimeData();
			data.diffuse = a_r.color;
			data.fade = fade;
			// x and y are the reach; z carries the light's SIZE, not a third radius (ReLight and Light Placer both do this)
			data.radius = { radius, radius, kLightSize };
			// without this a light has no attenuation of its own and never brightens anything (Light Placer does it too)
			a_light->SetLightAttenuation(radius);
			// no ambient color with inverse square lighting: Community Shaders reuses those fields. Without it a new light's
			// ambient is white, so it takes RE::Light's rule (Truman): a tenth of the diffuse (Dynamic Wards does the same)
			if (!isl) {  // after SetLightAttenuation, which writes the same two words
				data.ambient = LightKit::Tenth(a_r.color);
			} else {
				// inverse square flag and cutoff, after SetLightAttenuation, which writes the same words - Community Shaders only
				LightKit::Isl::SetOwn(a_light);  // a light of our own: Community Shaders' words written whole (LightKit.h)
				LightKit::Isl::SetCutoff(a_light, LightKit::CutoffFor(fade, radius, kLightSize));
			}
		}

		void HangLights(RE::TESObjectREFR* a_ref, RE::NiAVObject* a_object)
		{
			++gCalls;
			if (!a_ref || !a_object) {
				Told("no reference or no 3D", a_ref);
				return;
			}
			auto* root = a_object->AsNode();
			auto* base = a_ref->GetBaseObject();
			if (!root || !base) {
				Told("the 3D is not a node, or there is no base form", a_ref);
				return;
			}
			const auto it = gRecipes.find(base->GetFormID());
			if (it == gRecipes.end()) {
				Told("no recipe for this projectile", a_ref);
				return;
			}
			const auto& r = it->second;
			if (!WardLightsOn()) {
				Told("its setting is off", a_ref);
				return;
			}
			auto* scene = LightKit::Scene();
			if (!scene) {
				Told("the game has no shadow scene node right now", a_ref);
				return;
			}
			// the cap, before any light is made; hers is never left out: her rune's own ward light is dark while ours is on (StrangeRunes.h)
			const auto* proj = a_ref->As<RE::Projectile>();
			const auto  shooter = proj ? proj->GetProjectileRuntimeData().shooter.get() : RE::NiPointer<RE::TESObjectREFR>{};
			const bool  hers = shooter && shooter->IsPlayerRef();
			{
				std::lock_guard l{ gLiveLock };
				if (gLive.contains(root)) {  // keyed by the 3D itself: this very 3D already carries our lights
					Told("this projectile is already lit", a_ref);
					return;
				}
				if (!hers && gLiveCount[base->GetFormID()] >= kMaxLivePerBase) {
					SweepGone(scene);
					if (gLiveCount[base->GetFormID()] >= kMaxLivePerBase) {
						Told("at the live cap for this projectile", a_ref);
						return;
					}
				}
			}
			// a ward's light hangs off the barrier's root, where the dome sits
			RE::NiNode* parent = root;
			Told("making its light", a_ref);
			std::vector<RE::NiPointer<RE::BSLight>> made;
			if (auto* light = LightKit::CloneLight()) {  // ReLight's master-and-clone (LightKit.h)
				light->name = kLightName;
				DressWard(light, r);
				light->local.translate = {};
				light->local.scale = 1.0f;
				if (auto* bs = LightKit::Hang(parent, light, scene, r.falloff)) {
					made.emplace_back(bs);
				}
			}
			// the first few are logged, so the log says whether this pass is doing anything
			static std::size_t told = 0;
			if (told < 12 && !made.empty()) {
				++told;
				const auto& d = made.front()->light->GetLightRuntimeData();
				SKSE::log::info("[WARD-LIT] {} | radius {:.0f} | fade {:.2f} | node {}", Label(a_ref->GetBaseObject()), d.radius.x, d.fade,
					parent->name.empty() ? "(unnamed)" : parent->name.c_str());
			}
			if (made.empty()) {
				SKSE::log::warn("[WARD-FAILED] {} | no light could be made or registered", Label(a_ref->GetBaseObject()));
				return;
			}
			std::lock_guard l{ gLiveLock };
			Live            live{};
			live.root.reset(root);
			live.ref = a_ref->GetFormID();
			live.base = base->GetFormID();
			live.lights = std::move(made);
			gLive.emplace(root, std::move(live));
			++gLiveCount[base->GetFormID()];
		}

		// called before the game releases the reference's 3D, so its root is still there to find the entry by
		void DropLights(RE::TESObjectREFR* a_ref)
		{
			auto* root = a_ref ? a_ref->Get3D() : nullptr;
			if (!root) {
				return;
			}
			std::lock_guard l{ gLiveLock };
			if (!gLive.contains(root)) {
				return;
			}
			if (OnMainThread()) {
				Forget(root, LightKit::Scene());
			} else {
				gToDrop.push_back(root);
			}
		}

		// the per-frame pass runs from a projectile's 3D loading or going until nothing of it is left to move or let go
		std::atomic<bool> gStreamsAwake{ true };
		// from a save's pre-load to its post-load: a ward loaded on the main thread is noted by its id like a loader thread's and lit after
		// the load, when the world it belongs to is the live one
		std::atomic<bool> gSaveLoading{ false };

		// ------------------------------------------------------------------ the two hooks
		// Load3D builds a reference's 3D (vtable slot 0x6A); Release3DRelatedData takes it apart (0x6B)
		template <class T>
		struct Load3D
		{
			static RE::NiAVObject* thunk(T* a_this, bool a_backgroundLoading)
			{
				auto* object = original(a_this, a_backgroundLoading);
				LightKit::Guarded("ward light (3D load)", [&]() {
					if (OnMainThread() && !gSaveLoading.load(std::memory_order_relaxed)) {
						HangLights(a_this, object);
					} else if (object && a_this) {
						const auto      id = a_this->GetFormID();  // a plain read: nothing of the game is made or held on this thread
						std::lock_guard l{ gLiveLock };
						gToHang.push_back(id);
					}
				});
				gStreamsAwake.store(true, std::memory_order_relaxed);  // after the work: the pass goes to sleep only under gLiveLock
				return object;
			}

			static inline REL::Relocation<decltype(thunk)> original;

			static void Install()
			{
				original = REL::Relocation<std::uintptr_t>(T::VTABLE[0]).write_vfunc(0x6A, thunk);
			}
		};

		template <class T>
		struct Release3D
		{
			static void thunk(T* a_this)
			{
				LightKit::Guarded("ward light (3D release)", [a_this]() { DropLights(a_this); });
				gStreamsAwake.store(true, std::memory_order_relaxed);
				original(a_this);
			}

			static inline REL::Relocation<decltype(thunk)> original;

			static void Install()
			{
				original = REL::Relocation<std::uintptr_t>(T::VTABLE[0]).write_vfunc(0x6B, thunk);
			}
		};
	}

	bool StreamLightsOn()
	{
		return ConfigText::WearsRaised(SettingValue(kStreamSetting, 1) != 0, LightsOff());  // the setting ships on (lagen.py)
	}

	// ------------------------------------------------------------------ wards: one light where the dome sits
	// every ward belongs to Dynamic Wards: this lights a ward only when Dynamic Wards is not installed. The
	// color is the ward's own light when it has one, else the pale blue-white of the vanilla dome.
	void WardLights()
	{
		std::size_t wards = 0, colored = 0;
		for (auto* proj : LightKit::FormsOf<RE::BGSProjectile>()) {
			if (!proj || !proj->data.types.any(RE::BGSProjectileData::Type::kBarrier)) {
				continue;
			}
			Recipe r;
			r.radius = kWardRadius;
			r.fade = kWardFade;
			r.falloff = 2.0f;
			if (proj->data.light) {
				r.color = ColorOf(proj->data.light);
				++colored;
			} else {
				r.color = { kWardRed, kWardGreen, kWardBlue };
			}
			gRecipes[proj->GetFormID()] = r;
			++wards;
			SKSE::log::info("[WARD] {} | color {:.2f},{:.2f},{:.2f} | radius {:.0f}", Label(proj), r.color.red, r.color.green, r.color.blue, r.radius);
		}
		SKSE::log::info("ward lights: {} ward dome(s), {} with a color of their own; Dynamic Wards is {}; the setting is {}",
			wards, colored, DynamicWardsLoaded() ? "installed, so this pass stands down" : "not installed",
			SettingValue(kWardSetting, 0) ? "on" : "off");
	}

	// ------------------------------------------------------------------ the table, read once from the load order
	void StreamLights()
	{
		gRecipes.clear();
		gRowStrengths.clear();
		gHandLight.clear();
		gStreamCopy.clear();
		gStreamColor.clear();
		gOwnTint.clear();
		const auto  sc = ReadSprayChoice();
		std::size_t cones = 0, beams = 0, flames = 0, kept = 0, skipped = 0, creatures = 0;
		// every projectile only creatures' spells fire (the Spriggan Matron's swarm sprays), read off the records like the hand light
		const auto& creatureProjectiles = CreatureSpells::AtDataLoad().projectiles;
		for (auto* proj : LightKit::FormsOf<RE::BGSProjectile>()) {
			if (!proj) {
				continue;
			}
			// a flamethrower, cone or beam projectile: its own light, and a row of ours along it
			const bool flame = proj->data.types.any(RE::BGSProjectileData::Type::kFlamethrower);
			const bool cone = !flame && proj->data.types.any(RE::BGSProjectileData::Type::kCone);
			const bool beam = !flame && !cone && proj->data.types.any(RE::BGSProjectileData::Type::kBeam);
			if (!cone && !beam && !flame) {
				continue;
			}
			const auto id = EditorID(proj);
			const auto low = Lower(id);
			const auto model = NormalPath(proj->GetModel() ? proj->GetModel() : "");
			// poison sprays stay dark, the way every other pass leaves them; a trap's or a cloak's is not a spell (pass 4's list)
			if (Contains(low, "poison") || Contains(low, "poision") || std::ranges::find(kNotSpellProjectiles, low) != kNotSpellProjectiles.end()) {
				++skipped;
				continue;
			}
			// every creature light is Illuminated - Creature Lighting NG's: these creature projectiles' raised light and row are
			// Creatures'; the player spells on the same models stay here
			if (std::ranges::find(kCreatureProjectiles, low) != kCreatureProjectiles.end() || creatureProjectiles.contains(proj)) {
				// which test caught it: the derived set is to cover the old list before the list goes
				SKSE::log::info("[STREAM-CREATURE] {} | {}", id, creatureProjectiles.contains(proj) ? "creature spells only" : "the named list only");
				++creatures;
				continue;
			}
			const float range = proj->data.range;
			// a flame spray's range is the reach of the cone, so the shortest-stream floor does not apply
			if (!flame && range < kShortestStream) {
				++skipped;
				continue;
			}
			// RELight's method: the projectile keeps its OWN light record; its length is lit by a row of
			// small lights (StreamRows.cpp). One with neither a light of its own nor a row light is left as it is.
			// a beam whose rows the build moved out of Light Placer (lagen move_beams): the data's color for it, and its light when
			// the projectile has none of its own (taken again on every settings refresh - ApplyStreamLights)
			// a cone the data lights as a cloud (a Streams row marked "cloud", lagen): its row's light on every route, held where
			// the cloud is (HangCloud) - not the cone's own faint light raised
			const bool  cloud = cone && CloudModel(model);
			const auto* row = beam || cloud ? StreamRowFor(model) : nullptr;
			auto*       own = proj->data.light;
			const auto* data = cloud ? RowLight(row) : nullptr;  // a cloud wears its row's light, though it has a faint one of its own
			const auto* base = data ? data : (own ? own : RowLight(row));
			if (!base) {
				++skipped;
				continue;
			}
			// pass 4 stretched a spray model's light already (the old patcher's spray lights, settled numbers, under the Spray
			// Lights setting): that copy is this way's copy, and it is LEFT to that setting.
			// Streams off does not touch the sprays Spray Lights brightens, two settings, each doing
			// one thing. Any other copy (pass 0's look, a record light) is the light the projectile wears - raised here.
			if (own && SprayOriginal(proj)) {
				// his 2026-10-20 "Do the flame sprays and cones in Illuminated first": it wears a row of small lights along its aim
				// (BeamRow.h) under that setting, matched to its ORIGINAL light, and the original light itself (SprayLights.cpp)
				const auto* original = SprayOriginal(proj);
				const auto* tint = SprayCopyOf(proj);
				const auto [fade, reach] = StartOf(original);  // before the sliders: the row module puts them on
				gRows[proj->GetFormID()] = { ColorOf(tint ? tint : original), fade, reach, false, true, tint, false, RowStrengthKey(OptionSetOf(kSprayStrength)) };
				++kept;
				continue;
			}
			auto* copy = CopyLight(base);
			if (!copy) {
				++skipped;
				continue;
			}
			const auto   family = FamilyOf(id, true);
			const Raised raised = Raise(copy, base, range);
			const float  reach = raised.reach, fade = raised.fade, cutoff = raised.cutoff;
			const auto&  color = gStreamColor[proj->GetFormID()] = { model, family, beam, ColorAsMade(base), own ? nullptr : base, range,
				VanillaArtModel(model), cloud };
			PickColor(color, copy, sc);  // and again on every refresh (ApplyStreamLights)
			// a bolt wears a row of lights (BeamRow.h) whose middle glows as its OWN light would right under
			// it - never the raised copy's numbers: matched to those (run cs 2026-10-20 16:59) the row lit the whole courtyard,
			// steps and walls, his "reach the entire universe"
			// (and since his 2026-10-20 "Do the flame sprays and cones in Illuminated first", a flame spray and a cone the same way,
			// along their aim)
			const auto [baseFade, baseReach] = StartOf(base);  // before the sliders: the row module puts them on
			gRows[proj->GetFormID()] = { ColorOf(copy), baseFade, baseReach, beam, false, nullptr, cloud, RowStrengthKey(StrengthsOf(base)) };
			// the sliders reach it like every copy (LightCopies.cpp ApplyLightStrength): the cutoff too, so Reach moves an inverse-square
			// stream's reach (it is Community Shaders' only lever)
			LightCopies().push_back({ .id = "stream " + id,
				.base = EditorID(base),
				.strengths = StrengthsOf(base),
				.form = copy,
				.startFade = copy->fade,
				.startRadius = copy->data.radius,
				.startCutoff = cutoff });
			gHandLight[proj->GetFormID()] = own;
			gStreamCopy[proj->GetFormID()] = copy;
			if (own && color.vanillaArt && family != Family::kNone) {
				if (auto* tint = CopyLight(own)) {
					// the sliders reach it as they reach the light it copies (a copy of ours is scaled, a record of the game's is not)
					if (const auto lc = std::ranges::find(LightCopies(), own, &LightCopy::form); lc != LightCopies().end()) {
						auto entry = *lc;
						entry.id = "tint " + id;
						entry.form = tint;
						LightCopies().push_back(std::move(entry));
					}
					gOwnTint[proj->GetFormID()] = tint;
				}
			}
			if (flame) {
				++flames;
			} else if (cone) {
				++cones;
			} else {
				++beams;
			}
			SKSE::log::info("[STREAM] {} | {} | range {:.0f} | {} {} raised: reach {:.0f} | fade {:.2f} | color {},{},{}{} | model {}",
				Label(proj), flame ? "flame spray" : cone ? "spray" :
															"bolt",
				range, own ? "its own light" : "(none of its own) the data's light",
				EditorID(base), reach, fade, copy->data.color.red, copy->data.color.green, copy->data.color.blue,
				row ? " (the data's beam row)" : "", model);
		}
		SKSE::log::info(
			"stream lights: {} flame spray(s), {} spray(s) and {} bolt(s) carry their own light, raised; {} spray(s) keep pass "
			"4's stretched copy (the Spray Lights setting's, not this one's); {} left alone; {} creature projectile(s) left to Creatures; "
			"the setting is {}",
			flames, cones, beams, kept, skipped, creatures, StreamLightsOn() ? "on" : "off");
		ApplyLightStrength(false);  // every copy at the sliders' values from the start, pass 4's and these
		WardLights();
		Load3D<RE::BarrierProjectile>::Install();  // a ward dome's light (Dynamic Wards absent)
		InstallMadeLight();                        // a shared projectile's light in its own firer's pick
		Release3D<RE::BarrierProjectile>::Install();
		// the rows along bolts, flame sprays and cones: the shared module, with Illuminated's switches, sliders and colors
		StreamRows::Host host{};
		host.rowName = "IlluminatedStreamRow";
		host.cloudName = "IlluminatedStreamCloud";
		host.rowOn = [](const StreamRows::Recipe& a_rec) { return RowOn(a_rec); };
		host.cloudOn = [](RE::FormID a_base) { return CloudOn(a_base); };
		host.brightness = []() { return BrightnessNow() * StreamStrength(); };
		host.reach = []() { return Percent("IlluminatedReach"); };
		host.flicker = []() { return FlickerOn(); };
		host.shaped = []() { return PulseRealistic(); };
		host.spellColor = [](RE::FormID a_spell) -> std::optional<RE::NiColor> { return Fade::Items::ChoiceColor(a_spell); };
		host.lighting = []() { return static_cast<int>(LightingFound()); };
		host.inverseSquare = []() { return InverseSquare(); };
		host.lightLimitFix = []() { return LightLimitFix(); };
		host.strength = [](std::uint32_t a_key) { return RowStrength(a_key); };
		// with Light Placer the shader mod's own shadow system casts a row's shadow (HerShadow.cpp carries none there)
		host.rowShadow = []() {
			return ShadowSystem() && !RecordRoute() && (SpellShadowKinds() & HandMerge::kStreams) != 0;
		};
		// her own rows first; a creature's casts no shadow of ours, as the carrier never gave it one (HandMerge::KindByOwner)
		host.seatRank = [](RE::TESObjectREFR* a_ref) {
			const auto* proj = a_ref ? a_ref->As<RE::Projectile>() : nullptr;
			const auto  shooter = proj ? proj->GetProjectileRuntimeData().shooter.get() : RE::NiPointer<RE::TESObjectREFR>{};
			if (shooter && CreatureSpells::IsCreature(shooter->As<RE::Actor>())) {
				return -1;
			}
			return shooter && shooter->IsPlayerRef() ? 0 : 1;
		};
		StreamRows::Install(host);
		StreamRows::Claim(gRows);
		NoteProjectileItems();
		ApplyStreamLights(true);
		ApplySprayColors();  // pass 4's sprays put back on their own light from the start - their rows light the length
	}

	void StreamsSaveLoading(bool a_loading) noexcept
	{
		gSaveLoading.store(a_loading, std::memory_order_relaxed);
		StreamRows::SaveLoading(a_loading);
	}

	// once a frame, on the main thread - what the loader threads left to do
	void DropStreamLights()
	{
		StreamRows::DropAll();
		{
			// a load reuses projectile ids and light addresses: no staff kept from before it
			std::lock_guard l{ gSplitLock };
			gFiredStaff.clear();
		}
		auto*           scene = LightKit::Scene();
		std::lock_guard l{ gLiveLock };
		gBeforeLoad.clear();
		for (const auto& live : gLive | std::views::values) {
			gBeforeLoad.push_back(live.ref);
		}
		ForgetIf(scene, [](const Live&) { return true; });
		gToHang.clear();
		gToDrop.clear();
	}

	void RelightWards()
	{
		std::lock_guard l{ gLiveLock };
		gToHang.insert(gToHang.end(), gBeforeLoad.begin(), gBeforeLoad.end());
		gBeforeLoad.clear();
		gStreamsAwake.store(true, std::memory_order_relaxed);
	}

	bool StreamLightsAwake()
	{
		return gStreamsAwake.load(std::memory_order_relaxed) || StreamRows::Awake();
	}

	void StreamLightsFrame()
	{
		StreamRows::Frame();  // the rows along bolts, flame sprays and cones (asleep with nothing of theirs alive)
		if (!gStreamsAwake.load(std::memory_order_relaxed)) {
			return;
		}
		std::vector<RE::FormID> hang;
		{
			std::lock_guard l{ gLiveLock };
			// about every five seconds, the lights whose 3D is gone are let go even when no cap was reached
			if (++gSweepClock >= 300 && !gLive.empty()) {
				gSweepClock = 0;
				SweepGone(LightKit::Scene());
			}
			if (gToHang.empty() && gToDrop.empty()) {
				if (gLive.empty()) {
					gStreamsAwake.store(false, std::memory_order_relaxed);
				}
				return;
			}
			auto* scene = LightKit::Scene();
			for (const auto* root : gToDrop) {
				Forget(root, scene);
			}
			gToDrop.clear();
			hang.swap(gToHang);
		}
		for (const auto id : hang) {
			// looked up now: a projectile released since its note, or of a world a save load replaced, is no reference or another one; a
			// live one is lit only when the 3D it holds now is in the world (HangLights asks its record)
			const RE::NiPointer<RE::TESObjectREFR> ref(RE::TESForm::LookupByID<RE::TESObjectREFR>(id));
			if (auto* root = ref ? ref->Get3D() : nullptr; root && root->parent) {
				HangLights(ref.get(), root);
			}
		}
	}

	// the projectile wears its own light's raised copy while this pass is on, and its own light when it is switched off; the
	// copies' colors are picked again for the settings as they are now
	void ApplyStreamLights(bool a_log)
	{
		const bool  want = StreamLightsOn();
		const auto  sc = ReadSprayChoice();
		std::size_t changed = 0, reborrowed = 0;
		for (auto& [formID, c] : gStreamColor) {
			const auto copy = gStreamCopy.find(formID);
			if (copy == gStreamCopy.end() || !copy->second) {
				continue;
			}
			// a beam with no light of its own takes the light its row's
			// settings choose NOW, at once, as its color does - raised again from that light. (No row holding = it keeps the one
			// it wears; it was never left dark by a setting before either.)
			if (const auto* now = c.borrowed ? RowLight(StreamRowFor(c.model)) : nullptr; now && now != c.borrowed) {
				auto* lit = copy->second;
				CopyLightInto(lit, now);  // the whole new light - its sound, lens flare and model too, not only its look
				const Raised r = Raise(lit, now, c.range);
				if (const auto lc = std::ranges::find_if(LightCopies(), [&](const LightCopy& a_c) { return a_c.form == lit; });
					lc != LightCopies().end()) {
					lc->base = EditorID(now);
					lc->strengths = StrengthsOf(now);
					lc->startFade = lit->fade;
					lc->startRadius = lit->data.radius;
					lc->startCutoff = r.cutoff;
				}
				c.borrowed = now;
				c.own = ColorAsMade(now);
				++reborrowed;
			}
			PickColor(c, copy->second, sc);
			if (const auto row = gRows.find(formID); row != gRows.end()) {
				row->second.color = ColorOf(copy->second);  // the row takes the color the settings pick now
				if (c.borrowed) {                           // and a borrowed light's own strength and reach (the code review)
					const auto [fade, reach] = StartOf(c.borrowed);
					row->second.fade = fade;
					row->second.reach = reach;
					row->second.strengthKey = RowStrengthKey(StrengthsOf(c.borrowed));
				}
				// a cloud takes its Streams row's light as the settings pick it now, at that light's own numbers
				if (const auto* now = c.cloud ? RowLight(StreamRowFor(c.model)) : nullptr) {
					const auto [fade, reach] = StartOf(now);
					row->second.fade = fade;
					row->second.reach = reach;
					row->second.strengthKey = RowStrengthKey(StrengthsOf(now));
				}
				StreamRows::Recolor(formID, row->second);
			}
		}
		if (reborrowed) {
			ApplyLightStrength(false, true);  // the sliders onto the new numbers (RefreshLights ran it before this pass)
			SKSE::log::info("stream lights: {} bolt(s) with no light of their own took the light their row's settings choose now", reborrowed);
		}
		for (const auto& [formID, own] : gHandLight) {
			auto*      proj = RE::TESForm::LookupByID<RE::BGSProjectile>(formID);
			const auto copy = gStreamCopy.find(formID);
			if (!proj || copy == gStreamCopy.end()) {
				continue;
			}
			// a bolt wears its own light at its own size: its row, or on Performance nothing, lights its length (one raised light
			// flooded the whole scene). One with no light of its own wears the light it borrows, unraised, while no row lights it.
			// With Flicker off its own light and the copy made from it carry no flicker bits
			HoldFlicker(own, FlickerOn());
			HoldFlicker(copy->second, FlickerOn());
			// the record's own color is vanilla's: a spell on the game's art wears a copy in its pick's color while Streams is on
			// a switched-off nature kind (NatureKind.h): its spray wears no raised or tinted copy of ours
			const bool natureOff = !LightsOff() && NatureOff(proj->GetModel() ? proj->GetModel() : "");
			auto*      worn = own;
			if (const auto tint = gOwnTint.find(formID); want && !natureOff && tint != gOwnTint.end()) {
				if (const auto c = gStreamColor.find(formID); c != gStreamColor.end()) {
					SetColor(tint->second, VanillaLook(ColorFor(c->second, sc)));
				}
				HoldFlicker(tint->second, FlickerOn());
				worn = tint->second;
			}
			auto* wanted = want && !natureOff && !PerformanceMode() && !gRows.contains(formID) ? copy->second : worn;
			if (!wanted && want && !natureOff && PerformanceMode()) {
				wanted = BorrowedLight(formID);
			}
			if (natureOff) {
				ForgetSplit(proj);
				wanted = DarkLightOf(own);  // unlit, as the switch says
			} else {
				wanted = WornWithChoice(proj, wanted);  // Choose Your Own Color: the spell's or staff's pick, or Off
			}
			if (proj->data.light != wanted) {
				proj->data.light = wanted;
				++changed;
			}
		}
		if (a_log || changed) {
			SKSE::log::info("stream lights: {}; {} projectile(s) wear {}", want ? "on" : "off", changed,
				want && !PerformanceMode() ? "their own light and a row" : "their own light");
		}
		gSprayRows = sc.on && !LightsOff();
		// a row goes with its switch (Streams, or Spray Lights for pass 4's sprays) and All lights off, at once (his 2026-10-20
		// report: All lights off left sprays lit)
		StreamRows::Refresh();
		if (!WardLightsOn()) {
			// a ward's light switched off (or Dynamic Wards there) comes off the scene node now, with every map that counts it:
			// a light only forgotten stays registered and keeps shining where its ward was, and a count left behind keeps the
			// cap full so the pass never lights anything again
			auto*           scene = LightKit::Scene();
			std::lock_guard l{ gLiveLock };
			ForgetIf(scene, [](const Live&) { return true; });  // every live entry here is a ward's
		} else {
			// a ward still up takes the sliders now, the Wards strength among them, not only the next ward raised
			std::vector<std::pair<RE::NiPointer<RE::NiPointLight>, Recipe>> lit;
			{
				std::lock_guard l{ gLiveLock };
				for (const auto& live : gLive | std::views::values) {
					const auto r = gRecipes.find(live.base);
					for (const auto& bs : live.lights) {
						auto* point = r != gRecipes.end() && bs && bs->light ? netimmerse_cast<RE::NiPointLight*>(bs->light.get()) : nullptr;
						if (point) {
							lit.emplace_back(RE::NiPointer<RE::NiPointLight>(point), r->second);
						}
					}
				}
			}
			// in a turn: the fading module's hooks write lights from other threads (LightKit.h)
			const auto turn = LightKit::Turn();
			for (const auto& [light, recipe] : lit) {
				DressWard(light.get(), recipe);
			}
		}
	}
}
