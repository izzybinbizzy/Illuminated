// Illuminated - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// The game's own light records, lit by Illuminated: the route on Vanilla and ENB, and on Community Shaders when Light Placer
// is not loaded (DecideRecordRoute). Vanilla is the main route; ENB and Light Placer are the optional ones.
//
// The game already gives a spell its lights through four record slots: a magic effect's casting light (the hand while
// the spell is readied and cast), a projectile's light, an explosion's light and a hazard's light. The engine makes,
// moves, culls and removes those lights itself, on every renderer and in VR, and nothing of ours runs while the game
// plays. So without Light Placer, each model the configs light gives the record that shows it a light of its own, made
// here in memory from the config row:
//   the light copy the row names (LightCopies.cpp: drawn plain off Community Shaders, the sliders on it),
//   in the row's color,
//   at the steady share of the row's fade controller, if it has one: a flicker's mean, a flash's mean over the time it
// runs (the game fades an explosion's light out by itself: ~1.0 -> 0 over ~3 s, measured).
// A flicker is played by us: the game does not move a casting light by its record's flicker flags (measured
//   - Pulse / Flicker + amplitude set on the record: the hands read one fade in 380 samples, while every placed lamp round
//   her moved). So a flicker row's keys stay with its record light, and right after each caster's update (LightCopies.cpp's
//   one wrapper) the caster's own hand light takes the fade those keys give now, x the record's fade (the sliders) / the
// mean. The keyframe maths is
//   Truman's (RE::Light's controller.h, GPL-3.0; his permission for RELight's code, credited), each light starting at its
//   own place in the loop as RE::Light's random start does. Nothing walks the scene: each caster writes the one light it
//   holds, on the thread the game updates it on. Not in VR (the caster's layout there is not proven; VR is never played here).
// The color: the row's own, on Vanilla through VanillaLook. No pick draws it paler or deeper.
// On Community Shaders a record light of an inverse-square row is flagged as one, with its cutoff in the falloff field and
// its size in the field of view - what Community Shaders reads off a record (LightKit.h), as pass 0's lights are.
// A model with several rows takes the strongest one whose settings hold now: a record has ONE light. Passes 1 and 2
// (CastingLights.cpp, EffectLights.cpp) point the records at these lights instead of taking the game's light off, and
// give one to the records that had none. A row that names a light other than one of our copies (CS Light's own configs)
// is not used here; those models keep the game's light.
//
// The lights are made once, at data load, and never reach a save: magic effects, projectiles, explosions and hazards
// are base records the game does not write to a save, and they point at these lights only in memory.

#include "FireColors.h"
#include "Plugin.h"

#include <atomic>
#include <unordered_map>

namespace Plugin
{
	namespace
	{
		// a flicker row's keys, played on the record light's live lights (the hands)
		struct Flicker
		{
			std::vector<std::pair<float, float>> keys;  // time, fade - sorted, at least two, a loop longer than 0
			std::uint8_t                         interpolation{ 1 };
			float                                start{ 0.0f }, duration{ 0.0f }, mean{ 1.0f };

			// the fade the keys give at a_time into the loop (LightMath.h's KeyAt: Truman's KeyframeSequence maths)
			[[nodiscard]] float At(double a_time) const
			{
				return LightKit::KeyAt(keys, interpolation, start + static_cast<float>(std::fmod((std::max)(a_time, 0.0), static_cast<double>(duration))));
			}
		};

		struct Choice
		{
			std::vector<std::vector<Clause>> test;  // the settings it waits on
			RE::TESObjectLIGH*               light{ nullptr };
			float                            strength{ 0.0f };  // Strength(), to put the strongest first
			std::optional<RE::NiPoint3>      at;                // the row's measured point
		};

