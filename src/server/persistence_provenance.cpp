#include "persistence_provenance.h"

#include "item_affix.h"
#include "persistence_character.h"
#include "persistence_player.h"

#include "schema/models/models.h"

#include "shared/util/log.h"

#include <algorithm>
#include <exception>
#include <limits>
#include <string>
#include <utility>

namespace hb::server
{

	namespace
	{
		using hb::shared::db::schema_kind;

		[[nodiscard]] hb::shared::db::value cell_of(const std::optional<std::int64_t>& stored)
		{
			if (stored.has_value())
			{
				return *stored;
			}
			return nullptr;
		}

		[[nodiscard]] std::int64_t holder_value(item_holder holder)
		{
			return static_cast<std::int64_t>(holder);
		}

		// The copy's item columns, as item_quarantine states them: one getter per source row.
		void copy_item_state(const strict_row& stored, hb::shared::db::fields& values)
		{
			values["item_id"] = stored.integer("item_id");
			values["color_id"] = stored.integer("color_id");
			values["quantity"] = stored.integer("quantity");
			values["current_durability"] = cell_of(stored.nullable_integer("current_durability"));
			add_affix_fields(values, read_affix_columns([&stored](std::string_view column)
			                                            { return stored.nullable_integer(column); }));
		}

		// A player_items row's item_quarantine state.
		void copy_bag_state(const strict_row& stored, hb::shared::db::fields& values)
		{
			copy_item_state(stored, values);
			values["usage_count"] = stored.integer("usage_count");
			values["is_soulbound"] = stored.integer("is_soulbound");
			values["location"] = stored.integer("location");
			values["worn_slot"] = stored.integer("worn_slot");
			values["mail_letter_id"] = cell_of(stored.nullable_integer("mail_letter_id"));
			values["obtained_when"] = stored.integer("obtained_when");
		}

		[[nodiscard]] std::vector<hb::shared::db::value> values_of(const std::vector<item_uiid>& uiids)
		{
			std::vector<hb::shared::db::value> values;
			values.reserve(uiids.size());
			for (const item_uiid uiid : uiids)
			{
				values.emplace_back(provenance_id_of(uiid));
			}
			return values;
		}

