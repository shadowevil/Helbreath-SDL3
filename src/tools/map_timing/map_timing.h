#pragma once

#include <hba/archive.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace hb::tools
{
	// Times the two archive/file phases of a map load (the .map read+parse and the tiles.hba mount+decode)
	// in whatever configuration it was built as; Release is the one whose numbers matter.
	class map_timing
	{
	public:
		// [--asset-root <path>] [--map <name>] [--repeat N] [--archive <name>] [--split-group <base> | --entry <folder>]
		// --split-group (default) reads "<base>1", "<base>2", ... like the client; --entry measures one folder.
		static int run(const std::vector<std::string>& arguments);

	private:
		using clock_type = std::chrono::steady_clock;

		static constexpr int exit_bad_arguments = 2;
		// No .map under the asset root carries the requested internal name.
		static constexpr int exit_missing_map = 1;

		// Enough repeats to separate a cold first read from the warm steady state, without making a run
		// tedious. The first sample is reported separately for exactly that reason.
		static constexpr int default_repeats = 5;
		// the map the town spawn uses - the one every login pays for
		static constexpr std::string_view default_map = "travelerzone";
		// the tile sheets a map load decodes, and the archive holding them; the sheets are the split group
		// sprites/tiles1/NN, sprites/tiles2/NN, ... which the client loads as base "sprites/tiles"
		static constexpr std::string_view default_archive = "tiles.hba";
		static constexpr std::string_view default_entry = "sprites/tiles";
		// split groups are numbered from 1, the way the client's split-group loader counts them
		static constexpr int first_split_part = 1;

		// the tool builds into build/bin/x64/<config>, four levels below the repo root; two more for slack
		static constexpr int asset_root_search_depth = 6;
		// how many entry paths to list when a prefix matches nothing - enough to spot the right one
		static constexpr int max_listed_entries = 40;
		// a warm figure needs at least one sample after the cold first one
		static constexpr std::size_t min_samples_for_warm = 2;
		static constexpr double percent_scale = 100.0;
		// the median of a sorted run sits at half its length
		static constexpr std::size_t median_divisor = 2;

		struct sample_set
		{
			std::vector<double> samples_ms;

			void add(double value);
			[[nodiscard]] double first() const;
			// The warm figures: everything after the first sample, which paid for the cold file cache.
			[[nodiscard]] double warm_median() const;
			[[nodiscard]] double warm_min() const;
		};

		struct options
		{
			std::filesystem::path asset_root;
			std::string map_name{default_map};
			std::string archive_name{default_archive};
			std::string entry_path{default_entry};
			bool split_group = true; // entry_path is a split-group base rather than one folder
			int repeats = default_repeats;
		};

		// every phase's samples across the passes, and the byte counts of the last pass
		struct measurements
		{
			sample_set raw_read;      // the bytes off disk, nothing more
			sample_set map_parse;     // load_map: read + parse into map_data
			sample_set archive_mount; // hba mount: directory/trailer only
			sample_set entry_decode;  // materialize: read + decompress every entry under the prefix
			std::uint64_t map_bytes = 0;
			std::uint64_t entry_bytes = 0;
			std::size_t entry_count = 0; // entries the prefix matched; zero means the decode phase measured nothing
		};

		// setup
		[[nodiscard]] static bool parse_options(const std::vector<std::string>& arguments, options& out);
		[[nodiscard]] static std::filesystem::path default_asset_root();
		[[nodiscard]] static std::string_view build_configuration();

		// measuring
		static void measure_pass(const options& opts, const std::filesystem::path& map_path,
		                         const std::filesystem::path& archive_path, int pass, measurements& out);
		[[nodiscard]] static std::vector<std::string> collect_group(const hb::hba::archive& mounted,
		                                                            const std::string& prefix);
		[[nodiscard]] static std::vector<std::string> collect_split_group(const hb::hba::archive& mounted,
		                                                                  const std::string& base);
		static void log_archive_listing(const hb::hba::archive& mounted);
		[[nodiscard]] static double elapsed_ms(clock_type::time_point from, clock_type::time_point to);

		// reporting
		static void report_results(const options& opts, const measurements& results);
		static void report_phase(std::string_view label, const sample_set& set, double total_warm);
	};
} // namespace hb::tools
