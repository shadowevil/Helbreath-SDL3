#pragma once

#include "item_catalog.h" // inventory_atlas_sprite (the default masked sheet)
#include "shadow.h"       // shadow_caster::contact_shape, the ground contact grass presses with

#include "shared/util/claude_testing.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace hb::client
{

	class asset_archives;

	// Pixel-perfect hit-testing for item ICONS - the item analog of entity_hitmask. One instance decodes one
	// atlas sprite (inventory icons by default, or the equip-doll frames) once, lazily, into per-frame CPU masks.
	class item_hitmask
	{
	public:
		// Loads the item atlas sheet in slot `sprite_index` (item_catalog's named sheets) once; cheap after the first
		// call. False, and every hit_test misses, when the sheet cannot be read.
		bool ensure_loaded(const asset_archives& archives,
		                   std::size_t sprite_index = item_catalog::inventory_atlas_sprite);

		// The frame's draw pivot + size, for a broad-phase rect gate and to clamp a drag (false when unknown).
		[[nodiscard]] bool frame_bounds(int frame_index, int& pivot_x, int& pivot_y, int& width,
		                                int& height) const;

		// The box of the frame's solid pixels, draw-origin-relative (pivot folded in), [left,right) x [top,bottom)
		// - so a stack badge hugs the art. False when unknown, unloaded or fully transparent.
		[[nodiscard]] bool content_bounds(int frame_index, int& left, int& top, int& right, int& bottom) const;

		// True when the cursor, relative to the icon's draw origin (before the pivot), lands within `margin`
		// pixels (Chebyshev) of a solid pixel. Mirrors entity_hitmask::hit_test.
		[[nodiscard]] bool hit_test(int frame_index, int rel_x, int rel_y, int margin) const;

		// The frame's solid pixels as a ground contact (HB-0745: an item lying on the grass presses it), draw-origin-
		// relative like a body's; built on first ask and stable while this mask lives. nullptr when unknown or empty.
		[[nodiscard]] const shadow_caster::contact_shape* contact_shape_of(int frame_index) const;

#ifdef DEF_CLAUDE_TESTING
		// The solid pixel nearest the art's centre that `accepts` (draw-origin-relative, like hit_test's cursor), so
		// the bridge aims a press at the art itself (HB-0718). False when no solid pixel is accepted.
		[[nodiscard]] bool find_solid_point(int frame_index, const std::function<bool(int, int)>& accepts, int& rel_x,
		                                    int& rel_y) const;
#endif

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
		std::vector<frame_mask> m_frames; // by inventory-sprite frame index
		// contact_shape_of's shapes by frame, sized once at load so a returned pointer never moves
		mutable std::vector<std::optional<shadow_caster::contact_shape>> m_contacts;
	};

} // namespace hb::client