		[[nodiscard]] bool read_copies(row_source& source, item_uiid uiid, item_copies& found)
		{
			const std::int64_t provenance_id = provenance_id_of(uiid);
			const hb::shared::db::where by_link{{std::string(item_provenance_link), provenance_id}};
			const auto provenance = source.select(schema_kind::player, std::string(item_provenance_table),
			                                      {"item_id", std::string(holder_kind_column), "last_touched_by_character_id"},
			                                      {{std::string(item_provenance_key), provenance_id}});
			if (!provenance.has_value())
			{
				return false;
			}
			std::optional<std::int64_t> last_toucher;
			if (!provenance->empty())
			{
				const strict_row row(*provenance, (*provenance)[0]);
				found.provenance_holder = static_cast<item_holder>(row.integer(holder_kind_column));
				found.item_id = row.integer("item_id");
				last_toucher = row.nullable_integer("last_touched_by_character_id");
			}

			const auto bag = source.select(
				schema_kind::player, std::string(player_items_table),
				with_affix_columns({std::string(player_items_key), "account_id", "character_id", "item_id", "color_id",
				                    "quantity", "current_durability", "usage_count", "is_soulbound", "location", "worn_slot",
				                    "mail_letter_id", "obtained_when"}),
				by_link);
			if (!bag.has_value())
			{
				return false;
			}
			for (const hb::shared::db::row_set::row_view stored : *bag)
			{
				const strict_row row(*bag, stored);
				item_copy copy;
				copy.source = item_holder::player_items;
				copy.row_id = row.integer(player_items_key);
				copy.account_id = row.integer("account_id");
				copy.character_id = row.nullable_integer("character_id");
				copy_bag_state(row, copy.quarantine_values);
				found.copies.push_back(std::move(copy));
			}

			// A ground copy's holder is the provenance's last toucher, if that character still exists.
			std::optional<std::int64_t> toucher_account;
			if (last_toucher.has_value())
			{
				const auto toucher = source.select(schema_kind::player, "characters", {"account_id"}, {{"id", *last_toucher}});
				if (!toucher.has_value())
				{
					return false;
				}
				if (!toucher->empty())
				{
					toucher_account = strict_row(*toucher, (*toucher)[0]).integer("account_id");
				}
			}
			const auto ground = source.select(
				schema_kind::gamedata, std::string(ground_items_table),
				with_affix_columns({"ground_instance_id", "item_id", "color_id", "quantity", "current_durability",
				                    "usage_count", "map_id", "x", "y"}),
				by_link);
			if (!ground.has_value())
			{
				return false;
			}
			for (const hb::shared::db::row_set::row_view stored : *ground)
			{
				const strict_row row(*ground, stored);
				item_copy copy;
				copy.source = item_holder::ground_items;
				copy.row_id = row.integer("ground_instance_id");
				if (toucher_account.has_value())
				{
					copy.account_id = toucher_account;
					copy.character_id = last_toucher;
				}
				copy_item_state(row, copy.quarantine_values);
				copy.quarantine_values["usage_count"] = row.integer("usage_count");
				copy.quarantine_values["map_id"] = row.integer("map_id");
				copy.quarantine_values["x"] = row.integer("x");
				copy.quarantine_values["y"] = row.integer("y");
				found.copies.push_back(std::move(copy));
			}

			const auto pooled = source.select(
				schema_kind::gamedata, std::string(buyback_history_table),
				with_affix_columns({"id", "account_id", "character_id", "item_id", "color_id", "quantity",
				                    "current_durability", "is_soulbound", "shop_id", "sale_value"}),
				by_link);
			if (!pooled.has_value())
			{
				return false;
			}
			for (const hb::shared::db::row_set::row_view stored : *pooled)
			{
				const strict_row row(*pooled, stored);
				item_copy copy;
				copy.source = item_holder::buyback_history;
				copy.row_id = row.integer("id");
				copy.account_id = row.integer("account_id");
				copy.character_id = row.integer("character_id");
				copy_item_state(row, copy.quarantine_values);
				copy.quarantine_values["is_soulbound"] = row.integer("is_soulbound");
				copy.quarantine_values["shop_id"] = row.integer("shop_id");
				copy.quarantine_values["sale_value"] = row.integer("sale_value");
				found.copies.push_back(std::move(copy));
			}
			for (item_copy& copy : found.copies)
			{
				copy.quarantine_values[std::string(item_provenance_link)] = provenance_id;
				copy.quarantine_values["source_kind"] = holder_value(copy.source);
				copy.quarantine_values["source_row_id"] = copy.row_id;
				copy.quarantine_values["account_id"] = cell_of(copy.account_id);
				copy.quarantine_values["character_id"] = cell_of(copy.character_id);
				if (found.item_id == 0)
				{
					found.item_id = std::get<std::int64_t>(copy.quarantine_values["item_id"]);
				}
			}
			return true;
		}

		// Each row's list column, counted.
		[[nodiscard]] bool count_rows(row_source& source, schema_kind schema, std::string_view table,
		                              std::string_view column, const std::vector<item_uiid>& ids,
		                              std::map<item_uiid, int>& counts)
		{
			if (ids.empty())
			{
				return true;
			}
			const std::string list_column(column);
			const auto rows = source.select(schema, std::string(table), {list_column}, {},
			                                hb::shared::db::one_of{list_column, values_of(ids)});
			if (!rows.has_value())
			{
				return false;
			}
			for (const hb::shared::db::row_set::row_view stored : *rows)
			{
				++counts[uiid_of_link(strict_row(*rows, stored).integer(list_column))];
			}
			return true;
		}
	} // namespace

