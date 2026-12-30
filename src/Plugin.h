// Illuminated - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// What the files share. Each block below names the file that defines it; a helper that only one
// file uses lives in that file and is not listed here.

#pragma once

#include "ConfigText.h"
#include "GroundElement.h"
#include "LightKit.h"

namespace Plugin
{
	namespace fs = std::filesystem;

	// ------------------------------------------------------------------ rules more than one file reads
	constexpr std::string_view kOurFolder = "Illuminated";
	// Data\SKSE\Plugins\Illuminated: the settings, the presets, the translation and the Streams rows
	[[nodiscard]] inline fs::path OurFolder() { return fs::current_path() / "Data" / "SKSE" / "Plugins" / std::string(kOurFolder); }

	using LightKit::Relaxed;  // a value one thread writes and another reads (LightKit.h)

	// the mod's own values in the advanced settings file (Fade::Tuning; registered in main.cpp)
	inline std::atomic<float> gNearby{ 2800.0f };          // [Lights] NearbyDistance: Hand lights for - Everyone nearby
	inline std::atomic<float> gGroundLightsOn{ 1.0f };     // [Vanilla and ENB] GroundLights
	inline std::atomic<float> gGroundLightVRHand{ 0.0f };  // [Vanilla and ENB] GroundLightAtVRHand - VR only
	inline std::atomic<float> gArtLightsOn{ 1.0f };        // [Vanilla and ENB] ArtLights
	inline std::atomic<float> gVanillaSaturation{ 1.4f };  // [Vanilla and ENB] VanillaColorStrength - Vanilla only
	inline std::atomic<float> gVanillaStrength{ 1.35f };   // [Vanilla and ENB] VanillaBrightness - Vanilla only

	// ------------------------------------------------------------------ Text.cpp: small text helpers
	using LightKit::Lower;  // LightMath.h: the one lower-casing helper
	[[nodiscard]] std::string NormalPath(std::string_view a_path);
	[[nodiscard]] bool        Contains(std::string_view a_text, std::string_view a_part);
	using ConfigText::ParseFloat;  // ConfigText.h (game-free): a number only when the whole field is one
	using ConfigText::ParseInt;
	using ConfigText::Split;
	using ConfigText::Trim;

	// fire, frost or shock, read off an editor ID (the spray and stream passes)
	enum class Family
	{
		kNone,
		kFire,
		kFrost,
		kShock
	};
	// frost / ice, then flame / fire, then shock / lightning (+ spark / storm with a_sparkStorm); "voice" is read past first, so a
	// fire shout (VoiceFireBreath...) is never frost by its "ice"
	[[nodiscard]] Family FamilyOf(std::string_view a_editorID, bool a_sparkStorm);
	// projectiles that spray but are no spell (a trap's spotlight, a cloak's): passes 4 and 6 leave them alone
	inline constexpr std::array<std::string_view, 2> kNotSpellProjectiles{ "trapspotlightprojectile",
		"sum_any_projectile_defaultcloakprojectile" };
	// the creature bolts, cones and breaths Creatures 1.1 lights, by EditorID (lower case): passes 4 and 6 leave them alone
	inline constexpr std::array<std::string_view, 8> kCreatureProjectiles{ "shockboltaimdwarvenspider", "dragonicespikevolleyprojectile",
		"dragonicespikevolleyprojectile_aos", "dragonvoicealduinendtimesprojectile", "dragonfireprojectile02", "duncgalduinfireprojectile",
		"dragonfrostprojectile01", "dragonfrostprojectile01_aos" };

	// ------------------------------------------------------------------ Lighting.cpp: which lighting the game draws with
	enum class Lighting : int
	{
		kShaders = 0,  // Community Shaders: inverse square lights, as the configs are made
		kEnb = 1,      // an ENB: the game's own lighting, every light drawn plain
		kVanilla = 2,  // the game's own lighting, every light drawn plain
	};

	void                      ReadLighting();   // data load, before pass 0
	[[nodiscard]] Lighting    LightingFound();  // never picked by the player
	[[nodiscard]] const char* LightingName(Lighting a_lighting);
	[[nodiscard]] bool        InverseSquare();            // lights are drawn inverse square (Community Shaders); off it, LightKit::PlainOf
	[[nodiscard]] bool        LightLimitFix();            // CommunityShaders.dll is loaded: a light of ours carries Light Limit Fix's words, inverse square or not
	bool                      ReadShadowSystemAgain();    // after a loading screen, on the main thread: true when the shader mod's local shadows were switched off
	[[nodiscard]] bool        ShadowSystemSwitchedOff();  // a menu closed, on the main thread: the same, once the shader mod's settings were saved
	[[nodiscard]] bool        ShadowSystem();             // Open Shaders, or Bottled Shaders with Local Light Shadows on: a shadow light of ours past the game's four slots stays lit
	[[nodiscard]] std::string LightingReport();

