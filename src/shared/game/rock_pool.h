#pragma once

#include "shared/game/map_file.h"
#include "shared/game/pathfinding.h"

#include <cstdint>
#include <span>
#include <vector>

namespace hb::shared::game
{

	// HB-0676: the dungeon rock spawner's eligible pool, computed from a map's terrain at load and never stored. A port of
	// src/tools/scripts/render_walkability.py (narrow_rocks, pool_cap), so the render tool and the server agree. Only the
	// file's terrain bits are read (blocked, water): a placed object's footprint is the placement's check, not the pool's.

	// A walkable pocket smaller than this is unreachable decoration (4-connected component, tiles).
	inline constexpr int rock_pool_min_component_tiles = 100;
	// The narrowest walkable run through a tile over the four axes; 2-wide corridors and tunnels are left out (user rule).
	inline constexpr int rock_pool_min_passage_width = 3;
	// A pool tile lies inside a fully walkable square of this side. A gap at a knight's-move slope crosses none of the four
	// width axes (it measures 4+ on each), so only a square clearance keeps rocks out of slanted two-wide passages.
	inline constexpr int rock_pool_clearance_square = 3;
	// A pool tile lies FARTHER than this (Euclidean tiles) from every teleport exit tile and fixed arrival tile.
	inline constexpr int rock_pool_entrance_clearance_tiles = 50;

	// density 0-100 is a percentage of the full cap; the full cap is 1/20 of the pool (density 100 = 5% live at once).
	inline constexpr int rock_density_scale = 100;
	inline constexpr int rock_pool_max_fraction_divisor = 20;

	// How many tiles survived each filter, in order, for the load line and the tests.
	struct rock_pool_counts
	{
		int wall_adjacent = 0;    // walkable with a blocked, non-water, in-bounds 4-neighbour
		int reachable = 0;        // ... in a component of rock_pool_min_component_tiles or more
		int not_choke = 0;        // ... and not an articulation point
		int wide_enough = 0;      // ... with passage width >= rock_pool_min_passage_width
		int roomy = 0;            // ... and inside a fully walkable rock_pool_clearance_square square
		int clear_of_entries = 0; // ... and past the entrance clearance: the pool
	};

	struct rock_pool
	{
		// Pool tiles as y * width + x, ascending.
		std::vector<int> tiles;
		rock_pool_counts counts;
	};

	// The eligible pool of `map`; `entry_tiles` are the map's teleport exit tiles and the fixed arrival tiles leading in.
	[[nodiscard]] rock_pool compute_rock_pool(const map_data& map, std::span<const tile_coord> entry_tiles);

	// Whether a tile is walkable / a wall by the file's terrain bits alone (out of bounds is neither).
	[[nodiscard]] bool rock_terrain_walkable(const map_data& map, int x, int y);
	[[nodiscard]] bool rock_terrain_wall(const map_data& map, int x, int y);

	// Every walkable tile whose removal splits its 4-connected component (iterative Tarjan), as a per-tile flag.
	[[nodiscard]] std::vector<std::uint8_t> rock_articulation_points(const map_data& map);

	// Per tile: the narrowest walkable run through it over the four axes (horizontal, vertical, both diagonals); 0 when
	// not walkable.
	[[nodiscard]] std::vector<int> rock_passage_widths(const map_data& map);

	// Per tile: 1 when some rock_pool_clearance_square square containing it is fully walkable (summed-area table).
	[[nodiscard]] std::vector<std::uint8_t> rock_clearance_squares(const map_data& map);

	// The map's live-rock cap: floor(pool * density / 100 / 20), integer arithmetic.
	[[nodiscard]] constexpr int rock_cap(int pool_size, int density)
	{
		return pool_size * density / (rock_density_scale * rock_pool_max_fraction_divisor);
	}

} // namespace hb::shared::game
