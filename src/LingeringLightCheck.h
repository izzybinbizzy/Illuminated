// Lingering Light Fix, a requirement of every mod of ours (master: Tools\Shared Plugin Code; shared code sync.py keeps the copies)
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see the LICENSE file.
//
// The Floor Light Fix lives only in the standalone Lingering Light Fix, which every mod of ours requires.
// Judged once, at the data-loaded message (every SKSE plugin has loaded by then): its DLL is in the game, or an error line and one box
// name it. Lingering Light Fix has no Skyrim VR version, so a VR game is never asked for it.

#pragma once

#include <string>
#include <string_view>

namespace LingeringLightCheck
{
	[[nodiscard]] inline bool Loaded() noexcept
	{
		return REX::W32::GetModuleHandleW(L"LingeringLightFix") != nullptr;
	}

	inline void Judge(std::string_view a_mod)
	{
		if (REL::Module::IsVR()) {
			SKSE::log::info("Lingering Light Fix: no Skyrim VR version, not required here");
			return;
		}
		if (Loaded()) {
			SKSE::log::info("Lingering Light Fix: loaded");
			return;
		}
		SKSE::log::error(
			"Lingering Light Fix is not installed, or it did not load on this version of the game: a light that leaves the scene "
			"can stay on the floors and walls it lit");
		const auto text = std::string(a_mod) +
		                  " requires Lingering Light Fix, which is not installed or did not load on this version of the game.\n\nWithout it, a light that leaves the scene can stay glowing "
		                  "on the floors and walls it lit. Lingering Light Fix is on Nexus Mods.";
		RE::DebugMessageBox(text.c_str());
	}
}
