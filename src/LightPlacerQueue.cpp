// Illuminated - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// Light Placer 5.2.0 or newer is what the page asks for: it keeps a light put back on an effect's resume (powerof3/LightPlacer#27),
// puts a casting art's lights back after a loading screen (#29), places a weapon's light at its bound centre (#33, the CenterOnBounds
// our weapon rows carry) and takes a casting art's lights away when the art is cleared or its actor goes (#35), so none of that is
// done here.

#include "Plugin.h"

namespace Plugin
{
	std::vector<RE::NiPointer<RE::BSLight>> QueuedLights(RE::ShadowSceneNode* a_scene)
	{
		std::vector<RE::NiPointer<RE::BSLight>> out;
		if (!a_scene) {
			return out;
		}
		auto&               data = a_scene->GetRuntimeData();
		RE::BSSpinLockGuard locker(data.lightQueueLock);
		out.reserve(data.lightQueueAdd.size());
		for (const auto& bs : data.lightQueueAdd) {
			out.push_back(bs);
		}
		return out;
	}

	void CheckLightPlacer()
	{
		const auto* info = SKSE::GetPluginInfo("Light Placer");
		if (!info || REL::Version::unpack(info->version) >= REL::Version{ 5, 2, 0 }) {
			return;
		}
		// Light Placer's SE / VR query reports its major number only (5): the DLL's own file version tells 5.2.0 from 5.1
		std::optional<REL::Version> file;
		if (const auto module = GetModuleHandleW(L"po3_LightPlacer.dll")) {
			std::array<wchar_t, MAX_PATH> path{};
			if (GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size())) > 0) {
				file = REL::GetFileVersion(path.data());
			}
		}
		if (file && *file >= REL::Version{ 5, 2, 0 }) {
			return;
		}
		// the log only, never a box in the player's game: an older Light Placer skips every file of ours holding CenterOnBounds, and
		// the page and READ ME name the version needed
		const auto have = (file ? *file : REL::Version::unpack(info->version)).string();
		SKSE::log::error("light placer: Illuminated needs 5.2.0 or newer (Nexus 127557), this one reads as {}", have);
	}
}
