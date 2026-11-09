#include "persistence_character.h"

#include "item_affix.h"
#include "persistence_player.h"
#include "persistence_social.h"

#include "shared/game/item.h"
#include "shared/net/protocol.h"
#include "shared/util/log.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace hb::server
{

	// load_stored_character's parsers and reads: it is a free function, so there is no class to hold them.
	namespace
	{
		using hb::shared::db::row_set;
		using hb::shared::db::schema_kind;

		// A read with no LIMIT: the facade's limit 0, named where a row order follows it.
		constexpr int every_row = 0;

		// One cell before another of the same column: NULL first (as MySQL orders it ascending), then by value.
		[[nodiscard]] bool cell_before(const hb::shared::db::value& a, const hb::shared::db::value& b)
		{
			if (a.index() != b.index())
			{
				return a.index() < b.index(); // NULL is the first alternative
			}
			if (const auto* number = std::get_if<std::int64_t>(&a))
			{
				return *number < std::get<std::int64_t>(b);
			}
			if (const auto* real = std::get_if<double>(&a))
			{
				return *real < std::get<double>(b);
			}
			if (const auto* text = std::get_if<std::string>(&a))
			{
				return *text < std::get<std::string>(b);
			}
			if (const auto* blob = std::get_if<std::vector<std::uint8_t>>(&a))
			{
				return *blob < std::get<std::vector<std::uint8_t>>(b);
			}
			return false; // both NULL
		}

		// HB-0897: whether `left` comes before `right` in `order`; a column a row lacks reads as NULL.
		[[nodiscard]] bool ordered_before(const hb::shared::db::row& left, const hb::shared::db::row& right,
		                                  const hb::shared::db::row_order& order)
		{
			const hb::shared::db::value null_cell{nullptr};
			for (const hb::shared::db::order_term& term : order)
			{
				const auto left_cell = left.find(term.column);
				const auto right_cell = right.find(term.column);
				const hb::shared::db::value& a = left_cell != left.end() ? left_cell->second : null_cell;
				const hb::shared::db::value& b = right_cell != right.end() ? right_cell->second : null_cell;
				if (cell_before(a, b))
				{
					return !term.descending;
				}
				if (cell_before(b, a))
				{
					return term.descending;
				}
			}
			return false;
		}

		[[nodiscard]] stored_character_row parse_character_row(const strict_row& stored)
		{
			stored_character_row parsed;
			parsed.account_id = stored.integer("account_id");
			parsed.name = stored.text("name");
			parsed.sex = stored.integer("sex");
			parsed.skin = stored.integer("skin");
			parsed.hair_style = stored.integer("hair_style");
			parsed.hair_color = stored.integer("hair_color");
			parsed.underwear_color = stored.integer("underwear_color");
			parsed.strength = stored.integer("strength");
			parsed.vitality = stored.integer("vitality");
			parsed.dexterity = stored.integer("dexterity");
			parsed.intelligence = stored.integer("intelligence");
			parsed.magic = stored.integer("magic");
			parsed.spirit = stored.integer("spirit");
			parsed.agility = stored.integer("agility");
			parsed.unspent_stat_points = stored.integer("unspent_stat_points");
			parsed.level = stored.integer("level");
			parsed.hunger = stored.integer("hunger");
			parsed.faction = stored.integer("faction");
			parsed.engagement = stored.integer("engagement");
			parsed.engagement_changed_at = stored.nullable_integer("engagement_changed_at");
			parsed.created_at = stored.nullable_integer(holder_created_at_column); // HB-0889
			parsed.archetype_id = stored.nullable_integer("archetype_id");
			parsed.starter_items_granted = stored.integer("starter_items_granted") != 0;
			parsed.level_visibility = stored.integer(level_visibility_column);
			parsed.map_visibility = stored.integer(map_visibility_column);
			parsed.criminal_count = stored.integer("criminal_count");
			parsed.cur_hp = stored.nullable_integer("cur_hp");
			parsed.cur_mp = stored.nullable_integer("cur_mp");
			parsed.cur_sp = stored.nullable_integer("cur_sp");
			parsed.critical_strikes = stored.integer("critical_strikes");
			parsed.experience = stored.integer("experience");
			// HB-0896: NOT NULL DEFAULT 0 in the model; a scripted store's row may lack it, which reads as the base
			parsed.warehouse_stage = std::max<std::int64_t>(0, stored.nullable_integer(warehouse_stage_column).value_or(0));
			return parsed;
		}

		[[nodiscard]] stored_item parse_item(const strict_row& stored)
		{
			stored_item parsed;
			parsed.row_id = stored.integer(player_items_key);
			parsed.uiid = uiid_of_link(stored.nullable_integer(item_provenance_link)); // HB-0898
			parsed.item_id = stored.integer("item_id");
			parsed.quantity = stored.integer("quantity");
			parsed.location = stored.integer("location");
			parsed.worn_slot = stored.integer("worn_slot");
			parsed.pos_x = stored.integer("pos_x");
			parsed.pos_y = stored.integer("pos_y");
			parsed.pos_z = stored.integer("pos_z");
			parsed.current_durability = stored.nullable_integer("current_durability");
			parsed.usage_count = stored.integer("usage_count");
			parsed.is_soulbound = stored.integer("is_soulbound") != 0;
			parsed.color_id = stored.integer("color_id");
			parsed.affix = read_affix_columns([&stored](std::string_view column) { return stored.nullable_integer(column); });
			parsed.last_updated = stored.nullable_integer("last_updated").value_or(0); // a fixture row may lack it
			return parsed;
		}

		[[nodiscard]] buyback_pool_row parse_buyback(const strict_row& stored)
		{
			buyback_pool_row parsed;
			parsed.id = stored.integer("id");
			parsed.shop_id = static_cast<int>(stored.integer("shop_id")); // BIGINT in the model
			parsed.item_id = static_cast<int>(stored.integer("item_id"));
			parsed.quantity = static_cast<int>(stored.integer("quantity"));
			parsed.sale_value = static_cast<int>(stored.integer("sale_value"));
			if (const std::optional<std::int64_t> durability = stored.nullable_integer("current_durability"))
			{
				parsed.current_durability = static_cast<int>(*durability);
			}
			parsed.sold_at = stored.integer("sold_at");
			parsed.is_soulbound = stored.integer("is_soulbound") != 0;
			parsed.color_id = static_cast<std::uint16_t>(stored.integer("color_id")); // HB-0603
			parsed.affix = read_affix_columns([&stored](std::string_view column) { return stored.nullable_integer(column); });
			parsed.uiid = uiid_of_link(stored.nullable_integer(item_provenance_link)); // HB-0885 / HB-0898
			return parsed;
		}

		// HB-0885: every uiid the character holds (bag and worn rows, the pool's rows), as the entry check reads them.
		[[nodiscard]] bool read_held_presence(row_source& source, stored_character& loaded)
		{
			std::vector<item_uiid> uiids;
			uiids.reserve(loaded.items.size() + loaded.buyback.size());
			for (const stored_item& item : loaded.items)
			{
				if (item.uiid != item_uiid::none)
				{
					uiids.push_back(item.uiid);
				}
			}
			for (const buyback_pool_row& pooled : loaded.buyback)
			{
				if (pooled.uiid != item_uiid::none)
				{
					uiids.push_back(pooled.uiid);
				}
			}
			return read_item_presence(source, uiids, loaded.presence);
		}

		// HB-0563: one list's rows, in their stored (key) order, each named by an inner join on characters: one
		// statement a list, however long (HB-0635, was HB-0624's padded IN read). A listed character with no row is
		// skipped; the cascade removes its list rows.
		[[nodiscard]] bool read_social_list(row_source& source, std::string_view table, std::int64_t character_id,
		                                    std::vector<stored_social_entry>& into)
		{
			const std::string list(table);
			const std::string other_column = list + ".other_character_id";
			const std::string name_column = std::string(characters_table) + ".name";
			hb::shared::db::join_spec join;
			join.left = {list, {"other_character_id"}, std::nullopt, {}};
			join.right = {std::string(characters_table), {"name"}, std::nullopt, {}};
			join.on = {{"other_character_id", "id"}};
			const auto listed = source.select(schema_kind::player, join, {{list + ".character_id", character_id}});
			if (!listed.has_value())
			{
				return false;
			}
			into.reserve(listed->size());
			for (const row_set::row_view stored : *listed)
			{
				const strict_row other(*listed, stored);
				into.push_back(stored_social_entry{other.integer(other_column), other.text(name_column)});
			}
			return true;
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
				 "hunger", "faction", "engagement", "engagement_changed_at", "archetype_id", "starter_items_granted",
				 std::string(level_visibility_column),
				 std::string(map_visibility_column), "criminal_count", "cur_hp", "cur_mp", "cur_sp", "critical_strikes",
				 "experience", std::string(holder_created_at_column), std::string(warehouse_stage_column)},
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
			const strict_row character_row(*character, (*character)[0]);
			if (character_row.integer("account_id") != account_id)
			{
				return stored_character_status::not_owned;
			}
			loaded.row = parse_character_row(character_row);

			const hb::shared::db::where by_character{{"character_id", character_id}};
			const auto position = source.select(schema_kind::player, std::string(character_position_table),
			                                    {"map_id", "x", "y", "direction"}, by_character);
			if (!position.has_value())
			{
				return stored_character_status::read_failed;
			}
			if (!position->empty())
			{
				const strict_row stored(*position, (*position)[0]);
				loaded.position = stored_position{stored.integer("map_id"), stored.integer("x"), stored.integer("y"),
				                                  stored.integer("direction")};
			}

			const auto jail = source.select(schema_kind::player, std::string(character_jail_table),
			                                {"map_id", "remaining_seconds"}, by_character);
			if (!jail.has_value())
			{
				return stored_character_status::read_failed;
			}
			if (!jail->empty())
			{
				const strict_row stored(*jail, (*jail)[0]);
				loaded.jail = stored_jail{stored.integer("map_id"), stored.integer("remaining_seconds")};
			}

			const auto items = source.select(schema_kind::player, std::string(player_items_table),
			                                 with_affix_columns({std::string(player_items_key), std::string(item_provenance_link),
			                                                     "item_id", "quantity", "location", "worn_slot",
			                                                     "pos_x", "pos_y", "pos_z", "current_durability",
			                                                     "usage_count", "is_soulbound", "color_id", "last_updated"}),
			                                 by_character);
			if (!items.has_value())
			{
				return stored_character_status::read_failed;
			}
			loaded.items.reserve(items->size());
			for (const row_set::row_view stored : *items)
			{
				loaded.items.push_back(parse_item(strict_row(*items, stored)));
			}

			const auto spells =
				source.select(schema_kind::player, std::string(character_spells_table), {"spell_id"}, by_character);
			if (!spells.has_value())
			{
				return stored_character_status::read_failed;
			}
			for (const row_set::row_view stored : *spells)
			{
				const strict_row spell(*spells, stored);
				loaded.spells.push_back(stored_spell{spell.integer("spell_id")});
			}

			const auto masteries = source.select(schema_kind::player, std::string(character_masteries_table),
			                                     {"mastery_id", "mastery", "progress"}, by_character);
			if (!masteries.has_value())
			{
				return stored_character_status::read_failed;
			}
			for (const row_set::row_view stored : *masteries)
			{
				const strict_row mastery(*masteries, stored);
				loaded.masteries.push_back(
					stored_mastery{mastery.integer("mastery_id"), mastery.integer("mastery"), mastery.integer("progress")});
			}

			const auto professions = source.select(schema_kind::player, std::string(character_professions_table),
			                                       {"profession_id", "skill", "progress"}, by_character);
			if (!professions.has_value())
			{
				return stored_character_status::read_failed;
			}
			for (const row_set::row_view stored : *professions)
			{
				const strict_row profession(*professions, stored);
				loaded.professions.push_back(stored_profession{profession.integer("profession_id"),
				                                               profession.integer("skill"),
				                                               profession.integer("progress")});
			}

			const auto recipes = source.select(schema_kind::player, std::string(character_recipes_table), {"recipe_id"},
			                                   by_character); // HB-0834
			if (!recipes.has_value())
			{
				return stored_character_status::read_failed;
			}
			for (const row_set::row_view stored : *recipes)
			{
				loaded.known_recipe_ids.push_back(strict_row(*recipes, stored).integer("recipe_id"));
			}

			const auto buyback = source.select(
				schema_kind::gamedata, std::string(buyback_history_table),
				with_affix_columns({"id", "shop_id", "item_id", "quantity", "sale_value", "current_durability", "sold_at",
				                    "is_soulbound", "color_id", std::string(item_provenance_link)}),
				{{"account_id", account_id}, {"character_id", character_id}});
			if (!buyback.has_value())
			{
				return stored_character_status::read_failed;
			}
			for (const row_set::row_view stored : *buyback)
			{
				loaded.buyback.push_back(parse_buyback(strict_row(*buyback, stored)));
			}

			const auto ability_timer =
				source.select(schema_kind::gamedata, std::string(special_ability_timers_table),
				              {"active_until_unix_ms", "ready_at_unix_ms"}, by_character); // HB-0868
			if (!ability_timer.has_value())
			{
				return stored_character_status::read_failed;
			}
			if (!ability_timer->empty())
			{
				const strict_row stored(*ability_timer, (*ability_timer)[0]);
				loaded.ability_timer =
					stored_ability_timer{stored.integer("active_until_unix_ms"), stored.integer("ready_at_unix_ms")};
			}

			// HB-0478: the role, read last so it never gates the character's own reads. No row = player.
			const auto account = source.select(schema_kind::player, std::string(accounts_table),
			                                   {"is_gm_available", "name"}, {{"id", account_id}});
			if (!account.has_value())
			{
				return stored_character_status::read_failed;
			}
			if (!account->empty())
			{
				const strict_row account_row(*account, (*account)[0]);
				loaded.gm_available = account_row.integer("is_gm_available") != 0;
				loaded.account_name = account_row.text("name"); // HB-0562: the chat log names accounts
			}
			const auto role = source.select(schema_kind::player, std::string(character_roles_table), {"role_level"},
			                                by_character);
			if (!role.has_value())
			{
				return stored_character_status::read_failed;
			}
			if (!role->empty())
			{
				loaded.role_level = strict_row(*role, (*role)[0]).integer("role_level");
			}
			// HB-0563: the friend and ignore lists, read last like the role
			if (!read_social_list(source, character_friends_table, character_id, loaded.friends) ||
			    !read_social_list(source, character_ignores_table, character_id, loaded.ignores))
			{
				return stored_character_status::read_failed;
			}
			if (!read_held_presence(source, loaded))
			{
				return stored_character_status::read_failed;
			}
			// HB-0887: the bag's balances, and each pool row's
			std::vector<std::int64_t> pool_ids;
			pool_ids.reserve(loaded.buyback.size());
			for (const buyback_pool_row& pooled : loaded.buyback)
			{
				pool_ids.push_back(pooled.id);
			}
			if (!read_balances(source, ledger_holder::bag, {character_id}, loaded.ledger) ||
			    !read_balances(source, ledger_holder::buyback, pool_ids, loaded.ledger))
			{
				return stored_character_status::read_failed;
			}
			return stored_character_status::loaded;
		}

		// An update's exclusion (HB-0840 F.10) as the database applies it: the column set and outside the list (a NULL
		// in the list never matches); no exclusion reaches every row.
		[[nodiscard]] bool outside_exclusion(const hb::shared::db::row& row,
		                                     const std::optional<hb::shared::db::not_one_of>& excluded)
		{
			if (!excluded.has_value())
			{
				return true;
			}
			const auto cell = row.find(excluded->column);
			if (cell == row.end() || std::holds_alternative<std::nullptr_t>(cell->second))
			{
				return false;
			}
			return std::ranges::find(excluded->values, cell->second) == excluded->values.end();
		}
	} // namespace

	connection_row_source::connection_row_source(hb::shared::db::connection& connection)
		: m_connection(connection)
	{
	}

	strict_row::strict_row(const hb::shared::db::row_set& set, hb::shared::db::row_set::row_view row)
		: m_set(set)
		, m_row(row)
	{
	}

	std::int64_t strict_row::integer(std::string_view column) const
	{
		return m_row.int64(m_set.column(column));
	}

	std::optional<std::int64_t> strict_row::nullable_integer(std::string_view column) const
	{
		const hb::shared::db::column_index at = m_set.column(column);
		if (m_row.is_null(at))
		{
			return std::nullopt;
		}
		return m_row.int64(at);
	}

	const std::string& strict_row::text(std::string_view column) const
	{
		return m_row.text(m_set.column(column));
	}

	std::optional<hb::shared::db::row_set> connection_row_source::select(
		hb::shared::db::schema_kind schema, const std::string& table, const std::vector<std::string>& columns,
		const hb::shared::db::where& condition, const hb::shared::db::row_order& order)
	{
		hb::shared::db::row_set rows =
			m_connection.view(schema).select_rows(table, columns, condition, every_row, order);
		// select clears the failure first, so a failure now is this read's own.
		if (m_connection.last_failure().kind != hb::shared::db::failure_kind::none)
		{
			return std::nullopt;
		}
		return rows;
	}

	std::optional<hb::shared::db::row_set> connection_row_source::select(
		hb::shared::db::schema_kind schema, const hb::shared::db::join_spec& join, const hb::shared::db::where& condition)
	{
		hb::shared::db::row_set rows = m_connection.view(schema).select_rows(join, condition);
		if (m_connection.last_failure().kind != hb::shared::db::failure_kind::none)
		{
			return std::nullopt;
		}
		return rows;
	}

	std::optional<hb::shared::db::row_set> connection_row_source::select(
		hb::shared::db::schema_kind schema, const std::string& table, const std::vector<std::string>& columns,
		const hb::shared::db::where& condition, const hb::shared::db::one_of& list,
		const hb::shared::db::row_order& order)
	{
		hb::shared::db::row_set rows =
			m_connection.view(schema).select_rows(table, columns, condition, list, every_row, order);
		if (m_connection.last_failure().kind != hb::shared::db::failure_kind::none)
		{
			return std::nullopt;
		}
		return rows;
	}

	std::optional<hb::shared::db::row_set> connection_row_source::select_grouped(
		hb::shared::db::schema_kind schema, const std::string& table, const std::vector<std::string>& group_columns,
		const std::vector<hb::shared::db::aggregate>& aggregates, const hb::shared::db::where& condition)
	{
		hb::shared::db::row_set rows = m_connection.view(schema).select_grouped(table, group_columns, aggregates, condition);
		// a failure and no rows both come back empty: the failure, cleared at the call's start, tells them apart
		if (m_connection.last_failure().kind != hb::shared::db::failure_kind::none)
		{
			return std::nullopt;
		}
		return rows;
	}

	database_row_source::database_row_source(hb::shared::db::database& player, hb::shared::db::database& gamedata)
		: m_player(player)
		, m_gamedata(gamedata)
	{
	}

	hb::shared::db::database* database_row_source::view(hb::shared::db::schema_kind schema) const
	{
		if (schema == hb::shared::db::schema_kind::player)
		{
			return &m_player;
		}
		if (schema == hb::shared::db::schema_kind::gamedata)
		{
			return &m_gamedata;
		}
		return nullptr;
	}

	std::optional<hb::shared::db::row_set> database_row_source::checked(hb::shared::db::database& db,
	                                                                    hb::shared::db::row_set rows)
	{
		// every read clears the failure first, so a failure now is this read's own
		if (db.last_failure().kind != hb::shared::db::failure_kind::none)
		{
			return std::nullopt;
		}
		return rows;
	}

	std::optional<hb::shared::db::row_set> database_row_source::select(
		hb::shared::db::schema_kind schema, const std::string& table, const std::vector<std::string>& columns,
		const hb::shared::db::where& condition, const hb::shared::db::row_order& order)
	{
		hb::shared::db::database* db = view(schema);
		if (db == nullptr)
		{
			return std::nullopt;
		}
		return checked(*db, db->select_rows(table, columns, condition, every_row, order));
	}

	std::optional<hb::shared::db::row_set> database_row_source::select(
		hb::shared::db::schema_kind schema, const hb::shared::db::join_spec& join, const hb::shared::db::where& condition)
	{
		hb::shared::db::database* db = view(schema);
		if (db == nullptr)
		{
			return std::nullopt;
		}
		return checked(*db, db->select_rows(join, condition));
	}

	std::optional<hb::shared::db::row_set> database_row_source::select(
		hb::shared::db::schema_kind schema, const std::string& table, const std::vector<std::string>& columns,
		const hb::shared::db::where& condition, const hb::shared::db::one_of& list,
		const hb::shared::db::row_order& order)
	{
		hb::shared::db::database* db = view(schema);
		if (db == nullptr)
		{
			return std::nullopt;
		}
		return checked(*db, db->select_rows(table, columns, condition, list, every_row, order));
	}

	std::optional<hb::shared::db::row_set> database_row_source::select_grouped(
		hb::shared::db::schema_kind schema, const std::string& table, const std::vector<std::string>& group_columns,
		const std::vector<hb::shared::db::aggregate>& aggregates, const hb::shared::db::where& condition)
	{
		hb::shared::db::database* db = view(schema);
		if (db == nullptr)
		{
			return std::nullopt;
		}
		return checked(*db, db->select_grouped(table, group_columns, aggregates, condition));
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

	namespace
	{
		// load_stored_warehouse's reads; false when one failed.
		[[nodiscard]] bool read_warehouse(row_source& source, std::int64_t account_id, stored_warehouse& loaded)
		{
			// HB-0897: the stored order is when each row entered (or was last topped up), oldest first; the row
			// id breaks a tie within a second. The overflow mail takes the tail.
			const hb::shared::db::row_order warehouse_load_order = {{std::string(stored_at_column)}, {std::string(player_items_key)}};
			constexpr auto storage = static_cast<std::int64_t>(hb::shared::game::item_location::storage);
			const auto rows = source.select(
				schema_kind::player, std::string(player_items_table),
				with_affix_columns({std::string(player_items_key), std::string(item_provenance_link), "item_id", "quantity",
				                    "location", "worn_slot", "pos_x", "pos_y", "pos_z",
				                    "current_durability", "usage_count", "is_soulbound", "color_id", "last_updated",
				                    "character_id", std::string(stored_at_column)}),
				{{"account_id", account_id}, {"location", storage}},
				warehouse_load_order);
			if (!rows.has_value())
			{
				return false;
			}
			loaded.rows.reserve(rows->size());
			std::vector<item_uiid> uiids;
			uiids.reserve(rows->size());
			for (const row_set::row_view stored : *rows)
			{
				const strict_row row(*rows, stored);
				loaded.rows.push_back(stored_storage_row{parse_item(row), row.nullable_integer("character_id"),
				                                         row.nullable_integer(stored_at_column)});
				if (loaded.rows.back().item.uiid != item_uiid::none)
				{
					uiids.push_back(loaded.rows.back().item.uiid);
				}
			}
			const auto account = source.select(schema_kind::player, std::string(accounts_table),
			                                   {std::string(warehouse_stage_column), std::string(holder_created_at_column)},
			                                   {{"id", account_id}});
			if (!account.has_value())
			{
				return false;
			}
			if (!account->empty())
			{
				const strict_row row(*account, (*account)[0]);
				loaded.shared_stage = std::max<std::int64_t>(0, row.nullable_integer(warehouse_stage_column).value_or(0));
				loaded.created_at = row.nullable_integer(holder_created_at_column);
			}
			return read_item_presence(source, uiids, loaded.presence) &&
			       read_balances(source, ledger_holder::storage, {account_id}, loaded.ledger);
		}
	} // namespace

	stored_warehouse load_stored_warehouse(row_source& source, std::int64_t account_id)
	{
		stored_warehouse loaded;
		try
		{
			loaded.loaded = read_warehouse(source, account_id, loaded);
		}
		catch (const std::exception& failure)
		{
			log::error("warehouse: reading account {} storage failed: {}", account_id, failure.what());
			loaded.loaded = false;
		}
		if (!loaded.loaded)
		{
			loaded = stored_warehouse{}; // nothing partial travels
		}
		return loaded;
	}

	stored_linked_item load_linked_item(row_source& source, std::int64_t character_id, item_uiid uiid)
	{
		stored_linked_item loaded;
		try
		{
			// item_provenance_id is the uiid (HB-0898), so the link names the row; the bag and worn rows are the linkable
			const auto rows = source.select(
				schema_kind::player, std::string(player_items_table),
				with_affix_columns({std::string(player_items_key), std::string(item_provenance_link), "item_id", "quantity",
				                    "location", "worn_slot", "pos_x", "pos_y", "pos_z", "current_durability",
				                    "usage_count", "is_soulbound", "color_id", "last_updated"}),
				{{"character_id", character_id}, {std::string(item_provenance_link), provenance_id_of(uiid)}});
			if (!rows.has_value())
			{
				return loaded;
			}
			constexpr auto bag = static_cast<std::int64_t>(hb::shared::game::item_location::inventory);
			constexpr auto worn = static_cast<std::int64_t>(hb::shared::game::item_location::equipped);
			for (const row_set::row_view stored : *rows)
			{
				stored_item parsed = parse_item(strict_row(*rows, stored));
				if (parsed.location == bag || parsed.location == worn)
				{
					loaded.item = std::move(parsed);
					break;
				}
			}
			loaded.loaded = true;
		}
		catch (const std::exception& failure)
		{
			log::error("chat links: reading character {}'s copy {} failed: {}", character_id,
			           static_cast<std::uint32_t>(uiid), failure.what());
			loaded = stored_linked_item{};
		}
		return loaded;
	}

	bool memory_row_store::matches(const hb::shared::db::row& row, const hb::shared::db::where& condition)
	{
		return std::ranges::all_of(condition,
		                           [&row](const auto& wanted)
		                           {
			                           const auto cell = row.find(wanted.first);
			                           return cell != row.end() && cell->second == wanted.second;
		                           });
	}

	void memory_row_store::apply(const write_op& op)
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
		if (op.kind == write_kind::update || op.kind == write_kind::overwrite)
		{
			bool found = false;
			for (hb::shared::db::row& existing : rows)
			{
				if (!matches(existing, op.condition) || !outside_exclusion(existing, op.excluded))
				{
					continue;
				}
				found = true;
				for (const auto& [column, cell] : op.values)
				{
					existing[column] = cell;
				}
			}
			if (!found && op.kind == write_kind::overwrite)
			{
				rows.push_back(op.values);
			}
			return;
		}
		std::erase_if(rows, [&op](const hb::shared::db::row& existing) { return matches(existing, op.condition); });
	}

	std::size_t memory_row_store::matching(const write_op& op) const
	{
		const auto held = m_tables.find(table_key{op.schema, op.table});
		if (held == m_tables.end())
		{
			return 0;
		}
		return static_cast<std::size_t>(std::ranges::count_if(
			held->second, [&op](const hb::shared::db::row& existing)
			{ return matches(existing, op.condition) && outside_exclusion(existing, op.excluded); }));
	}

	const std::vector<hb::shared::db::row>* memory_row_store::held(hb::shared::db::schema_kind schema,
	                                                               const std::string& table) const
	{
		const auto found = m_tables.find(table_key{schema, table});
		return found == m_tables.end() ? nullptr : &found->second;
	}

	std::optional<hb::shared::db::row_set> memory_row_store::select(
		hb::shared::db::schema_kind schema, const std::string& table, const std::vector<std::string>& columns,
		const hb::shared::db::where& condition, const hb::shared::db::row_order& order)
	{
		hb::shared::db::row_set found(columns);
		const std::vector<hb::shared::db::row>* rows = held(schema, table);
		if (rows == nullptr)
		{
			return found;
		}
		std::vector<const hb::shared::db::row*> picked;
		for (const hb::shared::db::row& existing : *rows)
		{
			if (matches(existing, condition))
			{
				picked.push_back(&existing);
			}
		}
		// stored order stands in for the key order; a named order sorts stably over it, as the database would
		std::ranges::stable_sort(picked, [&order](const hb::shared::db::row* left, const hb::shared::db::row* right)
		                         { return ordered_before(*left, *right, order); });
		for (const hb::shared::db::row* chosen : picked)
		{
			const hb::shared::db::row& existing = *chosen;
			std::vector<hb::shared::db::value> cells;
			cells.reserve(columns.size());
			for (const std::string& column : columns)
			{
				const auto cell = existing.find(column);
				cells.push_back(cell != existing.end() ? cell->second : hb::shared::db::value{nullptr});
			}
			found.append(std::move(cells));
		}
		return found;
	}

	std::optional<hb::shared::db::row_set> memory_row_store::select(
		hb::shared::db::schema_kind schema, const std::string& table, const std::vector<std::string>& columns,
		const hb::shared::db::where& condition, const hb::shared::db::one_of& list,
		const hb::shared::db::row_order& order)
	{
		// The list column joins the read's columns, so each row can be tested, then leaves it again.
		std::vector<std::string> with_list = columns;
		with_list.push_back(list.column);
		const std::optional<hb::shared::db::row_set> all = select(schema, table, with_list, condition, order);
		hb::shared::db::row_set found(columns);
		if (!all.has_value())
		{
			return found;
		}
		const hb::shared::db::column_index list_at = all->column(list.column);
		for (const hb::shared::db::row_set::row_view row : *all)
		{
			const hb::shared::db::value& cell = row.cell(list_at);
			if (std::holds_alternative<std::nullptr_t>(cell) || std::ranges::find(list.values, cell) == list.values.end())
			{
				continue;
			}
			std::vector<hb::shared::db::value> cells;
			cells.reserve(columns.size());
			for (hb::shared::db::column_index at = 0; at < columns.size(); ++at)
			{
				cells.push_back(row.cell(at));
			}
			found.append(std::move(cells));
		}
		return found;
	}

	std::optional<hb::shared::db::row_set> memory_row_store::select_grouped(
		hb::shared::db::schema_kind schema, const std::string& table, const std::vector<std::string>& group_columns,
		const std::vector<hb::shared::db::aggregate>& aggregates, const hb::shared::db::where& condition)
	{
		using hb::shared::db::aggregate_kind;
		// What SQL does: COUNT(*) counts rows; SUM, COUNT(column) and MIN skip NULL; SUM and MIN of none are NULL.
		std::vector<std::string> columns = group_columns;
		for (const hb::shared::db::aggregate& wanted : aggregates)
		{
			switch (wanted.kind)
			{
			case aggregate_kind::sum:
				columns.push_back("SUM(" + wanted.column + ")");
				break;
			case aggregate_kind::count:
				columns.push_back("COUNT(" + wanted.column + ")");
				break;
			case aggregate_kind::count_all:
				columns.push_back("COUNT(*)");
				break;
			case aggregate_kind::minimum:
				columns.push_back("MIN(" + wanted.column + ")");
				break;
			case aggregate_kind::maximum:
				return std::nullopt;
			}
		}
		hb::shared::db::row_set found(columns);
		const std::vector<hb::shared::db::row>* rows = held(schema, table);
		if (rows == nullptr)
		{
			return found;
		}
		const auto counts = [](aggregate_kind kind) { return kind == aggregate_kind::count || kind == aggregate_kind::count_all; };
		// group key -> one running value per aggregate; the map orders the groups as the database would
		std::map<std::vector<std::int64_t>, std::vector<std::optional<std::int64_t>>> groups;
		for (const hb::shared::db::row& existing : *rows)
		{
			if (!matches(existing, condition))
			{
				continue;
			}
			std::vector<std::int64_t> key;
			for (const std::string& column : group_columns)
			{
				const auto cell = existing.find(column);
				if (cell == existing.end() || !std::holds_alternative<std::int64_t>(cell->second))
				{
					return std::nullopt;
				}
				key.push_back(std::get<std::int64_t>(cell->second));
			}
			std::vector<std::optional<std::int64_t>>& running = groups[key];
			if (running.empty())
			{
				for (const hb::shared::db::aggregate& wanted : aggregates)
				{
					running.push_back(counts(wanted.kind) ? std::optional<std::int64_t>(0) : std::nullopt);
				}
			}
			for (std::size_t at = 0; at < aggregates.size(); ++at)
			{
				const aggregate_kind kind = aggregates[at].kind;
				if (kind == aggregate_kind::count_all)
				{
					running[at] = *running[at] + 1;
					continue;
				}
				const auto cell = existing.find(aggregates[at].column);
				if (cell == existing.end() || std::holds_alternative<std::nullptr_t>(cell->second))
				{
					continue;
				}
				if (!std::holds_alternative<std::int64_t>(cell->second))
				{
					return std::nullopt;
				}
				const std::int64_t held_value = std::get<std::int64_t>(cell->second);
				if (kind == aggregate_kind::count)
				{
					running[at] = *running[at] + 1;
				}
				else if (kind == aggregate_kind::sum)
				{
					running[at] = running[at].value_or(0) + held_value;
				}
				else
				{
					running[at] = running[at].has_value() ? std::min(*running[at], held_value) : held_value;
				}
			}
		}
		for (const auto& [key, running] : groups)
		{
			std::vector<hb::shared::db::value> cells(key.begin(), key.end());
			for (const std::optional<std::int64_t>& total : running)
			{
				cells.push_back(total.has_value() ? hb::shared::db::value{*total} : hb::shared::db::value{nullptr});
			}
			found.append(std::move(cells));
		}
		return found;
	}

	std::optional<hb::shared::db::row_set> memory_row_store::select(
		hb::shared::db::schema_kind schema, const hb::shared::db::join_spec& join, const hb::shared::db::where& condition)
	{
		using hb::shared::db::row;
		// what the facade refuses, or what needs a model this store does not have
		if (join.on.empty() || join.left.columns.empty() || join.right.columns.empty() || !join.order_by.empty())
		{
			return std::nullopt;
		}
		const auto alias = [](const hb::shared::db::join_table& side)
		{ return side.alias.empty() ? side.table : side.alias; };
		const std::string left_alias = alias(join.left);
		const std::string right_alias = alias(join.right);
		std::vector<std::string> columns;
		for (const std::string& column : join.left.columns)
		{
			columns.push_back(left_alias + "." + column);
		}
		for (const std::string& column : join.right.columns)
		{
			columns.push_back(right_alias + "." + column);
		}
		// every cell of one side's row under "<alias>.<column>"; a missing right row is NULL in every read column
		const auto qualify = [](const row* stored, const std::string& side_alias,
		                        const std::vector<std::string>& side_columns, row& into)
		{
			for (const std::string& column : side_columns)
			{
				into[side_alias + "." + column] = hb::shared::db::value{nullptr};
			}
			if (stored == nullptr)
			{
				return;
			}
			for (const auto& [column, cell] : *stored)
			{
				into[side_alias + "." + column] = cell;
			}
		};
		hb::shared::db::row_set found(columns);
		const auto emit = [&found, &columns, &condition](const row& combined)
		{
			if (!matches(combined, condition))
			{
				return;
			}
			std::vector<hb::shared::db::value> cells;
			cells.reserve(columns.size());
			for (const std::string& column : columns)
			{
				cells.push_back(combined.at(column));
			}
			found.append(std::move(cells));
		};
		const std::vector<row> no_rows;
		const std::vector<row>* left_rows = held(join.left.schema.value_or(schema), join.left.table);
		const std::vector<row>* right_rows = held(join.right.schema.value_or(schema), join.right.table);
		for (const row& left : left_rows != nullptr ? *left_rows : no_rows)
		{
			bool paired = false;
			for (const row& right : right_rows != nullptr ? *right_rows : no_rows)
			{
				const bool on = std::ranges::all_of(join.on,
				                                    [&left, &right](const hb::shared::db::join_on& term)
				                                    {
					                                    const auto left_cell = left.find(term.left);
					                                    const auto right_cell = right.find(term.right);
					                                    return left_cell != left.end() && right_cell != right.end() &&
					                                           left_cell->second == right_cell->second;
				                                    });
				if (!on)
				{
					continue;
				}
				row combined;
				qualify(&left, left_alias, join.left.columns, combined);
				qualify(&right, right_alias, join.right.columns, combined);
				if (!matches(combined, join.on_filter))
				{
					continue;
				}
				paired = true;
				emit(combined);
			}
			if (!paired && join.kind == hb::shared::db::join_kind::left)
			{
				row combined;
				qualify(&left, left_alias, join.left.columns, combined);
				qualify(nullptr, right_alias, join.right.columns, combined);
				emit(combined);
			}
		}
		return found;
	}
} // namespace hb::server
