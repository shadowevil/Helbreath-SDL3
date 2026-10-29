// path_bench - times the click-to-move pathfinder candidates (HB-0398) in ANY configuration (Debug figures mislead).

#include "path_bench.h"

#include "shared/util/log.h"
#include "tools/common/map_lookup.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <format>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

namespace hb::tools
{
	namespace game = hb::shared::game;

	int path_bench::run(const std::vector<std::string>& arguments)
	{
		options opts;
		if (!parse_options(arguments, opts))
		{
			return exit_bad_arguments;
		}
		if (opts.maps.empty() && opts.fixtures.empty())
		{
			opts.maps.emplace_back(default_map);
		}
		// the table is this tool's primary output, so it goes to stdout
		std::cout << std::format("path_bench - {} build, {} run(s) per row (the first on a cold scratch)\n",
		                         build_configuration(), opts.repeats);
		bool all_match = true;
		for (const std::string& name : opts.maps)
		{
			const std::optional<std::filesystem::path> map_path = find_map_file(opts.asset_root / "data" / "maps", name);
			if (!map_path.has_value())
			{
				return exit_bad_input;
			}
			const std::optional<game::path_fixture> fixture = fixture_from_map(*map_path, opts.start);
			if (!fixture.has_value())
			{
				return exit_bad_input;
			}
			all_match = bench(*fixture, map_path->string(), opts.repeats) && all_match;
		}
		for (const std::filesystem::path& file : opts.fixtures)
		{
			const std::optional<game::path_fixture> fixture = game::load_path_fixture(file);
			if (!fixture.has_value())
			{
				return exit_bad_input;
			}
			all_match = bench(*fixture, file.string(), opts.repeats) && all_match;
		}
		return all_match ? 0 : exit_mismatch;
	}

	bool path_bench::parse_options(const std::vector<std::string>& arguments, options& out)
	{
		for (std::size_t index = 0; index < arguments.size(); ++index)
		{
			const std::string& arg = arguments[index];
			const bool has_value = (index + 1) < arguments.size();
			if (arg == "--asset-root" && has_value)
			{
				out.asset_root = arguments[++index];
			}
			else if (arg == "--map" && has_value)
			{
				out.maps.push_back(arguments[++index]);
			}
			else if (arg == "--fixture" && has_value)
			{
				out.fixtures.emplace_back(arguments[++index]);
			}
			else if (arg == "--start" && has_value)
			{
				out.start = parse_tile(arguments[++index]);
				if (!out.start.has_value())
				{
					hb::log::error("--start wants <x>,<y>, got {}", arguments[index]);
					return false;
				}
			}
			else if (arg == "--repeat" && has_value)
			{
				const std::string& text = arguments[++index];
				int requested = 0;
				std::from_chars(text.data(), text.data() + text.size(), requested);
				out.repeats = std::max(1, requested);
			}
			else
			{
				hb::log::error("unknown argument: {}", arg);
				return false;
			}
		}
		if (out.asset_root.empty())
		{
			out.asset_root = default_asset_root();
		}
		return true;
	}

	std::optional<game::tile_coord> path_bench::parse_tile(const std::string& text)
	{
		const std::size_t split = text.find(start_separator);
		if (split == std::string::npos)
		{
			return std::nullopt;
		}
		game::tile_coord tile;
		const char* begin = text.data();
		const char* end = text.data() + text.size();
		const auto x_read = std::from_chars(begin, begin + split, tile.x);
		const auto y_read = std::from_chars(begin + split + 1, end, tile.y);
		if (x_read.ec != std::errc{} || y_read.ec != std::errc{})
		{
			return std::nullopt;
		}
		return tile;
	}

	// bin/client is where the deployed runtime lives, and the tool is built into build/bin/x64/<config>,
	// so walk up to the repo root and across. An explicit --asset-root overrides this entirely.
	std::filesystem::path path_bench::default_asset_root()
	{
		std::filesystem::path here = std::filesystem::current_path();
		for (int depth = 0; depth < asset_root_search_depth; ++depth)
		{
			if (std::filesystem::exists(here / "bin" / "client" / "data"))
			{
				return here / "bin" / "client";
			}
			if (!here.has_parent_path() || here.parent_path() == here)
			{
				break;
			}
			here = here.parent_path();
		}
		return std::filesystem::current_path();
	}

	std::string_view path_bench::build_configuration()
	{
#ifdef _DEBUG
		return "Debug";
#else
		return "Release";
#endif
	}

	std::optional<game::path_fixture> path_bench::fixture_from_map(const std::filesystem::path& map_path,
	                                                               const std::optional<game::tile_coord>& start)
	{
		if (!std::filesystem::exists(map_path))
		{
			hb::log::error("map not found: {} (pass --asset-root <path to bin/client>)", map_path.string());
			return std::nullopt;
		}
		const game::map_data map = game::load_map(map_path);
		const map_terrain terrain(map);
		game::chunk_regions regions;
		regions.build(terrain, map.width, map.height);

		game::path_fixture fixture;
		fixture.map_name = map.internal_name.empty() ? map_path.stem().string() : map.internal_name;
		fixture.width = map.width;
		fixture.height = map.height;
		fixture.passable.resize(static_cast<std::size_t>(map.width) * static_cast<std::size_t>(map.height));
		for (int y = 0; y < map.height; ++y)
		{
			for (int x = 0; x < map.width; ++x)
			{
				fixture.passable[map.index(x, y)] = map.is_passable(x, y) ? 1 : 0;
			}
		}
		const game::tile_coord from = start.value_or(central_start(map, regions));
		fixture.cases = game::make_path_bench_cases(terrain, regions, from, fixture.occupants, map.width, map.height);
		if (fixture.cases.empty())
		{
			hb::log::error("no requests from ({},{}) on {}: the start is not on walkable ground", from.x, from.y,
			               map_path.string());
			return std::nullopt;
		}
		return fixture;
	}

