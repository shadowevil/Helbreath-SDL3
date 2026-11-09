#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "shared/game/tile_geometry.h" // tile_pixels

namespace hb::client::water_bake
{
	// The CPU half of the water chunk bake (HB-0714), free of the renderer and the map so it runs on a worker:
	// tile kinds around one 8x8-tile chunk in, the chunk's RGBA out (red = soft water mask, green = how much shore foam
	// is allowed, blue = signed shore distance, 128 at the waterline, alpha = room to the nearest edge). The rule is
	// the preview's bake_patch (plans/completed/water_and_fish.md sect. 2).

	inline constexpr int chunk_tiles = 8;  // small chunks: one bake stays short and a new view row needs few
	inline constexpr int tile_px = hb::shared::game::tile_pixels;
	inline constexpr int chunk_px = chunk_tiles * tile_px;
	// whole tiles around the chunk that reach its pixels (the bake's 48 px margin): a chunk with only clean water this
	// far out has no shore in it
	inline constexpr int shore_pad_tiles = 2;
	// whole tiles read around the chunk: the water-body pass must see a pocket's whole extent to judge it the same way
	// in every chunk (water_bake.cpp, body_edge_zone_px)
	inline constexpr int input_pad_tiles = 4;
	inline constexpr int input_tiles = chunk_tiles + 2 * input_pad_tiles;
	inline constexpr std::size_t tile_pixel_count = static_cast<std::size_t>(tile_px) * tile_px;
	inline constexpr std::size_t rgba_bytes = 4;
	// Alpha codes, the pixel's class (water_shader.h decodes them, keep in step): a sticky pixel (a dry tile, a solid
	// painted pixel) is 0, a front object 1, any other pixel that is not water (shore, bank) 2, and a water pixel
	// alpha_room_base plus its room to the nearest sticky pixel over the next alpha_room_levels levels, up to
	// room_cap_px, truncated so the room is never overstated. The cap must pass the largest ripple offset plus the
	// shader's edge clearance (water_surface.cpp checks), so open water saturates and never clamps.
	inline constexpr std::uint8_t alpha_sticky = 0;
	inline constexpr std::uint8_t alpha_front = 1;
	inline constexpr std::uint8_t alpha_shore = 2;
	inline constexpr std::uint8_t alpha_room_base = 3;
	inline constexpr float alpha_room_levels = 252.0f;
	inline constexpr float room_cap_px = 16.0f;
	// tile mask pixel bits
	inline constexpr std::uint8_t mask_water = 1; // the pixel is water
	inline constexpr std::uint8_t mask_foam = 2;  // painted tiles only: water or shore, so foam may form; clear = solid
	inline constexpr std::uint8_t mask_front = 4; // painted tiles only: an object in front of the water (no foam bit)

	enum class tile_water : std::uint8_t
	{
		dry,   // no water flag
		clean, // a clean water tile: water edge to edge
		rocky, // a rocky water tile: only its blue-grey pixels
		painted, // a hand-painted tile: exactly its painted pixels, no rule
	};

	struct bake_input
	{
		// input_tiles x input_tiles, row-major, from (chunk tile - input_pad_tiles); clamped at the map edge
		std::array<tile_water, static_cast<std::size_t>(input_tiles) * input_tiles> tiles{};
		// per rocky or painted tile, in the same row-major order: mask_water where the tile is water (rocky: its
		// blue-grey art, painted: its painted pixels); painted tiles also carry mask_foam where foam may form and
		// mask_front on objects in front of the water
		std::vector<std::array<std::uint8_t, tile_pixel_count>> tile_masks;
		// same layout as `tiles`: 1 where the tile's water edges get no foam (a canal's near lip, its waterline hidden)
		std::array<std::uint8_t, static_cast<std::size_t>(input_tiles) * input_tiles> no_foam{};
	};

	// chunk_px x chunk_px RGBA (alpha full). Pure: safe on any thread.
	[[nodiscard]] std::vector<std::uint8_t> bake(const bake_input& input);

	// The fish's CPU copy of a baked chunk (HB-0721): signed px to the waterline (blue, decoded as water_shader.h
	// mask_of does) per field_cell_px square, the cell's minimum so it never overstates the water. A sticky pixel
	// (a solid object, dry land) reads as the far bank end; a front object keeps its distance (fish pass under it).
	inline constexpr int field_cell_px = 4;
	inline constexpr int field_cells = chunk_px / field_cell_px; // per chunk side: 64 at 256 px chunks
	static_assert(field_cells * field_cell_px == chunk_px, "a field cell must tile the chunk exactly");
	inline constexpr std::int8_t field_open_water = 32; // a deep chunk: the bake's full reach into the water
	inline constexpr std::int8_t field_far_bank = -16;  // dry land, sticky pixels, a chunk not baked yet
	[[nodiscard]] std::vector<std::int8_t> steer_field(const std::vector<std::uint8_t>& rgba);
}
