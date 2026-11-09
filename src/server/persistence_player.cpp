#include "persistence_player.h"

#include "item_affix.h"
#include "persistence_provenance.h"

#include "shared/util/log.h"

#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

namespace hb::server
{

	bool row_id_sequence::seed(std::int64_t stored_max)
	{
		if (stored_max < 0)
		{
			m_next = 0;
			return false;
		}
		m_next = stored_max + 1;
		return true;
	}

	std::int64_t row_id_sequence::take()
	{
		return m_next++;
	}

	write_unit atomic_unit(std::string_view label)
	{
		write_unit unit;
		unit.label = std::string(label);
		unit.atomic = true;
		return unit;
	}

	write_op item_row_insert(std::int64_t row_id, hb::shared::game::item_uiid link, hb::shared::db::fields values)
	{
		const std::string key(player_items_key);
		values[key] = row_id;
		values[std::string(item_provenance_link)] = link_cell(link);
		return write_op{write_kind::insert, hb::shared::db::schema_kind::player, std::string(player_items_table),
		                std::move(values), {{key, row_id}}};
	}

	write_op item_row_update(std::uint64_t row_id, hb::shared::db::fields values)
	{
		if (values.erase(std::string(item_provenance_link)) > 0)
		{
			log::error("item rows: an update of row {} named its provenance link - dropped (item_row_link sets it)", row_id);
		}
		return write_op{write_kind::update, hb::shared::db::schema_kind::player, std::string(player_items_table),
		                std::move(values), {{std::string(player_items_key), static_cast<std::int64_t>(row_id)}}};
	}

	write_op item_row_link(std::uint64_t row_id, hb::shared::game::item_uiid link)
	{
		return write_op{write_kind::update, hb::shared::db::schema_kind::player, std::string(player_items_table),
		                {{std::string(item_provenance_link), link_cell(link)}},
		                {{std::string(player_items_key), static_cast<std::int64_t>(row_id)}}};
	}

	write_op item_row_remove(std::uint64_t row_id)
	{
		return write_op{write_kind::remove, hb::shared::db::schema_kind::player, std::string(player_items_table),
		                {}, {{std::string(player_items_key), static_cast<std::int64_t>(row_id)}}};
	}

	write_op spell_row_insert(std::int64_t account_id, std::int64_t character_id, int spell_id)
	{
		const auto spell = static_cast<std::int64_t>(spell_id);
		return write_op{write_kind::insert,
		                hb::shared::db::schema_kind::player,
		                std::string(character_spells_table),
		                {{"account_id", account_id}, {"character_id", character_id}, {"spell_id", spell}},
		                {{"character_id", character_id}, {"spell_id", spell}}};
	}

	write_op spell_row_remove(std::int64_t character_id, int spell_id)
	{
		return write_op{write_kind::remove, hb::shared::db::schema_kind::player, std::string(character_spells_table),
		                {}, {{"character_id", character_id}, {"spell_id", static_cast<std::int64_t>(spell_id)}}};
	}

	write_op mastery_row_overwrite(std::int64_t character_id, int mastery_id, int mastery, std::int64_t progress)
	{
		static const row_shape shape{hb::shared::db::schema_kind::player,
		                             std::string(character_masteries_table),
		                             {"character_id", "mastery_id", "mastery", "progress"},
		                             {"character_id", "mastery_id"}};
		return shaped_row(write_kind::overwrite, shape,
		                  {character_id, static_cast<std::int64_t>(mastery_id), static_cast<std::int64_t>(mastery),
		                   progress});
	}

	write_op profession_row_insert(std::int64_t character_id, std::int64_t profession_id, int skill,
	                               std::int64_t progress, std::int64_t learned_at)
	{
		return write_op{write_kind::insert,
		                hb::shared::db::schema_kind::player,
		                std::string(character_professions_table),
		                {{"character_id", character_id},
		                 {"profession_id", profession_id},
		                 {"skill", static_cast<std::int64_t>(skill)},
		                 {"progress", progress},
		                 {"learned_at", learned_at}},
		                {{"character_id", character_id}, {"profession_id", profession_id}}};
	}

