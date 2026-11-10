#include "drop_tables.h"

#include "shared/db/cell_readers.h"
#include "shared/game/affix.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <limits>
#include <utility>

namespace hb::server
{

	drop_table drop_table_catalog::make_table(std::vector<drop_list_entry> entries)
	{
		drop_table table;
		table.list = drop_list_catalog::make_list(entries);
		table.entries = std::move(entries);
		return table;
	}

	void drop_table_catalog::load(hb::shared::db::database& world, load_report& report)
	{
		namespace game = hb::shared::game;

		m_tables.clear();
		std::unordered_map<std::int64_t, int> item_values;
		const hb::shared::db::row_set items = report.read(world, "items", {"id", "value"}, {});
		const hb::shared::db::column_index item_id_at = items.column("id");
		const hb::shared::db::column_index value_at = items.column("value");
		for (const hb::shared::db::row_set::row_view row : items)
		{
			item_values.emplace(row.int64(item_id_at), static_cast<int>(hb::shared::db::cell_int(row, value_at)));
		}

		std::unordered_map<std::int64_t, std::vector<drop_list_entry>> entries_by_table;
		const hb::shared::db::row_set tables = report.read(world, "drop_tables", {"id"}, {});
		const hb::shared::db::column_index table_id_at = tables.column("id");
		for (const hb::shared::db::row_set::row_view row : tables)
		{
			entries_by_table.emplace(row.int64(table_id_at), std::vector<drop_list_entry>{});
		}

		const hb::shared::db::row_set entries =
			report.read(world, "drop_table_entries", {"drop_table_id", "item_id", "chance", "qty_min", "qty_max"}, {});
		const hb::shared::db::column_index owner_at = entries.column("drop_table_id");
		const hb::shared::db::column_index item_at = entries.column("item_id");
		const hb::shared::db::column_index chance_at = entries.column("chance");
		const hb::shared::db::column_index min_at = entries.column("qty_min");
		const hb::shared::db::column_index max_at = entries.column("qty_max");
		constexpr std::int64_t int_max = std::numeric_limits<int>::max();
		for (const hb::shared::db::row_set::row_view row : entries)
		{
			const std::int64_t owner = row.int64(owner_at);
			const std::int64_t item_id = row.int64(item_at);
			// tolerant: the driver may hand a DECIMAL back as a real or a whole number
			const int chance = game::affix_roll_chance_ticks(hb::shared::db::cell_real(row, chance_at));
			const std::int64_t qty_min = row.int64(min_at);
			const std::int64_t qty_max = row.int64(max_at);
			const auto found = entries_by_table.find(owner);
			const auto value = item_values.find(item_id);
			// the keys and the CHECKs make every refusal unreachable; never roll a guessed row
			if (found == entries_by_table.end() || value == item_values.end() || chance <= 0 || qty_min < 1 ||
			    qty_max < qty_min || qty_max > int_max)
			{
				report.severe("drop tables: drop_table_entries row for table {} (item {}, chance {}, qty {}..{}) is "
				              "outside the catalog or the table's ranges (left out)",
				              owner, item_id, chance, qty_min, qty_max);
				continue;
			}
			found->second.push_back({.item_id = item_id,
			                         .chance = chance,
			                         .item_value = value->second,
			                         .qty_min = static_cast<int>(qty_min),
			                         .qty_max = static_cast<int>(qty_max)});
		}
		for (auto& [id, table_entries] : entries_by_table)
		{
			m_tables.emplace(id, make_table(std::move(table_entries)));
		}
		log::debug("drop tables: {} table(s) in the catalog", m_tables.size());
	}

	const drop_table* drop_table_catalog::table_of(std::int64_t drop_table_id) const
	{
		const auto found = m_tables.find(drop_table_id);
		if (found == m_tables.end())
		{
			return nullptr;
		}
		return &found->second;
	}

	std::vector<drop_grant> drop_table_catalog::roll(std::optional<std::int64_t> drop_table_id,
	                                                 hb::shared::util::rng& random) const
	{
		std::vector<drop_grant> grants;
		if (!drop_table_id.has_value())
		{
			return grants;
		}
		const drop_table* table = table_of(*drop_table_id);
		if (table == nullptr)
		{
			return grants;
		}
		const drop_draw draw = [&random](int low, int high) { return random.range(low, high); };
		const std::optional<drop_grant> grant = drop_list_catalog::roll(table->list, 1.0, draw);
		if (grant.has_value())
		{
			grants.push_back(*grant);
		}
		return grants;
	}

#ifdef DEF_CLAUDE_TESTING
	void drop_table_catalog::self_test_define(std::int64_t drop_table_id, std::vector<drop_list_entry> entries)
	{
		m_tables.insert_or_assign(drop_table_id, make_table(std::move(entries)));
	}

