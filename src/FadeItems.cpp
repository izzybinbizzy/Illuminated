// The fading module (Illuminated and RELight - Spell Lighting NG carry identical copies; FadeConfig.h and FadeDevBench.cpp are each mod's own)
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see the LICENSE file and the notice at the top of main.cpp.
//
// LIGHTS BY ITEM: a page of its own, as Dynamic Wards' each-ward list is: a search over every spell, staff and weapon, an on /
// off switch per item, a color per item (Auto = the light's own, or one the player picks), "in hand now", reset one / reset
// all - and no slider per item: every item answers to the main sliders. A row per weapon enchantment too (Fire Damage, Absorb Health
// ...): its choice reaches every weapon that carries it, one a player enchanted included, unless that weapon has a choice of its own.
//
// An item's choice is applied where its light is: once a frame on the main thread, at the end of the fading module's pass (so
// after the sliders and the fading, before a ground twin copies the hand light), on every light at the hand that holds it -
// a spell's: under the hand's magic nodes and the game's casting light; a weapon's (staves and bound weapons too): under its
// 3D in the hand, and for a staff also its hand's magic nodes and casting light, and for an enchanted weapon the roots its
// enchantment effects hang lights on (Fading on or off). And again right after Light Placer animates those lights - an
// effect's, a caster's, a cell's (Dynamic Lighting's color and fade keys rewrite them every update, so a choice written once
// a frame lost to them). Off puts the light out (fade 0), a color
// recolors it; the fade and color it had are kept, and given back the moment the item is set to Auto again (unless something
// else wrote the light since). Every lighting mod's light at that hand is reached - Light Placer's, RE::Light's, the game's
// own, ours - since the choice is about the item, not the light's maker.
// The choices live in Mod::kItemsPath, one line per item that is not Auto, keyed "Plugin.esp|0x00ABCD" (the item's own file
// and local id, so they survive a load order change); only an item of the list (the catalog) can be given a choice.

#include "Fade.h"
#include "FadeFormText.h"
#include "FadePickerAPI.h"
#include "HandMerge.h"
#include "LightKit.h"
#include "Po3Tweaks.h"
#include "SettingsFile.h"
#include "StrangeRunes.h"

