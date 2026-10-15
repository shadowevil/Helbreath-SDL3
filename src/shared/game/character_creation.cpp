#include "shared/game/character_creation.h"

#include "shared/game/appearance.h"
#include "shared/game/item.h"
#include "shared/game/spawn.h"
#include "shared/util/log.h"

#include <algorithm>
#include <array>
#include <utility>

namespace hb::shared::game
{

	namespace
	{
		// Whether hb_world appearance_colors holds the look's skin, hair and underwear ids for their usages (HB-0442).
		bool colors_exist(hb::shared::db::database& world, const appearance& look)
		{
			const std::array picked = {std::pair{appearance_usage::skin, look.skin},
			                           std::pair{appearance_usage::hair, look.hair_color},
			                           std::pair{appearance_usage::underwear, look.underwear_color}};
			for (const auto& [kind, id] : picked)
			{
				const std::int64_t found = world.count(
					"appearance_colors", {{"usage", static_cast<std::int64_t>(kind)}, {"id", static_cast<std::int64_t>(id)}});
				if (found != 1)
				{
					return false;
				}
			}
			return true;
		}
	} // namespace

	bool is_valid_name(const std::string& name)
	{
		if (name.size() < hb::shared::net::account_name_min_size || name.size() > hb::shared::net::account_name_size)
		{
			return false;
		}
		return std::all_of(name.begin(), name.end(), [](char character)
		                   { return (character >= 'a' && character <= 'z') ||
		                            (character >= 'A' && character <= 'Z') ||
		                            (character >= '0' && character <= '9'); });
	}

	created_character create_character(hb::shared::db::database& player, hb::shared::db::database& world,
	                                   std::int64_t account_id, const hb::shared::net::character_create_request& request,
	                                   std::int64_t created_at)
	{
		using result = hb::shared::net::character_create_result;
		created_character outcome;

		// Re-validated here against the creation rule (each stat in [base, base+creation_points], summing to
		// base*count+creation_points), never against an archetype preset - a preset is only a client-side starting fill.
		int stat_sum = 0;
		bool stats_in_range = true;
		for (const std::uint8_t stat : request.stats)
		{
			stat_sum += stat;
			stats_in_range = stats_in_range &&
			                 stat >= hb::shared::net::character_stat_base &&
			                 stat <= hb::shared::net::character_stat_base + hb::shared::net::character_creation_points;
		}
		if (!is_valid_name(request.name) || !is_valid(request.look) || !colors_exist(world, request.look) ||
		    !stats_in_range || stat_sum != hb::shared::net::character_stat_creation_sum)
		{
			log::info("character create rejected (invalid input): '{}'", request.name);
			outcome.result = result::invalid_input;
			return outcome;
		}

		if (player.count("characters", {{"account_id", account_id}}) >=
		    static_cast<std::int64_t>(hb::shared::net::character_slot_count))
		{
			outcome.result = result::account_full;
			return outcome;
		}
		if (player.count("characters", {{"name", request.name}}) != 0)
		{
			outcome.result = result::name_taken;
			return outcome;
		}

		// The starting map's id, read from world at create time and never cached at boot. Without it there is no
		// position to write, so no character.
		const hb::shared::db::row_set starting_rows =
			world.select_rows("maps", {"id"}, {{"internal_name", std::string(starting_map_name)}}, 1);
		if (starting_rows.empty())
		{
			log::error("character create refused for '{}': starting map '{}' is not in hb_world", request.name,
			           starting_map_name);
			return outcome;
		}
		const std::int64_t starting_map_id = starting_rows[0].int64(starting_rows.column("id"));

		// HB-0489: every mastery a new character starts above 0 (the resistances), read at create time like the map.
		const hb::shared::db::row_set mastery_rows = world.select_rows("masteries", {"id", "start_mastery"}, {});
		if (world.last_failure().kind != hb::shared::db::failure_kind::none)
		{
			log::error("character create refused for '{}': the hb_world mastery roster could not be read", request.name);
			return outcome;
		}

		// The character row and its starting-position row are written atomically: a character
		// must never exist without a position the world server can read.
		hb::shared::db::database::transaction guard(player);

		const std::int64_t row_id = player.insert(
			"characters",
			{{"account_id", account_id},
		     {"name", request.name},
		     {"sex", static_cast<std::int64_t>(request.look.sex)},
		     {"skin", static_cast<std::int64_t>(request.look.skin)},
		     {"hair_style", static_cast<std::int64_t>(request.look.hair_style)},
		     {"hair_color", static_cast<std::int64_t>(request.look.hair_color)},
		     {"underwear_color", static_cast<std::int64_t>(request.look.underwear_color)},
		     {"strength", static_cast<std::int64_t>(request.stats[0])},
		     {"vitality", static_cast<std::int64_t>(request.stats[1])},
		     {"dexterity", static_cast<std::int64_t>(request.stats[2])},
		     {"intelligence", static_cast<std::int64_t>(request.stats[3])},
		     {"magic", static_cast<std::int64_t>(request.stats[4])},
		     {"spirit", static_cast<std::int64_t>(request.stats[5])},
		     {"agility", static_cast<std::int64_t>(request.stats[6])},
		     {"unspent_stat_points", static_cast<std::int64_t>(0)},
		     // charisma was dropped from the stat lineup (see migration 0010) but its column is still NOT NULL, so
		     // write the base floor to satisfy the constraint; it is orphaned - never read or shown again.
		     {"charisma", static_cast<std::int64_t>(hb::shared::net::character_stat_base)},
		     {"created_at", created_at}});
		if (row_id < 0)
		{
			// the UNIQUE constraint also backstops creation races
			outcome.result = player.count("characters", {{"name", request.name}}) != 0 ? result::name_taken
			                                                                          : result::server_error;
			return outcome;
		}

		// A new character is parked at the starting map's initial point (sentinel position),
		// resolved to a concrete tile by the world server at entry.
		const std::int64_t position_id = player.insert(
			"character_position",
			{{"character_id", row_id},
		     {"map_id", starting_map_id},
		     {"x", static_cast<std::int64_t>(position_use_initial_point)},
		     {"y", static_cast<std::int64_t>(position_use_initial_point)},
		     {"direction", static_cast<std::int64_t>(default_spawn_direction)}});
		if (position_id < 0)
		{
			log::error("character create: failed to store starting position for '{}'", request.name);
			return outcome;
		}
		const hb::shared::db::column_index mastery_id_column = mastery_rows.column("id");
		const hb::shared::db::column_index start_column = mastery_rows.column("start_mastery");
		for (const hb::shared::db::row_set::row_view mastery : mastery_rows)
		{
			const std::int64_t start_mastery = mastery.int64(start_column);
			if (start_mastery <= 0)
			{
				continue; // no row = 0
			}
			const std::int64_t written = player.insert(
				"character_masteries", {{"character_id", row_id},
			                            {"mastery_id", mastery.int64(mastery_id_column)},
			                            {"mastery", start_mastery},
			                            {"progress", std::int64_t{0}}});
			if (written < 0)
			{
				log::error("character create: failed to store starting mastery {} for '{}'",
				           mastery.int64(mastery_id_column), request.name);
				return outcome;
			}
		}
		if (!guard.commit())
		{
			log::error("character create: failed to commit '{}'", request.name);
			return outcome;
		}

		log::info("character created: '{}' (id {}, account {})", request.name, row_id, account_id);
		outcome.result = result::ok;
		outcome.character_id = row_id;
		return outcome;
	}

} // namespace hb::shared::game
