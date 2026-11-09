#pragma once

#include "shared/util/claude_testing.h"

#include <compare>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace hb::server
{

	// HB-0887: THE STACKABLE LEDGER'S CODES AND ITS IN-MEMORY MIRROR (hb_player stack_balances). Stackable = no affix
	// and items.max_stack <> 1. Every value below is stored: never renumber one.

	// stack_balances.holder_kind, and what holder_id names.
	enum class ledger_holder : std::int64_t
	{
		bag = 1,          // characters.id: location 0 + 1 rows
		storage = 2,      // accounts.id: every location 2 row of the account, both warehouse tabs (HB-0896)
		letter = 3,       // mail_letters.id: its location 3 rows, and mail_letters.gold
		ground_pile = 4,  // ground_items.ground_instance_id
		buyback = 5,      // buyback_history.id
		treasury = 6,     // the faction: town_treasuries.gold
		world_source = 7, // holder_id = a ledger_source
		world_sink = 8,   // holder_id = a ledger_sink
	};

	// The world source's reasons: where minted units came from (stack_balances kind 7 holder_id).
	enum class ledger_source : std::int64_t
	{
		opening = 1,
		creature_drop = 2,
		shop_buy = 3,
		sale_proceeds = 4,
		alchemy = 5,
		cooking = 6,
		fishing = 7,
		herb_gather = 8,
		resource_gather = 9,
		spell = 10,
		gm_command = 11,
		creation_set = 12,
		path_grant = 13,
		system_mail = 14,
		level_gold = 15,
		script_bonus = 16,
		adjustment = 17, // a grace-mode adoption raised a balance
	};

	// The world sink's reasons: where destroyed units went (stack_balances kind 8 holder_id).
	enum class ledger_sink : std::int64_t
	{
		shop_charge = 1,
		repair = 2,
		spell_learn = 3,
		profession_learn = 4,
		postage = 5,
		item_use = 6,
		ammo = 7,
		recipe_input = 8,
		gm_command = 9,
		despawn = 10,
		buyback_trim = 11,
		holder_gone = 12, // the audit's orphan sweep: a balance whose holder row is gone (HB-0889)
		retired_type = 13, // the type left the ledger (whole now, or gone): its balances as each holder loads
		// 14 is never used: a type that became whole retires through 13
		adjustment = 15,   // a grace-mode adoption lowered a balance
	};

	// A move between two holders, for a correction's cause.
	enum class ledger_move_kind : std::int64_t
	{
		drop = 1,
		pickup = 2,
		sell = 3,
		buy_back = 4,
		mail_send = 5,
		mail_take = 6,
		tax = 7,
		store = 8, // HB-0896: bag -> warehouse
		take = 9,  // HB-0896: warehouse -> bag
	};

	// stack_corrections.check_point.
	enum class ledger_check_point : std::int64_t
	{
		stack_change = 1,
		world_entry = 2,
		audit = 3, // reserved: the audit writes ledger_audits, never stack_corrections (HB-0889)
		overdraft = 4,
	};

	// stack_corrections.cause: a source reason as itself, a sink reason plus 100, a move plus 200.
	inline constexpr std::int64_t ledger_sink_cause_base = 100;
	inline constexpr std::int64_t ledger_move_cause_base = 200;
	[[nodiscard]] std::int64_t cause_of(ledger_source reason);
	[[nodiscard]] std::int64_t cause_of(ledger_sink reason);
	[[nodiscard]] std::int64_t cause_of(ledger_move_kind kind);

	struct ledger_account
	{
		ledger_holder kind = ledger_holder::bag;
		std::int64_t id = 0;

		[[nodiscard]] auto operator<=>(const ledger_account&) const = default;
	};

	struct ledger_key
	{
		ledger_account account;
		std::int64_t item_id = 0;

		[[nodiscard]] auto operator<=>(const ledger_key&) const = default;
	};

	[[nodiscard]] ledger_account source_account(ledger_source reason);
	[[nodiscard]] ledger_account sink_account(ledger_sink reason);
	// Source and sink are cumulative counters, never checked against a stack.
	[[nodiscard]] bool is_world_account(ledger_account account);

	// The balances the world holds in memory. A holder is LOADED once its rows were read (or it was made this run);
	// a loaded holder with no row holds 0. Ground piles, treasuries, source and sink load whole at boot.
	class stack_ledger
	{
	public:
		void mark_loaded(ledger_account account);
		// Every ground pile, treasury, source and sink row was read: those kinds read as loaded from here on.
		void mark_globals_loaded();
		[[nodiscard]] bool is_loaded(ledger_account account) const;
		// A loaded balance; 0 when it holds no row.
		[[nodiscard]] std::int64_t balance(const ledger_key& key) const;
		// Sets a balance as read or posted; 0 erases it.
		void set_balance(const ledger_key& key, std::int64_t quantity);
		// Every nonzero balance of one holder.
		[[nodiscard]] std::vector<std::pair<std::int64_t, std::int64_t>> balances_of(ledger_account account) const;
		// A holder reloaded from the database: its old balances go first.
		void forget_holder(ledger_account account);
		// HB-0889: the holders of one kind with a nonzero balance, and those marked loaded, in id order.
		[[nodiscard]] std::vector<std::int64_t> holders_of(ledger_holder kind) const;
		[[nodiscard]] std::set<std::int64_t> loaded_of(ledger_holder kind) const;

#ifdef DEF_CLAUDE_TESTING
		[[nodiscard]] static bool self_test();
#endif

	private:
		std::map<ledger_key, std::int64_t> m_balances;
		std::set<ledger_account> m_loaded;
		bool m_globals_loaded = false;
	};

} // namespace hb::server
