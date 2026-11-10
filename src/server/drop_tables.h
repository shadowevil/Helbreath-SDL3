#pragma once

#include "drop_lists.h"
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

	// One hb_world drop_tables row with its entries (hb_world drop_table_entries, HB-0659; HB-0841 gave them a chance).
	struct drop_table
	{
		std::vector<drop_list_entry> entries; // every candidate, for the callers that read the item set
		drop_list list;                       // the same entries split for the rarest-first roll
	};

	// THE SHARED DROP TABLES (HB-0659): hb_world drop_tables and drop_table_entries, loaded whole and immutable.
	// A roll is the creature drop lists' rarest-first roll (drop_list_catalog::roll), so a table grants at most one stack.
	// Knows nothing about what rolls on it (a mining node, a fishing cast, a tree).
	class drop_table_catalog
	{
	public:
		// Reads both tables and every item's value; a row outside the table's CHECKs or its key is a fault, logged and
		// left out.
		void load(hb::shared::db::database& world, load_report& report);

		// The table's one rarest-first roll: empty for nullopt, an unknown id, or every candidate failing.
		[[nodiscard]] std::vector<drop_grant> roll(std::optional<std::int64_t> drop_table_id,
		                                           hb::shared::util::rng& random) const;

		[[nodiscard]] const drop_table* table_of(std::int64_t drop_table_id) const;
		[[nodiscard]] std::size_t size() const
		{
			return m_tables.size();
		}

		// Builds a table from entries (load uses it; so does the self-test seam).
		[[nodiscard]] static drop_table make_table(std::vector<drop_list_entry> entries);

#ifdef DEF_CLAUDE_TESTING
		void self_test_define(std::int64_t drop_table_id, std::vector<drop_list_entry> entries);
		// The roller's cases on a synthetic catalog and a seeded rng.
		[[nodiscard]] static bool self_test_roll();
#endif

	private:
		std::unordered_map<std::int64_t, drop_table> m_tables;
	};

} // namespace hb::server
