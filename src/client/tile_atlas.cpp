#include "tile_atlas.h"

#include "shared/game/tile_registry.h"
#include "shared/util/log.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace hb::client
{
	namespace
	{

		using hb::shared::game::tile_pixels; // the shared 32px tile cell size (tile_registry.h)
		constexpr int rgba_bytes = 4;        // bytes per RGBA pixel

	} // namespace

	bool tile_atlas::build(renderer& target, tile_sheet_set& sheets,
	                       const std::vector<std::uint16_t>& used_tile_ids, tile_sheet_set* override_sheets,
	                       const std::unordered_map<std::uint16_t, hb::shared::game::tile_sheet_cell>* override_cells)
	{
		m_tile_to_frame.clear();
		m_atlas = sprite{};

		try
		{
			// distinct, non-zero ids, ascending - a deterministic atlas layout
			std::vector<std::uint16_t> ids(used_tile_ids.begin(), used_tile_ids.end());
			std::sort(ids.begin(), ids.end());
			ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
			if (!ids.empty() && ids.front() == hb::shared::game::tile_registry::none)
			{
				ids.erase(ids.begin());
			}
			if (ids.empty())
			{
				hb::log::warning("tile atlas: map references no tiles - drawing without ground");
				return true;
			}

			// pack into a near-square grid of 32x32 cells (no padding: nearest-neighbor blits sample
			// exact integer rects, so neighbors never bleed)
			const int count = static_cast<int>(ids.size());
			const int columns = static_cast<int>(std::ceil(std::sqrt(static_cast<double>(count))));
			const int rows = (count + columns - 1) / columns;
			const int atlas_width = columns * tile_pixels;
			const int atlas_height = rows * tile_pixels;
			std::vector<std::uint8_t> atlas(static_cast<std::size_t>(atlas_width) * atlas_height * rgba_bytes, 0);

			std::vector<hb::shared::sprite_sheet::sprite_frame> frames;
			frames.reserve(static_cast<std::size_t>(count));

			for (int slot = 0; slot < count; ++slot)
			{
				const std::uint16_t id = ids[slot];

				// A tile_id's cell normally comes from the main tile pak; an active variant overlay (the
				// holiday warehouse ground) supplies its own cell for the tile_ids it covers.
				tile_sheet_set* source_sheets = &sheets;
				hb::shared::game::tile_sheet_cell cell = hb::shared::game::tile_sheet_cell_of(id);
				if (override_sheets != nullptr && override_cells != nullptr)
				{
					const auto overridden = override_cells->find(id);
					if (overridden != override_cells->end())
					{
						source_sheets = override_sheets;
						cell = overridden->second;
					}
				}

				if (cell.sprite >= source_sheets->sprite_count())
				{
					hb::log::warning("tile atlas: tile_id {} maps to missing sheet {}", id, cell.sprite);
					continue;
				}
				// Resolve the cell against the sheet DIRECTORY first: frame tables cost no pixel read, so a
				// tile_id pointing at a frame the sheet does not have never pays for that sheet's decode.
				const std::vector<hb::shared::sprite_sheet::sprite_frame>& sheet_frames = source_sheets->frames_at(cell.sprite);
				if (cell.frame >= sheet_frames.size())
				{
					hb::log::warning("tile atlas: tile_id {} maps to missing frame {} in sheet {}", id,
					                 cell.frame, cell.sprite);
					continue;
				}
				const hb::shared::sprite_sheet::sprite_frame& frame = sheet_frames[cell.frame];

				// ONLY NOW are this sheet's pixels worth reading. This call is the deferred decode, and it
				// happens for exactly the sheets the map's tile_ids resolve to.
				const decoded_tile_sheet* sheet = source_sheets->decoded(cell.sprite);
				if (sheet == nullptr)
				{
					return false; // gap slot or decode failure, already logged
				}

				const int dest_x = (slot % columns) * tile_pixels;
				const int dest_y = (slot / columns) * tile_pixels;
				for (int row = 0; row < tile_pixels; ++row)
				{
					std::memcpy(
						atlas.data() + (static_cast<std::size_t>(dest_y + row) * atlas_width + dest_x) * rgba_bytes,
						sheet->pixels.data() +
							(static_cast<std::size_t>(frame.y + row) * sheet->width + frame.x) * rgba_bytes,
						static_cast<std::size_t>(tile_pixels) * rgba_bytes);
				}

				m_tile_to_frame[id] = frames.size();
				frames.push_back(hb::shared::sprite_sheet::sprite_frame{static_cast<std::uint16_t>(dest_x),
				                                               static_cast<std::uint16_t>(dest_y), tile_pixels,
				                                               tile_pixels, 0, 0});
			}

			std::unique_ptr<texture> sheet_texture = target.create_texture(atlas.data(), atlas_width, atlas_height);
			m_atlas = sprite("map_atlas", std::move(sheet_texture), std::move(frames));
			hb::log::info("tile atlas: {} tiles packed into {}x{} ({} KB on the GPU)", m_tile_to_frame.size(),
			              atlas_width, atlas_height, atlas.size() / 1024);
			return true;
		}
		catch (const std::exception& error)
		{
			hb::log::error("tile atlas: build failed: {}", error.what());
			return false;
		}
	}

	void tile_atlas::draw(renderer& target, std::uint16_t tile_id, int dest_x, int dest_y)
	{
		const auto found = m_tile_to_frame.find(tile_id);
		if (found == m_tile_to_frame.end())
		{
			return;
		}
		m_atlas.draw(target, found->second, dest_x, dest_y);
	}

	void tile_atlas::draw_scaled(renderer& target, std::uint16_t tile_id, const rect& dest)
	{
		const auto found = m_tile_to_frame.find(tile_id);
		if (found == m_tile_to_frame.end())
		{
			return;
		}
		m_atlas.draw_scaled(target, found->second, dest);
	}

} // namespace hb::client
