#include "water_surface.h"

#include "tile_sheet_set.h" // tile_sheet_source, decoded_tile_sheet
#include "water_tiles.h"

#include "shared/game/map_file.h"
#include "shared/game/tile_geometry.h"
#include "shared/util/log.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <exception>
#include <string>
#include <utility>
#include <vector>

namespace hb::client
{
	namespace
	{
		// the flood fill's steps: left, right, up, down
		constexpr std::array<std::array<int, 2>, 4> four_neighbours{{{-1, 0}, {1, 0}, {0, -1}, {0, 1}}};

		// The look the user locked in the browser preview on the Elvine Farm bank (2026-10-21,
		// plans/completed/water_and_fish.md sect. 1). Distances are map px.
		constexpr float locked_ripple_strength = 3.8f;
		constexpr float locked_ripple_speed = 0.25f;
		constexpr float locked_ripple_size = 2.5f;
		constexpr float locked_sparkle = 0.45f;
		constexpr float locked_shimmer = 0.40f;
		constexpr float locked_flow = -0.25f;
		constexpr float locked_shore_foam = 0.20f;
		constexpr float locked_foam_reach = 0.75f;
		constexpr float locked_wave_suds = 0.0f;
		constexpr float locked_bubble_softness = 2.0f;
		// How far a refracted sample keeps from a sticky edge: a sub-sample sits up to 0.354 px (the 0.25 px quarter
		// on both axes) from the pixel centre, and the nearest-sampled scene texel read is up to 0.707 px (half its
		// diagonal) from the sample point; 1.06 px, rounded up. So the texel read lies within |offset| + 1.061 px of the
		// centre, and |offset| <= room - 1.07 keeps it strictly nearer than the nearest sticky pixel - safe only because
		// the bake truncates room (water_bake.cpp), so the decoded room never exceeds the true distance.
		constexpr float edge_clearance_px = 1.07f;
		// The largest ripple offset per px of strength, from the shader's wave sums: 0.55 + 1.4 * 0.5 per axis, on both
		// axes (water_shader.h, keep in step).
		constexpr float ripple_reach_per_strength = 1.25f * 1.4143f;
		static_assert(locked_ripple_strength * ripple_reach_per_strength + edge_clearance_px <= water_bake::room_cap_px,
		              "open water would clamp: raise room_cap_px");

		// The shader's clock wraps so its float time keeps full precision over a long session; the foam bubbles
		// re-roll once at the wrap, which nobody watching one bank for an hour will mind.
		constexpr double shader_clock_period_seconds = 3600.0;
		// HB-0727: the share of the shader's drop cells that drop at the heaviest rain; the shader's own tunables
		// (rain_* in water_shader.h) set the cell, the ring and the splash
		constexpr float rain_cover_max = 0.85f;

		constexpr int blue_margin = 10;    // water pixels are blue-grey: blue beats red by this; pebbles do not
		constexpr std::uint8_t full = 255;
		constexpr std::size_t rgba = water_bake::rgba_bytes;

		// report only what costs this much (CLAUDE.md: runtime bakes report past a named threshold). A chunk bakes on
		// a worker, so its threshold is the delay a player could see before that water moves, not a frame stall.
		constexpr double chunk_bake_report_ms = 100.0;
		// a failed shore chunk retries after 2 s at 60 fps, doubling each time, and gives up after this many failures
		constexpr std::uint64_t retry_base_frames = 120;
		constexpr int retry_max_failures = 5;
		constexpr double map_scan_report_ms = 8.0;

		using clock = std::chrono::steady_clock;

		[[nodiscard]] double ms_since(clock::time_point start)
		{
			return std::chrono::duration<double, std::milli>(clock::now() - start).count();
		}

		[[nodiscard]] int floor_div(int value, int divisor)
		{
			return value >= 0 ? value / divisor : -((-value + divisor - 1) / divisor);
		}

	}

	void water_surface::clear()
	{
		m_width = 0;
		m_height = 0;
		m_chunks_x = 0;
		m_chunks_y = 0;
		m_tile_id.clear();
		m_water.clear();
		m_no_foam.clear();
		m_fish_tile.clear();
		m_chunk_kinds.clear();
		m_retries.clear();
		m_tile_masks.clear();
		m_chunks.clear();
		m_deep.reset();
		m_deep_failed = false;
		m_visible.clear();
		m_loaded = false;
		// bakes still running hand back under the old generation and are dropped at upload
		++m_generation;
		m_pending.clear();
		m_uploads.clear();
		m_field_key = no_field_key;
		m_field = nullptr;
		const std::scoped_lock lock(m_finished_mutex);
		m_finished.clear();
	}

