#include "grass_field.h"

#include "frame_timing.h" // HB-0818: the frame's grass work, under DEF_CLAUDE_TESTING
#include "grass_tiles.h"

#include "shared/game/map_file.h"
#include "shared/util/log.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <exception>
#include <limits>
#include <numbers>
#include <optional>
#include <utility>

namespace hb::client
{
	namespace
	{
		// report only what costs this much (CLAUDE.md: runtime bakes report past a named threshold). A chunk bakes on a
		// worker, so its threshold is the delay a player could see before that grass grows, not a frame stall.
		constexpr double chunk_bake_report_ms = 100.0;
		constexpr double map_scan_report_ms = 8.0;
		constexpr double two_pi = 2.0 * std::numbers::pi;
		// the Density and Average height settings are shares
		constexpr float setting_share_min = 0.0f;
		constexpr float setting_share_max = 1.0f;
		// a chunk's centre, in chunk units from its corner: the bake order's distance to the view's centre
		constexpr double chunk_centre_share = 0.5;
		// the view's centre is half its size in from its corner
		constexpr int view_centre_divisor = 2;
		// the prefetch ring is this many chunks round the view (prepare's ring loop and the workers' wanted rect)
		constexpr int ring_chunks = 1;
#ifdef DEF_CLAUDE_TESTING
		// HB-0822: a fill this many chunks short is a map entered or a teleport, never a step onto an unbaked edge
		constexpr std::size_t fill_report_min_chunks = 3;
		constexpr std::size_t median_divisor = 2;

		[[nodiscard]] double median_of(std::vector<double>& values)
		{
			if (values.empty())
			{
				return 0.0;
			}
			std::ranges::sort(values);
			return values[values.size() / median_divisor];
		}

		[[nodiscard]] double most_of(const std::vector<double>& values)
		{
			return values.empty() ? 0.0 : std::ranges::max(values);
		}
#endif

		using clock = std::chrono::steady_clock;

		[[nodiscard]] double ms_since(clock::time_point start)
		{
			return std::chrono::duration<double, std::milli>(clock::now() - start).count();
		}

		[[nodiscard]] int floor_div(int value, int divisor)
		{
			return value >= 0 ? value / divisor : -((-value + divisor - 1) / divisor);
		}

		// a wind clock at `rate` radians a second, wrapped in double so a long session keeps its precision on the GPU
		[[nodiscard]] float clock_phase(double seconds, double rate)
		{
			return static_cast<float>(std::fmod(seconds * rate, two_pi));
		}

#ifdef DEF_CLAUDE_TESTING
		// HB-0818: the microseconds since `start`, noted into the frame it lands on so a spike names it
		void note_us(frame_mark mark, clock::time_point start)
		{
			const auto spent = std::chrono::duration_cast<std::chrono::microseconds>(clock::now() - start);
			frame_timing::get().note(mark, static_cast<std::uint32_t>(spent.count()));
		}
#endif
	}

	void grass_field::clear()
	{
		m_width = 0;
		m_height = 0;
		m_chunks_x = 0;
		m_chunks_y = 0;
		m_tile_id.clear();
		m_chunk_grows.clear();
		m_chunk_grows_scan.clear();
		m_table = nullptr;
		m_map_name.clear();
		m_source = grass_tiles::look_set{};
		m_look = grass_bake::look{};
		m_next_gpu_key = 0;
		m_tile_flags.clear();
		m_bald_walls.clear();
		m_flagged_list.clear();
		m_tile_press_weight.clear();
		m_pressers.clear();
		m_runs.clear();
		m_run_blades = 0;
#ifdef DEF_CLAUDE_TESTING
		m_stats = frame_stats{};
		m_fill = fill_watch{}; // a new map's fill is timed from its own first frame
		m_stale_chunks = 0;
#endif
		m_loaded = false;
		drop_chunks();
	}

	void grass_field::drop_chunks()
	{
		// a chunk whose bake failed grows again: the new bake may well succeed
		m_chunk_grows = m_chunk_grows_scan;
		m_chunks.clear();
		++m_chunk_set_version;
		m_visible.clear();
		m_gpu_stale = true;
		// bakes still running hand back under the old generation and are dropped at upload
		++m_generation;
		m_pending.clear();
		m_uploads.clear();
		{
			const std::scoped_lock lock(m_request_mutex);
			m_requests.clear(); // the workers' jobs for them find nothing and return
		}
		const std::scoped_lock lock(m_finished_mutex);
		m_finished.clear();
	}