	bool drop_table_catalog::self_test_roll()
	{
		hb::shared::util::self_test_checks check;
		constexpr std::uint64_t seed = 659;
		constexpr int trials = 4000;
		constexpr std::int64_t certain_id = 1;
		constexpr std::int64_t pool_id = 2;
		constexpr std::int64_t ladder_id = 3;
		constexpr std::int64_t unknown_id = 99;
		constexpr std::int64_t item_a = 101;
		constexpr std::int64_t item_b = 102;
		constexpr std::int64_t item_c = 103;
		constexpr int qty_floor = 2;
		constexpr int qty_ceiling = 5;
		constexpr std::int64_t miss_id = 4;
		constexpr int rare_chance = drop_chance_scale / 10; // 0.10
		constexpr int middle_chance = drop_chance_scale / 2; // 0.50

		const auto entry_of = [](std::int64_t item, int chance, int qty_min, int qty_max)
		{
			return drop_list_entry{.item_id = item, .chance = chance, .item_value = 0, .qty_min = qty_min, .qty_max = qty_max};
		};
		drop_table_catalog catalog;
		catalog.self_test_define(certain_id, {entry_of(item_a, drop_chance_scale, qty_floor, qty_ceiling)});
		catalog.self_test_define(pool_id, {entry_of(item_a, drop_chance_scale, 1, 1), entry_of(item_b, drop_chance_scale, 1, 1),
		                                   entry_of(item_c, drop_chance_scale, 1, 1)});
		catalog.self_test_define(ladder_id, {entry_of(item_c, drop_chance_scale, 1, 1), entry_of(item_b, middle_chance, 1, 1),
		                                     entry_of(item_a, rare_chance, 1, 1)});
		catalog.self_test_define(miss_id, {entry_of(item_a, rare_chance, 1, 1)});

		hb::shared::util::rng random(seed);

		// a lone 1.0 entry: one stack every roll, its qty inside the bounds
		bool certain_ok = true;
		bool qty_varies = false;
		for (int i = 0; i < trials; ++i)
		{
			const std::vector<drop_grant> got = catalog.roll(certain_id, random);
			certain_ok = certain_ok && got.size() == 1 && got[0].item_id == item_a && got[0].qty >= qty_floor &&
			             got[0].qty <= qty_ceiling;
			qty_varies = qty_varies || (got.size() == 1 && got[0].qty != qty_floor);
		}
		check(certain_ok && qty_varies, "drop roll: a 1.0 entry is granted every roll, qty within its bounds");

		// the 1.0 pool: always one pick, each member about a third
		constexpr int percent_scale = 100;
		const auto share_ok = [](int hits, int low_percent, int high_percent)
		{
			return hits > trials * low_percent / percent_scale && hits < trials * high_percent / percent_scale;
		};
		constexpr int third_low_percent = 29;
		constexpr int third_high_percent = 38;
		int pool_hits_a = 0;
		int pool_hits_b = 0;
		bool one_pick = true;
		for (int i = 0; i < trials; ++i)
		{
			const std::vector<drop_grant> got = catalog.roll(pool_id, random);
			one_pick = one_pick && got.size() == 1;
			if (one_pick && got[0].item_id == item_a)
			{
				++pool_hits_a;
			}
			if (one_pick && got[0].item_id == item_b)
			{
				++pool_hits_b;
			}
		}
		check(one_pick && share_ok(pool_hits_a, third_low_percent, third_high_percent) &&
		          share_ok(pool_hits_b, third_low_percent, third_high_percent),
		      "drop roll: entries all at 1.0 form one pool that picks one of them evenly");

		// rarest first: 0.10 rolls first, then 0.50 of the rest, then the 1.0 pool takes what is left: 10 / 45 / 45 percent
		int ladder_a = 0;
		int ladder_b = 0;
		int ladder_c = 0;
		bool ladder_one = true;
		for (int i = 0; i < trials; ++i)
		{
			const std::vector<drop_grant> got = catalog.roll(ladder_id, random);
			ladder_one = ladder_one && got.size() == 1;
			if (!ladder_one)
			{
				continue;
			}
			ladder_a += got[0].item_id == item_a ? 1 : 0;
			ladder_b += got[0].item_id == item_b ? 1 : 0;
			ladder_c += got[0].item_id == item_c ? 1 : 0;
		}
		constexpr int rare_low_percent = 7;
		constexpr int rare_high_percent = 13;
		constexpr int half_low_percent = 41;
		constexpr int half_high_percent = 49;
		check(ladder_one && share_ok(ladder_a, rare_low_percent, rare_high_percent) &&
		          share_ok(ladder_b, half_low_percent, half_high_percent) &&
		          share_ok(ladder_c, half_low_percent, half_high_percent),
		      "drop roll: candidates roll rarest first, each on its own chance (10 / 45 / 45 percent)");

		// all candidates failing grants nothing
		int miss_grants = 0;
		for (int i = 0; i < trials; ++i)
		{
			miss_grants += static_cast<int>(catalog.roll(miss_id, random).size());
		}
		check(miss_grants > 0 && share_ok(miss_grants, rare_low_percent, rare_high_percent),
		      "drop roll: a lone 0.10 entry grants about one roll in ten and nothing otherwise");

		check(catalog.roll(unknown_id, random).empty() && catalog.roll(std::nullopt, random).empty(),
		      "drop roll: an unknown id or NULL yields nothing");
		return check.ok();
	}
#endif

} // namespace hb::server
