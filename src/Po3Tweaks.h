// powerofthree's Tweaks, a requirement of our mods (master: Tools\Shared Plugin Code; shared code sync.py keeps the copies)
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see the LICENSE file and the notice at the top of main.cpp.
//
// powerofthree's Tweaks (powerof3, credited) keeps the editor IDs the game throws away: its SetFormEditorID hooks put each into the
// game's own editor-ID map and its cache, and it exports GetFormEditorID (read in its source, powerof3/po3-Tweaks: Cache.cpp,
// Fixes/CacheEditorIDs.cpp, Settings.h). Nothing of its code is copied: we call its export the way powerof3's own CLibUtil asks it.
// It is REQUIRED (rule file 2 rule 19c, requirements over rebuilds): no editor ID keeping of our own exists. Judged ONCE, after the
// data has loaded: the DLL is loaded, it has the export, its ini leaves Load EditorIDs on, and the export names a known form; when it
// does not, the log says so and names what to install. Native EditorID Fix (Kitsuune, credited) is the other source
// accepted: at its default it keeps every editor ID in its own table and the game's editor-ID map and gives them through its published
// API (NEIF_GetEditorIDLookupState, NEIF_GetEditorID taking the form ID and type by value - the API's facts, none of its code copied); in
// its native mode the game's own GetFormEditorID answers too. The game-free part, with the off-game tests, is Po3TweaksText.h.

#pragma once

#include "Po3TweaksText.h"

#include "RE/Skyrim.h"
#include "SKSE/SKSE.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <sstream>
#include <string>
#include <string_view>

namespace Po3Tweaks
{
	using EditorIDFn = const char* (*)(std::uint32_t);

	namespace Detail
	{
		[[nodiscard]] inline EditorIDFn Export()
		{
			static const EditorIDFn fn = [] {
				const auto dll = REX::W32::GetModuleHandleW(L"po3_Tweaks");
				return dll ? reinterpret_cast<EditorIDFn>(REX::W32::GetProcAddress(dll, "GetFormEditorID")) : nullptr;
			}();
			return fn;
		}

		// never throws: an ini that cannot be read counts as the key's own default, on, and the proof form then decides
		[[nodiscard]] inline bool IniOn() noexcept
		{
			try {
				const auto path = std::filesystem::current_path() / "Data" / "SKSE" / "Plugins" / "po3_Tweaks.ini";
				// its ini is a few KB: at most 1 MiB and one byte is read, and a file past 1 MiB counts as Tweaks' own default (Load
				// EditorIDs on), however it grew after any earlier look at its size
				constexpr std::size_t kMost = std::size_t{ 1 } << 20;
				// binary: the cap counts the file's bytes, never text whose line ends were folded
				std::ifstream in(path, std::ios::binary);
				std::string   text(kMost + 1, '\0');
				in.read(text.data(), static_cast<std::streamsize>(text.size()));
				// a read that broke off before the end is an unreadable ini: the key's own default, never a value read so far
				if (in.bad() || (in.fail() && !in.eof())) {
					return true;
				}
				const auto got = static_cast<std::size_t>(in.gcount());
				if (got > kMost) {
					return true;
				}
				text.resize(got);
				std::istringstream ini(text);
				return Po3TweaksText::LoadsEditorIDs(ini);
			} catch (...) {
				return true;
			}
		}

		// Native EditorID Fix's published API: a form named by its ID and type, the lookup's state (0 none, 1 its own table only, 2-3 native)
		struct NeifForm
		{
			std::uint32_t id{ 0 };
			std::uint8_t  type{ 0 };
		};
		using NeifEditorIDFn = const char* (*)(NeifForm);
		using NeifStateFn = std::uint32_t (*)();

		// its export while its lookup is on, else nullptr
		[[nodiscard]] inline NeifEditorIDFn NeifExport()
		{
			static const NeifEditorIDFn fn = []() -> NeifEditorIDFn {
				const auto dll = REX::W32::GetModuleHandleW(L"NativeEditorIDFix");
				if (!dll) {
					return nullptr;
				}
				const auto state = reinterpret_cast<NeifStateFn>(REX::W32::GetProcAddress(dll, "NEIF_GetEditorIDLookupState"));
				const auto get = reinterpret_cast<NeifEditorIDFn>(REX::W32::GetProcAddress(dll, "NEIF_GetEditorID"));
				return state && get && state() >= 1 ? get : nullptr;
			}();
			return fn;
		}

		[[nodiscard]] inline const char* NeifEditorID(const RE::TESForm* a_form)
		{
			const auto fn = NeifExport();
			return fn && a_form ? fn({ a_form->GetFormID(), static_cast<std::uint8_t>(a_form->GetFormType()) }) : nullptr;
		}
	}

