// Illuminated - SKSE plugin
// Copyright (C) 2026 izzydoingit
//
// This program is free software: you can redistribute it and/or modify it under the terms of the
// GNU General Public License as published by the Free Software Foundation, either version 3 of the
// License, or (at your option) any later version. It is distributed WITHOUT ANY WARRANTY; see the
// GNU General Public License in LICENSE.txt for details.
//
// What it does, once, when the game has finished loading its plugins:
//   0. its own copies of the game's magic lights, carrying the look its lights were made with (see pass 0);
//   1. a magic effect whose casting art Illuminated or CS Light lights loses the game's own
//      casting light, so the hand does not carry two lights;
//   2. the same for projectiles, explosions and hazards whose model is lit - except flame, cone and beam
//      projectiles (sprays, streams and bolts), which keep their light for pass 6, and poison sprays, which lose it
//      whether lit or not;
//   3. the Dragonborn poison rune gets the casting art its lit hand needs (before pass 1, which then follows it);
//   4. with the Spray Lights setting on, each spray projectile gets a private copy of its own light that carries the
//      color (the settings' markers, the art pick) its row of lights wears; the spray keeps its own light;
//   5. (retired: it swapped every lit enchantment shader but the one the game shows for an unlit copy,
//      and the E2 test showed nothing changes without it - Chillrend, the Nightingale Blade and Dawnbreaker kept one blade
//      light with it on or off, because the game plays only the costliest effect's shader anyway);
//   6. a spray, stream or bolt keeps its own light record and wears a row of small lights along its length (RELight's
//      method; one stretched light cannot be drawn); a cone the data lights as a cloud, one light where its cloud is.
// Every choice is a setting in the menu (SKSE Menu Framework - the only menu this mod has); the few values the menu does
// not show are in the one advanced settings file (Fade::Tuning, registered below).
// Passes 1, 2 and 6 follow the settings live; pass 4 reads them when the game loads. The
// Brightness and Reach sliders set the fade, radius and cutoff of the light copies LightCopies.cpp makes;
// a light that is already lit follows at the next frame.
// On Vanilla and ENB, and without Light Placer, passes 1 and 2 give the game's own light records Illuminated's lights instead
// of taking theirs off (RecordLights.cpp: Light Placer is the Community Shaders route only).
//
// THE FILES, AND WHAT EACH ONE IS FOR
//   main.cpp           this file - the passes in order, and the SKSE messages
//   Plugin.h           what the files share; LightKit.h and LightMath.h the small helpers RELight - Spell Addon carries
//                      too (LightMath.h and ConfigText.h are game-free and tested); PCH.h what every file includes
//   Text.cpp           lower case, paths, trimming, number parsing      EditorIDs.cpp  the passes' way to an editor ID
//   Settings.cpp       the settings files, the INI and the game globals Menu.cpp       the menu pages
//   DevBench.cpp       DevBench's inspect and control (optional)       Lighting.cpp   Community Shaders, ENB or Vanilla
//   Configs.cpp        what the Light Placer configs light (ConfigText.h reads them)    FormCopies.cpp copies of forms
//   LightSettings.cpp  pass 0      CastingLights.cpp  pass 1      EffectLights.cpp  pass 2 (and RefreshLights)
//   PoisonRune.cpp     pass 3      SprayLights.cpp    pass 4
//   StreamLights.cpp   pass 6      VaerSwirls.cpp     pass 7      Wards.cpp         one dome per ward
//   SprayMarkers.cpp   the spray settings                         LightCopies.cpp   the sliders and the update hooks
//   RecordLights.cpp   the game's own light records, lit without Light Placer
//   GroundLights.cpp   without Light Placer: a twin of each hand light that lights the ground
//   ArtLights.cpp      without Light Placer: lights of ours on lit art and weapon models (bound weapons) and flesh spells
//   FleshLights.cpp    the flesh spells' lights in FleshFX's hue, where FleshFX's look wins (LightKit.h FleshFx)
//   Fade*.cpp, Fade*.h the fading module (identical in RELight - Spell Addon but for FadeConfig.h and FadeDevBench.cpp -
//                      PC Runner\fade copies check.py); its hooks are in FadeMain.cpp
//   SKSEMenuFramework.h, DevBenchAPI.*  those mods' own files; DevBenchGlue.h, MenuStyle.h, Translation.h are
//                      shared word for word with our other plugins

