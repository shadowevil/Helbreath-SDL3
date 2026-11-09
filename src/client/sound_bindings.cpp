#include "sound_bindings.h"

#include "asset_archives.h"
#include "client_config.h"
#include "sound_catalog.h" // to warn when a binding names an id the catalog never declared

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <random>
#include <string>

namespace hb::client::sound_bindings
{
	// A free-function API (sound_bindings.h), so the store accessor and loaders have no class to belong to.
	namespace
	{

		binding_store& store()
		{
			static binding_store data;
			return data;
		}

		// Main-thread only: every pick_variant / event_random caller runs on the UI thread (the only other client
		// threads are the renderer, the network and the bake workers, none of which play sounds).
		// The variant pick's engine: quality of randomness does not matter, only that a swing does not repeat a pattern.
		std::mt19937& variant_engine()
		{
			static std::mt19937 engine{std::random_device{}()};
			return engine;
		}

		[[nodiscard]] weapon_class parse_weapon_class(std::string_view text)
		{
			for (const auto& [name, weapon] : weapon_class_names)
			{
				if (text == name)
				{
					return weapon;
				}
			}
			return weapon_class::none;
		}

		// A binding is one id or a list of them (the original had several call sites under one case); a list is
		// kept whole and one entry is picked at random on every play (user, 2026-11-08: "Random pick").
		[[nodiscard]] sound_variants variants_of(const nlohmann::json& node)
		{
			sound_variants out;
			if (node.is_string())
			{
				out.push_back(node.get<std::string>());
			}
			else if (node.is_array())
			{
				for (const auto& item : node)
				{
					out.push_back(item.get<std::string>());
				}
			}
			return out;
		}

		// One variant, fresh each call; an empty binding is silent.
		[[nodiscard]] std::string_view pick_variant(const sound_variants& variants)
		{
			if (variants.empty())
			{
				return {};
			}
			std::uniform_int_distribution<std::size_t> pick(0, variants.size() - 1);
			return variants[pick(variant_engine())];
		}

		[[nodiscard]] nlohmann::json parse_manifest(const asset_archives& archives, std::string_view entry)
		{
			const std::vector<std::uint8_t> bytes = archives.read_data(entry);
			if (bytes.empty())
			{
				log::warning("sound bindings: manifest missing: {}", entry);
				return {};
			}
			try
			{
				return client_config::parse_with_comments(bytes.begin(), bytes.end());
			}
			catch (const std::exception& error)
			{
				log::error("sound bindings: parse failed ({}): {}", entry, error.what());
				return {};
			}
		}

		// A row naming a sound the catalog never declared is reported: play() no-ops on it, so a binding
		// typo is otherwise invisible.
		void warn_if_undeclared(const std::string& id, std::string_view where)
		{
			if (!id.empty() && sound_catalog::get(id) == nullptr)
			{
				log::warning("sound bindings: {} names '{}', which sounds.json does not declare", where, id);
			}
		}

		// Fills one weapon table (swing or hit), then its default into every class the table left blank, so an
		// unresolved weapon still sounds.
		void load_weapon_table(const nlohmann::json& document, std::string_view key, std::string_view default_key,
		                       std::array<std::string, weapon_class_count>& out)
		{
			if (document.contains(key))
			{
				for (const auto& entry : document.at(key))
				{
					const weapon_class weapon = parse_weapon_class(entry.value("weapon_class", std::string{}));
					out[static_cast<std::size_t>(weapon)] = entry.value("sound", std::string{});
				}
			}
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
		}