	bool uiid_sequence::seed(std::int64_t stored_high)
	{
		if (stored_high < 0 || static_cast<std::uint64_t>(stored_high) > last)
		{
			m_next = 0;
			return false;
		}
		m_next = static_cast<std::uint64_t>(stored_high) + 1;
		m_reserved = static_cast<std::uint64_t>(stored_high);
		return true;
	}

	std::uint32_t uiid_sequence::reserve_block()
	{
		m_reserved = std::min<std::uint64_t>(m_reserved + block, last);
		return static_cast<std::uint32_t>(m_reserved);
	}

	std::optional<item_uiid> uiid_sequence::take()
	{
		if (m_next == 0 || m_next > last)
		{
			return std::nullopt;
		}
		if (m_next > m_reserved)
		{
			const std::uint32_t reserved = reserve_block();
			if (m_on_raise)
			{
				m_on_raise(reserved);
			}
		}
		return static_cast<item_uiid>(static_cast<std::uint32_t>(m_next++));
	}

	std::optional<item_uiid> item_id_sequences::take_uiid()
	{
		const std::optional<item_uiid> uiid = uiids.take();
		if (!uiid.has_value() && uiid_refusals++ % uiid_refusal_log_every == 0)
		{
			log::error("item uiids: all {} are issued - a whole item was refused ({} refusal(s) so far)", uiid_sequence::last,
			           uiid_refusals);
		}
		return uiid;
	}

	item_uiid uiid_of_link(std::optional<std::int64_t> link)
	{
		if (!link.has_value() || *link <= 0 || *link > static_cast<std::int64_t>(std::numeric_limits<std::uint32_t>::max()))
		{
			return item_uiid::none;
		}
		return static_cast<item_uiid>(static_cast<std::uint32_t>(*link));
	}

	hb::shared::db::value link_cell(item_uiid uiid)
	{
		if (uiid == item_uiid::none)
		{
			return nullptr;
		}
		return provenance_id_of(uiid);
	}

	write_op provenance_row_insert(item_uiid uiid, std::int64_t item_id, const item_creation& creation,
	                               item_holder holder, std::int64_t now)
	{
		const std::string key(item_provenance_key);
		hb::shared::db::fields values{{key, provenance_id_of(uiid)},
		                              {std::string(uiid_column), provenance_id_of(uiid)},
		                              {"item_id", item_id},
		                              {std::string(holder_kind_column), holder_value(holder)}};
		if (creation.kind.has_value())
		{
			values["origin_kind"] = static_cast<std::int64_t>(*creation.kind);
			values["origin_ref"] = cell_of(creation.ref);
			values["created_by_character_id"] = cell_of(creation.maker);
			values["created_map_id"] = cell_of(creation.map_id);
			values["created_at"] = now;
		}
		return write_op{write_kind::insert, schema_kind::player, std::string(item_provenance_table), std::move(values),
		                {{key, provenance_id_of(uiid)}}};
	}

	write_op provenance_handoff(item_uiid uiid, item_holder from, item_holder to, std::optional<std::int64_t> toucher,
	                            std::int64_t now)
	{
		hb::shared::db::fields values{{std::string(holder_kind_column), holder_value(to)}};
		if (toucher.has_value())
		{
			values["last_touched_by_character_id"] = *toucher;
			values["last_touched_at"] = now;
		}
		write_op op{write_kind::update, schema_kind::player, std::string(item_provenance_table), std::move(values),
		            {{std::string(item_provenance_key), provenance_id_of(uiid)},
		             {std::string(holder_kind_column), holder_value(from)}}};
		op.must_match = true;
		return op;
	}

	write_op provenance_set_holder(item_uiid uiid, item_holder holder)
	{
		return write_op{write_kind::update, schema_kind::player, std::string(item_provenance_table),
		                {{std::string(holder_kind_column), holder_value(holder)}},
		                {{std::string(item_provenance_key), provenance_id_of(uiid)}}};
	}

