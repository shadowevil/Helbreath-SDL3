#include "persistence_ledger.h"

#include "item_affix.h"
#include "persistence_character.h"
#include "persistence_mail.h"
#include "persistence_player.h"
#include "persistence_provenance.h"

#include "shared/game/item.h"
#include "shared/util/log.h"
#include "shared/util/unix_time.h"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <functional>
#include <set>
#include <string>

namespace hb::server
{

	namespace
	{
		using hb::shared::db::schema_kind;

		constexpr std::string_view holder_kind_name = "holder_kind";
		constexpr std::string_view holder_id_name = "holder_id";
		constexpr std::string_view item_id_name = "item_id";
		constexpr std::string_view quantity_name = "quantity";
		constexpr std::string_view updated_at_name = "updated_at";
		constexpr std::string_view opened_at_name = "opened_at";
		// HB-0889: ledger_audits
		constexpr std::string_view minted_name = "minted";
		constexpr std::string_view destroyed_name = "destroyed";
		constexpr std::string_view held_name = "held";
		constexpr std::string_view drift_name = "drift";
		constexpr std::string_view audited_at_name = "audited_at";

		[[nodiscard]] hb::shared::db::value cell_of(const std::optional<std::int64_t>& stored)
		{
			if (stored.has_value())
			{
				return *stored;
			}
			return nullptr;
		}

		[[nodiscard]] hb::shared::db::where key_condition(const ledger_key& key)
		{
			return {{std::string(holder_kind_name), static_cast<std::int64_t>(key.account.kind)},
			        {std::string(holder_id_name), key.account.id},
			        {std::string(item_id_name), key.item_id}};
		}

		[[nodiscard]] const std::vector<std::string>& balance_columns()
		{
			static const std::vector<std::string> columns{std::string(holder_kind_name), std::string(holder_id_name),
			                                              std::string(item_id_name), std::string(quantity_name),
			                                              std::string(updated_at_name)};
			return columns;
		}
	} // namespace

	const row_shape& balance_row_shape()
	{
		static const row_shape shape{schema_kind::player,
		                             std::string(stack_balances_table),
		                             {std::string(holder_kind_name), std::string(holder_id_name), std::string(item_id_name),
		                              std::string(quantity_name), std::string(updated_at_name)},
		                             {std::string(holder_kind_name), std::string(holder_id_name), std::string(item_id_name)}};
		return shape;
	}

	write_op balance_row_write(const ledger_key& key, std::int64_t quantity, std::optional<std::int64_t> written_at)
	{
		if (quantity <= 0)
		{
			// absence is 0: the database refuses a stored 0 (CHECK quantity > 0)
			return write_op{write_kind::remove, schema_kind::player, std::string(stack_balances_table), {},
			                key_condition(key)};
		}
		return shaped_row(write_kind::overwrite, balance_row_shape(),
		                  {static_cast<std::int64_t>(key.account.kind), key.account.id, key.item_id, quantity,
		                   written_at.has_value() ? hb::shared::db::value{*written_at} : hb::shared::db::value{nullptr}});
	}

	write_op stack_correction_insert(const stack_correction& correction)
	{
		const std::string key(stack_corrections_key);
		return write_op{write_kind::insert,
		                schema_kind::player,
		                std::string(stack_corrections_table),
		                {{key, correction.id},
		                 {"account_id", cell_of(correction.account_id)},
		                 {"character_id", cell_of(correction.character_id)},
		                 {"connection_id", cell_of(correction.connection_id)},
		                 {std::string(holder_kind_name), static_cast<std::int64_t>(correction.key.account.kind)},
		                 {std::string(holder_id_name), correction.key.account.id},
		                 {std::string(item_id_name), correction.key.item_id},
		                 {"actual_quantity", correction.actual_quantity},
		                 {"ledger_quantity", correction.ledger_quantity},
		                 {"check_point", static_cast<std::int64_t>(correction.check_point)},
		                 {"cause", cell_of(correction.cause)},
		                 {"is_enforced", std::int64_t{correction.is_enforced ? 1 : 0}},
		                 {"corrected_at", correction.corrected_at}},
		                {{key, correction.id}}};
	}

