// The Floor Light Fix module of Lingering Light Fix (master: Tools\Shared Plugin Code, every copy kept equal by shared code sync.py)
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.
//
// The game erases a light from the scene's active list in places that do not take it off the floors it lit; only the light's
// destructor does that, so while anything else still holds the light the floors keep drawing it. Before each of those erases this
// calls the game's own ClearGeometries, the call 1.5.97's own light pass makes before its erase. Lingering Light Fix calls
// Install; the first copy to load hooks the erase calls and marks the game, and any other copy (an older build of one of our mods
// that still carries the module) sees the mark and stands down.
// Skyrim 1.5.97 (the drain only: its light pass erases through a call that clears first), 1.6.1170 and 1.7.104 (the pass and the drain), each
// site's bytes read before it is written; every other build stands down before any Address Library lookup.
#pragma once

#include <cstddef>
#include <cstdint>

namespace FloorLightFix
{
	// the room its call hooks take in the plugin's SKSE trampoline (a 14-byte jump each): added to the plugin's SKSE::InitInfo
	inline constexpr std::size_t kTrampolineBytes = 2 * 14;
	// 1.5.97 hooks the drain call alone
	inline constexpr std::size_t kTrampolineBytesSE = 14;

	// once, at SKSE load, after RuntimeGuard::RightGame; never throws, and logs one line: where it went in, or why not
	void Install() noexcept;

	// true when this plugin's copy is the one that went in
	[[nodiscard]] bool Installed() noexcept;

	// the lights taken off the floors since the last call (Lingering Light Fix logs it at each save; the mods carrying the module do
	// not ask); 0 when this copy did not go in
	[[nodiscard]] std::uint64_t TakeCleared() noexcept;
}