	// ------------------------------------------------------------------ EditorIDs.cpp: editor IDs, through the fading module
	// (powerofthree's Tweaks, required; our own copies' names - Fade.h)
	void                      RememberEditorID(const RE::TESForm* a_form, const char* a_id);
	[[nodiscard]] std::string EditorID(const RE::TESForm* a_form);
	[[nodiscard]] std::string Label(const RE::TESForm* a_form);

	// ------------------------------------------------------------------ Settings.cpp: the menu's settings (Illuminated only)
	using ConfigText::Clause;  // a GetGlobalValue item of a light's conditions (ConfigText.h)

	struct Setting
	{
		std::string              id, ini, page, group, sub, label, follows;  // follows: the setting it is drawn beside
		bool                     isChoice{ false }, isSlider{ false }, restart{ false }, autoAll{ false };
		std::vector<std::string> choices, tips, needs, autoPlugins;
		int                      defaultValue{ 0 };
		Relaxed<int>             value{ 0 };                                    // the menu (render thread) sets it, the main thread reads it
		int                      minValue{ 0 }, maxValue{ 1 }, stepValue{ 1 };  // a slider's range and step (percent)
		RE::TESGlobal*           global{ nullptr };
	};

	struct MenuNote
	{
		std::string page, group, label, text;
	};

	// the strengths beside the two main sliders (his "All four", and Ground effects): which one a light copy answers to (lagen.row_kind)
	enum class LightKind : std::uint8_t
	{
		kOther,  // Brightness alone
		kExplosion,
		kGlow,  // glows on people: cloaks, flesh spells, FEC's bodies
		kEnchanted,
		kGround  // spells left on the ground: a row whose every model is a hazard's
	};
	inline constexpr std::size_t kLightKinds = 5;  // the arrays indexed by LightKind

	// the Configs options' own Strength sliders a light copy answers to (lagen option_strengths_of): their settings' indices
	struct OptionSet
	{
		std::array<std::uint16_t, 4> index{};
		std::uint8_t                 count{ 0 };
	};

	// one in-memory copy of a light a config names; the sliders set its fade, radius and cutoff (LightCopies.cpp)
	struct LightCopy
	{
		std::string            id, base;
		float                  fade{ 0.0f };               // the config's own fade, or 0: the base light's
		int                    radius{ 0 };                // the config's own radius, or 0: the base light's
		float                  cutoff{ 0.0f };             // the config's own inverse-square cutoff, or 0: the base light's
		bool                   flicker{ false };           // its lights flicker (a fadeController): Brightness is applied as they are drawn
		LightKind              kind{ LightKind::kOther };  // the strength it answers to beside Brightness (Settings.cpp KindStrength)
		GroundElement::Element element{};                  // a ground spell's element (its kind= after "ground-"): [Ground Effects]
		OptionSet              strengths{};                // the options' Strength sliders it answers to, on top of its kind's
		std::string            strengthIds{};              // its strengths= line, read into strengths once every settings file is read
		RE::TESObjectLIGH*     form{ nullptr };
		float                  startFade{ 0.0f };
		std::uint32_t          startRadius{ 0 };
		float                  startCutoff{ 0.0f };  // 0: not an inverse-square light, its falloff is left alone
		// pass 0's copy of a game magic light (LightSettings.cpp): the game's own light, and the look the copy was made with -
		// with every Illuminated light off the copy wears the game's own look, and its made look again after
		const RE::TESObjectLIGH* original{ nullptr };
		RE::OBJ_LIGH             madeData{};
	};

	// what pass 0 gives a light copy made from one of the game's 20 magic lights (LightSettings.cpp): the dynamic flag and the
	// flicker strength a Light Placer config cannot state, on our copy - the game's record itself is never written
	struct PassZeroLook
	{
		bool  dynamic{ false };
		float flickerIntensity{ 0.0f };
		float flickerMovement{ 0.0f };
	};
	[[nodiscard]] const PassZeroLook* PassZeroLookOf(const RE::TESObjectLIGH* a_record);  // nullptr: not one of the 20

	struct SprayMarker
	{
		std::string                      name;
		std::vector<std::vector<Clause>> when;
		std::string                      values;  // key=value;key=value
	};

