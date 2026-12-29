// PluginLog.h - shared word for word by our SKSE plugins (master: Tools\Shared Plugin Code).
// Copyright (C) 2026 izzydoingit. GPL-3.0-or-later, as the plugin that carries it.
//
// A plugin writes its log only where "<its DLL's name> log on.txt" stands in Data\SKSE\Plugins, a file in the zip that is
// sent to somebody who reports a bug. Give SKSE::Init `.log = false` and call Open right after it: Init is noexcept, so a log
// file it cannot open (read-only, a guarded Documents folder) would end the game in there. SKSE::log::init is not used: it
// is empty in a VR build.
#pragma once

#include "REX/W32/KERNEL32.h"
#include "SKSE/SKSE.h"

#include <spdlog/sinks/basic_file_sink.h>

#include <array>
#include <filesystem>
#include <format>
#include <memory>
#include <string_view>
#include <system_error>
#include <utility>

namespace PluginLog
{
	// looked for in the game's Data folder, never beside the DLL: Mod Organizer names the DLL's own mod folder as its place
	[[nodiscard]] inline bool Wanted()
	{
		std::array<wchar_t, 1024> name{};
		const auto                length = REX::W32::GetModuleFileNameW(REX::W32::GetCurrentModule(), name.data(), static_cast<std::uint32_t>(name.size()));
		if (length == 0 || length >= name.size()) {
			return false;
		}
		auto path = std::filesystem::path(L"Data\\SKSE\\Plugins") / std::filesystem::path(std::wstring_view(name.data(), length)).stem();
		path += L" log on.txt";
		std::error_code error;
		return std::filesystem::is_regular_file(path, error);
	}

	// true when the log is open; without it every line is dropped before it is put together
	inline bool Open() noexcept
	{
		try {
			spdlog::set_level(spdlog::level::off);
			if (!Wanted()) {
				return false;
			}
			auto path = SKSE::log::log_directory();
			if (!path) {
				return false;
			}
			*path /= std::format("{}.log", SKSE::GetPluginName());
			auto log = std::make_shared<spdlog::logger>("global", std::make_shared<spdlog::sinks::basic_file_sink_mt>(path->string(), true));
			log->flush_on(spdlog::level::info);
			spdlog::set_default_logger(std::move(log));
			spdlog::set_pattern("[%T.%e] [%=5t] [%L] %v");
			spdlog::set_level(spdlog::level::info);
			SKSE::log::info("{} v{}", SKSE::GetPluginName(), SKSE::GetPluginVersion());
			return true;
		} catch (...) {
			return false;
		}
	}
}
