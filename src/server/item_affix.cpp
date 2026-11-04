#include "item_affix.h"

#include "shared/util/rng.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>
#include <variant>

namespace hb::server
{

	namespace
	{
		namespace game = hb::shared::game;

		// The draw an entry makes: r in [1, scale], a success when r <= its chance.
		constexpr int first_chance_tick = 1;
	}

	std::vector<affix_store_entry> affix_roll_order(std::vector<affix_store_entry> entries)
	{
		std::erase_if(entries, [](const affix_store_entry& entry)
		              { return entry.chance <= 0 || entry.chance >= game::affix_roll_chance_scale; });
		std::ranges::sort(entries, [](const affix_store_entry& left, const affix_store_entry& right)
		{
			if (left.chance != right.chance)
			{
				return left.chance < right.chance;
			}
			if (left.multiplier_pct != right.multiplier_pct)
			{
				return left.multiplier_pct > right.multiplier_pct;
			}
			return left.affix_id < right.affix_id;
		});
		return entries;
	}

	std::vector<affix_store_entry> affix_certain_pool(const std::vector<affix_store_entry>& entries)
	{
		std::vector<affix_store_entry> pool;
		for (const affix_store_entry& entry : entries)
		{
			if (entry.chance >= game::affix_roll_chance_scale)
			{
				pool.push_back(entry);
			}
		}
		std::ranges::sort(pool, {}, &affix_store_entry::affix_id);
		return pool;
	}

	std::optional<int> roll_store_affix(const std::vector<affix_store_entry>& entries, const affix_draw& draw)
	{
		for (const affix_store_entry& entry : affix_roll_order(entries))
		{
			if (draw(first_chance_tick, game::affix_roll_chance_scale) <= entry.chance)
			{
				return entry.affix_id;
			}
		}
		const std::vector<affix_store_entry> pool = affix_certain_pool(entries);
		if (pool.empty())
		{
			return std::nullopt;
		}
		const int pick = draw(0, static_cast<int>(pool.size()) - 1);
		return pool[static_cast<std::size_t>(std::clamp(pick, 0, static_cast<int>(pool.size()) - 1))].affix_id;
	}

	std::vector<std::string> with_affix_columns(std::vector<std::string> columns)
	{
		columns.emplace_back(affix_id_column);
		return columns;
	}

	void add_affix_fields(hb::shared::db::fields& values, const std::optional<game::item_affix_roll>& roll)
	{
		const bool set = roll.has_value() && roll->affix_id != game::no_affix;
		values[std::string(affix_id_column)] =
			set ? hb::shared::db::value(static_cast<std::int64_t>(roll->affix_id)) : hb::shared::db::value(nullptr);
	}

	std::optional<game::item_affix_roll> read_affix_columns(const affix_cell_reader& cell)
	{
		const std::optional<std::int64_t> affix_id = cell(affix_id_column);
		if (!affix_id.has_value() || *affix_id <= 0 || *affix_id > game::affix_id_max)
		{
			return std::nullopt;
		}
		return game::item_affix_roll{.affix_id = static_cast<int>(*affix_id)};
	}

#ifdef DEF_CLAUDE_TESTING
	namespace
	{
		// A draw that answers a fixed script in order (the last answer repeats), recording each range it was asked.
		struct scripted_draw
		{
			std::vector<int> answers;
			std::size_t next = 0;
			std::vector<std::pair<int, int>> asked;

			[[nodiscard]] affix_draw bind()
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

