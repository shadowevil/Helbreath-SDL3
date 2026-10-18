#include "persistence_character.h"

#include "persistence_player.h"
#include "persistence_social.h"

#include "shared/net/protocol.h"
#include "shared/util/log.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <exception>
#include <string>
#include <string_view>
#include <unordered_map>

namespace hb::server
{

	// load_stored_character's parsers and reads: it is a free function, so there is no class to hold them.
	namespace
	{
		using hb::shared::db::row_set;
		using hb::shared::db::schema_kind;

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
			parsed.level_visibility = stored.integer(level_visibility_column);
			parsed.map_visibility = stored.integer(map_visibility_column);
			parsed.criminal_count = stored.integer("criminal_count");
			parsed.cur_hp = stored.nullable_integer("cur_hp");
			parsed.cur_mp = stored.nullable_integer("cur_mp");
			parsed.cur_sp = stored.nullable_integer("cur_sp");
			parsed.critical_strikes = stored.integer("critical_strikes");
			parsed.experience = stored.integer("experience");
			return parsed;
		}

		[[nodiscard]] stored_item parse_item(const strict_row& stored)
		{
			stored_item parsed;
			parsed.guid = stored.integer("guid");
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
			return parsed;
		}

		// The IN-list lengths a name read uses (Schemata caches one statement per length); the largest is a full list,
		// and a longer stored list is read in chunks of it.
		constexpr std::array<std::size_t, 3> social_name_buckets{8, 32,
		                                                         std::max(hb::shared::net::max_social_friends,
		                                                                  hb::shared::net::max_social_ignores)};
		static_assert(social_name_buckets[0] < social_name_buckets[1] && social_name_buckets[1] < social_name_buckets[2],
		              "social_name_buckets must be strictly ascending: a read picks the first bucket that fits");

		// HB-0563: one list's rows, in their stored order, each named by ONE read of every listed character (HB-0624:
		// two statements a full list, not 1+N). A listed character with no row (deleted between the two reads) is skipped;
		// the cascade removes its list rows.
		[[nodiscard]] bool read_social_list(row_source& source, std::string_view table, std::int64_t character_id,
		                                    std::vector<stored_social_entry>& into)
		{
			const auto listed = source.select(schema_kind::player, std::string(table), {"other_character_id"},
			                                  {{"character_id", character_id}});
			if (!listed.has_value())
			{
				return false;
			}
			if (listed->empty())
			{
				return true;
			}
			std::vector<std::int64_t> other_ids;
			other_ids.reserve(listed->size());
			for (const row_set::row_view stored : *listed)
			{
				other_ids.push_back(strict_row(*listed, stored).integer("other_character_id"));
			}
			std::unordered_map<std::int64_t, std::string> names;
			names.reserve(other_ids.size());
			for (std::size_t first = 0; first < other_ids.size(); first += social_name_buckets.back())
			{
				const std::size_t count = std::min(social_name_buckets.back(), other_ids.size() - first);
				// each IN length is its own cached statement: pad to a fixed bucket by repeating the last id
				const std::size_t padded = *std::ranges::find_if(social_name_buckets,
				                                                  [count](std::size_t bucket) { return bucket >= count; });
				hb::shared::db::one_of by_id{"id", {}};
				by_id.values.reserve(padded);
				for (std::size_t at = 0; at < padded; ++at)
				{
					by_id.values.push_back(hb::shared::db::value{other_ids[first + std::min(at, count - 1)]});
				}
				const auto others =
					source.select(schema_kind::player, std::string(characters_table), {"id", "name"}, {}, by_id);
				if (!others.has_value())
				{
					return false;
				}
				for (const row_set::row_view stored : *others)
				{
					const strict_row other(*others, stored);
					names.emplace(other.integer("id"), other.text("name"));
				}
			}
			into.reserve(other_ids.size());
			for (const std::int64_t other_id : other_ids)
			{
				const auto named = names.find(other_id);
				if (named != names.end())
				{
					into.push_back(stored_social_entry{other_id, named->second});
				}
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
				 "hunger", "faction", "engagement", "engagement_changed_at", std::string(level_visibility_column),
				 std::string(map_visibility_column), "criminal_count", "cur_hp", "cur_mp", "cur_sp", "critical_strikes",
				 "experience"},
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

			const auto items = source.select(schema_kind::player, std::string(player_items_table),
			                                 {"guid", "item_id", "quantity", "location", "worn_slot", "pos_x", "pos_y", "pos_z",
			                                  "current_durability", "usage_count", "is_soulbound", "color_id"},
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

			const auto buyback = source.select(
				schema_kind::gamedata, std::string(buyback_history_table),
				{"id", "shop_id", "item_id", "quantity", "sale_value", "current_durability", "sold_at", "is_soulbound", "color_id"},
				{{"account_id", account_id}, {"character_id", character_id}});
			if (!buyback.has_value())
			{
				return stored_character_status::read_failed;
			}
			for (const row_set::row_view stored : *buyback)
			{
				loaded.buyback.push_back(parse_buyback(strict_row(*buyback, stored)));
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
			return stored_character_status::loaded;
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
		const hb::shared::db::where& condition)
	{
		hb::shared::db::row_set rows = m_connection.view(schema).select_rows(table, columns, condition);
		// select clears the failure first, so a failure now is this read's own.
		if (m_connection.last_failure().kind != hb::shared::db::failure_kind::none)
		{
			return std::nullopt;
		}
		return rows;
	}

	std::optional<hb::shared::db::row_set> connection_row_source::select(
		hb::shared::db::schema_kind schema, const std::string& table, const std::vector<std::string>& columns,
		const hb::shared::db::where& condition, const hb::shared::db::one_of& list)
	{
		hb::shared::db::row_set rows = m_connection.view(schema).select_rows(table, columns, condition, list);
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
				if (!matches(existing, op.condition))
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
			held->second, [&op](const hb::shared::db::row& existing) { return matches(existing, op.condition); }));
	}

	bool memory_row_store::matches(const hb::shared::db::row& row, const hb::shared::db::one_of& list)
	{
		const auto cell = row.find(list.column);
		return cell != row.end() && std::ranges::find(list.values, cell->second) != list.values.end();
	}

	hb::shared::db::row_set memory_row_store::select_matching(
		hb::shared::db::schema_kind schema, const std::string& table, const std::vector<std::string>& columns,
		const hb::shared::db::where& condition, const hb::shared::db::one_of* list) const
	{
		hb::shared::db::row_set found(columns);
		const auto held = m_tables.find(table_key{schema, table});
		if (held == m_tables.end())
		{
			return found;
		}
		for (const hb::shared::db::row& existing : held->second)
		{
			if (!matches(existing, condition) || (list != nullptr && !matches(existing, *list)))
			{
				continue;
			}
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
		const hb::shared::db::where& condition)
	{
		return select_matching(schema, table, columns, condition, nullptr);
	}

	std::optional<hb::shared::db::row_set> memory_row_store::select(
		hb::shared::db::schema_kind schema, const std::string& table, const std::vector<std::string>& columns,
		const hb::shared::db::where& condition, const hb::shared::db::one_of& list)
	{
		return select_matching(schema, table, columns, condition, &list);
	}

} // namespace hb::server
