#pragma once

#include <cstdint>

namespace hb::shared::sprite_sheet
{

	// The sprite-sheet art format: many FRAMES packed into one image, each a rect plus a pivot, as the original
	// Helbreath format (PAKLib) stores it: { u16 x, y, w, h; i16 pivot_x, pivot_y } (12 bytes).

	// The reference implementation's cap on one sheet's frames; tile_geometry.h static_asserts both runtime strides
	// under it, but no loader checks a sheet.
	inline constexpr std::uint32_t max_frames = 1000;

	struct sprite_frame
	{
		std::uint16_t x = 0;
		std::uint16_t y = 0;
		std::uint16_t width = 0; // ATLAS sample rect (the stored 12-byte frame record)
		std::uint16_t height = 0;
		std::int16_t pivot_x = 0;
		std::int16_t pivot_y = 0;
		// LOGICAL layout size, smaller than the atlas rect for HD-baked art; 0 = unset (== atlas). Filled by the CLIENT
		// at load, never stored in the sheet.
		std::uint16_t design_width = 0;
		std::uint16_t design_height = 0;

		// LOGICAL on-screen size (design size when baked HD, else atlas): layout MUST measure with these, the single home
		// of the design/atlas fallback.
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
