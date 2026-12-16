#pragma once

// Engine Fixes NG 7.17.0 or newer clears a light the scene removed from the floors and walls it lit (its
// bRemovedLightSurfaceLists); our mods carry no fix of their own and recommend it. Judged once at SKSE's post-load, when every
// plugin is loaded: a missing or older one is a line in the mod's log, so a report of a light left behind shows which one was there.
namespace EngineFixesCheck
{
	inline void Judge(std::string_view a_mod) noexcept
	{
		try {
			// its author lets a player name it EngineFixesVR.dll for mods that look for that one
			const HMODULE usual = GetModuleHandleW(L"EngineFixes.dll");
			const HMODULE module = usual ? usual : GetModuleHandleW(L"EngineFixesVR.dll");
			if (!module) {
				SKSE::log::warn("{}: Engine Fixes NG is not loaded - it is not required, but without 7.17.0 or newer (Nexus 62089) a light the game removes can stay on the floors and walls it lit; problems with lights are only supported with it",
					a_mod);
				return;
			}
			// the longest path Windows gives: one cut short would name no file
			std::wstring path(32768, L'\0');
			const auto   length = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
			const auto   version = length > 0 && length < path.size() ? REL::GetFileVersion(path.c_str()) : std::nullopt;
			if (!version) {
				SKSE::log::warn("{}: Engine Fixes NG is loaded, its version could not be read", a_mod);
			} else if (*version < REL::Version(7, 17, 0, 0)) {
				SKSE::log::warn("{}: Engine Fixes {} is loaded, not Engine Fixes NG 7.17.0 or newer (Nexus 62089) - it is not required, but an older one can leave a removed light on the floors and walls it lit; problems with lights are only supported with it",
					a_mod, version->string("."));
			} else {
				SKSE::log::info("{}: Engine Fixes NG {} is loaded (only its version is looked at here: should removed lights stay on floors, see that its bRemovedLightSurfaceLists is on and what its own log says of it)",
					a_mod, version->string("."));
			}
		} catch (...) {
		}
	}
}
