// Illuminated - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// Reads the Light Placer configs and collects what they light: model paths, shader names, and for every model the
// settings its lights wait on, so the passes can follow the menu. Without Light Placer (RecordLights.cpp) it also keeps
// every light row - the copy it names, its color, its flicker - until the game's own light records are made from them.

#include "Fade.h"
#include "FadeFormText.h"
#include "Plugin.h"
#include "Po3Tweaks.h"

#include <exception>
#include <new>
#include <stdexcept>

namespace Plugin
{
	namespace
	{
		constexpr std::string_view kCSFolder = "CS Light";  // CS Light's own configs, read beside ours

		[[nodiscard]] fs::path LightPlacerDir(std::string_view a_folder)
		{
			return fs::current_path() / "Data" / "LightPlacer" / fs::path(std::string(a_folder));
		}

		// a claim written as "0xID~Plugin.esp" (a vanilla record a mod renames, gen.RENAMED_BASE_FORMS): its form in this load
		// order, or nothing (not that form of claim, or its plugin is not loaded)
		[[nodiscard]] std::optional<RE::FormID> FormOfToken(std::string_view a_text)
		{
			// FormText::Parse (the fading module's reader): both halves trimmed, the whole id text the number
			const auto text = FormText::Trim(a_text);
			if (text.find('~') == std::string_view::npos || !(text.starts_with("0x") || text.starts_with("0X"))) {
				return std::nullopt;
			}
			const auto spec = FormText::Parse(text);
			if (spec.kind != FormText::Spec::Kind::kPluginAndID) {
				return std::nullopt;
			}
			auto*       dh = RE::TESDataHandler::GetSingleton();
			const auto* file = Po3Tweaks::FileNamed(dh, spec.plugin);
			// the plugin's own part of the id only: CommonLib adds the number to the plugin's index unmasked, so a load-order prefix
			// copied from xEdit would name another record (FormText::LocalID, as the fading module's readers do)
			const auto id = file ? dh->LookupFormID(FormText::LocalID(spec.id, Po3Tweaks::LoadedLight(file)), file->GetFilename()) : 0;
			return id ? std::optional<RE::FormID>(id) : std::nullopt;
		}

		// the configs' JSON reader, numbers and fadeController keys: ConfigText.h (game-free, tested off the game)
		using ConfigText::Json;
		using ConfigText::Number;
		using ConfigText::Reader;
		using ConfigText::ReadFadeController;

		Coverage       gCoverage;
		bool           gKeepLights = false;
		ConfigLightMap gConfigLights;
		// the beam rows Light Placer never sees (lagen move_beams, RELight's method): model -> its rows, read for their
		// color by pass 6, which raises the beam's own light instead of hanging lights along it
		std::unordered_map<std::string, std::vector<ConfigLight>> gStreamRows;
		std::unordered_set<std::string>                           gCloudModels;  // Streams rows marked "cloud": a cone whose light stays where its cloud is
		// our configs' "<config>|<light>" as Light Placer names a light (ConfigText.h TwinKey) -> the kinds of rows that name it
		// (DynamicRow), so the Dynamic Lighting switch can swap each twin pair at once (LightCopies.cpp)
		std::unordered_map<std::string, std::uint8_t> gTwinRows;

		// each element's own hand art and the pick that recolors it: kept on every route, so a stream's lights match the hand
		struct ArtHand
		{
			Family           family{ Family::kNone };
			std::string_view model;
			std::string_view global;  // lower case, as ParseConditions keeps it
			std::string_view setting;
		};
		constexpr std::array<ArtHand, 3>          kArtHands{ { { Family::kShock, "magic\\shockhandeffects.nif", "illuminatedshockart", "IlluminatedShockArt" },
			{ Family::kFire, "magic\\fireball01handeffects.nif", "illuminatedfireart", "IlluminatedFireArt" },
			{ Family::kFrost, "magic\\frostbolthandfx01.nif", "illuminatedfrostart", "IlluminatedFrostArt" } } };
		Fade::StringMap<std::vector<ConfigLight>> gArtHandRows;  // found by a model's text with no string made (every hazard update asks)

		[[nodiscard]] bool IsArtHand(std::string_view a_model)
		{
			return std::ranges::any_of(kArtHands, [&](const ArtHand& a_h) { return a_h.model == a_model; });
		}

