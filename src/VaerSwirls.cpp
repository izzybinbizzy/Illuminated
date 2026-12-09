// Illuminated - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// Pass 7: VAER Reborn's weapon swirls, when the VAER Reborn setting is on and VAEReborn.esp is loaded.
//
//  a. BRIGHTER STRANDS. The swirling particle strands VAER hangs on enchanted weapons are drawn four times brighter
//     (never bigger): this download carries VAER's own 36 swirl meshes with only their emissive multiplier raised,
//     under meshes\Illuminated\VAER\L3s\ so they replace nothing on disk. Each of VAER's art objects that names one
//     of those meshes is pointed at our copy - a copy that is not on disk is left alone.
//  b. VAER'S OWN EFFECTS PUT BACK (ReLight's fix ported). A plugin loaded after
//     VAEReborn.esp that edits the same vanilla effect (Thaumaturgy, Artificer, ...) carries the effect's old art, so VAER's
//     swirl is lost - 21 of VAER's 46 in his game, measured. Each gets VAER's Enchant Art and Enchant Shader back
//     (gen.VAER_VANILLA_FORMS, read off VAEReborn.esp). And two of VAER's shaders (Stendarr's Hammer, Dawnfang's Bloodthirst)
//     name their fill texture "....dds.dds", a file that does not exist, so they draw nothing: such a name is pointed at
//     the real file.
//  c. THAUMATURGY'S OWN COPIES. Thaumaturgy points the Fear, Paralyze, Turn Undead, Banish, Silent Moons and second
//     Absorb enchantments at new magic effects of its own, and VAER only dresses the vanilla ones, so those weapons
//     had no swirl. Each copy is given the enchant art and enchant shader VAER made for the vanilla effect. Only
//     when Thaumaturgy.esp is loaded too.
//
// Read when the game loads: changing the setting takes effect the next time the game starts. (The 54 light rows of
// `Weapons - VAER Reborn.json` carry the same setting in their conditions and follow it at once - only this pass waits.)
// The two tables below are gen.VAER_SWIRL_FORMS and gen.VAER_VANILLA_FORMS (RELight - Spell Addon carries the same rows),
// kept true by `lagen.py latables` (preflight): a change goes into gen.py, then `latables --write`.

#include "Plugin.h"

#include <algorithm>
#include <array>
#include <optional>
#include <span>

namespace Plugin
{
	namespace
	{
		constexpr std::string_view kVaerSetting = "IlluminatedVAERReborn";
		constexpr std::string_view kVaerPlugin = "VAEReborn.esp";
		constexpr std::string_view kVaerMeshes = "magic\\l3s\\";
		constexpr std::string_view kOurMeshes = "Illuminated\\VAER\\L3s\\";

		struct SwirlCopy
		{
			std::string_view effectPlugin;
			RE::FormID       effect;
			std::string_view artPlugin;
			RE::FormID       art;
			std::string_view shaderPlugin;
			RE::FormID       shader;
			std::string_view name;
		};

		constexpr SwirlCopy kSwirlCopies[] = {
			{ "Thaumaturgy.esp", 0x1904A2, "VAEReborn.esp", 0x000807, "VAEReborn.esp", 0x00082C, "MAG_EnchFearFFContact" },
			{ "Thaumaturgy.esp", 0x1904A0, "VAEReborn.esp", 0x00080B, "VAEReborn.esp", 0x000823, "MAG_EnchParalyzeFFContact" },
			{ "Thaumaturgy.esp", 0x1904A3, "VAEReborn.esp", 0x00080E, "VAEReborn.esp", 0x00082F, "MAG_EnchTurnUndeadFFContact01" },
			{ "Thaumaturgy.esp", 0x30C4C4, "VAEReborn.esp", 0x00080E, "VAEReborn.esp", 0x00082F, "MAG_EnchTurnUndeadFFContact02" },
			{ "Thaumaturgy.esp", 0x30C4C5, "VAEReborn.esp", 0x00080E, "VAEReborn.esp", 0x00082F, "MAG_EnchTurnUndeadFFContact03" },
			{ "Thaumaturgy.esp", 0x1904A4, "VAEReborn.esp", 0x000803, "VAEReborn.esp", 0x000827, "MAG_EnchBanishFFContact01" },
			{ "Thaumaturgy.esp", 0x3115CA, "VAEReborn.esp", 0x00080A, "VAEReborn.esp", 0x000826, "MAG_EnchSilentMoonsEnchFFContact02" },
			{ "Thaumaturgy.esp", 0x427D9E, "VAEReborn.esp", 0x000801, "VAEReborn.esp", 0x00082A, "MAG_EnchAbsorbMagickaFFContact02" },
			{ "Thaumaturgy.esp", 0x42CEA1, "VAEReborn.esp", 0x000802, "VAEReborn.esp", 0x000826, "MAG_EnchAbsorbStaminaFFContact02" },
		};

