#include "persistence_provenance.h"

#include "item_affix.h"
#include "persistence_character.h"
#include "persistence_player.h"

#include "shared/util/log.h"

#include <exception>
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

		[[nodiscard]] std::vector<hb::shared::db::value> values_of(const std::vector<std::int64_t>& ids)
		{
			return {ids.begin(), ids.end()};
		}

		[[nodiscard]] bool read_copies(row_source& source, std::int64_t uid, item_copies& found)
		{
			const hb::shared::db::where by_uid{{std::string(item_uid_column), uid}};
			const auto provenance = source.select(schema_kind::player, std::string(item_provenance_table),
			                                      {"item_id", std::string(holder_kind_column), "last_touched_by_character_id"},
			                                      by_uid);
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
				with_affix_columns({"account_id", "character_id", "item_id", "color_id", "quantity", "current_durability",
				                    "usage_count", "is_soulbound", "location", "worn_slot", "mail_letter_id",
				                    "obtained_when"}),
				{{std::string(player_items_key), uid}});
			if (!bag.has_value())
			{
				return false;
			}
			for (const hb::shared::db::row_set::row_view stored : *bag)
			{
				const strict_row row(*bag, stored);
				item_copy copy;
				copy.source = item_holder::player_items;
				copy.row_id = uid;
				copy.account_id = row.integer("account_id");
				copy.character_id = row.nullable_integer("character_id");
				copy_item_state(row, copy.quarantine_values);
				copy.quarantine_values["usage_count"] = row.integer("usage_count");
				copy.quarantine_values["is_soulbound"] = row.integer("is_soulbound");
				copy.quarantine_values["location"] = row.integer("location");
				copy.quarantine_values["worn_slot"] = row.integer("worn_slot");
				copy.quarantine_values["mail_letter_id"] = cell_of(row.nullable_integer("mail_letter_id"));
				copy.quarantine_values["obtained_when"] = row.integer("obtained_when");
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
				by_uid);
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
				by_uid);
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
				copy.quarantine_values[std::string(item_uid_column)] = uid;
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
		                              std::string_view column, const std::vector<std::int64_t>& ids,
		                              std::map<std::int64_t, int>& counts)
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
				++counts[strict_row(*rows, stored).integer(list_column)];
			}
			return true;
		}
	} // namespace

	write_op provenance_row_insert(std::int64_t uid, std::int64_t item_id, const item_creation& creation,
	                               item_holder holder, std::int64_t now)
	{
		const std::string key(item_uid_column);
		hb::shared::db::fields values{{key, uid}, {"item_id", item_id}, {std::string(holder_kind_column), holder_value(holder)}};
		if (creation.kind.has_value())
		{
			values["origin_kind"] = static_cast<std::int64_t>(*creation.kind);
			values["origin_ref"] = cell_of(creation.ref);
			values["created_by_character_id"] = cell_of(creation.maker);
			values["created_map_id"] = cell_of(creation.map_id);
			values["created_at"] = now;
		}
		return write_op{write_kind::insert, schema_kind::player, std::string(item_provenance_table), std::move(values),
		                {{key, uid}}};
	}

	write_op provenance_handoff(std::int64_t uid, item_holder from, item_holder to, std::optional<std::int64_t> toucher,
	                            std::int64_t now)
	{
		hb::shared::db::fields values{{std::string(holder_kind_column), holder_value(to)}};
		if (toucher.has_value())
		{
			values["last_touched_by_character_id"] = *toucher;
			values["last_touched_at"] = now;
		}
		write_op op{write_kind::update, schema_kind::player, std::string(item_provenance_table), std::move(values),
		            {{std::string(item_uid_column), uid}, {std::string(holder_kind_column), holder_value(from)}}};
		op.must_match = true;
		return op;
	}

	write_op provenance_set_holder(std::int64_t uid, item_holder holder)
	{
		return write_op{write_kind::update, schema_kind::player, std::string(item_provenance_table),
		                {{std::string(holder_kind_column), holder_value(holder)}}, {{std::string(item_uid_column), uid}}};
	}

	write_op provenance_row_remove(std::int64_t uid)
	{
		return write_op{write_kind::remove, schema_kind::player, std::string(item_provenance_table), {},
		                {{std::string(item_uid_column), uid}}};
	}

	write_op provenance_destroyed(std::int64_t uid, item_holder expected)
	{
		write_op op = provenance_set_holder(uid, item_holder::destroyed);
		op.condition[std::string(holder_kind_column)] = holder_value(expected);
		return op;
	}

	write_op provenance_row_remove(std::int64_t uid, item_holder expected)
	{
		write_op op = provenance_row_remove(uid);
		op.condition[std::string(holder_kind_column)] = holder_value(expected);
		return op;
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
	                           flag_kind kind, std::int64_t uid, std::optional<std::int64_t> quarantine_id,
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
		                 {std::string(item_uid_column), uid},
		                 {"quarantine_id", cell_of(quarantine_id)},
		                 {"flagged_at", now}},
		                {{key, id}}};
	}

	item_copies load_item_copies(row_source& source, std::int64_t uid)
	{
		item_copies found;
		try
		{
			found.read_failed = !read_copies(source, uid, found);
		}
		catch (const std::exception& failure)
		{
			log::error("item verdict: reading item uid {} failed: {}", uid, failure.what());
			found.read_failed = true;
		}
		if (found.read_failed)
		{
			found = item_copies{};
			found.read_failed = true;
		}
		return found;
	}

	bool read_item_presence(row_source& source, const std::vector<std::int64_t>& uids,
	                        const std::vector<std::int64_t>& buyback_uids, item_presence& into)
	{
		if (!uids.empty())
		{
			const std::string key(item_uid_column);
			const auto provenance = source.select(schema_kind::player, std::string(item_provenance_table),
			                                      {key, std::string(holder_kind_column)}, {},
			                                      hb::shared::db::one_of{key, values_of(uids)});
			if (!provenance.has_value())
			{
				return false;
			}
			for (const hb::shared::db::row_set::row_view stored : *provenance)
			{
				const strict_row row(*provenance, stored);
				into.provenance[row.integer(key)] = static_cast<item_holder>(row.integer(holder_kind_column));
			}
		}
		if (!count_rows(source, schema_kind::gamedata, ground_items_table, item_uid_column, uids, into.ground_rows) ||
		    !count_rows(source, schema_kind::gamedata, buyback_history_table, item_uid_column, uids, into.buyback_rows))
		{
			return false;
		}
		std::map<std::int64_t, int> bag_rows;
		if (!count_rows(source, schema_kind::player, player_items_table, player_items_key, buyback_uids, bag_rows))
		{
			return false;
		}
		for (const auto& [uid, rows] : bag_rows)
		{
			into.bag_rows.insert(uid);
		}
		return true;
	}

} // namespace hb::server