		// written once at data load, read on the main thread after it
		const char*                                             gWhy = "not decided yet";  // why the route is what it is (DecideRecordRoute)
		std::unordered_map<std::string, std::vector<Choice>>    gChoices;                  // model -> its record lights, strongest first
		std::size_t                                             gMade = 0, gRows = 0, gNotOurs = 0, gMissing = 0, gFailed = 0;
		double                                                  gMs = 0.0;
		std::unordered_map<const RE::TESObjectLIGH*, Flicker>   gFlickerOf;   // the record lights of flicker rows
		std::unordered_set<const RE::TESObjectLIGH*>            gOurRecords;  // every record light made here
		std::unordered_map<const RE::TESObjectLIGH*, RE::Color> gAsMade;      // a row's record light: its color before VanillaLook
		// seconds, read when a flickering light is written - nothing advances it. A double keeps its steps for years and needs no wrap
		[[nodiscard]] double FlickerClock()
		{
			static const auto start = std::chrono::steady_clock::now();
			return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
		}

		// the keys' signature, so two rows that flicker differently never share one record light
		[[nodiscard]] std::string KeysOf(const ConfigLight& a_row)
		{
			std::string out = std::to_string(a_row.interpolation);
			for (const auto& [t, v] : a_row.keys) {
				out += std::format(":{:.3f},{:.3f}", t, v);
			}
			return out;
		}

		// a light's own place in the loop, from its address (RE::Light starts each light at a random place)
		[[nodiscard]] float PhaseOf(const void* a_light, float a_duration)
		{
			const auto bits = std::hash<const void*>{}(a_light);
			return static_cast<float>(bits % 10007u) / 10007.0f * a_duration;
		}

		// every light record of ours a hand can wear: the record lights, the automatic ones, and every light copy
		// (pass 0's copies of the game's magic lights among them) - filled when the data load is done (RecordTablesReady)
		std::unordered_set<const RE::TESObjectLIGH*> gAllOurs;

		// a color pushed away from (a_k > 1) or toward (a_k < 1) its own grey; 1 leaves it as it is
		void Deepen(RE::Color& a_color, float a_k)
		{
			if (a_k == 1.0f) {
				return;
			}
			const float grey = (a_color.red + a_color.green + a_color.blue) / 3.0f;
			const auto  push = [&](std::uint8_t a_c) {
				return static_cast<std::uint8_t>(std::clamp(std::lround(grey + (a_c - grey) * a_k), 0L, 255L));
			};
			a_color.red = push(a_color.red);
			a_color.green = push(a_color.green);
			a_color.blue = push(a_color.blue);
		}

		struct HandRecord
		{
			const RE::TESObjectLIGH* record{ nullptr };
			bool                     matched{ false };  // the live light still wears its color
			const RE::TESObjectLIGH* wears{ nullptr };  // the light the spell's costliest effect wears now, ours or not
			bool                     known{ false };    // the hand's spell was found
		};

		// the light record a caster's hand light was made from: one of the hand's spell's effects' lights, matched by color.
		// on Vanilla an art pick and the sliders must reach a hand already lit: a setting that points the effect at ANOTHER record leaves the lit hand in the old
		// color, so nothing matched and the hand kept its old light until the spell was readied again; and a pass-0 copy was
		// never ours to follow. Now: a match by color among every record of ours; else the record the spell's costliest effect
		// wears NOW (unmatched - the hand takes that record's look).
		[[nodiscard]] HandRecord RecordOf(RE::ActorMagicCaster& a_caster, const RE::NiLight& a_light)
		{
			const auto source = a_caster.GetCastingSource();
			auto*      actor = a_caster.GetCasterAsActor();
			if (!actor || (source != RE::MagicSystem::CastingSource::kLeftHand && source != RE::MagicSystem::CastingSource::kRightHand)) {
				return {};
			}
			auto* spell = a_caster.currentSpell;
			if (!spell) {
				auto* equipped = actor->GetEquippedObject(source == RE::MagicSystem::CastingSource::kLeftHand);
				spell = equipped ? equipped->As<RE::MagicItem>() : nullptr;
			}
			if (!spell) {
				return {};
			}
			const auto& diffuse = a_light.GetLightRuntimeData().diffuse;
			const auto  same = [](float a_have, std::uint8_t a_want) { return std::abs(a_have * 255.0f - a_want) < 1.5f; };
			for (const auto* effect : spell->effects) {
				const auto* base = effect ? effect->baseEffect : nullptr;
				const auto* record = base ? base->data.light : nullptr;
				if (record && gAllOurs.contains(record) && same(diffuse.red, record->data.color.red) &&
					same(diffuse.green, record->data.color.green) && same(diffuse.blue, record->data.color.blue)) {
					return { record, true, record, true };
				}
			}
			const auto* top = spell->GetCostliestEffectItem();
			const auto* topBase = top ? top->baseEffect : nullptr;
			const auto* now = topBase ? topBase->data.light : nullptr;
			return { now && gAllOurs.contains(now) ? now : nullptr, false, now, true };
		}

