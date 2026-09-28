#include "item_hitmask.h"

#include "asset_archives.h"
#include "item_catalog.h"

#include "shared/game/sprite_sheet.h"
#include "shared/util/log.h"

#include <algorithm>
#include <utility>
#include <vector>

namespace hb::client
{
	namespace
	{

		// Alpha above this counts as a solid, hittable pixel; below it (transparent / faint anti-aliased edge) is
		// not part of the silhouette. Matches entity_hitmask's threshold so item + entity hit-testing agree.
		constexpr int alpha_solid_threshold = 16;

	} // namespace

	bool item_hitmask::ensure_loaded(const asset_archives& archives, std::string_view prefix,
	                                 std::size_t sprite_index)
	{
		if (m_attempted)
		{
			return m_usable;
		}
		m_attempted = true;
		const std::vector<loaded_sprite> atlas = archives.load_group(prefix);
		if (sprite_index >= atlas.size() || atlas[sprite_index].empty())
		{
			log::warning("item_hitmask: group '{}' has no sprite at slot {}", std::string(prefix), sprite_index);
			return false;
		}
		{
			const loaded_sprite& sheet = atlas[sprite_index];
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
							const std::size_t src = (static_cast<std::size_t>(src_y) * sheet_w + src_x) * 4;
							if (pixels[src + 3] > alpha_solid_threshold)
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

} // namespace hb::client
