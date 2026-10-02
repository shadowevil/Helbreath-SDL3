#include "shared/game/pathfinding.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <unordered_map>

namespace hb::shared::game
{
	// find_path's file-local steps: this file implements free functions only.
	namespace
	{

		[[nodiscard]] int octile_distance(int x, int y, int goal_x, int goal_y)
		{
			// a diagonal step stands in for one step on each of two axes
			constexpr int axes_per_diagonal = 2;

			const int dx = std::abs(goal_x - x);
			const int dy = std::abs(goal_y - y);
			// D*(dx+dy) + (D2 - 2D)*min(dx,dy), with D=10, D2=14
			return path_cost_orthogonal * (dx + dy) +
			       (path_cost_diagonal - axes_per_diagonal * path_cost_orthogonal) * std::min(dx, dy);
		}

		// Pack an in-bounds tile into a 64-bit map key (all keyed tiles are walkable, hence >= 0).
		[[nodiscard]] std::int64_t pack(int x, int y)
		{
			return (static_cast<std::int64_t>(x) << path_key_y_bits) | static_cast<std::int64_t>(static_cast<std::uint32_t>(y));
		}

		// The search's notes with no bounds known: hash maps, built and dropped by each search.
		class hashed_path_store
		{
		public:
			[[nodiscard]] bool covers(int, int) const
			{
				return true;
			}

			[[nodiscard]] const int* cost_of(int x, int y) const
			{
				const auto found = m_cost.find(pack(x, y));
				return found != m_cost.end() ? &found->second : nullptr;
			}

			void note(tile_coord node, int cost, tile_coord parent)
			{
				const std::int64_t key = pack(node.x, node.y);
				m_cost[key] = cost;
				m_parent[key] = parent;
			}

			void note_start(tile_coord node)
			{
				m_cost[pack(node.x, node.y)] = 0;
			}

			[[nodiscard]] bool parent_of(tile_coord node, tile_coord& parent) const
			{
				const auto found = m_parent.find(pack(node.x, node.y));
				if (found == m_parent.end())
				{
					return false;
				}
				parent = found->second;
				return true;
			}

			[[nodiscard]] std::vector<path_open_node>& open()
			{
				return m_open;
			}

		private:
			std::unordered_map<std::int64_t, int> m_cost;          // best known cost from start
			std::unordered_map<std::int64_t, tile_coord> m_parent; // node -> the node it was reached from
			std::vector<path_open_node> m_open;
		};

		// ONE search, whatever keeps its notes: the open list is a binary heap (push_heap / pop_heap, which is what
		// std::priority_queue is), so both stores expand the same nodes in the same order and return the same path.
		template <typename path_store>
		[[nodiscard]] std::vector<tile_coord> search_path(const passability& map, tile_coord start, tile_coord goal,
		                                                  const path_options& options, path_search_cost* cost,
		                                                  path_store& store)
		{
			if (cost != nullptr)
			{
				*cost = path_search_cost{};
			}
			if (start == goal || !store.covers(start.x, start.y))
			{
				return {};
			}

			std::vector<path_open_node>& open = store.open();
			open.clear();
			const path_open_greater later;
			store.note_start(start);
			open.push_back(path_open_node{octile_distance(start.x, start.y, goal.x, goal.y), 0, start.x, start.y});

			// Track the reached tile closest to the goal (for the partial-path fallback). Tie-break on lower g
			// so the partial path is also the cheapest way to that closest tile.
			tile_coord best = start;
			int best_h = octile_distance(start.x, start.y, goal.x, goal.y);
			int best_g = 0;

			bool reached_goal = false;
			bool budget_spent = false;
			int expanded = 0;

			while (!open.empty())
			{
				std::pop_heap(open.begin(), open.end(), later);
				const path_open_node current = open.back();
				open.pop_back();

				// lazy deletion: skip stale heap entries superseded by a cheaper path
				const int* known = store.cost_of(current.x, current.y);
				if (known != nullptr && current.g > *known)
				{
					continue;
				}

				const int h = octile_distance(current.x, current.y, goal.x, goal.y);
				if (h < best_h || (h == best_h && current.g < best_g))
				{
					best_h = h;
					best_g = current.g;
					best = tile_coord{current.x, current.y};
				}

				if (current.x == goal.x && current.y == goal.y)
				{
					reached_goal = true;
					break;
				}
				if (expanded >= options.max_expanded_nodes)
				{
					budget_spent = true;
					break; // budget spent: fall back to the best partial path
				}
				++expanded;

				for (int n = 0; n < path_neighbour_count; ++n)
				{
					const int nx = current.x + path_neighbour_dx[n];
					const int ny = current.y + path_neighbour_dy[n];
					if (!map.is_walkable(nx, ny) || !store.covers(nx, ny))
					{
						continue; // faithful corner-cutting: only the target tile must be open
					}
					const bool diagonal = path_neighbour_dx[n] != 0 && path_neighbour_dy[n] != 0;
					const int tentative_g = current.g + (diagonal ? path_cost_diagonal : path_cost_orthogonal);
					const int* existing = store.cost_of(nx, ny);
					if (existing == nullptr || tentative_g < *existing)
					{
						store.note(tile_coord{nx, ny}, tentative_g, tile_coord{current.x, current.y});
						open.push_back(path_open_node{tentative_g + octile_distance(nx, ny, goal.x, goal.y),
						                              tentative_g, nx, ny});
						std::push_heap(open.begin(), open.end(), later);
					}
				}
			}

			if (cost != nullptr)
			{
				cost->expanded_nodes = expanded;
				cost->budget_spent = budget_spent;
			}

			tile_coord end = start;
			if (reached_goal)
			{
				end = goal;
			}
			else if (options.allow_partial)
			{
				end = best;
			}
			if (end == start)
			{
				return {}; // no progress possible (boxed in, or partial disabled and goal unreachable)
			}

			// reconstruct start -> end by walking parents back, then reverse; drop the start tile
			std::vector<tile_coord> path;
			tile_coord node = end;
			while (node != start)
			{
				path.push_back(node);
				tile_coord parent{};
				if (!store.parent_of(node, parent))
				{
					break; // defensive: should not happen for a reachable end
				}
				node = parent;
			}
			std::reverse(path.begin(), path.end());
			return path;
		}

	} // namespace