	void grass_field::reset(const hb::shared::game::map_data& map, std::string_view map_name, const grass_tiles& table)
	{
		clear();
		m_loaded = true;
		const grass_tiles::look_set* source = &table.look_values();
#ifdef DEF_CLAUDE_TESTING
		if (m_override.has_value())
		{
			source = &*m_override; // HB-0823: the Debug menu's look holds across maps
		}
		m_reset_with_passes = !source->look.passes.empty();
		m_look_waiting = false; // this reset bakes the latest look already
		m_bald_walls_read = false;
		m_stale_chunks = 0;
#endif
		if (!table.is_loaded() || source->look.passes.empty())
		{
			return; // no table (already logged), or every pass off: no grass
		}
		const clock::time_point start = clock::now();
		const int chunks_x = (map.width + chunk_tiles - 1) / chunk_tiles;
		const int chunks_y = (map.height + chunk_tiles - 1) / chunk_tiles;
		std::vector<std::uint8_t> grows(static_cast<std::size_t>(chunks_x) * chunks_y, 0);
		std::size_t grass_tiles_on_map = 0;
		for (int y = 0; y < map.height; ++y)
		{
			for (int x = 0; x < map.width; ++x)
			{
				if (table.grows(map.tile_id[map.index(x, y)]))
				{
					grows[static_cast<std::size_t>(y / chunk_tiles) * chunks_x + x / chunk_tiles] = 1;
					++grass_tiles_on_map;
				}
			}
		}
		const double spent = ms_since(start);
		if (spent >= map_scan_report_ms)
		{
			hb::log::info("grass: map scan {:.1f} ms ({} grass tiles)", spent, grass_tiles_on_map);
		}
		if (grass_tiles_on_map == 0)
		{
			return; // no grass on this map: nothing is kept and the pass never runs
		}
		m_width = map.width;
		m_height = map.height;
		m_tile_id = map.tile_id;
		m_chunks_x = chunks_x;
		m_chunks_y = chunks_y;
		m_chunk_grows_scan = grows;
		m_chunk_grows = std::move(grows);
		m_table = &table;
		m_map_name = std::string(map_name);
		m_map_seed = grass_bake::map_seed_of(map_name);
		m_source = *source;
		m_look = baked_look();
		m_next_gpu_key = chunks_x * chunks_y; // the fresh GPU keys start past every chunk key
		m_shown = m_wanted; // a new map shows the settings as they are, no glide
		m_tile_flags.assign(m_tile_id.size(), 0);
		m_tile_press_weight.assign(m_tile_id.size(), 0);
		// static, as the painter's: what streams in or depletes never moves a patch, so a chunk bakes once
		if (grass_bake::bald_halo_of(m_look).x_px > 0)
		{
			m_bald_walls = table.walls_for(map_name, m_width, m_height);
#ifdef DEF_CLAUDE_TESTING
			m_bald_walls_read = true;
#endif
		}
	}

#ifdef DEF_CLAUDE_TESTING
	void grass_field::set_variation(bool on)
	{
		if (on == m_variation_on)
		{
			return;
		}
		m_variation_on = on;
		if (m_table == nullptr)
		{
			return; // no grass on this map: the next reset takes it
		}
		// each bake copies the look into its job, so the workers never see this change; drop_chunks moves the
		// generation on, so a bake still running under the old look is dropped at upload
		m_look = baked_look();
		m_look_waiting = false; // the look waiting is the one taken here
		drop_chunks();
	}

	bool grass_field::apply_look(const grass_tiles::look_set& chosen, bool rebake)
	{
		m_override = chosen;
		if (!m_loaded)
		{
			return false; // the next reset takes it
		}
		if (chosen.look.passes.empty() == m_reset_with_passes)
		{
			return true; // grass appears or goes: a reset scans the map for it again
		}
		if (m_table == nullptr)
		{
			return false; // no grass on this map
		}
		m_source = chosen;
		// what the draw reads each frame shows now; the High shape and the reach come from m_source at the draw
		m_look.globals.speed = chosen.look.globals.speed;
		m_look.globals.gust = chosen.look.globals.gust;
		m_look.globals.base_dark = chosen.look.globals.base_dark;
		m_look.globals.tip_light = chosen.look.globals.tip_light;
		if (rebake)
		{
			m_look_waiting = true;
		}
		return false;
	}

	void grass_field::commit_look()
	{
		m_look_waiting = false;
		m_since_look_commit = 0.0;
		if (m_table == nullptr)
		{
			return;
		}
		m_look = baked_look();
		if (!m_bald_walls_read && grass_bake::bald_halo_of(m_look).x_px > 0)
		{
			m_bald_walls = m_table->walls_for(m_map_name, m_width, m_height); // a pass turned connected
			m_bald_walls_read = true;
		}
		// the baked chunks stay and draw until their rebake lands; what was queued for the old look is never baked
		++m_look_version;
		m_pending.clear();
		const std::scoped_lock lock(m_request_mutex);
		m_requests.clear();
	}
#endif

	grass_bake::look grass_field::baked_look() const
	{
		grass_bake::look look = m_source.look;
#ifdef DEF_CLAUDE_TESTING
		if (!m_variation_on)
		{
			look.variation = grass_bake::variation_params{};
		}
#endif
		return look;
	}

	int grass_field::next_gpu_key(int key)
	{
		// the look never edited: the chunk key, as the GPU held it before HB-0823
		return m_look_version.load() == 0 ? key : m_next_gpu_key++;
	}

	void grass_field::set_options(const options& chosen)
	{
		m_wanted.density = std::clamp(chosen.density, setting_share_min, setting_share_max);
		m_wanted.height = std::clamp(chosen.height, setting_share_min, setting_share_max);
	}

	void grass_field::ease_options(double frame_seconds)
	{
		// linear, so a slider dragged mid-glide keeps one steady pace
		const auto step = static_cast<float>(frame_seconds / options_ease_seconds);
		const auto toward = [step](float& shown, float wanted)
		{
			shown = shown < wanted ? std::min(shown + step, wanted) : std::max(shown - step, wanted);
		};
		toward(m_shown.density, m_wanted.density);
		toward(m_shown.height, m_wanted.height);
	}