		[[nodiscard]] ConfigLight ReadConfigLight(const Json& a_light, std::vector<std::vector<Clause>> a_test)
		{
			ConfigLight out;
			out.test = std::move(a_test);
			if (const auto* p = a_light.Get("points"); p && p->kind == Json::Kind::kArray && !p->items.empty() && p->items.front().items.size() == 3) {
				const auto&        first = p->items.front().items;
				const RE::NiPoint3 at{ Number(&first[0], 0.0f), Number(&first[1], 0.0f), Number(&first[2], 0.0f) };
				if (at != RE::NiPoint3{}) {
					out.at = at;
				}
			}
			const auto* data = a_light.Get("data");
			if (!data) {
				return out;
			}
			if (const auto* l = data->Get("light"); l && l->kind == Json::Kind::kString) {
				out.light = l->text;
			}
			if (const auto* c = data->Get("color"); c && c->kind == Json::Kind::kArray && c->items.size() == 3) {
				const auto channel = [&](std::size_t a_i) {
					return static_cast<std::uint8_t>(std::lround(std::clamp(Number(&c->items[a_i], 0.0f), 0.0f, 255.0f)));
				};
				out.r = channel(0);
				out.g = channel(1);
				out.b = channel(2);
				out.hasColor = true;
			}
			if (const auto* f = data->Get("flags"); f && f->kind == Json::Kind::kString) {
				out.portalStrict = Contains(Lower(f->text), "portalstrict");
				out.linear = Contains(Lower(f->text), "linear");
			}
			if (const auto* sz = data->Get("size")) {
				out.size = Number(sz, 0.0f);
			}
			if (const auto* fc = data->Get("fadeController"); fc && fc->kind == Json::Kind::kObject) {
				ReadFadeController(*fc, out);
			}
			return out;
		}

		using Clock = std::chrono::steady_clock;
		double gReadMs = 0.0, gParseMs = 0.0;  // the load's two costs, logged by ReadCoverage (the speed pass)

