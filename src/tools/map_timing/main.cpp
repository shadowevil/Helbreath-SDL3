// map_timing - measures where map-load time actually goes, in ANY configuration.
//
// Why this exists. The client instruments its own map load, but that instrumentation is
// DEF_CLAUDE_TESTING-gated, so it VANISHES in the Release build - which is the only build whose
// numbers matter. A Debug measurement of decompression work is close to meaningless: the effect
// lightmap bake measured 2329 ms in Debug and 293 ms in Release, an 8x difference, so a Debug
// figure can send an optimization effort after a phantom.
//
// It also splits a conflation. The client logs one number as "read+pak", but that span covers TWO
// unrelated things: reading and parsing the loose .map file, and decoding the tile sheets out of
// tiles.hba. Those have completely different fixes, so a single number cannot say which to fix.
// This tool times them apart.
//
// What it cannot cover: tile_sheet_set and the GPU atlas build are client types, and a tools
// project links shared, not client. So this measures the two archive/file phases; the client's own
// split timing covers the rest.
//
// Usage (run from anywhere; defaults resolve against the bin/client runtime):
//   map_timing [--asset-root <path>] [--map <name>] [--repeat N] [--archive <name>] [--entry <path>]

#include "shared/game/map_file.h"
#include "shared/util/log.h"