	bool grass_field::grows_at(double world_x, double world_y) const
	{
		if (m_table == nullptr || world_x < 0.0 || world_y < 0.0)
		{
			return false;
		}
		const int tile_x = static_cast<int>(world_x) / tile_px;
		const int tile_y = static_cast<int>(world_y) / tile_px;
		if (tile_x >= m_width || tile_y >= m_height)
		{
			return false;
		}
		return m_table->grows(m_tile_id[static_cast<std::size_t>(tile_y) * m_width + tile_x]);
	}

	void grass_field::begin_standing()
	{
		for (const std::size_t at : m_flagged_list)
		{
			m_tile_flags[at] = 0;
			m_tile_press_weight[at] = 0;
		}
		m_flagged_list.clear();
		m_pressers.clear();
	}

	void grass_field::flag_tile(int tile_x, int tile_y, std::uint8_t flag)
	{
		if (m_width == 0 || tile_x < 0 || tile_y < 0 || tile_x >= m_width || tile_y >= m_height)
		{
			return;
		}
		const std::size_t at = static_cast<std::size_t>(tile_y) * m_width + tile_x;
		if (m_tile_flags[at] == 0)
		{
			m_flagged_list.push_back(at);
		}
		m_tile_flags[at] |= flag;
	}

	void grass_field::block_tile(int tile_x, int tile_y)
	{
		flag_tile(tile_x, tile_y, grass_bake::tile_blocks_roots);
	}

	bool grass_field::blocks_roots(int tile_x, int tile_y) const
	{
		if (m_width == 0 || tile_x < 0 || tile_y < 0 || tile_x >= m_width || tile_y >= m_height)
		{
			return false;
		}
		return (m_tile_flags[static_cast<std::size_t>(tile_y) * m_width + tile_x] & grass_bake::tile_blocks_roots) != 0;
	}

	void grass_field::open_front_row(int tile_x, int tile_y)
	{
		flag_tile(tile_x, tile_y, grass_bake::tile_front_row);
	}

	void grass_field::press_tile(int tile_x, int tile_y, double weight)
	{
		const auto steps = static_cast<std::uint8_t>(std::lround(std::clamp(weight, 0.0, 1.0) * grass_press_weight_steps));
		// a weightless press bends nothing; a tile past the packed coordinates' reach never presses (no map is that big)
		if (steps == 0 || m_width == 0 || tile_x < 0 || tile_y < 0 || tile_x >= m_width || tile_y >= m_height
		    || tile_x >= grass_press_tile_coord_limit || tile_y >= grass_press_tile_coord_limit)
		{
			return;
		}
		flag_tile(tile_x, tile_y, grass_bake::tile_presses);
		std::uint8_t& held = m_tile_press_weight[static_cast<std::size_t>(tile_y) * m_width + tile_x];
		held = std::max(held, steps);
	}

	void grass_field::press_at(const grass_bake::presser& entity)
	{
#ifdef DEF_CLAUDE_TESTING
		if (m_clock_pin.has_value())
		{
			return; // HB-0818: a pinned clock holds the presses too, so wandering bodies never change a capture
		}
#endif
		if (entity.shape != nullptr && entity.strength > 0.0)
		{
			m_pressers.push_back(entity);
		}
	}

	void grass_field::request_bake(int chunk_x, int chunk_y)
	{
		const int key = chunk_y * m_chunks_x + chunk_x;
		if (m_table == nullptr || m_pending.contains(key) || m_pending.size() >= bakes_in_flight)
		{
			return;
		}
		// HB-0818: only the map tiles round the chunk are copied here (a few hundred bytes), so the worker never reads the
		// map the frame owns; the per-pixel input (about 80 KB) is built on the worker, off the frame
#ifdef DEF_CLAUDE_TESTING
		const clock::time_point input_start = clock::now();
#endif
		grass_tiles::tile_window tiles =
			m_table->window_for(chunk_x, chunk_y, m_tile_id, m_width, m_height, m_look, m_bald_walls);
#ifdef DEF_CLAUDE_TESTING
		frame_timing::get().note(frame_mark::grass_bake_inputs);
		note_us(frame_mark::grass_bake_input_us, input_start);
#endif
		m_pending.insert(key);
		bake_request request{key, chunk_x, chunk_y, m_generation.load(), m_look_version.load(), std::move(tiles),
		                     m_table, m_map_seed, m_look};
#ifdef DEF_CLAUDE_TESTING
		request.queued = clock::now();
#endif
		{
			const std::scoped_lock lock(m_request_mutex);
			m_requests.push_back(std::move(request));
		}
		++m_jobs_owed; // submitted once the frame has queued all it wants, so the first job already sees the nearest
	}

	void grass_field::submit_owed_jobs()
	{
		// one job per request; each takes whichever request is best when it starts, not the one it was made for
		for (; m_jobs_owed > 0; --m_jobs_owed)
		{
			m_workers.submit([this]() { bake_next(); });
		}
	}

	bool grass_field::still_wanted(const bake_request& request) const
	{
		return request.generation == m_generation.load() && request.look_version == m_look_version.load()
		       && request.chunk_x >= m_focus.first_x
		       && request.chunk_x <= m_focus.last_x && request.chunk_y >= m_focus.first_y
		       && request.chunk_y <= m_focus.last_y;
	}

	void grass_field::post_finished(finished_bake&& done)
	{
		const std::scoped_lock lock(m_finished_mutex);
		m_finished.push_back(std::move(done));
	}

