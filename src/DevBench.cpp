// Illuminated - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// DevBench, when it is in the load order (it is optional; nothing here runs without it):
//   inspect kind=illuminated     every setting's value, and every light copy's fade, radius and cutoff now next to the
//                                values it was made with; the lighting found; the record lights (made without Light Placer).
//   illuminated.control          action = setting (key = a setting id or INI key, value = a whole number: changed exactly
//                                as the menu does - saved, applied at the next frame; the reply is the value it holds) |
//                                settings (every setting with its value, range and page) | item (form = a spell or weapon's
//                                form id, choice = auto, off or r,g,b: its Lights by Item choice, as the page sets it).
//   menu invoke name=illuminated set=setting key=... value=... - the same, kept for scripts that already use it.
//   event illuminated.settingChanged {id, ini, value} for each change made through DevBench.

#include "Plugin.h"
#include "Fade.h"
#include "FadeFormText.h"
#include "HandMerge.h"
#include "HandRedress.h"

#include "DevBenchGlue.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <string>
#include <utility>

namespace Plugin
{
	namespace
	{
		using DevBenchGlue::json;

		constexpr const char* kKey = "illuminated";

		constexpr const char* kInspect =
			R"json({"description":"Illuminated - every setting's value, and every light copy (id, its own form id in hex, base light, flicker, the fade, radius and cutoff it holds now and the ones it was made with). Read only.","inputSchema":{"type":"object","properties":{}},"readOnly":true})json";

		constexpr const char* kTool =
			R"json({"description":"Illuminated (spell, weapon and effect lights on Vanilla, ENB or Community Shaders, with an SKSE menu): change its settings. action=setting sets one setting by its id or INI key to a whole number exactly as the menu does (applied at the next frame, saved with the change unless the settings file could not be read - the reply says which) and replies with the value it now holds; action=settings lists every setting with its id, INI key, value, range and menu page; action=item sets one spell's or weapon's Lights by Item choice (form, choice = auto, off or r,g,b) as the page does; action=lights lists every light hung on the player (its place from her root, fade, radius x / y / size, diffuse, culled, the two words Community Shaders reads: flags and cutoff), read only; action=menupage value=<page index, -1 closes> draws one menu page in a window of its own for a test (never saved); action=settingspopup value=<n> opens the Settings popup of the n-th switch with one on that test page (never saved). Read the lights with inspect kind=illuminated.","inputSchema":{"type":"object","properties":{"action":{"type":"string","enum":["setting","settings","item","lights","menupage","settingspopup")json"
#ifdef FADE_DEBUG_PAGE
			R"json(,"shadowplace")json"
#endif
			R"json(]},"key":{"type":"string","description":"setting: a setting id or INI key (action=settings lists them)"},"value":{"type":"number","description":"setting: a whole number (a switch 0/1, a choice's index, a slider's percent)"},"form":{"type":"string","description":"item: the spell's or weapon's form id, e.g. 0x0002B96B"},"choice":{"type":"string","description":"item: auto, off, or a color r,g,b (0-255 each)"}},"required":["action"]}})json";

		constexpr const char* kMenu =
			R"json({"description":"Illuminated - set=setting key=<setting id or INI key> value=<whole number> changes a setting exactly as the menu does: applied at the next frame, saved with the change unless the settings file could not be read - the reply says which. The same as the illuminated.control tool.","inputSchema":{"type":"object","properties":{"set":{"type":"string"},"key":{"type":"string"},"value":{"type":"number"}}}})json";