		// the hand lights a record of ours dressed, by caster (under the turn): when a setting points the spell away from ours, the
		// lit hand takes what it wears now at once instead of keeping our look until the spell is readied again
		struct Dressed
		{
			const RE::NiLight* light{ nullptr };
			double             seen{ 0.0 };  // FlickerClock when its caster's update last dressed it
		};
		std::unordered_map<const RE::ActorMagicCaster*, Dressed> gDressed;
		std::atomic<std::size_t>                                 gDressedCount{ 0 };
		// a dressed hand is noted every update of its caster, so one not noted for this long is gone: only those are let go
		constexpr double kDressedGone = 5.0;

		// the record's reach on a lit hand (the game set it once, when the spell was readied)
		void TakeRadius(RE::NiLight& a_light, float a_radius)
		{
			auto& data = a_light.GetLightRuntimeData();
			if (a_radius <= 0.0f || data.radius.x == a_radius) {
				return;
			}
			data.radius = RE::NiPoint3{ a_radius, a_radius, data.radius.z };  // z is the light's size: the game's, kept
			if (auto* point = InverseSquare() ? nullptr : netimmerse_cast<RE::NiPointLight*>(&a_light)) {
				// the drawn reach too; the call writes the two words that are the ambient color off Community Shaders
				const auto ambient = LightKit::Isl::Read(point);
				point->SetLightAttenuation(a_radius);
				LightKit::Isl::Write(point, ambient);
			}
		}

		void NoteDressed(const RE::ActorMagicCaster& a_caster, const RE::NiLight& a_light)  // under the turn
		{
			const double now = FlickerClock();
			if (gDressed.size() > 256) {
				std::erase_if(gDressed, [now](const auto& a_entry) { return now - a_entry.second.seen > kDressedGone; });
			}
			gDressed[&a_caster] = { &a_light, now };
			gDressedCount.store(gDressed.size(), std::memory_order_relaxed);
		}

		// a hand we dressed whose spell no longer wears a light of ours: its own light's look, or dark when it wears none
		void LetGoOfHand(const RE::ActorMagicCaster& a_caster, RE::NiLight& a_light, const RE::TESObjectLIGH* a_wears)
		{
			if (gDressedCount.load(std::memory_order_relaxed) == 0) {
				return;
			}
			const auto turn = LightKit::Turn();
			const auto it = gDressed.find(&a_caster);
			if (it == gDressed.end() || it->second.light != &a_light) {
				return;
			}
			gDressed.erase(it);
			gDressedCount.store(gDressed.size(), std::memory_order_relaxed);
			auto& data = a_light.GetLightRuntimeData();
			if (!a_wears) {
				data.fade = 0.0f;
				return;
			}
			const auto& c = a_wears->data.color;
			data.diffuse = { c.red / 255.0f, c.green / 255.0f, c.blue / 255.0f };
			TakeRadius(a_light, static_cast<float>(a_wears->data.radius));
			data.fade = a_wears->fade;
		}

		[[nodiscard]] float Strength(const LightCopy& a_copy)
		{
			const auto radius = static_cast<float>(a_copy.startRadius);
			// an inverse-square record's peak goes by 1 / size^2
			const bool  isl = a_copy.form && (a_copy.form->data.flags.underlying() & LightKit::kRecordInverseSquare) != 0;
			const float size = isl ? (std::max)(LightKit::LightPlacerSize(a_copy.form->data.fov), 0.1f) : 1.0f;
			return a_copy.startFade * radius * radius / (size * size);
		}
	}