	void grass_field::take_out(std::size_t at)
	{
		// the order of the waiting requests means nothing (bake_next picks by distance), so the last fills the gap
		if (at + 1 != m_requests.size())
		{
			m_requests[at] = std::move(m_requests.back());
		}
		m_requests.pop_back();
	}

	void grass_field::bake_next()
	{
		std::optional<bake_request> taken;
		std::vector<finished_bake> stale;
		{
			const std::scoped_lock lock(m_request_mutex);
			double nearest = std::numeric_limits<double>::infinity();
			std::size_t best = m_requests.size();
			for (std::size_t at = 0; at < m_requests.size();)
			{
				bake_request& request = m_requests[at];
				if (!still_wanted(request))
				{
					// handed back unbaked, so the frame clears its pending key and asks again if it comes back in view
					finished_bake done{};
					done.key = request.key;
					done.generation = request.generation;
					done.look_version = request.look_version;
					done.skipped = true;
					stale.push_back(std::move(done));
					take_out(at);
					continue;
				}
				const double dx = request.chunk_x + chunk_centre_share - m_focus.centre_x;
				const double dy = request.chunk_y + chunk_centre_share - m_focus.centre_y;
				const double distance = dx * dx + dy * dy;
				if (distance < nearest)
				{
					nearest = distance;
					best = at;
				}
				++at;
			}
			if (best < m_requests.size())
			{
				taken = std::move(m_requests[best]);
				take_out(best);
			}
		}
		for (finished_bake& done : stale)
		{
			post_finished(std::move(done));
		}
		if (!taken.has_value())
		{
			return; // an earlier job took this one's request, or it went stale
		}
		const clock::time_point start = clock::now();
		finished_bake done{};
		done.key = taken->key;
		done.generation = taken->generation;
		done.look_version = taken->look_version;
#ifdef DEF_CLAUDE_TESTING
		done.waited_ms = std::chrono::duration<double, std::milli>(start - taken->queued).count();
#endif
		try
		{
			grass_bake::bake_output output = grass_bake::bake(
				taken->table->bake_input_for(taken->chunk_x, taken->chunk_y, taken->window, taken->map_seed, taken->look));
			// in the GPU's layout here, off the frame; sized once and written by index, since a per-blade push_back
			// locks Debug's one checked-iterator mutex that every worker shares (HB-0822)
			done.blades.resize(output.blades.size());
			for (std::size_t index = 0; index < output.blades.size(); ++index)
			{
				done.blades[index] = grass_bake::gpu_blade_of(output.blades[index]);
			}
			done.cell_start = output.cell_start;
			done.tint = std::move(output.tint);
		}
		catch (const std::exception&)
		{
			// posted all the same, so the frame clears the pending key and marks the chunk bare
			done.failed = true;
		}
		done.milliseconds = ms_since(start);
#ifdef DEF_CLAUDE_TESTING
		done.posted = clock::now();
#endif
		post_finished(std::move(done));
	}

	void grass_field::upload_finished(renderer& target)
	{
		{
			const std::scoped_lock lock(m_finished_mutex);
			for (finished_bake& done : m_finished)
			{
				m_uploads.push_back(std::move(done));
			}
			m_finished.clear();
		}
		int uploads = 0;
		auto next = m_uploads.begin();
		for (; next != m_uploads.end() && uploads < uploads_per_frame; ++next)
		{
			if (next->generation != m_generation.load() || next->look_version != m_look_version.load())
			{
				continue; // a bake of an earlier map, from before grass was turned off, or of an earlier edited look
			}
			m_pending.erase(next->key);
			if (next->skipped)
			{
				continue; // out of the view and ring by the time a worker came to it
			}
#ifdef DEF_CLAUDE_TESTING
			if (m_fill.active)
			{
				m_fill.waited_ms.push_back(next->waited_ms);
				m_fill.baked_ms.push_back(next->milliseconds);
				m_fill.upload_lag_ms.push_back(
					std::chrono::duration<double, std::milli>(clock::now() - next->posted).count());
			}
#endif
			if (next->failed)
			{
				hb::log::warning("grass: chunk {} grows nothing: its bake failed", next->key);
				m_chunk_grows[static_cast<std::size_t>(next->key)] = 0;
				continue;
			}
			if (next->milliseconds >= chunk_bake_report_ms)
			{
				hb::log::info("grass: chunk {} took {:.1f} ms to bake on its worker ({} blades)", next->key,
				              next->milliseconds, next->blades.size());
			}
			cached_chunk made;
			made.blades = std::move(next->blades);
			made.cell_start = next->cell_start;
			made.last_used = m_frame;
			made.look_version = next->look_version;
			made.gpu_key = next_gpu_key(next->key);
			if (!next->tint.empty())
			{
				++uploads;
				// create_texture throws on failure; the chunk then keeps its blades and loses only the ground tint
				try
				{
					made.tint = target.create_texture(next->tint.data(), chunk_px, chunk_px);
				}
				catch (const std::exception& error)
				{
					hb::log::warning("grass: chunk {} ground tint unavailable: {}", next->key, error.what());
				}
			}
			m_chunks.insert_or_assign(next->key, std::move(made));
			++m_chunk_set_version;
		}
		m_uploads.erase(m_uploads.begin(), next);
#ifdef DEF_CLAUDE_TESTING
		if (m_fill.active)
		{
			m_fill.backlog_most = std::max(m_fill.backlog_most, m_uploads.size());
		}
#endif
	}