		[[nodiscard]] json InspectNow()
		{
			json out;
			out["settings"] = json::object();
			for (const auto& s : Settings()) {
				out["settings"][s.id] = s.value.load();
			}
			out["lighting"] = json::parse(LightingReport());
			out["records"] = json::parse(RecordReport());                                             // the game's own light records, lit without Light Placer
			out["groundLights"] = { { "now", GroundLightCount() }, { "made", GroundLightsMade() } };  // GroundLights.cpp
			out["handsReadiedAgain"] = HandRedress::gDone.load(std::memory_order_relaxed);
			out["copies"] = json::array();
			for (const auto& c : LightCopies()) {
				if (c.form) {
					// formId: the copy's own id, so a test can look it up again after a load (the audit's S30)
					out["copies"].push_back({ { "id", c.id }, { "formId", std::format("{:08X}", c.form->GetFormID()) }, { "base", c.base }, { "flicker", c.flicker }, { "fade", c.form->fade },
						{ "radius", c.form->data.radius }, { "cutoff", c.form->data.fallofExponent }, { "madeFade", c.startFade },
						{ "madeRadius", c.startRadius }, { "madeCutoff", c.startCutoff } });
				}
			}
			out["cost"] = json::array();  // each per-frame pass's main-thread time (LightKit::Cost)
			for (const auto& s : LightKit::Cost::Slots()) {
				if (const char* name = s.name.load(std::memory_order_relaxed)) {
					out["cost"].push_back({ { "pass", name }, { "usAvg", s.usAvg.load(std::memory_order_relaxed) },
						{ "usMax", s.usMax.load(std::memory_order_relaxed) },
						{ "calls", s.calls.load(std::memory_order_relaxed) } });
				}
			}
			// her shadow step (HandMerge): sums, so a test takes the mean of a stretch from two reads
			const auto& step = HandMerge::gReading;
			out["herShadow"] = { { "armed", HandMerge::gAimArmed.load(std::memory_order_relaxed) },
				{ "shifts", step.shifts.load(std::memory_order_relaxed) }, { "shiftSum", step.shiftSum.load(std::memory_order_relaxed) },
				{ "lastShift", step.lastShift.load(std::memory_order_relaxed) }, { "worstShift", step.worstShift.load(std::memory_order_relaxed) },
				{ "gaps", step.gaps.load(std::memory_order_relaxed) }, { "gapSum", step.gapSum.load(std::memory_order_relaxed) },
				{ "lastGap", step.lastGap.load(std::memory_order_relaxed) }, { "worstGap", step.worstGap.load(std::memory_order_relaxed) },
				{ "lastSeam", step.lastSeam.load(std::memory_order_relaxed) },
				{ "leftLit", step.leftLit.load(std::memory_order_relaxed) },
				{ "bodiesCut", ShadowCut::gCuts.load(std::memory_order_relaxed) },
				{ "lastRoots", ShadowCut::gLastRoots.load(std::memory_order_relaxed) } };
			return out;
		}

		json SettingJson(const Setting& a_s)
		{
			// a slider's own range; a pick-one setting runs 0 .. its last choice, a switch 0 .. 1
			const int  top = a_s.isSlider ? a_s.maxValue : a_s.isChoice ? (std::max)(static_cast<int>(a_s.choices.size()) - 1, 0) :
			                                                              1;
			const auto kind = a_s.isSlider ? "slider" : a_s.isChoice ? "choice" :
			                                                           "switch";
			return json{ { "id", a_s.id }, { "ini", a_s.ini }, { "value", a_s.value.load() }, { "default", a_s.defaultValue },
				{ "min", a_s.isSlider ? a_s.minValue : 0 }, { "max", top }, { "kind", kind }, { "choices", a_s.choices }, { "page", a_s.page },
				{ "label", a_s.label }, { "restart", a_s.restart } };
		}

