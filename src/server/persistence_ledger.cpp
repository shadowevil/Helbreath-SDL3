#include "persistence_ledger.h"

#include "persistence_character.h"
#include "persistence_provenance.h"

#include "shared/util/log.h"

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
			                                              std::string(item_id_name), std::string(quantity_name)};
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
				                .quantity = row.integer(quantity_name)});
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

} // namespace hb::server