		// a_stream: a file of the Streams folder - its rows go to gStreamRows only, never into what Light Placer's configs cover.
		// a_name: one of our configs as Light Placer names its lights (ConfigText.h ConfigName; empty for any other file) - its rows
		// go into gTwinRows too
		void ReadConfig(const fs::path& a_file, Coverage& a_cov, bool a_stream = false, const std::string& a_name = {})
		{
			const auto    t0 = Clock::now();
			std::ifstream in(a_file, std::ios::binary | std::ios::ate);
			if (!in) {
				SKSE::log::warn("[CONFIG-UNREADABLE] {} | could not be opened; its lights are not counted", Fade::PathText(a_file.filename()));
				return;
			}
			// the whole file in one read into one buffer, at any size, as Light Placer reads it; a file whose memory cannot be had or whose
			// read stops part way is named with that reason and passed over, and the next file is read
			const auto  size = static_cast<std::size_t>((std::max)(std::streamoff{ 0 }, static_cast<std::streamoff>(in.tellg())));
			std::string text;
			try {
				text.resize(size);
			} catch (const std::bad_alloc&) {
				SKSE::log::warn("[CONFIG-UNREADABLE] {} | not enough memory to read its {} bytes; its lights are not counted", Fade::PathText(a_file.filename()), size);
				return;
			} catch (const std::length_error&) {
				SKSE::log::warn("[CONFIG-UNREADABLE] {} | not enough memory to read its {} bytes; its lights are not counted", Fade::PathText(a_file.filename()), size);
				return;
			}
			in.seekg(0);
			in.read(text.data(), static_cast<std::streamsize>(size));
			if (in.gcount() != static_cast<std::streamsize>(size)) {
				SKSE::log::warn("[CONFIG-UNREADABLE] {} | its read stopped part way; its lights are not counted", Fade::PathText(a_file.filename()));
				return;
			}
			if (text.starts_with("\xEF\xBB\xBF")) {
				text.erase(0, 3);  // a byte order mark
			}
			const auto t1 = Clock::now();
			gReadMs += std::chrono::duration<double, std::milli>(t1 - t0).count();
			struct Timed
			{
				Clock::time_point start;
				~Timed() { gParseMs += std::chrono::duration<double, std::milli>(Clock::now() - start).count(); }
			} timed{ t1 };
			Reader     r{ text };
			const auto root = r.Value();
			if (r.bad || root.kind != Json::Kind::kArray) {
				SKSE::log::warn("[CONFIG-UNREADABLE] {} | not a list of entries this plugin can read; its lights are not counted", Fade::PathText(a_file.filename()));
				return;
			}
			// Light Placer stops at the list's end as well and lights what stands before it: such a file counts, only what follows is lost
			r.Space();
			if (r.i < text.size()) {
				const auto line = 1 + std::count(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(r.i), '\n');
				SKSE::log::warn("[CONFIG-TEXT-AFTER-END] {} | the list of entries ends before line {}: what is written from there on is not read, by Light Placer neither",
					Fade::PathText(a_file.filename()), line);
			}
			if (!a_stream) {
				++a_cov.files;
			}
			std::size_t notEntries = 0;
			for (const auto& entry : root.items) {
				if (entry.kind != Json::Kind::kObject) {
					// Light Placer skips such an item too: named once per file, so a typo in a hand-made config is found
					if (notEntries++ == 0) {
						SKSE::log::info("[CONFIG-ENTRY-SKIPPED] {} | an item that is not an entry (an object) is passed over", Fade::PathText(a_file.filename()));
					}
					continue;
				}
				// each light of the entry: the settings it waits on (and, for the game's own light records, the light itself)
				std::vector<std::vector<std::vector<Clause>>> tests;
				ConfigEntry                                   rows;
				std::vector<std::string>                      artHands;    // the element hand art this entry claims
				std::optional<std::set<RE::FormID>>           entryBlack;  // the forms every light of this entry blacklists
				if (const auto* models = a_stream ? nullptr : entry.Get("models"); models && models->kind == Json::Kind::kArray) {
					for (const auto& m : models->items) {
						if (const auto low = NormalPath(m.text); IsArtHand(low)) {
							artHands.push_back(low);
						}
					}
				}
				if (const auto* lights = entry.Get("lights"); lights && lights->kind == Json::Kind::kArray) {
					for (const auto& light : lights->items) {
						std::vector<std::string> conds;
						if (const auto* data = light.Get("data")) {
							if (const auto* c = data->Get("conditions"); c && c->kind == Json::Kind::kArray) {
								for (const auto& item : c->items) {
									if (item.kind == Json::Kind::kString) {
										conds.push_back(item.text);
									}
								}
							}
						}
						tests.push_back(ParseConditions(conds));
						std::set<RE::FormID> lightBlack;
						if (const auto* black = a_stream ? nullptr : light.Get("blackList"); black && black->kind == Json::Kind::kArray) {
							for (const auto& item : black->items) {
								if (const auto id = item.kind == Json::Kind::kString ? FormOfToken(item.text) : std::nullopt) {
									a_cov.leftOut.insert(*id);
									lightBlack.insert(*id);
								}
							}
						}
						// a light with no blackList lights every form of the entry's models: the entry keeps only what all its lights leave out
						if (!entryBlack) {
							entryBlack = std::move(lightBlack);
						} else {
							std::erase_if(*entryBlack, [&lightBlack](RE::FormID a_id) { return !lightBlack.contains(a_id); });
						}
						if (const auto* data = a_name.empty() ? nullptr : light.Get("data")) {
							if (const auto* l = data->Get("light"); l && l->kind == Json::Kind::kString) {
								gTwinRows[ConfigText::TwinKey(a_name + '|' + l->text)] |= ConfigText::DynamicRow(tests.back());
							}
						}
						if (gKeepLights || a_stream) {
							rows.push_back(ReadConfigLight(light, tests.back()));
						}
						for (const auto& hand : artHands) {
							gArtHandRows[hand].push_back(ReadConfigLight(light, tests.back()));
						}
					}
				}
				if (a_stream) {
					const auto* cloud = entry.Get("cloud");
					const bool  isCloud = cloud && cloud->kind == Json::Kind::kBool && cloud->text == "true";
					if (const auto* models = entry.Get("models"); models && models->kind == Json::Kind::kArray && !models->items.empty()) {
						for (const auto& m : models->items) {
							auto& to = gStreamRows[NormalPath(m.text)];
							to.insert(to.end(), rows.begin(), rows.end());
							if (isCloud) {
								gCloudModels.insert(NormalPath(m.text));
							}
						}
					} else {
						// a beam row is keyed by its model (lagen move_beams); one claimed any other way would be lost here unseen
						SKSE::log::warn("[STREAM-ROW-SKIPPED] {} | an entry without models - beam rows are read by model only", Fade::PathText(a_file.filename()));
					}
					continue;
				}
				if (tests.empty()) {
					tests.emplace_back();
				}
				// one copy of the entry's tests (and rows), shared by every model and form it names
				const auto shared = std::make_shared<const Coverage::Tests>(std::move(tests));
				const auto sharedRows = rows.empty() ? nullptr : std::make_shared<const ConfigEntry>(std::move(rows));
				if (const auto* models = entry.Get("models"); models && models->kind == Json::Kind::kArray) {
					for (const auto& m : models->items) {
						const auto low = NormalPath(m.text);
						if (low.size() > 4 && low.ends_with(".nif")) {
							a_cov.models.insert(low);
							a_cov.modelTests[low].push_back(shared);
							// another entry on this model that lights a form ends its "left out": only what every entry leaves out stays
							const auto left = entryBlack.value_or(std::set<RE::FormID>{});
							if (auto [black, added] = a_cov.blackByModel.try_emplace(low, left); !added) {
								std::erase_if(black->second, [&left](RE::FormID a_id) { return !left.contains(a_id); });
							}
							if (sharedRows) {
								gConfigLights[low].push_back(sharedRows);
							}
						}
					}
				}
				if (const auto* ids = entry.Get("formIDs"); ids && ids->kind == Json::Kind::kArray) {
					for (const auto& f : ids->items) {
						const auto low = NormalPath(f.text);
						if (low.size() > 2) {
							a_cov.shaders.insert(low);
							// without Light Placer an explosion, projectile or hazard a config names by editor ID gets its record
							// light too (Explosions.json's formIDs entries were dark on Vanilla) - kept under its
							// own key, which EffectLights.cpp asks by the form's editor ID
							if (sharedRows) {
								// a vanilla record a mod renames is claimed by its id, "0x4046D~Skyrim.esm" (gen.RENAMED_BASE_FORMS,
								// Frenzy's explosion was dark without Mysticism): kept under the form itself
								const auto id = FormOfToken(f.text);
								const auto key = id ? FormIdKey(*id) : FormKey(low);
								a_cov.modelTests[key].push_back(shared);
								gConfigLights[key].push_back(sharedRows);
							}
						}
					}
				}
			}
		}
	}

