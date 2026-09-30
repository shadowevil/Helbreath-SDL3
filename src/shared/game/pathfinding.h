#pragma once

#include <vector>

namespace hb::shared::game
{

	// A tile on the world grid.
	struct tile_coord
	{
		int x = 0;
		int y = 0;
	};

	[[nodiscard]] constexpr bool operator==(tile_coord a, tile_coord b)
	{
		return a.x == b.x && a.y == b.y;
	}

	[[nodiscard]] constexpr bool operator!=(tile_coord a, tile_coord b)
	{
		return !(a == b);
	}

	// Chebyshev (king-move) distance between two tiles; the server's AOI and leash ranges are squares of it
	[[nodiscard]] constexpr int chebyshev_distance(int ax, int ay, int bx, int by)
	{
		const int dx = ax > bx ? ax - bx : bx - ax;
		const int dy = ay > by ? ay - by : by - ay;
		return dx > dy ? dx : dy;
	}

	// Passability oracle for the pathfinder: the client backs it with the static map (water blocks, unlike 1999),
	// the server with authoritative occupancy - one A*, one reachability model.
	class passability
	{
	public:
		virtual ~passability() = default;

		// May an entity stand on this tile? Out-of-bounds is not walkable (the world edge is a wall).
		[[nodiscard]] virtual bool is_walkable(int x, int y) const = 0;
	};

	struct path_options
	{
		// Cap on nodes expanded before the search gives up. Past this it returns the best partial path
		// found so far (to the reachable tile nearest the goal) rather than stalling on a huge/blocked map.
		int max_expanded_nodes = 20000;

		// When the goal itself is unreachable (blocked or walled off), still return a path to the reachable
		// tile CLOSEST to the goal instead of nothing. Matches "walk as far toward it as you can".
		bool allow_partial = true;
	};

	// 8-connected A* (octile, costs 10/14) with 1999's corner-cutting. Returns the tiles to step through, excluding
	// start and ending at goal (or, with allow_partial, the nearest reachable tile); empty when there is no step.
	[[nodiscard]] std::vector<tile_coord> find_path(const passability& map, tile_coord start, tile_coord goal,
	                                                const path_options& options = {});

	// Greedy single step from `from` toward `to`: the walkable 8-neighbour that most reduces the octile
	// distance to `to`, or `from` itself when boxed in. A cheap fallback / NPC nudge, not a full path.
	[[nodiscard]] tile_coord next_step_toward(const passability& map, tile_coord from, tile_coord to);

} // namespace hb::shared::game
