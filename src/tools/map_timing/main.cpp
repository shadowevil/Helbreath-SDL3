// map_timing - measures where map-load time actually goes, in ANY configuration (Debug figures mislead).

#include "map_timing.h"

#include "shared/game/map_file.h"
#include "shared/util/log.h"
#include "tools/common/map_lookup.h"

#include <hba/archive.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace hb::tools
{
	int map_timing::run(const std::vector<std::string>& arguments)
	{
		options opts;
		if (!parse_options(arguments, opts))
		{
			return exit_bad_arguments;
		}

		const std::optional<std::filesystem::path> found_map = find_map_file(opts.asset_root / "data" / "maps", opts.map_name);
		if (!found_map.has_value())
		{
			return exit_missing_map;
		}
		const std::filesystem::path& map_path = *found_map;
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

		measurements results;
		for (int pass = 0; pass < opts.repeats; ++pass)
		{
			measure_pass(opts, map_path, archive_path, pass, results);
		}
		report_results(opts, results);
		return 0;
	}

	bool map_timing::parse_options(const std::vector<std::string>& arguments, options& out)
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
				out.map_name = arguments[++index];
			}
			else if (arg == "--archive" && has_value)
			{
				out.archive_name = arguments[++index];
			}
			else if (arg == "--entry" && has_value)
			{
				out.entry_path = arguments[++index];
				out.split_group = false;
			}
			else if (arg == "--split-group" && has_value)
			{
				out.entry_path = arguments[++index];
				out.split_group = true;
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

	// bin/client is where the deployed runtime lives, and the tool is built into build/bin/x64/<config>,
	// so walk up to the repo root and across. An explicit --asset-root overrides this entirely.
	std::filesystem::path map_timing::default_asset_root()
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

	// The configuration this binary was compiled as. The whole point of the tool is that this matters,
	// so it is printed rather than left for the reader to assume.
	std::string_view map_timing::build_configuration()
	{
#ifdef _DEBUG
		return "Debug";
#else
		return "Release";
#endif
	}

	void map_timing::measure_pass(const options& opts, const std::filesystem::path& map_path,
	                              const std::filesystem::path& archive_path, int pass, measurements& out)
	{
		// 1. raw file read, to separate disk cost from parse cost
		{
			const auto t0 = clock_type::now();
			std::ifstream file(map_path, std::ios::binary);
			std::vector<char> bytes((std::istreambuf_iterator<char>(file)),
			                        std::istreambuf_iterator<char>());
			const auto t1 = clock_type::now();
			out.map_bytes = bytes.size();
			out.raw_read.add(elapsed_ms(t0, t1));
		}

		// 2. the real thing the client calls
		{
			const auto t0 = clock_type::now();
			const hb::shared::game::map_data data = hb::shared::game::load_map(map_path);
			const auto t1 = clock_type::now();
			out.map_parse.add(elapsed_ms(t0, t1));
			if (pass == 0)
			{
				hb::log::info("map parsed: {} x {} tiles", data.width, data.height);
			}
		}

		// 3. mounting the archive - directory only, no bulk data
		const auto t0 = clock_type::now();
		const hb::hba::archive mounted = hb::hba::archive::mount(archive_path);
		const auto t1 = clock_type::now();
		out.archive_mount.add(elapsed_ms(t0, t1));

		// 4. materialize EVERY entry under the prefix (disk read + zstd decompress): what tile_sheet_set costs,
		//    and the phase a Debug build misreports most, because decompression is all optimizer.
		const std::vector<std::string> group = opts.split_group ? collect_split_group(mounted, opts.entry_path)
		                                                        : collect_group(mounted, opts.entry_path);
		out.entry_count = group.size();
		if (pass == 0)
		{
			hb::log::info("{} '{}' covers {} entr(y/ies) of {} in the archive",
			              opts.split_group ? "split group" : "prefix", opts.entry_path, group.size(), mounted.size());
			if (group.empty())
			{
				hb::log::warning("'{}' matches 0 of {} entries - nothing will be decoded, so the materialize figures "
				                 "below are NOT a measurement",
				                 opts.entry_path, mounted.size());
				log_archive_listing(mounted);
			}
		}
		const auto t2 = clock_type::now();
		std::uint64_t decoded = 0;
		for (const std::string& entry_path : group)
		{
			decoded += mounted.materialize(entry_path).size();
		}
		const auto t3 = clock_type::now();
		out.entry_bytes = decoded;
		out.entry_decode.add(elapsed_ms(t2, t3));
	}

	// A folder, not one path: materializing the folder name itself returns nothing, so every entry under it
	// is collected - the mistake that once made this measurement read as free.
	std::vector<std::string> map_timing::collect_group(const hb::hba::archive& mounted, const std::string& prefix)
	{
		std::vector<std::string> group;
		for (const hb::hba::entry* item : mounted.entries())
		{
			if (item == nullptr)
			{
				continue;
			}
			const bool exact = item->path == prefix;
			const bool below = item->path.starts_with(prefix)
			                   && item->path.size() > prefix.size()
			                   && item->path[prefix.size()] == '/';
			if (exact || below)
			{
				group.push_back(item->path);
			}
		}
		return group;
	}

	// The client's split-group read: "<base>1", "<base>2", ... until the first missing number, or the plain
	// folder when there is no "<base>1" (a bare prefix match on the base finds none of them).
	std::vector<std::string> map_timing::collect_split_group(const hb::hba::archive& mounted, const std::string& base)
	{
		std::vector<std::string> group;
		for (int part = first_split_part;; ++part)
		{
			const std::vector<std::string> part_entries = collect_group(mounted, base + std::to_string(part));
			if (part_entries.empty())
			{
				break;
			}
			group.insert(group.end(), part_entries.begin(), part_entries.end());
		}
		return group.empty() ? collect_group(mounted, base) : group;
	}

	// A tool that reports "nothing matched" and stops is a tool that wastes a cycle. Say what IS in the
	// archive so the right prefix is one read away.
	void map_timing::log_archive_listing(const hb::hba::archive& mounted)
	{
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

	double map_timing::elapsed_ms(clock_type::time_point from, clock_type::time_point to)
	{
		return std::chrono::duration<double, std::milli>(to - from).count();
	}

	void map_timing::report_results(const options& opts, const measurements& results)
	{
		const double total_warm = results.map_parse.warm_median() + results.archive_mount.warm_median()
		                          + results.entry_decode.warm_median();

		hb::log::info("");
		hb::log::info("phase timings ({} build):", build_configuration());
		report_phase("raw .map file read", results.raw_read, total_warm);
		report_phase("load_map (read+parse)", results.map_parse, total_warm);
		report_phase("hba mount (directory)", results.archive_mount, total_warm);
		report_phase("materialize whole group", results.entry_decode, total_warm);
		hb::log::info("");
		if (results.entry_count == 0)
		{
			hb::log::warning("map bytes {} , but '{}' matched 0 entries: NOTHING was decoded, ignore the materialize line",
			                 results.map_bytes, opts.entry_path);
		}
		else
		{
			hb::log::info("map bytes {} , '{}' decoded {} entries to {} bytes", results.map_bytes, opts.entry_path,
			              results.entry_count, results.entry_bytes);
		}
		hb::log::info("warm total of the measured phases: {:.1f} ms", total_warm);
		hb::log::info("");
		hb::log::info("NOTE: sheet decode is LAZY as of the lazy-decode change, so the client materializes");
		hb::log::info("only the sheets a map's tile_ids resolve to, inside its atlas-build span. The figure");
		hb::log::info("above is the WHOLE group - the worst case, and what the client used to pay every load.");
		hb::log::info("Divide by the fraction of sheets a map actually uses for its real cost.");
	}

	void map_timing::report_phase(std::string_view label, const sample_set& set, double total_warm)
	{
		const double warm = set.warm_median();
		const double share = total_warm > 0.0 ? (warm / total_warm) * percent_scale : 0.0;
		hb::log::info("  {:<26} first {:8.1f} ms   warm median {:8.1f} ms   warm min {:8.1f} ms   {:5.1f}% of warm total",
		              label, set.first(), warm, set.warm_min(), share);
	}

	void map_timing::sample_set::add(double value)
	{
		samples_ms.push_back(value);
	}

	double map_timing::sample_set::first() const
	{
		return samples_ms.empty() ? 0.0 : samples_ms.front();
	}

	double map_timing::sample_set::warm_median() const
	{
		if (samples_ms.size() < min_samples_for_warm)
		{
			return first();
		}
		std::vector<double> warm(samples_ms.begin() + 1, samples_ms.end());
		std::ranges::sort(warm);
		return warm[warm.size() / median_divisor];
	}

	double map_timing::sample_set::warm_min() const
	{
		if (samples_ms.size() < min_samples_for_warm)
		{
			return first();
		}
		const std::vector<double> warm(samples_ms.begin() + 1, samples_ms.end());
		return *std::ranges::min_element(warm);
	}
} // namespace hb::tools

int main(int argc, char** argv)
{
	hb::log::initialize("map_timing", hb::shared::component::client);
	try
	{
		std::vector<std::string> arguments;
		for (int index = 1; index < argc; ++index)
		{
			arguments.emplace_back(argv[index]);
		}
		return hb::tools::map_timing::run(arguments);
	}
	catch (const std::exception& error)
	{
		hb::log::report_crash(error.what());
		return 1;
	}
}