	write_op stack_flag_event_insert(std::int64_t id, std::int64_t account_id, std::optional<std::int64_t> character_id,
	                                 std::int64_t correction_id, std::optional<std::int64_t> connection_id,
	                                 std::int64_t now)
	{
		const std::string key(flag_events_key);
		return write_op{write_kind::insert,
		                schema_kind::player,
		                std::string(flag_events_table),
		                {{key, id},
		                 {"account_id", account_id},
		                 {"character_id", cell_of(character_id)},
		                 {"connection_id", cell_of(connection_id)},
		                 {"flag_kind", static_cast<std::int64_t>(flag_kind::stack_correction)},
		                 {"stack_correction_id", correction_id},
		                 {"flagged_at", now}},
		                {{key, id}}};
	}

	bool read_balances(row_source& source, ledger_holder kind, const std::vector<std::int64_t>& ids,
	                   std::vector<stored_balance>& into)
	{
		if (ids.empty())
		{
			return true;
		}
		try
		{
			const auto rows = source.select(schema_kind::player, std::string(stack_balances_table), balance_columns(),
			                                {{std::string(holder_kind_name), static_cast<std::int64_t>(kind)}},
			                                hb::shared::db::one_of{std::string(holder_id_name), {ids.begin(), ids.end()}});
			if (!rows.has_value())
			{
				return false;
			}
			for (const hb::shared::db::row_set::row_view stored : *rows)
			{
				const strict_row row(*rows, stored);
				into.push_back({.key = {.account = {.kind = kind, .id = row.integer(holder_id_name)},
				                        .item_id = row.integer(item_id_name)},
				                .quantity = row.integer(quantity_name),
				                .updated_at = row.nullable_integer(updated_at_name)});
			}
			return true;
		}
		catch (const std::exception& error)
		{
			log::error("ledger: the balance read failed: {}", error.what());
			return false;
		}
	}

	bool read_all_balances(row_source& source, ledger_holder kind, std::vector<stored_balance>& into)
	{
		try
		{
			const auto rows = source.select(schema_kind::player, std::string(stack_balances_table), balance_columns(),
			                                {{std::string(holder_kind_name), static_cast<std::int64_t>(kind)}});
			if (!rows.has_value())
			{
				return false;
			}
			for (const hb::shared::db::row_set::row_view stored : *rows)
			{
				const strict_row row(*rows, stored);
				into.push_back({.key = {.account = {.kind = kind, .id = row.integer(holder_id_name)},
				                        .item_id = row.integer(item_id_name)},
				                .quantity = row.integer(quantity_name),
				                .updated_at = row.nullable_integer(updated_at_name)});
			}
			return true;
		}
		catch (const std::exception& error)
		{
			log::error("ledger: the boot balance read failed: {}", error.what());
			return false;
		}
	}

	// --- S6 ---

	std::optional<std::map<std::int64_t, std::optional<std::int64_t>>> read_ledger_types(row_source& source)
	{
		try
		{
			const auto rows = source.select(schema_kind::player, std::string(stack_ledger_types_table),
			                                {std::string(item_id_name), std::string(opened_at_name)}, {});
			if (!rows.has_value())
			{
				return std::nullopt;
			}
			std::map<std::int64_t, std::optional<std::int64_t>> types;
			for (const hb::shared::db::row_set::row_view stored : *rows)
			{
				const strict_row row(*rows, stored);
				types[row.integer(item_id_name)] = row.nullable_integer(opened_at_name);
			}
			return types;
		}
		catch (const std::exception& error)
		{
			log::error("ledger: stack_ledger_types could not be read: {}", error.what());
			return std::nullopt;
		}
	}

	write_op ledger_type_write(std::int64_t item_id, std::int64_t opened_at)
	{
		static const row_shape shape{schema_kind::player,
		                             std::string(stack_ledger_types_table),
		                             {std::string(item_id_name), std::string(opened_at_name)},
		                             {std::string(item_id_name)}};
		return shaped_row(write_kind::overwrite, shape, {item_id, opened_at});
	}

	write_op ledger_type_remove(std::int64_t item_id)
	{
		return write_op{write_kind::remove, schema_kind::player, std::string(stack_ledger_types_table), {},
		                {{std::string(item_id_name), item_id}}};
	}