	// ------------------------------------------------------------------ what the configs light
	bool Coverage::ModelLit(const std::string& a_model) const
	{
		const auto it = modelTests.find(a_model);
		if (it == modelTests.end() || LightsOff()) {
			return false;
		}
		return std::any_of(it->second.begin(), it->second.end(), [](const auto& a_entry) {
			return std::any_of(a_entry->begin(), a_entry->end(), [](const auto& t) { return ConditionsHold(t); });
		});
	}

	const Coverage& LastCoverage()
	{
		return gCoverage;
	}

	void KeepConfigLights(bool a_keep)
	{
		gKeepLights = a_keep;
	}

	const ConfigLightMap& ConfigLights()
	{
		return gConfigLights;
	}

	void DropConfigLights()
	{
		ConfigLightMap{}.swap(gConfigLights);  // the memory goes back, not only the entries
	}

	const Coverage& ReadCoverage()
	{
		gCoverage = Coverage{};
		DropConfigLights();
		decltype(gTwinRows){}.swap(gTwinRows);
		decltype(gArtHandRows){}.swap(gArtHandRows);
		gReadMs = gParseMs = 0.0;
		const auto started = Clock::now();
		const auto root = fs::current_path() / "Data" / "LightPlacer";
		// the error code form throughout: a folder that cannot be stepped into (locked, broken under MO2's virtual
		// files) ends the walk instead of throwing out of the game's message handler
		// a_lightPlacer: a folder Light Placer reads too, so a file is taken exactly as it takes one (its Manager.cpp: an exact ".json");
		// our own Streams folder, which Light Placer never reads, takes any case
		const auto readFolder = [](const fs::path& a_dir, std::string_view a_name, bool a_lightPlacer, const auto& a_read) {
			std::error_code ec;
			if (!fs::is_directory(a_dir, ec)) {
				return;
			}
			for (auto it = fs::recursive_directory_iterator(a_dir, fs::directory_options::skip_permission_denied, ec);
				!ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
				std::error_code one;  // one unreadable entry is skipped, the walk goes on
				const auto      ext = it->path().extension();
				if (it->is_regular_file(one) && (a_lightPlacer ? ext == ".json" : Lower(Fade::PathText(ext)) == ".json")) {
					// each file on its own: one whose reading fails part way (its memory included) is named, and the next is read
					try {
						a_read(it->path());
					} catch (const std::exception& e) {
						SKSE::log::warn("[CONFIG-UNREADABLE] {} | its reading stopped part way ({}); what was read before that stays counted",
							Fade::PathText(it->path().filename()), e.what());
					}
				}
			}
			if (ec) {
				SKSE::log::warn("configs: {} could not be read to its end ({}); the files after that point were not read", a_name, ec.message());
			}
		};
		for (const auto folder : { kOurFolder, kCSFolder }) {
			readFolder(LightPlacerDir(folder), folder, true, [&](const fs::path& a_file) {
				ReadConfig(a_file, gCoverage, false, folder == kOurFolder ? ConfigText::ConfigName(a_file, root) : std::string{});
			});
		}
		// the beam rows (lagen move_beams): Data\SKSE\Plugins\Illuminated\Streams, a folder Light Placer never reads
		decltype(gStreamRows){}.swap(gStreamRows);
		decltype(gCloudModels){}.swap(gCloudModels);
		readFolder(OurFolder() / "Streams", "the Streams folder", false, [](const fs::path& a_file) { ReadConfig(a_file, gCoverage, true); });
		const double total = std::chrono::duration<double, std::milli>(Clock::now() - started).count();
		const auto   dynamic = std::ranges::count_if(gTwinRows, [](const auto& a_kv) { return ConfigText::TwinOf(a_kv.second) == ConfigText::Twin::kDynamic; });
		SKSE::log::info(
			"configs: read in {:.1f} ms - files {:.1f} ms, parsing {:.1f} ms, finding them {:.1f} ms; {} beam model(s) lit by "
			"their own light (the Streams folder); {} Dynamic Lighting light(s) with a steady twin",
			total, gReadMs, gParseMs, total - gReadMs - gParseMs, gStreamRows.size(), dynamic);
		return gCoverage;
	}