		// an empty art plugin: VAER leaves that effect's art alone and sets only the shader
		constexpr SwirlCopy kVaerOwn[] = {
			{ "Skyrim.esm", 0x0F23F9, "VAEReborn.esp", 0x000817, "VAEReborn.esp", 0x000848, "C06BladeOfYsgramorEnchEffect" },
			{ "ccbgssse004-ruinsedge.esl", 0x000802, "VAEReborn.esp", 0x000833, "VAEReborn.esp", 0x00083C, "ccBGSSSE004_BowBaseEffect" },
			{ "ccbgssse006-stendarshammer.esl", 0x000808, "VAEReborn.esp", 0x000834, "VAEReborn.esp", 0x00083D, "ccBGSSSE006_EnchDamageFFContact" },
			{ "ccbgssse007-chrysamere.esl", 0x000801, "VAEReborn.esp", 0x000835, "VAEReborn.esp", 0x00083E, "ccBGSSSE007_Chrysamere_Effect" },
			{ "ccbgssse013-dawnfang.esl", 0x000D18, "VAEReborn.esp", 0x000836, "VAEReborn.esp", 0x00083F, "ccBGSSSE013_EnchBloodthirst" },
			{ "ccbgssse013-dawnfang.esl", 0x000803, "VAEReborn.esp", 0x000837, "VAEReborn.esp", 0x000840, "ccBGSSSE013_EnchDawnfangDescriptionFX" },
			{ "ccbgssse013-dawnfang.esl", 0x000804, "VAEReborn.esp", 0x000837, "VAEReborn.esp", 0x000840, "ccBGSSSE013_EnchDawnfangKillIncrementFX" },
			{ "ccbgssse013-dawnfang.esl", 0x000819, "ccbgssse013-dawnfang.esl", 0x00080B, "VAEReborn.esp", 0x000840, "ccBGSSSE013_EnchFireDamageFFContact" },
			{ "ccbgssse013-dawnfang.esl", 0x00081A, "VAEReborn.esp", 0x000837, "VAEReborn.esp", 0x000840, "ccBGSSSE013_EnchFrostDamageFFContact" },
			{ "ccbgssse016-umbra.esm", 0x00C831, "VAEReborn.esp", 0x000838, "VAEReborn.esp", 0x000841, "ccBGSSSE016_EnchAbsorbHealthFFContact_SoulTrapFX" },
			{ "ccbgssse020-graycowl.esl", 0x00086F, "VAEReborn.esp", 0x000839, "VAEReborn.esp", 0x000842, "ccBGSSSE020_EnchTurnUndeadFFContact" },
			{ "ccbgssse067-daedinv.esm", 0x17094E, "VAEReborn.esp", 0x00083A, "VAEReborn.esp", 0x000844, "ccBGSSSE067_EnchBanishFFContact" },
			{ "ccbgssse067-daedinv.esm", 0x175AC0, "VAEReborn.esp", 0x00083B, "VAEReborn.esp", 0x000843, "ccBGSSSE067_EnchFireDamageFFContact_NoShader" },
			{ "Skyrim.esm", 0x106617, "VAEReborn.esp", 0x000814, "Skyrim.esm", 0x10A043, "ChillrendEnchFrostDamageFFContact" },
			{ "Skyrim.esm", 0x106616, "VAEReborn.esp", 0x000814, "Skyrim.esm", 0x10A043, "ChillrendParalysisFFContact" },
			{ "Skyrim.esm", 0x091AE5, "VAEReborn.esp", 0x00081A, "VAEReborn.esp", 0x00082E, "DA07MehrunesRazorMagicEffect" },
			{ "Skyrim.esm", 0x10FAF1, "VAEReborn.esp", 0x000811, "VAEReborn.esp", 0x000828, "DA08EnchAbsorbHealthFFContact" },
			{ "Skyrim.esm", 0x0FEE38, "", 0x000000, "VAEReborn.esp", 0x00084B, "DA09EncDawnbreakeScriptEffect" },
			{ "Skyrim.esm", 0x0FEFBC, "", 0x000000, "VAEReborn.esp", 0x00084B, "DA09EnchDawnbreakerEnchFireDamageFFContact" },
			{ "Dawnguard.esm", 0x016696, "VAEReborn.esp", 0x00080C, "VAEReborn.esp", 0x00082D, "DLC1DawnguardRuneAxeDamageEffect" },
			{ "Dawnguard.esm", 0x016695, "VAEReborn.esp", 0x00080C, "VAEReborn.esp", 0x00082D, "DLC1DawnguardRuneAxeIncrementKills" },
			{ "Dawnguard.esm", 0x006924, "VAEReborn.esp", 0x00080C, "VAEReborn.esp", 0x00082D, "DLC1DawnguardRuneVisualsEffect" },
			{ "Dawnguard.esm", 0x015719, "VAEReborn.esp", 0x00080C, "VAEReborn.esp", 0x00082D, "DLC1EnchSunDamage" },
			{ "Dawnguard.esm", 0x01571B, "VAEReborn.esp", 0x00080C, "VAEReborn.esp", 0x00082D, "DLC1EnchSunDamageUndead" },
			{ "Dawnguard.esm", 0x014557, "VAEReborn.esp", 0x00080C, "VAEReborn.esp", 0x00082D, "DLC1RuneHammerVisualEffect" },
			{ "Dragonborn.esm", 0x03570C, "VAEReborn.esp", 0x000804, "VAEReborn.esp", 0x00082B, "DLC2EnchAbsorbHealthFFContact50" },
			{ "Dragonborn.esm", 0x03570E, "VAEReborn.esp", 0x000804, "VAEReborn.esp", 0x00082B, "DLC2EnchAbsorbMagickaFFContact50" },
			{ "Dragonborn.esm", 0x03570F, "VAEReborn.esp", 0x000804, "VAEReborn.esp", 0x00082B, "DLC2EnchAbsorbStaminaFFContact50" },
			{ "Dragonborn.esm", 0x02C46B, "VAEReborn.esp", 0x000804, "VAEReborn.esp", 0x00082B, "DLC2EnchFireDamageFFContact50" },
			{ "Dragonborn.esm", 0x02C46D, "VAEReborn.esp", 0x000804, "VAEReborn.esp", 0x00082B, "DLC2EnchFrostDamageFFContact50" },
			{ "Dragonborn.esm", 0x02C46C, "VAEReborn.esp", 0x000804, "VAEReborn.esp", 0x00082B, "DLC2EnchShockDamageFFContact50" },
			{ "Skyrim.esm", 0x03B0B1, "VAEReborn.esp", 0x00080A, "VAEReborn.esp", 0x000826, "dunSilentMoonsEnchFFContact" },
			{ "Skyrim.esm", 0x0AA155, "VAEReborn.esp", 0x000800, "VAEReborn.esp", 0x000828, "EnchAbsorbHealthFFContact" },
			{ "Skyrim.esm", 0x0AA156, "VAEReborn.esp", 0x000801, "VAEReborn.esp", 0x00082A, "EnchAbsorbMagickaFFContact" },
			{ "Skyrim.esm", 0x0AA157, "VAEReborn.esp", 0x000802, "VAEReborn.esp", 0x000826, "EnchAbsorbStaminaFFContact" },
			{ "Skyrim.esm", 0x0ACBB5, "VAEReborn.esp", 0x000803, "VAEReborn.esp", 0x000827, "EnchBanishFFContact" },
			{ "Skyrim.esm", 0x04605A, "VAEReborn.esp", 0x000808, "VAEReborn.esp", 0x000824, "EnchFireDamageFFContact" },
			{ "Skyrim.esm", 0x04605B, "VAEReborn.esp", 0x000809, "VAEReborn.esp", 0x000825, "EnchFrostDamageFFContact" },
			{ "Skyrim.esm", 0x05B451, "VAEReborn.esp", 0x000807, "VAEReborn.esp", 0x00082C, "EnchInfluenceConfDownFFContactLow" },
			{ "Skyrim.esm", 0x05B44F, "VAEReborn.esp", 0x000805, "VAEReborn.esp", 0x000830, "EnchMagickaDamageFFContact" },
			{ "Skyrim.esm", 0x0ACBB6, "VAEReborn.esp", 0x00080B, "VAEReborn.esp", 0x000823, "EnchParalysisFFContact" },
			{ "Skyrim.esm", 0x04605C, "VAEReborn.esp", 0x00080D, "VAEReborn.esp", 0x000829, "EnchShockDamageFFContact" },
			{ "Skyrim.esm", 0x05B452, "VAEReborn.esp", 0x00080F, "VAEReborn.esp", 0x00082E, "EnchSoulTrapFFContact" },
			{ "Skyrim.esm", 0x05B450, "VAEReborn.esp", 0x000806, "VAEReborn.esp", 0x000831, "EnchStaminaDamageFFContact" },
			{ "Skyrim.esm", 0x05B46B, "VAEReborn.esp", 0x00080E, "VAEReborn.esp", 0x00082F, "EnchTurnUndeadFFContact" },
			{ "Skyrim.esm", 0x0F1AC2, "VAEReborn.esp", 0x000810, "VAEReborn.esp", 0x000829, "MQ203DragonDamageFFContact" },
		};

