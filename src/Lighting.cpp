// Illuminated - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// Which lighting the game draws with: the shared GameLighting.h finds it once, at data load (Community Shaders, ENB or Vanilla,
// never picked); this file keeps the answer for the rest of the plugin. Off Community Shaders every inverse-square light this mod
// makes or copies is drawn plain (LightKit::PlainOf: reach 133 drawn at radius 178 with fade 1.14, LightMath.h).

#include "Plugin.h"

#include "GameLighting.h"

namespace Plugin
{
	static_assert(static_cast<int>(Lighting::kShaders) == static_cast<int>(GameLighting::Lighting::kShaders) &&
				  static_cast<int>(Lighting::kEnb) == static_cast<int>(GameLighting::Lighting::kEnb) &&
				  static_cast<int>(Lighting::kVanilla) == static_cast<int>(GameLighting::Lighting::kVanilla));

	namespace
	{
		std::atomic<Lighting> gFound{ Lighting::kVanilla };
		std::atomic<bool>     gInverseSquare{ false }, gCommunityShaders{ false }, gShadowSystem{ false }, gEnb{ false }, gEnbFiles{ false };
	}

	void ReadLighting()
	{
		// Community Shaders writes its log to the same folder as every SKSE plugin: its own word on loading the 1.4.6 add-on
		const auto logs = SKSE::log::log_directory();
		const auto found = GameLighting::Read(logs ? *logs / "CommunityShaders.log" : std::filesystem::path{});
		gCommunityShaders = found.communityShaders;
		gShadowSystem = found.shadowSystem;
		gInverseSquare = found.inverseSquare;
		gEnb = found.enb;
		gEnbFiles = found.enbFilesLeft;
		gFound = static_cast<Lighting>(found.lighting);
		const auto lines = GameLighting::Describe(found);
		SKSE::log::info("{}", lines.info);
		for (const auto& warning : lines.warnings) {
			SKSE::log::warn("{}", warning);
		}
	}

	// a player who switched the shader mod's local shadows off and saved: from here on our lights are plain ones, or those past the game's
	// four shadow slots would go dark. Returns whether it changed
	bool ReadShadowSystemAgain()
	{
		if (!gShadowSystem.load() || GameLighting::ShadowSystemStill()) {
			return false;
		}
		gShadowSystem = false;
		SKSE::log::info("lighting: the shader mod's local light shadows are switched off - our lights go without them from here on");
		return true;
	}

	// the same question as a menu closes, asked only once the shader mod's settings were saved since: our lights in the scene are made again
	// at once, not only behind the next loading screen
	bool ShadowSystemSwitchedOff() { return gShadowSystem.load() && GameLighting::SettingsSaved() && ReadShadowSystemAgain(); }

	Lighting LightingFound()
	{
		return gFound.load();
	}

	const char* LightingName(Lighting a_lighting)
	{
		return GameLighting::Name(static_cast<GameLighting::Lighting>(a_lighting));
	}

	bool InverseSquare()
	{
		return gInverseSquare.load();
	}

	bool LightLimitFix()
	{
		return gCommunityShaders.load();
	}

	bool ShadowSystem()
	{
		return gShadowSystem.load();
	}

	std::string LightingReport()
	{
		return std::format(
			R"({{"pick":"{}","detected":true,"inverseSquareShader":{},"communityShadersLoaded":{},"enbRunning":{},"enbFiles":{},"inverseSquare":{}}})",
			LightingName(gFound), gInverseSquare.load(), gCommunityShaders.load(), gEnb.load(), gEnbFiles.load(), InverseSquare());
	}
}