	bool self_test_affix_roll()
	{
		hb::shared::util::self_test_checks check;
		constexpr int scale = game::affix_roll_chance_scale;
		// The S.9 example store: ancient 0.01, critical 0.05 (x150, id 4), agile 0.05 (x150, id 5), sharp 0.10,
		// poisonous 0.30.
		constexpr int ancient = 2;
		constexpr int critical = 4;
		constexpr int agile = 5;
		constexpr int sharp = 1;
		constexpr int poisonous = 3;
		const std::vector<affix_store_entry> store = {{poisonous, 3000, 150}, {sharp, 1000, 120}, {agile, 500, 150},
		                                              {critical, 500, 150},   {ancient, 100, 200}};
		const std::vector<affix_store_entry> order = affix_roll_order(store);
		check(order.size() == 5 && order[0].affix_id == ancient && order[1].affix_id == critical &&
		          order[2].affix_id == agile && order[3].affix_id == sharp && order[4].affix_id == poisonous,
		      "affix roll: entries walk rarest first, equal chances by id when the multipliers tie");
		const std::vector<affix_store_entry> by_multiplier =
			affix_roll_order({{9, 500, 120}, {8, 500, 150}, {7, 500, 150}});
		check(by_multiplier[0].affix_id == 7 && by_multiplier[1].affix_id == 8 && by_multiplier[2].affix_id == 9,
		      "affix roll: a mid-value tie rolls the higher value multiplier first, then the lower id");
		check(affix_roll_order({{1, 0, 100}, {2, scale, 100}, {3, 1, 100}}).size() == 1,
		      "affix roll: 0 and 1.0 entries are not in the walk (0 never rolls, 1.0 is the last pool)");

		// First success wins: a draw that fails the first entry and passes the second stops there.
		scripted_draw first;
		first.answers = {101, 1};
		check(roll_store_affix(store, first.bind()) == critical && first.asked.size() == 2,
		      "affix roll: the first success is the affix and nothing after it rolls");
		scripted_draw none;
		none.answers = {scale};
		check(!roll_store_affix(store, none.bind()).has_value() && none.asked.size() == store.size(),
		      "affix roll: every entry failing is no affix, each entry drawing once");

		// The 1.0 pool: rolled last, after every lower entry failed, picking one member by index over the id order.
		const std::vector<affix_store_entry> pooled = {{30, scale, 100}, {10, scale, 100}, {20, scale, 100},
		                                               {40, 2500, 100}};
		scripted_draw pool_draw;
		pool_draw.answers = {scale, 1};
		check(roll_store_affix(pooled, pool_draw.bind()) == 20 && pool_draw.asked.size() == 2 &&
		          pool_draw.asked[1] == std::pair<int, int>{0, 2},
		      "affix roll: the 1.0 entries form one pool rolled last, picked by an even draw over id order");
		scripted_draw pool_lower;
		pool_lower.answers = {1};
		check(roll_store_affix(pooled, pool_lower.bind()) == 40,
		      "affix roll: a rarer entry that succeeds wins before the 1.0 pool is reached");

		// Seeded distributions (derived expectations, plan sect. 5): S.9's store and a three-way 1.0 pool.
		hb::shared::util::rng engine(0x0840);
		const affix_draw live = [&engine](int low, int high) { return engine.range(low, high); };
		constexpr int rolls = 400000;
		std::map<int, int> counts;
		for (int at = 0; at < rolls; ++at)
		{
			++counts[roll_store_affix(store, live).value_or(0)];
		}
		const auto share = [&counts](int affix_id)
		{ return 100.0 * counts[affix_id] / static_cast<double>(rolls); };
		constexpr double tolerance_points = 0.3;
		const auto near = [](double measured, double expected) { return std::abs(measured - expected) < tolerance_points; };
		// each = its chance x every rarer entry's miss: 0.99 x 0.95 x 0.95 x 0.90 x 0.30 = 24.12, none = ... x 0.70
		check(near(share(ancient), 1.00) && near(share(critical), 4.95) && near(share(agile), 4.70) &&
		          near(share(sharp), 8.93) && near(share(poisonous), 24.12) && near(share(0), 56.29),
		      "affix roll: the example store's effective chances match the rarest-first formula");
		std::map<int, int> pool_counts;
		const std::vector<affix_store_entry> three = {{1, scale, 100}, {2, scale, 100}, {3, scale, 100}};
		for (int at = 0; at < rolls; ++at)
		{
			++pool_counts[roll_store_affix(three, live).value_or(0)];
		}
		constexpr double third = 100.0 / 3.0;
		const auto pool_share = [&pool_counts](int affix_id)
		{ return 100.0 * pool_counts[affix_id] / static_cast<double>(rolls); };
		check(pool_counts[0] == 0 && near(pool_share(1), third) && near(pool_share(2), third) &&
		          near(pool_share(3), third),
		      "affix roll: a three-entry 1.0 pool splits evenly and never yields no affix");
		check(!roll_store_affix({{1, 0, 100}, {2, 0, 100}}, live).has_value(),
		      "affix roll: a store of parked (0) entries never rolls an affix");

		return check.ok();
	}

	bool self_test_affix_columns()
	{
		hb::shared::util::self_test_checks check;
		hb::shared::db::fields written;
		const game::item_affix_roll stored{.affix_id = 3};
		add_affix_fields(written, stored);
		const auto from_fields = [&written](std::string_view name) -> std::optional<std::int64_t>
		{
			const auto found = written.find(std::string(name));
			if (found == written.end())
			{
				return std::nullopt;
			}
			if (const auto* whole = std::get_if<std::int64_t>(&found->second))
			{
				return *whole;
			}
			return std::nullopt;
		};
		check(written.size() == 1 && read_affix_columns(from_fields) == stored,
		      "affix columns: affix_id round-trips a copy's affix");
		hb::shared::db::fields cleared;
		add_affix_fields(cleared, std::nullopt);
		check(cleared.size() == 1 && std::holds_alternative<std::nullptr_t>(cleared.begin()->second),
		      "affix columns: a plain copy writes affix_id as NULL");
		check(with_affix_columns({"guid"}) == std::vector<std::string>{"guid", "affix_id"},
		      "affix columns: a carrier's select names affix_id last");
		return check.ok();
	}
#endif

} // namespace hb::server
