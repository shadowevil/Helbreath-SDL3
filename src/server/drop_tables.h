#pragma once

#include "service_util.h"

#include "shared/db/database.h"
#include "shared/util/claude_testing.h"
#include "shared/util/rng.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

namespace hb::server
{

	// One granted stack out of a roll.
	struct drop_grant
	{
		std::int64_t item_id = 0; // hb_world items(id)
		int qty = 1;
	};

	// One hb_world drop_table_entries row (HB-0659).
	struct drop_entry
	{
		std::int64_t item_id = 0;
		int weight = 1;  // the share among the table's weighted entries
		int qty_min = 1; // the stack is uniform in [qty_min, qty_max]
		int qty_max = 1;
	};

	// One hb_world drop_tables row with its entries split by kind.
	struct drop_table
	{
		int rolls = 1;                    // weighted picks per roll, with replacement
		std::vector<drop_entry> always;   // always_drops entries: granted once each
		std::vector<drop_entry> weighted; // the rest: what the picks draw from
		std::int64_t total_weight = 0;    // sum of weighted[].weight
	};

	// THE SHARED DROP TABLES (HB-0659): hb_world drop_tables and drop_table_entries, loaded whole and immutable.
	// Knows nothing about what rolls on it (a mining node today, creatures later).
	class drop_table_catalog
	{
	public:
		// Reads both tables; a row outside the table's CHECKs or its key is a fault, logged and left out.
		void load(hb::shared::db::database& world, load_report& report);

		// Every always entry once, then `rolls` weighted picks. Empty for nullopt or an unknown id.
		[[nodiscard]] std::vector<drop_grant> roll(std::optional<std::int64_t> drop_table_id,
		                                           hb::shared::util::rng& random) const;

		[[nodiscard]] const drop_table* table_of(std::int64_t drop_table_id) const;
		[[nodiscard]] std::size_t size() const
		{
			return m_tables.size();
		}

#ifdef DEF_CLAUDE_TESTING
		void self_test_define(std::int64_t drop_table_id, drop_table table);
		// The roller's cases on a synthetic catalog and a seeded rng.
		[[nodiscard]] static bool self_test_roll();
#endif

	private:
		std::unordered_map<std::int64_t, drop_table> m_tables;
	};

} // namespace hb::server