	void path_scratch::prepare(int width, int height)
	{
		m_width = std::max(0, width);
		m_height = std::max(0, height);
		const std::size_t tiles = static_cast<std::size_t>(m_width) * static_cast<std::size_t>(m_height);
		if (m_cost.size() < tiles)
		{
			m_cost.resize(tiles);
			m_parent.resize(tiles);
			m_noted_in.resize(tiles, 0);
		}
		// A new search: every note of an earlier one is stale without being touched.
		++m_search;
		if (m_search == 0)
		{
			std::fill(m_noted_in.begin(), m_noted_in.end(), 0U);
			m_search = 1;
		}
	}

	bool path_scratch::covers(int x, int y) const
	{
		return x >= 0 && y >= 0 && x < m_width && y < m_height;
	}

	const int* path_scratch::cost_of(int x, int y) const
	{
		const std::size_t at = index_of(x, y);
		return m_noted_in[at] == m_search ? &m_cost[at] : nullptr;
	}

	void path_scratch::note(tile_coord node, int cost, tile_coord parent)
	{
		const std::size_t at = index_of(node.x, node.y);
		m_cost[at] = cost;
		m_parent[at] = parent;
		m_noted_in[at] = m_search;
	}

	void path_scratch::note_start(tile_coord node)
	{
		// The start is its own parent: parent_of answers false for it, as the search expects.
		note(node, 0, node);
	}

	bool path_scratch::parent_of(tile_coord node, tile_coord& parent) const
	{
		const std::size_t at = index_of(node.x, node.y);
		if (m_noted_in[at] != m_search || m_parent[at] == node)
		{
			return false;
		}
		parent = m_parent[at];
		return true;
	}

	std::vector<tile_coord> find_path(const passability& map, tile_coord start, tile_coord goal,
	                                  const path_options& options, path_search_cost* cost)
	{
		hashed_path_store store;
		return search_path(map, start, goal, options, cost, store);
	}

	std::vector<tile_coord> find_path(const passability& map, tile_coord start, tile_coord goal, path_scratch& scratch,
	                                  const path_options& options, path_search_cost* cost)
	{
		return search_path(map, start, goal, options, cost, scratch);
	}

	void region_map::build(const passability& map, int width, int height)
	{
		m_width = std::max(0, width);
		m_height = std::max(0, height);
		m_region.assign(static_cast<std::size_t>(m_width) * static_cast<std::size_t>(m_height), no_region);
		m_region_count = 0;
		std::vector<tile_coord> frontier;
		for (int y = 0; y < m_height; ++y)
		{
			for (int x = 0; x < m_width; ++x)
			{
				if (m_region[index_of(x, y)] != no_region || !map.is_walkable(x, y))
				{
					continue;
				}
				// A flood over find_path's own step rule: any of the eight neighbours that is walkable.
				const std::uint32_t region = ++m_region_count;
				m_region[index_of(x, y)] = region;
				frontier.assign(1, tile_coord{x, y});
				while (!frontier.empty())
				{
					const tile_coord at = frontier.back();
					frontier.pop_back();
					for (int n = 0; n < path_neighbour_count; ++n)
					{
						const int nx = at.x + path_neighbour_dx[n];
						const int ny = at.y + path_neighbour_dy[n];
						if (nx < 0 || ny < 0 || nx >= m_width || ny >= m_height ||
						    m_region[index_of(nx, ny)] != no_region || !map.is_walkable(nx, ny))
						{
							continue;
						}
						m_region[index_of(nx, ny)] = region;
						frontier.push_back(tile_coord{nx, ny});
					}
				}
			}
		}
	}

	std::uint32_t region_map::region_of(int x, int y) const
	{
		return x >= 0 && y >= 0 && x < m_width && y < m_height ? m_region[index_of(x, y)] : no_region;
	}

	bool region_map::unreachable(tile_coord start, tile_coord goal) const
	{
		const std::uint32_t from = region_of(start.x, start.y);
		const std::uint32_t to = region_of(goal.x, goal.y);
		// A start that is itself off the walkable ground can still step onto it: only a known pair of regions,
		// or a goal nothing can stand on, is a certain no.
		return to == no_region || (from != no_region && from != to);
	}

	tile_coord next_step_toward(const passability& map, tile_coord from, tile_coord to)
	{
		if (from == to)
		{
			return from;
		}
		int best_h = std::numeric_limits<int>::max();
		tile_coord best = from;
		for (int n = 0; n < path_neighbour_count; ++n)
		{
			const int nx = from.x + path_neighbour_dx[n];
			const int ny = from.y + path_neighbour_dy[n];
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
