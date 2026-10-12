#include "server/scripts/entity/attack_modules/spellcasting_module.h"

#include <algorithm>
#include <array>
#include <format>
#include <type_traits>
#include <utility>

namespace hb::server::scripts
{

	namespace
	{

		// The keys a spell object may hold, for the unknown-key fault.
		constexpr std::array<std::string_view, 7> spell_keys = {"spell_id",       "from_tiles",       "to_tiles",
		                                                        "chance_percent", "aim_behind_tiles", "aim_behind_random",
		                                                        "cooldown_ms"};

		// A whole-number key of one spell object into `target`, inside [low, high]; absent keeps what it holds.
		bool read_spell_number(const nlohmann::json& object, std::string_view key, std::int64_t low, std::int64_t high,
		                       std::string& fault, auto& target)
		{
			const auto found = object.find(key);
			if (found == object.end())
			{
				return true;
			}
			if (!is_whole_number_in(*found, low, high))
			{
				fault = std::format("'spells' entry key '{}' must be a whole number from {} to {}", key, low, high);
				return false;
			}
			target = static_cast<std::remove_reference_t<decltype(target)>>(found->template get<std::int64_t>());
			return true;
		}

		bool read_spell(const nlohmann::json& object, spell_setting& spell, std::string& fault)
		{
			using settings = spellcasting_settings;
			if (!object.is_object())
			{
				fault = "'spells' holds objects, one per spell";
				return false;
			}
			for (auto entry = object.begin(); entry != object.end(); ++entry)
			{
				if (std::ranges::find(spell_keys, std::string_view(entry.key())) == spell_keys.end())
				{
					fault = std::format("'spells' entry has an unknown key '{}'", entry.key());
					return false;
				}
			}
			if (const auto random = object.find("aim_behind_random"); random != object.end())
			{
				if (!random->is_boolean())
				{
					fault = "'spells' entry key 'aim_behind_random' must be true or false";
					return false;
				}
				spell.aim_behind_random = random->get<bool>();
			}
			return read_spell_number(object, "spell_id", settings::min_spell_id, settings::max_spell_id, fault,
			                         spell.spell_id) &&
			       read_spell_number(object, "from_tiles", reach_band::adjacent_tiles, settings::max_cast_tiles, fault,
			                         spell.from_tiles) &&
			       read_spell_number(object, "to_tiles", reach_band::adjacent_tiles, settings::max_cast_tiles, fault,
			                         spell.to_tiles) &&
			       read_spell_number(object, "chance_percent", settings::min_chance_percent,
			                         attack_option::certain_percent, fault, spell.chance_percent) &&
			       read_spell_number(object, "aim_behind_tiles", 0, settings::max_aim_behind_tiles, fault,
			                         spell.aim_behind_tiles) &&
			       read_spell_number(object, "cooldown_ms", 0, settings::max_cooldown_ms, fault, spell.cooldown_ms);
		}

	} // namespace

	spell_setting spell_setting::of(const spell_default& shipped)
	{
		return {.spell_id = shipped.spell.id,
		        .from_tiles = shipped.from_tiles,
		        .to_tiles = shipped.to_tiles,
		        .chance_percent = shipped.chance_percent,
		        .aim_behind_tiles = shipped.aim_behind_tiles,
		        .aim_behind_random = shipped.aim_behind_random,
		        .cooldown_ms = shipped.cooldown_ms};
	}

	spellcasting_settings::spellcasting_settings(std::span<const spell_default> shipped)
	{
		for (const spell_default& spell : shipped)
		{
			spells.push_back(spell_setting::of(spell));
		}
	}

	bool spellcasting_settings::list_field::read(const nlohmann::json& value, spellcasting_settings& settings,
	                                             std::string& fault) const
	{
		if (!value.is_array() || value.size() > max_spells)
		{
			fault = std::format("'spells' must be a list of at most {} spells", max_spells);
			return false;
		}
		std::vector<spell_setting> read_spells;
		for (const nlohmann::json& object : value)
		{
			spell_setting spell;
			if (!read_spell(object, spell, fault))
			{
				return false;
			}
			read_spells.push_back(spell);
		}
		settings.spells = std::move(read_spells);
		return true;
	}

	void spellcasting_settings::list_field::write(nlohmann::ordered_json& document,
	                                              const spellcasting_settings& settings) const
	{
		nlohmann::ordered_json list = nlohmann::ordered_json::array();
		for (const spell_setting& spell : settings.spells)
		{
			list.push_back({{"spell_id", spell.spell_id},
			                {"from_tiles", spell.from_tiles},
			                {"to_tiles", spell.to_tiles},
			                {"chance_percent", spell.chance_percent},
			                {"aim_behind_tiles", spell.aim_behind_tiles},
			                {"aim_behind_random", spell.aim_behind_random},
			                {"cooldown_ms", spell.cooldown_ms}});
		}
		document[std::string(key)] = std::move(list);
	}

	bool spellcasting_settings::check(std::string& fault) const
	{
		for (const spell_setting& spell : spells)
		{
			if (spell.from_tiles > spell.to_tiles)
			{
				fault = std::format("'spells' entry {}: 'from_tiles' must not be greater than 'to_tiles'", spell.spell_id);
				return false;
			}
			if (spell.spell_id < min_spell_id)
			{
				fault = "'spells' entry needs a 'spell_id'";
				return false;
			}
			if (spell.chance_percent < min_chance_percent)
			{
				fault = std::format("'spells' entry {} needs a 'chance_percent'", spell.spell_id);
				return false;
			}
		}
		return true;
	}

	void add_spell_attacks(attack_list& attacks, const spellcasting_settings& settings)
	{
		for (const spell_setting& spell : settings.spells)
		{
			attack_option option{.kind = attack_kind::spell,
			                     .spell_id = spell.spell_id,
			                     .reach = {.min_tiles = spell.from_tiles, .max_tiles = spell.to_tiles},
			                     .cast_with_swing = true,
			                     .cooldown_ms = spell.cooldown_ms,
			                     .chance_percent = spell.chance_percent};
			if (spell.aim_behind_tiles > 0)
			{
				option.aim = spell.aim_behind_random ? aim_past_mode::up_to : aim_past_mode::exactly;
				option.aim_past_tiles = spell.aim_behind_tiles;
			}
			attacks.add(option);
		}
	}

} // namespace hb::server::scripts