	namespace
	{
		// Light Placer's own console command (since 2.0); its handler reads none of the console's arguments. True when it ran
		[[nodiscard]] bool ReloadLightPlacer()
		{
			auto* command = RE::SCRIPT_FUNCTION::LocateConsoleCommand("ReloadLP");
			if (!command || !command->executeFunction) {
				return false;
			}
			double        result = 0.0;
			std::uint32_t offset = 0;
			command->executeFunction(nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, result, offset);
			return true;
		}
	}

	// On Vanilla and ENB Illuminated always lights
	// its own way, even when Light Placer is installed for another mod - Light Placer is the Community Shaders route only.
	// One download serves all three lightings and Light Placer reads every file under Data\LightPlacer when it loads, so our
	// configs stay where they are and every light row in them waits first on one more global, IlluminatedLightPlacerRoute
	// (lagen.py route_switch): 1 only here, on Community Shaders with Light Placer loaded; 0 everywhere else, so on Vanilla
	// and ENB Light Placer draws none of our lights and this route does the work.
	void DecideRecordRoute()
	{
		const bool lightPlacer = REX::W32::GetModuleHandleA("po3_LightPlacer.dll") != nullptr;
		const bool shaders = LightingFound() == Lighting::kShaders;
		// decided in a local and stored once: the effect and cell-animation hooks read it on game threads
		bool on = !lightPlacer || !shaders;
		gWhy = !lightPlacer ? "Light Placer is not loaded" :
		       !shaders     ? "the lighting is not Community Shaders" :
		                      "Community Shaders with Light Placer";
		// every Light Placer row waits on the route global: without it Light Placer draws none of ours, so this route lights them
		if (!SetLightPlacerRoute(!on) && !on) {
			on = true;
			gWhy = "the route global could not be made";
		}
		// Light Placer loaded before us read its configs before our lights and globals existed and dropped every row naming one;
		// they exist now, so its own ReloadLP reads them again. If it cannot, this route lights them (never dark)
		if (!on && LightPlacerReadFirst()) {
			if (ReloadLightPlacer()) {
				SKSE::log::info("record lights: Light Placer loaded before Illuminated, so its configs were read again (ReloadLP) now that Illuminated's lights exist");
			} else {
				on = true;
				gWhy = "Light Placer loaded before Illuminated and its ReloadLP could not be run";
				static_cast<void>(SetLightPlacerRoute(false));
			}
		}
		gRecordRouteOn.store(on, std::memory_order_relaxed);
		KeepConfigLights(on);
		if (on) {
			SKSE::log::info("record lights: {} ({}), so the configs light the game's own light records{}", gWhy,
				LightingName(LightingFound()), lightPlacer ? " - Light Placer, loaded for other mods, draws none of Illuminated's lights" : "");
		} else {
			SKSE::log::info("record lights: not used - {}: Light Placer lights the configs", gWhy);
		}
	}

	const char* RecordRouteWhy()
	{
		return gWhy;
	}