	void water_surface::build_fish_bodies(const hb::shared::game::map_data& map)
	{
		const clock::time_point fill_start = clock::now();
		// HB-0736: 4-neighbour flood fill of the visual water into bodies; a body hosts fish when any tile of it has
		// the map's water bit. Per body, never per tile: a lake edge is visual water without the bit.
		m_fish_tile.assign(m_water.size(), 0);
		{
			std::vector<std::uint8_t> seen(m_water.size(), 0);
			std::vector<std::size_t> stack;
			std::vector<std::size_t> body;
			for (std::size_t first = 0; first < m_water.size(); ++first)
			{
				if (seen[first] != 0 || m_water[first] == water_bake::tile_water::dry)
				{
					continue;
				}
				bool hosts = false;
				body.clear();
				stack.push_back(first);
				seen[first] = 1;
				while (!stack.empty())
				{
					const std::size_t at = stack.back();
					stack.pop_back();
					body.push_back(at);
					hosts = hosts || (map.attributes[at] & hb::shared::game::map_flags::water) != 0;
					const int x = static_cast<int>(at % static_cast<std::size_t>(m_width));
					const int y = static_cast<int>(at / static_cast<std::size_t>(m_width));
					for (const auto& step : four_neighbours)
					{
						const int nx = x + step[0];
						const int ny = y + step[1];
						if (nx < 0 || ny < 0 || nx >= m_width || ny >= m_height)
						{
							continue;
						}
						const std::size_t next = static_cast<std::size_t>(ny) * m_width + nx;
						if (seen[next] != 0 || m_water[next] == water_bake::tile_water::dry)
						{
							continue;
						}
						seen[next] = 1;
						stack.push_back(next);
					}
				}
				if (hosts)
				{
					for (const std::size_t tile : body)
					{
						m_fish_tile[tile] = 1;
					}
				}
			}
		}
		const double fill_spent = ms_since(fill_start);
		if (fill_spent >= map_scan_report_ms)
		{
			hb::log::info("water surface: fish body fill {:.1f} ms", fill_spent);
		}
	}

