#include "shared/game/path_planner.h"

#include "shared/game/direction.h"
#include "shared/util/self_test.h" // gated internally by DEF_CLAUDE_TESTING

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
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

		// HB-0807: the snap's scan reach - every tile as near the click as a pad at the snap radius can be (octile)
		constexpr int teleport_snap_scan_radius =
			(path_cost_diagonal * teleport_snap_radius + path_cost_orthogonal - 1) / path_cost_orthogonal;

		[[nodiscard]] bool is_teleport_tile(const teleport_snap_request& request, tile_coord tile)
		{
			return request.terrain->is_walkable(tile.x, tile.y) &&
			       !request.terrain_less_pads->is_walkable(tile.x, tile.y);
		}

		// True when `other` is a tile of `from`'s teleport cluster (the 8-connected teleport tiles).
		[[nodiscard]] bool same_teleport_cluster(const teleport_snap_request& request, tile_coord from, tile_coord other)
		{
			std::vector<tile_coord> cluster{from};
			for (std::size_t next = 0; next < cluster.size() && cluster.size() <= max_cluster_tiles; ++next)
			{
				if (cluster[next] == other)
				{
					return true;
				}
				for (const tile_delta step : direction_deltas)
				{
					const tile_coord near{cluster[next].x + step.dx, cluster[next].y + step.dy};
					if (is_teleport_tile(request, near) &&
					    std::find(cluster.begin(), cluster.end(), near) == cluster.end())
					{
						cluster.push_back(near);
					}
				}
			}
			return false;
		}

	} // namespace

	std::optional<tile_coord> teleport_snap_goal(const teleport_snap_request& request)
	{
		const tile_coord click = request.click;
		if (request.terrain == nullptr || request.terrain_less_pads == nullptr || request.safe_regions == nullptr ||
		    request.terrain->is_walkable(click.x, click.y))
		{
			return std::nullopt; // a walkable click, a teleport included, is planned as given
		}
		// the pads nearest the click and the nearest walkable ground of any region; the scan holds every tile as near
		// as a pad inside the radius can be, so a nearer pad past the radius is seen and refuses below
		std::vector<tile_coord> nearest_pads;
		int pad_h = std::numeric_limits<int>::max();
		int ground_h = std::numeric_limits<int>::max();
		for (int dy = -teleport_snap_scan_radius; dy <= teleport_snap_scan_radius; ++dy)
		{
			for (int dx = -teleport_snap_scan_radius; dx <= teleport_snap_scan_radius; ++dx)
			{
				const tile_coord tile{click.x + dx, click.y + dy};
				const int h = octile_between(tile, click);
				if (!is_teleport_tile(request, tile))
				{
					if (request.terrain->is_walkable(tile.x, tile.y))
					{
						ground_h = std::min(ground_h, h);
					}
					continue;
				}
				if (h > pad_h)
				{
					continue;
				}
				if (h < pad_h)
				{
					nearest_pads.clear();
					pad_h = h;
				}
				nearest_pads.push_back(tile);
			}
		}
		// ground as near as the pad keeps the click as given: a pad ringed by ground is never snapped onto
		if (nearest_pads.empty() || pad_h >= ground_h)
		{
			return std::nullopt;
		}
		// every nearest pad inside the radius, so a click deep in a wall stops short as before
		const bool all_within = std::all_of(nearest_pads.begin(), nearest_pads.end(), [click](tile_coord tile)
		{
			return chebyshev_distance(tile.x, tile.y, click.x, click.y) <= teleport_snap_radius;
		});
		if (!all_within)
		{
			return std::nullopt;
		}
		// the pad nearest the player; any equally near pad of another cluster makes the click ambiguous
		const tile_coord start = request.start;
		const tile_coord pad = *std::min_element(nearest_pads.begin(), nearest_pads.end(),
		                                         [start](tile_coord a, tile_coord b)
		{
			return octile_between(a, start) < octile_between(b, start);
		});
		for (const tile_coord other : nearest_pads)
		{
			if (!same_teleport_cluster(request, pad, other))
			{
				return std::nullopt;
			}
		}
		// reached from the player's ground without crossing another teleport (terrain leaves only clusters regionless)
		const std::uint32_t home = request.safe_regions->region_of(start.x, start.y);
		if (home == chunk_regions::no_region ||
		    !teleport_goal_reachable(*request.terrain, *request.safe_regions, home, pad))
		{
			return std::nullopt;
		}
		return pad;
	}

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
		case reach_verdict::teleport_avoided:
			return "teleport_avoided";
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
		// HB-0765: short of the goal is still a walk, to the nearest tile no teleport lies between
		out.path = search(*request.safe, start, goal, request, out.stats);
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
		bool teleport_nearer = false;
		if (has_teleports)
		{
			const std::uint32_t safe_home = request.safe_regions->region_of(start.x, start.y);
			const tile_coord safe_end =
				teleport_goal_reachable(*request.safe, *request.safe_regions, safe_home, goal)
					? goal
					: nearest_reachable_tile(*request.safe, *request.safe_regions, start, goal, request.width,
				                             request.height)
						  .value_or(start);
			// HB-0765: nearer ground past a teleport is never a refusal; the walk stops short on this side of it
			teleport_nearer = octile_between(open_end, goal) < octile_between(safe_end, goal);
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
		else if (teleport_nearer)
		{
			out.stats.verdict = reach_verdict::teleport_avoided;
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

#ifdef DEF_CLAUDE_TESTING
	namespace
	{
		// A shop with a door teleport in its bottom wall (the interior is reached only through it), a teleport out on
		// open ground, and a wall column at the right edge. '#' is blocked; a teleport tile is walkable terrain, as
		// on a real map, and each teleport here is a one-tile cluster of its own.
		constexpr std::array<std::string_view, 8> self_test_rows{
			"............",
			"...######...",
			"...#....#...",
			"...##.###...",
			"..........#.",
			"..........#.",
			"..........#.",
			"..........#.",
		};
		constexpr char self_test_wall = '#';
		constexpr tile_coord self_test_door{5, 3};
		constexpr tile_coord self_test_field_pad{2, 5};
		constexpr std::array<tile_coord, 2> self_test_pads{self_test_door, self_test_field_pad};

		// HB-0807's snap map, its teleports marked 'T'. West: an exit strip at x 6 backed by a wall, a pad at (7,6) a
		// diagonal 3 from (10,3) where the strip is a straight 4, and a pad at (2,9) ringed by ground but for the wall
		// under it. East: two one-tile clusters equally near (19,2), and a pad at (19,10) walled in on every side.
		constexpr std::array<std::string_view, 12> snap_test_rows{
			"......#################",
			"......#################",
			"......T################",
			"......T################",
			"......T#########.T###T.",
			"......##########.......",
			".......T########.......",
			".......#########.......",
			"......##########.......",
			"..T...#################",
			"..#...#############T###",
			"......#################",
		};
		constexpr char snap_test_pad = 'T';

		[[nodiscard]] bool is_pad(tile_coord tile)
		{
			return std::find(self_test_pads.begin(), self_test_pads.end(), tile) != self_test_pads.end();
		}

		class text_map final : public passability
		{
		public:
			// `walls_pads`: a 'T' reads as a wall, giving the map less its teleports
			explicit text_map(std::span<const std::string_view> rows, bool walls_pads = false)
				: m_rows(rows), m_walls_pads(walls_pads)
			{
			}

			[[nodiscard]] bool is_walkable(int x, int y) const override
			{
				if (x < 0 || y < 0 || y >= static_cast<int>(m_rows.size()) ||
				    x >= static_cast<int>(m_rows[static_cast<std::size_t>(y)].size()))
				{
					return false;
				}
				const char tile = m_rows[static_cast<std::size_t>(y)][static_cast<std::size_t>(x)];
				return tile != self_test_wall && !(m_walls_pads && tile == snap_test_pad);
			}

		private:
			std::span<const std::string_view> m_rows;
			bool m_walls_pads = false;
		};

		// the map with every teleport walled but the goal's own (the client's goal-cluster rule, HB-0348)
		class pad_walled final : public passability
		{
		public:
			pad_walled(const passability& inner, std::optional<tile_coord> open_pad)
				: m_inner(inner), m_open_pad(open_pad)
			{
			}

			[[nodiscard]] bool is_walkable(int x, int y) const override
			{
				const tile_coord tile{x, y};
				return m_inner.is_walkable(x, y) && (!is_pad(tile) || m_open_pad == tile);
			}

		private:
			const passability& m_inner;
			std::optional<tile_coord> m_open_pad;
		};

		// whether the walk steps on any teleport but the goal (the start is not part of a path)
		[[nodiscard]] bool steps_on_other_pad(const std::vector<tile_coord>& path, tile_coord goal)
		{
			return std::any_of(path.begin(), path.end(), [goal](tile_coord tile)
			{
				return is_pad(tile) && !(tile == goal);
			});
		}

		[[nodiscard]] tile_coord path_end(tile_coord start, const std::vector<tile_coord>& path)
		{
			return path.empty() ? start : path.back();
		}
	} // namespace

	bool path_planner_self_test()
	{
		hb::shared::util::self_test_checks check;
		const int width = static_cast<int>(self_test_rows.front().size());
		const int height = static_cast<int>(self_test_rows.size());
		const text_map terrain(self_test_rows);
		const pad_walled terrain_less_pads(terrain, std::nullopt);
		chunk_regions open_regions;
		open_regions.build(terrain, width, height);
		chunk_regions safe_regions;
		safe_regions.build(terrain_less_pads, width, height);
		const auto plan_one = [&](tile_coord start, tile_coord goal, bool reach_check)
		{
			const pad_walled safe(terrain, is_pad(goal) ? std::optional<tile_coord>(goal) : std::nullopt);
			path_request request;
			request.open = &terrain;
			request.safe = &safe;
			request.open_regions = &open_regions;
			request.safe_regions = &safe_regions;
			request.start = start;
			request.goal = goal;
			request.width = width;
			request.height = height;
			path_planner planner;
			planner.set_reach_check(reach_check);
			return planner.plan(request);
		};

		// The pre-check is on in every shipped path; off is the bench's baseline. On a tie the two may pick different
		// tiles (the pre-check: nearer the player, then ring order; the search: cheaper, then its pop order), so each
		// mode's own answer is checked, never their agreement.
		for (const bool reach_check : {true, false})
		{
			const auto named = [reach_check](std::string_view what)
			{
				return std::format("path_planner: {}{}", what, reach_check ? "" : " (pre-check off)");
			};
			const auto walks_to = [&](tile_coord start, tile_coord goal, tile_coord expected, std::string_view what)
			{
				const path_plan plan = plan_one(start, goal, reach_check);
				check(!plan.path.empty() && plan.path.back() == expected && !steps_on_other_pad(plan.path, goal),
				      named(what));
				return plan;
			};
			const auto stays = [&](tile_coord start, tile_coord goal, std::string_view what)
			{
				const path_plan plan = plan_one(start, goal, reach_check);
				check(plan.path.empty(), named(what));
				return plan;
			};

			// a blocked goal against a wall: up to it, never to the equally near tile past the wall
			const path_plan to_wall = walks_to({8, 6}, {10, 6}, {9, 6}, "a blocked goal walks up to the wall");
			// two tiles equally near the click AND the player: the pre-check takes the first in ring order
			const tile_coord tie_start{10, 2};
			const tile_coord tie_goal{10, 7};
			const tile_coord tie_first{9, 7};
			const tile_coord tie_second{11, 7};
			const path_plan tie = plan_one(tie_start, tie_goal, reach_check);
			const tile_coord tie_end = path_end(tie_start, tie.path);
			check(reach_check ? tie_end == tie_first : (tie_end == tie_first || tie_end == tie_second),
			      named("a full tie goes to the rule's tile"));
			// a goal only the door leads to: short of the door, never onto it
			const path_plan behind = walks_to({5, 6}, {5, 2}, {5, 4}, "a goal behind a teleport walks short of it");
			walks_to({5, 6}, self_test_door, self_test_door, "a goal on a teleport walks onto it");
			// a straight line would cross the field teleport: the walk goes round it
			const path_plan around =
				walks_to({2, 7}, {2, 3}, {2, 3}, "a route past a teleport goes round it, never across");
			walks_to(self_test_door, {5, 6}, {5, 6}, "a start on a teleport walks off it");
			const path_plan outside = walks_to({8, 6}, {5, 20}, {5, 7}, "a goal outside the map walks to the edge");
			const path_plan own = stays({5, 6}, {5, 6}, "a goal on the start is no walk");
			const path_plan nearest = stays({9, 6}, {10, 6}, "standing on the nearest tile is no walk");
			if (reach_check)
			{
				check(to_wall.stats.verdict == reach_verdict::goal_unreachable &&
				          behind.stats.verdict == reach_verdict::teleport_avoided &&
				          around.stats.verdict == reach_verdict::as_given &&
				          outside.stats.verdict == reach_verdict::goal_unreachable &&
				          own.stats.verdict == reach_verdict::no_tile && nearest.stats.verdict == reach_verdict::no_tile,
				      named("each request's verdict"));
			}
		}

		// HB-0807: the teleport snap on its own map, from the west ground and from the east ground
		const text_map snap_terrain(snap_test_rows);
		const text_map snap_less_pads(snap_test_rows, true);
		chunk_regions snap_safe_regions;
		snap_safe_regions.build(snap_less_pads, static_cast<int>(snap_test_rows.front().size()),
		                        static_cast<int>(snap_test_rows.size()));
		const tile_coord west{2, 3};
		const tile_coord east{19, 7};
		const auto snaps = [&](tile_coord start, tile_coord click)
		{
			teleport_snap_request request;
			request.terrain = &snap_terrain;
			request.terrain_less_pads = &snap_less_pads;
			request.safe_regions = &snap_safe_regions;
			request.start = start;
			request.click = click;
			return teleport_snap_goal(request);
		};
		const tile_coord strip_top{6, 2};
		const tile_coord strip_middle{6, 3};
		const tile_coord east_left_pad{17, 4};
		check(snaps(west, {7, 3}) == strip_middle && snaps(west, {8, 1}) == strip_top,
		      "path_planner: a wall click within the radius of a hemmed-in strip snaps onto its nearest tile");
		check(!snaps(west, {10, 3}).has_value(),
		      "path_planner: the nearest pad past the radius refuses, though a farther one lies inside it");
		check(!snaps(west, {10, 2}).has_value(), "path_planner: a wall click deep past the radius does not snap");
		check(!snaps(west, {2, 10}).has_value(),
		      "path_planner: a pad ringed by ground never snaps from the blocked tile beside it");
		check(!snaps(west, {5, 3}).has_value() && !snaps(west, strip_middle).has_value(),
		      "path_planner: a walkable click, a pad or ground beside one, is never snapped");
		check(!snaps(east, {19, 2}).has_value() && snaps(east, {18, 3}) == east_left_pad,
		      "path_planner: two clusters equally near refuse; one strictly nearer snaps");
		check(!snaps(east, {20, 10}).has_value(),
		      "path_planner: a cluster that does not touch the player's ground refuses");
		return check.ok();
	}
#endif

} // namespace hb::shared::game