	void MakeRecordLights()
	{
		if (!RecordRoute()) {
			return;
		}
		const auto started = std::chrono::steady_clock::now();
		auto&      copies = LightCopies();
		// the copies the rows name, by editor ID (LightCopies() is not grown until the loop below is done)
		std::unordered_map<std::string, std::size_t> byId;
		for (std::size_t i = 0; i < copies.size(); ++i) {
			byId.emplace(Lower(copies[i].id), i);
		}
		std::unordered_map<std::string, std::size_t> made;  // copy + color + fade share -> index into `added`
		std::vector<LightCopy>                       added;
		for (const auto& [model, entries] : ConfigLights()) {
			std::vector<Choice> choices;
			for (const auto& entry : entries) {
				for (const auto& row : *entry) {
					++gRows;
					const auto it = byId.find(Lower(row.light));
					if (it == byId.end()) {
						++gNotOurs;
						continue;
					}
					const LightCopy& copy = copies[it->second];
					if (!copy.form) {
						++gMissing;  // its light is not in this load order (LightCopies.cpp logged it)
						continue;
					}
					// a fade controller's steady share of the fade the copy was made with
					const float share = row.controller && row.meanFade > 0.0f && copy.fade > 0.0f ? row.meanFade / copy.fade : 1.0f;
					const bool  flickers = row.controller && !row.flash && row.keys.size() > 1 && row.meanFade > 0.0f;
					// size counts only on the inverse-square records that take it, Linear on every record Light Limit Fix reads
					const bool isl = InverseSquare() && copy.startCutoff > 0.0f;
					const bool linear = row.linear && LightLimitFix();
					const auto key = std::format("{}|{}|{},{},{}|{}|{}|{:.3f}|{:.4f}|{}", copy.id, row.hasColor, row.r, row.g, row.b,
						row.portalStrict, linear, isl ? row.size : 0.0f, share, flickers ? KeysOf(row) : std::string());
					auto [slot, isNew] = made.try_emplace(key, added.size());
					if (isNew) {
						auto* light = CopyLight(copy.form);
						if (!light) {
							++gFailed;
							made.erase(slot);
							continue;
						}
						if (row.hasColor) {
							light->data.color.red = row.r;
							light->data.color.green = row.g;
							light->data.color.blue = row.b;
						}
						gAsMade.emplace(light, light->data.color);
						light->data.color = VanillaLook(light->data.color);
						if (row.portalStrict) {
							light->data.flags = static_cast<RE::TES_LIGHT_FLAGS>(light->data.flags.underlying() | kRecordPortalStrict);
						}
						// the row's own Linear, not the one of the light it is copied from
						light->data.flags = static_cast<RE::TES_LIGHT_FLAGS>((light->data.flags.underlying() & ~LightKit::kRecordLinear) | (linear ? LightKit::kRecordLinear : 0u));
						if (isl) {
							// Community Shaders reads an inverse-square record's falloff as its cutoff (the sliders write it there,
							// LightCopies.cpp) and its field of view as its size (Light Placer's GetSize)
							light->data.flags = static_cast<RE::TES_LIGHT_FLAGS>(light->data.flags.underlying() | LightKit::kRecordInverseSquare);
							// the row's own size, as Light Placer reads it: the record's 1.414 drew a size-2 row's pool ~2x as bright
							light->data.fov = row.size > 0.0f ? LightKit::LightPlacerSize(row.size) : LightKit::LightPlacerSize(light->data.fov);
						}
						gOurRecords.insert(light);
						if (flickers) {
							gFlickerOf.emplace(light, Flicker{ .keys = row.keys,
														  .interpolation = row.interpolation,
														  .start = row.keys.front().first,
														  .duration = row.keys.back().first - row.keys.front().first,
														  .mean = row.meanFade });
						}
						// the sliders reach it like every other copy (LightCopies.cpp), from the copy's made-with values
						added.push_back({ .id = std::format("record {} {},{},{}", copy.id, light->data.color.red, light->data.color.green,
											  light->data.color.blue),
							.base = copy.id,
							.kind = copy.kind,
							.element = copy.element,
							.strengths = copy.strengths,
							.form = light,
							.startFade = copy.startFade * share,
							.startRadius = copy.startRadius,
							.startCutoff = copy.startCutoff });
					}
					const auto& chosen = added[slot->second];
					choices.push_back({ row.test, chosen.form, Strength(chosen), row.at });
				}
			}
			if (!choices.empty()) {
				std::ranges::stable_sort(choices, std::greater{}, &Choice::strength);
				gChoices.emplace(model, std::move(choices));
			}
		}
		gMade = added.size();
		for (auto& a : added) {
			copies.push_back(std::move(a));
		}
		DropConfigLights();
		ApplyLightStrength(false);  // the new lights at the sliders' values
		gMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
		SKSE::log::info(
			"record lights: {} made ({} flicker) for {} lit models from {} config rows ({} name a light that is not one of ours, {} "
			"a copy whose light is not in this load order, {} failed) in {:.1f} ms",
			gMade, gFlickerOf.size(), gChoices.size(), gRows, gNotOurs, gMissing, gFailed, gMs);
	}

