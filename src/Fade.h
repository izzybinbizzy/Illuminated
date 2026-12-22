// The fading module (Illuminated and RELight - Spell Lighting NG carry identical copies; FadeConfig.h and FadeDevBench.cpp are each mod's own)
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see the LICENSE file and the notice at the top of main.cpp.
//
// What the files share. The file map is at the top of FadeMain.cpp.

#pragma once

#include "FadeGlow.h"
#include "FadeSettingsText.h"
#include "LightMath.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>

namespace Fade
{
	using LightKit::StringHash;  // LightMath.h: std::string keys looked up by std::string_view without a temporary string
	using LightKit::StringMap;

	using LightKit::Lower;  // LightMath.h: the one lower-casing helper

	// A path as UTF-8 text. path::string() converts to the ANSI code page on Windows and THROWS for a name that code
	// page cannot show (a Japanese file name on a Western system); this cannot.
	[[nodiscard]] inline std::string PathText(const std::filesystem::path& a_path)
	{
		const auto u = a_path.generic_u8string();
		return std::string(u.begin(), u.end());
	}

	// ------------------------------------------------------------------ FadeSettings.cpp: the settings (FadeSettingsText.h)
	// The one shared copy lives in FadeSettings.cpp behind a lock: the menu (render thread) and DevBench (its own thread)
	// change it while the main thread reads it every frame, so everyone works on a copy. The debug log's switch, read by the
	// per-call hooks, is kept beside it as an atomic, so those hooks never lock or copy.
	[[nodiscard]] Settings Config();                                           // a copy, safe from any thread
	void                   WatchHands();                                       // data load: the events that wake the hands' pass
	void                   WakeHands() noexcept;                               // any thread: the hands' pass runs next frame
	void                   HandLit(const RE::TESObjectREFR* a_ref) noexcept;   // any thread: this caster's hand has a new casting light
	[[nodiscard]] bool     HandsAsleep() noexcept;                             // the hands' pass is asleep (DevBench)
	[[nodiscard]] bool     ShaderGlowsWanted() noexcept;                       // a hand whose glow the shader update could fade
	[[nodiscard]] bool     EffectsWanted() noexcept;                           // any thread: an effect's update has fading work
	[[nodiscard]] bool     ReapplyWanted() noexcept;                           // any thread: the cell's animation call has fading work
	void                   SetConfig(const Settings& a_settings);              // replaces it whole; live on the next frame
	bool                   ApplySetting(std::string_view a_key, int a_value);  // one Fading.ini line; false if unknown
	[[nodiscard]] bool     DebugLogOn() noexcept;                              // lock-free
	void                   LoadSettings();
	void                   SaveSettings();
	[[nodiscard]] bool     FilesUnread() noexcept;                                   // any thread: Fading.ini or Lights by Item could not be read whole - nothing of it saved this session
	[[nodiscard]] bool     FadingUnread() noexcept;                                  // any thread: Fading.ini alone (the Fading and HUD pages' file)
	[[nodiscard]] bool     FadingDamaged() noexcept;                                 // any thread: Fading.ini held only for a few letters that are not UTF-8 - its values used
	void                   BeforeShaderDetach(RE::ShaderReferenceEffect* a_effect);  // any thread, the plugin's Detach (0x27) hook before the original: the glow put back, its entry dropped
	void                   ShaderDetachHooked() noexcept;                            // the plugin, once its Detach hook is installed: only then is a glow dimmed

	// the Debug page's preview: never saved. The menu (or DevBench) sets it; the next frame reads it.
	struct Preview
	{
		std::atomic<bool>  on{ false };
		std::atomic<float> fraction{ 0.5f };                // every tracked hand shows this charge instead of its own
		std::atomic<bool>  pulse{ false }, flare{ false };  // one-shot: start a pulse / flare on every tracked hand
	};
	[[nodiscard]] Preview& PreviewState();

