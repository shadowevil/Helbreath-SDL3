#include "drop_lists.h"

#include "shared/db/cell_readers.h"
#include "shared/game/affix.h"
#include "shared/util/log.h"
#include "shared/util/rng.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <map>
#include <utility>

namespace hb::server
{

	namespace
	{
		namespace game = hb::shared::game;

		constexpr int chance_scale = drop_chance_scale;
	}

	drop_list drop_list_catalog::make_list(std::vector<drop_list_entry> entries)
	{
		drop_list list;
		for (drop_list_entry& entry : entries)
		{
			if (entry.chance <= 0)
			{
				continue;
			}
			if (entry.chance >= chance_scale)
			{
				list.certain.push_back(entry);
				continue;
			}
			list.ordered.push_back(entry);
		}
		std::ranges::sort(list.ordered, [](const drop_list_entry& left, const drop_list_entry& right)
		{
			if (left.chance != right.chance)
			{
				return left.chance < right.chance;
			}
			if (left.item_value != right.item_value)
			{
				return left.item_value > right.item_value;
			}
			return left.item_id < right.item_id;
		});
		std::ranges::sort(list.certain, {}, &drop_list_entry::item_id);
		return list;
	}

	void drop_list_catalog::load(hb::shared::db::database& world, load_report& report)
	{
		m_lists.clear();
		m_ids_by_name.clear();
		std::unordered_map<std::int64_t, int> item_values;
		const hb::shared::db::row_set items = report.read(world, "items", {"id", "value"}, {});
		const hb::shared::db::column_index item_id_at = items.column("id");
		const hb::shared::db::column_index value_at = items.column("value");
		for (const hb::shared::db::row_set::row_view row : items)
		{
			item_values.emplace(row.int64(item_id_at), static_cast<int>(hb::shared::db::cell_int(row, value_at)));
		}

		std::map<std::int64_t, std::vector<drop_list_entry>> entries_by_list;
		const hb::shared::db::row_set lists = report.read(world, "drop_lists", {"id", "name"}, {});
		const hb::shared::db::column_index list_id_at = lists.column("id");
		const hb::shared::db::column_index name_at = lists.column("name");
		for (const hb::shared::db::row_set::row_view row : lists)
		{
			entries_by_list.emplace(row.int64(list_id_at), std::vector<drop_list_entry>{});
			m_ids_by_name.emplace(hb::shared::db::cell_text(row, name_at), row.int64(list_id_at));
		}

		const hb::shared::db::row_set entries =
			report.read(world, "drop_list_entries", {"drop_list_id", "item_id", "chance", "qty_min", "qty_max"}, {});
		const hb::shared::db::column_index owner_at = entries.column("drop_list_id");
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
			const auto list = entries_by_list.find(owner);
			const auto value = item_values.find(item_id);
			// the keys and the CHECKs make every refusal unreachable; never roll a guessed row
			if (list == entries_by_list.end() || value == item_values.end() || chance <= 0 || qty_min < 1 ||
			    qty_max < qty_min || qty_max > int_max)
			{
				report.severe("drop lists: drop_list_entries row for list {} (item {}, chance {}, qty {}..{}) is "
				              "outside the catalog or the table's ranges (left out)",
				              owner, item_id, chance, qty_min, qty_max);
				continue;
			}
			list->second.push_back({.item_id = item_id,
			                        .chance = chance,
			                        .item_value = value->second,
			                        .qty_min = static_cast<int>(qty_min),
			                        .qty_max = static_cast<int>(qty_max)});
		}
		for (auto& [id, list_entries] : entries_by_list)
		{
			m_lists.emplace(id, make_list(std::move(list_entries)));
		}
		log::debug("drop lists: {} list(s) in the catalog", m_lists.size());
	}

	const drop_list* drop_list_catalog::list_of(std::int64_t drop_list_id) const
	{
		const auto found = m_lists.find(drop_list_id);
		if (found == m_lists.end())
		{
			return nullptr;
		}
		return &found->second;
	}

	const drop_list* drop_list_catalog::list_named(std::string_view name) const
	{
		const auto found = m_ids_by_name.find(std::string(name));
		if (found == m_ids_by_name.end())
		{
			return nullptr;
		}
		return list_of(found->second);
	}

	std::optional<drop_grant> drop_list_catalog::roll(const drop_list& list, double chance_multiplier,
	                                                  const drop_draw& draw)
	{
		for (const drop_list_entry& entry : list.ordered)
		{
			if (drop_chance_hits(scaled_drop_chance(entry.chance, chance_multiplier), draw))
			{
				return drop_grant{entry.item_id, draw(entry.qty_min, entry.qty_max)};
			}
		}
		if (list.certain.empty())
		{
			return std::nullopt;
		}
		// the pool is certain unless the multiplier lowers it; then it too rolls once at its scaled chance
		const int pool_chance = scaled_drop_chance(chance_scale, chance_multiplier);
		if (pool_chance < chance_scale && !drop_chance_hits(pool_chance, draw))
		{
			return std::nullopt;
		}
		const int last = static_cast<int>(list.certain.size()) - 1;
		const int pick = std::clamp(draw(0, last), 0, last);
		const drop_list_entry& entry = list.certain[static_cast<std::size_t>(pick)];
		return drop_grant{entry.item_id, draw(entry.qty_min, entry.qty_max)};
	}