	const ConfigLight* StreamRowFor(const std::string& a_model)
	{
		const auto it = gStreamRows.find(a_model);
		if (it == gStreamRows.end()) {
			return nullptr;
		}
		for (const auto& row : it->second) {
			if (ConditionsHold(row.test)) {
				return &row;
			}
		}
		return nullptr;
	}

	bool CloudModel(const std::string& a_model)
	{
		return gCloudModels.contains(a_model);
	}

	std::optional<RE::Color> ArtHandLook(Family a_family)
	{
		const auto color = ArtHandColor(a_family);
		return color ? std::optional{ VanillaLook(*color) } : std::nullopt;
	}

	std::optional<RE::Color> ArtHandColor(Family a_family)
	{
		const auto hand = std::ranges::find(kArtHands, a_family, &ArtHand::family);
		if (hand == kArtHands.end()) {
			return std::nullopt;
		}
		const auto rows = gArtHandRows.find(hand->model);
		if (rows == gArtHandRows.end()) {
			return std::nullopt;
		}
		// only the pick decides: the route and Dynamic Lighting twins of one pick share its color
		const int pick = SettingValue(hand->setting, 0);
		for (const auto& row : rows->second) {
			if (!row.hasColor) {
				continue;
			}
			bool named = false, holds = false;
			for (const auto& run : row.test) {
				for (const auto& c : run) {
					if (c.global == hand->global) {
						named = true;
						holds |= c.value == pick;
					}
				}
			}
			// a row that names no pick is the one every pick shares
			if (holds || (!named && pick == 0)) {
				return RE::Color(row.r, row.g, row.b, 0);
			}
		}
		return std::nullopt;
	}

	bool VanillaArtModel(const std::string& a_model, bool a_hazard)
	{
		const auto gameModels = [](const auto& a_forms) {
			std::unordered_set<std::string>           out;
			constexpr std::array<std::string_view, 5> kGame{ "skyrim.esm", "update.esm", "dawnguard.esm", "hearthfires.esm", "dragonborn.esm" };
			for (const auto* form : a_forms) {
				const auto* file = form ? form->GetFile(0) : nullptr;
				if (file && std::ranges::find(kGame, Lower(file->GetFilename())) != kGame.end() && form->GetModel()) {
					out.insert(NormalPath(form->GetModel()));
				}
			}
			return out;
		};
		static const auto models = [&] {
			auto out = gameModels(LightKit::FormsOf<RE::BGSProjectile>());
			out.merge(gameModels(LightKit::FormsOf<RE::BGSExplosion>()));
			return out;
		}();
		// the burning ground and the walls a spell leaves, kept apart so a spray or stream on a hazard's model is not counted
		static const auto hazards = gameModels(LightKit::FormsOf<RE::BGSHazard>());
		return a_hazard ? hazards.contains(a_model) : models.contains(a_model);
	}

	ConfigText::Twin DynamicTwinOf(const std::string& a_configAndLight)
	{
		const auto it = gTwinRows.find(a_configAndLight);
		return it == gTwinRows.end() ? ConfigText::Twin::kNeither : ConfigText::TwinOf(it->second);
	}
}