	namespace Detail
	{
		// a_native: the game naming its own forms counts too
		[[nodiscard]] inline Po3TweaksText::State Look(bool a_native)
		{
			const bool  dll = REX::W32::GetModuleHandleW(L"po3_Tweaks") != nullptr;
			const auto  fn = dll ? Export() : nullptr;
			const bool  on = fn && IniOn();
			const auto* proof = a_native ? RE::TESForm::LookupByID(Po3TweaksText::kProofForm) : nullptr;
			const char* neif = NeifEditorID(proof);
			const char* native = neif && *neif ? neif : proof ? proof->GetFormEditorID() :
			                                                    nullptr;
			return Po3TweaksText::Judge(dll, fn != nullptr, on, on ? fn(Po3TweaksText::kProofForm) : nullptr, native);
		}
	}

	// judged the first time it is asked, which must be after the data has loaded (the proof form must be there): each plugin asks first
	// at its data-loaded message through Judge()
	[[nodiscard]] inline Po3TweaksText::State StateNow()
	{
		static const Po3TweaksText::State state = Detail::Look(true);
		return state;
	}

	// editor IDs are there: Tweaks keeps them, or the game names its own forms (Native EditorID Fix and the like)
	[[nodiscard]] inline bool KeepsEditorIDs() { return Po3TweaksText::NamesKept(StateNow()); }

	// at the data-loaded message, before anything reads a form by editor ID: judged once and logged; when Tweaks does not keep them,
	// an error line naming what to install - never a box in the player's game (the page and READ ME name the requirement).
	// a_byTweaksAlone: a mod this one lights through that reads names from Tweaks only, so names kept by another mod do not do for it
	inline void Judge(std::string_view a_mod, std::string_view a_byTweaksAlone = {}) noexcept
	{
		try {
			const auto state = StateNow();
			if (Po3TweaksText::NamesKept(state)) {
				SKSE::log::info("{}", Po3TweaksText::Describe(state));
				if (state == Po3TweaksText::State::kNativeNames && !a_byTweaksAlone.empty()) {
					SKSE::log::error("{}", Po3TweaksText::AloneText(a_mod, a_byTweaksAlone, Detail::Look(false)));
				}
				return;
			}
			SKSE::log::error("{} | {}", Po3TweaksText::Describe(state), Po3TweaksText::BoxText(a_mod, state));
		} catch (...) {
			// the check itself failed: the log still names what to look at, never a silent pass
			try {
				SKSE::log::error(
					"{}: whether editor IDs are kept could not be checked - check that powerofthree's Tweaks (po3_Tweaks.dll, Load EditorIDs "
					"on in po3_Tweaks.ini) or Native EditorID Fix is installed",
					a_mod);
			} catch (...) {
			}
		}
	}

	// a form's editor ID: Tweaks' whenever its export is there, else Native EditorID Fix's, else the form's own (the kinds the game keeps),
	// else ""
	[[nodiscard]] inline std::string EditorID(const RE::TESForm* a_form)
	{
		if (!a_form) {
			return {};
		}
		// asked whenever Tweaks has the export: a proof call that failed must not drop every name it keeps (the state is for the log)
		if (const auto fn = Detail::Export()) {
			if (const char* id = fn(a_form->GetFormID()); id && *id) {
				return id;
			}
		}
		if (const char* neif = Detail::NeifEditorID(a_form); neif && *neif) {
			return neif;
		}
		const char* own = a_form->GetFormEditorID();
		return own ? std::string(own) : std::string();
	}

	// the game loaded the file as a light plugin: its index says so, its flag alone does not (VR without ESL support loads a flagged file as a
	// full one, and gives index 0xFE to a full one too)
	[[nodiscard]] inline bool LoadedLight(const RE::TESFile* a_file)
	{
		return a_file->compileIndex == 0xFE && (!REL::Module::IsVR() || RE::TESDataHandler::GetVRCompiledFileCollection(false) != nullptr);
	}

	namespace Detail
	{
		// a text in a code page as Windows' own letters; empty when it cannot be turned
		[[nodiscard]] inline std::wstring Wide(std::string_view a_text, std::uint32_t a_codePage)
		{
			const auto   size = static_cast<std::int32_t>(a_text.size());
			std::wstring out(a_text.size(), L'\0');  // never more units than bytes
			const auto   units = REX::W32::MultiByteToWideChar(a_codePage, 0, a_text.data(), size, out.data(), size);
			out.resize(static_cast<std::size_t>((std::max)(units, 0)));
			return out;
		}

