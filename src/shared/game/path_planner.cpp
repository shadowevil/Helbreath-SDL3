#include "shared/game/path_planner.h"

#include "shared/game/direction.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

namespace hb::shared::game
{
	// The planner's own steps: free functions only.
	namespace
	{
		// a teleport cluster is a handful of tiles (18 at most, measured 2026-10-05); a flood stops well past that
		constexpr std::size_t max_cluster_tiles = 64;

		// True when the goal is a tile of its own teleport cluster that touches the start's ground: walkable on the
		// safe map yet in no safe region (every teleport is walled there), with a neighbour in `home`.
		[[nodiscard]] bool teleport_goal_reachable(const passability& safe, const chunk_regions& safe_regions,
		                                           std::uint32_t home, tile_coord goal)
		{
			if (!safe.is_walkable(goal.x, goal.y) || safe_regions.region_of(goal.x, goal.y) != chunk_regions::no_region)
			{
				return false;
			}
			std::vector<tile_coord> cluster{goal};
			for (std::size_t next = 0; next < cluster.size() && cluster.size() <= max_cluster_tiles; ++next)
			{
				const tile_coord at = cluster[next];
				for (const tile_delta step : direction_deltas)
				{
					const tile_coord near{at.x + step.dx, at.y + step.dy};
					if (!safe.is_walkable(near.x, near.y))
					{
						continue;
					}
					if (safe_regions.region_of(near.x, near.y) == home)
					{
						return true;
					}
					if (safe_regions.region_of(near.x, near.y) == chunk_regions::no_region &&
					    std::find(cluster.begin(), cluster.end(), near) == cluster.end())
					{
						cluster.push_back(near);
					}
				}
			}
			return false;
		}

	} // namespace

	void path_plan_stats::add(const path_search_cost& search)
	{
		++searches;
		expanded_nodes += search.expanded_nodes;
		budget_spent = budget_spent || search.budget_spent;
	}

	void chunk_regions::build(const passability& map, int width, int height)
	{
		m_width = std::max(0, width);
		m_height = std::max(0, height);
		m_chunks_x = (m_width + chunk_size - 1) / chunk_size;
		m_chunks_y = (m_height + chunk_size - 1) / chunk_size;
		const std::size_t tiles = static_cast<std::size_t>(m_width) * static_cast<std::size_t>(m_height);
		const std::size_t chunks = static_cast<std::size_t>(m_chunks_x) * static_cast<std::size_t>(m_chunks_y);
		m_open.assign(tiles, 0);
		for (int y = 0; y < m_height; ++y)
		{
			for (int x = 0; x < m_width; ++x)
			{
				m_open[index_of(x, y)] = map.is_walkable(x, y) ? 1 : 0;
			}
		}
		m_label.assign(tiles, 0);
		m_label_count.assign(chunks, 0);
		m_links.assign(chunks, {});
		m_parent.assign(chunks * slots_per_chunk, 0);
		m_region.assign(chunks * slots_per_chunk, no_region);
		m_chunk_dirty.assign(chunks, 0);
		m_dirty_chunks.clear();
		m_relink.assign(chunks, 0);
		const int chunk_total = static_cast<int>(chunks);
		for (int chunk = 0; chunk < chunk_total; ++chunk)
		{
			label_chunk(chunk);
		}
		for (int chunk = 0; chunk < chunk_total; ++chunk)
		{
			link_chunk(chunk);
		}
		join();
	}

	void chunk_regions::set_walkable(int x, int y, bool walkable)
	{
		if (x < 0 || y < 0 || x >= m_width || y >= m_height)
		{
			return;
		}
		std::uint8_t& open = m_open[index_of(x, y)];
		const std::uint8_t wanted = walkable ? 1 : 0;
		if (open == wanted)
		{
			return;
		}
		open = wanted;
		const int chunk = chunk_of(x, y);
		std::uint8_t& dirty = m_chunk_dirty[static_cast<std::size_t>(chunk)];
		if (dirty == 0)
		{
			dirty = 1;
			m_dirty_chunks.push_back(chunk);
		}
	}

