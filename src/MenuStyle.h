// MenuStyle.h - the shared look of izzydoingit's SKSE Menu Framework pages (one identical copy in each live plugin, like
// Translation.h; a parked plugin keeps the copy it was built with). Each mod passes its own accent; the layout, the icon headers, the notes and the color picker with its
// spectrum bar are the same everywhere.
// Copyright (C) 2026 izzydoingit. GPL-3.0-or-later.
//
// Include after SKSEMenuFramework.h. Everything here is drawn on the menu's own thread.

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace MenuStyle
{
	// the ImGui types the declarations below name; each drawing function takes `using namespace ImGuiMCP` in its own body,
	// so including this header never pulls the whole of ImGuiMCP into the includer's namespace
	using ImGuiMCP::ImDrawList;
	using ImGuiMCP::ImU32;
	using ImGuiMCP::ImVec2;
	using ImGuiMCP::ImVec4;

	// Font Awesome 6 (solid) icons the pages use - each one seen drawn in SKSE Menu Framework 3.8 (its font has no sword)
	namespace Icon
	{
		inline constexpr unsigned kPalette = 0xF53F, kShield = 0xF3ED, kBulb = 0xF0EB, kPuzzle = 0xF12E, kEye = 0xF06E,
								  kBolt = 0xF0E7, kFire = 0xF06D, kSnow = 0xF2DC, kWand = 0xF0D0, kSun = 0xF185, kMoon = 0xF186,
								  kStar = 0xF005, kGauge = 0xF625, kHand = 0xF256, kTarget = 0xF05B, kGhost = 0xF6E2, kList = 0xF03A,
								  kDisplay = 0xF108, kBook = 0xF02D, kSkull = 0xF54C, kTemp = 0xF2C9, kGem = 0xF3A5;
	}

	struct Theme
	{
		ImVec4 accent;
		ImVec4 accentDim;
	};

	inline const ImVec4 kMuted{ 0.62f, 0.62f, 0.68f, 1.0f };
	inline const ImVec4 kGood{ 0.45f, 0.85f, 0.5f, 1.0f };
	inline const ImVec4 kBad{ 1.0f, 0.45f, 0.4f, 1.0f };

	inline Theme gTheme{ { 0.62f, 0.45f, 1.0f, 1.0f }, { 0.36f, 0.24f, 0.62f, 1.0f } };

	// the framework's functions our pages call through ImGuiMCP, which calls what it looked up without a test (its own functions and
	// igBeginItemTooltip below are tested). PC Runner\menu names check.py holds it against every built DLL
	inline constexpr std::array kNeeded{ "AddSectionItem", "igBegin", "igBeginCombo", "igBeginDisabled", "igBeginPopup", "igBeginTable", "igBeginTooltip",
		"igButton", "igCalcTextSize", "igCheckbox", "igCollapsingHeader_TreeNodeFlags", "igColorButton", "igColorConvertFloat4ToU32",
		"igColorConvertHSVtoRGB", "igColorEdit3", "igCombo_Str_arr", "igDummy", "igEnd", "igEndCombo", "igEndDisabled", "igEndPopup", "igEndTable",
		"igEndTooltip", "igGetContentRegionAvail", "igGetCursorPosX", "igGetCursorScreenPos", "igGetFont", "igGetFontSize",
		"igGetForegroundDrawList_Nil", "igGetFrameHeight", "igGetID_Str", "igGetIO", "igGetMousePos", "igGetScrollMaxY", "igGetStyle",
		"igGetTextLineHeight", "igGetTime", "igGetWindowDrawList", "igInputTextWithHint", "igInvisibleButton", "igIsAnyItemActive",
		"igIsItemActivated", "igIsItemActive", "igIsItemDeactivated", "igIsItemDeactivatedAfterEdit", "igIsItemHovered", "igNewLine",
		"igOpenPopup_Str", "igPopID", "igPopItemWidth", "igPopStyleColor", "igPopStyleVar", "igPopTextWrapPos", "igProgressBar", "igPushID_Int",
		"igPushID_Str", "igPushItemWidth", "igPushStyleColor_Vec4", "igPushStyleVar_Float", "igPushTextWrapPos", "igSameLine", "igSelectable_Bool",
		"igSeparator", "igSetCursorPosX", "igSetItemDefaultFocus", "igSetNextItemOpen", "igSetNextItemWidth", "igSetNextWindowPos",
		"igSetNextWindowSize", "igSetScrollY_Float", "igSliderInt", "igSmallButton", "igSpacing", "igTableNextColumn", "igTableNextRow",
		"igTableSetupColumn", "igTextColoredV", "igTextDisabledV", "igTextUnformatted", "igTextV", "igTextWrappedV", "igTreeNode_Str", "igTreePop",
		"ImDrawList_AddCircle", "ImDrawList_AddCircleFilled", "ImDrawList_AddConvexPolyFilled", "ImDrawList_AddImage", "ImDrawList_AddLine",
		"ImDrawList_AddPolyline", "ImDrawList_AddQuad", "ImDrawList_AddQuadFilled", "ImDrawList_AddRect", "ImDrawList_AddRectFilled",
		"ImDrawList_AddRectFilledMultiColor", "ImDrawList_AddText_FontPtr", "ImDrawList_AddText_Vec2", "ImDrawList_AddTriangleFilled",
		"ImDrawList_PathArcTo", "ImDrawList_PathClear", "ImDrawList_PathStroke" };

	// whether SKSE Menu Framework can show our pages: its file there, its DLL loaded (a framework that did not load takes every page and
	// shows none), each function above in it. Judged once, at data load, when every plugin has loaded
	[[nodiscard]] inline bool FrameworkReady()
	{
		static const bool ready = [] {
			const auto framework = SKSEMenuFramework::IsInstalled() ? GetMenuFrameworkModule() : nullptr;
			if (!framework) {
				SKSE::log::warn("SKSE Menu Framework is not installed or did not load, so there is no settings page; the settings file still applies");
				return false;
			}
			const auto lacking = std::ranges::find_if(kNeeded, [framework](const char* a_name) { return !::GetProcAddress(framework, a_name); });
			if (lacking != kNeeded.end()) {
				SKSE::log::error(
					"SKSE Menu Framework is too old for the settings page (it has no {}): install its newest version from Nexus (mod 120352); the settings "
					"file still applies",
					*lacking);
				return false;
			}
			return true;
		}();
		return ready;
	}

	// a theme from one 0xRRGGBB accent: the dim shade is the same hue at 58% brightness
	inline Theme MakeTheme(std::uint32_t a_rgb)
	{
		const ImVec4 a{ ((a_rgb >> 16) & 0xFF) / 255.0f, ((a_rgb >> 8) & 0xFF) / 255.0f, (a_rgb & 0xFF) / 255.0f, 1.0f };
		return { a, { a.x * 0.58f, a.y * 0.58f, a.z * 0.58f, 1.0f } };
	}

	inline ImU32 U32(const ImVec4& a_c, float a_alpha = 1.0f)
	{
		using namespace ImGuiMCP;
		auto ch = [](float v) { return static_cast<int>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
		return IM_COL32(ch(a_c.x), ch(a_c.y), ch(a_c.z), ch(a_c.w * a_alpha));
	}

	// the page's colors and rounding, popped when it goes out of scope; open one at the top of every page
	class Page
	{
	public:
		Page()
		{
			using namespace ImGuiMCP;
			const auto&  t = gTheme;
			const ImVec4 hover{ t.accentDim.x * 1.25f, t.accentDim.y * 1.25f, t.accentDim.z * 1.25f, 1.0f };
			PushStyleColor(ImGuiCol_CheckMark, t.accent);
			PushStyleColor(ImGuiCol_SliderGrab, t.accent);
			PushStyleColor(ImGuiCol_SliderGrabActive, t.accentDim);
			PushStyleColor(ImGuiCol_Header, t.accentDim);
			PushStyleColor(ImGuiCol_HeaderHovered, hover);
			PushStyleColor(ImGuiCol_HeaderActive, t.accent);
			PushStyleColor(ImGuiCol_ButtonHovered, hover);
			PushStyleColor(ImGuiCol_ButtonActive, t.accentDim);
			PushStyleColor(ImGuiCol_TabHovered, hover);
			PushStyleColor(ImGuiCol_PlotHistogram, t.accent);
			PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f);
			PushStyleVar(ImGuiStyleVar_GrabRounding, 4.0f);
		}
		~Page()
		{
			using namespace ImGuiMCP;
			PopStyleVar(2);
			PopStyleColor(10);
		}
		Page(const Page&) = delete;
		Page& operator=(const Page&) = delete;
	};

	// an icon and a title in the accent, then a rule
	inline void Header(unsigned a_icon, const char* a_text)
	{
		using namespace ImGuiMCP;
		Spacing();
		// made before the font is pushed: a throw here leaves no font on the stack
		const auto icon = FontAwesome::UnicodeToUtf8(a_icon);
		FontAwesome::PushSolid();
		TextColored(gTheme.accent, "%s", icon.c_str());
		FontAwesome::Pop();
		SameLine();
		TextColored(gTheme.accent, "%s", a_text);
		Separator();
	}

	// a quiet line of explanation under a header
	inline void Note(const char* a_text)
	{
		using namespace ImGuiMCP;
		PushTextWrapPos(0.0f);
		TextColored(kMuted, "%s", a_text);
		PopTextWrapPos();
	}

	// a line the player must see (a settings file that could not be read): wrapped, in the warning red
	inline void Warning(const char* a_text)
	{
		using namespace ImGuiMCP;
		PushTextWrapPos(0.0f);
		TextColored(kBad, "%s", a_text);
		PopTextWrapPos();
	}

	// the item just drawn is hovered and its tooltip opened: igBeginItemTooltip where the SKSE Menu Framework has it (an older one has
	// not, and the header calls what it looks up without a check - asked once), else the hover and the plain tooltip it is made of.
	// Close it with EndTooltip
	inline bool BeginItemTip()
	{
		using namespace ImGuiMCP;
		static const auto itemTooltip = GetMenuFrameworkFunction<bool (*)()>("igBeginItemTooltip");
		return itemTooltip ? itemTooltip() : (IsItemHovered() && BeginTooltip());
	}

	// a one-line hover tooltip on the item just drawn (SetItemTooltip's job, through BeginItemTip, so an older framework is no crash)
	inline void ItemTip(const char* a_text)
	{
		using namespace ImGuiMCP;
		if (BeginItemTip()) {
			TextUnformatted(a_text);
			EndTooltip();
		}
	}

	// a hover tooltip on the item just drawn, wrapped to a readable width so a long one never runs past the screen
	inline void Tip(const char* a_text)
	{
		using namespace ImGuiMCP;
		if (BeginItemTip()) {
			PushTextWrapPos(GetFontSize() * 30.0f);
			TextUnformatted(a_text);
			PopTextWrapPos();
			EndTooltip();
		}
	}

	// a small round dot and a label: on (accent) or off (muted)
	inline void Status(bool a_on, const char* a_text)
	{
		using namespace ImGuiMCP;
		const auto  pos = GetCursorScreenPos();
		const float h = GetTextLineHeight();
		ImDrawListManager::AddCircleFilled(GetWindowDrawList(), ImVec2(pos.x + h * 0.5f, pos.y + h * 0.5f), h * 0.3f,
			a_on ? U32(kGood) : U32(kMuted, 0.6f), 12);
		Dummy(ImVec2(h, h));
		SameLine();
		TextColored(a_on ? ImVec4(0.9f, 0.9f, 0.92f, 1.0f) : kMuted, "%s", a_text);
	}

	// the full spectrum as a bar: click or drag picks the hue at full color; true when the mouse is let go
	inline bool SpectrumBar(const char* a_id, float a_rgb[3])
	{
		using namespace ImGuiMCP;
		const auto pos = GetCursorScreenPos();
		// the row's own width: drawing, the click area and the hue all use it, so no hue is cut off; a row with no room draws none
		const float w = GetContentRegionAvail().x, h = 16.0f;
		// the bars being dragged, by their ImGui id (render thread only; every row's bar is "##spectrum" under its own PushID): one
		// whose row loses its room mid-drag still reports the edit, once
		static std::vector<ImGuiID> dragging;
		const ImGuiID               id = GetID(a_id);
		const auto                  held = std::ranges::find(dragging, id);
		if (!(w >= 1.0f)) {
			if (held != dragging.end()) {
				dragging.erase(held);
				return true;
			}
			return false;
		}
		auto*           dl = GetWindowDrawList();
		constexpr ImU32 kStops[] = { IM_COL32(255, 0, 0, 255), IM_COL32(255, 255, 0, 255), IM_COL32(0, 255, 0, 255),
			IM_COL32(0, 255, 255, 255), IM_COL32(0, 0, 255, 255), IM_COL32(255, 0, 255, 255), IM_COL32(255, 0, 0, 255) };
		for (int i = 0; i < 6; ++i) {
			const float x0 = pos.x + w * i / 6.0f, x1 = pos.x + w * (i + 1) / 6.0f;
			ImDrawListManager::AddRectFilledMultiColor(dl, ImVec2(x0, pos.y), ImVec2(x1, pos.y + h), kStops[i], kStops[i + 1], kStops[i + 1], kStops[i]);
		}
		ImDrawListManager::AddRect(dl, pos, ImVec2(pos.x + w, pos.y + h), IM_COL32(0, 0, 0, 160), 3.0f, 0, 1.0f);
		InvisibleButton(a_id, ImVec2(w, h));
		if (IsItemActive()) {
			const float t = std::clamp((GetMousePos().x - pos.x) / w, 0.0f, 0.9999f);
			ColorConvertHSVtoRGB(t, 1.0f, 1.0f, &a_rgb[0], &a_rgb[1], &a_rgb[2]);
			if (held == dragging.end()) {
				dragging.push_back(id);
			}
		}
		const bool done = IsItemDeactivated();
		if (done) {
			std::erase(dragging, id);
		}
		return done;
	}

	struct Swatch
	{
		const char* name;
		float       rgb[3];
	};

	// a color row: the picker (hex, hue bar), optional quick picks, the spectrum bar. a_rgb changes while dragging;
	// true once an edit is finished (picker let go, a quick pick, the bar let go) - save and apply then.
	inline bool ColorRow(const char* a_id, float a_rgb[3], std::span<const Swatch> a_quick = {})
	{
		using namespace ImGuiMCP;
		PushID(a_id);
		bool done = false;
		SetNextItemWidth(220.0f);
		ColorEdit3("##pick", a_rgb, ImGuiColorEditFlags_DisplayHex | ImGuiColorEditFlags_PickerHueBar | ImGuiColorEditFlags_NoAlpha);
		done |= IsItemDeactivatedAfterEdit();
		for (const auto& q : a_quick) {
			SameLine();
			if (ColorButton(q.name, ImVec4(q.rgb[0], q.rgb[1], q.rgb[2], 1.0f), ImGuiColorEditFlags_NoAlpha, ImVec2(20.0f, 20.0f))) {
				std::copy_n(q.rgb, 3, a_rgb);
				done = true;
			}
			ItemTip(q.name);
		}
		done |= SpectrumBar("##spectrum", a_rgb);
		PopID();
		return done;
	}
}