	void water_surface::reset(const hb::shared::game::map_data& map, tile_sheet_source& sheets,
	                          const water_tiles& table)
	{
		clear();
		m_loaded = true;
		if (!table.is_loaded())
		{
			return; // no table (already logged): the water stays still
		}
		const clock::time_point start = clock::now();
		// what animates is the table's call, read from the tile art; the map's water flag is gameplay (fishing)
		std::vector<water_bake::tile_water> water(map.tile_id.size(), water_bake::tile_water::dry);
		std::unordered_set<std::uint16_t> misfits; // tile ids whose frame lies outside its sheet, warned once each
		std::vector<std::uint16_t> unlisted; // water-flagged ids the table does not know: drawn masked, logged once
		bool any_water = false;
		std::size_t painted_tiles = 0; // m_tile_masks holds both kinds; counted apart for the scan log
		for (std::size_t i = 0; i < map.tile_id.size(); ++i)
		{
			const std::uint16_t id = map.tile_id[i];
			if (id == hb::shared::game::tile_id_none)
			{
				continue;
			}
			const water_tiles::kind kind = table.kind_of(id);
			if (kind == water_tiles::kind::none)
			{
				if ((map.attributes[i] & hb::shared::game::map_flags::water) == 0)
				{
					continue;
				}
				unlisted.push_back(id);
			}
			water[i] = kind == water_tiles::kind::full      ? water_bake::tile_water::clean
			           : kind == water_tiles::kind::painted ? water_bake::tile_water::painted
			                                                : water_bake::tile_water::rocky;
			if (kind == water_tiles::kind::painted && !m_tile_masks.contains(id))
			{
				// one class per pixel (the table already applied water > front > shore > solid); with no shore layer
				// every pixel that is not front may foam, as before shore layers existed
				const water_tiles::pixel_mask& painted = *table.painted_mask(id);
				const water_tiles::pixel_mask* shore = table.painted_shore(id);
				const water_tiles::pixel_mask* front = table.painted_front(id);
				std::array<std::uint8_t, tile_pixel_count> bits{};
				for (std::size_t p = 0; p < tile_pixel_count; ++p)
				{
					const bool is_water = painted[p] != 0;
					const bool is_front = front != nullptr && (*front)[p] != 0;
					const bool foam = is_water || (!is_front && (shore == nullptr || (*shore)[p] != 0));
					bits[p] = static_cast<std::uint8_t>((is_water ? water_bake::mask_water : 0)
					                                    | (is_front ? water_bake::mask_front : 0)
					                                    | (foam ? water_bake::mask_foam : 0));
				}
				m_tile_masks.emplace(id, bits);
				++painted_tiles;
			}
			any_water = true;
		}
		if (!unlisted.empty())
		{
			std::ranges::sort(unlisted);
			unlisted.erase(std::ranges::unique(unlisted).begin(), unlisted.end());
			std::string ids;
			for (const std::uint16_t id : unlisted)
			{
				ids += (ids.empty() ? "" : ", ") + std::to_string(id);
			}
			hb::log::warning("water surface: map '{}' has {} water-flagged tile ids on neither list of {}, drawn "
			                 "masked: {}", map.internal_name, unlisted.size(), water_tiles::data_entry, ids);
		}
		if (!any_water)
		{
			return; // a dry map: nothing is kept and the pass never runs
		}
		m_width = map.width;
		m_height = map.height;
		m_tile_id = map.tile_id;
		m_water = std::move(water);
		m_no_foam.assign(m_tile_id.size(), 0);
		for (std::size_t i = 0; i < m_tile_id.size(); ++i)
		{
			m_no_foam[i] = table.no_foam(m_tile_id[i]) ? 1 : 0;
		}

		// the masked tiles' blue-grey pixels, read now: the sheets are decoded for the map load, and a decode after it
		// would land inside a frame (the holiday re-skin covers building interiors, never water)
		for (std::size_t i = 0; i < m_water.size(); ++i)
		{
			const std::uint16_t id = m_tile_id[i];
			if (m_water[i] != water_bake::tile_water::rocky || m_tile_masks.contains(id) || misfits.contains(id))
			{
				continue;
			}
			const hb::shared::game::tile_sheet_cell cell = hb::shared::game::tile_sheet_cell_of(id);
			const decoded_tile_sheet* sheet = nullptr;
			if (cell.sprite < sheets.sprite_count() && cell.frame < sheets.frames_at(cell.sprite).size())
			{
				sheet = sheets.decoded(cell.sprite);
			}
			if (sheet == nullptr)
			{
				continue; // missing art: the tile atlas already said so; the bake reads the tile as full water
			}
			const auto& frame = sheets.frames_at(cell.sprite)[cell.frame];
			const bool fits = frame.x + tile_px <= sheet->width && frame.y + tile_px <= sheet->height
			                  && sheet->pixels.size() >= static_cast<std::size_t>(sheet->width) * sheet->height * rgba;
			if (!fits)
			{
				misfits.insert(id);
				hb::log::warning("water surface: tile {} lies outside its sheet - read as full water", id);
				continue;
			}
			std::array<std::uint8_t, tile_pixel_count> blue{};
			for (int y = 0; y < tile_px; ++y)
			{
				for (int x = 0; x < tile_px; ++x)
				{
					const std::size_t at =
						(static_cast<std::size_t>(frame.y + y) * sheet->width + frame.x + x) * rgba;
					const int red = sheet->pixels[at];
					const int blue_level = sheet->pixels[at + 2];
					blue[static_cast<std::size_t>(y) * tile_px + x] = blue_level - red >= blue_margin ? water_bake::mask_water : 0;
				}
			}
			m_tile_masks.emplace(id, blue);
		}
		// a masked tile with no art is full water from here on, so the chunk scan and the bake agree on it
		for (std::size_t i = 0; i < m_water.size(); ++i)
		{
			if (m_water[i] == water_bake::tile_water::rocky && !m_tile_masks.contains(m_tile_id[i]))
			{
				m_water[i] = water_bake::tile_water::clean;
			}
		}

		build_fish_bodies(map);

		m_chunks_x = (m_width + chunk_tiles - 1) / chunk_tiles;
		m_chunks_y = (m_height + chunk_tiles - 1) / chunk_tiles;
		m_chunk_kinds.assign(static_cast<std::size_t>(m_chunks_x) * m_chunks_y, chunk_kind::dry);
		for (int cy = 0; cy < m_chunks_y; ++cy)
		{
			for (int cx = 0; cx < m_chunks_x; ++cx)
			{
				m_chunk_kinds[static_cast<std::size_t>(cy) * m_chunks_x + cx] = kind_of(cx, cy);
			}
		}
		const double spent = ms_since(start);
		if (spent >= map_scan_report_ms)
		{
			hb::log::info("water surface: map scan {:.1f} ms ({} masked, {} painted water tiles read)", spent,
			              m_tile_masks.size() - painted_tiles, painted_tiles);
		}
	}