	write_op provenance_row_remove(item_uiid uiid)
	{
		return write_op{write_kind::remove, schema_kind::player, std::string(item_provenance_table), {},
		                {{std::string(item_provenance_key), provenance_id_of(uiid)}}};
	}

	write_op provenance_destroyed(item_uiid uiid, item_holder expected)
	{
		write_op op = provenance_set_holder(uiid, item_holder::destroyed);
		op.condition[std::string(holder_kind_column)] = holder_value(expected);
		return op;
	}

	write_op provenance_row_remove(item_uiid uiid, item_holder expected)
	{
		write_op op = provenance_row_remove(uiid);
		op.condition[std::string(holder_kind_column)] = holder_value(expected);
		return op;
	}

	write_op uiid_watermark_raise(std::uint32_t reserved_through, std::int64_t now)
	{
		const std::string key(item_uiid_watermark_key);
		const std::int64_t row = hb::shared::schema::models::item_uiid_watermark_row_id;
		return write_op{write_kind::update, schema_kind::player,
		                std::string(hb::shared::schema::models::item_uiid_watermark_table),
		                {{std::string(reserved_through_column), static_cast<std::int64_t>(reserved_through)},
		                 {"reserved_at", now}},
		                {{key, row}}};
	}

	write_op quarantine_row_insert(std::int64_t id, hb::shared::db::fields values, std::int64_t now)
	{
		const std::string key(item_quarantine_key);
		values[key] = id;
		values["quarantined_at"] = now;
		return write_op{write_kind::insert, schema_kind::player, std::string(item_quarantine_table), std::move(values),
		                {{key, id}}};
	}

	write_op flag_event_insert(std::int64_t id, std::int64_t account_id, std::optional<std::int64_t> character_id,
	                           flag_kind kind, item_uiid uiid, std::optional<std::int64_t> quarantine_id,
	                           std::optional<std::int64_t> connection_id, std::int64_t now)
	{
		const std::string key(flag_events_key);
		return write_op{write_kind::insert,
		                schema_kind::player,
		                std::string(flag_events_table),
		                {{key, id},
		                 {"account_id", account_id},
		                 {"character_id", cell_of(character_id)},
		                 {"connection_id", cell_of(connection_id)},
		                 {"flag_kind", static_cast<std::int64_t>(kind)},
		                 {std::string(uiid_column), link_cell(uiid)},
		                 {"quarantine_id", cell_of(quarantine_id)},
		                 {"flagged_at", now}},
		                {{key, id}}};
	}

	item_copies load_item_copies(row_source& source, item_uiid uiid)
	{
		item_copies found;
		try
		{
			found.read_failed = !read_copies(source, uiid, found);
		}
		catch (const std::exception& failure)
		{
			log::error("item verdict: reading item uiid {} failed: {}", static_cast<std::uint32_t>(uiid), failure.what());
			found.read_failed = true;
		}
		if (found.read_failed)
		{
			found = item_copies{};
			found.read_failed = true;
		}
		return found;
	}

	bool read_item_presence(row_source& source, const std::vector<item_uiid>& uiids, item_presence& into)
	{
		if (uiids.empty())
		{
			return true;
		}
		const std::string key(item_provenance_key);
		const std::string uiid_name(uiid_column);
		const auto provenance = source.select(schema_kind::player, std::string(item_provenance_table),
		                                      {key, uiid_name, std::string(holder_kind_column)}, {},
		                                      hb::shared::db::one_of{key, values_of(uiids)});
		if (!provenance.has_value())
		{
			return false;
		}
		for (const hb::shared::db::row_set::row_view stored : *provenance)
		{
			const strict_row row(*provenance, stored);
			const std::int64_t id = row.integer(key);
			if (row.integer(uiid_name) != id)
			{
				// never minted so: the copy's uiid on the wire would not be this row's
				log::error("item provenance: row {} holds uiid {} - the world mints them equal", id, row.integer(uiid_name));
			}
			into.provenance[uiid_of_link(id)] = static_cast<item_holder>(row.integer(holder_kind_column));
		}
		return count_rows(source, schema_kind::gamedata, ground_items_table, item_provenance_link, uiids,
		                  into.ground_rows) &&
		       count_rows(source, schema_kind::gamedata, buyback_history_table, item_provenance_link, uiids,
		                  into.buyback_rows) &&
		       count_rows(source, schema_kind::player, player_items_table, item_provenance_link, uiids, into.bag_rows);
	}

