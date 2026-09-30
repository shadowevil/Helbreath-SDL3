#include "persistence_character.h"

#include "persistence_player.h"

#include "shared/util/log.h"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <string>
#include <variant>

namespace hb::server
{

	namespace
	{
		using hb::shared::db::row;
		using hb::shared::db::schema_kind;

		// A NOT NULL integer cell. A missing column or another type throws, which the load turns into read_failed.
		[[nodiscard]] std::int64_t integer_cell(const row& stored, const std::string& column)
		{
			return std::get<std::int64_t>(stored.at(column));
		}

		[[nodiscard]] std::optional<std::int64_t> nullable_integer_cell(const row& stored, const std::string& column)
		{
			const hb::shared::db::value& cell = stored.at(column);
			if (std::holds_alternative<std::nullptr_t>(cell))
			{
				return std::nullopt;
			}
			return std::get<std::int64_t>(cell);
		}

		[[nodiscard]] stored_character_row parse_character_row(const row& stored)
		{
			stored_character_row parsed;
			parsed.account_id = integer_cell(stored, "account_id");
			parsed.name = std::get<std::string>(stored.at("name"));
			parsed.sex = integer_cell(stored, "sex");
			parsed.skin = integer_cell(stored, "skin");
			parsed.hair_style = integer_cell(stored, "hair_style");
			parsed.hair_color = integer_cell(stored, "hair_color");
			parsed.underwear_color = integer_cell(stored, "underwear_color");
			parsed.strength = integer_cell(stored, "strength");
			parsed.vitality = integer_cell(stored, "vitality");
			parsed.dexterity = integer_cell(stored, "dexterity");
			parsed.intelligence = integer_cell(stored, "intelligence");
			parsed.magic = integer_cell(stored, "magic");
			parsed.spirit = integer_cell(stored, "spirit");
			parsed.agility = integer_cell(stored, "agility");
			parsed.unspent_stat_points = integer_cell(stored, "unspent_stat_points");
			parsed.level = integer_cell(stored, "level");
			parsed.hunger = integer_cell(stored, "hunger");
			parsed.faction = integer_cell(stored, "faction");
			parsed.engagement = integer_cell(stored, "engagement");
			parsed.criminal_count = integer_cell(stored, "criminal_count");
			parsed.cur_hp = nullable_integer_cell(stored, "cur_hp");
			parsed.cur_mp = nullable_integer_cell(stored, "cur_mp");
			parsed.cur_sp = nullable_integer_cell(stored, "cur_sp");
			parsed.experience = integer_cell(stored, "experience");
			return parsed;
		}

		[[nodiscard]] stored_item parse_item(const row& stored)
		{
			stored_item parsed;
			parsed.guid = integer_cell(stored, "guid");
			parsed.item_id = integer_cell(stored, "item_id");
			parsed.quantity = integer_cell(stored, "quantity");
			parsed.location = integer_cell(stored, "location");
			parsed.pos_x = integer_cell(stored, "pos_x");
			parsed.pos_y = integer_cell(stored, "pos_y");
			parsed.pos_z = integer_cell(stored, "pos_z");
			parsed.current_durability = nullable_integer_cell(stored, "current_durability");
			parsed.usage_count = integer_cell(stored, "usage_count");
			return parsed;
		}

		[[nodiscard]] buyback_pool_row parse_buyback(const row& stored)
		{
			buyback_pool_row parsed;
			parsed.id = integer_cell(stored, "id");
			parsed.item_id = static_cast<int>(integer_cell(stored, "item_id"));
			parsed.quantity = static_cast<int>(integer_cell(stored, "quantity"));
			parsed.sale_value = static_cast<int>(integer_cell(stored, "sale_value"));
			if (const std::optional<std::int64_t> durability = nullable_integer_cell(stored, "current_durability"))
			{
				parsed.current_durability = static_cast<int>(*durability);
			}
			parsed.sold_at = integer_cell(stored, "sold_at");
			return parsed;
		}