	// ------------------------------------------------------------------ FadeEditorIDs.cpp: names from powerofthree's Tweaks (REQUIRED)
	// Tweaks keeps every form's editor ID (its Load EditorIDs, on by default) and exports GetFormEditorID; a working Native EditorID Fix
	// is taken in its place (Po3Tweaks::Judge), so it is never a missing dependency; no recorder of ours (rule
	// file 2 rule 19c, requirements over rebuilds). RememberEditorID names only our own in-memory copies
	void                      RememberEditorID(const RE::TESForm* a_form, const char* a_id) noexcept;
	void                      ForgetPassEditorIDs();                // after data load: our copies' names the passes needed are let go
	[[nodiscard]] std::string EditorID(const RE::TESForm* a_form);  // "" when unknown (a copy: the table may be rewritten)
	[[nodiscard]] std::string Label(const RE::TESForm* a_form);     // "Name [EditorID] Skyrim.esm|0004E4EE" for the log

	// ------------------------------------------------------------------ FadeRules.cpp: rule files
	void                                   LoadRules();  // at data load, after the settings
	[[nodiscard]] Verdict                  Judge(const RE::TESObjectWEAP* a_weapon, const RE::EnchantmentItem* a_ench, const Settings& a_settings);
	void                                   ForgetRuleMatches();  // a game loads: the forms made in play are new ones
	[[nodiscard]] std::uint32_t            RulesGeneration();    // changes whenever the rule files are read again
	[[nodiscard]] std::size_t              RuleCount();
	[[nodiscard]] std::size_t              RuleFileCount();
	[[nodiscard]] std::vector<std::string> RuleProblems();  // a copy: the menu reads it while a reload may run

	// ------------------------------------------------------------------ FadeSpells.cpp: spells in hand
	[[nodiscard]] Kind KindOf(const RE::MagicItem* a_item);  // its strongest effect's kind; Element::kOther, no school, for none
	// a soul trap effect: the Soul Trap archetype, or - as every vanilla one is - a Script effect whose editor ID says so
	[[nodiscard]] bool IsSoulTrap(const RE::EffectSetting* a_effect);
	// this frame, every tracked actor's spell hands: their lights and glow follow the caster's magicka (from UpdateHands,
	// under its lock)
	struct SpellHand
	{
		const RE::SpellItem* spell{ nullptr };
		float                fraction{ 1.0f };
		float                current{ 0.0f }, max{ 0.0f };  // magicka
		RE::NiAVObject*      nodes[2]{};                    // the hand's magic node, third and first person
		RE::NiPointLight*    casterLight{ nullptr };        // the game's casting light (the effect's hand light)
	};
	[[nodiscard]] bool ReadSpellHand(RE::Actor* a_actor, bool a_left, SpellHand& a_out);
	// where a spell hand's lights are: its magic node in each view the actor has (the player's first person too), and the game's
	// casting light - the fading pass and Lights by Item reach the same lights
	void SpellHandLights(RE::Actor* a_actor, bool a_left, RE::NiAVObject* (&a_nodes)[2], RE::NiPointLight*& a_casterLight);

	// ------------------------------------------------------------------ FadeCharge.cpp: what a hand holds
	struct Reading
	{
		const RE::TESObjectWEAP*   weapon{ nullptr };
		const RE::EnchantmentItem* ench{ nullptr };
		const RE::ExtraDataList*   instance{ nullptr };  // which copy of the weapon: a swap to an identical one is still a swap
		bool                       tracked{ false };     // false: nothing of ours to do with this hand
		bool                       bound{ false };
		float                      fraction{ 1.0f };
		float                      current{ 0.0f }, max{ 0.0f };  // charge points, or seconds for a bound weapon
	};

	[[nodiscard]] Reading ReadHand(RE::Actor* a_actor, bool a_left);
	// main thread: the enchantment on the weapon in this hand, one made at the table first; null for a staff, a bound weapon or none
	[[nodiscard]] const RE::EnchantmentItem* HeldEnchantment(RE::Actor* a_actor, bool a_left);

