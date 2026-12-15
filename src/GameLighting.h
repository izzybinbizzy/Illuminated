#pragma once
// Which lighting the game draws with - found once, at data load, never picked by the player. ONE copy for every
// lighting plugin of ours (Tools\Shared Plugin Code, shared.json); each plugin's own Lighting.cpp keeps only its rulings.
//
//   Community Shaders   CommunityShaders.dll loaded (Bottled Shaders and Open Shaders keep the name). Light Limit Fix then reads the
//                       first words of every light as its flags, cutoff and record, so a light of ours carries its words. Inverse
//                       square only where one of its shaders draws it: the 1.4.6 add-on's file, or Light Limit Fix's attenuation
//                       naming InverseSquare (built in since Bottled Shaders 1.0.10); with neither every light is drawn linear
//   ENB                 a loaded module exports ENBGetSDKVersion (ENB's SDK): its d3d11.dll proxy, or any name an injector gave it
//   Vanilla             neither
// Left-behind files never decide: ENB's settings and the shader files without their DLL are only named in the log. Community
// Shaders wins over an ENB loaded beside it, since Light Limit Fix reads the words whatever ENB does.
//
// ENB is found the way hakasapl's PGPatcher finds it (PGLite/src/ShaderFrameworks.cpp, GPL-3.0; "how TerrainHelper looks for
// it"): one list of the loaded modules, each asked for the export. A list that cannot be read is no ENB, said in the log - the
// copies before this one let ENB's leftover settings files decide there, which made a Vanilla game read as ENB.
//
// It needs no game and no logging library (Describe hands the carrier its log lines), so an off-game test reads it as it is.
// Include it from one .cpp only.

#include "ShaderText.h"

#include <Windows.h>