#include "EngineFixesCheck.h"
#include "BeamRow.h"
#include "EffectElements.h"
#include "Fade.h"
#include "GroundElement.h"
#include "Plugin.h"
#include "PluginLog.h"
#include "RuntimeGuard.h"
#include "ShieldWardWatch.h"
#include "StrangeRunes.h"

using namespace Plugin;

namespace
{
	bool gLightPlacerFirst{ false };  // SKSEPluginLoad
}

bool Plugin::LightPlacerReadFirst() { return gLightPlacerFirst; }

namespace
{
	// ------------------------------------------------------------------ order of work
	void LoadEverything()
	{
		const auto loadStarted = std::chrono::steady_clock::now();
		// the advanced settings file's own values - read with the fading module's, in Fade::OnDataLoaded
		Fade::Tuning::Register("General", "NearbyDistance", 2800.0f, 300.0f, 30000.0f,
			"How far from the player other casters' hand lights are lit when Hand lights for is set to Everyone nearby, in game units.", gNearby);
		Fade::Tuning::Register("Vanilla and ENB", "GroundLights", 1.0f, 0.0f, 1.0f, "1 lets a hand light light the ground around it too; 0 turns that off.", gGroundLightsOn);
		// read on every game so the one shipped file can carry it; only Skyrim VR uses it (his VR-only choice)
		Fade::Tuning::Register("Vanilla and ENB", "GroundLightAtVRHand", 0.0f, 0.0f, 1.0f,
			"Skyrim VR only: 1 hangs a hand's ground light at the VR hand, 0 at the body's hand.", gGroundLightVRHand);
		Fade::Tuning::Register("Vanilla and ENB", "ArtLights", 1.0f, 0.0f, 1.0f,
			"1 gives bound weapons, glowing spell art and enchanted weapons their light without Light Placer; 0 turns that off.", gArtLightsOn);
		Fade::Tuning::Register("Vanilla and ENB", "VanillaColorStrength", 1.4f, 0.5f, 3.0f,
			"Vanilla only: how strong a light's color is; 1 is as made, higher is deeper, lower is paler.", gVanillaSaturation);
		Fade::Tuning::Register("Vanilla and ENB", "VanillaBrightness", 1.35f, 0.5f, 3.0f,
			"Vanilla only: how bright every light is before the Brightness slider; 1 is as made.", gVanillaStrength);
		// the rows along streams, sprays and bolts (BeamRow.h, the same in both mods)
		Fade::Tuning::Register("Streams and Rows", "RowSpacing", 70.0f, 20.0f, 400.0f,
			"The most space between two lights in a stream's row, in game units; smaller gives more lights, closer together.", BeamRow::gTune.spacing);
		Fade::Tuning::Register("Streams and Rows", "RowLightsWithoutShaders", 5.0f, 1.0f, 20.0f,
			"How many lights a stream's row may have without Community Shaders; more can leave the ground lit only near the hands.", BeamRow::gTune.plainLights);
		Fade::Tuning::Register("Streams and Rows", "RowStrengthVanilla", 1.1f, 0.1f, 3.0f,
			"How bright a stream's row is on Vanilla, compared with Community Shaders.", BeamRow::gTune.vanilla);
		Fade::Tuning::Register("Streams and Rows", "RowStrengthENB", 0.5f, 0.1f, 3.0f,
			"How bright a stream's row is on ENB, compared with Community Shaders.", BeamRow::gTune.enb);
		Fade::Tuning::Register("Streams and Rows", "CloudReachShaders", 3.0f, 1.0f, 6.0f,
			"How far the light of a lingering spell cloud (Ice Storm) reaches on Community Shaders, times its row's reach.", BeamRow::gTune.cloudReachShaders);
		// spells left on the ground (GroundElement.h, the same in both mods): one reach, then a strength and a reach per element
		Fade::Tuning::Register("Ground Effects", "GroundReach", 1.0f, 0.25f, 3.0f,
			"How far the light of every spell left on the ground reaches, compared with now; on top of the Reach slider.", GroundElement::gTune.reach);
		Fade::Tuning::Register("Ground Effects", "FireStrength", 1.0f, 0.0f, 3.0f,
			"How bright fire left on the ground is (walls of fire, burning ground), on top of the Ground effects strength; 0 puts it out.", GroundElement::gTune.strength[1]);
		Fade::Tuning::Register("Ground Effects", "FireReach", 1.0f, 0.25f, 3.0f,
			"How far fire left on the ground reaches, on top of GroundReach.", GroundElement::gTune.elementReach[1]);
		Fade::Tuning::Register("Ground Effects", "FrostStrength", 1.0f, 0.0f, 3.0f,
			"How bright frost left on the ground is (walls of frost), on top of the Ground effects strength; 0 puts it out.", GroundElement::gTune.strength[2]);
		Fade::Tuning::Register("Ground Effects", "FrostReach", 1.0f, 0.25f, 3.0f,
			"How far frost left on the ground reaches, on top of GroundReach.", GroundElement::gTune.elementReach[2]);
		Fade::Tuning::Register("Ground Effects", "ShockStrength", 1.0f, 0.0f, 3.0f,
			"How bright lightning left on the ground is (walls of storms, lightning storms), on top of the Ground effects strength; 0 puts it out.", GroundElement::gTune.strength[3]);
		Fade::Tuning::Register("Ground Effects", "ShockReach", 1.0f, 0.25f, 3.0f,
			"How far lightning left on the ground reaches, on top of GroundReach.", GroundElement::gTune.elementReach[3]);
		Fade::Tuning::Register("Ground Effects", "OtherStrength", 1.0f, 0.0f, 3.0f,
			"How bright every other spell left on the ground is (poison, wind and the rest), on top of the Ground effects strength; 0 puts it out.", GroundElement::gTune.strength[0]);
		Fade::Tuning::Register("Ground Effects", "OtherReach", 1.0f, 0.25f, 3.0f,
			"How far every other spell left on the ground reaches, on top of GroundReach.", GroundElement::gTune.elementReach[0]);
		LoadSettings();  // first: Light Placer reads the settings' globals in its conditions
		ReadLighting();  // before pass 0: on ENB and Vanilla its lights are made plain
		ApplyGlobals();  // again: the shadow rows' globals wait on what the lighting read found
		// the element each model's own magic effects give it (their keywords, else their resist values): the nature switches ask it first
		SKSE::log::info("effect elements: {} model(s) take their element from the game's own records", EffectElements::Build());
		RegisterMenu();
		Fade::OnDataLoaded();  // the fading module: lights follow charge and magicka (its own settings, rules, hooks, menu pages)
		RegisterMenuTail();    // Lights by Item / Spell, then Performance last, below the fading pages
		LightSettings();
		MakeLightCopies();                   // after pass 0 (the copies take its flags), before Light Placer reads its configs
		CheckLightPlacer();                  // Light Placer 5.2.0 or newer (LightPlacerQueue.cpp)
		VaerSwirls();                        // pass 7: VAER Reborn's swirls - the settings are loaded by now
		Wards();                             // before pass 1: an effect it silences must not be followed by the casting-light pass
		DecideRecordRoute();                 // Vanilla / ENB, or no Light Placer: the configs light the game's own light records (RecordLights.cpp)
		const bool  record = RecordRoute();  // the route, decided once for the whole load
		const auto& cov = ReadCoverage();
		SKSE::log::info("configs: {} file(s), {} lit model(s), {} shader name(s)", cov.files, cov.models.size(), cov.shaders.size());
		LightKit::FleshFx::Find();  // which flesh spells wear FleshFX's look: their lights take its hue (FleshLights.cpp)
		NoteFecShaders(cov);        // before the passes forget the editor IDs
		NoteSpellHazards();
		WatchActors3D();  // the fading hears of an actor's 3D
		if (record) {
			MakeRecordLights();    // before passes 1 and 2, which point the records at them
			TintWardRecords();     // a recolored 360 Ward's color onto the ward hand's record lights
			NoteEnchantShaders();  // a drawn weapon's enchantment shader -> its rows (ArtLights.cpp), before the editor IDs go
			WatchDraws();          // the actors with drawn hands, for the drawn-weapon lights and the ground twins (Events.cpp)
			WatchGroundWeapons();  // the glowing weapons lying in the world (GroundWeapons.cpp)
		}
		WatchWeaponGlows();     // a glowing weapon's light at the weapon's middle on every route (HerShadow.cpp)
		WatchBurningBanners();  // Burn'em Banners: a burning banner's fire light where that mod gives none (Vanilla)
		WatchRadiantBow();      // Radiant Bow: our lights on its bow and Sky Rune follow its color picks
		WatchHerHands();        // the Flame Thrall's glow while put away, on every route (SheathedGlow.cpp)
		if (cov.files == 0) {
			SKSE::log::warn(
				"no Illuminated configs were found under Data\\LightPlacer: passes 1 to 4 skipped (pass 0, VAER, the wards and "
				"pass 6 still run)");
			StreamLights();  // pass 6: the rows along sprays and bolts, and the ward dome's two hooks
			RecordTablesReady();
			Fade::ForgetPassEditorIDs();  // only the fading module's three kept types stay, as on the full path
			LoadVfxPacks();               // after every pass: the VFX switcher dresses the spell forms
			return;
		}
		PoisonRuneArt();  // pass 3 first: its new casting art is then followed by pass 1 like any lit art
		CastingLights(cov);
		EffectLights<RE::BGSProjectile>(cov, "projectile");
		EffectLights<RE::BGSExplosion>(cov, "explosion");
		EffectLights<RE::BGSHazard>(cov, "hazard");
		ApplyEffectLights(true);
		SprayLights();
		StreamLights();               // pass 6, after pass 4 (a spray's color copy is made by now); it sets the sliders on every copy
		RecordTablesReady();          // last: the hooks installed earlier may read the record tables from here on
		Fade::ForgetPassEditorIDs();  // the passes have run: only the fading module's three kept types stay
		LoadVfxPacks();               // after every pass (they matched the forms' own models): the VFX switcher dresses the spell forms
		SKSE::log::info("done in {:.1f} ms",
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - loadStarted).count());
	}

	// an exception never leaves into the game: one thrown by the load work (a file it cannot read, memory) is logged, and
	// the passes that already ran keep what they did
	void OnDataLoaded()
	{
		try {
			LoadEverything();
		} catch (const std::exception& e) {
			SKSE::log::critical(
				"the data-load work stopped part way: {} - the passes before it keep their work, the rest is not done "
				"this session",
				e.what());
			LightKit::Guarded("Strange Runes' lights given back", []() { StrangeRunes::GiveBack(); });
		}
	}

	// the old game's lights and the art and weapons they hang on let go: at a load, and at a new game (it has no kPreLoadGame)
	void ForgetOldGame()
	{
		KeepCopiesOutOfPortals();  // every mod's data load has run by now (a portal-strict patcher among them)
		TakeEnbShaderLights();     // and ENB Lights For Effect Shaders' too
		DropArtLights();
		DropGroundLights();
		DropBurningBanners();
		DropGroundWeapons(true);
		ForgetDrawn();
		DropHerShadow();
		DropSheathedGlow();
		DropStreamLights();
		DropFleshRoots();
		Fade::OnGameLoading();
	}

	// with RELight - Spell Lighting NG installed too, Illuminated does not run and its message tells the player to remove one: the two light
	// the same spells, so both at once would light everything twice (RELight shows the same box)
	std::atomic<bool> gBothLightingMods{ false };

	// RELight's DLL: its name since 2.6, or RelightSpellAddon.dll up to 2.5
	[[nodiscard]] HMODULE RelightModule()
	{
		const auto module = GetModuleHandleA("RELightSpellLightingNG.dll");
		return module ? module : GetModuleHandleA("RelightSpellAddon.dll");
	}

	void Handle(SKSE::MessagingInterface::Message* a_msg)
	{
		if (a_msg->type == SKSE::MessagingInterface::kPostLoad && RelightModule()) {
			gBothLightingMods = true;
			SKSE::log::critical("RELight - Spell Lighting NG is installed too: Illuminated - Spell Lighting NG does not run this session");
		}
		if (gBothLightingMods) {
			// RELight from 4.2 shows the one box itself; an older RELight runs on and says nothing, so the box is ours then
			if (a_msg->type == SKSE::MessagingInterface::kDataLoaded) {
				std::array<wchar_t, MAX_PATH> path{};
				const auto                    module = RelightModule();
				const auto                    version = module && GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size())) > 0 ? REL::GetFileVersion(path.data()) : std::nullopt;
				if (!version || *version < REL::Version(4, 2, 0, 0)) {
					RE::DebugMessageBox("Illuminated - Spell Lighting NG and RELight - Spell Lighting NG are both installed, so Illuminated does not run. Remove one of them.");
				}
			}
			return;
		}
		switch (a_msg->type) {
		case SKSE::MessagingInterface::kPostLoad:
			EngineFixesCheck::Judge("Illuminated");
			Fade::OnPluginLoad();  // every editor ID comes from powerofthree's Tweaks (required): the log says whether it keeps them
			OfferToDevBench();
			Fade::OnPostLoad();
			break;
		case SKSE::MessagingInterface::kDataLoaded:
			ShieldWardWatch::Install();  // ahead of the load work: a stop there does not cost it
			OnDataLoaded();
			break;
		case SKSE::MessagingInterface::kPreLoadGame:
			StreamsSaveLoading(true);  // the old world's loads still finishing are not noted from here to the post-load
			ForgetOldGame();
			ParkHandBudget();
			LightKit::Cost::Reset();  // the worst times start again with each game
			break;
		case SKSE::MessagingInterface::kPostLoadGame:
		case SKSE::MessagingInterface::kNewGame:
			StreamsSaveLoading(false);
			// a save that did not load (SKSE passes its success as the data) leaves the old game: what kPreLoadGame let go comes back
			if (a_msg->type == SKSE::MessagingInterface::kPostLoadGame && !a_msg->data) {
				SKSE::log::warn("the save did not load: this game's lights are made again");
				RenewAfterFailedLoad();
				UnparkHandBudget();  // the old world stays: a far caster's light the budget put out comes back when he walks near
			} else {
				DropHandBudget();
			}
			// a save holds the plugin's globals as they were when it was made; the settings file is the truth
			ApplyGlobals();
			if (a_msg->type == SKSE::MessagingInterface::kNewGame) {
				ForgetOldGame();
			}
			break;
		default:
			break;
		}
	}

	// an exception never leaves into the game from any message either (kDataLoaded's work has its own, more telling, guard)
	void OnMessage(SKSE::MessagingInterface::Message* a_msg)
	{
		if (a_msg) {
			LightKit::Guarded("SKSE message", [a_msg]() { Handle(a_msg); });
		}
	}
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	// 14 bytes per 5-byte call site: the three Light Placer update wraps, an explosion's and a hazard's light call (LightCopies.cpp),
	// Burn'em's burn start and the projectile light call (StreamLights.cpp MadeLight); `trampoline check.py` counts them. VR writes
	// none of them, so it asks for none
	const bool            vr = REL::Module::IsVR();
	constexpr std::size_t kSites = 7 * 14;
	SKSE::InitInfo        info{};
	info.log = false;
	info.trampoline = !vr;
	info.trampolineSize = vr ? 0 : kSites;
	SKSE::Init(a_skse, info);
	PluginLog::Open();
	// the wrong game: loaded but idle - a false here makes SKSE add its own "exit game?" box over the guard's
	if (!RuntimeGuard::RightGame("Illuminated", "Illuminated - Spell Lighting NG", "Illuminated - VR")) {
		return true;
	}
	// SKSE loads its plugins one at a time (LoadLibrary, then the plugin's load), and each listener is called in the order it
	// registered: a Light Placer module already here registered first, so at data load it reads its configs before our
	// lights exist and drops every row that names one (Light Placer has no preload; SKSE's scan loads only as resources)
	gLightPlacerFirst = REX::W32::GetModuleHandleA("po3_LightPlacer.dll") != nullptr;
	// SKSE's post-load (OnMessage) logs whether powerofthree's Tweaks keeps the editor IDs, before the game reads its plugins
	// a refused listener means no moment ever comes: the log says so rather than the plugin idling without a word
	if (const auto* messaging = SKSE::GetMessagingInterface(); !messaging || !messaging->RegisterListener(OnMessage)) {
		try {
			SKSE::log::critical("SKSE's messages could not be listened to: no light is made this session");
		} catch (...) {
		}
	}
	SKSE::log::info("Illuminated {} loaded on Skyrim {} ({}); waiting for the game's data", SKSE::GetPluginVersion().string("."), REL::Module::get().version().string("."),
		REL::Module::IsVR() ? "VR build" : "SE / AE build");
	return true;
}