	namespace
	{
		[[nodiscard]] hb::shared::db::one_of list_of(std::string_view column, const std::set<std::int64_t>& ids)
		{
			return hb::shared::db::one_of{std::string(column), {ids.begin(), ids.end()}};
		}

		// One read; false when it failed (the caller then fails the boot).
		[[nodiscard]] bool each_row(row_source& source, schema_kind schema, std::string_view table,
		                            const std::vector<std::string>& columns, const std::optional<hb::shared::db::one_of>& list,
		                            const std::function<void(const strict_row&)>& visit)
		{
			const auto rows = list.has_value() ? source.select(schema, std::string(table), columns, {}, *list)
			                                   : source.select(schema, std::string(table), columns, {});
			if (!rows.has_value())
			{
				return false;
			}
			for (const hb::shared::db::row_set::row_view stored : *rows)
			{
				visit(strict_row(*rows, stored));
			}
			return true;
		}

		// The buy-back stack rows of `types` (no affix): row -> units. HB-0898: a joining type's linked row counts, since
		// the same boot unit folds it into a stack (fold_joining_rows).
		[[nodiscard]] bool read_pool_stacks(row_source& source, const std::optional<hb::shared::db::one_of>& types,
		                                    std::map<ledger_key, std::int64_t>& into)
		{
			return each_row(source, schema_kind::gamedata, buyback_history_table,
			                {std::string(buyback_history_key), std::string(item_id_name), std::string(quantity_name),
			                 std::string(affix_id_column)},
			                types,
			                [&into](const strict_row& row)
			                {
				                if (row.nullable_integer(affix_id_column).has_value())
				                {
					                return;
				                }
				                const std::int64_t quantity = row.integer(quantity_name);
				                if (quantity > 0)
				                {
					                into[{.account = {.kind = ledger_holder::buyback, .id = row.integer(buyback_history_key)},
					                      .item_id = row.integer(item_id_name)}] += quantity;
				                }
			                });
		}
	} // namespace

	std::optional<joining_holdings> read_joining_holdings(row_source& source, const std::set<std::int64_t>& types,
	                                                      std::int64_t gold_item_id)
	{
		joining_holdings found;
		if (types.empty())
		{
			return found;
		}
		using hb::shared::game::item_location;
		const auto add = [&found](ledger_holder kind, std::int64_t id, std::int64_t item_id, std::int64_t quantity)
		{
			if (quantity > 0)
			{
				found.held[{.account = {.kind = kind, .id = id}, .item_id = item_id}] += quantity;
			}
		};
		try
		{
			// Each plain row as the holder its location names (contract 1; 0009's grouping).
			const bool rows = each_row(
				source, schema_kind::player, player_items_table,
				{"character_id", "account_id", std::string(item_id_name), std::string(quantity_name), "location",
			     std::string(mail_letter_id_column), std::string(affix_id_column)},
				list_of(item_id_name, types),
				[&add](const strict_row& row)
				{
					if (row.nullable_integer(affix_id_column).has_value())
					{
						return; // an affixed copy is whole: provenance, never the ledger
					}
					const std::int64_t location = row.integer("location");
					const std::int64_t item_id = row.integer(item_id_name);
					const std::int64_t quantity = row.integer(quantity_name);
					const std::optional<std::int64_t> character = row.nullable_integer("character_id");
					const std::optional<std::int64_t> letter = row.nullable_integer(mail_letter_id_column);
					const bool carried = location == static_cast<std::int64_t>(item_location::inventory) ||
					                     location == static_cast<std::int64_t>(item_location::equipped);
					if (carried && character.has_value())
					{
						add(ledger_holder::bag, *character, item_id, quantity);
					}
					else if (location == static_cast<std::int64_t>(item_location::storage))
					{
						add(ledger_holder::storage, row.integer("account_id"), item_id, quantity);
					}
					else if (location == static_cast<std::int64_t>(item_location::mail) && letter.has_value())
					{
						add(ledger_holder::letter, *letter, item_id, quantity);
					}
				});
			const bool letters =
				!types.contains(gold_item_id) ||
				each_row(source, schema_kind::player, mail_letters_table, {std::string(mail_letters_key), "gold"},
				         std::nullopt,
				         [&add, gold_item_id](const strict_row& row)
				         { add(ledger_holder::letter, row.integer(mail_letters_key), gold_item_id, row.integer("gold")); });
			if (!rows || !letters || !read_pool_stacks(source, list_of(item_id_name, types), found.held))
			{
				return std::nullopt;
			}
			for (const ledger_holder kind :
			     {ledger_holder::bag, ledger_holder::storage, ledger_holder::letter, ledger_holder::buyback})
			{
				std::vector<stored_balance> all;
				if (!read_all_balances(source, kind, all))
				{
					return std::nullopt;
				}
				for (const stored_balance& balance : all)
				{
					if (types.contains(balance.key.item_id))
					{
						found.balances.push_back(balance);
					}
				}
			}
			return found;
		}
		catch (const std::exception& error)
		{
			log::error("ledger: the joining types' holders could not be read: {}", error.what());
			return std::nullopt;
		}
	}

