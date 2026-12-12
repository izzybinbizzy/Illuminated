// The Floor Light Fix, shared by our lighting mods (master: Tools\Shared Plugin Code, every copy kept equal by shared code sync.py)
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.
//
// The off-game checks of FloorLightMath.h (no game needed), run by each carrying plugin's own tests: call Run with the test's
// check function and add kCount to its floor.
#pragma once

#include "FloorLightMath.h"

#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>

namespace FloorLightChecks
{
	using Check = void (*)(bool a_ok, const char* a_what, int a_line);

	// the checks one Run makes (raise it when checks are added)
	inline constexpr int kCount = 49;

	namespace Detail
	{
		inline std::array<std::uint8_t, 5> Call(std::int32_t a_rel, std::uint8_t a_op = 0xE8)
		{
			const auto u = static_cast<std::uint32_t>(a_rel);
			return { a_op, static_cast<std::uint8_t>(u), static_cast<std::uint8_t>(u >> 8), static_cast<std::uint8_t>(u >> 16),
				static_cast<std::uint8_t>(u >> 24) };
		}
	}

	inline void Run(Check a_check)
	{
#define FLC(x) a_check((x), #x, __LINE__)
		using Detail::Call;
		using FloorLightMath::CallTarget;

		// the target counts from the end of the 5-byte call, forward and backward, to the farthest a rel32 reaches
		constexpr std::uintptr_t site = 0x1414A1C72;
		FLC(CallTarget(Call(0x100), site) == site + 5 + 0x100);
		FLC(CallTarget(Call(-0x10), site) == site + 5 - 0x10);
		FLC(CallTarget(Call(0), site) == site + 5);
		FLC(CallTarget(Call(std::numeric_limits<std::int32_t>::max()), site) == site + 5 + 0x7FFFFFFF);
		FLC(CallTarget(Call(std::numeric_limits<std::int32_t>::min()), site) == site + 5 - 0x80000000ull);
		// anything but E8 is not a call this was written for: a jump, a nop, a breakpoint
		FLC(!CallTarget(Call(0x100, 0xE9), site).has_value());
		FLC(!CallTarget(Call(0x100, 0x90), site).has_value());
		FLC(!CallTarget(Call(0x100, 0xCC), site).has_value());

		// the 5 bytes at each hooked site, copied out of the unpacked 1.6.1170 exe at its preferred base: each must read as a call
		// onto the erase, and the absolute addresses are pinned so the offsets cannot all move together
		{
			using namespace FloorLightMath::Game1170;
			constexpr std::uintptr_t              base = 0x140000000;
			constexpr std::array<std::uint8_t, 5> passBytes{ 0xE8, 0x79, 0x67, 0x00, 0x00 };
			constexpr std::array<std::uint8_t, 5> drainBytes{ 0xE8, 0x47, 0x6F, 0x00, 0x00 };
			FLC(base + kPass + kPassCall == 0x1414A1C72);
			FLC(base + kDrain + kDrainCall == 0x1414A14A4);
			FLC(base + kErase == 0x1414A83F0);
			FLC(CallTarget(passBytes, base + kPass + kPassCall) == base + kErase);
			FLC(CallTarget(drainBytes, base + kDrain + kDrainCall) == base + kErase);
		}
		// the drain's site in the unpacked 1.5.97 exe (its listing picture: `e8 b1 6e 00 00` at 0x1412B9D1A onto 0x1412C0BD0)
		{
			using namespace FloorLightMath::Game1597;
			constexpr std::uintptr_t              base = 0x140000000;
			constexpr std::array<std::uint8_t, 5> drainBytes{ 0xE8, 0xB1, 0x6E, 0x00, 0x00 };
			FLC(base + kDrain + kDrainCall == 0x1412B9D1A);
			FLC(base + kErase == 0x1412C0BD0);
			FLC(CallTarget(drainBytes, base + kDrain + kDrainCall) == base + kErase);
		}

		// the two sites in the unpacked 1.7.104 exe: the 1.6.1170 call offsets the hooks use, at 1.7.104's own function addresses
		{
			using namespace FloorLightMath::Game1704;
			using FloorLightMath::Game1170::kDrainCall;
			using FloorLightMath::Game1170::kPassCall;
			constexpr std::uintptr_t              base = 0x140000000;
			constexpr std::array<std::uint8_t, 5> passBytes{ 0xE8, 0xE9, 0x69, 0x00, 0x00 };
			constexpr std::array<std::uint8_t, 5> drainBytes{ 0xE8, 0xB7, 0x71, 0x00, 0x00 };
			FLC(base + kPass + kPassCall == 0x14150DB42);
			FLC(base + kDrain + kDrainCall == 0x14150D374);
			FLC(CallTarget(passBytes, base + kPass + kPassCall) == base + kErase);
			FLC(CallTarget(drainBytes, base + kDrain + kDrainCall) == base + kErase);
		}

		// what a site holds: the game's call (hook it), another plugin's hook outside the exe in live code (chain to it), anything else
		// (leave it) - a call out of the exe into memory that is not live code is never chained to
		{
			using FloorLightMath::Judge;
			using FloorLightMath::Site;
			constexpr std::uintptr_t exe = 0x140001000, exeEnd = 0x142000000, erase = 0x1414A83F0;
			FLC(Judge(erase, erase, exe, exeEnd, false) == Site::kGame);
			FLC(Judge(0x7FF812340000, erase, exe, exeEnd, true) == Site::kChain);
			FLC(Judge(0x13FFFF000, erase, exe, exeEnd, true) == Site::kChain);
			FLC(Judge(0x1414A9000, erase, exe, exeEnd, true) == Site::kLeave);
			FLC(Judge(std::nullopt, erase, exe, exeEnd, true) == Site::kLeave);
			FLC(Judge(exeEnd, erase, exe, exeEnd, true) == Site::kChain);
			FLC(Judge(0x7FF812340000, erase, exe, exeEnd, false) == Site::kLeave);
		}

		// live code: committed and runnable (execute, execute-read, execute-read-write, execute-write-copy); not reserved or freed memory,
		// not a page that only reads or writes, not a guard or no-access page
		{
			using FloorLightMath::LiveCode;
			FLC(LiveCode(0x1000, 0x20) && LiveCode(0x1000, 0x40) && LiveCode(0x1000, 0x10) && LiveCode(0x1000, 0x80));
			FLC(!LiveCode(0x2000, 0x20) && !LiveCode(0x10000, 0x01) && !LiveCode(0x1000, 0x04) && !LiveCode(0x1000, 0x02));
			FLC(!LiveCode(0x1000, 0x20 | 0x100) && !LiveCode(0x1000, 0x01));
		}

		// only the builds whose sites were read install: 1.5.97, 1.6.1170 and 1.7.104; any other SE / AE build (an older AE, an
		// older or newer Steam build) stands down before any Address Library lookup
		{
			using FloorLightMath::SitesRead;
			FLC(SitesRead(1, 5, 97));
			FLC(SitesRead(1, 6, 1170));
			FLC(!SitesRead(1, 6, 640));
			FLC(!SitesRead(1, 6, 659));
			FLC(SitesRead(1, 7, 104));
			FLC(!SitesRead(1, 7, 99));
			FLC(!SitesRead(1, 5, 80));
		}

		// the lights the hook clears: the ones the game's erase takes, clamped to the array (the game does not clamp; both sites pass 1)
		{
			using FloorLightMath::ErasedRange;
			using R = std::pair<std::uint32_t, std::uint32_t>;
			constexpr auto top = std::numeric_limits<std::uint32_t>::max();
			FLC(ErasedRange(3, 1, 8) == R(3, 4));
			FLC(ErasedRange(0, 1, 1) == R(0, 1));
			FLC(ErasedRange(7, 1, 8) == R(7, 8));
			// a count equal to the size takes the whole array, whatever the index
			FLC(ErasedRange(2, 5, 5) == R(0, 5));
			FLC(ErasedRange(8, 8, 8) == R(0, 8));
			FLC(ErasedRange(top, 8, 8) == R(0, 8));
			// a range running past the end stops at it; nothing past it, nothing for a count of 0 or an empty array
			FLC(ErasedRange(6, 4, 8) == R(6, 8));
			FLC(ErasedRange(9, 1, 8) == R(8, 8));
			FLC(ErasedRange(3, 0, 8) == R(3, 3));
			FLC(ErasedRange(0, 0, 0) == R(0, 0));
			FLC(ErasedRange(top, 2, 8) == R(8, 8));
			FLC(ErasedRange(4, top, 8) == R(4, 8));
		}
#undef FLC
	}
}