	// ------------------------------------------------------------------ FadeLights.cpp: the lights on a weapon
	// the weapon's 3D in a biped: a left-hand weapon sits in the shield slot, a right-hand one in its type's slot (main thread)
	[[nodiscard]] RE::NiAVObject* WeaponPart(RE::Actor* a_actor, bool a_firstPerson, bool a_left, const RE::TESForm* a_weapon);
	void                          UpdateHands(float a_delta);  // every frame, from the player's update
	// the roots an actor's weapon-hand enchantment effects hang their lights on - the fading pass's own, or (Fading off, the
	// weapon exempt) Lights by Item's own record the effect hooks keep (under its lock: Lights by Item asks from inside the pass)
	[[nodiscard]] std::vector<RE::NiAVObject*> EffectRootsOf(const RE::Actor* a_actor, bool a_left);
	// a light a plugin hangs for a hand away from that hand's own 3D (Illuminated's first-person weapon and art lights sit on the
	// body node: the arms are not posed there) - the fading pass and Lights by Item reach it as the hand's this frame (main thread)
	void                                              NoteHandLight(const RE::Actor* a_actor, bool a_left, RE::NiPointLight* a_light);
	[[nodiscard]] const std::vector<RE::NiAVObject*>& NotedLightsOf(const RE::Actor* a_actor, bool a_left);               // this frame's, under gLock (Items::Apply)
	void                                              AfterReferenceEffect(RE::ReferenceEffect* a_effect, bool a_own3D);  // after the effect's own update; a_own3D: search
																														  // the effect's own model too
	void AfterCaster(RE::ActorMagicCaster* a_caster);                                                                     // after a hand caster's update: Lights by Item's choices again on its lights
	void AfterShaderEffect(RE::ShaderReferenceEffect* a_effect);                                                          // after the game animates an enchantment's shader
#ifdef FADE_DEBUG_PAGE
	// the testing DLL's count of which thread the game runs each write hook on (CodeRabbit's off-main-thread points): calls on
	// the main thread and calls on any other, per site, read by inspect
	enum class HookSite : std::uint8_t
	{
		kReferenceEffect,
		kCaster,
		kShaderEffect,
		kFleshPlacer,
		kHudDraw,
		kCount
	};
	// [main, other] per site
	using HookCounts = std::array<std::array<std::uint64_t, 2>, static_cast<std::size_t>(HookSite::kCount)>;
	void                     NoteHookThread(HookSite a_site) noexcept;
	[[nodiscard]] HookCounts HookThreads() noexcept;
#endif
	void ReapplyAll();                                                   // after a cell's light animation: this frame's numbers again, every hand's
	void Rebase(RE::NiPointLight* a_light, float a_ratio, float a_now);  // the plugin's Brightness moved a steady light
	// the fading lock, for a pass that writes lights and rebases them in one step, so no hand pass reads a light in between. Taken
	// before a LightKit::Turn (LightKit.h's order); RebaseHeld, OwnFadeHeld and GiveBackHeld only while it is held
	[[nodiscard]] std::unique_lock<std::mutex> Writing();
	void                                       RebaseHeld(RE::NiPointLight* a_light, float a_ratio, float a_now);
	// a light's fade as its owner left it: a_now, what it holds, unless that is the pass's own write or an item's Off
	[[nodiscard]] float OwnFadeHeld(RE::NiPointLight* a_light, float a_now);
	// a light whole as its owner left it (fade, reach, cutoff, color), the item's choice and the pass's writes off it, and let go. For a plugin's
	// pass that takes a light's values for its own and may meet one after these two wrote it. It reports each write: never inside that pass's lock
	void GiveBackHeld(RE::NiPointLight* a_light);
	void ReleaseAll();  // every light back as we found it
	// Lights by Item wrote this light (FadeItems.cpp, under gLock): the fading pass and Brightness keep their own base
	void NoteItemWrite(RE::NiPointLight* a_light, float a_fadeBefore, float a_fadeAfter, const RE::NiColor& a_colorBefore,
		const RE::NiColor& a_colorAfter);

	struct HandView
	{
		std::string actor, weapon, enchantment, why;
		bool        left{ false }, bound{ false }, exempt{ false }, spell{ false }, player{ false };
		float       fraction{ 1.0f }, current{ 0.0f }, max{ 0.0f };
		float       hudFraction{ 1.0f };  // what the HUD's gem shows (a bound weapon: its spell's whole time - Glow::HudFraction)
		float       brightness{ 1.0f }, reach{ 1.0f }, cool{ 0.0f };
		std::size_t lights{ 0 }, roots{ 0 };
	};
	[[nodiscard]] std::vector<HandView> Snapshot();  // the Debug page and DevBench (takes the per-frame lock)
	struct LightNow
	{
		float fade{ 0.0f }, base{ 0.0f }, radius{ 0.0f };
		bool  frozen{ false };
	};
	[[nodiscard]] std::vector<LightNow>                LightsNow();  // every light being scaled: what it held after our last write, and its base
	[[nodiscard]] std::size_t                          ScaledLightCount();
	[[nodiscard]] std::size_t                          DimmedGlowCount();  // enchantment shaders and art swirls being dimmed
	[[nodiscard]] std::vector<std::pair<float, float>> ArtNow();           // each art mesh's emissive scale: its base, and what we wrote
	[[nodiscard]] std::size_t                          FrozenLightCount();