	using ConfigText::ParseConditions;  // ConfigText.h (game-free)
	// a_artifact: the holder's weapon is a Daedric artifact (ArtLights.cpp), so the artifact clause holds (ConfigText.h)
	[[nodiscard]] bool                            ConditionsHold(const std::vector<std::vector<Clause>>& a_tests, bool a_artifact = false);
	void                                          LoadSettings();
	void                                          ApplyGlobals();
	[[nodiscard]] bool                            SetLightPlacerRoute(bool a_lightPlacerDraws);  // the route global every Light Placer row waits on; false = it could not be made
	void                                          SaveSettings();
	[[nodiscard]] bool                            IniUnread() noexcept;   // the settings file is there and was not read whole: nothing saved this session
	[[nodiscard]] bool                            IniDamaged() noexcept;  // held only for a few letters that are not UTF-8: its values are used
	void                                          SetSetting(std::size_t a_index, int a_value, bool a_save = true);
	[[nodiscard]] std::vector<Setting>&           Settings();
	[[nodiscard]] const std::vector<MenuNote>&    Notes();
	[[nodiscard]] const std::vector<SprayMarker>& SprayMarkers();
	[[nodiscard]] bool                            PluginLoaded(std::string_view a_plugin);
	[[nodiscard]] bool                            PraedyStavesLoaded();                                                               // a Praedy's Staves AIO plugin or one of its patches loads
	[[nodiscard]] bool                            PluginLoadedStartingWith(std::initializer_list<std::string_view> a_lowerPrefixes);  // lower-case name starts: a mod shipped under several plugin names
	[[nodiscard]] bool                            SettingAvailable(const Setting& a_setting);
	[[nodiscard]] int                             AllowedValue(const Setting& a_setting, int a_value);  // clamped, and on a slider's step
	[[nodiscard]] int                             SettingValue(std::string_view a_id, int a_fallback);
	[[nodiscard]] float                           KindStrength(LightKind a_kind);       // Configs > a kind's Strength: 1 = as made
	[[nodiscard]] float                           StreamStrength();                     // Configs > Streams' Strength: the rows and the clouds
	[[nodiscard]] OptionSet                       OptionSetOf(std::string_view a_ids);  // "id|id": the option Strength sliders among them
	[[nodiscard]] float                           OptionScale(const OptionSet& a_set);  // their values multiplied: 1 = as made
	[[nodiscard]] bool                            LightsOff();                          // Performance > all of Illuminated's lights off (his switch)
	[[nodiscard]] bool                            StrangeRunesHands();                  // Strange Runes loaded and its switch on: its runes light the hands
	[[nodiscard]] bool                            HandLightsOn();                       // Lights > Hand lights: off, every spell keeps the game's own casting light
	[[nodiscard]] bool                            HandAndStaffShadows();                // the light of the hands and what they hold casts a shadow (HerShadow.cpp)
	[[nodiscard]] std::uint32_t                   SpellShadowKinds();                   // Shadows > Spells: the ticked kinds' bits (HandMerge.h)
	[[nodiscard]] bool                            BurnEmBannersLightsItself();          // its switch on: Burn'em Banners' own banner light, not ours
	[[nodiscard]] bool                            PulseRealistic();                     // Dynamic Lighting is Realistic: hand lights and rows pulse in their kind's shape (Pulse.h)
	[[nodiscard]] bool                            PerformanceMode();                    // Performance > Quality is on Performance: the rows of lights go, hand lights for the player and followers
	[[nodiscard]] std::size_t                     GlowLimit();                          // Performance > Limit glows on people: the most glows on people lit at once (no limit: the type's max)
	[[nodiscard]] bool                            RegisterEditorID(RE::TESForm* a_form, const std::string& a_id);
	[[nodiscard]] std::vector<LightCopy>&         LightCopies();
	void                                          MakeLightCopies();         // LightCopies.cpp
	void                                          KeepCopiesOutOfPortals();  // LightCopies.cpp: once, before a game loads
	void                                          TakeEnbShaderLights();     // Settings.cpp: once, before a game loads - ENB Lights For Effect Shaders' light off our shaders
	void                                          NoteSpellHazards();        // LightCopies.cpp: the hazard tint's tables, while editor IDs are kept
	[[nodiscard]] float                           BrightnessNow();           // LightCopies.cpp: Brightness x Vanilla's strength, as the copies take it
	// StreamLights.cpp: pass 6 - each spray, stream and bolt keeps its own light record and wears a row of small lights along it
	// (his stream rule), and a ward dome's light when Dynamic Wards is not here
	void               StreamLights();
	[[nodiscard]] bool StreamLightsOn();                                                                 // StreamLights.cpp: the setting
	void               ApplyStreamLights(bool a_log);                                                    // StreamLights.cpp: the setting, on or off
	void               DropStreamLights();                                                               // a game loads, or a new one starts: every row and ward light the old game had
	void               RelightWards();                                                                   // main thread: a save failed to load, so the wards lit before it are lit again
	void               StreamsSaveLoading(bool a_loading) noexcept;                                      // true at kPreLoadGame, false at the post-load: no 3D load noted between
	void               StreamLightsFrame();                                                              // StreamLights.cpp: once a frame, what a loader thread left to do
	void               ApplyLightStrength(bool a_log, bool a_quiet = false);                             // LightCopies.cpp: the sliders onto the copies (a flicker's Brightness as it is drawn); a_quiet: a daylight step, no log line
	void               RequestRefresh();                                                                 // LightCopies.cpp: RefreshLights at the next frame, on the main thread
	void               NoteFadeWrite(const RE::NiPointLight* a_light, float a_before, float a_after);    // LightCopies.cpp: the fading module wrote it (never scaled twice)
	void               NoteReachWrite(const RE::NiPointLight* a_light, float a_before, float a_after);   // LightCopies.cpp: the same for the reach (nothing to do here)
	void               NoteCutoffWrite(const RE::NiPointLight* a_light, float a_before, float a_after);  // LightCopies.cpp: the same for the cutoff (nothing to do here)
	void               RegisterMenu();                                                                   // Menu.cpp
	void               RegisterMenuTail();                                                               // Menu.cpp: the last page, after the fading module's pages
	bool               ShowTestPopup(int a_button);                                                      // Menu.cpp, devbench only: open the Settings popup of the n-th switch on the test page, once
	std::string        ShowTestPage(int a_page);                                                         // Menu.cpp, devbench only, never saved: a menu page in a window of its own (-1 closes)
	void               OfferToDevBench();                                                                // DevBench.cpp: the settings and the light copies, for a test bench
	void               RefreshLights();                                                                  // EffectLights.cpp: the sliders and passes 1, 2 and 6 again, for the settings as they are now