	game::tile_coord path_bench::central_start(const game::map_data& map, const game::chunk_regions& regions)
	{
		// the largest ground is where a player spends the map; its tile nearest the centre stands in for a spawn
		std::vector<std::size_t> sizes(static_cast<std::size_t>(regions.region_count()) + 1, 0);
		for (int y = 0; y < map.height; ++y)
		{
			for (int x = 0; x < map.width; ++x)
			{
				++sizes[regions.region_of(x, y)];
			}
		}
		sizes[game::chunk_regions::no_region] = 0;
		const auto largest =
			static_cast<std::uint32_t>(std::distance(sizes.begin(), std::max_element(sizes.begin(), sizes.end())));
		const game::tile_coord centre{map.width / 2, map.height / 2};
		game::tile_coord best = centre;
		int best_d = std::numeric_limits<int>::max();
		for (int y = 0; y < map.height; ++y)
		{
			for (int x = 0; x < map.width; ++x)
			{
				const int d = game::octile_distance(x, y, centre.x, centre.y);
				if (regions.region_of(x, y) == largest && d < best_d)
				{
					best_d = d;
					best = game::tile_coord{x, y};
				}
			}
		}
		return best;
	}

	bool path_bench::report_regions(const game::path_fixture& fixture, int repeats)
	{
		const game::region_update_report report = game::measure_region_updates(fixture, repeats);
		std::cout << std::format("pre-check regions (open + safe): map-load build first {:.3f} ms, "
		                         "warm median {:.3f} ms; the two whole floods it replaces {:.3f} ms\n",
		                         report.build_first_ms, report.build_median_ms, report.flood_median_ms);
		std::cout << std::format("pre-check regions: {} {} tile(s), one change + refresh "
		                         "median {:.3f} ms, max {:.3f} ms; all at once {:.3f} ms\n",
		                         report.changes, report.synthetic ? "stand-in teleport" : "teleport",
		                         report.change_median_ms, report.change_max_ms, report.batch_ms);
		std::cout << std::format("pre-check regions: {} of {} checkpoint(s) match a whole flood\n",
		                         report.checkpoints - report.disagreements, report.checkpoints);
		return report.disagreements == 0;
	}

	bool path_bench::bench(const game::path_fixture& fixture, std::string_view source, int repeats)
	{
		std::cout << std::format("\n{} ({}x{}, {} teleport tiles, {} occupants) from {}\n", fixture.map_name,
		                         fixture.width, fixture.height, fixture.teleports.size(), fixture.occupants.size(),
		                         source);
		for (const game::path_bench_case& entry : fixture.cases)
		{
			std::cout << std::format("  {:<12} ({},{}) -> ({},{}){}\n", entry.label, entry.start.x, entry.start.y,
			                         entry.goal.x, entry.goal.y, entry.goal_occupied ? " occupied" : "");
		}
		const bool regions_match = report_regions(fixture, repeats);
		const std::vector<game::path_bench_row> rows = game::run_path_bench(fixture, repeats);
		std::cout << std::format("{:<12} {:<13} {:<5} {:>9} {:>9} {:>6} {:>7} {:>5} {:>6}  {}\n", "case", "candidate",
		                         "reach", "first_ms", "median_ms", "nodes", "scanned", "steps", "cost", "verdict");
		for (const game::path_bench_row& row : rows)
		{
			std::cout << std::format("{:<12} {:<13} {:<5} {:>9.3f} {:>9.3f} {:>6} {:>7} {:>5} {:>6}  {}{}\n",
			                         row.label, game::path_candidate_name(row.candidate),
			                         row.reach_check ? "on" : "off", row.first_ms, row.median_ms,
			                         row.stats.expanded_nodes, row.stats.scanned_tiles, row.stats.steps,
			                         row.stats.cost, game::reach_verdict_name(row.stats.verdict),
			                         row.stats.budget_spent ? " BUDGET" : "");
		}
		const std::vector<std::size_t> mismatched = game::path_bench_mismatches(rows);
		if (mismatched.empty())
		{
			std::cout << "correctness: every candidate matches astar_hashed's path cost and end, per case and setting\n";
			return regions_match;
		}
		for (const std::size_t index : mismatched)
		{
			const game::path_bench_row& row = rows[index];
			std::cout << std::format("MISMATCH {} {} reach {}: cost {} end ({},{})\n", row.label,
			                         game::path_candidate_name(row.candidate), row.reach_check ? "on" : "off",
			                         row.stats.cost, row.end.x, row.end.y);
		}
		return false;
	}
} // namespace hb::tools

int main(int argc, char** argv)
{
	hb::log::initialize("path_bench", hb::shared::component::client);
	try
	{
		std::vector<std::string> arguments;
		for (int index = 1; index < argc; ++index)
		{
			arguments.emplace_back(argv[index]);
		}
		return hb::tools::path_bench::run(arguments);
	}
	catch (const std::exception& error)
	{
		hb::log::report_crash(error.what());
		return 1;
	}
}
