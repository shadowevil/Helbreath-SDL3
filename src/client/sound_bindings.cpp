#include "sound_bindings.h"

#include "asset_archives.h"
#include "sound_catalog.h" // to warn when a binding names an id the catalog never declared

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <string>
#include <unordered_map>

namespace hb::client::sound_bindings
{
	namespace
	{

		constexpr std::size_t creature_sound_count = 4;
		constexpr std::size_t character_sound_count = 8;
		constexpr std::size_t weapon_class_count = 5;
		constexpr int sex_male = 0;
		constexpr int sex_count = 2;

		// one creature's four sounds, indexed by creature_sound
		using creature_row = std::array<std::string, creature_sound_count>;

		struct music_track
		{
			std::string id;
			std::vector<std::string> map_prefixes;
			bool fallback = false;
		};

		// one spell's sounds (the header says when each fires); any may be empty, and that one is silent
		struct spell_row
		{
			std::string launch;
			std::string shot_launch;
			std::string burst_launch;
			std::string impact;
			std::string field_loop;
		};

		struct binding_store
		{
			std::unordered_map<std::string, creature_row> creatures;
			// [action][sex]
			std::array<std::array<std::string, sex_count>, character_sound_count> character{};
			std::array<std::string, weapon_class_count> swing{};
			std::array<std::string, weapon_class_count> hit{};
			std::unordered_map<std::string, weapon_class> weapon_by_model;
			std::unordered_map<std::string, std::string> events;
			std::vector<music_track> music;
			// A spell's own sounds, by display id: its launch (once per cast, per shot, or per climax shot), its
			// impact, and a ground field's loop. Launch + impact is the 1999 arrangement most spells need - a bolt
			// raised one sound as it flew and another when it burst.
			std::unordered_map<std::string, spell_row> spells;
			// Per-EFFECT voices, for a spell whose layers each want their own. Keyed on the effect id rather
			// than a layer position because the effect IS the layer's identity: an index would silently
			// re-point when layers are reordered or inserted, and the `random` / `order` layer modes pick a
			// different layer per cast, so there is no stable index to bind to in the first place.
			std::unordered_map<std::string, std::string> effect_sounds;
		};

		binding_store& store()
		{
			static binding_store data;
			return data;
		}

		const std::array<const char*, creature_sound_count> creature_keys{"move", "attack", "damage", "dying"};
		const std::array<const char*, character_sound_count> character_keys{
			"damage", "dying", "critical", "cheer", "consume", "cast", "walk", "run"};

		[[nodiscard]] weapon_class parse_weapon_class(std::string_view text)
		{
			if (text == "light") return weapon_class::light;
			if (text == "heavy") return weapon_class::heavy;
			if (text == "axe") return weapon_class::axe;
			if (text == "bow") return weapon_class::bow;
			return weapon_class::none;
		}

		// A binding may name one sound or a list. A list means the original had several call sites under
		// that case; we take the FIRST and log the rest, because picking silently would hide a real
		// authoring question (which of the two the creature should actually use).
		[[nodiscard]] std::string first_sound(const nlohmann::json& node, std::string_view context)
		{
			if (node.is_string())
			{
				return node.get<std::string>();
			}
			if (node.is_array() && !node.empty())
			{
				if (node.size() > 1)
				{
					log::warning("sound bindings: {} names {} sounds - using the first ('{}')", context,
					             node.size(), node[0].get<std::string>());
				}
				return node[0].get<std::string>();
			}
			return {};
		}

		[[nodiscard]] nlohmann::json parse_manifest(const asset_archives& archives, const char* entry)
		{
			const std::vector<std::uint8_t> bytes = archives.read_data(entry);
			if (bytes.empty())
			{
				log::warning("sound bindings: manifest missing: {}", entry);
				return {};
			}
			try
			{
				return nlohmann::json::parse(bytes.begin(), bytes.end(), nullptr, true, true);
			}
			catch (const std::exception& error)
			{
				log::error("sound bindings: parse failed ({}): {}", entry, error.what());
				return {};
			}
		}

		void load_creatures(const asset_archives& archives, binding_store& data)
		{
			const nlohmann::json document = parse_manifest(archives, "data/monster_sounds.json");
			if (!document.contains("creatures"))
			{
				return;
			}
			for (const auto& entry : document.at("creatures"))
			{
				if (!entry.contains("creature"))
				{
					continue;
				}
				const std::string name = entry.at("creature").get<std::string>();
				creature_row row;
				for (std::size_t i = 0; i < creature_sound_count; ++i)
				{
					if (entry.contains(creature_keys[i]) && !entry.at(creature_keys[i]).is_null())
					{
						row[i] = first_sound(entry.at(creature_keys[i]),
						                     name + "." + creature_keys[i]);
					}
				}
				data.creatures.emplace(name, std::move(row));
			}
		}