	void grass_field::evict_unused()
	{
		while (m_chunks.size() > chunk_cache_limit)
		{
			auto oldest = std::ranges::min_element(m_chunks, {}, [](const auto& entry) { return entry.second.last_used; });
			if (oldest->second.last_used == m_frame)
			{
				return; // everything left is in use this frame: the view and its prefetch ring
			}
			m_chunks.erase(oldest);
			++m_chunk_set_version;
		}
	}

	bool grass_field::prepare(renderer& target, int origin_x, int origin_y, double frame_seconds)
	{
		m_seconds += frame_seconds;
#ifdef DEF_CLAUDE_TESTING
		if (m_clock_pin.has_value())
		{
			m_seconds = *m_clock_pin;
		}
#endif
		ease_options(frame_seconds);
#ifdef DEF_CLAUDE_TESTING
		// HB-0823: an edited look bakes at most this often while a slider drags (look_rebake_interval_seconds)
		m_since_look_commit += frame_seconds;
		if (m_look_waiting && m_since_look_commit >= look_rebake_interval_seconds)
		{
			commit_look();
		}
#endif
		++m_frame;
		m_visible.clear();
		m_ring.clear();
		m_runs.clear();
		m_run_blades = 0;
#ifdef DEF_CLAUDE_TESTING
		m_stats = frame_stats{};
#endif
		if (m_width == 0 || !target.grass_available())
		{
			return false;
		}
		if (m_gpu_stale)
		{
			target.forget_grass_chunks();
			m_gpu_stale = false;
		}
#ifdef DEF_CLAUDE_TESTING
		const clock::time_point receive_start = clock::now();
#endif
		upload_finished(target);
#ifdef DEF_CLAUDE_TESTING
		note_us(frame_mark::grass_receive_us, receive_start);
		if (m_fill.active)
		{
			m_fill.receive_most_us = std::max(
				m_fill.receive_most_us,
				std::chrono::duration<double, std::micro>(clock::now() - receive_start).count());
		}
#endif
		int width = 0;
		int layer_height = 0;
		target.world_layer_size(width, layer_height);
		// HB-0828: the roots are the shown view's; the layer's bottom overscan is only where they read their ground
		const int height = layer_height - renderer::world_overscan_bottom_px;
		if (width <= 0 || height <= 0)
		{
			return false;
		}
		m_origin_x = origin_x;
		m_origin_y = origin_y;
		// the chunks under the view (target pixel p shows world pixel p - origin), with the blades' reach
		const int first_x = std::max(floor_div(-origin_x - reach_side_px, chunk_px), 0);
		const int first_y = std::max(floor_div(-origin_y - reach_down_px, chunk_px), 0);
		const int last_x = std::min(floor_div(-origin_x + width + reach_side_px, chunk_px), m_chunks_x - 1);
		const int last_y = std::min(floor_div(-origin_y + height + reach_up_px, chunk_px), m_chunks_y - 1);
		// the prefetch ring round the view, the same rect the workers are told to keep
		const int ring_first_x = std::max(first_x - ring_chunks, 0);
		const int ring_first_y = std::max(first_y - ring_chunks, 0);
		const int ring_last_x = std::min(last_x + ring_chunks, m_chunks_x - 1);
		const int ring_last_y = std::min(last_y + ring_chunks, m_chunks_y - 1);
		{
			// what the workers bake next: the view and its ring, the chunk nearest the view's centre first (HB-0822)
			const std::scoped_lock lock(m_request_mutex);
			m_focus = bake_focus{ring_first_x, ring_first_y, ring_last_x, ring_last_y,
			                     static_cast<double>(-origin_x + width / view_centre_divisor) / chunk_px,
			                     static_cast<double>(-origin_y + height / view_centre_divisor) / chunk_px};
		}
#ifdef DEF_CLAUDE_TESTING
		std::size_t missing = 0;
		std::size_t stale = 0; // HB-0823: chunks drawing an earlier edited look
#endif
		for (int cy = first_y; cy <= last_y; ++cy)
		{
			for (int cx = first_x; cx <= last_x; ++cx)
			{
				const int key = cy * m_chunks_x + cx;
				if (m_chunk_grows[static_cast<std::size_t>(key)] == 0)
				{
					continue;
				}
				const auto found = m_chunks.find(key);
				if (found == m_chunks.end())
				{
#ifdef DEF_CLAUDE_TESTING
					++missing;
#endif
					request_bake(cx, cy);
					continue;
				}
				if (found->second.look_version != m_look_version.load())
				{
					request_bake(cx, cy); // HB-0823: baked under an earlier edited look; it draws until the rebake lands
#ifdef DEF_CLAUDE_TESTING
					++stale;
#endif
				}
				found->second.last_used = m_frame;
				m_visible.push_back(key);
			}
		}
		// the ring just outside the view, so walking rarely meets an unbaked chunk; a baked one is in use, never evicted
		for (int cy = ring_first_y; cy <= ring_last_y; ++cy)
		{
			for (int cx = ring_first_x; cx <= ring_last_x; ++cx)
			{
				const int key = cy * m_chunks_x + cx;
				const bool inside = cx >= first_x && cx <= last_x && cy >= first_y && cy <= last_y;
				if (inside || m_chunk_grows[static_cast<std::size_t>(key)] == 0)
				{
					continue;
				}
				const auto found = m_chunks.find(key);
				if (found == m_chunks.end())
				{
					request_bake(cx, cy);
					continue;
				}
				if (found->second.look_version != m_look_version.load())
				{
					request_bake(cx, cy);
#ifdef DEF_CLAUDE_TESTING
					++stale;
#endif
				}
				found->second.last_used = m_frame;
				m_ring.push_back(key);
			}
		}
		submit_owed_jobs();
		// every chunk the GPU already holds is held for this frame FIRST, so no upload below can evict one in use
		for (const std::vector<int>* const keys : {&m_visible, &m_ring})
		{
			for (const int key : *keys)
			{
				static_cast<void>(target.hold_grass_chunk(m_chunks.at(key).gpu_key));
			}
		}
		// then the view's missing chunks at once, and a few of the ring's
#ifdef DEF_CLAUDE_TESTING
		const clock::time_point upload_start = clock::now();
#endif
		std::size_t sent = 0;
		for (const int key : m_visible)
		{
			const cached_chunk& chunk = m_chunks.at(key);
			if (!target.hold_grass_chunk(chunk.gpu_key))
			{
				target.upload_grass_chunk(chunk.gpu_key, chunk.blades);
				++sent;
			}
		}
		std::size_t ring_sent = 0;
		for (const int key : m_ring)
		{
			if (ring_sent >= ring_gpu_uploads_per_frame)
			{
				break;
			}
			const cached_chunk& chunk = m_chunks.at(key);
			if (!target.hold_grass_chunk(chunk.gpu_key))
			{
				target.upload_grass_chunk(chunk.gpu_key, chunk.blades);
				++ring_sent;
			}
		}
#ifdef DEF_CLAUDE_TESTING
		if (sent + ring_sent > 0)
		{
			frame_timing::get().note(frame_mark::grass_gpu_uploads, static_cast<std::uint32_t>(sent + ring_sent));
			note_us(frame_mark::grass_gpu_upload_us, upload_start);
			if (m_fill.active)
			{
				m_fill.gpu_upload_most_us = std::max(
					m_fill.gpu_upload_most_us,
					std::chrono::duration<double, std::micro>(clock::now() - upload_start).count());
			}
		}
		watch_fill(missing); // after this frame's GPU uploads, so the fill's last one is counted
		m_stale_chunks = stale;
		const clock::time_point start = clock::now();
#endif
		if (!m_visible.empty())
		{
			build_runs(width, height);
		}
#ifdef DEF_CLAUDE_TESTING
		m_stats.prepare_ms = ms_since(start);
		note_us(frame_mark::grass_runs_us, start);
		m_stats.blades = m_run_blades;
		m_stats.runs = m_runs.size();
		m_stats.chunks = m_visible.size();
		m_stats.cached = m_chunks.size();
		m_stats.pending = m_pending.size();
		m_stats.uploads = sent + ring_sent;
		m_stats.pressing_tiles = static_cast<std::size_t>(std::ranges::count_if(
			m_flagged_list, [this](std::size_t at) { return (m_tile_flags[at] & grass_bake::tile_presses) != 0; }));
#endif
		return !m_visible.empty();
	}

#ifdef DEF_CLAUDE_TESTING
	void grass_field::watch_fill(std::size_t missing)
	{
		if (missing > 0 && !m_fill.active)
		{
			m_fill = fill_watch{};
			m_fill.active = true;
			m_fill.start = clock::now();
			m_fill.missing_at_start = missing;
			return;
		}
		if (missing > 0 || !m_fill.active)
		{
			return;
		}
		m_fill.active = false;
		if (m_fill.missing_at_start < fill_report_min_chunks)
		{
			return;
		}
		// HB-0822's measurement: the whole fill, and how much of each bake was queueing against baking
		hb::log::info("grass: view filled in {:.0f} ms ({} chunks short, {} baked, {} workers); wait median {:.0f} max {:.0f} ms, "
		              "bake median {:.0f} max {:.0f} ms, upload lag median {:.1f} max {:.1f} ms (backlog {}), "
		              "dearest frame: receive {:.0f} us, GPU upload {:.0f} us",
		              ms_since(m_fill.start), m_fill.missing_at_start, m_fill.baked_ms.size(), m_worker_count,
		              median_of(m_fill.waited_ms), most_of(m_fill.waited_ms), median_of(m_fill.baked_ms),
		              most_of(m_fill.baked_ms), median_of(m_fill.upload_lag_ms), most_of(m_fill.upload_lag_ms),
		              m_fill.backlog_most, m_fill.receive_most_us, m_fill.gpu_upload_most_us);
	}
#endif

