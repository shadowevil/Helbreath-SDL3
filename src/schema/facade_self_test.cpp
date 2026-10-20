#include "schema/schema.h"

#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <schemata/driver/driver.h>
#include <schemata/model/model.h>

#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#ifdef DEF_CLAUDE_TESTING

namespace hb::shared::schema
{
	// self_test_facade's steps: free functions of a test, with no class to hold them.
	namespace
	{
		using hb::shared::db::database;
		using hb::shared::db::existing_row;
		using hb::shared::db::row_set;
		using hb::shared::db::schema_kind;
		using hb::shared::db::value_row;
		using hb::shared::util::self_test_checks;

		std::string probe_key(int number)
		{
			return std::format("{}{}", facade_probe_key, number);
		}

		value_row probe_row(int number, std::string_view text)
		{
			return {probe_key(number), std::string(facade_probe_locale), std::string(text)};
		}

		// Every probe row of the text table.
		hb::shared::db::where probe_rows()
		{
			return {{"locale", std::string(facade_probe_locale)}};
		}

		// The text stored under a probe key, or empty when it holds no row.
		std::string probe_text(database& world, int number)
		{
			const row_set rows = world.select_rows(std::string(facade_text_table), {"text"},
			                                       {{"key", probe_key(number)}, {"locale", std::string(facade_probe_locale)}});
			if (rows.empty())
			{
				return {};
			}
			return rows[0].text(0);
		}

		// The model's own column names for a world table, in its order.
		std::vector<std::string> modelled_columns(std::string_view table)
		{
			std::vector<std::string> names;
			for (const schemata::Column& column : model_for(schema_kind::world).find_table(table)->columns)
			{
				names.push_back(column.name);
			}
			return names;
		}

