// The Floor Light Fix module of Lingering Light Fix (master: Tools\Shared Plugin Code, every copy kept equal by shared code sync.py)
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.
//
// What it does and why: FloorLightFix.h. Every address by its Address Library id in each build; the per-build sites were read in
// the 1.5.97, 1.6.1170 and 1.7.104 exes (the Signatures sheet's rows 99699 / 106333, 99773 / 106419, 99746 / 106392, 106335 +0x732).
#include "PCH.h"

#include "FloorLightFix.h"
#include "FloorLightMath.h"

#include "REX/W32/KERNEL32.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <utility>

namespace FloorLightFix
{
	namespace
	{
		using Lights = RE::BSTArray<RE::NiPointer<RE::BSLight>>;

		// the mark the first copy of ours that goes in leaves in the game process, so every later copy stands down
		constexpr const wchar_t* kMark = L"FLOOR_LIGHT_FIX_INSTALLED";

		REL::Relocation<void(RE::BSLight*)> gClearGeometries{};
		std::atomic<std::uint64_t>          gCleared{ 0 };
		std::atomic<bool>                   gInstalled{ false };

		// the lights the game's erase is about to take leave every surface's list first; no C++ exception may leave a hook (a fault
		// inside the game's own call is not one, and passes this catch)
		void ClearErased(Lights* a_array, std::uint32_t a_index, std::uint32_t a_count) noexcept
		{
			try {
				if (a_array) {
					const auto [first, last] = FloorLightMath::ErasedRange(a_index, a_count, a_array->size());
					for (auto i = first; i < last; ++i) {
						if (auto* light = (*a_array)[i].get(); light && !light->geomList.empty()) {
							gClearGeometries(light);
							gCleared.fetch_add(1, std::memory_order_relaxed);
						}
					}
				}
			} catch (...) {
			}
		}

		// one thunk per site, so each goes on to what that site called before ours went in: the game's erase, or another plugin's
		// hook of the same call (the workbook's step 3: chain to it)
		template <std::size_t N>
		struct Erase
		{
			static void Thunk(Lights* a_array, std::uint32_t a_index, std::uint32_t a_count)
			{
				ClearErased(a_array, a_index, a_count);
				// what this calls can be another plugin's hook of the same call: no C++ exception of its may leave into the game's code
				try {
					original(a_array, a_index, a_count);
				} catch (...) {
					static std::atomic<bool> told{ false };
					if (!told.exchange(true)) {
						try {
							SKSE::log::error("Floor Light Fix: the call after ours at a light erase threw an exception; it was stopped here");
						} catch (...) {
						}
					}
				}
			}
			static inline REL::Relocation<decltype(&Thunk)> original{};
		};

		struct SitePlan
		{
			std::uintptr_t       at{};
			const char*          name{};
			std::uintptr_t       target{};
			FloorLightMath::Site state{ FloorLightMath::Site::kLeave };
		};

		[[nodiscard]] std::array<std::uint8_t, 5> ReadCall(std::uintptr_t a_site) noexcept
		{
			std::array<std::uint8_t, 5> bytes{};
			std::memcpy(bytes.data(), reinterpret_cast<const void*>(a_site), bytes.size());
			return bytes;
		}

		// the place a call goes to is code that may run now (FloorLightMath::LiveCode, read off VirtualQuery)
		[[nodiscard]] bool LiveCodeAt(std::optional<std::uintptr_t> a_at) noexcept
		{
			REX::W32::MEMORY_BASIC_INFORMATION info{};
			return a_at && REX::W32::VirtualQuery(reinterpret_cast<const void*>(*a_at), &info, sizeof(info)) == sizeof(info) &&
			       FloorLightMath::LiveCode(info.state, info.protect);
		}

		template <std::size_t N>
		void Write(SKSE::Trampoline& a_trampoline, const SitePlan& a_site)
		{
			// the original is in place before the call points at the thunk
			Erase<N>::original = REL::Relocation<decltype(&Erase<N>::Thunk)>{ a_site.target };
			static_cast<void>(a_trampoline.write_call<5>(a_site.at, Erase<N>::Thunk));
		}
	}