	std::optional<joining_links> read_joining_links(row_source& source, const std::set<std::int64_t>& types)
	{
		joining_links found;
		if (types.empty())
		{
			return found;
		}
		const auto linked_plain = [](std::vector<joining_link>& into, std::string_view key)
		{
			return [&into, key](const strict_row& row)
			{
				const std::optional<std::int64_t> link = row.nullable_integer(item_provenance_link);
				if (link.has_value() && !row.nullable_integer(affix_id_column).has_value())
				{
					into.push_back({.row_id = row.integer(key), .uiid = uiid_of_link(link)});
				}
			};
		};
		try
		{
			const bool bag = each_row(source, schema_kind::player, player_items_table,
			                          {std::string(player_items_key), std::string(affix_id_column),
			                           std::string(item_provenance_link)},
			                          list_of(item_id_name, types), linked_plain(found.bag_rows, player_items_key));
			const bool pool = each_row(source, schema_kind::gamedata, buyback_history_table,
			                           {std::string(buyback_history_key), std::string(affix_id_column),
			                            std::string(item_provenance_link)},
			                           list_of(item_id_name, types), linked_plain(found.pool_rows, buyback_history_key));
			if (!bag || !pool)
			{
				return std::nullopt;
			}
			return found;
		}
		catch (const std::exception& error)
		{
			log::error("ledger: the joining types' provenance links could not be read: {}", error.what());
			return std::nullopt;
		}
	}

