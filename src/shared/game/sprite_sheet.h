#pragma once

#include <cstdint>

namespace hb::shared::sprite_sheet
{

	// The sprite-sheet art format: a sheet packs many FRAMES into one image, each frame a rect on that
	// image plus a pivot. sprite_frame is the descriptor the whole client renderer measures and draws
	// from - asset_archives parses the sprite payload inside each .hba into these frames (the .hba is only
	// the outer container; this frame layout is the original Helbreath sprite format, reference: PAKLib).
	// Per-sheet frame record as stored: { u16 x, y, w, h; i16 pivot_x, pivot_y } (12 bytes).

	// Sanity cap carried over from the reference implementation: the most frames one sheet may hold.
	// NOTHING ENFORCES IT, and nothing reads it. No loader compares a sheet's frame count against it, and
	// the "must stay <= max_frames" note on tiles_per_sheet / objects_per_sheet (shared/game/tile_geometry.h)
	// is a convention kept by hand - those are plain literals with no static_assert behind them. So this is
	// the RECORDED reference limit, not a checked one; a sheet that exceeds it is refused by nothing here.
	inline constexpr std::uint32_t max_frames = 1000;

	struct sprite_frame
	{
		std::uint16_t x = 0;
		std::uint16_t y = 0;
		std::uint16_t width = 0; // ATLAS sample rect (the stored 12-byte frame record)
		std::uint16_t height = 0;
		std::int16_t pivot_x = 0;
		std::int16_t pivot_y = 0;
		// LOGICAL layout size: the on-screen footprint of this frame, SMALLER than the atlas rect when the art
		// was baked HD (a denser atlas sampled into a design-sized destination). 0 means "unset" -> treat as
		// == atlas. NOT stored in the sheet (it stays resolution-agnostic, original byte layout): the CLIENT
		// fills it in at load as atlas / its UI bake-density. Pure-art tools and the world sheets never set it
		// (design == atlas, 1:1).
		std::uint16_t design_width = 0;
		std::uint16_t design_height = 0;

		// LOGICAL on-screen size for layout + draw destinations: the design size when baked HD, else the
		// atlas size. Layout MUST measure with these (never the raw atlas width/height) so HD-baked chrome
		// keeps the same footprint as its 1x equivalent. This is the single home of the design/atlas fallback.
		[[nodiscard]] std::uint16_t logical_width() const
		{
			return design_width != 0 ? design_width : width;
		}

		[[nodiscard]] std::uint16_t logical_height() const
		{
			return design_height != 0 ? design_height : height;
		}
	};

} // namespace hb::shared::sprite_sheet