	void RecolorRecordModel(const std::string& a_model, RE::Color a_color)
	{
		const auto it = gChoices.find(a_model);
		if (!RecordRoute() || it == gChoices.end()) {
			return;
		}
		// copies of its own: another model's rows may share a record light
		auto&       copies = LightCopies();
		std::size_t failed = 0;
		for (auto& c : it->second) {
			const auto source = std::ranges::find(copies, c.light, &LightCopy::form);
			auto*      light = source != copies.end() ? CopyLight(c.light) : nullptr;
			if (!light) {
				++failed;  // this choice keeps its own color
				continue;
			}
			LightCopy copy = *source;
			copy.id = std::format("{} recolored {},{},{}", source->id, a_color.red, a_color.green, a_color.blue);
			copy.form = light;
			light->data.color = RE::Color{ a_color.red, a_color.green, a_color.blue, light->data.color.alpha };
			gAsMade.insert_or_assign(light, light->data.color);
			light->data.color = VanillaLook(light->data.color);
			gOurRecords.insert(light);
			if (const auto flicker = gFlickerOf.find(c.light); flicker != gFlickerOf.end()) {
				gFlickerOf.emplace(light, flicker->second);
			}
			copies.push_back(std::move(copy));
			c.light = light;
		}
		SKSE::log::info("record lights: {} of {} light(s) of {} take {},{},{} ({} could not be copied)", it->second.size() - failed,
			it->second.size(), a_model, a_color.red, a_color.green, a_color.blue, failed);
	}

	RE::Color VanillaLook(RE::Color a_color)
	{
		const auto lighting = LightingFound();
		if (lighting == Lighting::kVanilla || lighting == Lighting::kEnb) {
			const auto shown = FireColors::OnScreen({ a_color.red, a_color.green, a_color.blue });
			a_color = { shown.r, shown.g, shown.b, a_color.alpha };
		}
		if (lighting == Lighting::kVanilla) {
			Deepen(a_color, gVanillaSaturation.load(std::memory_order_relaxed));
		}
		return a_color;
	}

	RE::Color ColorAsMade(const RE::TESObjectLIGH* a_light)
	{
		const auto it = gAsMade.find(a_light);
		return it != gAsMade.end() ? it->second : a_light->data.color;
	}

	RE::TESObjectLIGH* AutoLight(RE::Color a_color, const std::vector<const RE::TESObjectLIGH*>& a_tuned)
	{
		static std::unordered_map<std::uint32_t, RE::TESObjectLIGH*> made;              // one per color
		static const RE::TESObjectLIGH*                              middle = nullptr;  // by form: the copies' list moves as it grows
		if (!RecordRoute() || a_tuned.empty()) {
			return nullptr;
		}
		auto& copies = LightCopies();
		if (!middle) {
			// the tuned hand light in the middle by strength (fade x radius²): an automatic light is never the brightest
			std::vector<const LightCopy*> tuned;
			for (const auto& c : copies) {
				if (c.form && std::ranges::find(a_tuned, c.form) != a_tuned.end()) {
					tuned.push_back(&c);
				}
			}
			if (tuned.empty()) {
				return nullptr;
			}
			std::ranges::sort(tuned, [](const LightCopy* a, const LightCopy* b) { return Strength(*a) < Strength(*b); });
			middle = tuned[tuned.size() / 2]->form;
		}
		const std::uint32_t key = (static_cast<std::uint32_t>(a_color.red) << 16) | (static_cast<std::uint32_t>(a_color.green) << 8) | a_color.blue;
		if (const auto it = made.find(key); it != made.end()) {
			return it->second;
		}
		const auto source = std::ranges::find(copies, middle, &LightCopy::form);
		if (source == copies.end()) {
			return nullptr;
		}
		auto* light = CopyLight(middle);
		if (!light) {
			return nullptr;
		}
		light->data.color.red = a_color.red;
		light->data.color.green = a_color.green;
		light->data.color.blue = a_color.blue;
		gOurRecords.insert(light);
		LightCopy copy{ .id = std::format("auto {},{},{}", a_color.red, a_color.green, a_color.blue),
			.base = source->id,
			.form = light,
			.startFade = source->startFade,
			.startRadius = source->startRadius,
			.startCutoff = source->startCutoff };
		copies.push_back(std::move(copy));
		made.emplace(key, light);
		return light;
	}

	std::size_t AutoLightCount()
	{
		return static_cast<std::size_t>(std::ranges::count_if(LightCopies(), [](const LightCopy& c) { return c.id.starts_with("auto "); }));
	}