		void load_character(const asset_archives& archives, binding_store& data)
		{
			const nlohmann::json document = parse_manifest(archives, "data/character_sounds.json");
			if (document.is_null())
			{
				return;
			}
			if (document.contains("by_sex"))
			{
				for (const auto& entry : document.at("by_sex"))
				{
					const std::string action = entry.value("action", std::string{});
					const auto found = std::find(character_keys.begin(), character_keys.end(), action);
					if (found == character_keys.end())
					{
						log::warning("sound bindings: unknown character action '{}' - skipped", action);
						continue;
					}
					const std::size_t index = static_cast<std::size_t>(found - character_keys.begin());
					data.character[index][sex_male] = entry.value("male", std::string{});
					data.character[index][sex_male + 1] = entry.value("female", std::string{});
				}
			}
			const auto load_weapon_table = [&](const char* key, const char* default_key,
			                                   std::array<std::string, weapon_class_count>& out)
			{
				if (document.contains(key))
				{
					for (const auto& entry : document.at(key))
					{
						const weapon_class weapon =
							parse_weapon_class(entry.value("weapon_class", std::string{}));
						out[static_cast<std::size_t>(weapon)] = entry.value("sound", std::string{});
					}
				}
				// the default fills every class the table left blank, so an unresolved weapon still sounds
				const std::string fallback = document.value(default_key, std::string{});
				if (!fallback.empty())
				{
					for (std::string& slot : out)
					{
						if (slot.empty())
						{
							slot = fallback;
						}
					}
				}
			};
			load_weapon_table("attack_by_weapon", "attack_default", data.swing);
			load_weapon_table("hit_by_weapon", "hit_default", data.hit);

			// model -> class, the interim resolver for remote players (see the header)
			if (document.contains("attack_by_weapon"))
			{
				for (const auto& entry : document.at("attack_by_weapon"))
				{
					const weapon_class weapon = parse_weapon_class(entry.value("weapon_class", std::string{}));
					if (!entry.contains("models"))
					{
						continue;
					}
					for (const auto& model : entry.at("models"))
					{
						data.weapon_by_model.emplace(model.get<std::string>(), weapon);
					}
				}
			}
		}

		void load_events(const asset_archives& archives, binding_store& data)
		{
			const nlohmann::json document = parse_manifest(archives, "data/event_sounds.json");
			if (document.is_null())
			{
				return;
			}
			for (const char* group : {"interface", "world"})
			{
				if (!document.contains(group))
				{
					continue;
				}
				for (const auto& entry : document.at(group))
				{
					if (entry.contains("event") && entry.contains("sound"))
					{
						data.events.emplace(entry.at("event").get<std::string>(),
						                    entry.at("sound").get<std::string>());
					}
				}
			}
		}

		void load_music(const asset_archives& archives, binding_store& data)
		{
			const nlohmann::json document = parse_manifest(archives, "data/music.json");
			if (!document.contains("tracks"))
			{
				return;
			}
			for (const auto& entry : document.at("tracks"))
			{
				music_track track;
				track.id = entry.value("id", std::string{});
				track.fallback = entry.value("fallback", false);
				if (entry.contains("maps"))
				{
					for (const auto& prefix : entry.at("maps"))
					{
						track.map_prefixes.push_back(prefix.get<std::string>());
					}
				}
				if (!track.id.empty())
				{
					data.music.push_back(std::move(track));
				}
			}
		}

	} // namespace

	// data/spell_sounds.json: TWO tables, and they answer different questions.
	//   "spells"  - a spell's own sounds: launch, shot_launch, burst_launch, impact, field_loop (see the header)
	//   "effects" - a voice attached to an EFFECT, so a multi-layer projectile or impact sounds per layer
	// A row naming a sound the catalog does not declare is reported here rather than left as silence:
	// play() no-ops on an unknown id, which is right for a seam landing before its asset but means a typo
	// in a binding is otherwise invisible.
	void load_spells(const asset_archives& archives, binding_store& data)
	{
		const nlohmann::json document = parse_manifest(archives, "data/spell_sounds.json");
		const auto check = [](const std::string& id, std::string_view where)
		{
			if (!id.empty() && sound_catalog::get(id) == nullptr)
			{
				log::warning("sound bindings: {} names '{}', which sounds.json does not declare", where, id);
			}
		};
		if (document.contains("spells"))
		{
			for (const auto& entry : document.at("spells"))
			{
				if (!entry.contains("spell"))
				{
					continue;
				}
				const std::string spell = entry.at("spell").get<std::string>();
				spell_row row;
				const auto read = [&](const char* key, std::string& out)
				{
					if (entry.contains(key))
					{
						out = first_sound(entry.at(key), "spell " + spell + " " + key);
						check(out, "spell '" + spell + "' " + key);
					}
				};
				read("launch", row.launch);
				read("shot_launch", row.shot_launch);
				read("burst_launch", row.burst_launch);
				read("impact", row.impact);
				read("field_loop", row.field_loop);
				// ONE LAUNCH OR THE OTHER. Bound both ways, the first shot sounds it twice - once for the cast and
				// once for itself - which is the stacking the per-shot key replaces rather than adds to.
				if (!row.launch.empty() && row.launch == row.shot_launch)
				{
					log::warning("sound bindings: spell '{}' binds '{}' as both launch and shot_launch - its first "
					             "shot will sound it twice", spell, row.launch);
				}
				data.spells[spell] = std::move(row);
			}
		}
		if (document.contains("effects"))
		{
			for (const auto& entry : document.at("effects"))
			{
				if (!entry.contains("effect") || !entry.contains("sound"))
				{
					continue;
				}
				const std::string effect = entry.at("effect").get<std::string>();
				std::string sound = first_sound(entry.at("sound"), "effect " + effect);
				check(sound, "effect '" + effect + "'");
				data.effect_sounds[effect] = std::move(sound);
			}
		}
	}