		json Act(const json& a_args)
		{
			auto action = DevBenchGlue::Text(a_args, "action");
			if (action.empty() || action == "invoke") {  // `menu invoke` hands over its own args: action=invoke, the verb in set
				action = DevBenchGlue::Text(a_args, "set");
			}
			auto& settings = Settings();
			if (action == "settings") {
				json all = json::array();
				for (const auto& s : settings) {
					all.push_back(SettingJson(s));
				}
				return json{ { "ok", true }, { "settings", all } };
			}
			if (action == "item") {
				const auto    form = DevBenchGlue::Text(a_args, "form");
				std::uint32_t id = 0;
				// the whole text must be the number: "0x12junk" would otherwise name form 0x12 (RELight 2.2's CodeRabbit round)
				if (!FormText::ParseHex(form, id) || !RE::TESForm::LookupByID(id)) {
					return DevBenchGlue::Refusal("item needs form: a loaded spell's or weapon's form id");
				}
				if (!Fade::Items::SetFromText(id, DevBenchGlue::Text(a_args, "choice"))) {
					return DevBenchGlue::Refusal(
						"item needs a spell, staff or enchanted / bound weapon the Lights by Item list holds, and choice: auto, off, r,g,b "
						"or off,r,g,b");
				}
				return json{ { "ok", true }, { "form", form }, { "choice", DevBenchGlue::Text(a_args, "choice") }, { "note", "applied to the lights at the next frame" } };
			}
			if (action == "lights") {
				// read only: every light hung on the player, with what the shader reads beside what devbench shows (our route vs Light
				// Placer's on Community Shaders, compared field by field)
				json  out = json::array();
				auto* player = RE::PlayerCharacter::GetSingleton();
				for (const bool first : { false, true }) {
					auto* root = player ? player->Get3D(first) : nullptr;
					if (!root) {
						continue;
					}
					const auto her = root->world.translate;
					RE::BSVisit::TraverseScenegraphLights(root, [&](RE::NiPointLight* a_light) {
						RE::NiLight::LIGHT_RUNTIME_DATA d{};
						std::array<std::uint32_t, 2>    w{};
						bool                            culled = false;
						{
							const auto turn = LightKit::Turn();  // the sliders write a light's fade on worker threads under it
							d = a_light->GetLightRuntimeData();
							w = LightKit::Isl::Read(a_light);
							culled = a_light->GetAppCulled();
						}
						const auto at = a_light->world.translate - her;
						out.push_back(json{ { "name", a_light->name.c_str() }, { "parent", a_light->parent ? a_light->parent->name.c_str() : "" },
							{ "fromHer", json::array({ at.x, at.y, at.z }) },
							{ "firstPerson", first }, { "culled", culled }, { "fade", d.fade },
							{ "radius", json::array({ d.radius.x, d.radius.y, d.radius.z }) },
							{ "diffuse", json::array({ d.diffuse.red, d.diffuse.green, d.diffuse.blue }) },
							{ "word0", std::format("{:08X}", w[0]) }, { "cutoff", std::bit_cast<float>(w[1]) } });
						return RE::BSVisit::BSVisitControl::kContinue;
					});
				}
				return json{ { "ok", true }, { "lights", out } };
			}
			if (action == "menupage") {
				// a test's picture of one page, and its lines read through the translator: never saved
				const auto v = DevBenchGlue::Number(a_args, "value");
				const auto page = ShowTestPage(v && std::isfinite(*v) ? static_cast<int>(std::clamp(*v, -1.0, 64.0)) : -1);
				if (page.empty()) {
					return DevBenchGlue::Refusal("menupage needs SKSE Menu Framework's window");
				}
				return json{ { "ok", true }, { "page", page } };
			}
			if (action == "settingspopup") {
				// a test's picture of a Configs switch's Settings popup (the n-th button drawn on the open test page): never saved
				const auto v = DevBenchGlue::Number(a_args, "value");
				const auto n = v && std::isfinite(*v) ? static_cast<int>(std::clamp(*v, 0.0, 256.0)) : 0;
				if (!ShowTestPopup(n)) {
					return DevBenchGlue::Refusal("settingspopup needs a page open in the test window: menupage first");
				}
				return json{ { "ok", true }, { "button", n }, { "note", "opens on the test window's next frame" } };
			}
#ifdef FADE_DEBUG_PAGE
			if (action == "shadowplace") {
				// the testing DLL only: the held shadow light moved live, to compare places (key: ahead, height or sneak)
				const auto what = Lower(DevBenchGlue::Text(a_args, "key"));
				const auto v = DevBenchGlue::Number(a_args, "value");
				if (what == "bothsides" && v) {
					HandMerge::Detail::gBothSides.store(*v != 0.0);
					return json{ { "ok", true }, { "bothSides", *v != 0.0 }, { "markedLast", HandMerge::Detail::gMarkedLast.load() } };
				}
				if (what == "markdark" && v) {
					HandMerge::gMarkDark.store(*v != 0.0);
					return json{ { "ok", true }, { "markDark", *v != 0.0 }, { "flagWords", HandMerge::gFlagWords.load() } };
				}
				auto* const place = what == "ahead" ? &HandMerge::Detail::gAhead : what == "height" ? &HandMerge::Detail::gHeight :
				                                                               what == "sneak"      ? &HandMerge::Detail::gSneakHeight :
				                                                                                      nullptr;
				if (place && v && std::isfinite(*v)) {
					place->store(static_cast<float>(std::clamp(*v, 1.0, 200.0)));
				}
				return json{ { "ok", place != nullptr }, { "ahead", HandMerge::Detail::gAhead.load() }, { "height", HandMerge::Detail::gHeight.load() }, { "sneak", HandMerge::Detail::gSneakHeight.load() }, { "standsAhead", HandMerge::Detail::gStand.y }, { "standsHigh", HandMerge::Detail::gStand.z } };
			}
#endif
			if (action != "setting") {
				return DevBenchGlue::Refusal("unknown action '" + action + "'", json::array({ "setting", "settings", "item", "lights", "menupage", "settingspopup" }));
			}
			const auto key = Lower(DevBenchGlue::Text(a_args, "key"));
			const auto v = DevBenchGlue::Number(a_args, "value");
			for (std::size_t i = 0; i < settings.size(); ++i) {
				if (Lower(settings[i].id) == key || Lower(settings[i].ini) == key) {
					if (!v) {
						return DevBenchGlue::Refusal("setting needs value: a whole number");
					}
					SetSetting(i, static_cast<int>(std::lround(std::clamp(*v, -1.0e9, 1.0e9))));  // a hostile number never overflows the int
					const auto now = SettingJson(settings[i]);
					DevBenchGlue::Emit("illuminated.settingChanged",
						[&] { return json{ { "id", settings[i].id }, { "ini", settings[i].ini }, { "value", settings[i].value.load() } }; });
					return json{ { "ok", true }, { "setting", now }, { "saved", IniUnread() ? "no: the settings file was not read whole, so nothing is saved this session" : "queued with the change" },
						{ "note", "applied to the lights at the next frame" } };
				}
			}
			json ids = json::array();
			for (const auto& s : settings) {
				ids.push_back(s.id);
			}
			return DevBenchGlue::Refusal("unknown setting '" + key + "'", ids);
		}

