#pragma once

// Engine Fixes NG 7.17.0 or newer clears a light the scene removed from the floors and walls it lit (its
// bRemovedLightSurfaceLists); our mods require it in place of a fix of their own. Judged once at SKSE's post-load, when every
// plugin is loaded: a missing or older one is an error line in the mod's log, never a box (plugin coding section 3).
namespace EngineFixesCheck
{
	inline void Judge(std::string_view a_mod) noexcept
	{
		try {
			const HMODULE module = GetModuleHandleW(L"EngineFixes.dll");
			if (!module) {
				SKSE::log::error("{}: Engine Fixes NG is not loaded - install Engine Fixes NG 7.17.0 or newer (Nexus 62089); without it a light the game removes can stay on the floors and walls it lit",
					a_mod);
				return;
			}
			std::array<wchar_t, MAX_PATH> path{};
			const auto                    length = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
			const auto                    version = length > 0 ? REL::GetFileVersion(path.data()) : std::nullopt;
			if (!version) {
				SKSE::log::warn("{}: Engine Fixes NG is loaded, its version could not be read", a_mod);
			} else if (*version < REL::Version(7, 17, 0, 0)) {
				SKSE::log::error("{}: Engine Fixes NG {} is older than 7.17.0 - update it (Nexus 62089); older versions leave a removed light on the floors and walls it lit",
					a_mod, version->string("."));
			} else {
				SKSE::log::info("{}: Engine Fixes NG {} is loaded (it clears removed lights from floors and walls)", a_mod, version->string("."));
			}
		} catch (...) {
		}
	}
}