	water_bake::tile_water water_surface::water_at(int tile_x, int tile_y) const
	{
		const int x = std::clamp(tile_x, 0, m_width - 1);
		const int y = std::clamp(tile_y, 0, m_height - 1);
		return m_water[static_cast<std::size_t>(y) * m_width + x];
	}

	std::uint16_t water_surface::tile_at(int tile_x, int tile_y) const
	{
		const int x = std::clamp(tile_x, 0, m_width - 1);
		const int y = std::clamp(tile_y, 0, m_height - 1);
		return m_tile_id[static_cast<std::size_t>(y) * m_width + x];
	}

	water_surface::chunk_kind water_surface::kind_of(int chunk_x, int chunk_y) const
	{
		const int left = chunk_x * chunk_tiles;
		const int top = chunk_y * chunk_tiles;
		// water within a tile of the chunk reaches into it (the bank side of the distance is 16 px)
		bool near_water = false;
		for (int y = top - 1; y <= top + chunk_tiles && !near_water; ++y)
		{
			for (int x = left - 1; x <= left + chunk_tiles; ++x)
			{
				if (water_at(x, y) != water_bake::tile_water::dry)
				{
					near_water = true;
					break;
				}
			}
		}
		if (!near_water)
		{
			return chunk_kind::dry;
		}
		// full water all the way through the shore's reach: no shore reaches in (the body pass never removes clean water)
		for (int y = top - shore_pad_tiles; y < top + chunk_tiles + shore_pad_tiles; ++y)
		{
			for (int x = left - shore_pad_tiles; x < left + chunk_tiles + shore_pad_tiles; ++x)
			{
				if (water_at(x, y) != water_bake::tile_water::clean)
				{
					return chunk_kind::shore;
				}
			}
		}
		return chunk_kind::deep;
	}

	void water_surface::request_bake(int chunk_x, int chunk_y)
	{
		const int key = chunk_y * m_chunks_x + chunk_x;
		if (m_pending.contains(key) || m_pending.size() >= bakes_in_flight)
		{
			return;
		}
		// the job's input is copied out here (256 tile kinds, plus 1 KB per masked or painted tile: 256 KB at most), so the
		// worker never reads the map the frame owns
		water_bake::bake_input input;
		const int first_x = chunk_x * chunk_tiles - pad_tiles;
		const int first_y = chunk_y * chunk_tiles - pad_tiles;
		for (int ty = 0; ty < water_bake::input_tiles; ++ty)
		{
			for (int tx = 0; tx < water_bake::input_tiles; ++tx)
			{
				const water_bake::tile_water kind = water_at(first_x + tx, first_y + ty);
				const std::size_t slot = static_cast<std::size_t>(ty) * water_bake::input_tiles + tx;
				input.tiles[slot] = kind;
				const int map_x = std::clamp(first_x + tx, 0, m_width - 1);
				const int map_y = std::clamp(first_y + ty, 0, m_height - 1);
				input.no_foam[slot] = m_no_foam[static_cast<std::size_t>(map_y) * m_width + map_x];
				if (kind == water_bake::tile_water::rocky || kind == water_bake::tile_water::painted)
				{
					input.tile_masks.push_back(m_tile_masks.at(tile_at(first_x + tx, first_y + ty)));
				}
			}
		}
		{
			// room for every bake in flight plus a stale one per worker (past its generation check across a reset), so a
			// worker's push_back below never reallocates
			const std::scoped_lock lock(m_finished_mutex);
			m_finished.reserve(bakes_in_flight + bake_workers);
		}
		m_pending.insert(key);
		const std::uint64_t generation = m_generation.load();
		m_workers.submit(
			[this, key, generation, job = std::move(input)]()
			{
				// queued before a map change or a toggle-off: skip the work, nobody waits for it
				if (m_generation.load() != generation)
				{
					return;
				}
				const clock::time_point start = clock::now();
				finished_bake done{key, generation, {}, {}, 0.0, {}};
				try
				{
					done.pixels = water_bake::bake(job);
					done.field = water_bake::steer_field(done.pixels);
				}
				catch (const std::exception& error)
				{
					// posted empty all the same, so the frame clears the pending key and marks the chunk still
					done.pixels.clear();
					try
					{
						done.error = error.what();
					}
					catch (...)
					{
						// the reason is lost; the failure itself is still posted
					}
				}
				done.milliseconds = ms_since(start);
				try
				{
					const std::scoped_lock lock(m_finished_mutex);
					m_finished.push_back(std::move(done));
				}
				catch (...)
				{
					// reserved above, so not expected; an escape would end the process, so this result is dropped
				}
			});
	}

