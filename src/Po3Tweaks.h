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

	// judged the first time it is asked, which must be after the data has loaded (the proof form must be there): each plugin asks first
	// at its data-loaded message through Judge()
	[[nodiscard]] inline Po3TweaksText::State StateNow()
	{
		static const Po3TweaksText::State state = [] {
			const bool  dll = REX::W32::GetModuleHandleW(L"po3_Tweaks") != nullptr;
			const auto  fn = dll ? Detail::Export() : nullptr;
			const bool  on = fn && Detail::IniOn();
			const auto* proof = RE::TESForm::LookupByID(Po3TweaksText::kProofForm);
			const char* neif = Detail::NeifEditorID(proof);
			const char* native = neif && *neif ? neif : proof ? proof->GetFormEditorID() :
			                                                    nullptr;
			return Po3TweaksText::Judge(dll, fn != nullptr, on, on ? fn(Po3TweaksText::kProofForm) : nullptr, native);
		}();
		return state;
	}

	// editor IDs are there: Tweaks keeps them, or the game names its own forms (Native EditorID Fix and the like)
	[[nodiscard]] inline bool KeepsEditorIDs() { return Po3TweaksText::NamesKept(StateNow()); }

	// at the data-loaded message, before anything reads a form by editor ID: judged once and logged; when Tweaks does not keep them,
	// an error line naming what to install - never a box in the player's game (the page and READ ME name the requirement)
	inline void Judge(std::string_view a_mod) noexcept
	{
		try {
			const auto state = StateNow();
			if (Po3TweaksText::NamesKept(state)) {
				SKSE::log::info("{}", Po3TweaksText::Describe(state));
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

	// a form our files name, by either spelling (Po3TweaksText::ParseKey); an editor ID through the game's own map, which Tweaks fills for
	// the kinds it keeps (the game itself keeps races, keywords, globals and a few more)
	[[nodiscard]] inline RE::TESForm* FormOf(const Po3TweaksText::FormKey& a_key)
	{
		switch (a_key.kind) {
		case Po3TweaksText::Key::kFormID:
			{
				// LookupForm adds the number to the file's index, so it must be the plugin's own part only
				auto*       dh = RE::TESDataHandler::GetSingleton();
				const auto* file = dh ? dh->LookupModByName(a_key.plugin) : nullptr;
				return file ? dh->LookupForm(Po3TweaksText::LocalID(a_key.local, LoadedLight(file)), a_key.plugin) : nullptr;
			}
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
