#pragma once

#include "persistence_unit.h"
#include "stack_ledger.h"

#include "shared/db/database.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string_view>
#include <vector>

namespace hb::server
{

	class row_source;

	// HB-0887: the stackable ledger's tables (hb_player). The world is the only writer; every write is an absolute
	// value or a remove, so a replayed unit lands the same balances.
	inline constexpr std::string_view stack_balances_table = "stack_balances";
	inline constexpr std::string_view stack_corrections_table = "stack_corrections";
	inline constexpr std::string_view stack_corrections_key = "id"; // server-assigned, MAX + 1 at boot

	// One balance row as read.
	struct stored_balance
	{
		ledger_key key;
		std::int64_t quantity = 0;
	};

	// One mismatch found, as stack_corrections keeps it.
	struct stack_correction
	{
		std::int64_t id = 0;
		std::optional<std::int64_t> account_id;
		std::optional<std::int64_t> character_id;
		std::optional<std::int64_t> connection_id;
		ledger_key key;
		std::int64_t actual_quantity = 0;
		std::int64_t ledger_quantity = 0;
		ledger_check_point check_point = ledger_check_point::stack_change;
		std::optional<std::int64_t> cause;
		bool is_enforced = false;
		std::int64_t corrected_at = 0;
	};

	// stack_balances as one shape: a posting's two sides go to the database as one multi-row upsert.
	[[nodiscard]] const row_shape& balance_row_shape();
	// The balance as it now stands: an upsert of the absolute value, or the row's removal at 0.
	[[nodiscard]] write_op balance_row_write(const ledger_key& key, std::int64_t quantity, std::int64_t now);
	[[nodiscard]] write_op stack_correction_insert(const stack_correction& correction);
	// A flag_events row of kind 2 naming the correction (flag_events.account_id is required, so only a holder with an
	// account is flagged).
	[[nodiscard]] write_op stack_flag_event_insert(std::int64_t id, std::int64_t account_id,
	                                               std::optional<std::int64_t> character_id, std::int64_t correction_id,
	                                               std::optional<std::int64_t> connection_id, std::int64_t now);

	// The balances of `ids` of one holder kind: one IN-list read (none for no ids). False when the read failed.
	[[nodiscard]] bool read_balances(row_source& source, ledger_holder kind, const std::vector<std::int64_t>& ids,
	                                 std::vector<stored_balance>& into);
	// Boot: every balance of one holder kind (ground piles, treasuries, source, sink). False when the read failed.
	[[nodiscard]] bool read_all_balances(hb::shared::db::database& player, ledger_holder kind,
	                                     std::vector<stored_balance>& into);

	// --- S6: hb_player stack_ledger_types, the types the ledger covers and when each joined it. Everything that
	// knows this table is in this block and in world_runtime_ledger_open.cpp. ---
	inline constexpr std::string_view stack_ledger_types_table = "stack_ledger_types";

	// item_id -> opened_at (nullopt = opened by player data migration 0009, not yet stamped). nullopt when the read failed.
	[[nodiscard]] std::optional<std::map<std::int64_t, std::optional<std::int64_t>>> read_ledger_types(
		hb::shared::db::database& player);
	[[nodiscard]] write_op ledger_type_write(std::int64_t item_id, std::int64_t opened_at);
	[[nodiscard]] write_op ledger_type_remove(std::int64_t item_id);

} // namespace hb::server
