#pragma once

#include "item_catalog.h" // pack_atlas_sprite (the default masked sprite)

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace hb::client
{

	class asset_archives;

	// Pixel-perfect hit-testing for item ICONS - the item analog of entity_hitmask. One instance decodes one
	// atlas sprite (pack icons by default, or the equip-doll frames) once, lazily, into per-frame CPU masks.
	class item_hitmask
	{
	public:
		// Loads `sprite_index` of the atlas group once (e.g. "sprites/item_atlases"); cheap after the first call.
		// False, and every hit_test misses, when the group cannot be read.
		bool ensure_loaded(const asset_archives& archives, std::string_view prefix,
		                   std::size_t sprite_index = item_catalog::pack_atlas_sprite);

		// The frame's draw pivot + size, for a broad-phase rect gate and to clamp a drag (false when unknown).
		[[nodiscard]] bool frame_bounds(int frame_index, int& pivot_x, int& pivot_y, int& width,
		                                int& height) const;

		// The box of the frame's solid pixels, draw-origin-relative (pivot folded in), [left,right) x [top,bottom)
		// - so a stack badge hugs the art. False when unknown, unloaded or fully transparent.
		[[nodiscard]] bool content_bounds(int frame_index, int& left, int& top, int& right, int& bottom) const;

		// True when the cursor, relative to the icon's draw origin (before the pivot), lands within `margin`
		// pixels (Chebyshev) of a solid pixel. Mirrors entity_hitmask::hit_test.
		[[nodiscard]] bool hit_test(int frame_index, int rel_x, int rel_y, int margin) const;

	private:
		struct frame_mask
		{
			int width = 0;
			int height = 0;
			int pivot_x = 0;
			int pivot_y = 0;
			std::vector<std::uint8_t> solid; // width*height, 1 = solid (alpha over threshold)
			// tightest box of solid pixels, frame-local, right/bottom exclusive; meaningless unless has_solid
			bool has_solid = false;
			int solid_left = 0;
			int solid_top = 0;
			int solid_right = 0;
			int solid_bottom = 0;
		};

		bool m_attempted = false; // load is one-shot: ensure_loaded has run (success or failure)
		bool m_usable = false;
		std::vector<frame_mask> m_frames; // by pack-sprite frame index
	};

} // namespace hb::client