	// LightCopies.cpp: the fading module or an item's choice colored this light (nothing to do here)
	void NoteColorWrite(const RE::NiPointLight* a_light, const RE::NiColor& a_before, const RE::NiColor& a_after);

	// ------------------------------------------------------------------ Configs.cpp: each config light, for the game's own light records
	struct ConfigLight
	{
		std::string                          light;  // the light copy it names (an IlluminatedLight editor ID)
		std::uint8_t                         r{ 0 }, g{ 0 }, b{ 0 };
		bool                                 hasColor{ false };      // false: the copy's own color
		bool                                 portalStrict{ false };  // kept inside its cell, as Light Placer keeps it
		bool                                 linear{ false };        // the row's Linear falloff, as Light Placer draws it
		float                                size{ 0.0f };           // the row's own light size (0: the record's), as Light Placer reads it
		std::optional<RE::NiPoint3>          at;                     // the row's measured point on its model (a staff's tip), none for the origin
		bool                                 controller{ false };    // a fadeController drives its fade
		bool                                 flash{ false };         // that controller is a one-off flash (it ends at 0), not a flicker
		float                                meanFade{ 0.0f };       // the controller's fade, averaged over the time it runs
		std::vector<std::pair<float, float>> keys;                   // a flicker's keys (time, fade), sorted - empty for a flash or none
		std::uint8_t                         interpolation{ 1 };     // 0 step, 1 linear, 2 cubic (the controller's "interpolation")
		std::vector<std::vector<Clause>>     test;                   // the settings it waits on (ParseConditions)
	};
	using ConfigEntry = std::vector<ConfigLight>;
	using ConfigLightMap = std::unordered_map<std::string, std::vector<std::shared_ptr<const ConfigEntry>>>;  // model -> its entries
	void                                KeepConfigLights(bool a_keep);                                        // before ReadCoverage: keep every light row too, per model
	[[nodiscard]] const ConfigLightMap& ConfigLights();
	void                                DropConfigLights();  // once the record lights are made
	// a beam's row out of the Streams folder whose settings hold now (lagen move_beams), or nullptr - pass 6's color for it
	[[nodiscard]] const ConfigLight* StreamRowFor(const std::string& a_model);
	// a cone whose Streams row is marked "cloud" (lagen): pass 6 holds its one light where the cloud is, after the cone too
	[[nodiscard]] bool CloudModel(const std::string& a_model);
	// the color an element's own hand light wears for its art pick as the settings hold now, or none
	[[nodiscard]] std::optional<RE::Color> ArtHandColor(Family a_family);
	[[nodiscard]] std::optional<RE::Color> ArtHandLook(Family a_family);  // Configs.cpp: ArtHandColor as a light wears it (VanillaLook)
	// a model one of the game's own projectiles or explosions uses (a_hazard: one of its hazards): the art the spell art picks recolor
	[[nodiscard]] bool VanillaArtModel(const std::string& a_model, bool a_hazard = false);
	// which Dynamic Lighting twin a Light Placer light's "<config>|<light>" is (made by ConfigText.h TwinKey; TwinOf), for
	// LightCopies.cpp to swap each pair at once when the setting moves
	[[nodiscard]] ConfigText::Twin DynamicTwinOf(const std::string& a_configAndLight);

