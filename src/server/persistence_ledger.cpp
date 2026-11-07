#include "persistence_ledger.h"

#include "persistence_character.h"
#include "persistence_mail.h"
#include "persistence_player.h"
#include "persistence_provenance.h"

#include "shared/util/log.h"
#include "shared/util/unix_time.h"

#include <algorithm>
#include <cstddef>
#include <exception>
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

	write_op balance_row_write(const ledger_key& key, std::int64_t quantity, std::int64_t now)
	{
		if (quantity <= 0)
		{
			// absence is 0: the database refuses a stored 0 (CHECK quantity > 0)
			return write_op{write_kind::remove, schema_kind::player, std::string(stack_balances_table), {},
			                key_condition(key)};
		}
		return shaped_row(write_kind::overwrite, balance_row_shape(),
		                  {static_cast<std::int64_t>(key.account.kind), key.account.id, key.item_id, quantity, now});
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

	bool read_all_balances(hb::shared::db::database& player, ledger_holder kind, std::vector<stored_balance>& into)
	{
		const std::int64_t read = player.for_each_row(
			std::string(stack_balances_table), balance_columns(),
			{{std::string(holder_kind_name), static_cast<std::int64_t>(kind)}},
			[&into, kind](const hb::shared::db::live_row& row)
			{
				constexpr hb::shared::db::column_index id_at = 1;
				constexpr hb::shared::db::column_index item_at = 2;
				constexpr hb::shared::db::column_index quantity_at = 3;
				into.push_back({.key = {.account = {.kind = kind, .id = row.int64(id_at)}, .item_id = row.int64(item_at)},
				                .quantity = row.int64(quantity_at)});
				return true;
			});
		return read >= 0 && player.last_failure().kind == hb::shared::db::failure_kind::none;
	}

	// --- S6 ---

	std::optional<std::map<std::int64_t, std::optional<std::int64_t>>> read_ledger_types(hb::shared::db::database& player)
	{
		std::map<std::int64_t, std::optional<std::int64_t>> types;
		const std::int64_t read = player.for_each_row(
			std::string(stack_ledger_types_table), {std::string(item_id_name), std::string(opened_at_name)}, {},
			[&types](const hb::shared::db::live_row& row)
			{
				constexpr hb::shared::db::column_index item_at = 0;
				constexpr hb::shared::db::column_index opened_at = 1;
				types[row.int64(item_at)] =
					row.is_null(opened_at) ? std::nullopt : std::optional<std::int64_t>(row.int64(opened_at));
				return true;
			});
		if (read < 0 || player.last_failure().kind != hb::shared::db::failure_kind::none)
		{
			return std::nullopt;
		}
		return types;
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