#include <hba/archive.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace
{

	// Enough repeats to separate a cold first read from the warm steady state, without making a run
	// tedious. The first sample is reported separately for exactly that reason.
	constexpr int default_repeats = 5;

	// The map the town spawn uses - the one every login pays for.
	constexpr const char* default_map = "default";

	// The tile sheets a map load decodes, and the archive holding them.
	constexpr const char* default_archive = "tiles.hba";
	constexpr const char* default_entry = "sprites/tiles";

	// How many entry paths to list when a prefix matches nothing - enough to spot the right one.
	constexpr int max_listed_entries = 40;

	struct sample_set
	{
		std::vector<double> samples_ms;

		void add(double value)
		{
			samples_ms.push_back(value);
		}

		[[nodiscard]] double first() const
		{
			return samples_ms.empty() ? 0.0 : samples_ms.front();
		}

		// The warm figure: everything after the first sample, which paid for the cold file cache.
		[[nodiscard]] double warm_median() const
		{
			if (samples_ms.size() < 2)
			{
				return first();
			}
			std::vector<double> warm(samples_ms.begin() + 1, samples_ms.end());
			std::ranges::sort(warm);
			return warm[warm.size() / 2];
		}

		[[nodiscard]] double warm_min() const
		{
			if (samples_ms.size() < 2)
			{
				return first();
			}
			const std::vector<double> warm(samples_ms.begin() + 1, samples_ms.end());
			return *std::ranges::min_element(warm);
		}
	};

	using clock_type = std::chrono::steady_clock;

	[[nodiscard]] double elapsed_ms(clock_type::time_point from, clock_type::time_point to)
	{
		return std::chrono::duration<double, std::milli>(to - from).count();
	}

	// The configuration this binary was compiled as. The whole point of the tool is that this matters,
	// so it is printed rather than left for the reader to assume.
	[[nodiscard]] const char* build_configuration()
	{
#ifdef _DEBUG
		return "Debug";
#else
		return "Release";
#endif
	}

	struct options
	{
		std::filesystem::path asset_root;
		std::string map_name = default_map;
		std::string archive_name = default_archive;
		std::string entry_path = default_entry;
		int repeats = default_repeats;
	};

	// bin/client is where the deployed runtime lives, and the tool is built into build/bin/x64/<config>,
	// so walk up to the repo root and across. An explicit --asset-root overrides this entirely.
	[[nodiscard]] std::filesystem::path default_asset_root()
	{
		std::filesystem::path here = std::filesystem::current_path();
		for (int depth = 0; depth < 6; ++depth)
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

	[[nodiscard]] bool parse_options(int argc, char** argv, options& out)
	{
		for (int i = 1; i < argc; ++i)
		{
			const std::string arg = argv[i];
			const bool has_value = (i + 1) < argc;
			if (arg == "--asset-root" && has_value)
			{
				out.asset_root = argv[++i];
			}
			else if (arg == "--map" && has_value)
			{
				out.map_name = argv[++i];
			}
			else if (arg == "--archive" && has_value)
			{
				out.archive_name = argv[++i];
			}
			else if (arg == "--entry" && has_value)
			{
				out.entry_path = argv[++i];
			}
			else if (arg == "--repeat" && has_value)
			{
				out.repeats = std::max(1, std::atoi(argv[++i]));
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

	void report(const char* label, const sample_set& set, double total_warm)
	{
		const double warm = set.warm_median();
		const double share = total_warm > 0.0 ? (warm / total_warm) * 100.0 : 0.0;
		hb::log::info("  {:<26} first {:8.1f} ms   warm median {:8.1f} ms   warm min {:8.1f} ms   {:5.1f}% of warm total",
		              label, set.first(), warm, set.warm_min(), share);
	}

} // namespace

int main(int argc, char** argv)
{
	hb::log::initialize("map_timing", hb::shared::component::client);
	try
	{
		options opts;
		if (!parse_options(argc, argv, opts))
		{
			return 2;
		}

		const std::filesystem::path map_path =
			opts.asset_root / "data" / "maps" / (opts.map_name + ".map");
		const std::filesystem::path archive_path = opts.asset_root / "data" / opts.archive_name;

		hb::log::info("map_timing - {} build, {} repeat(s)", build_configuration(), opts.repeats);
		hb::log::info("asset root: {}", opts.asset_root.string());

		if (!std::filesystem::exists(map_path))
		{
			hb::log::error("map not found: {}", map_path.string());
			hb::log::error("pass --asset-root <path to bin/client> if the default guess was wrong");
			return 1;
		}
		if (!std::filesystem::exists(archive_path))
		{
			hb::log::error("archive not found: {}", archive_path.string());
			return 1;
		}

		hb::log::info("map file:   {} ({} bytes)", map_path.string(),
		              std::filesystem::file_size(map_path));
		hb::log::info("archive:    {} ({} bytes)", archive_path.string(),
		              std::filesystem::file_size(archive_path));

		sample_set raw_read;      // the bytes off disk, nothing more
		sample_set map_parse;     // load_map: read + parse into map_data
		sample_set archive_mount; // hba mount: directory/trailer only
		sample_set entry_decode;  // materialize: read + decompress every entry under the prefix

		std::uint64_t map_bytes = 0;
		std::uint64_t entry_bytes = 0;

		for (int pass = 0; pass < opts.repeats; ++pass)
		{
			// 1. raw file read, to separate disk cost from parse cost
			{
				const auto t0 = clock_type::now();
				std::ifstream file(map_path, std::ios::binary);
				std::vector<char> bytes((std::istreambuf_iterator<char>(file)),
				                        std::istreambuf_iterator<char>());
				const auto t1 = clock_type::now();
				map_bytes = bytes.size();
				raw_read.add(elapsed_ms(t0, t1));
			}

			// 2. the real thing the client calls
			{
				const auto t0 = clock_type::now();
				const hb::shared::game::map_data data = hb::shared::game::load_map(map_path);
				const auto t1 = clock_type::now();
				map_parse.add(elapsed_ms(t0, t1));
				if (pass == 0)
				{
					hb::log::info("map parsed: {} x {} tiles", data.width, data.height);
				}
			}

			// 3. mounting the archive - directory only, no bulk data
			{
				const auto t0 = clock_type::now();
				const hb::hba::archive mounted = hb::hba::archive::mount(archive_path);
				const auto t1 = clock_type::now();
				archive_mount.add(elapsed_ms(t0, t1));

				// 4. materialize EVERY entry under the prefix: disk read + zstd decompress for the
				//    whole group. This is what tile_sheet_set costs, and the phase a Debug build
				//    misreports most badly, because decompression is all optimizer.
				//
				//    A prefix, not one path: "sprites/tiles" is a virtual FOLDER holding the split
				//    sheets, so materializing the prefix itself returns nothing - which is exactly
				//    the mistake that made this measurement read as free the first time.
				std::vector<std::string> group;
				for (const hb::hba::entry* item : mounted.entries())
				{
					if (item == nullptr)
					{
						continue;
					}
					const bool exact = item->path == opts.entry_path;
					const bool below = item->path.starts_with(opts.entry_path)
					                   && item->path.size() > opts.entry_path.size()
					                   && item->path[opts.entry_path.size()] == '/';
					if (exact || below)
					{
						group.push_back(item->path);
					}
				}
				if (pass == 0)
				{
					hb::log::info("prefix '{}' covers {} entr(y/ies) of {} in the archive",
					              opts.entry_path, group.size(), mounted.size());
					if (group.empty())
					{
						// A tool that reports "nothing matched" and stops is a tool that wastes a
						// cycle. Say what IS in the archive so the right prefix is one read away.
						hb::log::warning("nothing under that prefix - the archive holds:");
						int shown = 0;
						for (const hb::hba::entry* item : mounted.entries())
						{
							if (item == nullptr)
							{
								continue;
							}
							hb::log::warning("    {} ({} bytes stored)", item->path, item->stored_size);
							if (++shown >= max_listed_entries)
							{
								hb::log::warning("    ... and {} more", mounted.size() - shown);
								break;
							}
						}
					}
				}
				const auto t2 = clock_type::now();
				std::uint64_t decoded = 0;
				for (const std::string& entry_path : group)
				{
					decoded += mounted.materialize(entry_path).size();
				}
				const auto t3 = clock_type::now();
				entry_bytes = decoded;
				entry_decode.add(elapsed_ms(t2, t3));
			}
		}

		const double total_warm = map_parse.warm_median() + archive_mount.warm_median()
		                          + entry_decode.warm_median();

		hb::log::info("");
		hb::log::info("phase timings ({} build):", build_configuration());
		report("raw .map file read", raw_read, total_warm);
		report("load_map (read+parse)", map_parse, total_warm);
		report("hba mount (directory)", archive_mount, total_warm);
		report("materialize whole group", entry_decode, total_warm);
		hb::log::info("");
		hb::log::info("map bytes {} , prefix '{}' decoded to {} bytes", map_bytes, opts.entry_path,
		              entry_bytes);
		hb::log::info("warm total of the measured phases: {:.1f} ms", total_warm);
		hb::log::info("");
		hb::log::info("NOTE: sheet decode is LAZY as of the lazy-decode change, so the client materializes");
		hb::log::info("only the sheets a map's tile_ids resolve to, inside its atlas-build span. The figure");
		hb::log::info("above is the WHOLE group - the worst case, and what the client used to pay every load.");
		hb::log::info("Divide by the fraction of sheets a map actually uses for its real cost.");
		return 0;
	}
	catch (const std::exception& error)
	{
		hb::log::report_crash(error.what());
		return 1;
	}
}
