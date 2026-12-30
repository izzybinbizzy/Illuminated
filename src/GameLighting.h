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

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <ranges>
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
		bool     shadersOff{ false };             // ... saved with its shaders switched off: the game's own draw until they are switched on
		bool     inverseSquare{ false };          // ... and one of its shaders draws inverse square
		bool     shaderAddOn{ false };            // the 1.4.6 add-on's shader file is in Data (logged; it counts only with the DLL)
		bool     shaderAddOnOff{ false };         // ... it is there with code, but Community Shaders does not load it (logged)
		bool     shaderAddOnAlone{ false };       // ... it is loaded, but Light Limit Fix, which draws with it, is not (logged)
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

		// one of Community Shaders' settings files as a JSON object; nothing when it is not there or cannot be read whole or parsed -
		// a_unread, when asked for, is then set for one that is there. a_text, when asked for, gets the file as it stands
		[[nodiscard]] inline nlohmann::json CsSettings(const std::filesystem::path& a_file, bool* a_unread = nullptr, std::string* a_text = nullptr)
		{
			std::string own;
			auto&       text = a_text ? *a_text : own;
			const auto  read = ReadWhole(a_file, text);
			auto        settings = read == Read::kWhole ? nlohmann::json::parse(text, nullptr, false) : nlohmann::json{};
			if (settings.is_object()) {
				return settings;
			}
			if (a_unread && read != Read::kAbsent) {
				*a_unread = true;
			}
			return {};
		}

		// a value of a settings object, null when it holds none (or is no object)
		[[nodiscard]] inline nlohmann::json Part(const nlohmann::json& a_in, const char* a_key)
		{
			return a_in.contains(a_key) ? a_in.at(a_key) : nlohmann::json{};
		}

		// a file of an override or a pack that the shader mod's loaders refuse whole: it holds nothing but names that begin with "_", or its
		// "_metadata" is no object, its "enabled" no switch or one of its three texts no text. Nothing at all is refused too
		[[nodiscard]] inline bool Refused(const nlohmann::json& a_file)
		{
			bool says = false;
			for (auto it = a_file.begin(); it != a_file.end(); ++it) {
				says = says || !it.key().starts_with('_');
			}
			const auto about = Part(a_file, "_metadata");
			const auto wrong = [&about](const char* a_text) { return about.contains(a_text) && !about.at(a_text).is_string(); };
			return !says || (a_file.contains("_metadata") && !about.is_object()) || (about.contains("enabled") && !about.at("enabled").is_boolean()) ||
			       wrong("version") || wrong("description") || wrong("modName");
		}

		// one the shader mod lays over nothing: refused, or switched off by its author ("enabled": false)
		[[nodiscard]] inline bool LeftOut(const nlohmann::json& a_file)
		{
			const auto enabled = Part(Part(a_file, "_metadata"), "enabled");
			return Refused(a_file) || (enabled.is_boolean() && !enabled.get<bool>());
		}

		// whether the shader mod lays an override file over every feature, judged by its name as its own loader does: <mod>_Global.json, or a
		// name with no _<feature> in it (an underscore with nothing behind it names none)
		[[nodiscard]] inline bool ForEveryFeature(std::wstring_view a_stem)
		{
			const auto cut = a_stem.rfind(L'_');
			return a_stem.ends_with(L"_Global") || cut == std::wstring_view::npos || cut == 0 || cut + 1 == a_stem.size();
		}

		// a hidden or temporary override file, which its loader passes over
		[[nodiscard]] inline bool PassedOver(std::wstring_view a_stem) { return a_stem.starts_with(L'.') || a_stem.starts_with(L'~'); }

		// when this game was started, in seconds since 1970; 0 when Windows does not say
		[[nodiscard]] inline std::int64_t GameStarted() noexcept
		{
			FILETIME made{}, ended{}, kernel{}, user{};
			if (!::GetProcessTimes(::GetCurrentProcess(), &made, &ended, &kernel, &user)) {
				return 0;
			}
			const auto ticks = (static_cast<std::uint64_t>(made.dwHighDateTime) << 32) | made.dwLowDateTime;  // 100 ns since 1601
			return static_cast<std::int64_t>(ticks / 10000000u) - 11644473600;
		}

		// whether 1.4.6 laid this override for every feature over the settings in an earlier session: it does so once, notes the time in
		// AppliedOverrides.json, and passes over it from then on until the file changes. The record holds the standard library's hash of the
		// text in hexadecimal; a_text is the file as it stands, hashed as it is and with its line ends as a text read gives them
		[[nodiscard]] inline bool AppliedBefore(const nlohmann::json& a_applied, const std::filesystem::path& a_stem, const std::string& a_text, std::int64_t a_started)
		{
			const auto utf8 = a_stem.u8string();
			auto       key = std::string(utf8.begin(), utf8.end());
			if (!key.ends_with("_Global")) {
				key += key.ends_with('_') && key.size() > 1 ? "Global" : "_Global";
			}
			const auto it = a_applied.find(key);
			if (a_started <= 0 || it == a_applied.end() || !it->is_object()) {
				return false;
			}
			// an entry without these two is thrown away by its loader, and the override applied anew
			const auto first = Part(*it, "firstApplied"), last = Part(*it, "lastApplied"), hash = Part(*it, "hash");
			if (!hash.is_string() || !first.is_number() || (last.is_number() ? last : first).get<double>() >= static_cast<double>(a_started)) {
				return false;
			}
			const auto  noted = hash.get<std::string>();
			std::string lines;
			lines.reserve(a_text.size());
			for (std::size_t i = 0; i < a_text.size(); ++i) {
				if (a_text[i] != '\r' || i + 1 == a_text.size() || a_text[i + 1] != '\n') {
					lines.push_back(a_text[i]);
				}
			}
			return noted == std::format("{:x}", std::hash<std::string>{}(a_text)) || noted == std::format("{:x}", std::hash<std::string>{}(lines));
		}

		// in which order the shader mod lays its settings files over SettingsDefault.json, each over the one before
		enum class Order
		{
			kPlayerLast,     // Community Shaders up to 1.4.6: the overrides for every feature, each once, then the player's file
			kOverridesLast,  // from 1.4.7 on: the player's file, those overrides, then the player's own changes over them
			kPlayerAlone,    // Open Shaders from 2.21 on, and the builds before Community Shaders 2.0, which say 1.9: the player's file alone
			kNoDefault       // Community Shaders from 2.0 on: the player's file alone, and no SettingsDefault.json under it
		};

		using Version = std::array<unsigned, 4>;

		// the version a loaded module names in its own resources: the fixed block stands 40 bytes into the version resource; nothing without one
		[[nodiscard]] inline std::optional<Version> ModuleVersion(HMODULE a_module)
		{
			const auto                   found = a_module ? ::FindResourceW(a_module, MAKEINTRESOURCEW(1), MAKEINTRESOURCEW(16)) : nullptr;
			const auto                   held = found ? ::LoadResource(a_module, found) : nullptr;
			const auto*                  bytes = held ? static_cast<const std::byte*>(::LockResource(held)) : nullptr;
			std::array<std::uint32_t, 4> block{};  // its signature, its own version, the file's version in two halves
			if (!bytes || ::SizeofResource(a_module, found) < 40 + sizeof(block)) {
				return std::nullopt;
			}
			std::memcpy(block.data(), bytes + 40, sizeof(block));
			return block[0] == 0xFEEF04BDu ? std::optional(Version{ block[2] >> 16, block[2] & 0xFFFFu, block[3] >> 16, block[3] & 0xFFFFu }) : std::nullopt;
		}

		// a_openShaders: Open Shaders keeps the name and counts its own versions
		[[nodiscard]] inline Order OrderOf(const std::optional<Version>& a_version, bool a_openShaders)
		{
			if (a_version && *a_version < Version{ 1, 4, 7, 0 }) {
				return Order::kPlayerLast;
			}
			if (!a_version || *a_version < (a_openShaders ? Version{ 2, 21, 0, 0 } : Version{ 1, 9, 0, 0 })) {
				return Order::kOverridesLast;
			}
			return a_openShaders || *a_version < Version{ 2, 0, 0, 0 } ? Order::kPlayerAlone : Order::kNoDefault;
		}

		// whether this game wrote that log: each shader mod keeps one under a name of its own, and one that is gone leaves its last behind.
		// A file's time counts from 1601 here, as Windows' does
		[[nodiscard]] inline bool OfThisGame(const std::filesystem::path& a_log)
		{
			std::error_code ec;
			const auto      written = std::filesystem::last_write_time(a_log, ec).time_since_epoch();
			return !ec && std::chrono::duration_cast<std::chrono::seconds>(written).count() - 11644473600 >= GameStarted();
		}

		// the settings folder beside the shader mod's own DLL: under Mod Organizer that is the mod's folder, not the game's. Asked with the call
		// Mod Organizer leaves alone, as the shader mod does: the plain GetModuleFileNameW hands back the game's folder there. Empty without the DLL
		[[nodiscard]] inline std::filesystem::path OwnFolder()
		{
			const auto                module = ::GetModuleHandleW(L"CommunityShaders.dll");
			std::array<wchar_t, 1024> name{};
			const auto                length = module ? ::K32GetModuleFileNameExW(::GetCurrentProcess(), module, name.data(), static_cast<DWORD>(name.size())) : 0;
			return length == 0 || length >= name.size() ? std::filesystem::path{} : std::filesystem::path(name.data()).parent_path() / "CommunityShaders";
		}

		// a section of the shader mod's settings as its loader puts it together. The player's file holds whole sections and takes the default's
		// place; an override is merged into what is there, value by value, and a value that is no switch or no section takes the place of one all
		// the same. A file that is not there, or cannot be read or parsed, adds nothing
		[[nodiscard]] inline nlohmann::json Section(const std::filesystem::path& a_root, const char* a_section, Order a_order, bool* a_unread)
		{
			const auto folder = a_root / "Data/SKSE/Plugins/CommunityShaders";
			const auto user = CsSettings(folder / "SettingsUser.json", a_unread);
			const bool own = user.contains(a_section);
			auto       laid = own                          ? user.at(a_section) :
			                  a_order == Order::kNoDefault ? nlohmann::json{} :
			                                                 Part(CsSettings(folder / "SettingsDefault.json", a_unread), a_section);
			if (a_order >= Order::kPlayerAlone || (a_order == Order::kPlayerLast && own)) {
				return laid;
			}
			const auto lay = [&](const nlohmann::json& a_file) {
				if (!a_file.contains(a_section)) {
					return;
				}
				if (const auto& part = a_file.at(a_section); laid.is_object() && part.is_object()) {
					laid.merge_patch(part);
				} else {
					laid = part;
				}
			};
			const auto      applied = a_order == Order::kPlayerLast ? CsSettings(folder / "AppliedOverrides.json", a_unread) : nlohmann::json{};
			bool            any = false;  // an override of any kind is there: without one the player's changes over them are not looked at
			std::error_code ec;
			for (std::filesystem::directory_iterator it(folder / "Overrides", ec), end; !ec && it != end; it.increment(ec)) {
				const auto stem = it->path().stem().wstring();
				if (it->path().extension() != L".json" || PassedOver(stem)) {
					continue;
				}
				const bool every = ForEveryFeature(stem);
				if (any && !every) {
					continue;
				}
				std::string text;
				const auto  file = CsSettings(it->path(), every ? a_unread : nullptr, &text);
				any = any || !Refused(file);  // one switched off counts, one its loader refuses does not
				if (every && !LeftOut(file) && !AppliedBefore(applied, it->path().stem(), text, GameStarted())) {
					lay(file);
				}
			}
			if (a_unread && ec && ec != std::errc::no_such_file_or_directory) {
				*a_unread = true;  // the folder is there and could not be walked to its end
			}
			if (any && a_order == Order::kOverridesLast) {
				lay(CsSettings(folder / "Overrides/User/Global.user.json", a_unread));
			}
			return laid;
		}

		// a feature named true under "Disable at Boot" is never loaded, and its shader file then draws nothing. a_order nothing: a feature
		// wrongly taken as loaded would hurt this caller, so it takes the word of either order
		[[nodiscard]] inline bool DisabledAtBoot(const std::filesystem::path& a_root, std::string_view a_feature, std::optional<Order> a_order, bool* a_unread)
		{
			const auto off = [&](Order a_as) {
				const auto boot = Section(a_root, "Disable at Boot", a_as, a_unread);
				const auto it = boot.find(std::string(a_feature));
				return it != boot.end() && it->is_boolean() && it->get<bool>();
			};
			return a_order ? off(*a_order) : off(Order::kPlayerLast) || off(Order::kOverridesLast);
		}

		// whether a shader's CODE names a_word: text in // and /* */ comments is left out, so a note such as "InverseSquare is not
		// supported" in a linear shader never turns inverse square on. Game-free
		[[nodiscard]] inline bool CodeHolds(std::string_view a_text, std::string_view a_word)
		{
			return ShaderText::Holds(a_text, a_word);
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
			// a file that ends right there is whole; a look past the cap that fails is no answer at all
			a_cut = text.size() == a_most && in.peek() != std::char_traits<char>::eof();
			if (in.bad()) {
				return std::nullopt;
			}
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

		// the first Light Limit Fix with Open Shaders' demand shader
		inline constexpr std::array<unsigned, 4> kDemandMinimal{ 3, 4, 0, 0 };
		// the first one with Community Shaders' and Bottled Shaders' shadow cache (1.4.6's, 3-0-0, has none)
		inline constexpr std::array<unsigned, 4> kCacheMinimal{ 3, 3, 0, 0 };

		// whether a preset's or an override's Light Limit Fix file switches local shadows off. a_says reads the switch off a Light Limit Fix
		// section. Which presets are in use is the shader mod's own state, so any that does counts: too few shadow lights only cost a
		// shadow, one too many goes dark. Only files named for the feature (or an override for every feature) are opened.
		// a_featureOverrides: a mod's own override for the feature alone and the player's values over an override, no preset
		template <class Says>
		[[nodiscard]] inline bool LayerSwitchesOff(const std::filesystem::path& a_folder, const Says& a_says, bool& a_unread, bool a_featureOverrides = false)
		{
			for (const bool overrides : { false, true }) {
				if (a_featureOverrides && !overrides) {
					continue;
				}
				const char* const name = overrides ? "Overrides" : "Presets";
				std::error_code   ec;
				for (std::filesystem::recursive_directory_iterator it(a_folder / name, ec), end; !ec && it != end;
					it.increment(ec)) {
					auto stem = it->path().stem().wstring();
					// the player's own values over a mod's override (Overrides\User\<feature>.user.json, or Global.user.json)
					const bool own = stem.ends_with(L".user");
					if (own) {
						stem.resize(stem.size() - 5);
					}
					const bool every = overrides && !own ? ForEveryFeature(stem) : stem.ends_with(L"_Global") || stem == L"Global";
					if (it->path().extension() != L".json" || !(every || stem.ends_with(L"LightLimitFix"))) {
						continue;
					}
					if ((a_featureOverrides && every && !own) || (overrides && PassedOver(stem))) {
						continue;
					}
					const auto file = CsSettings(it->path(), &a_unread);
					if (!LeftOut(file) && a_says(every ? Part(file, "Light Limit Fix") : file) == std::optional<bool>(false)) {
						return true;
					}
				}
				// a folder that is there and could not be walked to its end may hold the one that switches it off
				a_unread = a_unread || (static_cast<bool>(ec) && ec != std::errc::no_such_file_or_directory);
			}
			return false;
		}

		// what the preset packs in use say of a switch. Community Shaders 2.0 and newer keeps their names in the player's file, the strongest last, and
		// lays each one's Baseline files under the player's own values, by their names; the switch of a pack stands nowhere else
		template <class Says>
		[[nodiscard]] inline std::optional<bool> PacksSay(const std::filesystem::path& a_folder, const nlohmann::json& a_ids, const Says& a_says, bool& a_unread)
		{
			std::optional<bool> out;
			for (auto id = a_ids.begin(); id != a_ids.end(); ++id) {
				if (!id->is_string() || id->get_ref<const std::string&>().find_first_of("/\\:") != std::string::npos || std::find(a_ids.begin(), id, *id) != id) {
					continue;  // no folder of a pack is named so; one named twice counts where it stands first
				}
				const auto& name = id->get_ref<const std::string&>();
				// the pack as the game sees it, then as it lies in the shader mod's own folder: its loader lays both
				for (const auto& folder : { a_folder, OwnFolder() }) {
					if (folder.empty()) {
						continue;
					}
					std::map<std::wstring, std::filesystem::path> files;
					std::error_code                               ec;
					for (std::filesystem::directory_iterator it(folder / "Presets" / std::u8string(name.begin(), name.end()) / "Baseline", ec), end; !ec && it != end; it.increment(ec)) {
						const auto stem = it->path().stem().wstring();
						if (it->path().extension() == L".json" && !PassedOver(stem) && stem.substr(stem.rfind(L'_') + 1) == L"LightLimitFix") {
							files.emplace(it->path().filename().wstring(), it->path());
						}
					}
					a_unread = a_unread || (static_cast<bool>(ec) && ec != std::errc::no_such_file_or_directory);
					for (const auto& path : files | std::views::values) {
						const auto file = CsSettings(path, &a_unread);
						if (const auto said = LeftOut(file) ? std::nullopt : a_says(file)) {
							out = said;
						}
					}
				}
			}
			return out;
		}

		// whether the shader mod was saved with its shaders switched off ("Enable Shaders"). The answer of the start stands for the session:
		// switched on in the game, a light made plain is still drawn right (Light Limit Fix draws one without the inverse-square flag linear), and
		// the switch in the game is mostly a short look at the difference, saved by nobody
		[[nodiscard]] inline bool ShadersOff(const std::filesystem::path& a_root, Order a_order, bool& a_unread)
		{
			// a file that could not be read may say the opposite, so nothing is taken for switched off then
			bool       unread = false;
			const auto on = Part(Section(a_root, "General", a_order, &unread), "Enable Shaders");
			a_unread = a_unread || unread;
			return on.is_boolean() && !on.get<bool>() && !unread;
		}

		// whether the shader mod schedules local shadows itself: Open Shaders (its demand shader, its scheduler not switched off) or
		// Bottled Shaders with Local Light Shadows on. Elsewhere a shadow light lives off the game's four slots and one past them is
		// drawn by nobody, so a light handed over as a shadow light would go dark. Asked only where Light Limit Fix is loaded (Read). a_unread: a file this rests on
		// could not be read; with no answer (nothing) that file could have said either. A switch that was read as off is off, whatever else could not be read
		// a_running: asked again while the game runs, of a system that was on at its start. Open Shaders keeps the answer of the start (its
		// switch counts from the next one), as does the feature's own file; only Community Shaders' and Bottled Shaders' switch moves at once
		[[nodiscard]] inline std::optional<bool> ShadowSystem(const std::filesystem::path& a_root, bool& a_unread, bool a_running = false)
		{
			// no shader mod ships both: with both there, one was laid over the other's files, and Open Shaders ships no cache shader to
			// lay over - unless an older install left it behind, so Open Shaders' own switch must not be off then either
			const bool cache = There(a_root / "Data/Shaders/LightLimitFix/LocalShadowCopyCS.hlsl", a_unread);
			const bool both = There(a_root / "Data/Shaders/LightLimitFix/ShadowDemandCS.hlsl", a_unread) && cache;
			const bool demand = !cache && There(a_root / "Data/Shaders/LightLimitFix/ShadowDemandCS.hlsl", a_unread);
			if (!demand && !cache) {
				return a_unread ? std::nullopt : std::optional<bool>(false);
			}
			if (a_running && demand) {
				return true;
			}
			// the shader left behind by a shader mod an older Community Shaders was laid over: the Light Limit Fix there has no scheduler
			if (!a_running) {
				std::string ini;
				const auto  read = ReadWhole(a_root / "Data/Shaders/Features/LightLimitFix.ini", ini);
				if (read == Read::kUnread) {
					a_unread = true;
					return std::nullopt;
				}
				if (read != Read::kWhole || !ShaderText::FeatureIniLoads(ini, demand ? kDemandMinimal : kCacheMinimal)) {
					return false;
				}
			}
			// the player's own value, which the settings file holds only where it differs from the layers under it; then those layers
			const auto folder = a_root / "Data/SKSE/Plugins/CommunityShaders";
			bool       userUnread = false;
			const auto saved = CsSettings(folder / "SettingsUser.json", &userUnread);
			const auto user = Part(saved, "Light Limit Fix");
			const auto packs = Part(Part(saved, "Presets"), "baselinePackIds");
			a_unread = a_unread || userUnread;
			if (userUnread) {
				return std::nullopt;  // the player's own value goes before every layer under it
			}
			const auto scheduled = [&](bool a_demand) -> std::optional<bool> {
				const auto says = [a_demand](const nlohmann::json& a_section) -> std::optional<bool> {
					const auto value = a_demand ? Part(Part(a_section, "ShadowSettings"), "Enabled") : Part(a_section, "EnableLocalShadows");
					return value.is_boolean() ? std::optional<bool>(value.get<bool>()) : std::nullopt;
				};
				if (!a_demand && packs.is_array()) {
					// the player's own value, else the packs', else off as Community Shaders comes; it reads no override any more
					if (const auto own = says(user)) {
						return own;
					}
					bool       packUnread = false;
					const auto said = PacksSay(folder, packs, says, packUnread);
					a_unread = a_unread || packUnread;
					return packUnread ? std::nullopt : std::optional<bool>(said.value_or(false));
				}
				if (const auto own = says(user)) {
					// a mod's override for the feature can be laid over the player's own value (Community Shaders in the session it first meets it,
					// Open Shaders too), and the player's values over such an override lie over both: one that switches it off counts
					return *own && !LayerSwitchesOff(folder, says, a_unread, true);
				}
				bool       layerUnread = false;
				const bool switchedOff = LayerSwitchesOff(folder, says, layerUnread);
				a_unread = a_unread || layerUnread;
				if (switchedOff) {
					return false;
				}
				bool       defaultUnread = false;
				const auto shipped = says(Part(CsSettings(folder / "SettingsDefault.json", &defaultUnread), "Light Limit Fix"));
				a_unread = a_unread || defaultUnread;
				// a layer that could not be read lies over the default and could say either
				return layerUnread || defaultUnread ? std::nullopt : shipped ? shipped :
				                                                               std::optional<bool>(a_demand);
			};
			if (!a_running && both && scheduled(true) == std::optional<bool>(false)) {
				return false;
			}
			return scheduled(demand);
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

	// when the shader mod's settings file was last written, as of the last look at it; nothing while there is none
	inline std::optional<std::filesystem::file_time_type> gSettingsWritten{};

	// the game's folder: where its exe lies, whatever folder it was started from. The off-game checks put a made-up one here
	inline std::filesystem::path gGameFolderForChecks;

	[[nodiscard]] inline std::filesystem::path GameFolder(std::error_code& a_ec)
	{
		if (!gGameFolderForChecks.empty()) {
			return gGameFolderForChecks;
		}
		std::wstring exe(MAX_PATH, L'\0');
		for (;;) {
			const auto size = ::GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
			if (size == 0) {
				return std::filesystem::current_path(a_ec);
			}
			if (size < exe.size()) {
				exe.resize(size);
				return std::filesystem::path(exe).parent_path();
			}
			exe.resize(exe.size() * 2);
		}
	}

	// when that file was last written; nothing when there is none or its time cannot be had
	[[nodiscard]] inline std::optional<std::filesystem::file_time_type> SettingsTime()
	{
		std::error_code ec;
		const auto      root = GameFolder(ec);
		const auto      now = ec ? std::filesystem::file_time_type{} : std::filesystem::last_write_time(root / "Data/SKSE/Plugins/CommunityShaders/SettingsUser.json", ec);
		return ec ? std::nullopt : std::optional(now);
	}

	// whether that file was written since it was last read whole (the player saved the shader mod's settings): one look at its time, so a
	// menu's close can ask. Read and ShadowSystemStill note the time they read it at; a read that failed notes none, so it is asked again
	[[nodiscard]] inline bool SettingsSaved()
	{
		const auto now = SettingsTime();
		return now && gSettingsWritten != now;
	}

	// once, at data load, on the main thread. a_csLog: Community Shaders' log of this session (CommunityShaders.log in the SKSE log
	// folder), its own word on whether it loaded the 1.4.6 inverse-square add-on; empty: the files alone judge it
	[[nodiscard]] inline Found Read(const std::filesystem::path& a_csLog)
	{
		const auto      written = SettingsTime();  // taken before the file is read: one saved meanwhile is asked again
		Found           out;
		std::error_code rootError;
		const auto      root = GameFolder(rootError);
		out.communityShaders = ::GetModuleHandleW(L"CommunityShaders.dll") != nullptr;
		bool shaderUnread = static_cast<bool>(rootError);
		bool enbUnread = shaderUnread;
		if (!rootError) {
			// with the other fork's shader left there too, the log of this game says whose DLL runs
			const bool openShaders = Detail::There(root / "Data/Shaders/LightLimitFix/ShadowDemandCS.hlsl", shaderUnread) &&
			                         (!Detail::There(root / "Data/Shaders/LightLimitFix/LocalShadowCopyCS.hlsl", shaderUnread) || Detail::OfThisGame(a_csLog.parent_path() / "OpenShaders.log"));
			const auto order = Detail::OrderOf(Detail::ModuleVersion(::GetModuleHandleW(L"CommunityShaders.dll")), openShaders);
			out.shadersOff = out.communityShaders && Detail::ShadersOff(root, order, shaderUnread);
			// a file that could not be read counts as not there (no inverse square from it) and is logged as unread
			// the add-on counts only when its contents can be read (a file the shader compiler cannot open draws nothing): a file
			// that is there and unreadable is logged as unread, never taken as inverse square
			// either way inverse square is drawn by Light Limit Fix: switched off at boot, its shader files draw nothing
			// ... and not loaded at all without its feature file, or with one that holds no version. Community Shaders' log, when it says that
			// Light Limit Fix was loaded, goes before its files; that the log does not say so proves nothing (each shader mod words it its way)
			bool        cut = false;
			const auto  head = Detail::OfThisGame(a_csLog) ? Detail::ReadHead(a_csLog, std::size_t{ 1 } << 20, cut) : std::nullopt;
			std::string llfIni;
			const auto  llfRead = Detail::ReadWhole(root / "Data/Shaders/Features/LightLimitFix.ini", llfIni);
			shaderUnread = shaderUnread || llfRead == Detail::Read::kUnread;
			// a feature file that cannot be read is not loaded by the shader mod either; one its log refuses (too old for it) is not loaded
			// from the version that reads the player's file alone on, a switch an older override file left behind says nothing
			const auto bootOrder = order >= Detail::Order::kPlayerAlone ? std::optional(order) : std::nullopt;
			const bool llfThere = llfRead == Detail::Read::kWhole && ShaderText::FeatureIniLoads(llfIni, { 0, 0, 0, 0 }) &&
			                      !(head && ShaderText::RefusedPerLog(*head, "LightLimitFix"));
			const bool llf = (head && ShaderText::AddOnLoadedPerLog(*head, cut, "LightLimitFix").value_or(false)) ||
			                 (llfThere && !Detail::DisabledAtBoot(root, "LightLimitFix", bootOrder, &shaderUnread));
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
				const bool code = read == Detail::Read::kWhole && ShaderText::HasCode(text);
				const auto perLog = head ? ShaderText::AddOnLoadedPerLog(*head, cut) : std::nullopt;
				bool       loaded = perLog.value_or(false);
				if (!perLog) {
					std::string ini;
					const auto  iniRead = Detail::ReadWhole(root / "Data/Shaders/Features/InverseSquareLighting.ini", ini);
					shaderUnread = shaderUnread || iniRead == Detail::Read::kUnread;
					loaded = iniRead == Detail::Read::kWhole && ShaderText::FeatureIniLoads(ini) &&
					         !Detail::DisabledAtBoot(root, "InverseSquareLighting", order, &shaderUnread);
				}
				out.shaderAddOnOff = code && !loaded;
				out.shaderAddOnAlone = code && loaded && !llf;
				out.shaderAddOn = code && loaded && llf;
				shaderUnread = shaderUnread || read == Detail::Read::kUnread;
			}
			const auto inLlf = Detail::FileNames(root / "Data/Shaders/LightLimitFix/Attenuation.hlsli", "InverseSquare");
			out.shaderInLightLimitFix = inLlf.value_or(false) && llf;
			shaderUnread = shaderUnread || !inLlf.has_value();
			// the scheduler is Light Limit Fix's own: none where that is not loaded. Intellightent beside Open Shaders: Open Shaders leaves the game's shadow lights to it and schedules none itself. A setting that
			// could not be read is no yes either: a light handed over as a shadow light nobody draws goes dark, a plain one only casts none
			bool       shadowUnread = false;
			const bool scheduled = out.communityShaders && !out.shadersOff && llf && !::GetModuleHandleW(L"intellightent-ng.dll") && Detail::ShadowSystem(root, shadowUnread).value_or(false);
			out.shadowSystem = scheduled && !shadowUnread;
			if (!shadowUnread) {
				gSettingsWritten = written;
			}
			shaderUnread = shaderUnread || shadowUnread;
			const bool series = Detail::There(root / "enbseries.ini", enbUnread);
			const bool local = Detail::There(root / "enblocal.ini", enbUnread);
			out.enbFilesLeft = series || local;
		}
		out.shadersRead = !shaderUnread;
		out.enbFilesChecked = !enbUnread;
		out.inverseSquare = out.communityShaders && !out.shadersOff && (out.shaderAddOn || out.shaderInLightLimitFix);
		const auto enb = Detail::EnbLoaded();
		out.modulesListed = enb.has_value();
		out.enb = enb.value_or(false);
		out.lighting = Decide(out.communityShaders && !out.shadersOff, out.enb);
		return out;
	}

	// whether the shader mod still casts local shadows itself, asked again after a loading screen (Detail::ShadowSystem off its saved
	// settings). Only a yes is ever asked again: its shadow hooks go in at the game's start, so one switched on since counts from the next.
	// A no is kept for the session, so a file that cannot be read this once (the shader mod saving it) is no answer: still on, and the
	// settings count as not read yet. A switch that was read as off is a no, whatever else could not be read
	[[nodiscard]] inline bool ShadowSystemStill()
	{
		const auto      written = SettingsTime();
		std::error_code ec;
		const auto      root = GameFolder(ec);
		if (ec) {
			return true;
		}
		bool       unread = false;
		const bool on = Detail::ShadowSystem(root, unread, true).value_or(true);
		if (!unread) {
			gSettingsWritten = written;
		}
		return on;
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
								  (a_found.shaderAddOnOff      ? "installed but not loaded by Community Shaders (its log, or its feature file and boot switch)" :
									  a_found.shaderAddOnAlone ? "installed, but Light Limit Fix, which draws with it, is not loaded" :
																 "not installed"),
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
		if (a_found.shadersOff) {
			out.warnings.emplace_back(
				"lighting: the shader mod is saved with its shaders switched off (Enable Shaders), so every light of ours is made for the game's own "
				"- switched on and saved, they count from the next start");
		}
		if (a_found.communityShaders && !a_found.shadersOff && !a_found.inverseSquare && a_found.shadersRead) {
			out.warnings.emplace_back("lighting: CommunityShaders.dll is loaded but no shader of it names inverse square - every light of ours is drawn plain (linear)");
		}
		return out;
	}
}