	std::optional<std::vector<link_breach>> read_link_breaches(row_source& source, const std::set<std::int64_t>& whole_types,
	                                                           const std::set<std::int64_t>& stack_types)
	{
		using hb::shared::db::aggregate_kind;
		std::vector<link_breach> found;
		try
		{
			const std::string link(item_provenance_link);
			const auto grouped = source.select_grouped(
				schema_kind::player, std::string(player_items_table), {"item_id"},
				{{aggregate_kind::count_all, {}}, {aggregate_kind::count, link},
			     {aggregate_kind::count, std::string(affix_id_column)}},
				{});
			if (!grouped.has_value())
			{
				return std::nullopt;
			}
			constexpr hb::shared::db::column_index item_at = 0;
			constexpr hb::shared::db::column_index rows_at = 1;
			constexpr hb::shared::db::column_index linked_at = 2;
			constexpr hb::shared::db::column_index affixed_at = 3;
			std::vector<std::int64_t> breaching;
			for (const hb::shared::db::row_set::row_view row : *grouped)
			{
				const std::int64_t item_id = row.int64(item_at);
				const bool whole_breach = whole_types.contains(item_id) && row.int64(linked_at) < row.int64(rows_at);
				// a stack type's affixed copies are whole: any link or affix asks for the rows
				const bool stack_breach =
					stack_types.contains(item_id) && (row.int64(linked_at) > 0 || row.int64(affixed_at) > 0);
				if (whole_breach || stack_breach)
				{
					breaching.push_back(item_id);
				}
			}
			for (const std::int64_t item_id : breaching)
			{
				const bool whole = whole_types.contains(item_id);
				const auto rows = source.select(
					schema_kind::player, std::string(player_items_table),
					with_affix_columns({std::string(player_items_key), link, "account_id", "character_id", "item_id",
					                    "color_id", "quantity", "current_durability", "usage_count", "is_soulbound",
					                    "location", "worn_slot", "mail_letter_id", "obtained_when"}),
					{{"item_id", item_id}});
				if (!rows.has_value())
				{
					return std::nullopt;
				}
				for (const hb::shared::db::row_set::row_view stored : *rows)
				{
					const strict_row row(*rows, stored);
					const std::optional<std::int64_t> held_link = row.nullable_integer(link);
					const bool affixed = row.nullable_integer(affix_id_column).has_value();
					if (whole ? held_link.has_value() : affixed == held_link.has_value())
					{
						continue; // within the rule
					}
					link_breach breach;
					breach.row_id = row.integer(player_items_key);
					breach.item_id = item_id;
					breach.account_id = row.integer("account_id");
					breach.character_id = row.nullable_integer("character_id");
					breach.link = uiid_of_link(held_link);
					copy_bag_state(row, breach.quarantine_values);
					breach.quarantine_values["source_kind"] = holder_value(item_holder::player_items);
					breach.quarantine_values["source_row_id"] = breach.row_id;
					breach.quarantine_values["account_id"] = breach.account_id;
					breach.quarantine_values["character_id"] = cell_of(breach.character_id);
					if (breach.link != item_uiid::none)
					{
						breach.quarantine_values[link] = provenance_id_of(breach.link);
					}
					found.push_back(std::move(breach));
				}
			}
		}
		catch (const std::exception& failure)
		{
			log::error("item provenance: the stack-rule sweep's read failed: {}", failure.what());
			return std::nullopt;
		}
		return found;
	}

} // namespace hb::server