	void grass_field::add_pressers()
	{
		// each body once, its shape's cells placed once however many bodies share it
		m_gpu_pressers.clear();
		m_shape_cells.clear();
		m_placed_shapes.clear();
		m_press_front_px = 0;
		for (const grass_bake::presser& entity : m_pressers)
		{
			const grass_bake::press_shape& shape = *entity.shape;
			m_press_front_px = std::max(m_press_front_px, shape.top + shape.height);
			auto [at, fresh] = m_placed_shapes.try_emplace(&shape, static_cast<std::uint32_t>(m_shape_cells.size()));
			if (fresh)
			{
				for (std::size_t cell = 0; cell < shape.strength.size(); ++cell)
				{
					m_shape_cells.push_back(grass_shape_cell{shape.strength[cell], shape.push[cell]});
				}
			}
			m_gpu_pressers.push_back(grass_gpu_presser{static_cast<float>(entity.x), static_cast<float>(entity.y),
			                                           shape.left, shape.top, shape.width, shape.height, at->second,
			                                           static_cast<float>(entity.strength)});
		}
	}

	void grass_field::scan_runs(int left, int right, int top, int bottom)
	{
		m_scanned.clear();
		for (int ty = top; ty <= bottom; ++ty)
		{
			// one chunk lookup per chunk span of the row, not one per tile
			int span_key = no_chunk_key;
			const cached_chunk* span_chunk = nullptr;
			for (int tx = left; tx <= right; ++tx)
			{
				const std::size_t tile = static_cast<std::size_t>(ty) * m_width + tx;
				// sim.js bakeCell: a blocked tile grows no tufts; HB-0808: but a front row's bottom band (the GPU culls the rest)
				if ((m_tile_flags[tile] & grass_bake::tile_blocks_roots) != 0
				    && (m_tile_flags[tile] & grass_bake::tile_front_row) == 0)
				{
					continue;
				}
				const int key = (ty / chunk_tiles) * m_chunks_x + tx / chunk_tiles;
				if (key != span_key)
				{
					span_key = key;
					const auto found = m_chunks.find(key);
					span_chunk = found != m_chunks.end() ? &found->second : nullptr;
				}
				if (span_chunk == nullptr)
				{
					continue;
				}
				const auto cell = static_cast<std::size_t>((ty % chunk_tiles) * chunk_tiles + tx % chunk_tiles);
				const std::uint32_t first = span_chunk->cell_start[cell];
				const std::uint32_t count = span_chunk->cell_start[cell + 1] - first;
				if (count == 0)
				{
					continue;
				}
				m_scanned.push_back(scanned_tile{tx, ty, span_chunk->gpu_key, first, count});
			}
		}
		m_scanned_left = left;
		m_scanned_right = right;
		m_scanned_top = top;
		m_scanned_bottom = bottom;
		m_scanned_chunk_set = m_chunk_set_version;
		m_scanned_roots.swap(m_roots_now);
		m_scan_valid = true;
	}