	void chunk_regions::refresh()
	{
		if (m_dirty_chunks.empty())
		{
			return;
		}
		for (const int chunk : m_dirty_chunks)
		{
			label_chunk(chunk);
			m_chunk_dirty[static_cast<std::size_t>(chunk)] = 0;
			const int column = chunk % m_chunks_x;
			const int row = chunk / m_chunks_x;
			const int last_row = std::min(m_chunks_y - 1, row + seam_reach_chunks);
			const int last_column = std::min(m_chunks_x - 1, column + seam_reach_chunks);
			for (int y = std::max(0, row - seam_reach_chunks); y <= last_row; ++y)
			{
				for (int x = std::max(0, column - seam_reach_chunks); x <= last_column; ++x)
				{
					m_relink[static_cast<std::size_t>(y * m_chunks_x + x)] = 1;
				}
			}
		}
		m_dirty_chunks.clear();
		const int chunk_total = static_cast<int>(m_relink.size());
		for (int chunk = 0; chunk < chunk_total; ++chunk)
		{
			std::uint8_t& relink = m_relink[static_cast<std::size_t>(chunk)];
			if (relink != 0)
			{
				link_chunk(chunk);
				relink = 0;
			}
		}
		join();
	}

	std::uint32_t chunk_regions::region_of(int x, int y) const
	{
		if (x < 0 || y < 0 || x >= m_width || y >= m_height || m_label[index_of(x, y)] == 0)
		{
			return no_region;
		}
		return m_region[slot_at(x, y)];
	}

	void chunk_regions::label_chunk(int chunk)
	{
		const int x0 = (chunk % m_chunks_x) * chunk_size;
		const int y0 = (chunk / m_chunks_x) * chunk_size;
		const int x1 = std::min(x0 + chunk_size, m_width);
		const int y1 = std::min(y0 + chunk_size, m_height);
		for (int y = y0; y < y1; ++y)
		{
			for (int x = x0; x < x1; ++x)
			{
				m_label[index_of(x, y)] = 0;
			}
		}
		std::uint16_t count = 0;
		for (int y = y0; y < y1; ++y)
		{
			for (int x = x0; x < x1; ++x)
			{
				if (m_open[index_of(x, y)] == 0 || m_label[index_of(x, y)] != 0)
				{
					continue;
				}
				// find_path's step rule, held inside the chunk: any of the eight neighbours that is walkable
				++count;
				m_label[index_of(x, y)] = count;
				m_frontier.assign(1, tile_coord{x, y});
				while (!m_frontier.empty())
				{
					const tile_coord at = m_frontier.back();
					m_frontier.pop_back();
					for (const tile_delta step : direction_deltas)
					{
						const int nx = at.x + step.dx;
						const int ny = at.y + step.dy;
						if (nx < x0 || ny < y0 || nx >= x1 || ny >= y1)
						{
							continue;
						}
						const std::size_t next = index_of(nx, ny);
						if (m_open[next] != 0 && m_label[next] == 0)
						{
							m_label[next] = count;
							m_frontier.push_back(tile_coord{nx, ny});
						}
					}
				}
			}
		}
		m_label_count[static_cast<std::size_t>(chunk)] = count;
	}

	void chunk_regions::link_chunk(int chunk)
	{
		std::vector<seam_link>& links = m_links[static_cast<std::size_t>(chunk)];
		links.clear();
		const int x0 = (chunk % m_chunks_x) * chunk_size;
		const int y0 = (chunk / m_chunks_x) * chunk_size;
		const int x1 = std::min(x0 + chunk_size, m_width);
		const int y1 = std::min(y0 + chunk_size, m_height);
		const auto link = [this, &links](int ax, int ay, int bx, int by)
		{
			if (open_at(bx, by))
			{
				links.push_back(seam_link{slot_at(ax, ay), slot_at(bx, by)});
			}
		};
		// the right seam: the chunk's last column against the first column past it, diagonals included
		if (x1 < m_width)
		{
			for (int y = y0; y < y1; ++y)
			{
				if (!open_at(x1 - 1, y))
				{
					continue;
				}
				for (int dy = -step_reach; dy <= step_reach; ++dy)
				{
					link(x1 - 1, y, x1, y + dy);
				}
			}
		}
		// the bottom seam: its last row against the first row past it, diagonals included
		if (y1 < m_height)
		{
			for (int x = x0; x < x1; ++x)
			{
				if (!open_at(x, y1 - 1))
				{
					continue;
				}
				for (int dx = -step_reach; dx <= step_reach; ++dx)
				{
					link(x, y1 - 1, x + dx, y1);
				}
			}
		}
		// a seam repeats one pair of regions along its length: keep each pair once
		std::sort(links.begin(), links.end(), [](const seam_link& left, const seam_link& right)
		{
			return left.a != right.a ? left.a < right.a : left.b < right.b;
		});
		links.erase(std::unique(links.begin(), links.end(), [](const seam_link& left, const seam_link& right)
		{
			return left.a == right.a && left.b == right.b;
		}), links.end());
	}

