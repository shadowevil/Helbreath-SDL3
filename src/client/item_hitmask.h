#pragma once

#include "item_catalog.h" // pack_atlas_sprite (the default masked sprite)

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace hb::client
{

	class asset_archives;

	// Pixel-perfect hit-testing for item ICONS within item_atlases.pak - the item analog of entity_hitmask.
	// The renderer keeps only GPU textures and discards the pixels, so this decodes ONE chosen sprite of the atlas
	// (the pack icons by default, or the equip-doll frames for the character sheet) once, lazily, and keeps a
	// CPU-side "solid?" bit per pixel per frame, so the cursor can be tested against an item's ACTUAL silhouette
	// (not a bounding box), with a margin. One instance covers one atlas sprite; masks are built for every frame.
	class item_hitmask
	{
	public:
		// Lazily loads `sprite_index` of the item-atlas archive group ("<prefix>/NN") and builds a per-frame alpha
		// mask. Idempotent and cheap after the first call (it loads exactly once). Returns false (and stays unusable,
		// so every hit_test misses) when the group cannot be read. prefix is the atlas group (e.g. "sprites/item_atlases").
		bool ensure_loaded(const asset_archives& archives, std::string_view prefix,
		                   std::size_t sprite_index = item_catalog::pack_atlas_sprite);

		// The pack frame's draw pivot + atlas size (false when the frame index is unknown or nothing loaded).
		// The caller uses these for a cheap broad-phase rect gate before the per-pixel test, and to clamp a drag.
		[[nodiscard]] bool frame_bounds(int frame_index, int& pivot_x, int& pivot_y, int& width,
		                                int& height) const;

		// The bounding box of the frame's SOLID (opaque) pixels, in draw-origin-relative coordinates (add the
		// icon's draw x/y to get screen space) - i.e. the pivot is already folded in. left/top are inclusive,
		// right/bottom exclusive, so the visible art spans [left,right) x [top,bottom). Lets a stack-count badge
		// hug the actual art corner instead of the frame box (which may pad far past the silhouette). False when
		// the frame is unknown, nothing loaded, or the frame is fully transparent.
		[[nodiscard]] bool content_bounds(int frame_index, int& left, int& top, int& right, int& bottom) const;

		// True when (rel_x, rel_y) - the cursor RELATIVE to the icon's draw origin (the x,y passed to
		// sprite::draw, before the frame pivot) - lands within `margin` pixels (Chebyshev) of a solid pixel of
		// the pack frame. Mirrors entity_hitmask::hit_test.
		[[nodiscard]] bool hit_test(int frame_index, int rel_x, int rel_y, int margin) const;

	private:
		struct frame_mask
		{
			int width = 0;
			int height = 0;
			int pivot_x = 0;
			int pivot_y = 0;
			std::vector<std::uint8_t> solid; // width*height, 1 = solid (alpha over threshold)
			// tightest box of solid pixels, in frame-local columns/rows (right/bottom exclusive). has_solid is
			// false for a fully transparent frame (the box is then meaningless).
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
