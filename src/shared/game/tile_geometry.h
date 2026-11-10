#pragma once

#include "shared/game/sprite_sheet.h"

#include <cstdint>

namespace hb::shared::game
{

	// RUNTIME TILE AND OBJECT ART GEOMETRY: cell size, sheet strides and id -> (sprite, frame) arithmetic. The
	// converter-era registry classes that once sat beside it are retired (HB-0110).

	// Ground-tile side length in pixels: every runtime tile cell is 32x32 and the client renders tiles at this
	// native size. One name for the "why 32" so the tile renderers share it instead of each declaring their own.
	inline constexpr int tile_pixels = 32;

	// THE TWO RESERVED IDS: both id spaces are 1-based and 0 means "nothing here", free constants a renderer tests
	// for none with
	inline constexpr std::uint16_t tile_id_none = 0;
	inline constexpr std::uint16_t object_display_id_none = 0;

	// Runtime tile art layout: tiles packed in tile_id order, tiles_per_sheet frames per sprite, so an id resolves to
	// its cell by arithmetic. THE STRIDE IS BAKED INTO THE ART - it moves only with a re-bake of the tile pak.
	inline constexpr std::uint16_t tiles_per_sheet = 1000;

	struct tile_sheet_cell
	{
		std::uint16_t sprite = 0;
		std::uint16_t frame = 0;
	};

	// Maps a 1-based tile_id to its cell in the runtime tile pak. tile_id 0 (none) is not a valid
	// argument - callers skip "no tile" cells before resolving art.
	[[nodiscard]] inline tile_sheet_cell tile_sheet_cell_of(std::uint16_t tile_id)
	{
		const std::uint16_t index = static_cast<std::uint16_t>(tile_id - 1);
		return tile_sheet_cell{static_cast<std::uint16_t>(index / tiles_per_sheet),
		                       static_cast<std::uint16_t>(index % tiles_per_sheet)};
	}

	// Runtime object art layout, mirroring the tiles in display_id order with a smaller stride (objects are larger);
	// baked into the art the same way.
	inline constexpr std::uint16_t objects_per_sheet = 256;
	static_assert(tiles_per_sheet <= hb::shared::sprite_sheet::max_frames &&
	                  objects_per_sheet <= hb::shared::sprite_sheet::max_frames,
	              "a runtime sheet stride must fit the sprite sheet frame cap");

	struct object_sheet_cell
	{
		std::uint16_t sprite = 0;
		std::uint16_t frame = 0;
	};

	// Maps a 1-based display_id to its cell in the runtime object pak. display_id 0 (none) is not a
	// valid argument - callers skip "no object" cells before resolving art. The client draws an id listed in
	// data/object_art.json from its own sheet instead (HB-0722); the cell stays for the tools that read it.
	[[nodiscard]] inline object_sheet_cell object_sheet_cell_of(std::uint16_t display_id)
	{
		const std::uint16_t index = static_cast<std::uint16_t>(display_id - 1);
		return object_sheet_cell{static_cast<std::uint16_t>(index / objects_per_sheet),
		                         static_cast<std::uint16_t>(index % objects_per_sheet)};
	}

} // namespace hb::shared::game