#ifdef DEF_CLAUDE_TESTING
	void drop_list_catalog::self_test_define(std::int64_t drop_list_id, std::vector<drop_list_entry> entries)
	{
		m_lists.insert_or_assign(drop_list_id, make_list(std::move(entries)));
	}

	namespace
	{
		// A draw that answers a fixed script in order (the last answer repeats), recording each range it was asked.
		struct scripted_draw
		{
			std::vector<int> answers;
			std::size_t next = 0;
			std::vector<std::pair<int, int>> asked;

			[[nodiscard]] drop_draw bind()
			{
				return [this](int low, int high)
				{
					asked.emplace_back(low, high);
					const int answer = answers.empty() ? low : answers[std::min(next, answers.size() - 1)];
					++next;
					return std::clamp(answer, low, high);
				};
			}
		};
	}

	bool drop_list_catalog::self_test_roll()
	{
		hb::shared::util::self_test_checks check;
		constexpr std::int64_t rare_item = 11;
		constexpr std::int64_t tie_cheap = 12;
		constexpr std::int64_t tie_dear = 13;
		constexpr std::int64_t common_item = 14;
		constexpr std::int64_t pool_low = 21;
		constexpr std::int64_t pool_high = 22;
		constexpr int rare_chance = 100;    // 0.0100
		constexpr int tie_chance = 500;     // 0.0500, two entries share it
		constexpr int common_chance = 2500; // 0.2500
		constexpr int cheap_value = 10;
		constexpr int dear_value = 900;
		constexpr int qty_floor = 2;
		constexpr int qty_ceiling = 6;
		constexpr int fail = chance_scale; // a draw at the scale's top passes no entry below 1.0
		constexpr double as_authored = 1.0;
		constexpr double halved = 0.5;
		constexpr double none = 0.0;

		// shuffled on purpose: make_list must order it
		const std::vector<drop_list_entry> authored = {
			{.item_id = common_item, .chance = common_chance, .item_value = 1, .qty_min = qty_floor, .qty_max = qty_ceiling},
			{.item_id = tie_cheap, .chance = tie_chance, .item_value = cheap_value},
			{.item_id = rare_item, .chance = rare_chance, .item_value = 1},
			{.item_id = tie_dear, .chance = tie_chance, .item_value = dear_value},
		};
		const drop_list list = make_list(authored);
		const bool ordered = list.ordered.size() == authored.size() && list.certain.empty() &&
		                     list.ordered[0].item_id == rare_item && list.ordered[1].item_id == tie_dear &&
		                     list.ordered[2].item_id == tie_cheap && list.ordered[3].item_id == common_item;
		check(ordered, "drop list order: chance ascending, equal chances by item value higher first, then id");

		// the first success stops the walk: the rare one fails, the dear tie passes, nothing after it is drawn
		scripted_draw first{.answers = {fail, tie_chance, 1}};
		const std::optional<drop_grant> got = roll(list, as_authored, first.bind());
		check(got.has_value() && got->item_id == tie_dear && first.asked.size() == 3,
		      std::format("drop list roll: the first success wins and stops the walk ({} draws)", first.asked.size()));

		// all failing gives nothing, after one draw per entry
		scripted_draw all_fail{.answers = {fail}};
		check(!roll(list, as_authored, all_fail.bind()).has_value() && all_fail.asked.size() == authored.size(),
		      "drop list roll: every entry failing drops nothing");

		// the quantity is uniform in qty_min..qty_max
		scripted_draw common{.answers = {fail, fail, fail, common_chance, qty_ceiling}};
		const std::optional<drop_grant> stack = roll(list, as_authored, common.bind());
		check(stack.has_value() && stack->item_id == common_item && stack->qty == qty_ceiling &&
		          common.asked.back() == std::pair<int, int>{qty_floor, qty_ceiling},
		      "drop list roll: the stack is drawn in its entry's qty range");

		// the multiplier scales each chance: a 0.25 entry at half needs a draw of 1250 or less
		constexpr int halved_common = common_chance / 2;
		scripted_draw half_miss{.answers = {fail, fail, fail, halved_common + 1}};
		scripted_draw half_hit{.answers = {fail, fail, fail, halved_common, 1}};
		check(!roll(list, halved, half_miss.bind()).has_value() && roll(list, halved, half_hit.bind()).has_value(),
		      "drop list roll: the item-chance multiplier scales each entry's chance");

		// the 1.0 pool: rolled last, after every ordered entry failed, and picked evenly by item id
		std::vector<drop_list_entry> with_pool = authored;
		with_pool.push_back({.item_id = pool_high, .chance = chance_scale});
		with_pool.push_back({.item_id = pool_low, .chance = chance_scale});
		const drop_list pooled = make_list(with_pool);
		scripted_draw pool_pick{.answers = {fail, fail, fail, fail, 1, 1}};
		const std::optional<drop_grant> from_pool = roll(pooled, as_authored, pool_pick.bind());
		check(pooled.certain.size() == 2 && pooled.certain[0].item_id == pool_low && from_pool.has_value() &&
		          from_pool->item_id == pool_high && pool_pick.asked[authored.size()] == std::pair<int, int>{0, 1},
		      "drop list roll: the 1.0 entries form one pool rolled last that picks one of them");
		scripted_draw pool_off{.answers = {fail}};
		check(!roll(pooled, none, pool_off.bind()).has_value(),
		      "drop list roll: a multiplier of 0 also takes the 1.0 pool to nothing");

		// over a live rng the pool picks each of its two about half the time
		constexpr std::uint64_t seed = 875;
		hb::shared::util::rng random(seed);
		const drop_draw live = [&random](int low, int high) { return random.range(low, high); };
		const drop_list pool_only = make_list({{.item_id = pool_low, .chance = chance_scale},
		                                       {.item_id = pool_high, .chance = chance_scale}});
		// an even pick is 50%; the band allows 45% to 55% of the trials
		constexpr int trials = 4000;
		constexpr int percent_scale = 100;
		constexpr int even_low_percent = 45;
		constexpr int even_high_percent = 55;
		constexpr int even_low = trials * even_low_percent / percent_scale;
		constexpr int even_high = trials * even_high_percent / percent_scale;
		int lows = 0;
		bool always = true;
		for (int i = 0; i < trials; ++i)
		{
			const std::optional<drop_grant> pick = roll(pool_only, as_authored, live);
			always = always && pick.has_value();
			lows += (pick.has_value() && pick->item_id == pool_low) ? 1 : 0;
		}
		check(always && lows > even_low && lows < even_high,
		      std::format("drop list roll: the pool always yields and picks evenly ({} of {})", lows, trials));
		return check.ok();
	}
#endif

} // namespace hb::server