		void load_creatures(const asset_archives& archives, binding_store& data)
		{
			const nlohmann::json document = parse_manifest(archives, monster_sounds_entry);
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
						row[i] = variants_of(entry.at(creature_keys[i]));
					}
				}
				data.creatures.emplace(name, std::move(row));
			}
		}

		void load_character(const asset_archives& archives, binding_store& data)
		{
			const nlohmann::json document = parse_manifest(archives, character_sounds_entry);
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
					data.character[index][male_sex_index] = entry.value("male", std::string{});
					data.character[index][female_sex_index] = entry.value("female", std::string{});
				}
			}
			load_weapon_table(document, "attack_by_weapon", "attack_default", data.swing);
			load_weapon_table(document, "hit_by_weapon", "hit_default", data.hit);
			// the named one-shots that ride the character set (an arrow's flight, a failed action)
			if (document.contains("misc"))
			{
				for (const auto& [name, sound] : document.at("misc").items())
				{
					if (sound.is_string())
					{
						data.character_misc.emplace(name, sound.get<std::string>());
					}
				}
			}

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
			const nlohmann::json document = parse_manifest(archives, event_sounds_entry);
			if (document.is_null())
			{
				return;
			}
			for (const std::string_view group : event_groups)
			{
				if (!document.contains(group))
				{
					continue;
				}
				for (const auto& entry : document.at(group))
				{
					if (!entry.contains("event") || !entry.contains("sound"))
					{
						continue;
					}
					// "sound" is one id, or an array of variants that event_random() picks between
					const std::string event_name = entry.at("event").get<std::string>();
					const nlohmann::json& sound = entry.at("sound");
					std::vector<std::string> variants;
					if (sound.is_string())
					{
						variants.push_back(sound.get<std::string>());
					}
					else if (sound.is_array())
					{
						for (const auto& variant : sound)
						{
							variants.push_back(variant.get<std::string>());
						}
					}
					for (const std::string& variant : variants)
					{
						warn_if_undeclared(variant, "event '" + event_name + "'");
					}
					if (!variants.empty())
					{
						data.events.emplace(event_name, std::move(variants));
					}
				}
			}
		}

		void load_music(const asset_archives& archives, binding_store& data)
		{
			const nlohmann::json document = parse_manifest(archives, music_entry);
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

		// spell_sounds.json: "spells" (a spell's own sounds) and "effects" (a voice per EFFECT, for layers).
		void load_spells(const asset_archives& archives, binding_store& data)
		{
			const nlohmann::json document = parse_manifest(archives, spell_sounds_entry);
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
					const auto read = [&](std::string_view key, sound_variants& out)
					{
						if (entry.contains(key))
						{
							const std::string key_text(key);
							out = variants_of(entry.at(key));
							for (const std::string& id : out)
							{
								warn_if_undeclared(id, "spell '" + spell + "' " + key_text);
							}
						}
					};
					read("launch", row.launch);
					read("shot_launch", row.shot_launch);
					read("burst_launch", row.burst_launch);
					read("impact", row.impact);
					read("field_loop", row.field_loop);
					// bound as both, the first shot would sound twice - once for the cast, once for itself
					if (!row.launch.empty() && row.launch == row.shot_launch)
					{
						log::warning("sound bindings: spell '{}' binds '{}' as both launch and shot_launch - its first "
						             "shot will sound it twice", spell, row.launch.front());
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
					sound_variants sounds = variants_of(entry.at("sound"));
					for (const std::string& id : sounds)
					{
						warn_if_undeclared(id, "effect '" + effect + "'");
					}
					data.effect_sounds[effect] = std::move(sounds);
				}
			}
		}

		// One field of a spell's row; empty when the manifest binds that spell nothing at all.
		[[nodiscard]] std::string_view spell_sound(std::string_view spell_id, sound_variants spell_row::* field)
		{
			const auto found = store().spells.find(std::string{spell_id});
			return found == store().spells.end() ? std::string_view{} : pick_variant(found->second.*field);
		}

		// object_sounds.json: "loops", one held voice per object of a gameobject type
		void load_objects(const asset_archives& archives, binding_store& data)
		{
			const nlohmann::json document = parse_manifest(archives, object_sounds_entry);
			if (!document.contains("loops"))
			{
				return;
			}
			for (const auto& entry : document.at("loops"))
			{
				if (entry.contains("gameobject_id") && entry.contains("sound"))
				{
					std::string sound = entry.at("sound").get<std::string>();
					warn_if_undeclared(sound, object_sounds_entry);
					data.object_loops.emplace(entry.at("gameobject_id").get<std::uint32_t>(), std::move(sound));
				}
			}
		}

	} // namespace

	bool load(const asset_archives& archives)
	{
		binding_store& data = store();
		data = binding_store{};
		load_creatures(archives, data);
		load_character(archives, data);
		load_events(archives, data);
		load_music(archives, data);
		load_spells(archives, data);
		load_objects(archives, data);
		log::info("sound bindings loaded: {} creature(s), {} event(s), {} music track(s), {} spell(s), "
		          "{} effect voice(s)",
		          data.creatures.size(), data.events.size(), data.music.size(), data.spells.size(),
		          data.effect_sounds.size());
		return !data.creatures.empty() || !data.events.empty();
	}

	std::string_view spell_launch(std::string_view spell_id)
	{
		return spell_sound(spell_id, &spell_row::launch);
	}

	std::string_view spell_shot_launch(std::string_view spell_id)
	{
		return spell_sound(spell_id, &spell_row::shot_launch);
	}

	std::string_view spell_burst_launch(std::string_view spell_id)
	{
		return spell_sound(spell_id, &spell_row::burst_launch);
	}

	std::string_view spell_impact(std::string_view spell_id)
	{
		return spell_sound(spell_id, &spell_row::impact);
	}

	std::string_view spell_field_loop(std::string_view spell_id)
	{
		return spell_sound(spell_id, &spell_row::field_loop);
	}

	std::string_view character_misc(std::string_view name)
	{
		const auto found = store().character_misc.find(std::string{name});
		return found == store().character_misc.end() ? std::string_view{} : std::string_view{found->second};
	}

	std::string_view object_loop(std::uint32_t gameobject_id)
	{
		const auto found = store().object_loops.find(gameobject_id);
		return found == store().object_loops.end() ? std::string_view{} : std::string_view{found->second};
	}

	std::string_view effect_voice(std::string_view effect_id)
	{
		const auto found = store().effect_sounds.find(std::string{effect_id});
		return found == store().effect_sounds.end() ? std::string_view{} : pick_variant(found->second);
	}

	std::string_view creature(std::string_view internal_name, creature_sound action)
	{
		const binding_store& data = store();
		const auto found = data.creatures.find(std::string{internal_name});
		if (found == data.creatures.end())
		{
			return {};
		}
		return pick_variant(found->second[static_cast<std::size_t>(action)]);
	}

	std::string_view character(character_sound action, int sex)
	{
		const binding_store& data = store();
		const std::size_t index = static_cast<std::size_t>(action);
		const std::size_t sex_index = sex == static_cast<int>(male_sex_index) ? male_sex_index : female_sex_index;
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
		return found != data.events.end() ? std::string_view{found->second.front()} : std::string_view{};
	}

	std::string_view event_random(std::string_view event_name)
	{
		const binding_store& data = store();
		const auto found = data.events.find(std::string{event_name});
		if (found == data.events.end())
		{
			return {};
		}
		const std::vector<std::string>& variants = found->second;
		std::uniform_int_distribution<std::size_t> pick(0, variants.size() - 1);
		return variants[pick(variant_engine())];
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

} // namespace hb::client::sound_bindings