	// ------------------------------------------------------------------ LightPlacerQueue.cpp: the scene's queue, Light Placer's version
	// the scene's lights waiting to be added, copied under the scene's queue lock (the game and Light Placer add to it)
	[[nodiscard]] std::vector<RE::NiPointer<RE::BSLight>> QueuedLights(RE::ShadowSceneNode* a_scene);
	void                                                  CheckLightPlacer();                       // at data load: a log line when Light Placer is older than 5.2.0
	void                                                  DropHandBudget();                         // LightCopies.cpp, a game loads: the casting lights the budget put out are the old game's
	void                                                  ParkHandBudget();                         // a save's pre-load: the put-out list set aside, so no new light meets an old address
	[[nodiscard]] RE::TESObjectLIGH*                      DarkLightOf(RE::TESObjectLIGH* a_light);  // StreamLights.cpp, main thread: its dark copy, made once (none for none)
	// Choose Your Own Color on a projectile's own light (StreamLights.cpp, main thread): which spells and staves fire each
	// projectile (data load), the first of them with a choice, the light in that color (Off: its dark copy), and the
	// sprays and streams put on their choices again (one task queued when the fading pass changes the choices)
	void                                     NoteProjectileItems();
	[[nodiscard]] std::optional<RE::NiColor> ProjectileChoice(const RE::BGSProjectile* a_projectile);
	[[nodiscard]] RE::TESObjectLIGH*         ChosenLightOf(const RE::BGSProjectile* a_proj, RE::TESObjectLIGH* a_light, const RE::NiColor& a_color);
	// main thread: the light a projectile's record wears for the picks of what fires it, its plain light when they differ (each
	// light made then takes its own firer's pick); ForgetSplit when it wears none of them; RepaintSplit on a live one after a refresh
	[[nodiscard]] RE::TESObjectLIGH* WornWithChoice(RE::BGSProjectile* a_proj, RE::TESObjectLIGH* a_plain);
	void                             ForgetSplit(const RE::BGSProjectile* a_proj);
	void                             RepaintSplit(RE::Projectile* a_flying);
	void                             InstallMadeLight();  // data load, once
	void                             WearChoices();
	void                             UnparkHandBudget();  // the save did not load: the old world's put-out list back