	std::optional<turned_whole_read> read_turned_whole_rows(row_source& source, const std::set<std::int64_t>& types)
	{
		turned_whole_read found;
		if (types.empty())
		{
			return found;
		}
		try
		{
			const bool rows = each_row(
				source, schema_kind::player, player_items_table,
				{std::string(player_items_key), "account_id", "character_id", std::string(item_id_name),
			     std::string(quantity_name), "location", "worn_slot", std::string(mail_letter_id_column), "pos_x",
			     "pos_y", "pos_z", "current_durability", "usage_count", "is_soulbound", "color_id", "obtained_when",
			     std::string(affix_id_column), std::string(item_provenance_link)},
				list_of(item_id_name, types),
				[&found](const strict_row& row)
				{
					if (row.nullable_integer(affix_id_column).has_value())
					{
						return; // an affixed copy was whole all along: its provenance was written with it
					}
					found.rows.push_back(turned_whole_row{
						.row_id = row.integer(player_items_key),
						.uiid = uiid_of_link(row.nullable_integer(item_provenance_link)),
						.account_id = row.integer("account_id"),
						.character_id = row.nullable_integer("character_id"),
						.item_id = row.integer(item_id_name),
						.quantity = row.integer(quantity_name),
						.location = row.integer("location"),
						.worn_slot = row.integer("worn_slot"),
						.mail_letter_id = row.nullable_integer(mail_letter_id_column),
						.pos_x = row.integer("pos_x"),
						.pos_y = row.integer("pos_y"),
						.pos_z = row.integer("pos_z"),
						.current_durability = row.nullable_integer("current_durability"),
						.usage_count = row.integer("usage_count"),
						.is_soulbound = row.integer("is_soulbound"),
						.color_id = row.integer("color_id"),
						.obtained_when = row.integer("obtained_when"),
					});
				});
			if (!rows)
			{
				return std::nullopt;
			}
			std::set<std::int64_t> characters;
			std::set<std::int64_t> letters;
			for (turned_whole_row& stored : found.rows)
			{
				if (stored.character_id.has_value())
				{
					characters.insert(*stored.character_id);
				}
				if (stored.mail_letter_id.has_value())
				{
					letters.insert(*stored.mail_letter_id);
				}
			}
			const auto mail = static_cast<std::int64_t>(hb::shared::game::item_location::mail);
			const bool held = characters.empty() ||
			                  each_row(source, schema_kind::player, player_items_table, {"character_id", "location"},
			                           list_of("character_id", characters),
			                           [&found, mail](const strict_row& row)
			                           {
				                           if (row.integer("location") != mail)
				                           {
					                           ++found.character_rows[row.integer("character_id")];
				                           }
			                           });
			const bool attached = letters.empty() ||
			                      each_row(source, schema_kind::player, player_items_table,
			                               {std::string(mail_letter_id_column)}, list_of(mail_letter_id_column, letters),
			                               [&found](const strict_row& row)
			                               { ++found.letter_rows[row.integer(mail_letter_id_column)]; });
			const bool holders = letters.empty() ||
			                     each_row(source, schema_kind::player, mail_letters_table,
			                              {std::string(mail_letters_key), "recipient_character_id", "gold"},
			                              list_of(mail_letters_key, letters),
			                              [&found](const strict_row& row)
			                              {
				                              found.letter_holders[row.integer(mail_letters_key)] =
					                              row.integer("recipient_character_id");
				                              if (row.integer("gold") > 0)
				                              {
					                              ++found.letter_rows[row.integer(mail_letters_key)]; // gold takes a slot
				                              }
			                              });
			if (!held || !attached || !holders)
			{
				return std::nullopt;
			}
			return found;
		}
		catch (const std::exception& error)
		{
			log::error("item provenance: the rows of the types made whole could not be read: {}", error.what());
			return std::nullopt;
		}
	}

	// --- HB-0889: the audit ---

	namespace
	{
		// A database-checked holder kind's table and key. `reusable` marks an AUTO_INCREMENT id the login server mints:
		// a counter reset can hand it out again, so its created_at tells the new holder from the gone one. Letter and
		// buy-back ids are the world's own, seeded past every balance (4.10).
		struct holder_table
		{
			schema_kind schema = schema_kind::player;
			std::string_view table;
			std::string_view key;
			bool reusable = false;
		};

		// Where a database-checked holder kind's rows live; nullopt for the kinds the tick checks (ground, treasury)
		// and the world accounts.
		[[nodiscard]] std::optional<holder_table> holder_table_of(ledger_holder kind)
		{
			switch (kind)
			{
			case ledger_holder::bag:
				return holder_table{schema_kind::player, characters_table, characters_key, true};
			case ledger_holder::storage:
				return holder_table{schema_kind::player, accounts_table, accounts_key, true};
			case ledger_holder::letter:
				return holder_table{schema_kind::player, mail_letters_table, mail_letters_key, false};
			case ledger_holder::buyback:
				return holder_table{schema_kind::gamedata, buyback_history_table, buyback_history_key, false};
			case ledger_holder::ground_pile:
			case ledger_holder::treasury:
			case ledger_holder::world_source:
			case ledger_holder::world_sink:
				return std::nullopt;
			}
			return std::nullopt;
		}

		// `ids` in IN-list slices of ledger_orphan_ids_per_read.
		[[nodiscard]] std::vector<std::vector<std::int64_t>> slices_of(const std::vector<std::int64_t>& ids)
		{
			std::vector<std::vector<std::int64_t>> slices;
			for (std::size_t first = 0; first < ids.size(); first += ledger_orphan_ids_per_read)
			{
				const std::size_t last = std::min(ids.size(), first + ledger_orphan_ids_per_read);
				slices.emplace_back(ids.begin() + static_cast<std::ptrdiff_t>(first),
				                    ids.begin() + static_cast<std::ptrdiff_t>(last));
			}
			return slices;
		}
	} // namespace

