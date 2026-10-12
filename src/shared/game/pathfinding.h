#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace hb::shared::game
{

	// Integer step costs: 10 per orthogonal step, 14 per diagonal (~10*sqrt(2)), so the octile heuristic
	// stays admissible with whole-number arithmetic (no float drift across client/server).
	inline constexpr int path_cost_orthogonal = 10;
	inline constexpr int path_cost_diagonal = 14;

	// a map key holds x in its high half and y in its low 32 bits
	inline constexpr int path_key_y_bits = std::numeric_limits<std::uint32_t>::digits;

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

	// The pathfinder's admissible heuristic: the cheapest 8-way step cost between two tiles on an open grid.
	[[nodiscard]] constexpr int octile_distance(int x, int y, int goal_x, int goal_y)
	{
		const int dx = x > goal_x ? x - goal_x : goal_x - x;
		const int dy = y > goal_y ? y - goal_y : goal_y - y;
		const int diagonal_steps = dx < dy ? dx : dy;
		const int straight_steps = (dx > dy ? dx : dy) - diagonal_steps;
		return path_cost_diagonal * diagonal_steps + path_cost_orthogonal * straight_steps;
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

	// One entry of find_path's open list.
	struct path_open_node
	{
		int f = 0; // g + heuristic
		int g = 0; // cost from start
		int x = 0;
		int y = 0;
	};

	// Min-heap by f; ties prefer the larger g (closer to the goal) so the frontier pushes forward.
	struct path_open_greater
	{
		[[nodiscard]] bool operator()(const path_open_node& a, const path_open_node& b) const
		{
			if (a.f != b.f)
				return a.f > b.f;
			return a.g < b.g;
		}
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

	// What one find_path search cost, for a caller that reports it.
	struct path_search_cost
	{
		int expanded_nodes = 0;
		bool budget_spent = false; // the search stopped at max_expanded_nodes, short of an answer
	};

	// 8-connected A* (octile, costs 10/14) with 1999's corner-cutting. Returns the tiles to step through, excluding
	// start and ending at goal (or, with allow_partial, the nearest reachable tile); empty when there is no step.
	// `cost`, when given, is filled with what the search spent.
	[[nodiscard]] std::vector<tile_coord> find_path(const passability& map, tile_coord start, tile_coord goal,
	                                                const path_options& options = {},
	                                                path_search_cost* cost = nullptr);

	// Working storage a caller keeps between searches, so a search allocates nothing once it is warm: one note
	// per tile of the largest map it was prepared for, made stale wholesale by the next prepare(). Tiles outside
	// the prepared size are a wall. Owned by one caller, used by one search at a time.
	class path_scratch
	{
	public:
		// Sizes it for a map and starts a new search; call before every find_path that is handed it.
		void prepare(int width, int height);

		// --- what the search reads and writes ---
		[[nodiscard]] bool covers(int x, int y) const;
		[[nodiscard]] const int* cost_of(int x, int y) const;
		void note(tile_coord node, int cost, tile_coord parent);
		void note_start(tile_coord node);
		[[nodiscard]] bool parent_of(tile_coord node, tile_coord& parent) const;
		[[nodiscard]] std::vector<path_open_node>& open()
		{
			return m_open;
		}

	private:
		[[nodiscard]] std::size_t index_of(int x, int y) const
		{
			return static_cast<std::size_t>(y) * static_cast<std::size_t>(m_width) + static_cast<std::size_t>(x);
		}

		int m_width = 0;
		int m_height = 0;
		std::vector<int> m_cost;                // best known cost from start
		std::vector<tile_coord> m_parent;       // the node each was reached from (the start: itself)
		std::vector<std::uint32_t> m_noted_in;  // the search that wrote the two above
		std::uint32_t m_search = 0;
		std::vector<path_open_node> m_open;
	};

	// The same search on the caller's scratch (prepared for the map): the same nodes in the same order, so the
	// same path, tile for tile, as the overload above.
	[[nodiscard]] std::vector<tile_coord> find_path(const passability& map, tile_coord start, tile_coord goal,
	                                                path_scratch& scratch, const path_options& options = {},
	                                                path_search_cost* cost = nullptr);

	// Which walkable tiles can reach which, by find_path's own step rule: built once for a static map, so a goal
	// no search could reach is known without searching for it.
	class region_map
	{
	public:
		static constexpr std::uint32_t no_region = 0; // not walkable, or off the map

		void build(const passability& map, int width, int height);
		[[nodiscard]] std::uint32_t region_of(int x, int y) const;
		[[nodiscard]] std::uint32_t region_count() const
		{
			return m_region_count;
		}
		// True only when no path from start to goal can exist.
		[[nodiscard]] bool unreachable(tile_coord start, tile_coord goal) const;

	private:
		[[nodiscard]] std::size_t index_of(int x, int y) const
		{
			return static_cast<std::size_t>(y) * static_cast<std::size_t>(m_width) + static_cast<std::size_t>(x);
		}

		int m_width = 0;
		int m_height = 0;
		std::vector<std::uint32_t> m_region;
		std::uint32_t m_region_count = 0;
	};

	// Greedy single step from `from` toward `to`: the walkable 8-neighbour that most reduces the octile
	// distance to `to`, or `from` itself when boxed in. A cheap fallback / NPC nudge, not a full path.
	[[nodiscard]] tile_coord next_step_toward(const passability& map, tile_coord from, tile_coord to);

} // namespace hb::shared::game
