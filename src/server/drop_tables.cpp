#include "drop_tables.h"

#include "shared/db/cell_readers.h"
#include "shared/game/profession.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <limits>
#include <utility>

namespace hb::server
{

	void drop_table_catalog::load(hb::shared::db::database& world, load_report& report)
	{
		m_tables.clear();
		const hb::shared::db::row_set tables = report.read(world, "drop_tables", {"id", "rolls"}, {});
		const hb::shared::db::column_index table_id_at = tables.column("id");
		const hb::shared::db::column_index rolls_at = tables.column("rolls");
		for (const hb::shared::db::row_set::row_view row : tables)
		{
			const std::int64_t id = row.int64(table_id_at);
			const std::int64_t rolls = row.int64(rolls_at);
			// the table's CHECK makes this unreachable
			if (rolls < 1 || rolls > hb::shared::game::drop_table_rolls_max)
			{
				report.severe("drop tables: drop_tables id {} has rolls {}, outside the table's range (left out)", id,
				              rolls);
				continue;
			}
			drop_table table;
			table.rolls = static_cast<int>(rolls);
			m_tables.emplace(id, std::move(table));
		}

		const hb::shared::db::row_set entries =
			report.read(world, "drop_table_entries",
		                {"drop_table_id", "item_id", "weight", "qty_min", "qty_max", "always_drops"}, {});
		const hb::shared::db::column_index owner_at = entries.column("drop_table_id");
		const hb::shared::db::column_index item_at = entries.column("item_id");
		const hb::shared::db::column_index weight_at = entries.column("weight");
		const hb::shared::db::column_index min_at = entries.column("qty_min");
		const hb::shared::db::column_index max_at = entries.column("qty_max");
		const hb::shared::db::column_index always_at = entries.column("always_drops");
		constexpr std::int64_t int_max = std::numeric_limits<int>::max();
		for (const hb::shared::db::row_set::row_view row : entries)
		{
			const std::int64_t owner = row.int64(owner_at);
			const std::int64_t weight = row.int64(weight_at);
			const std::int64_t qty_min = row.int64(min_at);
			const std::int64_t qty_max = row.int64(max_at);
			const auto found = m_tables.find(owner);
			// the key and the CHECKs make every refusal unreachable; never roll a guessed row
			if (found == m_tables.end() || weight < 1 || weight > int_max || qty_min < 1 || qty_max < qty_min ||
			    qty_max > int_max)
			{
				report.severe("drop tables: drop_table_entries row for table {} (item {}, weight {}, qty {}..{}) is "
				              "outside the catalog or the table's ranges (left out)",
				              owner, row.int64(item_at), weight, qty_min, qty_max);
				continue;
			}
			const drop_entry entry{.item_id = row.int64(item_at),
			                       .weight = static_cast<int>(weight),
			                       .qty_min = static_cast<int>(qty_min),
			                       .qty_max = static_cast<int>(qty_max)};
			if (row.int64(always_at) != 0)
			{
				found->second.always.push_back(entry);
				continue;
			}
			found->second.weighted.push_back(entry);
			found->second.total_weight += weight;
		}
		// a table whose weights overflow int cannot be rolled without a clamp, so the whole table is refused
		for (auto it = m_tables.begin(); it != m_tables.end();)
		{
			if (it->second.total_weight > int_max)
			{
				report.severe("drop tables: drop_tables id {} has total weight {}, above {} (table left out)", it->first,
				              it->second.total_weight, int_max);
				it = m_tables.erase(it);
				continue;
			}
			++it;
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
		for (const drop_entry& entry : table->always)
		{
			grants.push_back({entry.item_id, random.range(entry.qty_min, entry.qty_max)});
		}
		if (table->weighted.empty())
		{
			return grants;
		}
		// load refuses any table whose total weight exceeds int, so this narrowing is exact
		const int total = static_cast<int>(table->total_weight);
		for (int pick = 0; pick < table->rolls; ++pick)
		{
			// a point in [1, total], then the entry whose cumulative weight first reaches it
			int point = random.range(1, total);
			for (const drop_entry& entry : table->weighted)
			{
				point -= entry.weight;
				if (point <= 0)
				{
					grants.push_back({entry.item_id, random.range(entry.qty_min, entry.qty_max)});
					break;
				}
			}
		}
		return grants;
	}

#ifdef DEF_CLAUDE_TESTING
	void drop_table_catalog::self_test_define(std::int64_t drop_table_id, drop_table table)
	{
		table.total_weight = 0;
		for (const drop_entry& entry : table.weighted)
		{
			table.total_weight += entry.weight;
		}
		m_tables.insert_or_assign(drop_table_id, std::move(table));
	}

	bool drop_table_catalog::self_test_roll()
	{
		hb::shared::util::self_test_checks check;
		constexpr std::uint64_t seed = 659;
		constexpr int trials = 2000;
		constexpr std::int64_t always_only_id = 1;
		constexpr std::int64_t weighted_only_id = 2;
		constexpr std::int64_t mixed_id = 3;
		constexpr std::int64_t multi_roll_id = 4;
		constexpr std::int64_t unknown_id = 99;
		constexpr std::int64_t item_a = 101;
		constexpr std::int64_t item_b = 102;
		constexpr std::int64_t item_c = 103;
		constexpr int heavy_weight = 9; // item_a is 9 in 10 of the weighted picks
		constexpr int light_weight = 1;
		constexpr int qty_floor = 2;
		constexpr int qty_ceiling = 5;
		constexpr int many_rolls = 4;

		drop_table_catalog catalog;
		drop_table always_only;
		always_only.always = {{item_a, 1, 1, 1}, {item_b, 1, qty_floor, qty_ceiling}};
		catalog.self_test_define(always_only_id, always_only);
		drop_table weighted_only;
		weighted_only.weighted = {{item_a, heavy_weight, 1, 1}, {item_b, light_weight, 1, 1}};
		catalog.self_test_define(weighted_only_id, weighted_only);
		drop_table mixed;
		mixed.always = {{item_c, 1, 1, 1}};
		mixed.weighted = {{item_a, 1, 1, 1}};
		catalog.self_test_define(mixed_id, mixed);
		drop_table multi = weighted_only;
		multi.rolls = many_rolls;
		catalog.self_test_define(multi_roll_id, multi);

		hb::shared::util::rng random(seed);

		// always-only: both entries every time, qty inside the bounds
		bool always_ok = true;
		bool qty_varies = false;
		for (int i = 0; i < trials; ++i)
		{
			const std::vector<drop_grant> got = catalog.roll(always_only_id, random);
			always_ok = always_ok && got.size() == 2 && got[0].item_id == item_a && got[0].qty == 1 &&
			            got[1].item_id == item_b && got[1].qty >= qty_floor && got[1].qty <= qty_ceiling;
			qty_varies = qty_varies || (got.size() == 2 && got[1].qty != qty_floor);
		}
		check(always_ok && qty_varies, "drop roll: an always-only table grants each entry once, qty within its bounds");

		// weighted-only: exactly one pick per roll, the heavy entry about nine times in ten
		int heavy_picks = 0;
		bool one_pick = true;
		for (int i = 0; i < trials; ++i)
		{
			const std::vector<drop_grant> got = catalog.roll(weighted_only_id, random);
			one_pick = one_pick && got.size() == 1;
			if (one_pick && got[0].item_id == item_a)
			{
				++heavy_picks;
			}
		}
		// 9 in 10 is 90%; the band allows 85% to 95% of the trials
		constexpr int percent_scale = 100;
		constexpr int heavy_share_low_percent = 85;
		constexpr int heavy_share_high_percent = 95;
		constexpr int heavy_low = trials * heavy_share_low_percent / percent_scale;
		constexpr int heavy_high = trials * heavy_share_high_percent / percent_scale;
		check(one_pick && heavy_picks > heavy_low && heavy_picks < heavy_high,
		      "drop roll: a weighted-only table makes one pick, favouring the heavy entry by its weight");

		// mixed: the always entry first, then one weighted pick
		bool mixed_ok = true;
		for (int i = 0; i < trials; ++i)
		{
			const std::vector<drop_grant> got = catalog.roll(mixed_id, random);
			mixed_ok = mixed_ok && got.size() == 2 && got[0].item_id == item_c && got[1].item_id == item_a;
		}
		check(mixed_ok, "drop roll: a mixed table grants its always entry, then a weighted pick");

		// rolls > 1: that many picks, with replacement (repeats occur)
		bool picks_ok = true;
		bool repeated = false;
		for (int i = 0; i < trials; ++i)
		{
			const std::vector<drop_grant> got = catalog.roll(multi_roll_id, random);
			picks_ok = picks_ok && got.size() == static_cast<std::size_t>(many_rolls);
			repeated = repeated || (got.size() > 1 && got[0].item_id == got[1].item_id);
		}
		check(picks_ok && repeated, "drop roll: rolls = N makes N picks with replacement");

		check(catalog.roll(unknown_id, random).empty() && catalog.roll(std::nullopt, random).empty(),
		      "drop roll: an unknown id or NULL yields nothing");
		return check.ok();
	}
#endif

} // namespace hb::server