	// ------------------------------------------------------------------ RecordLights.cpp: the game's own light records (no Light Placer)
	void                      DecideRecordRoute();      // before ReadCoverage, after ReadLighting: Vanilla / ENB, or no Light Placer
	[[nodiscard]] bool        LightPlacerReadFirst();   // main.cpp: Light Placer's SKSE load ran before ours (its configs are read before our lights exist)
	inline std::atomic<bool>  gRecordRouteOn{ false };  // decided once at data load (RecordLights.cpp DecideRecordRoute), read by game threads
	[[nodiscard]] inline bool RecordRoute() { return gRecordRouteOn.load(std::memory_order_relaxed); }
	[[nodiscard]] bool        StreamLightsAwake();                                                // StreamLights.cpp: a stream or cloud of ours is in the air
	[[nodiscard]] const char* RecordRouteWhy();                                                   // the reason, for the log and DevBench
	void                      MakeRecordLights();                                                 // after MakeLightCopies and ReadCoverage, before pass 1
	void                      RecolorRecordModel(const std::string& a_model, RE::Color a_color);  // that model's record lights become copies in a_color (data load)
	void                      RecordFlicker(RE::ActorMagicCaster* a_caster);                      // after a caster's update: its hand light's flicker
	void                      RecordTablesReady();                                                // the data load is done: RecordFlicker may read the tables
	// nullptr: no row lights that model now. a_at: that row's measured point on the model, if it has one
	[[nodiscard]] RE::TESObjectLIGH* RecordLightFor(const std::string& a_model, bool a_artifact = false, std::optional<RE::NiPoint3>* a_at = nullptr);
	// the same for a_form's model, none when every row on it leaves a_form out (a blackList), as with Light Placer
	[[nodiscard]] RE::TESObjectLIGH* ModelLightFor(const RE::TESForm& a_form, const std::string& a_model, bool a_artifact, std::optional<RE::NiPoint3>* a_at);
	[[nodiscard]] RE::TESObjectLIGH* RecordLightOfData(const std::string& a_model);                          // its strongest row's light, whatever the settings
	[[nodiscard]] bool               OurRecord(const RE::TESObjectLIGH* a_record);                           // a light record this plugin made (the tables ready)
	[[nodiscard]] float              RecordFadeNow(const RE::TESObjectLIGH* a_record, const void* a_light);  // its fade now, a flicker's keys played
	// ArtLights.cpp: a light of ours on every art effect and
	// drawn weapon whose model a config row lights now; once a frame on the main thread
	void NoteEnchantShaders();  // at load, while the passes' editor IDs are still known (record route)
	void TickArtLights();
	void DropArtLights();  // a game loads, or a new one starts
	// an art started somewhere, or the settings changed (any thread): TickArtLights walks every effect again
	void NoteArtLook();
	void NoteWeaponLook() noexcept;  // any thread: something changed what a drawn weapon wants (ArtLights.cpp)
	// a light of ours in a record's numbers: this color and fade, its radius and size, the words its lighting reads (main thread)
	void               DressAsRecord(RE::NiPointLight* a_light, const RE::TESObjectLIGH* a_record, const RE::NiColor& a_color, float a_fade);
	[[nodiscard]] bool OnItsPoint(const RE::NiLight* a_light);  // an art light its row put on a measured point: it is not moved to the weapon's middle (main thread)
	// glowing weapons lying in the world, on the record route (GroundWeapons.cpp)
	void                      WatchGroundWeapons();   // data load: the two hooks
	void                      TickGroundWeapons();    // the player update: what the hooks noted (main thread)
	void                      LookAtGroundWeapons();  // a setting moved: every one is judged again (any thread)
	void                      DropGroundWeapons();    // a load or a loading screen: every light let go (main thread)
	[[nodiscard]] std::size_t GroundWeaponsLit();
	// SheathedGlow.cpp: the Flame Thrall's glow on her hand while the spell is put away
	void TickSheathedGlow();               // the player update (main thread)
	void NoteSheathedGlow() noexcept;      // any thread: an equip, her hands, the camera or a setting moved
	void DropSheathedGlow();               // a game loads, a new one starts, or a loading screen ends (main thread)
	void WatchHerHands();                  // data load: her equips, draws, sheathes and camera (SheathedGlow.cpp)
	void WatchWeaponGlows();               // data load: a weapon's draw or equip places its glow's light (HerShadow.cpp)
	void NoteWeaponGlow(RE::FormID a_id);  // any thread: this actor's weapon lights are placed at the weapon's middle again (HerShadow.cpp)
	void RenewAfterFailedLoad();           // a save that did not load: the lights kPreLoadGame let go made again (Events.cpp)
	// Events.cpp: SKSE's weapon draw events - the actors with drawn hands, for the record route's per-actor passes
	void                                         WatchDraws();                                   // data load, record route
	void                                         WatchActors3D();                                // data load: each actor's 3D, in and out, and the loading screen
	void                                         TakeBodyNotes();                                // main thread, once a frame: what the 3D slots noted
	void                                         ForgetGoneCasters();                            // LightCopies.cpp, main thread: the budget lets go of casters whose body left
	void                                         RefreshDrawn();                                 // main thread, once a frame before the art lights
	[[nodiscard]] const std::vector<RE::Actor*>& DrawnActors();                                  // this frame's: the player first, then every actor with drawn hands
	void                                         ForgetDrawn();                                  // a game loads, or a new one starts
	[[nodiscard]] RE::Color                      VanillaLook(RE::Color a_color);                 // RecordLights.cpp: a light's color as Vanilla wears it
	[[nodiscard]] RE::Color                      ColorAsMade(const RE::TESObjectLIGH* a_light);  // a record light's color before VanillaLook, else its own
	[[nodiscard]] std::size_t                    ArtGlowsLit();                                  // ArtLights.cpp: the glows lit now, which count against the same limit
	inline constexpr std::uint32_t               kRecordPortalStrict = 1u << 13;                 // TES_LIGHT_FLAGS::kPortalStrict
	[[nodiscard]] std::size_t                    ArtLightCount();
	[[nodiscard]] std::size_t                    ArtLightsLitNow();
	[[nodiscard]] std::size_t                    ArtLightsMade();
	// FleshLights.cpp: with Light Placer, a flesh spell's light takes
	// FleshFX's hue right after Light Placer wrote it (the effect's update, any thread); without it ArtLights.cpp does
	void               FleshLightPlacer(RE::ShaderReferenceEffect* a_effect);
	void               NoteFleshRoots();                                             // main thread, once a frame: where each flesh effect's lights hang (FleshLightPlacer only reads it)
	[[nodiscard]] bool FleshNoted() noexcept;                                        // any thread: a flesh or FEC light is noted
	void               DropFleshRoots();                                             // a game loads, or a new one starts
	void               NoteFleshStarted(const RE::ShaderReferenceEffect* a_effect);  // a shader started, resumed or ended (any thread): NoteFleshRoots looks if it is one of ours
	// Frozen Electrocuted Combustion's shaders a config row lights (gen.FEC), found at data load while editor IDs are known
	struct Coverage;
	void                                                                             NoteFecShaders(const Coverage& a_cov);
	[[nodiscard]] const std::unordered_map<const RE::TESEffectShader*, std::string>& FecShaders();                                            // shader -> its rows' key
	[[nodiscard]] float                                                              FecBodyFade(const RE::ShaderReferenceEffect* a_effect);  // 1, or the frozen / burned body's fade-out now
	// the third-person node of the same name as a_root, where Light Placer and ArtLights.cpp hang a body light (main thread)
	[[nodiscard]] RE::NiAVObject* FleshBodyNode(RE::TESObjectREFR* a_ref, RE::NiAVObject* a_root);
	// GroundLights.cpp: a twin of each hand's casting light, made the
	// way Dynamic Wards makes its hand light (land lighting on); once a frame on the main thread
	void                      TickGroundLights();
	void                      DropGroundLights();   // a game loads, or a new one starts: the twins and the hands they follow are the old game's
	void                      RenewGroundLights();  // a loading screen ended: every twin let go, the next visit hangs a new one
	[[nodiscard]] std::size_t GroundLightCount();
	[[nodiscard]] std::size_t GroundLightsMade();
	[[nodiscard]] std::size_t GroundLightsLeftHidden();  // GroundLights.cpp: casting lights the game holds hidden on a caster whose hands are down
	// HerShadow.cpp: the one shadow of the player from the light of the hands and what they hold, on every lighting (HandMerge.h)
	void                                     PlaceHerShadow();                                             // the player update, after every pass wrote its fades (main thread)
	void                                     WatchBurningBanners();                                        // data load: Burn'em Banners on Vanilla - a burning banner's fire light (BurningBanners.cpp)
	void                                     WatchRadiantBow();                                            // data load: our Radiant Bow lights follow its color picks (RadiantBowColors.cpp)
	[[nodiscard]] std::uint32_t              RadiantBowGeneration();                                       // moves on with each read of its picks
	[[nodiscard]] std::optional<RE::NiColor> RadiantBowSkyColor(std::string_view a_model, bool a_hazard);  // its Sky impact pick on our light, or none
	[[nodiscard]] bool                       RadiantBowSkyModel(std::string_view a_model, bool a_hazard);  // one of the two Sky models our rows light
	void                                     TickBurningBanners();                                         // the player update: the banners the game said started or stopped burning (main thread)
	void                                     RetuneBurningBanners();                                       // a slider moved: the burning banners' lights under the new values (main thread)
	void                                     DropBurningBanners();                                         // a load or a loading screen: every banner light let go (main thread)
	void                                     DropHerShadow();                                              // a game loads, a new one starts, or a loading screen ends
	[[nodiscard]] bool                       IsOurLightPlacerLight(const RE::NiPointLight& a_light);       // LightCopies.cpp: Light Placer's light of one of our copies
	// automatic lights: a light of ours in a_color, at the middle strength and reach of the tuned
	// hand lights a_tuned (made once per color, at data load; follows the sliders)
	[[nodiscard]] RE::TESObjectLIGH* AutoLight(RE::Color a_color, const std::vector<const RE::TESObjectLIGH*>& a_tuned);
	[[nodiscard]] std::size_t        AutoLightCount();
	[[nodiscard]] std::size_t        AutoCastingCount();  // CastingLights.cpp: the spells given an automatic light
	// CastingLights.cpp: the casting light an effect shows now - its own in place of the follow light that lights nothing (main thread)
	[[nodiscard]] const RE::TESObjectLIGH* CastingLightNow(const RE::EffectSetting* a_effect);
	// stepping aside for other light mods (RecordLights.cpp)
	[[nodiscard]] bool        ENBLightLoaded();   // ENB Light.esp is in the load order
	[[nodiscard]] bool        YieldToENBLight();  // its switch on, ENB Light.esp loaded, the lighting ENB or Community Shaders
	[[nodiscard]] bool        TouchedByENBLight(const RE::TESForm* a_form);
	[[nodiscard]] std::string RecordReport();  // for DevBench