		// insert / update / remove / count / max_of / select_rows on one generated-key row (HB-0219, HB-0220).
		void check_single_row_calls(database& world, self_test_checks& check)
		{
			const std::string table(facade_key_table);
			const std::int64_t before = world.max_of(table, "id");
			const std::int64_t id = world.insert(table, {{"internal_name", std::string(facade_probe_map)}});
			check(before > 0 && id > before && world.max_of(table, "id") == id,
			      "facade: insert answers the generated key and max_of sees it");
			const hb::shared::db::where row{{"id", id}};

			check(world.update(table, {{"active", std::int64_t{1}}}, row) == 1,
			      "facade: update counts a row it matched but did not change");
			check(world.update(table, {{"active", std::int64_t{0}}}, {{"id", nullptr}}) == 0,
			      "facade: a NULL condition value matches no row");
			check(world.count(table, row) == 1 && world.count(table, {}) > 1, "facade: count by key, and of every row");

			const row_set named = world.select_rows(table, {"internal_name", "id"}, row);
			check(named.size() == 1 && named[0].text(0) == facade_probe_map && named[0].int64(1) == id,
			      "facade: select_rows reads the named columns in the order asked");
			const row_set whole = world.select_rows(table, {}, row);
			check(whole.size() == 1 && whole.columns() == modelled_columns(table) &&
			          whole[0].int64(whole.column("active")) == 1,
			      "facade: select_rows with no column list reads the model's columns in the model's order");
			const row_set first = world.select_rows(table, {"id"}, {}, facade_probe_limit);
			check(first.size() == static_cast<std::size_t>(facade_probe_limit) && first[0].int64(0) < first[1].int64(0),
			      "facade: select_rows keeps the key order under a limit");

			// The probe row holds the largest id, so every other row is below it (HB-0605).
			const hb::shared::db::where probe{{"internal_name", std::string(facade_probe_map)}};
			const row_set below = world.select_rows(table, {"id"}, {}, hb::shared::db::less_than{"id", id});
			bool all_below = !below.empty();
			for (const row_set::row_view each : below)
			{
				all_below = all_below && each.int64(0) < id;
			}
			check(all_below && static_cast<std::int64_t>(below.size()) == world.count(table, {}) - 1,
			      "facade: select_rows with less_than reads exactly the rows below the bound");
			check(world.select_rows(table, {"id"}, probe, hb::shared::db::less_than{"id", id}).empty() &&
			          world.select_rows(table, {"id"}, probe, hb::shared::db::less_than{"id", id + 1}).size() == 1,
			      "facade: less_than combines with the equalities");
			std::int64_t seen = 0;
			const std::int64_t visited = world.for_each_row(table, {"id"}, probe, hb::shared::db::less_than{"id", id + 1},
			                                                [&](const hb::shared::db::live_row& live)
			{
				seen = live.int64(0);
				return true;
			});
			check(visited == 1 && seen == id, "facade: for_each_row with less_than visits the rows below the bound");

			// The IN list (HB-0624): the probe and the smallest id in one read, key-ordered; an empty list reads nothing.
			const std::int64_t smallest = first[0].int64(0);
			const row_set listed = world.select_rows(table, {"id"}, {}, hb::shared::db::one_of{"id", {id, smallest}});
			check(listed.size() == 2 && listed[0].int64(0) == smallest && listed[1].int64(0) == id &&
			          world.select_rows(table, {"id"}, {}, hb::shared::db::one_of{"id", {}}).empty(),
			      "facade: select_rows with one_of reads exactly the listed rows");

			// The bounded delete (R47), held to the probe row: a range that excludes it deletes nothing, a 0 limit is
			// refused, one batch takes it, the next finds nothing.
			const hb::shared::db::delete_batch one_row{1, {"id"}};
			check(world.remove(table, probe, hb::shared::db::less_than{"id", id}, one_row) == 0 &&
			          world.remove(table, probe, hb::shared::db::less_than{"id", id + 1},
			                       hb::shared::db::delete_batch{0, {"id"}}) < 0,
			      "facade: a bounded delete honours its range and refuses a 0 limit");
			check(world.remove(table, probe, hb::shared::db::less_than{"id", id + 1}, one_row) == 1 &&
			          world.remove(table, probe, hb::shared::db::less_than{"id", id + 1}, one_row) == 0 &&
			          world.count(table, row) == 0,
			      "facade: a bounded delete removes its batch, then 0 once nothing matches");

			// A second probe row: an order not ending on the key is refused, then the plain remove deletes it.
			const std::int64_t second = world.insert(table, {{"internal_name", std::string(facade_probe_map)}});
			const hb::shared::db::where second_row{{"id", second}};
			check(second > id &&
			          world.remove(table, probe, hb::shared::db::less_than{"id", second + 1},
			                       hb::shared::db::delete_batch{1, {"internal_name"}}) < 0 &&
			          world.count(table, second_row) == 1,
			      "facade: a bounded delete whose order does not end on the primary key is refused");
			check(world.remove(table, second_row) == 1 && world.count(table, second_row) == 0,
			      "facade: remove deletes the row its condition matches");
		}

