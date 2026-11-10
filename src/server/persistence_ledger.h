#pragma once

#include "persistence_unit.h"
#include "stack_ledger.h"

#include "shared/db/database.h"
#include "shared/game/item.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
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
		std::optional<std::int64_t> updated_at; // HB-0889: Unix seconds of its last write; nullopt = an opening balance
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
	// The balance as it now stands: an upsert of the absolute value, or the row's removal at 0. `written_at` is its
	// updated_at; nullopt keeps it an opening row (HB-0891: a kept reused-id row).
	[[nodiscard]] write_op balance_row_write(const ledger_key& key, std::int64_t quantity,
	                                         std::optional<std::int64_t> written_at);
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
	[[nodiscard]] bool read_all_balances(row_source& source, ledger_holder kind, std::vector<stored_balance>& into);

	// --- S6: hb_player stack_ledger_types, the types the ledger covers and when each joined it. Everything that
	// knows this table is in this block and in world_runtime_ledger_open.cpp. The boot reads go through a row_source
	// (database_row_source at boot, a memory_row_store in the self-test). ---
	inline constexpr std::string_view stack_ledger_types_table = "stack_ledger_types";

	// item_id -> opened_at (nullopt = opened by player data migration 0009, not yet stamped). nullopt when the read failed.
	[[nodiscard]] std::optional<std::map<std::int64_t, std::optional<std::int64_t>>> read_ledger_types(row_source& source);
	[[nodiscard]] write_op ledger_type_write(std::int64_t item_id, std::int64_t opened_at);
	[[nodiscard]] write_op ledger_type_remove(std::int64_t item_id);

	// HB-0893: what database-held holders (bag, storage, letter, buy-back) hold of some types, and their stored
	// balances, so the boot opens each holder itself.
	struct joining_holdings
	{
		std::map<ledger_key, std::int64_t> held;
		std::vector<stored_balance> balances;
	};
	// Every row of `types` (player_items, mail_letters.gold when gold joins, buyback_history stack rows) and the
	// balances of those types. nullopt when a read failed.
	[[nodiscard]] std::optional<joining_holdings> read_joining_holdings(row_source& source,
	                                                                    const std::set<std::int64_t>& types,
	                                                                    std::int64_t gold_item_id);
	// HB-0892: one plain player_items row of a type that was stackable until this boot and is whole now, as stored.
	struct turned_whole_row
	{
		std::int64_t row_id = 0; // player_items.id
		// HB-0898: its link; none = not yet recorded (S6 mints one and links it)
		hb::shared::game::item_uiid uiid = hb::shared::game::item_uiid::none;
		std::int64_t account_id = 0;
		std::optional<std::int64_t> character_id;
		std::int64_t item_id = 0;
		std::int64_t quantity = 1;
		std::int64_t location = 0;
		std::int64_t worn_slot = 0;
		std::optional<std::int64_t> mail_letter_id;
		std::int64_t pos_x = 0;
		std::int64_t pos_y = 0;
		std::int64_t pos_z = 0;
		std::optional<std::int64_t> current_durability;
		std::int64_t usage_count = 0;
		std::int64_t is_soulbound = 0;
		std::int64_t color_id = 0;
		std::int64_t obtained_when = 0;
	};
	// Those rows, and the room their holders have: each character's rows outside letters (the bag snapshot's bound),
	// each letter's attachment slots taken (its gold counts as one) and its holder.
	struct turned_whole_read
	{
		std::vector<turned_whole_row> rows;
		std::map<std::int64_t, std::int64_t> character_rows;
		std::map<std::int64_t, std::int64_t> letter_rows;
		std::map<std::int64_t, std::int64_t> letter_holders;
	};
	// Every plain (unaffixed) player_items row of `types`, and its holders' room. nullopt when a read failed.
	[[nodiscard]] std::optional<turned_whole_read> read_turned_whole_rows(row_source& source,
	                                                                     const std::set<std::int64_t>& types);
	// HB-0898: the plain (unaffixed) rows of a type joining the ledger that still link to provenance: each one folds
	// into a stack at this boot (unlinked, its provenance at holder_kind 6). An affixed copy stays whole.
	struct joining_link
	{
		std::int64_t row_id = 0; // player_items.id or buyback_history.id
		hb::shared::game::item_uiid uiid = hb::shared::game::item_uiid::none;
	};
	struct joining_links
	{
		std::vector<joining_link> bag_rows;  // player_items
		std::vector<joining_link> pool_rows; // buyback_history
	};
	[[nodiscard]] std::optional<joining_links> read_joining_links(row_source& source,
	                                                             const std::set<std::int64_t>& types);
	// --- HB-0889: the audit's reads and its record (hb_player ledger_audits; contract sect. 4.10). Every read runs on
	// the worker in queue order; the database does the summing. ---
	inline constexpr std::string_view ledger_audits_table = "ledger_audits";
	inline constexpr std::string_view ledger_audits_key = "id"; // server-assigned, MAX + 1 at boot
	// Ids per existence read and per orphan balance read: one IN-list each, kept to a statement MySQL takes easily.
	inline constexpr std::size_t ledger_orphan_ids_per_read = 1000;

	// One type's identity as the table holds it.
	struct ledger_audit_finding
	{
		std::int64_t item_id = 0;
		std::int64_t minted = 0;    // kind 7, every source reason
		std::int64_t destroyed = 0; // kind 8, every sink reason
		std::int64_t held = 0;      // kinds 1-6

		[[nodiscard]] std::int64_t drift() const
		{
			return minted - destroyed - held;
		}
	};

	// One type's holder_kind -> SUM(quantity) cells as its finding; a kind with no cell holds 0.
	[[nodiscard]] ledger_audit_finding fold_ledger_audit(std::int64_t item_id,
	                                                     const std::map<std::int64_t, std::int64_t>& kind_sums);
	[[nodiscard]] write_op ledger_audit_insert(std::int64_t id, const ledger_audit_finding& finding, std::int64_t now);
	// Every type holding any balance; nullopt when the read failed.
	[[nodiscard]] std::optional<std::vector<std::int64_t>> read_ledger_audit_types(row_source& source);
	// One type's sums per holder kind, folded; nullopt when the read failed.
	[[nodiscard]] std::optional<ledger_audit_finding> read_ledger_audit_type(row_source& source, std::int64_t item_id);
	// What the orphan sweep read of one database-checked kind (bag, storage, letter, buy-back).
	struct ledger_orphan_read
	{
		std::vector<stored_balance> gone;     // every balance of a holder whose row is gone
		// Every balance of a holder whose id the login server mints (bag, storage) and that was created after one of
		// its rows was written (or after the ledger opened, for an opening row): the id may have been reused.
		std::vector<stored_balance> suspects;
		std::map<std::int64_t, std::int64_t> created_at; // each suspect holder's created_at
	};
	// created_at is the login server's clock, a balance's updated_at the world's: a balance counts as written before its
	// holder only past this much skew (PM ruling: a reset counter's gone holder predates by far more).
	inline constexpr std::int64_t ledger_reused_id_margin_seconds = 600;
	// The latest write time that still predates a holder created at `created_at`.
	[[nodiscard]] std::int64_t reused_id_bound(std::int64_t created_at);
	// A balance written before its holder was created (by more than the margin) belonged to a gone holder of the same
	// id. An opening balance (no write time) dates from its type's opening, `opened_at`; with none known it is trusted.
	[[nodiscard]] bool balance_predates_holder(const stored_balance& balance, std::int64_t created_at,
	                                           std::optional<std::int64_t> opened_at);
	// One kind's orphans and suspects; nothing for any other kind. `earliest_opening` is the first type opening (S6):
	// no holder created after it can hold an opening row. nullopt when a read failed.
	[[nodiscard]] std::optional<ledger_orphan_read> read_ledger_orphans(row_source& source, ledger_holder kind,
	                                                                    std::int64_t earliest_opening);
	// The highest holder id of `kind` holding a balance: 0 for none, -1 when the read failed.
	[[nodiscard]] std::int64_t highest_balance_holder(hb::shared::db::database& player, ledger_holder kind);
	// A sequence's seed past both its table's ids and the balances naming them, so a new holder never takes an
	// orphan's id: -1 when either read failed (row_id_sequence::seed refuses it).
	[[nodiscard]] std::int64_t ledger_seed_floor(std::int64_t table_max, std::int64_t balance_max);
	// Now, as the ledger's tables store a time (Unix seconds).
	[[nodiscard]] std::int64_t ledger_now_db();

} // namespace hb::server
