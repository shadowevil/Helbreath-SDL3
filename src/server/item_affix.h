#pragma once

#include "shared/db/database.h"
#include "shared/game/affix.h"
#include "shared/game/affix_catalog.h"
#include "shared/util/claude_testing.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hb::server
{

	// HB-0840 item affixes on the server (item_affixes_contracts.md E, F): the catalog shapes, the rarest-first roll
	// and the one per-copy column every carrier holds. An affix acts through its own item_effects row (F.9).

	// The catalog shape lives in shared (the login server reads it too).
	using affix_definition = hb::shared::game::affix_definition;
	using affix_attribute_definition = hb::shared::game::affix_attribute_definition;

	// An affixed copy is always one unit in its own row: it never stacks.
	inline constexpr int affix_copy_quantity = 1;

	// One entry of a store: its affix, its chance in ten-thousandths, and the affix's price multiplier (the tie break).
	struct affix_store_entry
	{
		int affix_id = 0;
		int chance = 0;
		int multiplier_pct = hb::shared::game::percent_whole;

		[[nodiscard]] bool operator==(const affix_store_entry&) const = default;
	};

	// One affix store (hb_world affix_stores + affix_store_entries).
	struct affix_store_definition
	{
		int id = 0;
		std::string internal_name;
		std::vector<affix_store_entry> entries;
	};

	// An inclusive integer draw in [low, high] (the world's rng.range, or a scripted one in a self-test).
	using affix_draw = std::function<int(int, int)>;

	// The walk order of a store (E.4): entries below 1.0 by chance ascending, equal chances by multiplier descending
	// then affix id; entries at 0 are dropped. The 1.0 entries are NOT in it: see affix_certain_pool.
	[[nodiscard]] std::vector<affix_store_entry> affix_roll_order(std::vector<affix_store_entry> entries);
	// The entries at exactly 1.0, by affix id: the one pool rolled last, which always yields one of them.
	[[nodiscard]] std::vector<affix_store_entry> affix_certain_pool(const std::vector<affix_store_entry>& entries);
	// The store's one roll (D4): the first success of the walk, else one of the 1.0 pool evenly, else no affix.
	[[nodiscard]] std::optional<int> roll_store_affix(const std::vector<affix_store_entry>& entries,
	                                                  const affix_draw& draw);
	// How a grant affixes each copy (/createitem, F.5): roll it from `store`, or place `affix`. Neither = plain copies.
	struct affix_grant
	{
		const affix_store_definition* store = nullptr;
		const affix_definition* affix = nullptr;
	};

	// --- the one per-copy column (player_items, ground_items, buyback_history; F.1) ---
	inline constexpr std::string_view affix_id_column = "affix_id";
	// A carrier's column list with affix_id appended.
	[[nodiscard]] std::vector<std::string> with_affix_columns(std::vector<std::string> columns);
	// Adds affix_id to a write: the roll's affix, or NULL for a copy without one.
	void add_affix_fields(hb::shared::db::fields& values, const std::optional<hb::shared::game::item_affix_roll>& roll);
	// A copy's roll from a row read by name (`cell` answers a column's value, nullopt for NULL); nullopt when unset.
	using affix_cell_reader = std::function<std::optional<std::int64_t>(std::string_view)>;
	[[nodiscard]] std::optional<hb::shared::game::item_affix_roll> read_affix_columns(const affix_cell_reader& cell);

#ifdef DEF_CLAUDE_TESTING
	// E.4: the walk order (ascending, mid ties by multiplier then id, 0 dropped), first success wins, the 1.0 pool
	// is even and rolled last, all failing is none; the seeded store's effective chances over a fixed-seed run.
	[[nodiscard]] bool self_test_affix_roll();
	// F.1: the affix_id column round-trips a roll and writes NULL for a plain copy.
	[[nodiscard]] bool self_test_affix_columns();
#endif

} // namespace hb::server
