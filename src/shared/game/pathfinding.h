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

	// Chebyshev (king-move) distance between two tiles: the larger of the two axis deltas. The server's
	// AOI / leash ranges are squares of this radius. Branch-based and constexpr so the header pulls in no
	// extra includes (no <cstdlib>/<algorithm>).
	[[nodiscard]] constexpr int chebyshev_distance(int ax, int ay, int bx, int by)
	{
		const int dx = ax > bx ? ax - bx : bx - ax;
		const int dy = ay > by ? ay - by : by - ay;
		return dx > dy ? dx : dy;
	}

	// Passability oracle injected into the pathfinder. The CLIENT backs it with the static map (in-bounds
	// AND not blocked AND not water - our deviation from the 1999 model, which let water pass) plus any
	// known dynamic blocks; the SERVER backs it with authoritative tile occupancy. Same A*, different data,
	// so client prediction and server validation can never use a different reachability model.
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

	// 8-connected A* with the octile heuristic and integer step costs (10 orthogonal, 14 diagonal) and
	// FAITHFUL corner-cutting: a diagonal step does NOT require its two orthogonal neighbours to be open
	// (mirrors the 1999 movement, which let characters slip past wall corners).
	//
	// Returns the sequence of tiles to STEP THROUGH from `start` to `goal`, EXCLUDING start and ending at
	// goal - or, when allow_partial and the goal is unreachable, ending at the reachable tile nearest the
	// goal. Empty when already at the goal or no first step is possible. The start tile is always treated
	// as standable (the entity is already there) even if the oracle would call it blocked.
	[[nodiscard]] std::vector<tile_coord> find_path(const passability& map, tile_coord start, tile_coord goal,
	                                                const path_options& options = {});

	// Greedy single step from `from` toward `to`: the walkable 8-neighbour that most reduces the octile
	// distance to `to`, or `from` itself when boxed in. A cheap fallback / NPC nudge, not a full path.
	[[nodiscard]] tile_coord next_step_toward(const passability& map, tile_coord from, tile_coord to);

} // namespace hb::shared::game
