#include "item_hitmask.h"

#include "item_catalog.h"

#include "shared/game/pak.h"
#include "shared/util/log.h"

#include <stb/stb_image.h>

#include <algorithm>
#include <utility>

namespace hb::client
{
namespace
{

// Alpha above this counts as a solid, hittable pixel; below it (transparent / faint anti-aliased edge) is
// not part of the silhouette. Matches creature_hitmask's threshold so item + creature hit-testing agree.
constexpr int alpha_solid_threshold = 16;

} // namespace

bool item_hitmask::ensure_loaded(const std::filesystem::path& atlas_pak)
{
	if (m_attempted)
	{
		return m_usable;
	}
	m_attempted = true;
	try
	{
		const hb::shared::pak::pak_file pak = hb::shared::pak::load(atlas_pak);
		if (item_catalog::pack_atlas_sprite >= pak.sprites.size())
		{
			log::warning("item_hitmask: {} has no pack sprite (slot {})", atlas_pak.string(),
			             item_catalog::pack_atlas_sprite);
			return false;
		}
		const hb::shared::pak::sprite& sheet = pak.sprites[item_catalog::pack_atlas_sprite];
		int sheet_w = 0;
		int sheet_h = 0;
		int channels = 0;
		stbi_uc* pixels = stbi_load_from_memory(sheet.image_data.data(),
		                                        static_cast<int>(sheet.image_data.size()), &sheet_w, &sheet_h,
		                                        &channels, 4);
		m_frames.reserve(sheet.frames.size());
		for (const hb::shared::pak::sprite_frame& frame : sheet.frames)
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
		if (pixels != nullptr)
		{
			stbi_image_free(pixels);
		}
		m_usable = true;
	}
	catch (const std::exception& error)
	{
		log::warning("item_hitmask: failed to load {}: {}", atlas_pak.string(), error.what());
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