	void water_surface::upload_finished(renderer& target)
	{
		{
			const std::scoped_lock lock(m_finished_mutex);
			for (finished_bake& done : m_finished)
			{
				m_uploads.push_back(std::move(done));
			}
			m_finished.clear();
		}
		if (!m_uploads.empty())
		{
			// field_cell may have cached a chunk about to arrive as "not baked yet"
			m_field_key = no_field_key;
			m_field = nullptr;
		}
		int uploads = 0;
		auto next = m_uploads.begin();
		for (; next != m_uploads.end() && uploads < uploads_per_frame; ++next)
		{
			if (next->generation != m_generation.load())
			{
				continue; // a bake of an earlier map, or from before the setting was turned off
			}
			++uploads;
			m_pending.erase(next->key);
			if (next->pixels.empty())
			{
				hb::log::warning("water surface: chunk {} unavailable: its bake failed: {}", next->key, next->error);
				mark_failed(next->key);
				continue;
			}
			if (next->milliseconds >= chunk_bake_report_ms)
			{
				hb::log::info("water surface: chunk {} took {:.1f} ms to bake on its worker", next->key,
				              next->milliseconds);
			}
			// create_texture throws on failure; a null is guarded too. Either way the chunk stays still from now on
			// rather than retrying a failing upload every frame
			try
			{
				std::unique_ptr<texture> pixels = target.create_texture(next->pixels.data(), chunk_px, chunk_px);
				if (pixels != nullptr)
				{
					m_chunks.emplace(next->key, cached_chunk{std::move(pixels), std::move(next->field), m_frame});
					m_retries.erase(next->key); // a success clears its failure count
					continue;
				}
				hb::log::warning("water surface: chunk {} unavailable: no texture", next->key);
			}
			catch (const std::exception& error)
			{
				hb::log::warning("water surface: chunk {} unavailable: {}", next->key, error.what());
			}
			mark_failed(next->key);
		}
		m_uploads.erase(m_uploads.begin(), next);
	}

