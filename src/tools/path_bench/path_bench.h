#pragma once

#include "shared/game/map_file.h"
#include "shared/game/path_candidates.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hb::tools
{
	// Times the click-to-move pathfinder candidates (HB-0398) on fixed requests, in whatever configuration it was
	// built as: the client's bridge bench is Debug-only, and Release is the build whose numbers rank anything.
	class path_bench
	{
	public:
		// [--asset-root <path>] [--map <name>]... [--fixture <file>]... [--start <x>,<y>] [--repeat N]
		// With neither --map nor --fixture it benches the Traveler Zone's map ("travelerzone").
		static int run(const std::vector<std::string>& arguments);

	private:
		static constexpr int exit_bad_arguments = 2;
		static constexpr int exit_bad_input = 1;
		// a candidate disagreed with the shipped A* on a path's cost or end, or the kept regions with a whole flood:
		// the correctness check failed
		static constexpr int exit_mismatch = 3;

		// enough warm runs for a stable median past the cold first one
		static constexpr int default_repeats = 5;
		// the Traveler Zone, where the hitch was measured (HB-0398)
		static constexpr std::string_view default_map = "travelerzone";
		// the tool builds into build/bin/x64/<config>, four levels below the repo root; two more for slack
		static constexpr int asset_root_search_depth = 6;
		// the --start value is "x,y"
		static constexpr char start_separator = ',';

		// a map file's movement rule (map_data::is_passable) as the pathfinder reads it
		class map_terrain final : public hb::shared::game::passability
		{
		public:
			explicit map_terrain(const hb::shared::game::map_data& map) : m_map(map)
			{
			}

			[[nodiscard]] bool is_walkable(int x, int y) const override
			{
				return m_map.is_passable(x, y);
			}

		private:
			const hb::shared::game::map_data& m_map;
		};

		// Prints what the pre-check's regions cost on this fixture: the map-load build, one teleport change, a batch of
		// them, and the whole floods they replace. False when a checkpoint's regions differed from a whole flood.
		[[nodiscard]] static bool report_regions(const hb::shared::game::path_fixture& fixture, int repeats);

		struct options
		{
			std::filesystem::path asset_root;
			std::vector<std::string> maps;
			std::vector<std::filesystem::path> fixtures;
			std::optional<hb::shared::game::tile_coord> start;
			int repeats = default_repeats;
		};

		[[nodiscard]] static bool parse_options(const std::vector<std::string>& arguments, options& out);
		[[nodiscard]] static std::optional<hb::shared::game::tile_coord> parse_tile(const std::string& text);
		[[nodiscard]] static std::filesystem::path default_asset_root();
		[[nodiscard]] static std::string_view build_configuration();

		// A map file as a fixture: its terrain only (no object footprints, teleports or occupants - those arrive
		// from the server), with the requests made from `start` or the tile nearest the centre on the largest ground.
		[[nodiscard]] static std::optional<hb::shared::game::path_fixture> fixture_from_map(
			const std::filesystem::path& map_path, const std::optional<hb::shared::game::tile_coord>& start);
		[[nodiscard]] static hb::shared::game::tile_coord central_start(const hb::shared::game::map_data& map,
		                                                                const hb::shared::game::chunk_regions& regions);

		// Benches one fixture and prints its tables; false when a candidate or the regions failed the correctness check.
		[[nodiscard]] static bool bench(const hb::shared::game::path_fixture& fixture, std::string_view source,
		                                int repeats);
	};
} // namespace hb::tools