	void chunk_regions::join()
	{
		const std::size_t chunks = m_label_count.size();
		for (std::size_t chunk = 0; chunk < chunks; ++chunk)
		{
			const std::uint32_t first = static_cast<std::uint32_t>(chunk) * slots_per_chunk;
			for (std::uint32_t label = 0; label < m_label_count[chunk]; ++label)
			{
				m_parent[first + label] = first + label;
			}
		}
		for (const std::vector<seam_link>& links : m_links)
		{
			for (const seam_link& joined : links)
			{
				const std::uint32_t a = find_root(joined.a);
				const std::uint32_t b = find_root(joined.b);
				// the smaller slot stays the root, so a region's root is its first slot
				if (a < b)
				{
					m_parent[b] = a;
				}
				else if (b < a)
				{
					m_parent[a] = b;
				}
			}
		}
		// slots in order: each root is met before the rest of its region, so it is numbered first
		m_region_count = 0;
		for (std::size_t chunk = 0; chunk < chunks; ++chunk)
		{
			const std::uint32_t first = static_cast<std::uint32_t>(chunk) * slots_per_chunk;
			for (std::uint32_t label = 0; label < m_label_count[chunk]; ++label)
			{
				const std::uint32_t slot = first + label;
				const std::uint32_t root = find_root(slot);
				m_region[slot] = root == slot ? ++m_region_count : m_region[root];
			}
		}
	}

	std::uint32_t chunk_regions::find_root(std::uint32_t slot)
	{
		while (m_parent[slot] != slot)
		{
			m_parent[slot] = m_parent[m_parent[slot]]; // halve the path as it is walked
			slot = m_parent[slot];
		}
		return slot;
	}

	std::string_view reach_verdict_name(reach_verdict verdict)
	{
		switch (verdict)
		{
		case reach_verdict::as_given:
			return "as_given";
		case reach_verdict::goal_occupied:
			return "goal_occupied";
		case reach_verdict::goal_unreachable:
			return "goal_unreachable";
		case reach_verdict::no_tile:
			return "no_tile";
		case reach_verdict::teleport_refused:
			return "teleport_refused";
		case reach_verdict::not_checked:
		default:
			return "not_checked";
		}
	}

	std::optional<tile_coord> nearest_reachable_tile(const passability& live, const chunk_regions& regions,
	                                                 tile_coord start, tile_coord goal, int width, int height)
	{
		const std::uint32_t home = regions.region_of(start.x, start.y);
		if (home == chunk_regions::no_region)
		{
			return std::nullopt;
		}
		std::optional<tile_coord> best;
		int best_h = std::numeric_limits<int>::max();
		int best_from_start = std::numeric_limits<int>::max();
		const auto consider = [&](int x, int y)
		{
			if (x < 0 || y < 0 || x >= width || y >= height || regions.region_of(x, y) != home ||
			    !live.is_walkable(x, y))
			{
				return;
			}
			const int h = octile_distance(x, y, goal.x, goal.y);
			const int from_start = octile_distance(x, y, start.x, start.y);
			if (h < best_h || (h == best_h && from_start < best_from_start))
			{
				best = tile_coord{x, y};
				best_h = h;
				best_from_start = from_start;
			}
		};
		// rings out from the goal: by this one every tile of the map has been seen
		const int last_ring = std::max({goal.x, width - 1 - goal.x, goal.y, height - 1 - goal.y, 0});
		for (int ring = 0; ring <= last_ring; ++ring)
		{
			// every tile of this ring is at least `ring` straight steps from the goal, so none beats a find that near
			if (best.has_value() && path_cost_orthogonal * ring > best_h)
			{
				break;
			}
			if (ring == 0)
			{
				consider(goal.x, goal.y);
				continue;
			}
			for (int x = goal.x - ring; x <= goal.x + ring; ++x)
			{
				consider(x, goal.y - ring);
				consider(x, goal.y + ring);
			}
			for (int y = goal.y - ring + 1; y <= goal.y + ring - 1; ++y)
			{
				consider(goal.x - ring, y);
				consider(goal.x + ring, y);
			}
		}
		return best;
	}