		// insert_many / upsert_many / upsert / for_each_row on composite-key text rows (HB-0221, HB-0222).
		void check_multi_row_calls(hb::shared::db::connection& shared, database& world, self_test_checks& check)
		{
			const std::string table(facade_text_table);
			const std::string locale(facade_probe_locale);
			const std::vector<std::string> columns{"key", "locale", "text"};

			// Read before the count below prepares a statement of its own.
			const std::size_t cached_before = shared.native().cached_statements();
			const std::int64_t inserted =
				world.insert_many(table, columns, {probe_row(1, "one"), probe_row(2, "two"), probe_row(3, "three")});
			const std::size_t cached_after = shared.native().cached_statements();
			check(inserted == 3 && world.count(table, probe_rows()) == 3, "facade: insert_many inserts every row");
			check(cached_after == cached_before + 1,
			      "facade: a multi-row write short of a full statement is kept prepared by its shape (HB-0245)");

			check(world.upsert_many(table, columns, {probe_row(1, "changed"), probe_row(4, "four")}) >= 0 &&
			          probe_text(world, 1) == "changed" && world.count(table, probe_rows()) == 4,
			      "facade: upsert_many overwrites the row its key holds and inserts the rest");
			check(world.upsert_many(table, columns, {probe_row(1, "ignored"), probe_row(5, "five")}, existing_row::keep,
			                        {"key", "locale"}) >= 0 &&
			          probe_text(world, 1) == "changed" && world.count(table, probe_rows()) == 5,
			      "facade: upsert_many told to keep leaves a stored row as it is");

			const hb::shared::db::fields second{{"key", probe_key(2)}, {"locale", locale}, {"text", std::string("second")}};
			const hb::shared::db::fields again{{"key", probe_key(2)}, {"locale", locale}, {"text", std::string("again")}};
			check(world.upsert(table, second) >= 0 && world.upsert(table, again, existing_row::keep) >= 0 &&
			          probe_text(world, 2) == "second",
			      "facade: upsert writes one row by its key, and keeps it when told to");

			// The world schema is not the session's default: a write that switched schema would empty the cache. And the
			// two-row overwrite above left its statement there, so the same shape again prepares nothing.
			const std::size_t cached = shared.native().cached_statements();
			check(world.upsert_many(table, columns, {probe_row(3, "third"), probe_row(4, "fourth")}) >= 0 &&
			          shared.native().cached_statements() == cached && cached > 0,
			      "facade: a multi-row upsert repeated in one shape reuses its cached statement, outside the session's "
			      "default schema too");

			std::vector<std::string> texts;
			const std::int64_t visited =
				world.for_each_row(table, {"key", "text"}, probe_rows(), [&](const hb::shared::db::live_row& row)
			{
				texts.emplace_back(row.text(1));
				return texts.size() < static_cast<std::size_t>(facade_probe_limit);
			});
			check(visited == facade_probe_limit && texts == std::vector<std::string>{"changed", "second"},
			      "facade: for_each_row hands text as views in key order and stops when told");
		}

		// A multi-row write is all or nothing, and its refusal leaves the open guard usable.
		void check_refused_multi_row(database& world, self_test_checks& check)
		{
			const std::string table(facade_text_table);
			const std::int64_t before = world.count(table, probe_rows());
			const std::int64_t refused =
				world.insert_many(table, {"key", "locale", "text"}, {probe_row(6, "six"), probe_row(1, "duplicate")});
			const hb::shared::db::failure_kind why = world.last_failure().kind;
			check(refused == -1 && why == hb::shared::db::failure_kind::refused,
			      "facade: a multi-row insert that meets a stored key is refused");
			check(before > 0 && world.count(table, probe_rows()) == before,
			      "facade: a refused multi-row write leaves none of its rows and the guard goes on");
		}

		// The join check's probe text rows: one naming the probe map, one naming nothing.
		constexpr int join_matched_probe = 7;
		constexpr int join_unmatched_probe = 8;
		constexpr std::string_view join_unmatched_text = "no such map";
		// The probe map is stored inactive, so on_filter's active = 1 matches no right row.
		constexpr std::int64_t probe_map_inactive = 0;
		constexpr std::int64_t map_active = 1;
		// A join of text x maps reads key, text, id, active; the right side starts at 2.
		constexpr std::size_t join_column_count = 4;
		constexpr std::size_t join_right_first = 2;