	// The HUD (the charge gems, and the bars offered to Reticle Arcs), published once a frame at the end of UpdateHands: the
	// render thread and Reticle Arcs' updates read this small copy and never wait on the per-frame pass. [0] is the player's
	// left hand, [1] the right.
	struct HudHand
	{
		bool       shown{ false };  // a tracked spell or weapon in that hand that fades (not left alone)
		bool       spell{ false }, bound{ false };
		float      fraction{ 1.0f };
		bool       lit{ false };  // a light of that hand was found this frame: `color` is its color (top channel 1)
		RE::FormID weapon{ 0 };
		Glow::Rgb  color{};
	};
	struct HudState
	{
		bool                   gems{ false };       // the gems' switch (and the module is on)
		bool                   drawn{ false };      // the player's weapons or spells are out
		bool                   hudHidden{ false };  // a HUD toggle mod has hidden the game's HUD
		float                  gemSize{ 1.0f }, gemOpacity{ 0.9f };
		bool                   gemPercent{ true };
		bool                   gemFull{ false };                           // a gem at full charge too (the HUD page's Show at full charge)
		Glow::GemPlace         gemPlace{ Glow::GemPlace::kChargeMeters };  // the HUD page's Gem place
		Glow::HudBoxes         boxes{};                                    // where the HUD draws its charge meters and bars (ReadHudBoxes)
		float                  low{ 0.15f };                               // the sputter point: under it a Reticle Arcs bar reads low
		std::array<HudHand, 2> hands{};
		bool                   shoutLit{ false };  // the shout the player has ready carries a light: `shoutColor` is its color
		Glow::Rgb              shoutColor{};
	};
	[[nodiscard]] HudState Hud();
	// a spell's magicka is not a gem's; a full weapon shows nothing unless Show at full charge is on
	[[nodiscard]] inline bool GemShows(const HudState& a_hud, const HudHand& a_hand) noexcept
	{
		return a_hud.gems && a_hud.drawn && a_hand.shown && !a_hand.spell && (a_hand.fraction < 0.995f || a_hud.gemFull);
	}
	// a game menu is open (inventory, map, dialogue, the console ...): the HUD elements hide, as the game's own HUD does.
	// Kept by a menu open / close watcher (FadeMenu.cpp), read by the render thread
	[[nodiscard]] bool MenusHideHud() noexcept;

	// ------------------------------------------------------------------ FadeTuning.cpp: the all-in-one advanced settings file
	// (every value worth tuning that the menu does not show, one file, a section per category). A value is
	// registered with its default and range before Load (data load); Load reads the file, then the player's Custom file, and writes
	// the file again only when it is missing or older than this layout (its values kept; never the Custom file). A
	// key that was renamed names its old name (a_was): a file that still carries the old line keeps its value, written again under
	// the new name (the rule for any renamed setting: write the new, read both).
	namespace Tuning
	{
		void                      Register(std::string_view a_section, std::string_view a_key, float a_default, float a_lo, float a_hi, std::string_view a_note,
			std::atomic<float>& a_value, std::string_view a_was = {});
		void                      Load();
		[[nodiscard]] std::string Unread();            // any thread, after Load: the files there but not read whole, by name, or empty - their values not used
		[[nodiscard]] bool        Damaged() noexcept;  // any thread, after Load: a file read with a few letters that are not UTF-8 - its readable values used
		// the fading module's own: [Fading] (Glow::Tuning's values the menu does not show) and [HUD] (where the HUD sits)
		inline std::atomic<float>  gMinReach{ 0.35f }, gPulseSeconds{ 0.30f }, gFlareSeconds{ 0.70f }, gFallSeconds{ 0.15f }, gRiseSeconds{ 0.35f };
		inline std::atomic<float>  gGemDistance{ 215.0f }, gGemHeight{ 62.0f };
		[[nodiscard]] inline float Get(const std::atomic<float>& a_v) noexcept { return a_v.load(std::memory_order_relaxed); }
	}