	void grass_field::build_runs(int width, int height)
	{
		// the map tiles whose blades can reach the view (target pixel p shows world pixel p - origin)
		const auto tile_of = [](int world_px) { return floor_div(world_px, tile_px); };
		const int left = std::max(tile_of(-m_origin_x - reach_side_px), 0);
		const int right = std::min(tile_of(width - m_origin_x + reach_side_px), m_width - 1);
		const int top = std::max(tile_of(-m_origin_y - reach_down_px), 0);
		const int bottom = std::min(tile_of(height - m_origin_y + reach_up_px), m_height - 1);
		m_press_list.clear();
		add_pressers();
		// the flags the GPU tests a root against, a tile past the runs (a root spills into its neighbour)
		m_flag_left = std::max(left - flag_margin_tiles, 0);
		m_flag_top = std::max(top - flag_margin_tiles, 0);
		const int flag_right = std::min(right + flag_margin_tiles, m_width - 1);
		const int flag_bottom = std::min(bottom + flag_margin_tiles, m_height - 1);
		m_flag_width = std::max(flag_right - m_flag_left + 1, 0);
		m_flag_rect.clear();
		for (int ty = m_flag_top; ty <= flag_bottom; ++ty)
		{
			for (int tx = m_flag_left; tx <= flag_right; ++tx)
			{
				m_flag_rect.push_back(m_tile_flags[static_cast<std::size_t>(ty) * m_width + tx]);
			}
		}
		// HB-0884: the tile scan depends only on the rect, the chunk set and the rect's root flags; the presses below
		// change every frame
		constexpr std::uint8_t root_flags = grass_bake::tile_blocks_roots | grass_bake::tile_front_row;
		m_roots_now.clear();
		for (int ty = top; ty <= bottom; ++ty)
		{
			for (int tx = left; tx <= right; ++tx)
			{
				m_roots_now.push_back(m_tile_flags[static_cast<std::size_t>(ty) * m_width + tx] & root_flags);
			}
		}
		if (!m_scan_valid || left != m_scanned_left || right != m_scanned_right || top != m_scanned_top
		    || bottom != m_scanned_bottom || m_chunk_set_version != m_scanned_chunk_set || m_roots_now != m_scanned_roots)
		{
			scan_runs(left, right, top, bottom);
		}
		// sim.js drawBlades' order: tile rows top to bottom, tiles left to right, each tile's blades as baked
		std::array<grass_bake::pressing_tile, grass_bake::pressing_tiles_max> near_pressing{};
		// a root spills at most a tuft radius out of its tile, so a tile's roots lie in its span grown by that much
		constexpr double root_span = static_cast<double>(tile_px + 2 * grass_bake::max_tuft_radius);
		int row = no_row;
		for (const scanned_tile& scanned : m_scanned)
		{
			if (scanned.tile_y != row)
			{
				// the bodies whose shapes reach this tile row
				row = scanned.tile_y;
				const double row_top = static_cast<double>(row * tile_px - grass_bake::max_tuft_radius);
				m_row_entities.clear();
				for (std::size_t i = 0; i < m_pressers.size(); ++i)
				{
					const grass_bake::presser& entity = m_pressers[i];
					const double shape_top = entity.y + entity.shape->top;
					if (shape_top + entity.shape->height > row_top && shape_top < row_top + root_span)
					{
						m_row_entities.push_back(static_cast<std::uint32_t>(i));
					}
				}
			}
			grass_run run{scanned.gpu_key, scanned.first, scanned.count, static_cast<std::uint32_t>(m_press_list.size()), 0, 0};
			// in the order given (the strongest first, grass_presses), so a crowd past the cap drops its faintest
			const double tile_left = static_cast<double>(scanned.tile_x * tile_px - grass_bake::max_tuft_radius);
			for (const std::uint32_t index : m_row_entities)
			{
				const grass_bake::presser& entity = m_pressers[index];
				const double shape_left = entity.x + entity.shape->left;
				if (shape_left + entity.shape->width > tile_left && shape_left < tile_left + root_span
				    && run.press_entities < grass_bake::max_pressers_per_tile)
				{
					m_press_list.push_back(index);
					++run.press_entities;
				}
			}
			const std::size_t near_tiles = grass_bake::pressing_tiles_near(m_tile_flags, m_width, m_height,
			                                                               scanned.tile_x, scanned.tile_y, near_pressing);
			for (std::size_t i = 0; i < near_tiles; ++i)
			{
				const std::size_t at = static_cast<std::size_t>(near_pressing[i].y) * m_width + near_pressing[i].x;
				m_press_list.push_back(static_cast<std::uint32_t>(near_pressing[i].x)
				                       | (static_cast<std::uint32_t>(near_pressing[i].y) << grass_press_tile_y_shift)
				                       | (static_cast<std::uint32_t>(m_tile_press_weight[at]) << grass_press_tile_weight_shift));
			}
			run.press_tiles = static_cast<std::uint16_t>(near_tiles);
			m_runs.push_back(run);
			m_run_blades += scanned.count;
		}
	}

