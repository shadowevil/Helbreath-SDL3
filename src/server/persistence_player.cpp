#include "persistence_player.h"

#include <string>
#include <utility>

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

	write_op item_row_insert(std::int64_t guid, hb::shared::db::fields values)
	{
		const std::string key(player_items_key);
		values[key] = guid;
		return write_op{write_kind::insert, hb::shared::db::schema_kind::player, std::string(player_items_table),
		                std::move(values), {{key, guid}}};
	}

	write_op item_row_update(std::uint64_t guid, hb::shared::db::fields values)
	{
		return write_op{write_kind::update, hb::shared::db::schema_kind::player, std::string(player_items_table),
		                std::move(values), {{std::string(player_items_key), static_cast<std::int64_t>(guid)}}};
	}

	write_op item_row_remove(std::uint64_t guid)
	{
		return write_op{write_kind::remove, hb::shared::db::schema_kind::player, std::string(player_items_table),
		                {}, {{std::string(player_items_key), static_cast<std::int64_t>(guid)}}};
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

	write_op character_row_update(std::int64_t character_id, hb::shared::db::fields values)
	{
		return write_op{write_kind::update, hb::shared::db::schema_kind::player, std::string(characters_table),
		                std::move(values), {{"id", character_id}}};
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

	write_op buyback_row_insert(std::int64_t id, hb::shared::db::fields values)
	{
		const std::string key(buyback_history_key);
		values[key] = id;
		return write_op{write_kind::insert, hb::shared::db::schema_kind::gamedata,
		                std::string(buyback_history_table), std::move(values), {{key, id}}};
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