	// FadeItems.cpp: Lights by Item
	namespace Items
	{
		// a light that wears a choice's color: that color, and the light's own under it
		struct Worn
		{
			RE::NiColor own{}, choice{};
		};
		[[nodiscard]] std::optional<Worn> WornOn(RE::NiPointLight* a_light);  // under gLock; none: no choice colors it
		// under gLock: a light's fade without the 0 an Off wrote on it: a_now, what it holds, unless that is the Off's own write
		[[nodiscard]] float UnderOff(RE::NiPointLight* a_light, float a_now);
		// under gLock: an Off holds the light at the 0 it wrote
		[[nodiscard]] bool OffHeld(RE::NiPointLight* a_light);
		// under gLock: the plugin's Brightness moved a steady light, so the fade kept under its Off moves too (RebaseHeld)
		void RebaseUnder(RE::NiPointLight* a_light, float a_ratio);
		// under gLock: what a choice wrote on it comes off, until the next Apply puts the choice on again (GiveBackHeld)
		void GiveBack(RE::NiPointLight* a_light);

		void                                     BuildCatalog();                                                     // data load, main thread: every spell, staff and enchanted / bound weapon, for the search
		void                                     Load();                                                             // data load: the choices in Mod::kItemsPath
		void                                     Apply();                                                            // every frame, main thread, last in the fading pass: each choice onto the lights at its hand
		void                                     Reapply();                                                          // under gLock, after ReapplyAll wrote the lights again: this frame's choices once more
		void                                     ReapplyUnder(RE::NiAVObject* a_root);                               // under gLock, after Light Placer animated an effect's or a caster's lights: the same under one root
		[[nodiscard]] bool                       Holding() noexcept;                                                 // a choice is on a light now (any thread)
		[[nodiscard]] bool                       AnyChoice() noexcept;                                               // a choice is saved, whoever's it may reach (any thread)
		[[nodiscard]] std::optional<RE::NiColor> ChoiceColor(RE::FormID a_id);                                       // main thread: an item's own color, black when off, none on Auto
		bool                                     SetFromText(RE::FormID a_id, std::string_view a_choice);            // "auto", "off" or "r,g,b", as the menu would
		void                                     SetAutoColor(RE::FormID a_id, std::optional<RE::NiColor> a_color);  // another mod's own pick, worn while the item is on Auto
		void                                     ListenChoices(void (*a_changed)());                                 // data load: called when the choices change, main thread inside the fading pass's lock - only note it
		void                                     Release();                                                          // every light back as its owner left it (a load)
		void                                     Render();                                                           // the Choose Your Own Color list
		[[nodiscard]] bool                       Unread() noexcept;                                                  // any thread: the file is there and was not read whole
		[[nodiscard]] bool                       Damaged() noexcept;                                                 // any thread: held only for a few letters that are not UTF-8 - its choices used
	}

	// ------------------------------------------------------------------ FadeMenu.cpp
	void RegisterMenu();

	// ------------------------------------------------------------------ FadeArcs.cpp: the bars offered to Reticle Arcs
	void RegisterArcBars();  // SKSE's post-load: Reticle Arcs takes add-on bars only then (its log says how many it took)

	// ------------------------------------------------------------------ FadeDevBench.cpp
	void OfferToDevBench();
	void RulesLoaded();

	// ------------------------------------------------------------------ FadeMain.cpp: called by the plugin's main.cpp
	void OnPluginLoad();  // SKSE's post-load (every plugin loaded, the game's data not read yet)
	void OnPostLoad();
	// Reticle Arcs is loaded: the module's bars are offered to it (FadeArcs.cpp) - the module draws no reticle of its own.
	// Read once at OnPluginLoad; any thread may ask
	[[nodiscard]] bool OtherReticleLoaded();
	void               OnDataLoaded();
	void               OnGameLoading();  // a save is about to load, or a new game starts
}