	void grass_field::draw_ground(renderer& target)
	{
		if (m_visible.empty())
		{
			return;
		}
		if (!m_runs.empty() && !target.capture_grass_ground())
		{
			m_runs.clear(); // no ground to colour the blades from: none this frame
		}
		for (const int key : m_visible)
		{
			const cached_chunk& chunk = m_chunks.at(key);
			if (chunk.tint == nullptr)
			{
				continue;
			}
			const int cx = key % m_chunks_x;
			const int cy = key / m_chunks_x;
			target.draw(*chunk.tint, rect{0, 0, chunk_px, chunk_px}, m_origin_x + cx * chunk_px,
			            m_origin_y + cy * chunk_px);
		}
	}

	void grass_field::draw_blades(renderer& target, int view_tile_y, int depth_bias, grass_quality quality)
	{
#ifdef DEF_CLAUDE_TESTING
		const clock::time_point draw_start = clock::now();
#endif
		if (!m_runs.empty())
		{
			const grass_bake::look_globals& globals = m_look.globals;
			const double s = m_seconds * globals.speed;
			grass_pass pass{};
			pass.quality = quality;
			pass.runs = m_runs;
			pass.press_list = m_press_list;
			pass.pressers = m_gpu_pressers;
			pass.shape_cells = m_shape_cells;
			pass.tile_flags = m_flag_rect;
			pass.flag_left = m_flag_left;
			pass.flag_top = m_flag_top;
			pass.flag_width = m_flag_width;
			pass.blade_count = m_run_blades;
			pass.origin_x = m_origin_x;
			pass.origin_y = m_origin_y;
			pass.keep_share = m_keep_share;
			pass.density_share = m_shown.density;
			pass.height_scale = static_cast<float>(grass_bake::height_scale(m_shown.height));
			if (m_table != nullptr)
			{
				const grass_tiles::high_shape& high = m_source.high; // HB-0823: the menu's, while it edits
				pass.high = grass_high_shape{static_cast<float>(high.blade_width), static_cast<float>(high.taper),
				                             static_cast<float>(high.midrib)};
				const double reach = m_source.object_reach * tile_px;
				pass.object_reach_px = static_cast<float>(reach);
				pass.object_front_px = static_cast<float>(reach * grass_bake::object_front_share);
				pass.feet_cover_px = static_cast<float>(m_source.feet_cover);
			}
			pass.wind.phases = {clock_phase(s, grass_bake::wind_wave_rate), clock_phase(s, grass_bake::gust_rate),
			                    clock_phase(s, grass_bake::flutter_rate), clock_phase(s, grass_bake::flicker_slow),
			                    clock_phase(s, grass_bake::flicker_fast)};
			pass.wind.gust = static_cast<float>(globals.gust);
			pass.wind.base_dark = static_cast<float>(globals.base_dark);
			pass.wind.tip_light = static_cast<float>(globals.tip_light);
			pass.view_tile_y = static_cast<float>(view_tile_y);
			pass.depth_bias = static_cast<float>(depth_bias);
			pass.press_front_px = static_cast<float>(m_press_front_px);
			// nothing drawn (no depth stamp this frame) is nothing owed: the next frame builds its own
			static_cast<void>(target.draw_grass(pass));
		}
#ifdef DEF_CLAUDE_TESTING
		note_us(frame_mark::grass_draw_us, draw_start);
#endif
		evict_unused();
	}

}