		// the refusal after a throw, and a fixed one when even that cannot be built (no memory): nothing leaves through DevBench
		void Refuse(void* a_sink, DevBenchAPI::WriteFn a_write, const char* a_what) noexcept
		{
			if (!a_write) {
				return;
			}
			std::string text;
			try {
				text = DevBenchGlue::Dump(DevBenchGlue::Refusal(a_what));
			} catch (...) {
				text.clear();  // not even the refusal could be built: the fixed one below
			}
			try {
				a_write(a_sink, text.empty() ? "{\"ok\":false,\"error\":\"out of memory\"}" : text.c_str());
			} catch (...) {
				return;  // the writer is called once: a throw out of it is not retried
			}
		}

		// DevBench calls these across the DLL boundary: nothing may be thrown back through it
		void Inspect(void*, const char*, void* a_sink, DevBenchAPI::WriteFn a_write) noexcept
		{
			try {
				// the light copies are game forms the main thread writes: read them there
				const auto now = DevBenchGlue::OnMainThread([]() { return InspectNow(); });
				DevBenchGlue::Reply(a_sink, a_write, now ? *now : DevBenchGlue::NotRunYet());
			} catch (...) {
				Refuse(a_sink, a_write, "Illuminated could not build its report");
			}
		}

		void Control(void*, const char* a_args, void* a_sink, DevBenchAPI::WriteFn a_write) noexcept
		{
			try {
				// a change is made on the main thread, as the game's forms and the lit scene are its
				const auto now = DevBenchGlue::OnMainThread([args = DevBenchGlue::Args(a_args)]() { return Act(args); });
				DevBenchGlue::Reply(a_sink, a_write, now ? *now : DevBenchGlue::NotRunYet());
			} catch (...) {
				Refuse(a_sink, a_write, "Illuminated could not handle that");
			}
		}
	}

	void OfferToDevBench()
	{
		auto* devbench = DevBenchGlue::Interface();
		if (!devbench || devbench->GetBuildNumber() < DevBenchGlue::kNeedsBuild) {
			return;  // DevBench is not in this load order, or too old; nothing depends on it
		}
		devbench->RegisterToolExtension("inspect", kKey, kInspect, Inspect, nullptr);
		devbench->RegisterTool("illuminated.control", kTool, Control, nullptr);
		devbench->RegisterMenuHandler(kKey, kMenu, Control, nullptr);
		SKSE::log::info("DevBench: inspect kind={}, the tool illuminated.control and menu invoke name={} registered", kKey, kKey);
	}
}
