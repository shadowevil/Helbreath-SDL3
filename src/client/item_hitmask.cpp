#include "item_hitmask.h"

#include "asset_archives.h"
#include "entity_hitmask.h" // the hitmask alpha threshold + RGBA layout, shared so item and entity agree
#include "item_catalog.h"
#include "renderer.h" // rgba_bytes_per_pixel

#include "shared/game/sprite_sheet.h"
#include "shared/util/log.h"

#include <algorithm>
#include <utility>
#include <vector>

namespace hb::client
{
	bool item_hitmask::ensure_loaded(const asset_archives& archives, std::size_t sprite_index)
	{
		if (m_attempted)
		{
			return m_usable;
		}
		m_attempted = true;
		const loaded_sprite atlas = archives.load_sprite(item_catalog::atlas_sheet_path(sprite_index));
		if (atlas.empty())
		{
			log::warning("item_hitmask: no item atlas sheet '{}'", item_catalog::atlas_sheet_path(sprite_index));
			return false;
		}
		{
			const loaded_sprite& sheet = atlas;
			// the archive already handed back RGBA8 pixels - no PNG decode
			const std::uint8_t* pixels = sheet.rgba.data();
			const int sheet_w = sheet.width;
			const int sheet_h = sheet.height;
			m_frames.reserve(sheet.frames.size());
			for (const hb::shared::sprite_sheet::sprite_frame& frame : sheet.frames)
			{
				frame_mask mask;
				mask.width = frame.width;
				mask.height = frame.height;
				mask.pivot_x = frame.pivot_x;
				mask.pivot_y = frame.pivot_y;
				mask.solid.assign(static_cast<std::size_t>(frame.width) * frame.height, 0);
				int min_col = frame.width;
				int min_row = frame.height;
				int max_col = -1;
				int max_row = -1;
				if (pixels != nullptr)
				{
					for (int row = 0; row < frame.height; ++row)
					{
						const int src_y = frame.y + row;
						for (int col = 0; col < frame.width; ++col)
						{
							const int src_x = frame.x + col;
							if (src_x < 0 || src_y < 0 || src_x >= sheet_w || src_y >= sheet_h)
							{
								continue;
							}
							const std::size_t src =
								(static_cast<std::size_t>(src_y) * sheet_w + src_x) * rgba_bytes_per_pixel;
							if (pixels[src + hitmask_rgba_alpha_offset] > hitmask_alpha_solid_threshold)
							{
								mask.solid[static_cast<std::size_t>(row) * frame.width + col] = 1;
								min_col = std::min(min_col, col);
								min_row = std::min(min_row, row);
								max_col = std::max(max_col, col);
								max_row = std::max(max_row, row);
							}
						}
					}
				}
				if (max_col >= 0)
				{
					mask.has_solid = true;
					mask.solid_left = min_col;
					mask.solid_top = min_row;
					mask.solid_right = max_col + 1;    // exclusive
					mask.solid_bottom = max_row + 1;   // exclusive
				}
				m_frames.push_back(std::move(mask));
			}
			m_contacts.resize(m_frames.size());
			m_usable = true;
		}
		return m_usable;
	}

	bool item_hitmask::frame_bounds(int frame_index, int& pivot_x, int& pivot_y, int& width, int& height) const
	{
		if (!m_usable || frame_index < 0 || static_cast<std::size_t>(frame_index) >= m_frames.size())
		{
			return false;
		}
		const frame_mask& mask = m_frames[static_cast<std::size_t>(frame_index)];
		pivot_x = mask.pivot_x;
		pivot_y = mask.pivot_y;
		width = mask.width;
		height = mask.height;
		return true;
	}

	bool item_hitmask::content_bounds(int frame_index, int& left, int& top, int& right, int& bottom) const
	{
		if (!m_usable || frame_index < 0 || static_cast<std::size_t>(frame_index) >= m_frames.size())
		{
			return false;
		}
		const frame_mask& mask = m_frames[static_cast<std::size_t>(frame_index)];
		if (!mask.has_solid)
		{
			return false;
		}
		// fold the pivot in so the box is draw-origin-relative (the icon draws its content at origin + pivot)
		left = mask.pivot_x + mask.solid_left;
		top = mask.pivot_y + mask.solid_top;
		right = mask.pivot_x + mask.solid_right;
		bottom = mask.pivot_y + mask.solid_bottom;
		return true;
	}