#ifndef WIN32_LEAN_AND_MEAN
#	define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#	define NOMINMAX
#endif
// SKSE Menu Framework's own header (theirs, MIT): its warnings are not ours, and ours are errors (xmake.lua) - under
// MSVC and under clang-cl, which checks every file too
#pragma warning(push, 0)
#if defined(__clang__)
#	pragma clang diagnostic push
#	pragma clang diagnostic ignored "-Weverything"
#endif
#include "SKSEMenuFramework.h"
#if defined(__clang__)
#	pragma clang diagnostic pop
#endif
#pragma warning(pop)
#include "Translation.h"
#include "MenuStyle.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <sstream>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace Fade::Items
{
	namespace
	{
		using Translation::T;

		struct Choice
		{
			bool        off{ false };
			bool        colored{ false };
			RE::NiColor color{ 1.0f, 1.0f, 1.0f };

			[[nodiscard]] bool Auto() const noexcept { return !off && !colored; }

			[[nodiscard]] bool operator==(const Choice& a_other) const noexcept
			{
				return off == a_other.off && colored == a_other.colored && color.red == a_other.color.red && color.green == a_other.color.green && color.blue == a_other.color.blue;
			}
		};

		// one item in the menu's list
		struct Item
		{
			RE::FormID  id{ 0 };
			std::string key;    // "Plugin.esp|0x00ABCD"
			std::string name;   // as the game shows it
			std::string lower;  // for the search
			std::string group;  // the school, or the weapon's kind
			bool        spell{ false };
			bool        external{ false };  // another DLL's (FadePickerAPI.h)
			bool        enchant{ false };   // a weapon enchantment: every weapon that carries it
		};

		// the list the page shows, published whole and never changed after: a change (the data load's list, another mod's items at any
		// time) makes a new one and swaps it in, so the page, a save and another mod's call each read one list that stays as it was for
		// as long as they hold it (the audit's S26 / S6: the list was changed in place under the page)
		struct Catalog
		{
			std::vector<Item>                           items;
			std::unordered_set<RE::FormID>              ids;             // the same items, to refuse a choice for anything else
			std::vector<Item>                           external;        // another DLL's items, in the order they came
			std::unordered_map<std::string, RE::FormID> externalIds;     // by key
			bool                                        built{ false };  // the data load's list is in
		};
		std::atomic<std::shared_ptr<const Catalog>>  gCatalog{ std::make_shared<const Catalog>() };
		std::mutex                                   gCatalogWrite;  // one change at a time; readers never wait on it
		[[nodiscard]] std::shared_ptr<const Catalog> CatalogNow() { return gCatalog.load(std::memory_order_acquire); }
		// a shield of light a spell wears (the Sunlight Targe): shield ARMO -> the spell of the same name, made with the catalog
		std::unordered_map<RE::FormID, RE::FormID> gShieldSpell;
		// each effect a weapon enchantment carries -> the effect whose row stands for every one of its name (itself for that one), made with the
		// catalog; a row is saved under that effect's own key, as an item under its form's
		std::unordered_map<RE::FormID, RE::FormID> gEnchantRow;
		// another DLL's items: ids of their own, far above any form the catalog holds, so a lookup needs no table
		constexpr RE::FormID    kExternalFirst = 0xFFFE0000;
		std::atomic<void (*)()> gExternalListener{ nullptr };  // set from any thread, called on the main thread
		// the host's note that the choices moved, for the lights a choice reaches away from the hand (a spray's own light record):
		// called inside the fading pass's lock, so it only notes and the host acts after the pass
		void (*gChoiceListener)(){ nullptr };

		[[nodiscard]] constexpr bool           IsExternal(RE::FormID a_id) noexcept { return a_id >= kExternalFirst; }
		std::mutex                             gLock;  // the choices: the menu (render thread) changes them, the main thread applies
		std::unordered_map<RE::FormID, Choice> gChoices;
		// added items whose saved lines are not read yet (their task is queued), and those of them the player changed or reset since
		// they showed: the player's choice wins over the file's for those
		std::vector<std::pair<RE::FormID, RE::FormID>> gPendingRead;
		std::unordered_set<RE::FormID>                 gTouchedPending;
		std::atomic<bool>                              gAnyChoice{ false };
		std::atomic<std::uint32_t>                     gGeneration{ 0 };  // bumped on every change; the main thread copies on a change
		// the player's choices alone (an edit or a read of the file): a save's retry is let go only when these moved on
		std::atomic<std::uint32_t>                            gChoiceGeneration{ 0 };
		std::array<std::atomic<RE::FormID>, 2>                gInHands{};  // the player's left / right item now, for "in hand now"
		constexpr std::size_t                                 kRowsPerHand = 4;
		std::array<std::atomic<RE::FormID>, 2 * kRowsPerHand> gEnchantsInHands{};  // ... and the rows its enchantment's effects answer to, costliest first
		// lines naming an item not in this load order, kept as written so a mod switched off for a session loses no choice, and lines
		// that could not be read; set when the file is read
		std::vector<std::string> gKeptLines;
		// weapon enchantments' rows set back to Auto while lines are kept (gLock): a kept line may name the same row once its mod is back, so the
		// reset is written down too, after it
		std::unordered_set<RE::FormID> gResets;
		std::atomic<bool>              gItemsAbsent{ false };   // this session's read found no file of the new name (a first start, or only the old name's)
		bool                           gItemsLooked{ false };   // the session's first read was made: only that one says whether a file was there (gLock)
		std::atomic<bool>              gItemsUnread{ false };   // the file is there and was not read whole: never written over this session
		std::atomic<bool>              gItemsDamaged{ false };  // every such read held only a few letters that are not UTF-8: its choices are used
		// the file is written by the main thread once the changes settle, never by the menu while it holds gLock (CodeRabbit,
		// Illuminated #6 / RELight #8: a color drag changes the choice every frame)
		std::atomic<bool>         gDirty{ false };
		std::atomic<std::int64_t> gChangedAt{ 0 };  // steady clock, milliseconds
		constexpr std::int64_t    kSaveQuietMs = 500;
		std::atomic<int>          gSaveFailures{ 0 };  // failed writes since the last change or the last good one
		constexpr int             kSaveRetries = 3;    // then the file waits for the next change: a folder that refuses writes is not hammered

		[[nodiscard]] std::int64_t NowMs() noexcept
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		// under gLock: a choice the player changed for an added item whose saved line is not read yet (a_id 0: every such item)
		void TouchPending(RE::FormID a_id)
		{
			for (const auto& [first, end] : gPendingRead) {
				for (auto id = first; id < end; ++id) {
					if (a_id == 0 || a_id == id) {
						gTouchedPending.insert(id);
					}
				}
			}
		}

		// an added item's choice is read by the DLL that added it and never reaches the actors' per-frame visit
		[[nodiscard]] bool AnyOwnChoice()
		{
			return std::ranges::any_of(gChoices, [](const auto& a_entry) { return !IsExternal(a_entry.first); });
		}

		// another mod's own color pick for its item (Radiant Bow's), under gLock: worn while the player's choice is Auto, never saved
		std::unordered_map<RE::FormID, RE::NiColor> gAutoColors;

		// main thread only: this frame's copy of the choices, and every light a choice is on now
		std::unordered_map<RE::FormID, Choice> gApplied;
		std::unordered_map<RE::FormID, Choice> gExternalApplied;
		std::uint32_t                          gAppliedGen = static_cast<std::uint32_t>(-1);
		bool                                   gEnchantChosen = false;  // gApplied holds a choice for an enchantment's row
		struct Held
		{
			RE::NiPointer<RE::NiPointLight> light;
			float                           ownFade{ 0.0f }, wroteFade{ -1.0f };
			RE::NiColor                     ownColor{}, wroteColor{ -1.0f, -1.0f, -1.0f };
			bool                            faded{ false }, colored{ false };
			std::uint32_t                   frame{ 0 };
			Choice                          choice{};  // what this frame put on it, for Reapply
		};
		std::unordered_map<RE::NiPointLight*, Held> gHeld;
		std::uint32_t                               gFrame = 0;
		std::atomic<bool>                           gHolding{ false };  // gHeld is not empty: the hooks' cheap test

		[[nodiscard]] std::string KeyOf(const RE::TESForm* a_form)
		{
			const auto* file = a_form ? a_form->GetFile(0) : nullptr;
			if (!file) {
				return {};
			}
			const auto local = a_form->GetLocalFormID();
			return std::format("{}|0x{:06X}", file->GetFilename(), local);
		}

		// FormText::Parse: the plugin and the id both trimmed, an empty plugin refused, the whole id text the number
		// ("0x12junk" names nothing) - the rule files' own reader. A key of this shape names a form of the game
		[[nodiscard]] bool FormShaped(std::string_view a_key)
		{
			return a_key.find('|') != std::string_view::npos && FormText::Parse(a_key).kind == FormText::Spec::Kind::kPluginAndID;
		}

		[[nodiscard]] RE::FormID FormOfKey(std::string_view a_key)
		{
			const auto catalog = CatalogNow();
			if (const auto it = catalog->externalIds.find(std::string(a_key)); it != catalog->externalIds.end()) {
				return it->second;
			}
			if (!FormShaped(a_key)) {
				return 0;
			}
			const auto  spec = FormText::Parse(a_key);
			auto*       dh = RE::TESDataHandler::GetSingleton();
			const auto* file = dh ? dh->LookupModByName(spec.plugin) : nullptr;
			// the plugin's own part of the id: a load-order prefix copied from a record editor named another form (L11)
			const auto* form = file ? dh->LookupForm(FormText::LocalID(spec.id, Po3Tweaks::LoadedLight(file)), spec.plugin) : nullptr;
			return form ? form->GetFormID() : 0;
		}

		// one choice as the file and DevBench write it: "auto", "off", "r,g,b" or "off,r,g,b" (off, keeping the color picked
		// for when it is switched back on). nullopt: not a choice
		[[nodiscard]] std::optional<Choice> ParseChoice(std::string_view a_text)
		{
			const auto read = SettingsText::ReadChoice(a_text);
			if (!read) {
				return std::nullopt;
			}
			Choice c;
			c.off = read->off;
			c.colored = read->colored;
			if (c.colored) {
				c.color = { read->rgb[0] / 255.0f, read->rgb[1] / 255.0f, read->rgb[2] / 255.0f };
			}
			return c;
		}

		// a copy of the choices and the kept lines, written outside every lock (main thread, an SKSE task); false when the file was not written
		[[nodiscard]] bool Save(const std::unordered_map<RE::FormID, Choice>& a_choices, const std::vector<std::string>& a_kept, const std::unordered_set<RE::FormID>& a_resets)
		{
			// a file that was not read whole is left as it is this session: nothing to try again
			if (gItemsUnread.load(std::memory_order_relaxed)) {
				static std::atomic<bool> told{ false };
				if (!told.exchange(true)) {
					SKSE::log::warn("lights by item: not saved this session - {} was not read whole", Mod::kItemsPath);
				}
				return true;
			}
			std::ostringstream text;
			text << "; " << Mod::kName << " - Lights by Item, written by its menu. One line per item that is not Auto:\n"
				 << ";   Plugin.esp|0x00ABCD=off           its light is off\n"
				 << ";   Plugin.esp|0x00ABCD=255,128,0     its light in this color\n"
				 << ";   Plugin.esp|0x00ABCD=off,255,128,0 off, and in this color when it is switched on again\n[Items]\n";
			// held by name: a temporary owner would be gone before the loop starts, and a new catalog could free this one under it
			const auto                    catalog = CatalogNow();
			std::vector<std::string_view> written;
			std::ostringstream            chosen;  // written after the kept lines: of two lines that come to name one row, the last is read
			for (const auto& item : catalog->items) {
				const auto it = a_choices.find(item.id);
				if (it == a_choices.end() || it->second.Auto()) {
					if (!a_kept.empty() && a_resets.contains(item.id)) {
						written.push_back(item.key);
						chosen << item.key << "=auto\n";
					}
					continue;
				}
				written.push_back(item.key);
				const auto& c = it->second;
				const auto  rgb = std::format("{},{},{}", std::lround(c.color.red * 255.0f), std::lround(c.color.green * 255.0f), std::lround(c.color.blue * 255.0f));
				std::string value = rgb;
				if (c.off) {
					value = c.colored ? "off," + rgb : std::string("off");  // off, and the color it takes when switched on again
				}
				chosen << item.key << "=" << value << "\n";
			}
			// a choice for an item not in this load order (its mod off for a session) is kept word for word, and so is a line that could not
			// be read until its item has a choice again
			for (const auto& line : a_kept) {
				const auto key = SettingsText::Trim(std::string_view(line).substr(0, line.find('=')));
				// a key another mod gave is its own in every letter; a game form's is one in any case
				const bool form = FormShaped(key);
				if (std::ranges::none_of(written, [key, form](std::string_view a_key) { return form ? SettingsText::SameText(a_key, key) : a_key == key; })) {
					text << line << "\n";
				}
			}
			if (!chosen) {
				return false;  // it ran out of memory part way: a part is never saved as the whole, the write is tried again
			}
			text << chosen.str();
			std::error_code ec;
			std::filesystem::create_directories(std::filesystem::path(Mod::kItemsPath).parent_path(), ec);
			const int cause = SettingsFile::Save(Mod::kItemsPath, text, gItemsAbsent);
			if (cause == EEXIST) {
				// another hand's file, held for the session: nothing to try again
				gItemsUnread.store(true, std::memory_order_relaxed);
				SKSE::log::warn("lights by item: {} was made after the game started and was never read - it is left as it is, nothing is saved this session", Mod::kItemsPath);
				return true;
			}
			if (cause != 0) {
				SKSE::log::warn("lights by item: {} could not be written ({})", Mod::kItemsPath, SettingsFile::Cause(cause));
				return false;
			}
			return true;
		}

		void MarkChanged()
		{
			gGeneration.fetch_add(1, std::memory_order_relaxed);
			gChoiceGeneration.fetch_add(1, std::memory_order_relaxed);
			gSaveFailures.store(0, std::memory_order_relaxed);
			gChangedAt.store(NowMs(), std::memory_order_relaxed);
			gDirty.store(true, std::memory_order_release);
			// only the hands' pass applies a choice (Apply), and it may rest with nothing in hand: a spray's own light waits on it too
			WakeHands();
		}

		// under gLock: a row set back to Auto, where a kept line may name it again
		void NoteReset(RE::FormID a_id)
		{
			if (!gKeptLines.empty() && gEnchantRow.contains(a_id)) {
				gResets.insert(a_id);
			}
		}

		void Set(RE::FormID a_id, const Choice& a_choice)
		{
			{
				std::lock_guard lock(gLock);
				if (a_choice.Auto()) {
					gChoices.erase(a_id);
					NoteReset(a_id);
				} else {
					gChoices[a_id] = a_choice;
					gResets.erase(a_id);
				}
				TouchPending(a_id);
				gAnyChoice.store(AnyOwnChoice(), std::memory_order_relaxed);
			}
			MarkChanged();
		}

		// the file's write asked for, from a copy of the choices as they are now
		void QueueSave(const SKSE::TaskInterface& a_tasks);

		// main thread: the file, once the choices have not moved for kSaveQuietMs (or at once, a_now) - written by an SKSE task
		// from a copy, never under the fading pass's per-frame lock (this is called from inside it, UpdateHands)
		void SaveIfSettled(bool a_now)
		{
			if (!gDirty.load(std::memory_order_acquire) || (!a_now && NowMs() - gChangedAt.load(std::memory_order_relaxed) < kSaveQuietMs)) {
				return;
			}
			auto* tasks = SKSE::GetTaskInterface();
			if (!tasks) {
				return;  // no task to write it with: kept dirty for the next try, never written under the lock
			}
			gDirty.store(false, std::memory_order_relaxed);
			// a copy or a task that could not be made (memory): marked again, and tried once the quiet time has passed
			bool queued = false;
			LightKit::Guarded("lights by item save asked for", [&]() {
				QueueSave(*tasks);
				queued = true;
			});
			if (!queued) {
				gChangedAt.store(NowMs(), std::memory_order_relaxed);
				gDirty.store(true, std::memory_order_release);
			}
		}

		void QueueSave(const SKSE::TaskInterface& a_tasks)
		{
			const auto                             generation = gChoiceGeneration.load(std::memory_order_relaxed);
			std::unordered_map<RE::FormID, Choice> copy;
			std::vector<std::string>               kept;
			std::unordered_set<RE::FormID>         resets;
			{
				// the kept lines are rebuilt by Load under this lock (another mod's late items read the file again): copied with the choices
				std::lock_guard lock(gLock);
				copy = gChoices;
				kept = gKeptLines;
				resets = gResets;
			}
			// a failed write is tried again after kSaveQuietMs, up to kSaveRetries times, then at the next change. A copy that a
			// newer choice or a read of the file has passed is not tried again: the newer choices are saved with their own tries.
			// Another mod's auto color is never saved, so it does not count here.
			a_tasks.AddTask([c = std::move(copy), k = std::move(kept), r = std::move(resets), generation]() {
				bool saved = false;
				LightKit::Guarded("lights by item save", [&c, &k, &r, &saved]() { saved = Save(c, k, r); });  // a throw is a failed write, tried again below
				LightKit::Guarded("lights by item save retry", [saved, generation]() {
					if (saved) {
						gSaveFailures.store(0, std::memory_order_relaxed);
						return;
					}
					if (generation != gChoiceGeneration.load(std::memory_order_relaxed)) {
						return;
					}
					if (gSaveFailures.fetch_add(1, std::memory_order_relaxed) < kSaveRetries) {
						gChangedAt.store(NowMs(), std::memory_order_relaxed);
						gDirty.store(true, std::memory_order_release);
					} else {
						SKSE::log::warn("lights by item: {} still not written - the next change tries again", Mod::kItemsPath);
					}
				});
			});
		}

		// ------------------------------------------------------------------ applying, main thread
		void Touch(RE::NiPointLight* a_light, const Choice& a_choice)
		{
			if (!a_light) {
				return;
			}
			const auto turn = LightKit::Turn();  // the choice and its handshake in one turn (LightKit.h)
			auto [it, added] = gHeld.try_emplace(a_light);
			auto& h = it->second;
			if (added) {
				h.light.reset(a_light);
			}
			h.frame = gFrame;
			h.choice = a_choice;
			auto&             d = a_light->GetLightRuntimeData();
			const float       fadeBefore = d.fade;
			const RE::NiColor colorBefore = d.diffuse;
			if (a_choice.off) {
				if (!h.faded || d.fade != h.wroteFade) {
					h.ownFade = d.fade;  // what its owner gave it: given back when the item is Auto again
				}
				d.fade = 0.0f;
				h.wroteFade = 0.0f;
				h.faded = true;
			} else if (h.faded) {
				if (d.fade == h.wroteFade) {
					d.fade = h.ownFade;
				}
				h.faded = false;
			}
			if (a_choice.colored) {
				const bool same = d.diffuse.red == h.wroteColor.red && d.diffuse.green == h.wroteColor.green && d.diffuse.blue == h.wroteColor.blue;
				if (!h.colored || !same) {
					h.ownColor = d.diffuse;
				}
				d.diffuse = a_choice.color;
				h.wroteColor = a_choice.color;
				h.colored = true;
			} else if (h.colored) {
				const bool same = d.diffuse.red == h.wroteColor.red && d.diffuse.green == h.wroteColor.green && d.diffuse.blue == h.wroteColor.blue;
				if (same) {
					d.diffuse = h.ownColor;
				}
				h.colored = false;
			}
			// what was written here is reported to the fading pass and to Brightness, so neither takes an item's 0 or its color
			// for the light's own next frame (CodeRabbit, RELight #8: an item off, then back to Auto, compounded the fade)
			NoteItemWrite(a_light, fadeBefore, d.fade, colorBefore, d.diffuse);
		}

		// Strange Runes' runes on the player, read once a frame with its switch on: a hand with a rune is the rune's to light
		StrangeRunes::OnPlayer gRunes;
		constexpr int          kRuneLooks = 120;  // the frames a rune's light gets to come before the pass may rest without it
		int                    gRuneLooks{ 0 };
		std::atomic<bool>      gRuneWait{ false };

		void TouchUnder(RE::NiAVObject* a_root, const Choice& a_choice)
		{
			if (!a_root) {
				return;
			}
			RE::BSVisit::TraverseScenegraphLights(a_root, [&](RE::NiPointLight* a_light) {
				if (gRunes.count == 0 || !gRunes.Made(a_light)) {
					Touch(a_light, a_choice);
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
		}

		// the game's own files and the Creation Club's: every mod masters them, so a master link through one says nothing
		[[nodiscard]] bool GameFile(const RE::TESFile* a_file)
		{
			constexpr std::array<std::string_view, 5> kGame{ "Skyrim.esm", "Update.esm", "Dawnguard.esm", "HearthFires.esm", "Dragonborn.esm" };
			const std::string_view                    name = a_file->GetFilename();
			const auto                                same = [name](std::string_view a_name) { return a_name.size() == name.size() && _strnicmp(a_name.data(), name.data(), a_name.size()) == 0; };
			return std::ranges::any_of(kGame, same) || (name.size() > 2 && _strnicmp(name.data(), "cc", 2) == 0);
		}

		[[nodiscard]] bool Masters(const RE::TESFile* a_file, const RE::TESFile* a_master)
		{
			for (std::uint32_t i = 0; a_file->masterPtrs && i < a_file->masterCount; ++i) {
				if (a_file->masterPtrs[i] == a_master) {
					return true;
				}
			}
			return false;
		}

		// the spell and the shield come from one mod: one file, or two files of it where one masters the other (neither the game's own)
		[[nodiscard]] bool SameMod(const RE::TESFile* a_spell, const RE::TESFile* a_shield)
		{
			if (!a_spell || !a_shield) {
				return false;
			}
			if (a_spell == a_shield) {
				return true;
			}
			return !GameFile(a_spell) && !GameFile(a_shield) && (Masters(a_spell, a_shield) || Masters(a_shield, a_spell));
		}

		// the row an effect of a weapon's enchantment answers to, 0 for none
		[[nodiscard]] RE::FormID EnchantRowOf(const RE::Effect* a_effect)
		{
			const auto it = a_effect && a_effect->baseEffect ? gEnchantRow.find(a_effect->baseEffect->GetFormID()) : gEnchantRow.end();
			return it != gEnchantRow.end() ? it->second : 0;
		}

		// the choice a weapon's enchantment has: its costliest effect's, else the first of its effects with one; null for none
		[[nodiscard]] const Choice* EnchantChoice(const RE::EnchantmentItem* a_ench)
		{
			if (!a_ench) {
				return nullptr;
			}
			const auto of = [](const RE::Effect* a_effect) -> const Choice* {
				const auto it = gApplied.find(EnchantRowOf(a_effect));
				return it != gApplied.end() ? &it->second : nullptr;
			};
			if (const auto* choice = of(a_ench->GetCostliestEffectItem())) {
				return choice;
			}
			for (const auto* effect : a_ench->effects) {
				if (const auto* choice = of(effect)) {
					return choice;
				}
			}
			return nullptr;
		}

		// what she holds now, for "in hand now"
		void NoteInHand(RE::Actor* a_player, bool a_left, const RE::TESForm* a_form)
		{
			const auto* ench = a_form ? HeldEnchantment(a_player, a_left) : nullptr;
			gInHands[a_left ? 0 : 1].store(a_form ? a_form->GetFormID() : 0, std::memory_order_relaxed);
			std::array<RE::FormID, kRowsPerHand> rows{};
			if (ench) {
				std::size_t count = 0;
				const auto  add = [&](const RE::Effect* a_effect) {
					if (const auto row = EnchantRowOf(a_effect); row && count < rows.size() && std::ranges::find(rows, row) == rows.end()) {
						rows[count++] = row;
					}
				};
				add(ench->GetCostliestEffectItem());
				for (const auto* effect : ench->effects) {
					add(effect);
				}
			}
			for (std::size_t i = 0; i < rows.size(); ++i) {
				gEnchantsInHands[(a_left ? 0 : kRowsPerHand) + i].store(rows[i], std::memory_order_relaxed);
			}
		}

		void VisitActor(RE::Actor* a_actor)
		{
			if (!a_actor || !a_actor->Is3DLoaded()) {
				return;
			}
			const bool player = a_actor->IsPlayerRef();
			// a shield of light a spell wears takes that spell's choice on the lights hung on it (the shield is the left hand's ARMO,
			// which the hand loop below does not read)
			if (!gShieldSpell.empty()) {
				const auto* shield = a_actor->GetWornArmor(RE::BGSBipedObjectForm::BipedObjectSlot::kShield);
				const auto  pair = shield ? gShieldSpell.find(shield->GetFormID()) : gShieldSpell.end();
				if (const auto it = pair != gShieldSpell.end() ? gApplied.find(pair->second) : gApplied.end(); it != gApplied.end()) {
					for (const bool first : { false, true }) {
						auto* root = (!first || player) ? a_actor->Get3D(first) : nullptr;
						TouchUnder(root ? root->GetObjectByName("SHIELD") : nullptr, it->second);
					}
				}
			}
			for (const bool left : { false, true }) {
				auto* form = a_actor->GetEquippedObject(left);
				if (player) {
					NoteInHand(a_actor, left, form);
				}
				const auto    it = form ? gApplied.find(form->GetFormID()) : gApplied.end();
				const Choice* picked = it != gApplied.end() ? &it->second : nullptr;
				if (!picked && gEnchantChosen && form && form->Is(RE::FormType::Weapon)) {
					picked = EnchantChoice(HeldEnchantment(a_actor, left));  // no choice of its own: its enchantment's
				}
				const bool rune = player && gRunes.Lit(left) && form && form->As<RE::SpellItem>();
				if (!picked && !rune) {
					continue;
				}
				Choice choice = picked ? *picked : Choice{};
				choice.off = choice.off || rune;
				// the hand's magic nodes and casting light: a spell's lights - and a staff's in use (FadeSpells.cpp)
				const auto magicHand = [&]() {
					RE::NiAVObject*   nodes[2]{};
					RE::NiPointLight* caster = nullptr;
					SpellHandLights(a_actor, left, nodes, caster);
					for (auto* node : nodes) {
						TouchUnder(node, choice);
					}
					Touch(caster, choice);
					for (auto* light : NotedLightsOf(a_actor, left)) {
						TouchUnder(light, choice);
					}
				};
				if (form->As<RE::SpellItem>()) {
					magicHand();
				} else if (const auto* weapon = form->As<RE::TESObjectWEAP>()) {
					TouchUnder(WeaponPart(a_actor, false, left, form), choice);
					if (player) {
						TouchUnder(WeaponPart(a_actor, true, left, form), choice);
					}
					if (weapon->IsStaff()) {
						magicHand();
					}
					// its enchantment's lights: the roots the fading pass keeps, or - Fading off, a weapon the rules exempt - the
					// game's own list of that hand's enchantment effects (FadeLights.cpp EffectRootsOf; CodeRabbit on RELight #16)
					for (auto* root : EffectRootsOf(a_actor, left)) {
						TouchUnder(root, choice);
					}
					for (auto* light : NotedLightsOf(a_actor, left)) {  // a plugin's light for this hand off its 3D (NoteHandLight)
						TouchUnder(light, choice);
					}
				}
			}
		}
	}

	namespace
	{
		// a new list sorted, its ids made, and published (under gCatalogWrite)
		void Publish(Catalog&& a_next)
		{
			std::ranges::sort(a_next.items, [](const Item& a, const Item& b) { return std::make_tuple(a.external, !a.spell, a.group, a.lower) < std::make_tuple(b.external, !b.spell, b.group, b.lower); });
			a_next.ids.clear();
			for (const auto& item : a_next.items) {
				a_next.ids.insert(item.id);
			}
			gCatalog.store(std::make_shared<const Catalog>(std::move(a_next)), std::memory_order_release);
		}
	}

	bool Unread() noexcept { return gItemsUnread.load(std::memory_order_relaxed); }

	bool Damaged() noexcept { return gItemsDamaged.load(std::memory_order_relaxed); }

	namespace
	{
		// the file read into the choices; the caller holds gLock
		void ReadUnderLock()
		{
			gChoices.clear();
			gKeptLines.clear();
			gResets.clear();
			const auto from = SettingsText::ReadFrom(Mod::kItemsPath, Mod::kOldItemsPath);
			// a file that is there and could not be read whole holds choices this session cannot see: never written over. One of the old name
			// too: a new file saved now would lack its choices and be read in its place once the old one is repaired
			const auto file = SettingsFile::Whole(from);
			// the first read alone: another mod's late items read the file again for their own lines, and one made since the start is still
			// no file this session read whole
			if (!gItemsLooked) {
				gItemsLooked = true;
				gItemsAbsent = from != Mod::kItemsPath || file.state == SettingsFile::State::kAbsent;
			}
			if (file.Unreadable()) {
				// set for the session: a later read of a repaired file is never written over with what this session missed
				const bool before = gItemsUnread.exchange(true, std::memory_order_relaxed);
				gItemsDamaged.store(file.Damaged() && (!before || gItemsDamaged.load(std::memory_order_relaxed)), std::memory_order_relaxed);
				SKSE::log::warn("lights by item: {} is there but {}: {}", from, file.why,
					file.Damaged() ? "its choices are read, and it is not written over this session" : "no choice is read from it this session");
			}
			auto        in = SettingsFile::Lines(file.text);
			std::string line;
			std::size_t read = 0, missing = 0;
			const auto  catalog = CatalogNow();
			for (bool first = true; std::getline(in, line); first = false) {
				if (first && line.starts_with("\xEF\xBB\xBF")) {
					line.erase(0, 3);  // a file saved "UTF-8 with BOM" would lose its first item, then carry the mark into every save
				}
				const auto t = SettingsText::Trim(line);
				if (t.empty() || t.front() == ';' || t.front() == '[') {
					continue;
				}
				const auto eq = t.find('=');
				if (eq == std::string_view::npos) {
					continue;
				}
				auto id = FormOfKey(SettingsText::Trim(t.substr(0, eq)));
				// a choice for a weapon enchantment is kept under one of its effects: a changed load order may have given its row to another
				if (const auto it = gEnchantRow.find(id); it != gEnchantRow.end()) {
					id = it->second;
				}
				if (!id || !catalog->ids.contains(id)) {
					++missing;  // not in this load order, or not an item the list holds: kept for the next save, as written
					gKeptLines.emplace_back(t);
					continue;
				}
				const auto c = ParseChoice(t.substr(eq + 1));
				if (!c) {
					// kept as written, so a save does not lose what the player typed; a choice made in the menu takes its place (Save)
					SKSE::log::warn("lights by item: \"{}\" in {} is no choice (auto, off, r,g,b or off,r,g,b): the line is kept and not used", t, from);
					gKeptLines.emplace_back(t);
					continue;
				}
				if (c->Auto()) {
					gChoices.erase(id);  // of two lines that come to name one row, the last is read
					if (gEnchantRow.contains(id)) {
						gResets.insert(id);
					}
					continue;
				}
				gChoices[id] = *c;
				gResets.erase(id);
				++read;
			}
			gAnyChoice.store(AnyOwnChoice(), std::memory_order_relaxed);
			gGeneration.fetch_add(1, std::memory_order_relaxed);
			gChoiceGeneration.fetch_add(1, std::memory_order_relaxed);
			SKSE::log::info("lights by item: {} choice(s) read from {} ({} name an item not in this load order's list)", read, from, missing);
		}
	}

	void Load()
	{
		std::lock_guard       lock(gLock);
		SettingsFile::Reading reading{ gItemsUnread };
		ReadUnderLock();
		reading.Done();
	}

	void BuildCatalog()
	{
		static constexpr const char* kSchools[]{ "Destruction", "Restoration", "Conjuration", "Alteration", "Illusion" };
		auto*                        dh = RE::TESDataHandler::GetSingleton();
		if (!dh) {
			return;
		}
		std::vector<Item> items;
		for (auto* spell : dh->GetFormArray<RE::SpellItem>()) {
			if (!spell || spell->GetSpellType() != RE::MagicSystem::SpellType::kSpell || spell->GetCastingType() == RE::MagicSystem::CastingType::kConstantEffect) {
				continue;
			}
			const char* name = spell->GetFullName();
			if (!name || !*name) {
				continue;
			}
			const auto kind = KindOf(spell);
			const auto key = KeyOf(spell);
			if (key.empty()) {
				continue;
			}
			items.push_back({ spell->GetFormID(), key, name, Lower(name), kind.school >= 0 ? kSchools[kind.school] : "Other spells", true, false });
		}
		gShieldSpell.clear();
		// every spell of a name: two mods may each have one, and a shield belongs to its own mod's
		std::unordered_map<std::string, std::vector<std::pair<RE::FormID, const RE::TESFile*>>> spellsByName;
		for (const auto& item : items) {
			if (item.spell) {
				const auto* form = RE::TESForm::LookupByID(item.id);
				spellsByName[item.lower].emplace_back(item.id, form ? form->GetFile(0) : nullptr);
			}
		}
		for (auto* armor : dh->GetFormArray<RE::TESObjectARMO>()) {
			const char* name = armor && armor->HasPartOf(RE::BGSBipedObjectForm::BipedObjectSlot::kShield) ? armor->GetFullName() : nullptr;
			const auto  it = name && *name ? spellsByName.find(Lower(name)) : spellsByName.end();
			if (it == spellsByName.end()) {
				continue;
			}
			// the shield and its spell come from one mod: another mod's or the game's shield that only shares the spell's name is not that spell's
			// its own file's spell first; a spell of a file it masters (or that masters it) only when its own file has none
			const auto* file = armor->GetFile(0);
			auto        own = std::ranges::find_if(it->second, [file](const auto& a_spell) { return a_spell.second == file; });
			if (own == it->second.end()) {
				own = std::ranges::find_if(it->second, [file](const auto& a_spell) { return SameMod(a_spell.second, file); });
			}
			if (own != it->second.end()) {
				gShieldSpell.emplace(armor->GetFormID(), own->first);
			}
		}
		for (auto* weapon : dh->GetFormArray<RE::TESObjectWEAP>()) {
			if (!weapon || !weapon->GetPlayable()) {
				continue;
			}
			const char* name = weapon->GetFullName();
			const bool  staff = weapon->IsStaff();
			const bool  bound = weapon->IsBound();
			if (!name || !*name || !(weapon->formEnchanting || staff || bound)) {
				continue;  // a weapon with no magic carries no light of ours to change
			}
			const auto key = KeyOf(weapon);
			if (key.empty()) {
				continue;
			}
			items.push_back({ weapon->GetFormID(), key, name, Lower(name), staff ? "Staves" : bound ? "Bound weapons" :
																									  "Enchanted weapons",
				false, false });
		}
		// a row per weapon enchantment: the effects of one name under the one with the lowest id, the game's own where it has one
		gEnchantRow.clear();
		std::unordered_map<std::string, std::vector<const RE::EffectSetting*>> enchants;
		for (const auto* ench : dh->GetFormArray<RE::EnchantmentItem>()) {
			// a weapon's: spent on a hit - a staff's and a worn piece's are of another kind
			if (!ench || ench->data.spellType != RE::MagicSystem::SpellType::kEnchantment || ench->data.castingType != RE::MagicSystem::CastingType::kFireAndForget) {
				continue;
			}
			for (const auto* effect : ench->effects) {
				const auto* base = effect ? effect->baseEffect : nullptr;
				const char* name = base ? base->GetFullName() : nullptr;
				if (name && *name && !base->data.flags.any(RE::EffectSetting::EffectSettingData::Flag::kHideInUI)) {
					enchants[Lower(name)].push_back(base);
				}
			}
		}
		for (const auto& [lower, effects] : enchants) {
			const auto* first = *std::ranges::min_element(effects, {}, [](const RE::EffectSetting* a_effect) { return a_effect->GetFormID(); });
			const auto  key = KeyOf(first);
			if (key.empty()) {
				continue;
			}
			for (const auto* effect : effects) {
				gEnchantRow[effect->GetFormID()] = first->GetFormID();
			}
			items.push_back({ first->GetFormID(), key, first->GetFullName(), lower, "Weapon enchantments", false, false, true });
		}
		std::size_t external = 0;
		{
			std::lock_guard write(gCatalogWrite);
			Catalog         next = *CatalogNow();  // another mod's items, added before or after this, are kept
			external = next.external.size();
			items.insert(items.end(), next.external.begin(), next.external.end());
			next.items = std::move(items);
			next.built = true;
			Publish(std::move(next));
		}
		SKSE::log::info("lights by item: {} spells and weapons in the list, {} added by another mod", CatalogNow()->items.size() - external, external);
	}

	void Apply()
	{
		++gFrame;
		SaveIfSettled(false);
		if (const auto gen = gGeneration.load(std::memory_order_relaxed); gen != gAppliedGen) {
			{
				std::lock_guard lock(gLock);
				gApplied = gChoices;
				for (const auto& [id, color] : gAutoColors) {
					if (const auto it = gApplied.find(id); it == gApplied.end() || it->second.Auto()) {
						gApplied[id] = Choice{ false, true, color };
					}
				}
			}
			gAppliedGen = gen;
			gEnchantChosen = std::ranges::any_of(gApplied, [](const auto& a_entry) { return gEnchantRow.contains(a_entry.first); });
			std::unordered_map<RE::FormID, Choice> external;
			std::erase_if(gApplied, [&](const auto& a_entry) {
				if (!IsExternal(a_entry.first)) {
					return false;
				}
				external.insert(a_entry);
				return true;
			});
			if (external != gExternalApplied) {
				gExternalApplied = std::move(external);
				if (const auto listener = gExternalListener.load()) {
					listener();
				}
			}
			if (gChoiceListener) {
				gChoiceListener();
			}
		}
		auto* player = RE::PlayerCharacter::GetSingleton();
		gRunes = StrangeRunes::Now(player);
		gRuneLooks = gRunes.waiting ? (std::min)(gRuneLooks + 1, kRuneLooks) : 0;
		gRuneWait.store(gRunes.waiting && gRuneLooks < kRuneLooks, std::memory_order_relaxed);
		if (!gApplied.empty() || gRunes.hands != StrangeRunes::kNoHand) {
			VisitActor(player);
			if (auto* lists = gApplied.empty() ? nullptr : RE::ProcessLists::GetSingleton()) {
				for (auto& handle : lists->highActorHandles) {
					if (auto actor = handle.get(); actor && actor.get() != player) {
						VisitActor(actor.get());
					}
				}
			}
		} else if (player) {
			for (const bool left : { false, true }) {
				NoteInHand(player, left, player->GetEquippedObject(left));
			}
		}
		// a light no choice reached this frame goes back as its owner left it (an item set to Auto, put away, a light gone)
		for (auto it = gHeld.begin(); it != gHeld.end();) {
			auto&      h = it->second;
			const bool gone = !h.light || h.light->GetRefCount() <= 1;
			if (gone || h.frame != gFrame) {
				if (!gone) {
					Touch(h.light.get(), Choice{});  // Auto: what we wrote goes back to its own
				}
				it = gHeld.erase(it);
			} else {
				++it;
			}
		}
		gHolding.store(!gHeld.empty(), std::memory_order_relaxed);
	}

	bool SetFromText(RE::FormID a_id, std::string_view a_choice)
	{
		const auto c = ParseChoice(a_choice);
		if (!c || !CatalogNow()->ids.contains(a_id)) {
			return false;  // not a choice, or an item the page could not show (the list is the catalog)
		}
		Set(a_id, *c);
		return true;
	}

	void Reapply()
	{
		for (auto& [light, h] : gHeld) {
			// a light merged between her hands keeps the merge's values until the next player update (HandMerge.h)
			if (h.light && h.frame == gFrame && h.light->GetRefCount() > 1 && !HandMerge::Holds(h.light.get())) {
				Touch(h.light.get(), h.choice);
			}
		}
	}

	void ReapplyUnder(RE::NiAVObject* a_root)
	{
		if (!a_root || gHeld.empty()) {
			return;
		}
		RE::BSVisit::TraverseScenegraphLights(a_root, [](RE::NiPointLight* a_light) {
			if (const auto it = gHeld.find(a_light); it != gHeld.end() && it->second.frame == gFrame && !HandMerge::Holds(a_light)) {
				Touch(a_light, it->second.choice);
			}
			return RE::BSVisit::BSVisitControl::kContinue;
		});
	}

	void SetAutoColor(RE::FormID a_id, std::optional<RE::NiColor> a_color)
	{
		{
			std::lock_guard lock(gLock);
			const auto      it = gAutoColors.find(a_id);
			if (a_color ? (it != gAutoColors.end() && it->second.red == a_color->red && it->second.green == a_color->green && it->second.blue == a_color->blue) :
						  it == gAutoColors.end()) {
				return;
			}
			if (a_color) {
				gAutoColors[a_id] = *a_color;
			} else {
				gAutoColors.erase(it);
			}
		}
		gGeneration.fetch_add(1, std::memory_order_relaxed);
		// only the hands' pass applies it (Apply), and it may rest with nothing else to wake it
		WakeHands();
	}

	void ListenChoices(void (*a_changed)())
	{
		gChoiceListener = a_changed;
	}

	bool AnyChoice() noexcept
	{
		return gAnyChoice.load(std::memory_order_relaxed);
	}

	bool Holding() noexcept
	{
		// a changed choice too: the pass applies it, and saves it once it settles; and a rune whose light is still to come
		return gHolding.load(std::memory_order_relaxed) || gDirty.load(std::memory_order_acquire) || gRuneWait.load(std::memory_order_relaxed);
	}

	std::optional<Worn> WornOn(RE::NiPointLight* a_light)
	{
		const auto it = gHeld.find(a_light);
		if (it == gHeld.end() || !it->second.colored) {
			return std::nullopt;
		}
		return Worn{ it->second.ownColor, it->second.wroteColor };
	}

	float UnderOff(RE::NiPointLight* a_light, float a_now)
	{
		const auto it = gHeld.find(a_light);
		return it != gHeld.end() && it->second.faded && a_now == it->second.wroteFade ? it->second.ownFade : a_now;
	}

	bool OffHeld(RE::NiPointLight* a_light)
	{
		const auto it = gHeld.find(a_light);
		return it != gHeld.end() && it->second.faded && a_light->GetLightRuntimeData().fade == it->second.wroteFade;
	}

	void RebaseUnder(RE::NiPointLight* a_light, float a_ratio)
	{
		if (const auto it = gHeld.find(a_light); it != gHeld.end() && it->second.faded) {
			it->second.ownFade *= a_ratio;
		}
	}

	void GiveBack(RE::NiPointLight* a_light)
	{
		const auto it = gHeld.find(a_light);
		if (it == gHeld.end()) {
			return;
		}
		// the color stays noted, so the gems keep it this frame, and Touch reads the light's own anew when it puts the choice on again
		auto&             h = it->second;
		const auto        turn = LightKit::Turn();
		auto&             d = a_light->GetLightRuntimeData();
		const float       fadeBefore = d.fade;
		const RE::NiColor colorBefore = d.diffuse;
		if (h.faded && d.fade == h.wroteFade) {
			d.fade = h.ownFade;
		}
		// the Off does not: a 0 the light's owner writes before Touch comes would read as the Off's (UnderOff)
		h.faded = false;
		if (h.colored && d.diffuse.red == h.wroteColor.red && d.diffuse.green == h.wroteColor.green && d.diffuse.blue == h.wroteColor.blue) {
			d.diffuse = h.ownColor;
		}
		NoteItemWrite(a_light, fadeBefore, d.fade, colorBefore, d.diffuse);
	}

	std::optional<RE::NiColor> ChoiceColor(RE::FormID a_id)
	{
		const auto it = gApplied.find(a_id);
		if (it == gApplied.end() || it->second.Auto()) {
			return std::nullopt;
		}
		return it->second.off ? RE::NiColor{ 0.0f, 0.0f, 0.0f } : it->second.color;
	}

	void Release()
	{
		SaveIfSettled(true);
		for (auto& [light, h] : gHeld) {
			if (h.light && h.light->GetRefCount() > 1) {
				Touch(h.light.get(), Choice{});
			}
		}
		gHeld.clear();
		gHolding.store(false, std::memory_order_relaxed);
	}

	// ------------------------------------------------------------------ the page
	// spells, staves and weapons on one page, Choose Your Own Color
	void Render()
	{
		// one list for the whole frame: another mod's items added meanwhile come in the next frame, and nothing it holds moves under it
		const auto catalog = CatalogNow();
		using namespace ImGuiMCP;
		const MenuStyle::Page page;
		static char           search[64]{};
		static bool           handsOnly = false;
		MenuStyle::Header(MenuStyle::Icon::kBulb, T("Choose Your Own Color"));
		TextWrapped("%s", T("Find a spell, staff or weapon and switch its light off or give it a color of its own."));
		// each control on its own line, one above the other, what it does beside it
		SetNextItemWidth(260.0f);
		if (InputTextWithHint("##itemSearch", T("Search a spell, staff or weapon"), search, sizeof(search))) {
			handsOnly = false;
		}
		SameLine();
		TextDisabled("%s", T("Type part of a name to find it."));
		if (Button(T("In hand now"))) {
			handsOnly = true;
			search[0] = '\0';
		}
		SameLine();
		TextDisabled("%s", T("Lists only what is in hand right now."));
		if (Button(T("Reset all"))) {
			{
				std::lock_guard lock(gLock);
				for (const auto& [id, choice] : gChoices) {
					NoteReset(id);
				}
				gChoices.clear();
				TouchPending(0);
				gAnyChoice.store(false, std::memory_order_relaxed);
			}
			MarkChanged();
		}
		SameLine();
		TextDisabled("%s", T("Everything back to Auto."));
		TextDisabled("%s", T("The first box turns its light on or off, the second gives it a color; Reset goes back to Auto."));
		std::unordered_map<RE::FormID, Choice> choices;
		{
			std::lock_guard lock(gLock);
			choices = gChoices;
		}
		const std::string                            needle = Lower(search);
		std::array<RE::FormID, 2 + 2 * kRowsPerHand> hands{ gInHands[0].load(std::memory_order_relaxed), gInHands[1].load(std::memory_order_relaxed) };
		for (std::size_t i = 0; i < gEnchantsInHands.size(); ++i) {
			hands[2 + i] = gEnchantsInHands[i].load(std::memory_order_relaxed);
		}
		// one item's row: its light on or off, its color, its name, and Reset once it was changed
		const auto row = [&choices](const Item& a_item) {
			PushID(static_cast<int>(a_item.id));
			const auto it = choices.find(a_item.id);
			auto       c = it != choices.end() ? it->second : Choice{};
			bool       on = !c.off;
			if (Checkbox("##on", &on)) {
				c.off = !on;
				Set(a_item.id, c);
			}
			MenuStyle::Tip(T("Its light on or off."));
			SameLine();
			bool own = c.colored;
			if (Checkbox("##own", &own)) {
				c.colored = own;
				Set(a_item.id, c);
			}
			MenuStyle::Tip(T("Its own color (off: Auto, the light's own color)."));
			SameLine();
			BeginDisabled(!c.colored);
			float rgb[3]{ c.color.red, c.color.green, c.color.blue };
			if (ColorEdit3("##color", rgb, ImGuiColorEditFlags_NoInputs)) {
				c.color = { rgb[0], rgb[1], rgb[2] };
				Set(a_item.id, c);
			}
			EndDisabled();
			SameLine();
			Text("%s", a_item.name.c_str());
			if (it != choices.end()) {
				SameLine();
				if (SmallButton(T("Reset"))) {
					Set(a_item.id, Choice{});
				}
			}
			PopID();
		};
		// what a search or "In hand now" asks for; both lists keep to it
		const bool narrowed = handsOnly || !needle.empty();
		const auto asked = [&](const Item& a_item) {
			return handsOnly ? a_item.id && std::ranges::find(hands, a_item.id) != std::ranges::end(hands) : a_item.lower.find(needle) != std::string::npos;
		};
		std::size_t shown = 0;
		// every weapon of an enchantment at once, closed until opened; the list below leaves these rows out while it is open
		const bool enchants = CollapsingHeader(T("Weapon enchantments"));
		MenuStyle::Tip(T("One color for every weapon whose enchantment has this effect. A color picked for one weapon wins over it."));
		if (enchants) {
			PushID("enchantments");
			for (const auto& item : catalog->items) {
				if (item.enchant && asked(item)) {
					row(item);
					shown += narrowed ? 1 : 0;
				}
			}
			PopID();
		}
		std::string           group;
		constexpr std::size_t kMaxShown = 240;  // a search narrows it; the whole load order is thousands
		for (const auto& item : catalog->items) {
			if (enchants && item.enchant) {
				continue;
			}
			if (narrowed ? !asked(item) : !choices.contains(item.id)) {
				continue;  // with no search, the list shows the items you changed
			}
			if (++shown > kMaxShown) {
				TextDisabled("%s", T("... and more - type more of the name to narrow the list"));
				break;
			}
			if (item.group != group) {
				group = item.group;
				Spacing();
				TextColored(ImVec4{ 1.0f, 0.86f, 0.55f, 1.0f }, "%s", T(group.c_str()));
			}
			row(item);
		}
		if (shown == 0 && (narrowed || !enchants)) {
			TextDisabled("%s", handsOnly      ? T("Nothing with a light in hand right now.") :
							   needle.empty() ? T("Nothing changed yet - search above.") :
												T("Nothing by that name."));
		}
	}

	namespace
	{
		// the items file is read back as "<key> = <choice>" lines, trimmed, ';' and '[' lines skipped
		[[nodiscard]] bool SavesAsIs(std::string_view a_key)
		{
			return !a_key.empty() && a_key == SettingsText::Trim(a_key) && a_key.find_first_of("=\r\n") == std::string_view::npos && a_key.front() != ';' && a_key.front() != '[';
		}

		void AddExternalItems(const FadePicker::Item* a_items, std::uint32_t a_count, const char* a_group) noexcept
		{
			// at any time, from any thread: a new list with the items is made and swapped in (Publish), so the page drawing the old one
			// is never moved under
			LightKit::Guarded("lights by item: added items", [&]() {
				const std::string group = a_group ? a_group : "";
				bool              added = false, built = false;
				RE::FormID        firstNew = 0, endNew = 0;  // the ids these items took
				{
					std::lock_guard write(gCatalogWrite);
					Catalog         next = *CatalogNow();
					const auto      before = next.external.size();
					for (std::uint32_t i = 0; a_items && i < a_count; ++i) {
						const auto& item = a_items[i];
						if (!item.key || !*item.key || !item.name || !*item.name || next.externalIds.contains(item.key)) {
							continue;
						}
						if (!SavesAsIs(item.key)) {
							SKSE::log::warn("Choose Your Own Color: an added item's key '{}' cannot be saved as it is - left out", item.key);
							continue;
						}
						// the page's own items are saved under their form's key: an added item shaped like one would share its saved line
						if (FormShaped(item.key)) {
							SKSE::log::warn("Choose Your Own Color: an added item's key '{}' is shaped like a game form's - left out", item.key);
							continue;
						}
						const auto id = kExternalFirst + static_cast<RE::FormID>(next.external.size());
						Item       made{ id, item.key, item.name, Lower(item.name), group, false, true };
						next.external.push_back(made);
						next.externalIds.emplace(item.key, id);
						if (next.built) {
							next.items.push_back(std::move(made));  // the data load's list holds every item; before it, BuildCatalog takes them in
						}
					}
					added = next.external.size() != before;
					firstNew = kExternalFirst + static_cast<RE::FormID>(before);
					endNew = kExternalFirst + static_cast<RE::FormID>(next.external.size());
					built = next.built;
					if (added && built && SKSE::GetTaskInterface()) {
						// marked before the items show, so a change the player makes before their saved lines are read is kept
						std::lock_guard lock(gLock);
						gPendingRead.emplace_back(firstNew, endNew);
					}
					if (added) {
						Publish(std::move(next));
					}
				}
				// the file's lines for these were kept as unknown if it has been read already: read again, they find their items. On the
				// main thread, where the file's keys may be looked up in the game (this call can come from any thread)
				auto* tasks = added && built ? SKSE::GetTaskInterface() : nullptr;
				if (!tasks) {
					return;
				}
				tasks->AddTask([firstNew, endNew]() {
					LightKit::Guarded("lights by item: added items read", [firstNew, endNew]() {
						std::lock_guard lock(gLock);
						// the range leaves the pending list first, with the items of it the player touched, so a read that fails leaves none behind
						std::erase(gPendingRead, std::pair{ firstNew, endNew });
						std::unordered_set<RE::FormID> touched;
						for (auto id = firstNew; id < endNew; ++id) {
							if (gTouchedPending.erase(id) != 0) {
								touched.insert(id);
							}
						}
						const auto unsaved = gChoices;
						const auto keptBefore = gKeptLines;
						const auto resets = gResets;
						try {
							ReadUnderLock();
						} catch (...) {
							// a read that fails part way has cleared what memory held: the choices and kept lines go back as they were
							gChoices = unsaved;
							gKeptLines = keptBefore;
							gResets = resets;
							throw;
						}
						gResets = resets;  // memory's, like the choices below
						// from the file only the lines of the items just added; every other choice is the one in memory, an Auto reset too
						std::erase_if(gChoices, [firstNew, endNew](const auto& a_entry) { return a_entry.first < firstNew || a_entry.first >= endNew; });
						// an added item the player changed or reset since it showed keeps that choice, not the file's
						for (const auto id : touched) {
							gChoices.erase(id);
							if (const auto it = unsaved.find(id); it != unsaved.end()) {
								gChoices.insert(*it);
							}
						}
						gChoices.insert(unsaved.begin(), unsaved.end());
						gAnyChoice.store(AnyOwnChoice(), std::memory_order_relaxed);
						// told after the merge, and saved again: the file does not hold the choices kept from memory
						MarkChanged();
					});
				});
			});
		}

		bool ExternalChoice(const char* a_key, float* a_rgb, bool* a_off, bool* a_colored) noexcept
		{
			bool found = false;
			LightKit::Guarded("lights by item: a choice read", [&]() {
				const auto catalog = CatalogNow();
				const auto id = a_key ? catalog->externalIds.find(a_key) : catalog->externalIds.end();
				if (id == catalog->externalIds.end()) {
					return;
				}
				std::lock_guard lock(gLock);
				const auto      it = gChoices.find(id->second);
				if (it == gChoices.end() || it->second.Auto()) {
					return;
				}
				found = true;
				*a_off = it->second.off;
				*a_colored = it->second.colored;
				a_rgb[0] = it->second.color.red;
				a_rgb[1] = it->second.color.green;
				a_rgb[2] = it->second.color.blue;
			});
			return found;
		}

		void ListenExternal(void (*a_changed)()) noexcept { gExternalListener = a_changed; }
	}

	const FadePicker::API* PickerApi(std::uint32_t a_version) noexcept
	{
		static const FadePicker::API api{ AddExternalItems, ExternalChoice, ListenExternal };
		return a_version == FadePicker::kVersion ? &api : nullptr;
	}
}

extern "C" __declspec(dllexport) const FadePicker::API* RequestFadePickerAPI(std::uint32_t a_version) noexcept
{
	return Fade::Items::PickerApi(a_version);
}