	// ------------------------------------------------------------------ Configs.cpp: what the configs light
	struct Coverage
	{
		std::set<std::string> models;   // lowercased .nif paths
		std::set<std::string> shaders;  // lowercased tokens from "formIDs" arrays
		std::size_t           files{ 0 };
		// every light row's settings tests, per model: a model is lit while the tests of any of its rows hold. An entry's
		// tests are kept once and shared by all of its models (never copied per model)
		using Tests = std::vector<std::vector<std::vector<Clause>>>;  // one entry: each light's settings test
		std::unordered_map<std::string, std::vector<std::shared_ptr<const Tests>>> modelTests;
		// forms a light's blackList takes out of its models (Light Placer's own exclusion): the record route leaves them too
		std::set<RE::FormID> leftOut;
		// per model: the forms every row that claims the model blacklists - their own light is kept (a row naming the model lights the rest)
		std::map<std::string, std::set<RE::FormID>> blackByModel;
		[[nodiscard]] bool                          ModelLit(const std::string& a_model) const;
	};

	[[nodiscard]] const Coverage& ReadCoverage();
	[[nodiscard]] const Coverage& LastCoverage();  // what the last ReadCoverage found (the testing DLL's Diagnostics page)
	// the key a config's formIDs entry is kept under beside the models (record route): "formid:" + its lower-case editor ID
	[[nodiscard]] inline std::string FormKey(std::string_view a_lowerEditorID) { return "formid:" + std::string(a_lowerEditorID); }
	// ... and one that names the record by its id ("0x4046D~Skyrim.esm"): "formid:#" + its runtime form ID, which no editor ID
	// can spell (gen.RENAMED_BASE_FORMS)
	[[nodiscard]] inline std::string FormIdKey(RE::FormID a_id) { return std::format("formid:#{:08x}", a_id); }

	// ------------------------------------------------------------------ SprayMarkers.cpp: the installer's spray markers
	struct Rgb
	{
		int r{ 0 }, g{ 0 }, b{ 0 };
	};