		// The reads, in the order the enter uses them. Fills `loaded` and says how it ended; a failure leaves
		// whatever was filled for the caller to discard.
		[[nodiscard]] stored_character_status read_character(row_source& source, std::int64_t character_id,
		                                                     std::int64_t account_id, stored_character& loaded)
		{
			const auto character = source.select(
				schema_kind::player, std::string(characters_table),
				{"account_id", "name", "sex", "skin", "hair_style", "hair_color", "underwear_color", "strength",
				 "vitality", "dexterity", "intelligence", "magic", "spirit", "agility", "unspent_stat_points", "level",
				 "hunger", "faction", "engagement", "criminal_count", "cur_hp", "cur_mp", "cur_sp", "experience"},
				{{"id", character_id}});
			if (!character.has_value())
			{
				return stored_character_status::read_failed;
			}
			if (character->empty())
			{
				return stored_character_status::not_found;
			}
			// The login server authenticated, but the world never trusts that blindly - and reads nothing more of
			// another account's character.
			if (integer_cell(character->front(), "account_id") != account_id)
			{
				return stored_character_status::not_owned;
			}
			loaded.row = parse_character_row(character->front());

			const hb::shared::db::where by_character{{"character_id", character_id}};
			const auto position = source.select(schema_kind::player, std::string(character_position_table),
			                                    {"map_id", "x", "y", "direction"}, by_character);
			if (!position.has_value())
			{
				return stored_character_status::read_failed;
			}
			if (!position->empty())
			{
				const row& stored = position->front();
				loaded.position = stored_position{integer_cell(stored, "map_id"), integer_cell(stored, "x"),
				                                  integer_cell(stored, "y"), integer_cell(stored, "direction")};
			}

			const auto items = source.select(schema_kind::player, std::string(player_items_table),
			                                 {"guid", "item_id", "quantity", "location", "pos_x", "pos_y", "pos_z",
			                                  "current_durability", "usage_count"},
			                                 by_character);
			if (!items.has_value())
			{
				return stored_character_status::read_failed;
			}
			loaded.items.reserve(items->size());
			for (const row& stored : *items)
			{
				loaded.items.push_back(parse_item(stored));
			}

			const auto spells =
				source.select(schema_kind::player, std::string(character_spells_table), {"id", "spell_id"}, by_character);
			if (!spells.has_value())
			{
				return stored_character_status::read_failed;
			}
			for (const row& stored : *spells)
			{
				loaded.spells.push_back(stored_spell{integer_cell(stored, "id"), integer_cell(stored, "spell_id")});
			}

			const auto buyback = source.select(
				schema_kind::gamedata, std::string(buyback_history_table),
				{"id", "item_id", "quantity", "sale_value", "current_durability", "sold_at"},
				{{"account_id", account_id}, {"character_id", character_id}});
			if (!buyback.has_value())
			{
				return stored_character_status::read_failed;
			}
			for (const row& stored : *buyback)
			{
				loaded.buyback.push_back(parse_buyback(stored));
			}
			return stored_character_status::loaded;
		}
	} // namespace

	connection_row_source::connection_row_source(hb::shared::db::connection& connection)
		: m_connection(connection)
	{
	}

	std::optional<std::vector<hb::shared::db::row>> connection_row_source::select(
		hb::shared::db::schema_kind schema, const std::string& table, const std::vector<std::string>& columns,
		const hb::shared::db::where& condition)
	{
		std::vector<hb::shared::db::row> rows = m_connection.view(schema).select(table, columns, condition);
		// select clears the failure first, so a failure now is this read's own.
		if (m_connection.last_failure().kind != hb::shared::db::failure_kind::none)
		{
			return std::nullopt;
		}
		return rows;
	}

	stored_character load_stored_character(row_source& source, std::int64_t character_id, std::int64_t account_id)
	{
		stored_character loaded;
		try
		{
			loaded.status = read_character(source, character_id, account_id, loaded);
		}
		catch (const std::exception& failure)
		{
			log::error("preload: reading character {} failed: {}", character_id, failure.what());
			loaded.status = stored_character_status::read_failed;
		}
		if (loaded.status != stored_character_status::loaded)
		{
			// Nothing partial travels: the tick sees only why.
			const stored_character_status status = loaded.status;
			loaded = stored_character{};
			loaded.status = status;
		}
		return loaded;
	}

#ifdef DEF_CLAUDE_TESTING
	bool scripted_row_store::matches(const hb::shared::db::row& row, const hb::shared::db::where& condition)
	{
		return std::ranges::all_of(condition,
		                           [&row](const auto& wanted)
		                           {
			                           const auto cell = row.find(wanted.first);
			                           return cell != row.end() && cell->second == wanted.second;
		                           });
	}

	void scripted_row_store::apply(const write_op& op)
	{
		std::vector<hb::shared::db::row>& rows = m_tables[table_key{op.schema, op.table}];
		if (op.kind == write_kind::insert)
		{
			const bool landed = std::ranges::any_of(rows, [&op](const hb::shared::db::row& existing)
			                                        { return matches(existing, op.condition); });
			if (!landed)
			{
				rows.push_back(op.values);
			}
			return;
		}
		if (op.kind == write_kind::update)
		{
			for (hb::shared::db::row& existing : rows)
			{
				if (!matches(existing, op.condition))
				{
					continue;
				}
				for (const auto& [column, cell] : op.values)
				{
					existing[column] = cell;
				}
			}
			return;
		}
		std::erase_if(rows, [&op](const hb::shared::db::row& existing) { return matches(existing, op.condition); });
	}

	std::optional<std::vector<hb::shared::db::row>> scripted_row_store::select(
		hb::shared::db::schema_kind schema, const std::string& table, const std::vector<std::string>& columns,
		const hb::shared::db::where& condition)
	{
		std::vector<hb::shared::db::row> found;
		const auto held = m_tables.find(table_key{schema, table});
		if (held == m_tables.end())
		{
			return found;
		}
		for (const hb::shared::db::row& existing : held->second)
		{
			if (!matches(existing, condition))
			{
				continue;
			}
			hb::shared::db::row projected;
			for (const std::string& column : columns)
			{
				if (const auto cell = existing.find(column); cell != existing.end())
				{
					projected.emplace(column, cell->second);
				}
			}
			found.push_back(std::move(projected));
		}
		return found;
	}
#endif

} // namespace hb::server