	bool load(const asset_archives& archives)
	{
		binding_store& data = store();
		data = binding_store{};
		load_creatures(archives, data);
		load_character(archives, data);
		load_events(archives, data);
		load_music(archives, data);
		load_spells(archives, data);
		log::info("sound bindings loaded: {} creature(s), {} event(s), {} music track(s), {} spell(s), "
		          "{} effect voice(s)",
		          data.creatures.size(), data.events.size(), data.music.size(), data.spells.size(),
		          data.effect_sounds.size());
		return !data.creatures.empty() || !data.events.empty();
	}

	namespace
	{
		// a spell's row, or nullptr when the manifest binds that spell nothing at all
		[[nodiscard]] const spell_row* spell_row_of(std::string_view spell_id)
		{
			const auto found = store().spells.find(std::string{spell_id});
			return found == store().spells.end() ? nullptr : &found->second;
		}
	} // namespace

	std::string_view spell_launch(std::string_view spell_id)
	{
		const spell_row* row = spell_row_of(spell_id);
		return row == nullptr ? std::string_view{} : std::string_view{row->launch};
	}

	std::string_view spell_shot_launch(std::string_view spell_id)
	{
		const spell_row* row = spell_row_of(spell_id);
		return row == nullptr ? std::string_view{} : std::string_view{row->shot_launch};
	}

	std::string_view spell_burst_launch(std::string_view spell_id)
	{
		const spell_row* row = spell_row_of(spell_id);
		return row == nullptr ? std::string_view{} : std::string_view{row->burst_launch};
	}

	std::string_view spell_impact(std::string_view spell_id)
	{
		const spell_row* row = spell_row_of(spell_id);
		return row == nullptr ? std::string_view{} : std::string_view{row->impact};
	}

	std::string_view spell_field_loop(std::string_view spell_id)
	{
		const spell_row* row = spell_row_of(spell_id);
		return row == nullptr ? std::string_view{} : std::string_view{row->field_loop};
	}

	std::string_view effect_voice(std::string_view effect_id)
	{
		const auto found = store().effect_sounds.find(std::string{effect_id});
		return found == store().effect_sounds.end() ? std::string_view{} : std::string_view{found->second};
	}

	std::string_view creature(std::string_view internal_name, creature_sound action)
	{
		const binding_store& data = store();
		const auto found = data.creatures.find(std::string{internal_name});
		if (found == data.creatures.end())
		{
			return {};
		}
		return found->second[static_cast<std::size_t>(action)];
	}

	std::string_view character(character_sound action, int sex)
	{
		const binding_store& data = store();
		const std::size_t index = static_cast<std::size_t>(action);
		const std::size_t sex_index = sex == sex_male ? 0 : 1;
		return data.character[index][sex_index];
	}

	std::string_view weapon_swing(weapon_class weapon)
	{
		return store().swing[static_cast<std::size_t>(weapon)];
	}

	std::string_view weapon_hit(weapon_class weapon)
	{
		return store().hit[static_cast<std::size_t>(weapon)];
	}

	weapon_class weapon_class_for_model(std::string_view model)
	{
		const binding_store& data = store();
		const auto found = data.weapon_by_model.find(std::string{model});
		return found != data.weapon_by_model.end() ? found->second : weapon_class::none;
	}

	std::string_view event(std::string_view event_name)
	{
		const binding_store& data = store();
		const auto found = data.events.find(std::string{event_name});
		return found != data.events.end() ? std::string_view{found->second} : std::string_view{};
	}

	std::string_view music_for_map(std::string_view map_internal_name)
	{
		const binding_store& data = store();
		const music_track* fallback = nullptr;
		for (const music_track& track : data.music)
		{
			if (track.fallback && fallback == nullptr)
			{
				fallback = &track;
			}
			for (const std::string& prefix : track.map_prefixes)
			{
				if (!prefix.empty() && map_internal_name.starts_with(prefix))
				{
					return track.id; // first match wins, like the original's memcmp chain
				}
			}
		}
		return fallback != nullptr ? std::string_view{fallback->id} : std::string_view{};
	}

	std::size_t creature_count()
	{
		return store().creatures.size();
	}

	std::size_t event_count()
	{
		return store().events.size();
	}

} // namespace hb::client::sound_bindings
