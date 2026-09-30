#include "shared/game/pathfinding.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <queue>
#include <unordered_map>

namespace hb::shared::game
{
	namespace
	{

		// Integer step costs: 10 per orthogonal step, 14 per diagonal (~10*sqrt(2)), so the octile heuristic
		// stays admissible with whole-number arithmetic (no float drift across client/server).
		constexpr int cost_orthogonal = 10;
		constexpr int cost_diagonal = 14;

		// The 8 neighbour offsets (clockwise from north); diagonals are the ones with both axes non-zero.
		constexpr int neighbour_count = 8;

		// a diagonal step stands in for one step on each of two axes
		constexpr int axes_per_diagonal = 2;

		// a map key holds x in its high half and y in its low 32 bits
		constexpr int key_y_bits = std::numeric_limits<std::uint32_t>::digits;
		constexpr std::array<int, neighbour_count> neighbour_dx = {0, 1, 1, 1, 0, -1, -1, -1};
		constexpr std::array<int, neighbour_count> neighbour_dy = {-1, -1, 0, 1, 1, 1, 0, -1};

		[[nodiscard]] int octile_distance(int x, int y, int goal_x, int goal_y)
		{
			const int dx = std::abs(goal_x - x);
			const int dy = std::abs(goal_y - y);
			// D*(dx+dy) + (D2 - 2D)*min(dx,dy), with D=10, D2=14
			return cost_orthogonal * (dx + dy) + (cost_diagonal - axes_per_diagonal * cost_orthogonal) * std::min(dx, dy);
		}

		// Pack/unpack an in-bounds tile into a 64-bit map key (all keyed tiles are walkable, hence >= 0).
		[[nodiscard]] std::int64_t pack(int x, int y)
		{
			return (static_cast<std::int64_t>(x) << key_y_bits) | static_cast<std::int64_t>(static_cast<std::uint32_t>(y));
		}

		[[nodiscard]] tile_coord unpack(std::int64_t key)
		{
			return tile_coord{static_cast<int>(key >> key_y_bits),
			                  static_cast<int>(static_cast<std::uint32_t>(key & 0xffffffffLL))};
		}

		struct open_node
		{
			int f = 0; // g + heuristic
			int g = 0; // cost from start
			int x = 0;
			int y = 0;
		};

		// Min-heap by f; ties prefer the larger g (closer to the goal) so the frontier pushes forward.
		struct open_greater
		{
			[[nodiscard]] bool operator()(const open_node& a, const open_node& b) const
			{
				if (a.f != b.f)
					return a.f > b.f;
				return a.g < b.g;
			}
		};

	} // namespace

	std::vector<tile_coord> find_path(const passability& map, tile_coord start, tile_coord goal,
	                                  const path_options& options)
	{
		if (start == goal)
		{
			return {};
		}

		std::priority_queue<open_node, std::vector<open_node>, open_greater> open;
		std::unordered_map<std::int64_t, int> g_score;       // best known cost from start
		std::unordered_map<std::int64_t, std::int64_t> came_from; // node key -> parent key

		const std::int64_t start_key = pack(start.x, start.y);
		g_score[start_key] = 0;
		open.push(open_node{octile_distance(start.x, start.y, goal.x, goal.y), 0, start.x, start.y});

		// Track the reached tile closest to the goal (for the partial-path fallback). Tie-break on lower g
		// so the partial path is also the cheapest way to that closest tile.
		std::int64_t best_key = start_key;
		int best_h = octile_distance(start.x, start.y, goal.x, goal.y);
		int best_g = 0;

		bool reached_goal = false;
		int expanded = 0;

		while (!open.empty())
		{
			const open_node current = open.top();
			open.pop();
			const std::int64_t current_key = pack(current.x, current.y);

			// lazy deletion: skip stale heap entries superseded by a cheaper path
			const auto known = g_score.find(current_key);
			if (known != g_score.end() && current.g > known->second)
			{
				continue;
			}

			const int h = octile_distance(current.x, current.y, goal.x, goal.y);
			if (h < best_h || (h == best_h && current.g < best_g))
			{
				best_h = h;
				best_g = current.g;
				best_key = current_key;
			}

			if (current.x == goal.x && current.y == goal.y)
			{
				reached_goal = true;
				break;
			}
			if (expanded >= options.max_expanded_nodes)
			{
				break; // budget spent: fall back to the best partial path
			}
			++expanded;

			for (int n = 0; n < neighbour_count; ++n)
			{
				const int nx = current.x + neighbour_dx[n];
				const int ny = current.y + neighbour_dy[n];
				if (!map.is_walkable(nx, ny))
				{
					continue; // faithful corner-cutting: only the target tile must be open
				}
				const bool diagonal = neighbour_dx[n] != 0 && neighbour_dy[n] != 0;
				const int tentative_g = current.g + (diagonal ? cost_diagonal : cost_orthogonal);
				const std::int64_t neighbour_key = pack(nx, ny);
				const auto existing = g_score.find(neighbour_key);
				if (existing == g_score.end() || tentative_g < existing->second)
				{
					g_score[neighbour_key] = tentative_g;
					came_from[neighbour_key] = current_key;
					open.push(open_node{tentative_g + octile_distance(nx, ny, goal.x, goal.y), tentative_g,
					                    nx, ny});
				}
			}
		}

		std::int64_t end_key = start_key;
		if (reached_goal)
		{
			end_key = pack(goal.x, goal.y);
		}
		else if (options.allow_partial)
		{
			end_key = best_key;
		}
		if (end_key == start_key)
		{
			return {}; // no progress possible (boxed in, or partial disabled and goal unreachable)
		}

		// reconstruct start -> end by walking parents back, then reverse; drop the start tile
		std::vector<tile_coord> path;
		std::int64_t key = end_key;
		while (key != start_key)
		{
			path.push_back(unpack(key));
			const auto parent = came_from.find(key);
			if (parent == came_from.end())
			{
				break; // defensive: should not happen for a reachable end
			}
			key = parent->second;
		}
		std::reverse(path.begin(), path.end());
		return path;
	}

	tile_coord next_step_toward(const passability& map, tile_coord from, tile_coord to)
	{
		if (from == to)
		{
			return from;
		}
		int best_h = std::numeric_limits<int>::max();
		tile_coord best = from;
		for (int n = 0; n < neighbour_count; ++n)
		{
			const int nx = from.x + neighbour_dx[n];
			const int ny = from.y + neighbour_dy[n];
			if (!map.is_walkable(nx, ny))
			{
				continue;
			}
			const int h = octile_distance(nx, ny, to.x, to.y);
			if (h < best_h)
			{
				best_h = h;
				best = tile_coord{nx, ny};
			}
		}
		return best;
	}

} // namespace hb::shared::game