	// ------------------------------------------------------------------ stepping aside for other light mods
	// where another light mod lights the same spell, a switch says
	// whether Illuminated steps aside, so nothing is lit twice. Without Light Placer:
	//   ENB Light (ENB Light.esp): a spell whose effect or casting art ENB Light changed keeps the light ENB Light gave it (its
	//   mesh's ENB light) - on ENB and on Community Shaders, which draws those lights too; Vanilla draws none. With Light
	//   Placer the rows on ENB Light's own hand art wait on the same switch (lagen.py enb_light_switch).
	// (RELight is never used with Illuminated, so nothing here looks for it.)
	bool ENBLightLoaded()
	{
		static const bool loaded = [] {
			auto* dh = RE::TESDataHandler::GetSingleton();
			return dh && (dh->LookupLoadedModByName("ENB Light.esp") || dh->LookupLoadedLightModByName("ENB Light.esp"));
		}();
		return loaded;
	}

	bool YieldToENBLight()
	{
		return ENBLightLoaded() && LightingFound() != Lighting::kVanilla && SettingValue("IlluminatedYieldENBLight", 0) != 0;
	}

	bool TouchedByENBLight(const RE::TESForm* a_form)
	{
		const auto* files = a_form ? a_form->sourceFiles.array : nullptr;
		// case-blind, as the load order's own lookup above (LookupLoadedModByName)
		return files && std::ranges::any_of(*files, [](const RE::TESFile* f) { return f && LightKit::SameText(f->GetFilename(), "ENB Light.esp"); });
	}

	namespace
	{
		// the caster hook is installed with the other hooks part way through the data load (MakeLightCopies), while the
		// tables below still grow; nothing reads them until the load is done (the re-score's Illuminated issue 4)
		std::atomic<bool> gTablesReady{ false };
	}

	void RecordTablesReady()
	{
		gAllOurs.clear();
		gAllOurs.insert(gOurRecords.begin(), gOurRecords.end());
		for (const auto& c : LightCopies()) {
			if (c.form) {
				gAllOurs.insert(c.form);
			}
		}
		gTablesReady.store(true, std::memory_order_release);
	}

	bool OurRecord(const RE::TESObjectLIGH* a_record) { return gTablesReady.load(std::memory_order_acquire) && gAllOurs.contains(a_record); }

	float RecordFadeNow(const RE::TESObjectLIGH* a_record, const void* a_light)
	{
		if (!a_record) {
			return 0.0f;
		}
		if (const auto it = gFlickerOf.find(a_record); it != gFlickerOf.end()) {
			const auto&  flicker = it->second;
			const double now = FlickerClock() + PhaseOf(a_light, flicker.duration);
			return a_record->fade * flicker.At(now) / flicker.mean;
		}
		return a_record->fade;
	}