	ledger_audit_finding fold_ledger_audit(std::int64_t item_id, const std::map<std::int64_t, std::int64_t>& kind_sums)
	{
		ledger_audit_finding finding;
		finding.item_id = item_id;
		for (const auto& [kind, total] : kind_sums)
		{
			if (kind == static_cast<std::int64_t>(ledger_holder::world_source))
			{
				finding.minted = total;
			}
			else if (kind == static_cast<std::int64_t>(ledger_holder::world_sink))
			{
				finding.destroyed = total;
			}
			else
			{
				finding.held += total; // at most the six holder kinds' cells
			}
		}
		return finding;
	}

	write_op ledger_audit_insert(std::int64_t id, const ledger_audit_finding& finding, std::int64_t now)
	{
		const std::string key(ledger_audits_key);
		return write_op{write_kind::insert,
		                schema_kind::player,
		                std::string(ledger_audits_table),
		                {{key, id},
		                 {std::string(item_id_name), finding.item_id},
		                 {std::string(minted_name), finding.minted},
		                 {std::string(destroyed_name), finding.destroyed},
		                 {std::string(held_name), finding.held},
		                 {std::string(drift_name), finding.drift()},
		                 {std::string(audited_at_name), now}},
		                {{key, id}}};
	}

	std::optional<std::vector<std::int64_t>> read_ledger_audit_types(row_source& source)
	{
		try
		{
			const auto rows = source.select_grouped(schema_kind::player, std::string(stack_balances_table),
			                                        {std::string(item_id_name)},
			                                        {{hb::shared::db::aggregate_kind::count_all, {}}}, {});
			if (!rows.has_value())
			{
				return std::nullopt;
			}
			constexpr hb::shared::db::column_index item_at = 0;
			std::vector<std::int64_t> types;
			for (const hb::shared::db::row_set::row_view row : *rows)
			{
				types.push_back(row.int64(item_at));
			}
			return types;
		}
		catch (const std::exception& error)
		{
			log::error("ledger: the audit's type list could not be read: {}", error.what());
			return std::nullopt;
		}
	}

	std::optional<ledger_audit_finding> read_ledger_audit_type(row_source& source, std::int64_t item_id)
	{
		try
		{
			const auto rows = source.select_grouped(schema_kind::player, std::string(stack_balances_table),
			                                        {std::string(holder_kind_name)},
			                                        {{hb::shared::db::aggregate_kind::sum, std::string(quantity_name)}},
			                                        {{std::string(item_id_name), item_id}});
			if (!rows.has_value())
			{
				return std::nullopt;
			}
			constexpr hb::shared::db::column_index kind_at = 0;
			constexpr hb::shared::db::column_index sum_at = 1;
			std::map<std::int64_t, std::int64_t> kind_sums;
			for (const hb::shared::db::row_set::row_view row : *rows)
			{
				kind_sums[row.int64(kind_at)] = row.int64(sum_at);
			}
			return fold_ledger_audit(item_id, kind_sums);
		}
		catch (const std::exception& error)
		{
			log::error("ledger: the audit of item {} could not be read: {}", item_id, error.what());
			return std::nullopt;
		}
	}

	std::int64_t reused_id_bound(std::int64_t created_at)
	{
		return created_at - ledger_reused_id_margin_seconds;
	}

	bool balance_predates_holder(const stored_balance& balance, std::int64_t created_at,
	                             std::optional<std::int64_t> opened_at)
	{
		if (balance.updated_at.has_value())
		{
			return *balance.updated_at < reused_id_bound(created_at);
		}
		return opened_at.has_value() && *opened_at < reused_id_bound(created_at);
	}