	void Install() noexcept
	{
		// nothing may leave into the plugin's load: a log line can throw (a locked log file, low memory)
		try {
			std::array<wchar_t, 8> mark{};
			if (REX::W32::GetEnvironmentVariableW(kMark, mark.data(), static_cast<std::uint32_t>(mark.size())) != 0) {
				SKSE::log::info("Floor Light Fix not installed here: another mod of ours already installed it in this game");
				return;
			}
			const auto game = REL::Module::get().version();
			if (REL::Module::IsVR()) {
				SKSE::log::info("Floor Light Fix not installed: Skyrim VR's sites were never read, and this game is {}", game.string("."));
				return;
			}
			// only a build whose call sites were read: elsewhere a site offset may land on other code, and an Address Library id
			// missing there stops the game at its first lookup (CommonLib's id2offset has no soft failure)
			if (!FloorLightMath::SitesRead(game[0], game[1], game[2])) {
				SKSE::log::info("Floor Light Fix not installed: its call sites were read in Skyrim 1.5.97, 1.6.1170 and 1.7.104, and this game is {}",
					game.string("."));
				return;
			}
			auto&             trampoline = SKSE::GetTrampoline();
			const std::size_t needed = REL::Module::IsAE() ? kTrampolineBytes : kTrampolineBytesSE;
			if (trampoline.free_size() < needed) {
				SKSE::log::warn("Floor Light Fix not installed: only {} of the {} trampoline bytes it needs are left in this plugin's trampoline",
					trampoline.free_size(), needed);
				return;
			}

			// 1.5.97: only the drain erases without clearing first (its light pass erases through 99746, which clears itself)
			const auto              erase = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(99773, 106419) }.address();
			std::array<SitePlan, 2> sites{};
			std::size_t             count = 0;
			if (REL::Module::IsAE()) {
				sites[count++] = { REL::Relocation<std::uintptr_t>{ REL::ID(106335), FloorLightMath::Game1170::kPassCall }.address(), "the per-light pass" };
			}
			sites[count++] = { REL::Relocation<std::uintptr_t>{ RELOCATION_ID(99699, 106333), REL::VariantOffset(FloorLightMath::Game1597::kDrainCall, FloorLightMath::Game1170::kDrainCall, 0x0) }.address(),
				"the RemoveLight queue drain" };

			const auto text = REL::Module::get().segment(REL::Segment::textx);
			for (std::size_t i = 0; i < count; ++i) {
				auto&      site = sites[i];
				const auto target = FloorLightMath::CallTarget(ReadCall(site.at), site.at);
				site.state = FloorLightMath::Judge(target, erase, text.address(), text.address() + text.size(), LiveCodeAt(target));
				site.target = target.value_or(0);
				if (site.state == FloorLightMath::Site::kLeave) {
					// a build whose site moved, or a call the game does not make there: nothing is written by halves
					SKSE::log::warn("Floor Light Fix not installed on {}: {} does not hold the call onto the erase this fix was written for, or another plugin's hook of it in live code",
						game.string("."), site.name);
					return;
				}
			}

			gClearGeometries = REL::Relocation<void(RE::BSLight*)>{ RELOCATION_ID(101298, 108285) };
			Write<0>(trampoline, sites[0]);
			if (count == 2) {
				Write<1>(trampoline, sites[1]);
			}
			static_cast<void>(REX::W32::SetEnvironmentVariableW(kMark, L"1"));
			gInstalled.store(true);
			const auto said = [](const SitePlan& a_site) {
				return std::string(a_site.name) + (a_site.state == FloorLightMath::Site::kChain ? " (after another plugin's hook there)" : "");
			};
			SKSE::log::info("Floor Light Fix installed on {} at {}{}", game.string("."), said(sites[0]), count == 2 ? " and " + said(sites[1]) : "");
		} catch (...) {
			try {
				SKSE::log::error("Floor Light Fix: the install stopped on an exception (low memory?) - the fix may be in at every site, some or none");
			} catch (...) {
			}
		}
	}

	bool Installed() noexcept
	{
		return gInstalled.load();
	}

	std::uint64_t TakeCleared() noexcept
	{
		return gCleared.exchange(0, std::memory_order_relaxed);
	}
}