	write_op profession_row_update(std::int64_t character_id, std::int64_t profession_id, int skill,
	                               std::int64_t progress)
	{
		return write_op{write_kind::update,
		                hb::shared::db::schema_kind::player,
		                std::string(character_professions_table),
		                {{"skill", static_cast<std::int64_t>(skill)}, {"progress", progress}},
		                {{"character_id", character_id}, {"profession_id", profession_id}}};
	}

	write_op profession_row_remove(std::int64_t character_id, std::int64_t profession_id)
	{
		return write_op{write_kind::remove,
		                hb::shared::db::schema_kind::player,
		                std::string(character_professions_table),
		                {},
		                {{"character_id", character_id}, {"profession_id", profession_id}}};
	}

	write_op recipe_row_insert(std::int64_t character_id, std::int64_t recipe_id, std::int64_t learned_at)
	{
		return write_op{write_kind::insert,
		                hb::shared::db::schema_kind::player,
		                std::string(character_recipes_table),
		                {{"character_id", character_id}, {"recipe_id", recipe_id}, {"learned_at", learned_at}},
		                {{"character_id", character_id}, {"recipe_id", recipe_id}}};
	}

	write_op placed_object_row_insert(std::int64_t id, std::int64_t owner_character_id, std::int64_t gameobject_id,
	                                  std::int64_t map_id, int x, int y, std::int64_t source_item_id,
	                                  std::int64_t expires_at)
	{
		return write_op{write_kind::insert,
		                hb::shared::db::schema_kind::player,
		                std::string(placed_gameobjects_table),
		                {{"id", id},
		                 {"owner_character_id", owner_character_id},
		                 {"gameobject_id", gameobject_id},
		                 {"map_id", map_id},
		                 {"x_pos", static_cast<std::int64_t>(x)},
		                 {"y_pos", static_cast<std::int64_t>(y)},
		                 {"source_item_id", source_item_id},
		                 {"expires_at", expires_at}},
		                {{"id", id}}};
	}

	write_op placed_object_rows_remove_for(std::int64_t owner_character_id, std::int64_t source_item_id)
	{
		return write_op{write_kind::remove,
		                hb::shared::db::schema_kind::player,
		                std::string(placed_gameobjects_table),
		                {},
		                {{"owner_character_id", owner_character_id}, {"source_item_id", source_item_id}}};
	}

	write_op placed_object_row_remove(std::int64_t id)
	{
		return write_op{write_kind::remove,
		                hb::shared::db::schema_kind::player,
		                std::string(placed_gameobjects_table),
		                {},
		                {{"id", id}}};
	}

	write_op character_row_update(std::int64_t character_id, hb::shared::db::fields values)
	{
		return write_op{write_kind::update, hb::shared::db::schema_kind::player, std::string(characters_table),
		                std::move(values), {{"id", character_id}}};
	}

	write_op account_row_update(std::int64_t account_id, hb::shared::db::fields values)
	{
		return write_op{write_kind::update, hb::shared::db::schema_kind::player, std::string(accounts_table),
		                std::move(values), {{std::string(accounts_key), account_id}}};
	}

	write_op position_row_update(std::int64_t character_id, hb::shared::db::fields values)
	{
		return write_op{write_kind::update, hb::shared::db::schema_kind::player,
		                std::string(character_position_table), std::move(values), {{"character_id", character_id}}};
	}

	write_op position_row_overwrite(std::int64_t character_id, std::int64_t map_id, std::int64_t x, std::int64_t y,
	                                std::int64_t direction)
	{
		static const row_shape shape{hb::shared::db::schema_kind::player,
		                             std::string(character_position_table),
		                             {"character_id", "map_id", "x", "y", "direction"},
		                             {"character_id"}};
		return shaped_row(write_kind::overwrite, shape, {character_id, map_id, x, y, direction});
	}