		// the same in small letters, accented ones too, to compare two names
		[[nodiscard]] inline std::wstring Small(std::string_view a_text, std::uint32_t a_codePage)
		{
			constexpr std::uint32_t kLowercase = 0x100;  // LCMAP_LOWERCASE: a letter for a letter
			auto                    wide = Wide(a_text, a_codePage);
			auto                    out = wide;
			const auto              size = static_cast<std::int32_t>(wide.size());
			return size > 0 && REX::W32::LCMapStringEx(L"", kLowercase, wide.data(), size, out.data(), size, nullptr, nullptr, 0) == size ? out : wide;
		}
	}

	// a plugin's file name as our own files hold it, in UTF-8: the game keeps it in Windows' own code page (a_codePage 0), and a
	// settings file with such a byte in it is read back as other letters. The name as it is when Windows cannot turn it
	[[nodiscard]] inline std::string FileText(std::string_view a_name, std::uint32_t a_codePage = 0)
	{
		if (std::ranges::all_of(a_name, [](char a_c) { return static_cast<unsigned char>(a_c) < 0x80; })) {
			return std::string(a_name);
		}
		const auto  wide = Detail::Wide(a_name, a_codePage);
		std::string out(wide.size() * 3, '\0');  // never more than 3 bytes a unit
		const auto  bytes = wide.empty() ? 0 : REX::W32::WideCharToMultiByte(65001, 0, wide.data(), static_cast<std::int32_t>(wide.size()), out.data(), static_cast<std::int32_t>(out.size()), nullptr, nullptr);
		if (bytes <= 0) {
			return std::string(a_name);
		}
		out.resize(static_cast<std::size_t>(bytes));
		return out;
	}

	// the form a text names by its plugin and its number in it, 0 when there is none. The plugin's name as FileText gives it first, then as
	// the game holds it (a file written before FileText did): the bytes of one plugin's name can be another's in the other reading, so a
	// reading whose plugin has no such form gives way to the other. a_asHeld: the game's reading goes first, for a file FileText never wrote
	[[nodiscard]] inline RE::FormID FormIn(std::string_view a_plugin, std::uint32_t a_id, bool a_asHeld = false)
	{
		auto* const data = RE::TESDataHandler::GetSingleton();
		if (!data) {
			return 0;
		}
		// LookupForm adds the number to the file's index unmasked: only the plugin's own part of it, or a load-order prefix copied from a
		// record editor names another form
		const auto in = [&](const RE::TESFile* a_file) -> RE::FormID {
			const auto* form = a_file ? data->LookupForm(Po3TweaksText::LocalID(a_id, LoadedLight(a_file)), a_file->GetFilename()) : nullptr;
			return form ? form->GetFormID() : 0;
		};
		if (const auto id = a_asHeld ? in(data->LookupModByName(a_plugin)) : 0) {
			return id;
		}
		if (std::ranges::any_of(a_plugin, [](char a_c) { return static_cast<unsigned char>(a_c) >= 0x80; })) {
			const auto name = Detail::Small(a_plugin, 65001);
			for (const auto* one : data->files) {
				if (one && !name.empty() && Detail::Small(one->GetFilename(), 0) == name) {
					if (const auto id = in(one)) {
						return id;
					}
				}
			}
		}
		return in(data->LookupModByName(a_plugin));
	}

	// a form our files name, by either spelling (Po3TweaksText::ParseKey); an editor ID through the game's own map, which Tweaks fills for
	// the kinds it keeps (the game itself keeps races, keywords, globals and a few more)
	[[nodiscard]] inline RE::TESForm* FormOf(const Po3TweaksText::FormKey& a_key)
	{
		switch (a_key.kind) {
		case Po3TweaksText::Key::kFormID:
			return RE::TESForm::LookupByID(FormIn(a_key.plugin, a_key.local));
		case Po3TweaksText::Key::kEditorID:
			// its own copy: a trimmed key is a view into a longer line, and the lookup reads to a NUL
			return RE::TESForm::LookupByEditorID(std::string(a_key.editorID));
		case Po3TweaksText::Key::kBad:
		default:
			return nullptr;
		}
	}

	[[nodiscard]] inline RE::TESForm* FormOf(std::string_view a_text) { return FormOf(Po3TweaksText::ParseKey(a_text)); }

	// what a log line adds when a form named by editor ID was not found
	[[nodiscard]] inline std::string_view MissingHint(std::string_view a_text) { return Po3TweaksText::MissingHint(Po3TweaksText::ParseKey(a_text), KeepsEditorIDs()); }
}
