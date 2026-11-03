// grass_timing - measures the grass blades' chunk bake (HB-0742) in ANY configuration (Debug figures mislead).

#include "grass_timing.h"

#include "client/grass_bake.h"
#include "client/grass_tiles.h"
#include "client/worker_pool.h"

#include "shared/game/map_file.h"
#include "shared/util/log.h"
#include "tools/common/map_lookup.h"

#include <hba/archive.h>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cmath>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <latch>
#include <memory>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace hb::tools
{
	int grass_timing::run(const std::vector<std::string>& arguments)
	{
		options opts;
		if (!parse_options(arguments, opts))
		{
			return exit_bad_arguments;
		}
		const std::optional<std::filesystem::path> found_map = find_map_file(opts.asset_root / "data" / "maps", opts.map_name);
		if (!found_map.has_value())
		{
			return exit_missing_data;
		}
		const std::filesystem::path& map_path = *found_map;
		const std::filesystem::path archive_path = opts.asset_root / "data" / general_archive;
		hb::log::info("grass_timing - {} build, map {}, view {}x{}, {} bake pass(es)", build_configuration(), opts.map_name,
		              opts.view_width, opts.view_height, opts.repeats);
		if (!std::filesystem::exists(map_path) || !std::filesystem::exists(archive_path))
		{
			hb::log::error("map or archive not found under {} - pass --asset-root <path to bin/client>",
			               opts.asset_root.string());
			return exit_missing_data;
		}

		// the same table and map the client loads
		const hb::hba::archive general = hb::hba::archive::mount(archive_path);
		// the shipped table, or the painter's export straight from disk (a look judged before it is packed)
		std::vector<std::uint8_t> table_bytes;
		if (opts.table_file.empty())
		{
			table_bytes = general.materialize(client::grass_tiles::data_entry);
		}
		else
		{
			std::ifstream file(opts.table_file, std::ios::binary);
			table_bytes.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
			if (table_bytes.empty())
			{
				hb::log::error("no grass table at {}", opts.table_file.string());
				return exit_missing_data;
			}
		}
		client::grass_tiles table;
		if (!table.load(table_bytes))
		{
			return exit_missing_data;
		}
		const hb::shared::game::map_data map = hb::shared::game::load_map(map_path);
		hb::log::info("{} ({} bytes): {} grass tiles, {} pass(es); map {} x {} tiles",
		              opts.table_file.empty() ? std::string(client::grass_tiles::data_entry) : opts.table_file.string(),
		              table_bytes.size(), table.tile_count(), table.look().passes.size(), map.width, map.height);
		if (opts.at_x != no_position && (opts.at_x < 0 || opts.at_y < 0 || opts.at_x >= map.width || opts.at_y >= map.height))
		{
			hb::log::error("--at {},{} is off the {} x {} map", opts.at_x, opts.at_y, map.width, map.height);
			return exit_bad_arguments;
		}

		// the view: the asked centre, else the one over the most grass tiles (scanned a chunk apart)
		constexpr int tile = client::grass_bake::tile_px;
		const int view_tiles_x = opts.view_width / tile;
		const int view_tiles_y = opts.view_height / tile;
		if (opts.at_x == no_position)
		{
			int best = -1;
			for (int cy = view_tiles_y / 2; cy < map.height - view_tiles_y / 2; cy += client::grass_bake::chunk_tiles)
			{
				for (int cx = view_tiles_x / 2; cx < map.width - view_tiles_x / 2; cx += client::grass_bake::chunk_tiles)
				{
					int count = 0;
					for (int y = cy - view_tiles_y / 2; y < cy + view_tiles_y / 2; ++y)
					{
						for (int x = cx - view_tiles_x / 2; x < cx + view_tiles_x / 2; ++x)
						{
							count += table.grows(map.tile_id[map.index(x, y)]) ? 1 : 0;
						}
					}
					if (count > best)
					{
						best = count;
						opts.at_x = cx;
						opts.at_y = cy;
					}
				}
			}
		}
		const int origin_x = opts.view_width / 2 - (opts.at_x * tile + tile / 2);
		const int origin_y = opts.view_height / 2 - (opts.at_y * tile + tile / 2);
		// the tiles whose blades can reach the view, as the client's runs take them (grass_field::build_runs)
		const auto tile_of = [](int world_px)
		{ return static_cast<int>(std::floor(static_cast<double>(world_px) / client::grass_bake::tile_px)); };
		const int tiles_left = std::max(tile_of(-origin_x - client::grass_bake::reach_side_px), 0);
		const int tiles_right = std::min(tile_of(opts.view_width - origin_x + client::grass_bake::reach_side_px), map.width - 1);
		const int tiles_top = std::max(tile_of(-origin_y - client::grass_bake::reach_down_px), 0);
		const int tiles_bottom =
			std::min(tile_of(opts.view_height - origin_y + client::grass_bake::reach_up_px), map.height - 1);
		int grass_in_view = 0;
		for (int y = tiles_top; y <= tiles_bottom; ++y)
		{
			for (int x = tiles_left; x <= tiles_right; ++x)
			{
				grass_in_view += table.grows(map.tile_id[map.index(x, y)]) ? 1 : 0;
			}
		}
		hb::log::info("view centred on tile {},{}: tiles {}..{} x {}..{}, {} of them grow grass", opts.at_x, opts.at_y,
		              tiles_left, tiles_right, tiles_top, tiles_bottom, grass_in_view);

		// the chunk bake, every chunk under the view, as the client's workers run it (one at a time here)
		constexpr int chunk_tiles = client::grass_bake::chunk_tiles;
		const int first_cx = tiles_left / chunk_tiles;
		const int last_cx = tiles_right / chunk_tiles;
		const int first_cy = tiles_top / chunk_tiles;
		const int last_cy = tiles_bottom / chunk_tiles;
		const std::int64_t seed = client::grass_bake::map_seed_of(opts.map_name);
		client::grass_bake::look scaled = table.look(); // bakes always take the authored look (HB-0745)
		for (client::grass_bake::pass_params& pass : scaled.passes)
		{
			if (opts.bald_size != look_as_authored)
			{
				pass.bald_size = opts.bald_size;
				pass.bald_connected = true;
			}
			if (opts.bald_coverage != look_as_authored)
			{
				pass.bald_coverage = opts.bald_coverage;
			}
			hb::log::info("  pass: clumps {}, bald coverage {:.2f} size {:.0f} {}", pass.clumps, pass.bald_coverage,
			              pass.bald_size, pass.bald_connected ? "connected" : "noise");
		}
		// the footprint walls the client's connected bake reads (grass_field::reset)
		std::vector<std::uint8_t> walls;
		if (client::grass_bake::bald_halo_of(scaled).x_px > 0)
		{
			walls = table.walls_for(opts.map_name, map.width, map.height);
		}
		struct chunk_job
		{
			int cx = 0;
			int cy = 0;
			double ms = 0.0;
			std::size_t blades = 0;
			std::uint64_t print = 0;
		};
		std::vector<chunk_job> jobs;
		for (int cy = first_cy; cy <= last_cy; ++cy)
		{
			for (int cx = first_cx; cx <= last_cx; ++cx)
			{
				jobs.push_back(chunk_job{cx, cy});
			}
		}
		const auto bake_one = [&](chunk_job& job)
		{
			const auto t0 = clock_type::now();
			const client::grass_bake::bake_input input = table.bake_input_for(
				job.cx, job.cy, table.window_for(job.cx, job.cy, map.tile_id, map.width, map.height, scaled, walls), seed,
				scaled);
			const client::grass_bake::bake_output output = client::grass_bake::bake(input);
			job.ms = elapsed_ms(t0, clock_type::now());
			job.blades = output.blades.size();
			if (!opts.dump_file.empty())
			{
				job.print = fingerprint(output); // only when asked: it costs a share of a bake, inside the timed view fill
			}
		};
		sample_set chunk_ms;
		sample_set view_bake_ms;
		std::size_t blades_baked = 0;
		std::unique_ptr<client::worker_pool> pool;
		if (opts.workers != serial_workers)
		{
			pool = std::make_unique<client::worker_pool>(static_cast<std::size_t>(opts.workers));
		}
		for (int pass = 0; pass < opts.repeats; ++pass)
		{
			const auto view_start = clock_type::now();
			if (pool == nullptr)
			{
				for (chunk_job& job : jobs)
				{
					bake_one(job);
				}
			}
			else
			{
				// as the client's workers take them: every chunk queued at once, the view done when the last one is
				std::latch done(static_cast<std::ptrdiff_t>(jobs.size()));
				std::atomic<int> failed{0};
				for (chunk_job& job : jobs)
				{
					pool->submit([&bake_one, &job, &done, &failed]()
					             {
						             // counted down whatever happens, so a failed bake never hangs the wait
						             try
						             {
							             bake_one(job);
						             }
						             catch (const std::exception& error)
						             {
							             hb::log::error("chunk {},{} failed to bake: {}", job.cx, job.cy, error.what());
							             ++failed;
						             }
						             done.count_down();
					             });
				}
				done.wait();
				if (failed.load() > 0)
				{
					return exit_crashed;
				}
			}
			view_bake_ms.add(elapsed_ms(view_start, clock_type::now()));
			blades_baked = 0;
			for (const chunk_job& job : jobs)
			{
				blades_baked += job.blades;
				if (pass > 0)
				{
					chunk_ms.add(job.ms);
				}
			}
			if (pass == 0 && !opts.dump_file.empty())
			{
				std::ofstream dump(opts.dump_file, std::ios::binary | std::ios::trunc);
				for (const chunk_job& job : jobs)
				{
					dump << job.cx << ' ' << job.cy << ' ' << job.blades << ' ' << std::hex << job.print << std::dec << '\n';
				}
			}
		}

		if (opts.hold_ms > 0)
		{
			// the workers (and what each keeps between bakes) stay alive, for a memory reading from outside
			hb::log::info("holding the workers {} ms", opts.hold_ms);
			std::this_thread::sleep_for(std::chrono::milliseconds(opts.hold_ms));
		}
		hb::log::info("");
		hb::log::info("{} build, {}:", build_configuration(),
		              pool == nullptr ? std::string("one chunk at a time") : std::format("{} worker(s)", opts.workers));
		hb::log::info("  bake: {} chunk(s) under the view, {} blades", jobs.size(), blades_baked);
		report("bake, one chunk", chunk_ms);
		report(pool == nullptr ? "bake, the whole view" : "view filled (wall)", view_bake_ms);
		// HB-0745: the per-frame sway, press and layout moved to the GPU (grass_compute.hlsl); its cost is measured in
		// the client (the bridge's grass read-out and the frame timing), not here
		hb::log::info("  (the per-frame blades run on the GPU since HB-0745: measured in the client, not here)");
		return 0;
	}

	bool grass_timing::parse_pair(const std::string& text, char separator, int& first, int& second)
	{
		const std::size_t split = text.find(separator);
		if (split == std::string::npos)
		{
			return false;
		}
		const auto a = std::from_chars(text.data(), text.data() + split, first);
		const auto b = std::from_chars(text.data() + split + 1, text.data() + text.size(), second);
		return a.ec == std::errc{} && b.ec == std::errc{};
	}

	bool grass_timing::parse_count(const std::string& text, int& out)
	{
		int value = 0;
		const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
		if (parsed.ec != std::errc{} || value < 1)
		{
			return false;
		}
		out = value;
		return true;
	}

	bool grass_timing::parse_share(const std::string& text, double& out)
	{
		double value = 0.0;
		const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
		if (parsed.ec != std::errc{} || value < 0.0)
		{
			return false;
		}
		out = value;
		return true;
	}

	void grass_timing::fnv_bytes(std::uint64_t& state, const void* data, std::size_t size)
	{
		const auto* bytes = static_cast<const std::uint8_t*>(data);
		for (std::size_t i = 0; i < size; ++i)
		{
			state = (state ^ bytes[i]) * fnv_prime;
		}
	}

	std::uint64_t grass_timing::fingerprint(const client::grass_bake::bake_output& output)
	{
		std::uint64_t state = fnv_offset;
		const auto add = [&state](const auto& value) { fnv_bytes(state, &value, sizeof(value)); };
		for (const client::grass_bake::blade& made : output.blades)
		{
			add(made.x);
			add(made.y);
			add(made.height);
			add(made.lean);
			add(made.phase);
			add(made.sway);
			add(made.gust_gain);
			add(made.flicker);
			add(made.shade);
			add(made.wave);
			add(made.gust);
			add(made.thin);
			add(made.keep);
			add(made.patch);
		}
		fnv_bytes(state, output.cell_start.data(), output.cell_start.size() * sizeof(output.cell_start[0]));
		add(output.tint.size());
		fnv_bytes(state, output.tint.data(), output.tint.size());
		return state;
	}

	bool grass_timing::parse_options(const std::vector<std::string>& arguments, options& out)
	{
		for (std::size_t index = 0; index < arguments.size(); ++index)
		{
			const std::string& arg = arguments[index];
			const bool has_value = (index + 1) < arguments.size();
			bool good = has_value;
			if (arg == "--asset-root" && has_value)
			{
				out.asset_root = arguments[++index];
			}
			else if (arg == "--table" && has_value)
			{
				out.table_file = arguments[++index];
			}
			else if (arg == "--map" && has_value)
			{
				out.map_name = arguments[++index];
			}
			else if (arg == "--at" && has_value)
			{
				good = parse_pair(arguments[++index], ',', out.at_x, out.at_y);
			}
			else if (arg == "--view" && has_value)
			{
				good = parse_pair(arguments[++index], 'x', out.view_width, out.view_height);
			}
			else if (arg == "--repeat" && has_value)
			{
				good = parse_count(arguments[++index], out.repeats);
			}
			else if (arg == "--workers" && has_value)
			{
				good = parse_count(arguments[++index], out.workers);
			}
			else if (arg == "--bald-size" && has_value)
			{
				good = parse_share(arguments[++index], out.bald_size);
			}
			else if (arg == "--bald-coverage" && has_value)
			{
				good = parse_share(arguments[++index], out.bald_coverage);
			}
			else if (arg == "--dump" && has_value)
			{
				out.dump_file = arguments[++index];
			}
			else if (arg == "--hold-ms" && has_value)
			{
				good = parse_count(arguments[++index], out.hold_ms);
			}
			else
			{
				good = false;
			}
			if (!good)
			{
				hb::log::error("unknown or malformed argument: {}", arg);
				return false;
			}
		}
		if (out.asset_root.empty())
		{
			out.asset_root = default_asset_root();
		}
		return out.view_width > 0 && out.view_height > 0;
	}

	// bin/client is where the deployed runtime lives; walk up from the working directory to find it
	std::filesystem::path grass_timing::default_asset_root()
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

	// printed rather than assumed: the whole point of the tool is that it matters
	std::string_view grass_timing::build_configuration()
	{
#ifdef _DEBUG
		return "Debug";
#else
		return "Release";
#endif
	}

	double grass_timing::elapsed_ms(clock_type::time_point from, clock_type::time_point to)
	{
		return std::chrono::duration<double, std::milli>(to - from).count();
	}

	void grass_timing::report(std::string_view label, const sample_set& set)
	{
		hb::log::info("  {:<22} first {:8.3f} ms   warm median {:8.3f} ms   warm min {:8.3f} ms   warm p95 {:8.3f} ms",
		              label, set.first(), set.warm_median(), set.warm_min(), set.warm_p95());
	}

	void grass_timing::sample_set::add(double value)
	{
		samples_ms.push_back(value);
	}

	double grass_timing::sample_set::first() const
	{
		return samples_ms.empty() ? 0.0 : samples_ms.front();
	}

	double grass_timing::sample_set::warm_median() const
	{
		if (samples_ms.size() < min_samples_for_warm)
		{
			return first();
		}
		std::vector<double> warm(samples_ms.begin() + 1, samples_ms.end());
		std::ranges::sort(warm);
		return warm[warm.size() / median_divisor];
	}

	double grass_timing::sample_set::warm_min() const
	{
		if (samples_ms.size() < min_samples_for_warm)
		{
			return first();
		}
		const std::vector<double> warm(samples_ms.begin() + 1, samples_ms.end());
		return *std::ranges::min_element(warm);
	}

	double grass_timing::sample_set::warm_p95() const
	{
		if (samples_ms.size() < min_samples_for_warm)
		{
			return first();
		}
		std::vector<double> warm(samples_ms.begin() + 1, samples_ms.end());
		std::ranges::sort(warm);
		const auto at = static_cast<std::size_t>(std::floor(p95_share * static_cast<double>(warm.size() - 1)));
		return warm[at];
	}
} // namespace hb::tools

int main(int argc, char** argv)
{
	hb::log::initialize("grass_timing", hb::shared::component::client);
	try
	{
		std::vector<std::string> arguments;
		for (int index = 1; index < argc; ++index)
		{
			arguments.emplace_back(argv[index]);
		}
		return hb::tools::grass_timing::run(arguments);
	}
	catch (const std::exception& error)
	{
		hb::log::report_crash(error.what());
		return hb::tools::grass_timing::exit_crashed;
	}
}
