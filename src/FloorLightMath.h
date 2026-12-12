// The Floor Light Fix, shared by our lighting mods (master: Tools\Shared Plugin Code, every copy kept equal by shared code sync.py)
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.
//
// Where the 1.5.97, 1.6.1170 and 1.7.104 exes have what the fix hooks, and the read of a call site - game-free, so the off-game tests reach it
// (FloorLightChecks.h).
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <utility>

namespace FloorLightMath
{
	// offsets from the base of the 1.6.1170 exe (Address Library ids in brackets)
	namespace Game1170
	{
		// the array erase (106419)
		inline constexpr std::uintptr_t kErase = 0x14A83F0;
		// the per-light pass (106335) and its call onto the erase
		inline constexpr std::uintptr_t kPass = 0x14A1540;
		inline constexpr std::uintptr_t kPassCall = 0x732;
		// the drain of RemoveLight's queue (106333) and its call onto the erase
		inline constexpr std::uintptr_t kDrain = 0x14A1370;
		inline constexpr std::uintptr_t kDrainCall = 0x134;
	}

	// offsets from the base of the 1.5.97 exe (Address Library ids in brackets). Its light pass (99701) erases through 99746, which
	// clears the light's geometries itself, so only the drain's call needs the fix there
	namespace Game1597
	{
		// the array erase (99773)
		inline constexpr std::uintptr_t kErase = 0x12C0BD0;
		// the drain of RemoveLight's queue (99699) and its call onto the erase
		inline constexpr std::uintptr_t kDrain = 0x12B9C30;
		inline constexpr std::uintptr_t kDrainCall = 0xEA;
	}

	// offsets from the base of the 1.7.104 exe (the same ids, and the same two call offsets as 1.6.1170, read in its own exe)
	namespace Game1704
	{
		inline constexpr std::uintptr_t kErase = 0x1514530;
		inline constexpr std::uintptr_t kPass = 0x150D410;
		inline constexpr std::uintptr_t kDrain = 0x150D240;
	}

	// the game builds whose call sites were read in their own exe (the Signatures sheet); every other build stands down before any
	// Address Library lookup
	[[nodiscard]] constexpr bool SitesRead(std::uint16_t a_major, std::uint16_t a_minor, std::uint16_t a_patch) noexcept
	{
		return a_major == 1 && ((a_minor == 5 && a_patch == 97) || (a_minor == 6 && a_patch == 1170) || (a_minor == 7 && a_patch == 104));
	}

	// where the 5-byte relative call (E8 rel32) at a_site goes; nothing when the bytes are not one
	[[nodiscard]] inline std::optional<std::uintptr_t> CallTarget(const std::array<std::uint8_t, 5>& a_bytes, std::uintptr_t a_site) noexcept
	{
		if (a_bytes[0] != 0xE8) {
			return std::nullopt;
		}
		std::int32_t rel = 0;
		std::memcpy(&rel, a_bytes.data() + 1, sizeof(rel));
		return a_site + 5 + static_cast<std::uintptr_t>(static_cast<std::intptr_t>(rel));
	}

	// what a site holds now (the fix's workbook, "The fix" step 3): the game's own call onto the erase (hook it); a call that leaves the
	// exe into live code (another plugin already hooked that call: hook it too and chain to that plugin's code); anything else (a call to
	// somewhere else in the exe, a jump, a nop, a build whose site moved, a call out of the exe into memory that is not live code) - leave
	// the site alone
	enum class Site
	{
		kGame,
		kChain,
		kLeave
	};

	// a place code may be run from, by what VirtualQuery says of it: committed memory whose protection lets it run, neither a guard page
	// nor no-access. Another plugin's hook lives in its own image or in SKSE's trampoline (private memory), and neither is ever freed
	// while the game runs, so a place live when the fix is installed stays live for as long as the fix chains to it
	[[nodiscard]] constexpr bool LiveCode(std::uint32_t a_state, std::uint32_t a_protect) noexcept
	{
		constexpr std::uint32_t kCommit = 0x1000, kExecuteAny = 0xF0, kNoAccess = 0x01, kGuard = 0x100;
		return a_state == kCommit && (a_protect & kExecuteAny) != 0 && (a_protect & (kNoAccess | kGuard)) == 0;
	}

	// a_targetLive: LiveCode of the place the call goes to
	[[nodiscard]] constexpr Site Judge(std::optional<std::uintptr_t> a_target, std::uintptr_t a_erase, std::uintptr_t a_exeBegin,
		std::uintptr_t a_exeEnd, bool a_targetLive) noexcept
	{
		if (!a_target) {
			return Site::kLeave;
		}
		if (*a_target == a_erase) {
			return Site::kGame;
		}
		return (*a_target < a_exeBegin || *a_target >= a_exeEnd) && a_targetLive ? Site::kChain : Site::kLeave;
	}

	// [first, last) of the lights the game's erase takes: a count equal to the size takes them all, whatever the index (read in the
	// exe); otherwise the range from the index, clamped to the array here (the game's erase does not clamp it)
	[[nodiscard]] constexpr std::pair<std::uint32_t, std::uint32_t> ErasedRange(std::uint32_t a_index, std::uint32_t a_count, std::uint32_t a_size) noexcept
	{
		if (a_count == a_size) {
			return { 0, a_size };
		}
		if (a_index >= a_size) {
			return { a_size, a_size };
		}
		return { a_index, a_index + (std::min)(a_count, a_size - a_index) };
	}
}