	const texture* water_surface::chunk_texture(renderer& target, int chunk_x, int chunk_y)
	{
		const int key = chunk_y * m_chunks_x + chunk_x;
		chunk_kind& kind = m_chunk_kinds[static_cast<std::size_t>(key)];
		if (kind == chunk_kind::dry)
		{
			return nullptr;
		}
		if (kind == chunk_kind::failed)
		{
			const auto retry = m_retries.find(key);
			if (retry == m_retries.end() || m_frame < retry->second.next_frame)
			{
				return nullptr; // waiting out its backoff: it stays still meanwhile
			}
			kind = chunk_kind::shore;
		}
		if (kind == chunk_kind::deep)
		{
			if (m_deep != nullptr)
			{
				return m_deep.get();
			}
			if (m_deep_failed)
			{
				return nullptr; // already failed once: its chunks stay still instead of retrying every frame
			}
			// the one all-water chunk every deep chunk shares: filled, not baked, so it is made here
			try
			{
				std::vector<std::uint8_t> pixels(static_cast<std::size_t>(chunk_px) * chunk_px * rgba, 0);
				for (std::size_t i = 0; i < pixels.size(); i += rgba)
				{
					pixels[i] = full;     // red: all water
					pixels[i + 1] = full; // green: foam allowed (none forms this far from a shore anyway)
					pixels[i + 2] = full; // blue: the full shore reach in
					pixels[i + 3] = full; // alpha: full room, no sticky edge this deep in
				}
				m_deep = target.create_texture(pixels.data(), chunk_px, chunk_px);
			}
			catch (const std::exception& error)
			{
				hb::log::warning("water surface: the deep-water chunk is unavailable: {}", error.what());
			}
			if (m_deep == nullptr)
			{
				m_deep_failed = true;
				kind = chunk_kind::dry;
			}
			return m_deep.get();
		}
		const auto found = m_chunks.find(key);
		if (found != m_chunks.end())
		{
			found->second.last_used = m_frame;
			return found->second.pixels.get();
		}
		request_bake(chunk_x, chunk_y);
		return nullptr; // not ready: the chunk shows its still tile art
	}

	void water_surface::mark_failed(int key)
	{
		retry_state& retry = m_retries[key];
		++retry.failures;
		if (retry.failures > retry_max_failures)
		{
			m_chunk_kinds[static_cast<std::size_t>(key)] = chunk_kind::dry; // gives up: still tile art for the map
			return;
		}
		retry.next_frame = m_frame + (retry_base_frames << (retry.failures - 1));
		m_chunk_kinds[static_cast<std::size_t>(key)] = chunk_kind::failed;
	}

	void water_surface::evict_unused()
	{
		while (m_chunks.size() > chunk_cache_limit)
		{
			auto oldest = std::ranges::min_element(m_chunks, {}, [](const auto& entry) { return entry.second.last_used; });
			if (oldest->second.last_used == m_frame)
			{
				return; // everything left is on screen
			}
			m_chunks.erase(oldest);
			m_field_key = no_field_key; // it may have been field_cell's chunk
			m_field = nullptr;
		}
	}

	float water_surface::field_cell(int cell_x, int cell_y) const
	{
		constexpr int cells_per_tile = tile_px / water_bake::field_cell_px;
		if (m_width == 0)
		{
			return water_bake::field_far_bank;
		}
		const int x = std::clamp(cell_x, 0, m_width * cells_per_tile - 1);
		const int y = std::clamp(cell_y, 0, m_height * cells_per_tile - 1);
		const int key = (y / water_bake::field_cells) * m_chunks_x + x / water_bake::field_cells;
		if (key != m_field_key)
		{
			m_field_key = key;
			m_field = nullptr;
			if (m_chunk_kinds[static_cast<std::size_t>(key)] == chunk_kind::shore)
			{
				const auto found = m_chunks.find(key);
				m_field = found != m_chunks.end() && !found->second.field.empty() ? &found->second.field : nullptr;
			}
		}
		if (m_field != nullptr)
		{
			const std::size_t at = static_cast<std::size_t>(y % water_bake::field_cells) * water_bake::field_cells
			                       + x % water_bake::field_cells;
			return (*m_field)[at];
		}
		// no field of its own: a deep chunk is open water; dry land, or a shore chunk not baked yet, is bank
		return m_chunk_kinds[static_cast<std::size_t>(key)] == chunk_kind::deep ? water_bake::field_open_water
		                                                                         : water_bake::field_far_bank;
	}

	bool water_surface::hosts_fish(float world_x, float world_y) const
	{
		constexpr float tile = static_cast<float>(tile_px);
		const float tx = std::floor(world_x / tile);
		const float ty = std::floor(world_y / tile);
		if (m_fish_tile.empty() || tx < 0.0f || ty < 0.0f || tx >= static_cast<float>(m_width)
		    || ty >= static_cast<float>(m_height))
		{
			return false;
		}
		return m_fish_tile[static_cast<std::size_t>(ty) * m_width + static_cast<std::size_t>(tx)] != 0;
	}

