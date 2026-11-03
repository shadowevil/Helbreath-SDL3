#pragma once

#include "client/grass_bake.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace hb::tools
{
	// Times the CPU half of the client's grass blades (HB-0742) on real data, in whatever configuration it was built
	// as: the chunk bake (grass_bake::bake, a worker's job in the client). The per-frame blades run on the GPU since
	// HB-0745 and are measured in the client. It links the client's own grass_bake and grass_tiles, so the code timed
	// is the code that ships. Release is the build whose numbers rank; Debug gives the ratio.
	class grass_timing
	{
	public:
		// [--asset-root <path>] [--table <grass_tiles.json>] [--map <name>] [--at <x>,<y>] [--view <w>x<h>] [--repeat N]
		// [--workers N] [--bald-size <px>] [--bald-coverage <0..1>] [--dump <file>] [--hold-ms N]
		static int run(const std::vector<std::string>& arguments);

		// an exception escaped run(): reported as a crash
		static constexpr int exit_crashed = 3;

	private:
		using clock_type = std::chrono::steady_clock;

		static constexpr int exit_bad_arguments = 2;
		static constexpr int exit_missing_data = 1;
		// a grassy farm map, the one the painter's look was tuned on
		static constexpr std::string_view default_map = "afarm";
		static constexpr std::string_view general_archive = "general.hba";
		// the client's default camera (zoom 1.25: an 800x600 view) plus the world layer's 2 px margin
		static constexpr int default_view_width = 802;
		static constexpr int default_view_height = 602;
		// bakes: a cold first pass, then warm ones
		static constexpr int default_repeats = 5;
		// the tool builds into build/bin/x64/<config>, four levels below the repo root; two more for slack
		static constexpr int asset_root_search_depth = 6;
		static constexpr std::size_t min_samples_for_warm = 2;
		static constexpr std::size_t median_divisor = 2;
		static constexpr double p95_share = 0.95;
		static constexpr int no_position = -1;
		// --workers 0: every chunk on the calling thread, one after another (the per-chunk figure)
		static constexpr int serial_workers = 0;
		// --bald-size / --bald-coverage not given: the table's own look
		static constexpr double look_as_authored = -1.0;
		// FNV-1a 64, the dump's per-chunk fingerprint (HB-0822's bit-exact before/after compare)
		static constexpr std::uint64_t fnv_offset = 14695981039346656037ULL;
		static constexpr std::uint64_t fnv_prime = 1099511628211ULL;

		struct sample_set
		{
			std::vector<double> samples_ms;

			void add(double value);
			[[nodiscard]] double first() const;
			// everything after the first sample, which paid for cold caches
			[[nodiscard]] double warm_median() const;
			[[nodiscard]] double warm_min() const;
			[[nodiscard]] double warm_p95() const;
		};

		struct options
		{
			std::filesystem::path asset_root;
			std::filesystem::path table_file; // a grass_tiles.json on disk (the painter's export); empty = general.hba's
			std::string map_name{default_map};
			int at_x = no_position; // the view's centre tile; no_position = the grassiest view on the map
			int at_y = no_position;
			int view_width = default_view_width;
			int view_height = default_view_height;
			int repeats = default_repeats;
			int workers = serial_workers; // N >= 1: the view's chunks on an N-thread pool, timed to the last one done
			double bald_size = look_as_authored;     // every pass's bald size, and connected mode switched on
			double bald_coverage = look_as_authored; // every pass's bald coverage
			std::filesystem::path dump_file;         // one fingerprint line per chunk of the first pass; empty = none
			int hold_ms = 0; // the workers kept alive this long after the last pass, so their held memory can be read
		};

		// one chunk's bake fingerprint: its blades field by field (never the padding), cell starts and tint
		[[nodiscard]] static std::uint64_t fingerprint(const client::grass_bake::bake_output& output);
		static void fnv_bytes(std::uint64_t& state, const void* data, std::size_t size);
		[[nodiscard]] static bool parse_share(const std::string& text, double& out); // a number >= 0

		[[nodiscard]] static bool parse_options(const std::vector<std::string>& arguments, options& out);
		[[nodiscard]] static bool parse_count(const std::string& text, int& out); // a whole number >= 1
		[[nodiscard]] static bool parse_pair(const std::string& text, char separator, int& first, int& second);
		[[nodiscard]] static std::filesystem::path default_asset_root();
		[[nodiscard]] static std::string_view build_configuration();
		[[nodiscard]] static double elapsed_ms(clock_type::time_point from, clock_type::time_point to);
		static void report(std::string_view label, const sample_set& set);
	};
} // namespace hb::tools