	std::optional<ledger_orphan_read> read_ledger_orphans(row_source& source, ledger_holder kind,
	                                                      std::int64_t earliest_opening)
	{
		ledger_orphan_read read;
		const std::optional<holder_table> holders = holder_table_of(kind);
		if (!holders.has_value())
		{
			return read;
		}
		try
		{
			// Per holder of the kind: its rows, its dated rows and their earliest write (the database counts).
			using hb::shared::db::aggregate_kind;
			const auto grouped = source.select_grouped(
				schema_kind::player, std::string(stack_balances_table), {std::string(holder_id_name)},
				{{aggregate_kind::count_all, {}}, {aggregate_kind::count, std::string(updated_at_name)},
			     {aggregate_kind::minimum, std::string(updated_at_name)}},
				{{std::string(holder_kind_name), static_cast<std::int64_t>(kind)}});
			if (!grouped.has_value())
			{
				return std::nullopt;
			}
			constexpr hb::shared::db::column_index holder_at = 0;
			constexpr hb::shared::db::column_index rows_at = 1;
			constexpr hb::shared::db::column_index dated_at = 2;
			constexpr hb::shared::db::column_index earliest_at = 3;
			struct named_holder
			{
				std::int64_t id = 0;
				bool has_opening = false; // a row with no write time
				std::optional<std::int64_t> earliest;
			};
			std::vector<named_holder> named;
			std::vector<std::int64_t> named_ids;
			for (const hb::shared::db::row_set::row_view row : *grouped)
			{
				named.push_back({.id = row.int64(holder_at),
				                 .has_opening = row.int64(dated_at) < row.int64(rows_at),
				                 .earliest = row.is_null(earliest_at) ? std::nullopt
				                                                      : std::optional<std::int64_t>(row.int64(earliest_at))});
				named_ids.push_back(named.back().id);
			}
			// Which still have their row, and for an id the login server mints, when that holder was created.
			const std::string key(holders->key);
			std::vector<std::string> columns{key};
			if (holders->reusable)
			{
				columns.emplace_back(holder_created_at_column);
			}
			constexpr hb::shared::db::column_index existing_id_at = 0;
			constexpr hb::shared::db::column_index created_at_at = 1;
			std::map<std::int64_t, std::optional<std::int64_t>> existing;
			for (const std::vector<std::int64_t>& slice : slices_of(named_ids))
			{
				const auto rows = source.select(holders->schema, std::string(holders->table), columns, {},
				                                hb::shared::db::one_of{key, {slice.begin(), slice.end()}});
				if (!rows.has_value())
				{
					return std::nullopt;
				}
				for (const hb::shared::db::row_set::row_view row : *rows)
				{
					const bool dated = holders->reusable && !row.is_null(created_at_at);
					existing[row.int64(existing_id_at)] =
						dated ? std::optional<std::int64_t>(row.int64(created_at_at)) : std::nullopt;
				}
			}
			std::vector<std::int64_t> gone;
			std::vector<std::int64_t> suspects;
			for (const named_holder& holder : named)
			{
				const auto found = existing.find(holder.id);
				if (found == existing.end())
				{
					gone.push_back(holder.id);
					continue;
				}
				if (!found->second.has_value())
				{
					continue;
				}
				// a row written before the holder existed, or an opening from before it could have had one
				const std::int64_t created_at = *found->second;
				const bool dated_before = holder.earliest.has_value() && *holder.earliest < reused_id_bound(created_at);
				const bool opened_before = holder.has_opening && earliest_opening < reused_id_bound(created_at);
				if (dated_before || opened_before)
				{
					suspects.push_back(holder.id);
					read.created_at[holder.id] = created_at;
				}
			}
			for (const std::vector<std::int64_t>& slice : slices_of(gone))
			{
				if (!read_balances(source, kind, slice, read.gone))
				{
					return std::nullopt;
				}
			}
			for (const std::vector<std::int64_t>& slice : slices_of(suspects))
			{
				if (!read_balances(source, kind, slice, read.suspects))
				{
					return std::nullopt;
				}
			}
			return read;
		}
		catch (const std::exception& error)
		{
			log::error("ledger: the orphan sweep's read failed: {}", error.what());
			return std::nullopt;
		}
	}

	std::int64_t highest_balance_holder(hb::shared::db::database& player, ledger_holder kind)
	{
		return player.max_of(std::string(stack_balances_table), std::string(holder_id_name),
		                     {{std::string(holder_kind_name), static_cast<std::int64_t>(kind)}});
	}

	std::int64_t ledger_seed_floor(std::int64_t table_max, std::int64_t balance_max)
	{
		if (table_max < 0 || balance_max < 0)
		{
			return hb::shared::db::database::failed_call;
		}
		return std::max(table_max, balance_max);
	}

	std::int64_t ledger_now_db()
	{
		return hb::shared::util::to_db(hb::shared::util::now_unix_seconds());
	}

} // namespace hb::server