#include <Psapi.h>

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace GameLighting
{
	enum class Lighting : int
	{
		kShaders = 0,
		kEnb = 1,
		kVanilla = 2
	};

	struct Found
	{
		// before Read: Vanilla, the only value that agrees with every flag below at its default (no DLL, no shader, no ENB)
		Lighting lighting{ Lighting::kVanilla };
		bool     communityShaders{ false };       // CommunityShaders.dll loaded: Light Limit Fix reads every light's first words
		bool     inverseSquare{ false };          // ... and one of its shaders draws inverse square
		bool     shaderAddOn{ false };            // the 1.4.6 add-on's shader file is in Data (logged; it counts only with the DLL)
		bool     shaderAddOnOff{ false };         // ... it is there with code, but Community Shaders does not load it (logged)
		bool     shaderInLightLimitFix{ false };  // Light Limit Fix's attenuation names InverseSquare (the same)
		bool     shadowSystem{ false };           // the shader mod gives many local lights a shadow of their own (Detail::ShadowSystem)
		bool     enb{ false };                    // a loaded module exports ENBGetSDKVersion
		bool     enbFilesLeft{ false };           // enbseries.ini / enblocal.ini in the game folder (logged only)
		bool     modulesListed{ true };           // false: the module list could not be read, so no ENB was assumed
		bool     shadersRead{ true };             // false: the game folder or a shader file above could not be read (not "missing")
		bool     enbFilesChecked{ true };         // false: whether an ENB settings file is there could not be checked (logged only)
	};

	[[nodiscard]] constexpr Lighting Decide(bool a_communityShaders, bool a_enb) noexcept
	{
		return a_communityShaders ? Lighting::kShaders : a_enb ? Lighting::kEnb :
		                                                         Lighting::kVanilla;
	}
	static_assert(Decide(true, true) == Lighting::kShaders && Decide(true, false) == Lighting::kShaders &&
				  Decide(false, true) == Lighting::kEnb && Decide(false, false) == Lighting::kVanilla);

	[[nodiscard]] constexpr const char* Name(Lighting a_lighting) noexcept
	{
		switch (a_lighting) {
		case Lighting::kEnb:
			return "ENB";
		case Lighting::kVanilla:
			return "Vanilla";
		default:
			return "Community Shaders";
		}
	}

	namespace Detail
	{
		// one of Community Shaders' settings files as a JSON object; nothing when it is not there or cannot be read or parsed
		[[nodiscard]] inline nlohmann::json CsSettings(const std::filesystem::path& a_file)
		{
			std::ifstream in(a_file, std::ios::binary);
			if (!in) {
				return {};
			}
			auto settings = nlohmann::json::parse(in, nullptr, false);
			return settings.is_object() ? settings : nlohmann::json{};
		}

		// Community Shaders' own switch, as it reads it: a feature named true under "Disable at Boot" is never loaded, and its shader
		// file then draws nothing. Its loader starts from SettingsDefault.json and puts each top-level key of SettingsUser.json over
		// it, so the user file's section, when it has one, replaces the default's whole. A file that is not there, or cannot be read
		// or parsed, switches nothing off; its override files are not read here
		[[nodiscard]] inline bool DisabledAtBoot(const std::filesystem::path& a_root, std::string_view a_feature)
		{
			const auto folder = a_root / "Data/SKSE/Plugins/CommunityShaders";
			const auto user = CsSettings(folder / "SettingsUser.json");
			const auto settings = user.contains("Disable at Boot") ? user : CsSettings(folder / "SettingsDefault.json");
			const auto boot = settings.find("Disable at Boot");
			if (boot == settings.end() || !boot->is_object()) {
				return false;
			}
			const auto feature = boot->find(std::string(a_feature));
			return feature != boot->end() && feature->is_boolean() && feature->get<bool>();
		}

		// whether a shader's CODE names a_word: text in // and /* */ comments is left out, so a note such as "InverseSquare is not
		// supported" in a linear shader never turns inverse square on. Game-free
		[[nodiscard]] inline bool CodeHolds(std::string_view a_text, std::string_view a_word)
		{
			return ShaderText::Holds(a_text, a_word);
		}

		enum class Read
		{
			kAbsent,  // not there
			kWhole,   // read whole into the text
			kUnread   // there, but not read whole
		};

		[[nodiscard]] inline Read ReadWhole(const std::filesystem::path& a_file, std::string& a_text)
		{
			std::error_code ec;
			if (!std::filesystem::exists(a_file, ec)) {
				return ec ? Read::kUnread : Read::kAbsent;
			}
			const std::uintmax_t size = std::filesystem::file_size(a_file, ec);
			// a shader file is a few kilobytes: anything past 16 MB is not one and counts as unread, never a huge allocation
			if (ec || size > 16u * 1024u * 1024u) {
				// a file gone between the look and its size is absent
				return ec == std::errc::no_such_file_or_directory ? Read::kAbsent : Read::kUnread;
			}
			std::ifstream in{ a_file, std::ios::binary };
			if (!in) {
				return std::filesystem::exists(a_file, ec) || ec ? Read::kUnread : Read::kAbsent;
			}
			a_text.assign(static_cast<std::size_t>(size), '\0');
			in.read(a_text.data(), static_cast<std::streamsize>(a_text.size()));
			// read whole only when the size read is all there is: a file that grew since its size was taken is not read whole
			// the end-of-file look counts only when it ended cleanly: a read error there also answers EOF. The read's count is kept
			// first, since peek() sets the stream's count to 0
			const auto got = static_cast<std::uintmax_t>(in.gcount());
			const auto next = in.peek();
			if (got != size || next != std::char_traits<char>::eof() || in.bad()) {
				return Read::kUnread;
			}
			return Read::kWhole;
		}

		// the start of a file another program may still be writing (Community Shaders' log): its first a_most bytes, a last line cut
		// there left out (a_cut says so); nothing when it cannot be opened or read
		[[nodiscard]] inline std::optional<std::string> ReadHead(const std::filesystem::path& a_file, std::size_t a_most, bool& a_cut)
		{
			std::ifstream in{ a_file, std::ios::binary };
			if (!in) {
				return std::nullopt;
			}
			std::string text(a_most, '\0');
			in.read(text.data(), static_cast<std::streamsize>(text.size()));
			if (in.bad()) {
				return std::nullopt;
			}
			text.resize(static_cast<std::size_t>(in.gcount()));
			a_cut = text.size() == a_most;
			if (a_cut) {
				const auto lastEnd = text.rfind('\n');
				text.resize(lastEnd == std::string::npos ? 0 : lastEnd + 1);
			}
			return text;
		}

		// false when the file is not there; nullopt when it is there but could not be read
		[[nodiscard]] inline std::optional<bool> FileNames(const std::filesystem::path& a_file, std::string_view a_word)
		{
			std::string text;
			switch (ReadWhole(a_file, text)) {
			case Read::kAbsent:
				return false;
			case Read::kWhole:
				return CodeHolds(text, a_word);
			case Read::kUnread:
			default:
				return std::nullopt;
			}
		}

		// whether a file is there - a regular file, never a folder of that name; an error other than "not found" leaves a_unread set
		[[nodiscard]] inline bool There(const std::filesystem::path& a_file, bool& a_unread)
		{
			std::error_code ec;
			const bool      there = std::filesystem::is_regular_file(a_file, ec);
			a_unread = a_unread || (static_cast<bool>(ec) && ec != std::errc::no_such_file_or_directory);
			return there;
		}

		// whether the shader mod schedules local shadows itself: Open Shaders (its demand shader, its scheduler not switched off) or
		// Bottled Shaders with Local Light Shadows on. Elsewhere a shadow light lives off the game's four slots and one past them is
		// drawn by nobody, so a light handed over as a shadow light would go dark
		[[nodiscard]] inline bool ShadowSystem(const std::filesystem::path& a_root, bool& a_unread)
		{
			const bool demand = There(a_root / "Data/Shaders/LightLimitFix/ShadowDemandCS.hlsl", a_unread);
			const bool cache = There(a_root / "Data/Shaders/LightLimitFix/LocalShadowCopyCS.hlsl", a_unread);
			if ((!demand && !cache) || DisabledAtBoot(a_root, "LightLimitFix")) {
				return false;
			}
			const auto part = [](const nlohmann::json& a_in, const char* a_key) { return a_in.contains(a_key) ? a_in.at(a_key) : nlohmann::json{}; };
			const auto on = [](const nlohmann::json& a_switch, bool a_default) { return a_switch.is_boolean() ? a_switch.get<bool>() : a_default; };
			const auto folder = a_root / "Data/SKSE/Plugins/CommunityShaders";
			auto       section = part(CsSettings(folder / "SettingsUser.json"), "Light Limit Fix");
			if (section.is_null()) {
				section = part(CsSettings(folder / "SettingsDefault.json"), "Light Limit Fix");
			}
			return demand ? on(part(part(section, "ShadowSettings"), "Enabled"), true) : on(part(section, "EnableLocalShadows"), false);
		}

		[[nodiscard]] inline std::optional<bool> EnbLoaded()
		{
			std::vector<HMODULE> modules(256);
			DWORD                needed = 0;
			int                  failed = 0;
			for (;;) {
				const auto size = static_cast<DWORD>(modules.size() * sizeof(HMODULE));
				if (!::K32EnumProcessModules(::GetCurrentProcess(), modules.data(), size, &needed)) {
					// a DLL loading or unloading during the walk can fail it once: tried again before the lighting falls back
					if (++failed < 3) {
						continue;
					}
					return std::nullopt;
				}
				if (needed <= size) {
					break;
				}
				modules.resize(needed / sizeof(HMODULE));
			}
			const auto count = needed / sizeof(HMODULE);
			for (std::size_t i = 0; i < count; ++i) {
				// a counted reference: a module unloaded after the list cannot be read through a stale handle
				HMODULE held = nullptr;
				if (::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(modules[i]), &held)) {
					const bool found = ::GetProcAddress(held, "ENBGetSDKVersion") != nullptr;
					::FreeLibrary(held);
					if (found) {
						return true;
					}
				}
			}
			return false;
		}
	}

	// once, at data load, on the main thread. a_csLog: Community Shaders' log of this session (CommunityShaders.log in the SKSE log
	// folder), its own word on whether it loaded the 1.4.6 inverse-square add-on; empty: the files alone judge it
	[[nodiscard]] inline Found Read(const std::filesystem::path& a_csLog)
	{
		Found           out;
		std::error_code rootError;
		const auto      root = std::filesystem::current_path(rootError);
		out.communityShaders = ::GetModuleHandleW(L"CommunityShaders.dll") != nullptr;
		bool shaderUnread = static_cast<bool>(rootError);
		bool enbUnread = shaderUnread;
		if (!rootError) {
			// a file that could not be read counts as not there (no inverse square from it) and is logged as unread
			// the add-on counts only when its contents can be read (a file the shader compiler cannot open draws nothing): a file
			// that is there and unreadable is logged as unread, never taken as inverse square
			const auto addOn = root / "Data/Shaders/InverseSquareLighting/InverseSquareLighting.hlsli";
			if (Detail::There(addOn, shaderUnread)) {
				// read whole or not is what counts here: the word itself is not asked of the add-on; one gone since the look is absent
				std::string text;
				const auto  read = Detail::ReadWhole(addOn, text);
				// a file with no code draws nothing: no add-on (empty, a UTF-8 mark alone, only comments, include guards or a branch the
				// compiler leaves out); one that only includes its implementation has code
				// ... and loaded by Community Shaders - one it does not load leaves Light Limit Fix on its linear path. Its own log of this
				// session says so first (ShaderText::AddOnLoadedPerLog, its first MiB: the feature lines come at its plugin load); a log that
				// says neither leaves it to the files: the feature's .ini in Shaders\Features at a version it loads, and not switched off at boot
				const bool  code = read == Detail::Read::kWhole && ShaderText::HasCode(text);
				bool        cut = false;
				const auto  head = a_csLog.empty() ? std::nullopt : Detail::ReadHead(a_csLog, std::size_t{ 1 } << 20, cut);
				const auto  perLog = head ? ShaderText::AddOnLoadedPerLog(*head, cut) : std::nullopt;
				std::string ini;
				const auto  iniRead = Detail::ReadWhole(root / "Data/Shaders/Features/InverseSquareLighting.ini", ini);
				shaderUnread = shaderUnread || iniRead == Detail::Read::kUnread;
				const bool loaded = perLog ? *perLog :
				                             iniRead == Detail::Read::kWhole && ShaderText::FeatureIniLoads(ini) &&
				                                 !Detail::DisabledAtBoot(root, "InverseSquareLighting");
				out.shaderAddOnOff = code && !loaded;
				out.shaderAddOn = code && !out.shaderAddOnOff;
				shaderUnread = shaderUnread || read == Detail::Read::kUnread;
			}
			const auto inLlf = Detail::FileNames(root / "Data/Shaders/LightLimitFix/Attenuation.hlsli", "InverseSquare");
			out.shaderInLightLimitFix = inLlf.value_or(false);
			shaderUnread = shaderUnread || !inLlf.has_value();
			out.shadowSystem = out.communityShaders && Detail::ShadowSystem(root, shaderUnread);
			const bool series = Detail::There(root / "enbseries.ini", enbUnread);
			const bool local = Detail::There(root / "enblocal.ini", enbUnread);
			out.enbFilesLeft = series || local;
		}
		out.shadersRead = !shaderUnread;
		out.enbFilesChecked = !enbUnread;
		out.inverseSquare = out.communityShaders && (out.shaderAddOn || out.shaderInLightLimitFix);
		const auto enb = Detail::EnbLoaded();
		out.modulesListed = enb.has_value();
		out.enb = enb.value_or(false);
		out.lighting = Decide(out.communityShaders, out.enb);
		return out;
	}

	// whether the shader mod still casts local shadows itself, asked again after a loading screen (Detail::ShadowSystem off its saved
	// settings). Only a yes is ever asked again: its shadow hooks go in at the game's start, so one switched on since counts from the next
	[[nodiscard]] inline bool ShadowSystemStill()
	{
		std::error_code ec;
		const auto      root = std::filesystem::current_path(ec);
		bool            unread = false;
		return !ec && Detail::ShadowSystem(root, unread);
	}

	// the files alone judge the add-on (a carrier that hands no log)
	[[nodiscard]] inline Found Read() { return Read(std::filesystem::path{}); }

	// what every carrier logs: one info line and its warnings (written by the carrier's own log, so this header needs none)
	struct Lines
	{
		std::string              info;
		std::vector<std::string> warnings;
	};

	[[nodiscard]] inline Lines Describe(const Found& a_found)
	{
		// each leftover is named on the files it is about: ENB settings with no ENB running, shader files with no Community Shaders
		const bool enbLeft = a_found.enbFilesLeft && !a_found.enb && !a_found.communityShaders;
		const bool addOnLeft = a_found.shaderAddOn && !a_found.communityShaders;
		const bool llfLeft = a_found.shaderInLightLimitFix && !a_found.communityShaders;
		Lines      out;
		out.info = std::format(
			"lighting: {} (found by itself - CommunityShaders.dll {}, inverse square shader {}{}, in Light Limit Fix {}{}, ENB running {}, "
			"ENB settings in the game folder {}{}); lights drawn {}, shadows for many lights {}",
			Name(a_found.lighting), a_found.communityShaders ? "loaded" : "not loaded",
			a_found.shaderAddOn ? "installed" :
								  (a_found.shaderAddOnOff ? "installed but not loaded by Community Shaders (its log, or its feature file and boot switch)" : "not installed"),
			addOnLeft ? " - left over, not used" : "", a_found.shaderInLightLimitFix ? "yes" : "no", llfLeft ? " - left over, not used" : "",
			a_found.enb ? "yes" : "no",
			a_found.enbFilesLeft ? "yes" : "no", enbLeft ? " - left over, not used" : "", a_found.inverseSquare ? "inverse square" : "plain", a_found.shadowSystem ? "yes" : "no");
		if (!a_found.shadersRead) {
			out.warnings.emplace_back("lighting: the game folder or a shader file in it could not be read - a file that could not be read counts as not there");
		}
		if (!a_found.enbFilesChecked) {
			out.warnings.emplace_back("lighting: whether ENB settings files are in the game folder could not be checked - it is only logged, nothing depends on it");
		}
		if (!a_found.modulesListed) {
			out.warnings.emplace_back("lighting: the loaded modules could not be listed - no ENB assumed");
		}
		if (a_found.communityShaders && !a_found.inverseSquare && a_found.shadersRead) {
			out.warnings.emplace_back("lighting: CommunityShaders.dll is loaded but no shader of it names inverse square - every light of ours is drawn plain (linear)");
		}
		return out;
	}
}