	void RecordFlicker(RE::ActorMagicCaster* a_caster)
	{
		if (!gTablesReady.load(std::memory_order_acquire) || !RecordRoute() || gAllOurs.empty() || !a_caster || REL::Module::IsVR()) {
			return;
		}
		RE::NiLight* light = a_caster->light ? a_caster->light->light.get() : nullptr;
		if (!light) {
			return;
		}
		const auto  hand = RecordOf(*a_caster, *light);
		const auto* record = hand.record;
		if (!record) {
			if (hand.known) {
				LetGoOfHand(*a_caster, *light, hand.wears);
			}
			return;
		}
		const auto turn = LightKit::Turn();
		NoteDressed(*a_caster, *light);
		auto& data = light->GetLightRuntimeData();
		if (!hand.matched) {
			// a setting pointed the effect at another light since this one was lit: the hand takes its look now, live
			const auto& c = record->data.color;
			data.diffuse = { c.red / 255.0f, c.green / 255.0f, c.blue / 255.0f };
		}
		// on Vanilla the game set the radius once, when the spell
		// was readied, and Reach only changed the record - so a lit hand takes its record's radius too (GroundLights.cpp's
		// twin copies it and re-attenuates when it moves)
		TakeRadius(*light, static_cast<float>(record->data.radius));
		// a steady one takes its record's fade too, so Brightness reaches a hand already lit (run 9,
		// the game set it once, when the spell was readied, and it never moved after); a flicker plays its keys
		// under Realistic a spell with a kind takes its shape in place of the flicker's keys, around the same mean fade (as RELight)
		const bool left = a_caster->GetCastingSource() == RE::MagicSystem::CastingSource::kLeftHand;
		const auto kind = PulseRealistic() ? LightKit::PulseKindOfHand(a_caster->GetCasterAsActor(), left) : Pulse::Kind::kNone;
		// another mod's dimmer on this light (Baked Goods fades the casting light out and back to its record's fade): ours keeps its
		// share, so the ground twin that copies this light dims with it. A casting light another mod made dark at its birth (Baked
		// Goods: fade 0, no dimmer) stays dark until a dimmer runs on it - each caster's light judged once, when it first comes here
		struct Birth
		{
			const RE::BSLight* holder{ nullptr };
			const RE::NiLight* light{ nullptr };
			bool               dark{ false };
			double             seen{ 0.0 };  // FlickerClock at its caster's last update
		};
		static std::unordered_map<const RE::ActorMagicCaster*, Birth> births;  // under the turn
		// only the lit verdicts of casters gone a while are let go when the list is full: one judged again reads the light as it
		// stands, and a light the hand budget or an item's Off holds at 0 would read as born dark
		const double now = FlickerClock();
		if (births.size() > 512) {
			std::erase_if(births, [now](const auto& a_entry) { return !a_entry.second.dark && now - a_entry.second.seen > kDressedGone; });
		}
		auto&       birth = births[a_caster];
		const auto* holder = a_caster->light.get();
		if (birth.holder != holder || birth.light != light) {
			birth = { holder, light, !light->controllers && !(data.fade > 0.0f) };
		}
		birth.seen = now;
		if (light->controllers) {
			birth.dark = false;
		}
		const float share = birth.dark ? 0.0f : LightKit::ForeignDimShare(light);
		if (kind != Pulse::Kind::kNone) {
			const auto seed = static_cast<std::uint32_t>(std::hash<const void*>{}(light));
			data.fade = record->fade * Pulse::Factor(kind, FlickerClock(), seed) * share;
		} else {
			data.fade = RecordFadeNow(record, light) * share;
		}
		// on Community Shaders the cutoff the sliders gave the record reaches the lit hand too (LightKit.h's two words)
		if (InverseSquare() && (record->data.flags.underlying() & LightKit::kRecordInverseSquare)) {
			LightKit::Isl::SetCutoff(light, record->data.fallofExponent, 0.01f, 1.0f);
		}
	}

	RE::TESObjectLIGH* RecordLightFor(const std::string& a_model, bool a_artifact, std::optional<RE::NiPoint3>* a_at)
	{
		const auto it = gChoices.find(a_model);
		if (it == gChoices.end() || LightsOff()) {  // all lights off: no record light of ours, the form keeps its own (CodeRabbit, #24)
			return nullptr;
		}
		for (const auto& c : it->second) {
			if (ConditionsHold(c.test, a_artifact)) {
				if (a_at) {
					*a_at = c.at;
				}
				return c.light;
			}
		}
		return nullptr;
	}

	RE::TESObjectLIGH* ModelLightFor(const RE::TESForm& a_form, const std::string& a_model, bool a_artifact, std::optional<RE::NiPoint3>* a_at)
	{
		const auto& left = LastCoverage().blackByModel;
		const auto  it = left.find(a_model);
		return it != left.end() && it->second.contains(a_form.GetFormID()) ? nullptr : RecordLightFor(a_model, a_artifact, a_at);
	}

	RE::TESObjectLIGH* RecordLightOfData(const std::string& a_model)
	{
		const auto it = gChoices.find(a_model);
		return it == gChoices.end() || it->second.empty() ? nullptr : it->second.front().light;
	}

	std::string RecordReport()
	{
		return std::format(
			R"({{"on":{},"why":"{}","lights":{},"flicker":{},"models":{},"rows":{},"notOurs":{},"missing":{},"failed":{},"ms":{:.1f}}})", RecordRoute(),
			gWhy, gMade, gFlickerOf.size(), gChoices.size(), gRows, gNotOurs, gMissing, gFailed, gMs);
	}
}