	float water_surface::shore_px_at(float world_x, float world_y) const
	{
		constexpr float cell = static_cast<float>(water_bake::field_cell_px);
		constexpr float cell_centre = 0.5f;
		// bilinear between the four cell centres around the point
		const float fx = world_x / cell - cell_centre;
		const float fy = world_y / cell - cell_centre;
		const float left = std::floor(fx);
		const float top = std::floor(fy);
		const float tx = fx - left;
		const float ty = fy - top;
		const int x0 = static_cast<int>(left);
		const int y0 = static_cast<int>(top);
		const float upper = field_cell(x0, y0) + (field_cell(x0 + 1, y0) - field_cell(x0, y0)) * tx;
		const float lower = field_cell(x0, y0 + 1) + (field_cell(x0 + 1, y0 + 1) - field_cell(x0, y0 + 1)) * tx;
		return upper + (lower - upper) * ty;
	}

	bool water_surface::prepare(renderer& target, int origin_x, int origin_y, int view_width, int view_height,
	                            double frame_seconds)
	{
		m_seconds = std::fmod(m_seconds + frame_seconds, shader_clock_period_seconds);
		++m_frame;
		m_visible.clear();
		m_origin_x = origin_x;
		m_origin_y = origin_y;
		if (m_width == 0 || !target.water_available())
		{
			return false;
		}
		upload_finished(target);
		// the chunks under the view (target pixel p shows world pixel p - origin)
		const int first_x = std::max(floor_div(-origin_x, chunk_px), 0);
		const int first_y = std::max(floor_div(-origin_y, chunk_px), 0);
		const int last_x = std::min(floor_div(-origin_x + view_width, chunk_px), m_chunks_x - 1);
		const int last_y = std::min(floor_div(-origin_y + view_height, chunk_px), m_chunks_y - 1);
		// the visible chunks first, so their bakes queue ahead of the ring's
		for (int cy = first_y; cy <= last_y; ++cy)
		{
			for (int cx = first_x; cx <= last_x; ++cx)
			{
				if (const texture* pixels = chunk_texture(target, cx, cy); pixels != nullptr)
				{
					// w, h: the part inside the map, so the last row and column never ripple what lies outside it
					const int inside_w = std::min(chunk_px, m_width * tile_px - cx * chunk_px);
					const int inside_h = std::min(chunk_px, m_height * tile_px - cy * chunk_px);
					m_visible.push_back(
						{pixels, rect{origin_x + cx * chunk_px, origin_y + cy * chunk_px, inside_w, inside_h}});
				}
			}
		}
		// the ring just outside the view, so walking rarely meets an unbaked chunk
		for (int cy = std::max(first_y - 1, 0); cy <= std::min(last_y + 1, m_chunks_y - 1); ++cy)
		{
			for (int cx = std::max(first_x - 1, 0); cx <= std::min(last_x + 1, m_chunks_x - 1); ++cx)
			{
				const bool inside = cx >= first_x && cx <= last_x && cy >= first_y && cy <= last_y;
				if (!inside)
				{
					static_cast<void>(chunk_texture(target, cx, cy));
				}
			}
		}
		return !m_visible.empty(); // none: no water ready under the view, the pass costs nothing this frame
	}

	void water_surface::draw(renderer& target, float fish_gain, float rain01)
	{
		if (m_visible.empty() || !target.begin_water_mask())
		{
			evict_unused(); // a failed mask pass must not leave the chunk cache past its cap
			return;
		}
		for (const auto& [pixels, at] : m_visible)
		{
			target.draw_water_chunk(*pixels, at.x, at.y, at.width, at.height);
		}
		water_pass pass{};
		pass.origin_x = static_cast<float>(m_origin_x);
		pass.origin_y = static_cast<float>(m_origin_y);
		pass.time = static_cast<float>(m_seconds) * locked_ripple_speed;
		pass.strength = locked_ripple_strength;
		pass.size = locked_ripple_size;
		pass.sparkle = locked_sparkle;
		pass.shimmer = locked_shimmer;
		pass.flow = locked_flow;
		pass.foam = locked_shore_foam;
		pass.reach = locked_foam_reach;
		pass.suds = locked_wave_suds;
		pass.softness = locked_bubble_softness;
		pass.room_cap = water_bake::room_cap_px;
		pass.edge_clearance = edge_clearance_px;
		pass.fish_gain = fish_gain;
		pass.rain = rain01 * rain_cover_max;
		pass.rain_time = static_cast<float>(m_seconds);
		target.end_water(pass);
		evict_unused();
	}

}