		// The join by name (R49, HB-0635): localization probe rows x maps on text = internal_name. One probe row names
		// the probe map (inactive), one names nothing.
		void check_join_calls(database& world, self_test_checks& check)
		{
			const std::string locale(facade_probe_locale);
			// Only this check's two probe rows: the earlier checks' go first.
			world.remove(std::string(facade_text_table), probe_rows());
			const std::int64_t map_id = world.insert(std::string(facade_key_table),
			                                         {{"internal_name", std::string(facade_probe_map)},
			                                          {"active", probe_map_inactive}});
			world.insert_many(std::string(facade_text_table), {"key", "locale", "text"},
			                  {probe_row(join_matched_probe, facade_probe_map), probe_row(join_unmatched_probe, join_unmatched_text)});

			hb::shared::db::join_spec join;
			join.left = {std::string(facade_text_table), {"key", "text"}, std::nullopt, {}};
			join.right = {std::string(facade_key_table), {"id", "active"}, schema_kind::world, {}};
			join.on = {{"text", "internal_name"}};
			join.order_by = {"localization.key"};
			const hb::shared::db::where probes{{"localization.locale", locale}};

			const row_set inner = world.select_rows(join, probes);
			check(inner.size() == 1 && inner.columns().size() == join_column_count && inner[0].text(0) == probe_key(join_matched_probe) &&
			          inner[0].int64(inner.column("maps.id")) == map_id,
			      "facade: an inner join reads the matched pair, columns named <alias>.<column>");

			join.kind = hb::shared::db::join_kind::left;
			const row_set left = world.select_rows(join, probes);
			check(left.size() == 2 && left[1].text(0) == probe_key(join_unmatched_probe) && left[1].is_null(join_right_first),
			      "facade: a left join keeps the unmatched left row with NULL right cells");

			join.on_filter = {{"maps.active", map_active}};
			const row_set narrowed = world.select_rows(join, probes);
			hb::shared::db::where as_where = probes;
			as_where.emplace("maps.active", map_active);
			join.on_filter.clear();
			check(narrowed.size() == 2 && narrowed[0].is_null(join_right_first) && world.select_rows(join, as_where).empty(),
			      "facade: on_filter narrows the right match and keeps left rows; the same in where drops them");

			join.on.clear();
			check(world.select_rows(join, probes).empty() &&
			          world.last_failure().kind != hb::shared::db::failure_kind::none,
			      "facade: a join with no on terms is refused");
		}

		// A join across schemas (no-model path, each side aimed at its own schema): the probe map, columns left empty
		// so the world side resolves them from its model, LEFT JOIN player characters on id with no character
		// matching. Runs only where the player view is attached; the --self-test boot is world-only.
		void check_cross_schema_join(hb::shared::db::connection& shared, database& world, self_test_checks& check)
		{
			if (!shared.attached(schema_kind::player))
			{
				hb::log::info("self-test skipped: facade cross-schema join: world-only boot");
				return;
			}
			const std::string maps(facade_key_table);
			const hb::shared::db::where probe{{"maps.internal_name", std::string(facade_probe_map)}};
			world.insert(maps, {{"internal_name", std::string(facade_probe_map)}});
			hb::shared::db::join_spec join;
			join.left = {maps, {}, std::nullopt, {}};
			join.right = {"characters", {"id"}, schema_kind::player, {}};
			join.kind = hb::shared::db::join_kind::left;
			join.on = {{"id", "id"}};
			join.on_filter = {{"characters.id", nullptr}};
			join.order_by = {"maps.id"};
			const row_set crossed = world.select_rows(join, probe, facade_probe_limit);
			check(crossed.size() == 1 && crossed.columns().size() == modelled_columns(maps).size() + 1 &&
			          crossed[0].is_null(crossed.column("characters.id")),
			      "facade: a join across schemas aims each side at its own schema and resolves an empty own-side list");
			join.order_by.clear();
			check(world.select_rows(join, probe, facade_probe_limit).empty() &&
			          world.select_rows(join, probe).size() == 1,
			      "facade: a limited join across schemas without order_by is refused");
			check(world.count(maps, {{"internal_name", std::string(facade_probe_map)}}) == 1,
			      "facade: a join across schemas leaves the view's own schema targeting intact");
		}
	} // namespace

	bool self_test_facade(hb::shared::db::connection& shared)
	{
		self_test_checks check;
		database& world = shared.view(schema_kind::world);
		{
			// Never committed: every row written below goes when the guard does.
			database::transaction guard(world);
			check_single_row_calls(world, check);
			check_multi_row_calls(shared, world, check);
			check_refused_multi_row(world, check);
			check_join_calls(world, check);
			check_cross_schema_join(shared, world, check);
		}
		check(world.count(std::string(facade_text_table), probe_rows()) == 0 &&
		          world.count(std::string(facade_key_table), {{"internal_name", std::string(facade_probe_map)}}) == 0,
		      "facade: nothing the self-test wrote outlives its guard");
		return check.ok();
	}

} // namespace hb::shared::schema

#endif // DEF_CLAUDE_TESTING