	bool item_hitmask::hit_test(int frame_index, int rel_x, int rel_y, int margin) const
	{
		if (!m_usable || frame_index < 0 || static_cast<std::size_t>(frame_index) >= m_frames.size())
		{
			return false;
		}
		const frame_mask& mask = m_frames[static_cast<std::size_t>(frame_index)];
		// the icon draws at origin + pivot, so the cursor's pixel within the frame is rel - pivot
		const int mask_x = rel_x - mask.pivot_x;
		const int mask_y = rel_y - mask.pivot_y;
		for (int dy = -margin; dy <= margin; ++dy)
		{
			const int y = mask_y + dy;
			if (y < 0 || y >= mask.height)
			{
				continue;
			}
			for (int dx = -margin; dx <= margin; ++dx)
			{
				const int x = mask_x + dx;
				if (x < 0 || x >= mask.width)
				{
					continue;
				}
				if (mask.solid[static_cast<std::size_t>(y) * mask.width + x] != 0)
				{
					return true;
				}
			}
		}
		return false;
	}

#ifdef DEF_CLAUDE_TESTING
	bool item_hitmask::find_solid_point(int frame_index, const std::function<bool(int, int)>& accepts, int& rel_x,
	                                    int& rel_y) const
	{
		if (!m_usable || frame_index < 0 || static_cast<std::size_t>(frame_index) >= m_frames.size())
		{
			return false;
		}
		const frame_mask& mask = m_frames[static_cast<std::size_t>(frame_index)];
		if (!mask.has_solid)
		{
			return false;
		}
		const int centre_x = (mask.solid_left + mask.solid_right) / 2;
		const int centre_y = (mask.solid_top + mask.solid_bottom) / 2;
		struct candidate
		{
			int distance_sq = 0;
			int x = 0;
			int y = 0;
		};
		std::vector<candidate> candidates;
		for (int y = mask.solid_top; y < mask.solid_bottom; ++y)
		{
			for (int x = mask.solid_left; x < mask.solid_right; ++x)
			{
				if (mask.solid[static_cast<std::size_t>(y) * mask.width + x] != 0)
				{
					candidates.push_back({(x - centre_x) * (x - centre_x) + (y - centre_y) * (y - centre_y), x, y});
				}
			}
		}
		std::ranges::sort(candidates, {}, &candidate::distance_sq);
		for (const candidate& pixel : candidates)
		{
			if (accepts(mask.pivot_x + pixel.x, mask.pivot_y + pixel.y))
			{
				rel_x = mask.pivot_x + pixel.x;
				rel_y = mask.pivot_y + pixel.y;
				return true;
			}
		}
		return false;
	}
#endif

	const shadow_caster::contact_shape* item_hitmask::contact_shape_of(int frame_index) const
	{
		if (!m_usable || frame_index < 0 || static_cast<std::size_t>(frame_index) >= m_frames.size())
		{
			return nullptr;
		}
		const auto index = static_cast<std::size_t>(frame_index);
		std::optional<shadow_caster::contact_shape>& slot = m_contacts[index];
		if (!slot.has_value())
		{
			// measured once; an empty frame keeps an empty mask, so it is not measured again
			const frame_mask& mask = m_frames[index];
			shadow_caster::contact_shape& shape = slot.emplace();
			if (mask.has_solid)
			{
				shape.left = mask.pivot_x + mask.solid_left;
				shape.top = mask.pivot_y + mask.solid_top;
				shape.width = mask.solid_right - mask.solid_left;
				shape.height = mask.solid_bottom - mask.solid_top;
				shape.centre_x = shape.left + shape.width / 2;
				shape.mask.assign(static_cast<std::size_t>(shape.width) * shape.height, 0);
				for (int row = 0; row < shape.height; ++row)
				{
					for (int col = 0; col < shape.width; ++col)
					{
						shape.mask[static_cast<std::size_t>(row) * shape.width + col] =
							mask.solid[static_cast<std::size_t>(mask.solid_top + row) * mask.width + mask.solid_left + col];
					}
				}
			}
		}
		return slot->mask.empty() ? nullptr : &*slot;
	}

} // namespace hb::client