	struct SprayChoice
	{
		bool        on{ false };
		int         radiusAbs{ 1200 };
		int         radiusPc{ 216 };
		float       fade{ 1.7f };
		float       frostFade{ 0.8f };
		float       falloff{ 2.0f };
		bool        frostSet{ false }, shockSet{ false }, fireSet{ false };
		Rgb         frost, shock, fireDelta;
		std::string found;
	};

	[[nodiscard]] SprayChoice ReadSprayChoice();
	void                      ApplySprayColors();  // SprayLights.cpp: the sprays' row colors for the settings as they are now
	// SprayLights.cpp: the light a spray projectile had before pass 4 made its color copy, or nullptr
	[[nodiscard]] RE::TESObjectLIGH* SprayOriginal(const RE::BGSProjectile* a_projectile);
	// SprayLights.cpp: pass 4's copy of a spray's light, recolored on every refresh - the color its row wears - or nullptr
	[[nodiscard]] const RE::TESObjectLIGH* SprayCopyOf(const RE::BGSProjectile* a_projectile);

	// ------------------------------------------------------------------ FormCopies.cpp: making copies in memory
	using LightKit::NewForm;  // a form made in memory by the game's own factory (LightKit.h)

	[[nodiscard]] RE::TESObjectLIGH* CopyLight(const RE::TESObjectLIGH* a_src);
	// the record's own flicker / pulse bits taken off while the Flicker switch is off and put back when it is on (main thread; the
	// bits as the game made the record are kept the first time it is asked about)
	void               HoldFlicker(RE::TESObjectLIGH* a_light, bool a_flickers);
	[[nodiscard]] bool FlickerOn();                                                              // the Flicker switch (Dynamic Lighting), LightCopies.cpp
	void               CopyLightInto(RE::TESObjectLIGH* a_out, const RE::TESObjectLIGH* a_src);  // the whole light: look, sound, flare, model

	// ------------------------------------------------------------------ the passes (main.cpp runs them in its own order:
	// 0, 7, the wards, 3, 1, 2, 4, 6 - pass 5 retired 2026-10-16)
	void LightSettings();                       // LightSettings.cpp
	void CastingLights(const Coverage& a_cov);  // CastingLights.cpp
	template <class T>
	void EffectLights(const Coverage& a_cov, std::string_view a_kind);  // EffectLights.cpp
	void PoisonRuneArt();                                               // PoisonRune.cpp
	void SprayLights();                                                 // SprayLights.cpp
	void ApplyCastingLights(bool a_log);                                // CastingLights.cpp: pass 1 again, for the settings as they are now
	void ReadyOldHands();                                               // the player update: hands readied before a light switch moved (CastingLights.cpp, HandRedress.h)
	// the game's own light call for an object, past the hidden lights Light Placer hung under it (LightCopies.cpp)
	using RecordLightFn = RE::NiLight*(RE::TESObjectLIGH*, RE::TESObjectREFR*, RE::NiNode*, bool, bool, bool);
	RE::NiLight*                             MakePastLightPlacer(const REL::Relocation<RecordLightFn>& a_next, RE::TESObjectLIGH* a_light, RE::TESObjectREFR* a_ref, RE::NiNode* a_node,
		bool a_forceDynamic, bool a_useLightRadius, bool a_affectRequesterOnly);
	[[nodiscard]] bool                       NatureOff(std::string_view a_model);            // CastingLights.cpp: a nature kind whose switch is off
	void                                     ApplyEffectLights(bool a_log);                  // EffectLights.cpp: pass 2 again
	void                                     VaerSwirls();                                   // VaerSwirls.cpp: pass 7, VAER Reborn's brighter strands and Thaumaturgy's copies
	void                                     Wards();                                        // Wards.cpp: one dome per ward, 360 Ward's sphere in the vanilla blue
	[[nodiscard]] bool                       DynamicWardsLoaded();                           // Wards.cpp: every ward is Dynamic Wards' then (this mod and pass 6 step down)
	void                                     ApplyWardLook();                                // Wards.cpp: the Ward look pick onto the dome art (main thread)
	[[nodiscard]] bool                       StrangeWardsInstalled();                        // Wards.cpp: Strange Wards' dome is the vanilla mesh
	void                                     TintWardHands(RE::ActorMagicCaster* a_caster);  // Wards.cpp: a recolored 360 Ward's color onto Light Placer's ward hand rows (caster update)
	void                                     TintWardRecords();                              // Wards.cpp: the same color onto the record route's ward hand lights (after MakeRecordLights)
	[[nodiscard]] std::optional<RE::NiColor> StrangeWardColor();                             // Wards.cpp: its pick's color, none = the vanilla blue-white

	// ------------------------------------------------------------------ VfxPacks.cpp: the VFX switcher
	// OFF in this release, in the code but not playable: no pack list is read, no model is changed, no path is read as a pack's
	inline constexpr bool kVfxSwitcherOn = false;
	void                  LoadVfxPacks();   // data load, after every pass: the converted packs read, the spell forms wearing their originals noted
	void                  ApplyVfxPacks();  // main thread: each noted form wears the copy of the pack its element's art pick names, or its own
}