	write_op jail_row_overwrite(std::int64_t character_id, std::int64_t map_id, std::int64_t remaining_seconds)
	{
		static const row_shape shape{hb::shared::db::schema_kind::player, std::string(character_jail_table),
		                             {"character_id", "map_id", "remaining_seconds"}, {"character_id"}};
		return shaped_row(write_kind::overwrite, shape, {character_id, map_id, remaining_seconds});
	}

	write_op jail_row_remove(std::int64_t character_id)
	{
		return write_op{write_kind::remove, hb::shared::db::schema_kind::player, std::string(character_jail_table),
		                {}, {{"character_id", character_id}}};
	}

	write_op ability_timer_row_overwrite(std::int64_t character_id, std::int64_t active_until_unix_ms,
	                                     std::int64_t ready_at_unix_ms)
	{
		static const row_shape shape{hb::shared::db::schema_kind::gamedata, std::string(special_ability_timers_table),
		                             {"character_id", "active_until_unix_ms", "ready_at_unix_ms"}, {"character_id"}};
		return shaped_row(write_kind::overwrite, shape, {character_id, active_until_unix_ms, ready_at_unix_ms});
	}

	write_op ability_timer_row_remove(std::int64_t character_id)
	{
		return write_op{write_kind::remove, hb::shared::db::schema_kind::gamedata,
		                std::string(special_ability_timers_table), {}, {{"character_id", character_id}}};
	}

	write_op buyback_row_insert(std::int64_t id, hb::shared::db::fields values)
	{
		const std::string key(buyback_history_key);
		values[key] = id;
		return write_op{write_kind::insert, hb::shared::db::schema_kind::gamedata,
		                std::string(buyback_history_table), std::move(values), {{key, id}}};
	}

	std::vector<write_op> dead_affix_cleanup_ops(const std::vector<std::int64_t>& live_affix_ids)
	{
		using hb::shared::db::schema_kind;
		const std::string column(affix_id_column);
		const hb::shared::db::not_one_of kept{
			column, std::vector<hb::shared::db::value>(live_affix_ids.begin(), live_affix_ids.end())};
		std::vector<write_op> ops;
		for (const auto& [schema, table] : {std::pair{schema_kind::player, player_items_table},
		                                    std::pair{schema_kind::gamedata, ground_items_table},
		                                    std::pair{schema_kind::gamedata, buyback_history_table}})
		{
			write_op op{write_kind::update, schema, std::string(table), {{column, nullptr}}, {}};
			op.excluded = kept;
			ops.push_back(std::move(op));
		}
		return ops;
	}

	write_op buyback_row_update(std::int64_t id, hb::shared::db::fields values)
	{
		return write_op{write_kind::update, hb::shared::db::schema_kind::gamedata,
		                std::string(buyback_history_table), std::move(values), {{std::string(buyback_history_key), id}}};
	}

	write_op buyback_row_remove(std::int64_t id)
	{
		return write_op{write_kind::remove, hb::shared::db::schema_kind::gamedata,
		                std::string(buyback_history_table), {}, {{std::string(buyback_history_key), id}}};
	}

	write_op ground_row_insert(std::int64_t instance_id, hb::shared::db::fields values)
	{
		values["ground_instance_id"] = instance_id;
		return write_op{write_kind::insert, hb::shared::db::schema_kind::gamedata, std::string(ground_items_table),
		                std::move(values), {{"ground_instance_id", instance_id}}};
	}

	write_op ground_row_update(std::int64_t instance_id, hb::shared::db::fields values)
	{
		return write_op{write_kind::update, hb::shared::db::schema_kind::gamedata, std::string(ground_items_table),
		                std::move(values), {{"ground_instance_id", instance_id}}};
	}

	write_op ground_row_remove(std::int64_t instance_id)
	{
		return write_op{write_kind::remove, hb::shared::db::schema_kind::gamedata, std::string(ground_items_table),
		                {}, {{"ground_instance_id", instance_id}}};
	}

} // namespace hb::server