	int walked_path_cost(tile_coord start, const std::vector<tile_coord>& path)
	{
		int cost = 0;
		tile_coord from = start;
		for (const tile_coord to : path)
		{
			cost += octile_between(from, to);
			from = to;
		}
		return cost;
	}

	path_plan path_planner::plan(const path_request& request)
	{
		const auto started = std::chrono::steady_clock::now();
		path_plan out;
		if (request.open != nullptr)
		{
			if (m_reach_check && request.open_regions != nullptr)
			{
				plan_checked(request, out);
			}
			else
			{
				plan_unchecked(request, out);
			}
		}
		out.stats.milliseconds =
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
		out.stats.steps = static_cast<int>(out.path.size());
		out.stats.cost = walked_path_cost(request.start, out.path);
		return out;
	}

	void path_planner::plan_unchecked(const path_request& request, path_plan& out)
	{
		const tile_coord start = request.start;
		const tile_coord goal = request.goal;
		if (request.safe == nullptr)
		{
			out.path = search(*request.open, start, goal, request, out.stats);
			return;
		}
		std::vector<tile_coord> path = search(*request.safe, start, goal, request, out.stats);
		if (!path.empty() && path.back() == goal)
		{
			out.path = std::move(path);
			return;
		}
		// short of the goal: when the open map gets strictly nearer, only a teleport stood between
		const std::vector<tile_coord> open_path = search(*request.open, start, goal, request, out.stats);
		const tile_coord safe_end = path.empty() ? start : path.back();
		const tile_coord open_end = open_path.empty() ? start : open_path.back();
		if (octile_between(open_end, goal) < octile_between(safe_end, goal))
		{
			out.refused = true;
			return;
		}
		out.path = std::move(path);
	}

	void path_planner::plan_checked(const path_request& request, path_plan& out)
	{
		const tile_coord start = request.start;
		const tile_coord goal = request.goal;
		const bool has_teleports = request.safe != nullptr;
		const std::uint32_t home = request.open_regions->region_of(start.x, start.y);
		const bool safe_home_known = has_teleports && request.safe_regions != nullptr &&
		                             request.safe_regions->region_of(start.x, start.y) != chunk_regions::no_region;
		if (home == chunk_regions::no_region || (has_teleports && !safe_home_known))
		{
			plan_unchecked(request, out); // a start off the mapped ground: the regions cannot answer for it
			return;
		}
		const tile_coord open_end =
			nearest_reachable_tile(*request.open, *request.open_regions, start, goal, request.width, request.height)
				.value_or(start);
		tile_coord end = open_end;
		const passability* walk = request.open;
		if (has_teleports)
		{
			const std::uint32_t safe_home = request.safe_regions->region_of(start.x, start.y);
			const tile_coord safe_end =
				teleport_goal_reachable(*request.safe, *request.safe_regions, safe_home, goal)
					? goal
					: nearest_reachable_tile(*request.safe, *request.safe_regions, start, goal, request.width,
				                             request.height)
						  .value_or(start);
			if (octile_between(open_end, goal) < octile_between(safe_end, goal))
			{
				out.refused = true;
				out.stats.verdict = reach_verdict::teleport_refused;
				return;
			}
			end = safe_end;
			walk = request.safe;
		}
		if (end == start)
		{
			out.stats.verdict = reach_verdict::no_tile;
			return;
		}
		if (end == goal)
		{
			out.stats.verdict = reach_verdict::as_given;
		}
		else
		{
			const bool ground_reachable = request.open_regions->region_of(goal.x, goal.y) == home;
			out.stats.verdict = ground_reachable ? reach_verdict::goal_occupied : reach_verdict::goal_unreachable;
		}
		out.path = search(*walk, start, end, request, out.stats);
	}

	std::vector<tile_coord> path_planner::search(const passability& map, tile_coord start, tile_coord goal,
	                                             const path_request& request, path_plan_stats& stats)
	{
		if (m_searcher != nullptr)
		{
			return m_searcher->search(map, start, goal, request, stats);
		}
		path_search_cost cost;
		std::vector<tile_coord> path = find_path(map, start, goal, path_options{}, &cost);
		stats.add(cost);
		return path;
	}

} // namespace hb::shared::game