		// VAER's swirl art objects pointed at our brighter copy and its emissive relative to VAER's own mesh (4); a swirl with no copy
		// of ours is left as VAER made it. Written at data load, read only after
		std::unordered_map<const RE::BGSArtObject*, float> gSwirlArts;
		constexpr std::string_view                         kSwirlSetting = "IlluminatedVAERSwirls";

		// a swirl's copy gets materials of its own with the emissive at the Swirls slider (percent of VAER's own); the cached model
		// and the other copies are never written. On the thread that makes the copy; only that thread holds it yet
		void ScaleSwirl(RE::NiAVObject* a_root, float a_base)
		{
			const float factor = static_cast<float>(SettingValue(kSwirlSetting, 400)) / (100.0f * a_base);
			if (std::abs(factor - 1.0f) < 0.001f) {
				return;
			}
			RE::BSVisit::TraverseScenegraphGeometries(a_root, [factor](RE::BSGeometry* a_geometry) {
				auto* raw = a_geometry ? a_geometry->GetGeometryRuntimeData().shaderProperty.get() : nullptr;
				// a property the cached model or another copy still holds is left alone: a new material on it would compound with every copy
				if (raw && raw->GetRefCount() != 1) {
					static std::atomic<bool> said{ false };
					if (!said.exchange(true)) {
						SKSE::log::info("VAER: a swirl copy shares its shader property ({} holders); it keeps VAE Reborn's emissive", raw->GetRefCount());
					}
				}
				auto* prop = raw && raw->GetRefCount() == 1 ? netimmerse_cast<RE::BSEffectShaderProperty*>(raw) : nullptr;
				auto* mat = prop ? static_cast<RE::BSEffectShaderMaterial*>(prop->GetMaterial()) : nullptr;
				auto* fresh = mat ? static_cast<RE::BSEffectShaderMaterial*>(mat->Create()) : nullptr;
				if (fresh) {
					fresh->CopyMembers(mat);
					fresh->baseColorScale = mat->baseColorScale * factor;
					prop->SetMaterial(fresh, true);
					if (prop->GetMaterial() != fresh) {
						fresh->~BSEffectShaderMaterial();
						RE::free(fresh);
					}
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
		}

		// every art object's model is copied through this call; only VAER's swirls are touched, after one lookup
		struct SwirlCopy3D
		{
			static RE::NiAVObject* thunk(RE::BGSArtObject* a_self, RE::TESObjectREFR* a_ref, std::uintptr_t a_arg)
			{
				auto* copy = func(a_self, a_ref, a_arg);
				if (copy) {
					if (const auto it = gSwirlArts.find(a_self); it != gSwirlArts.end()) {
						LightKit::Guarded("VAER swirl copy", [copy, base = it->second]() { ScaleSwirl(copy, base); });
					}
				}
				return copy;
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		void BrighterStrands()
		{
			std::size_t pointed = 0, absent = 0;
			auto*       dh = RE::TESDataHandler::GetSingleton();
			if (!dh) {
				return;
			}
			for (auto* art : dh->GetFormArray<RE::BGSArtObject>()) {
				if (!art) {
					continue;
				}
				const auto* file = art->GetFile(0);
				if (!file || Lower(std::string(file->GetFilename())) != Lower(std::string(kVaerPlugin))) {
					continue;
				}
				const std::string model = art->GetModel() ? art->GetModel() : "";
				const std::string low = Lower(model);
				if (low.rfind(kVaerMeshes, 0) != 0) {
					continue;
				}
				const std::string ours = std::string(kOurMeshes) + model.substr(kVaerMeshes.size());
				// through the game's own loader, so a copy packed into an archive counts too
				if (RE::BSResourceNiBinaryStream stream{ "meshes\\" + ours }; !stream.good()) {
					++absent;
					continue;
				}
				art->SetModel(ours.c_str());
				const char* back = art->GetModel();
				if (back && Lower(back) == Lower(ours)) {
					++pointed;
					gSwirlArts[art] = 4.0f;
				} else {
					SKSE::log::warn("[VAER] {:08X} did not take {}", art->GetFormID(), ours);
				}
			}
			SKSE::log::info("VAER strands: {} swirl art object(s) now use the brighter meshes, {} without our copy left alone",
				pointed, absent);
		}

		// A patch a tool writes (Synthesis, Mator Smash, Wrye Bash, xEdit's merged patch) lists every plugin before it as a
		// master, VAER's too, without knowing VAER: its change is the winning plugin's carried forward, never one made for VAER
		[[nodiscard]] bool GeneratedPatch(std::string_view a_file)
		{
			const auto low = Lower(a_file);
			return low == "synthesis.esp" || low == "smashed patch.esp" || low.starts_with("bashed patch") || low == "merged patch.esp";
		}

		struct Visuals
		{
			RE::FormID shader{ 0 };
			RE::FormID art{ 0 };

			bool operator==(const Visuals&) const = default;
		};

		// the effect's enchant shader and enchant art as one plugin file writes them (its DATA: the shader at 36, the art at
		// 116 - read back off VAEReborn.esp's records against VAER_VANILLA_FORMS), read through the game's own file calls at
		// data load, as No Grass In Objects NG and Protean read a record the game does not keep (GPL-3.0, method only)
		[[nodiscard]] std::optional<Visuals> VisualsIn(RE::TESFile* a_file, RE::EffectSetting* a_effect)
		{
			constexpr std::uint32_t kData = 'D' | 'A' << 8 | 'T' << 16 | 'A' << 24;
			if (!a_file || !a_file->OpenTES(RE::NiFile::OpenMode::kReadOnly, false)) {
				return std::nullopt;
			}
			std::optional<Visuals> out;
			if (a_file->SeekForm(a_effect)) {
				while (a_file->SeekNextSubrecord()) {
					if (a_file->GetCurrentSubRecordType() != kData) {
						continue;
					}
					std::array<std::uint32_t, 38> data{};
					const auto                    size = (std::min)(a_file->GetCurrentSubRecordSize(), static_cast<std::uint32_t>(sizeof(data)));
					if (size >= 120 && a_file->ReadData(data.data(), size)) {
						const auto runtime = [a_file](std::uint32_t a_raw) { return a_raw ? a_file->GetRuntimeFormID(a_raw) : 0; };
						out = Visuals{ runtime(data[36 / 4]), runtime(data[116 / 4]) };
					}
					break;
				}
			}
			a_file->CloseTES(false);
			return out;
		}

		// The plugin that changed this effect last, when it knows VAER (VAEReborn.esp is one of its masters) and set the effect's
		// look itself - its change is deliberate and stays. Measured (his Precision magic trails report): VAER's own Vibrant Weapons
		// patch (VAER_EAE.esp) takes the swirl off six fire / frost / shock effects and gives them the vanilla shader so Enchantment
		// Art Extender dresses the weapon, and this pass was putting VAER's swirl back over it.
		// A generated patch that won only carries an earlier plugin's change forward, so the judge is the newest plugin before it
		// that is not one (RELight 2.2's code review: VAER_EAE.esp's change carried by Synthesis.esp is still VAER's own patch's).
		// One that kept the shader and art of the plugin before it changed something else: the look is that plugin's, judged the same way; a
		// record that cannot be read counts as set on purpose.
		[[nodiscard]] const RE::TESFile* VaerAwareChange(RE::EffectSetting* a_effect)
		{
			const auto* files = a_effect ? a_effect->sourceFiles.array : nullptr;
			if (!files) {
				return nullptr;
			}
			for (auto n = files->size(); n-- > 0;) {
				auto* last = (*files)[n];
				if (!last || GeneratedPatch(last->fileName)) {
					continue;
				}
				if (_stricmp(last->fileName, kVaerPlugin.data()) == 0) {
					return nullptr;
				}
				const bool knowsVaer = std::ranges::any_of(std::span(last->masterPtrs, last->masterPtrs ? last->masterCount : 0),
					[](const RE::TESFile* a_master) { return a_master && _stricmp(a_master->fileName, kVaerPlugin.data()) == 0; });
				if (!knowsVaer) {
					return nullptr;
				}
				if (auto* before = n > 0 ? (*files)[n - 1] : nullptr) {
					const auto mine = VisualsIn(last, a_effect);
					if (mine && mine == VisualsIn(before, a_effect)) {
						SKSE::log::info("[VAER] {:08X}: {} keeps the enchant art and shader {} gave it", a_effect->GetFormID(),
							last->fileName, before->fileName);
						continue;
					}
				}
				return last;
			}
			return nullptr;
		}

		void VaerOwnBack()
		{
			// a plugin that is not loaded (a Creation Club file the player does not have) is simply skipped
			std::size_t back = 0, already = 0, absent = 0, patched = 0;
			auto*       dh = RE::TESDataHandler::GetSingleton();
			if (!dh) {
				return;
			}
			for (const auto& c : kVaerOwn) {
				auto* effect = dh->LookupForm<RE::EffectSetting>(c.effect, c.effectPlugin);
				auto* art = c.artPlugin.empty() ? nullptr : dh->LookupForm<RE::BGSArtObject>(c.art, c.artPlugin);
				auto* shader = dh->LookupForm<RE::TESEffectShader>(c.shader, c.shaderPlugin);
				if (!effect || (!c.artPlugin.empty() && !art) || !shader) {
					++absent;
					continue;
				}
				if ((c.artPlugin.empty() || effect->data.enchantEffectArt == art) && effect->data.enchantShader == shader) {
					++already;
					continue;
				}
				if (const auto* patch = VaerAwareChange(effect)) {
					++patched;
					SKSE::log::info("[VAER] {} was changed by {}, a patch made for VAER: left as it set it", c.name, patch->fileName);
					continue;
				}
				if (!c.artPlugin.empty()) {
					effect->data.enchantEffectArt = art;
				}
				effect->data.enchantShader = shader;
				++back;
				SKSE::log::info("[VAER] {} had lost VAER's swirl; given back", c.name);
			}
			SKSE::log::info(
				"VAER: {} of VAER's effect(s) given their swirl back, {} still had it, {} left to a VAER patch, {} not in this "
				"load order",
				back, already, patched, absent);
			std::size_t typos = 0;
			for (const auto& c : kVaerOwn) {
				auto*             shader = dh->LookupForm<RE::TESEffectShader>(c.shader, c.shaderPlugin);
				const char*       tex = shader ? shader->fillTexture.textureName.c_str() : nullptr;
				const std::size_t len = tex ? std::strlen(tex) : 0;
				if (len > 8 && _stricmp(tex + len - 8, ".dds.dds") == 0) {
					const std::string fixed(tex, len - 4);
					SKSE::log::info("[VAER] {}: shader texture {} -> {}", c.name, tex, fixed);
					shader->fillTexture.textureName = fixed;
					++typos;
				}
			}
			SKSE::log::info("VAER: {} shader texture name(s) ending .dds.dds fixed", typos);
		}

		void ThaumaturgyCopies()
		{
			std::size_t set = 0, missing = 0, kept = 0;
			auto*       dh = RE::TESDataHandler::GetSingleton();
			if (!dh) {
				return;
			}
			for (const auto& c : kSwirlCopies) {
				auto* effect = dh->LookupForm<RE::EffectSetting>(c.effect, c.effectPlugin);
				auto* art = dh->LookupForm<RE::BGSArtObject>(c.art, c.artPlugin);
				auto* shader = dh->LookupForm<RE::TESEffectShader>(c.shader, c.shaderPlugin);
				if (!effect || !art || !shader) {
					++missing;
					SKSE::log::warn("[VAER] {}: a form is not in this load order (effect {}, art {}, shader {})", c.name,
						effect != nullptr, art != nullptr, shader != nullptr);
					continue;
				}
				// a plugin that masters VAER (and so Thaumaturgy, whose record it changes) set this one on purpose, as VaerOwnBack keeps
				if (const auto* patch = VaerAwareChange(effect)) {
					++kept;
					SKSE::log::info("[VAER] {} was changed by {}, a patch made for VAER: left as it set it", c.name, patch->fileName);
					continue;
				}
				effect->data.enchantEffectArt = art;
				effect->data.enchantShader = shader;
				++set;
				SKSE::log::info("[VAER] {} now wears VAER's swirl {:08X} and shader {:08X}", c.name, art->GetFormID(), shader->GetFormID());
			}
			SKSE::log::info("VAER on Thaumaturgy: {} of {} effect(s) given VAER's swirl, {} left to a VAER patch, {} not found", set,
				std::size(kSwirlCopies), kept, missing);
		}
	}

	void VaerSwirls()
	{
		// loaded, not merely present (PluginLoaded asks for loaded plugins only)
		if (!PluginLoaded(kVaerPlugin)) {
			SKSE::log::info("VAER: {} is not loaded; nothing to do", kVaerPlugin);
			return;
		}
		if (SettingValue(kVaerSetting, 0) == 0) {
			SKSE::log::info("VAER: the VAER Reborn setting is off; VAER's swirls are left as VAER made them");
			return;
		}
		BrighterStrands();
		if (!gSwirlArts.empty()) {
			REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_BGSArtObject[0] };
			SwirlCopy3D::func = vtbl.write_vfunc(0x40, SwirlCopy3D::thunk);  // BGSArtObject::Clone3D
			SKSE::log::info("VAER: {} swirl art object(s) follow the Swirls slider ({}%)", gSwirlArts.size(), SettingValue(kSwirlSetting, 400));
		}
		VaerOwnBack();
		if (PluginLoaded("Thaumaturgy.esp")) {
			ThaumaturgyCopies();
		} else {
			SKSE::log::info("VAER: Thaumaturgy.esp is not loaded; no copies to dress");
		}
	}
}
