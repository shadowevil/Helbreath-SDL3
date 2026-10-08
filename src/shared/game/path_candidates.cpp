#include "shared/game/path_candidates.h"

#include "shared/game/direction.h"
#include "shared/util/log.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#ifdef HB_PATH_CANDIDATES
namespace hb::shared::game
{
	// The candidates' own steps: free functions, the jump walker and the bench's grids.
	namespace
	{
		using plan_clock = std::chrono::steady_clock;

		// the fixture file's first line, so a stray file is refused rather than misread
		constexpr std::string_view fixture_magic = "hb_path_fixture";
		constexpr int fixture_version = 1;
		// the terrain rows' two characters
		constexpr char fixture_open = '.';
		constexpr char fixture_wall = '#';

		// a short walk is a click this many tiles out: inside the view, past the player's own neighbours
		constexpr int bench_short_walk_tiles = 8;
		// a teleport cluster is a handful of tiles (18 at most, measured 2026-10-05); a flood stops well past that
		constexpr std::size_t max_cluster_tiles = 64;
		// an A* expansion looks at its eight neighbours and a jump at one tile per step, so Jump Point Search may
		// step over this many tiles per node of the A* budget: the same tiles looked at before either gives up
		constexpr int jump_scan_tiles_per_node = static_cast<int>(direction_deltas.size());
		// the bench's stand-in teleport tiles on a map without any: enough to time, few enough for Debug
		constexpr std::size_t max_region_samples = 64;

		[[nodiscard]] int step_sign(int value)
		{
			return (value > 0) - (value < 0);
		}

		[[nodiscard]] int octile_between(tile_coord a, tile_coord b)
		{
			return octile_distance(a.x, a.y, b.x, b.y);
		}

		[[nodiscard]] double elapsed_ms(plan_clock::time_point started)
		{
			return std::chrono::duration<double, std::milli>(plan_clock::now() - started).count();
		}

		// One Jump Point Search's scanning: the jumps, and the scanned tile nearest the goal for the partial fallback.
		class jump_walker
		{
		public:
			jump_walker(const passability& map, const path_scratch& scratch, tile_coord start, tile_coord goal,
			            int scan_budget)
				: m_map(map), m_scratch(scratch), m_goal(goal), m_nearest(start),
				  m_nearest_h(octile_between(start, goal)), m_scan_budget(scan_budget)
			{
			}

			// find_path's wall rule: walkable, and inside the map the scratch was prepared for
			[[nodiscard]] bool open_at(int x, int y) const
			{
				return m_scratch.covers(x, y) && m_map.is_walkable(x, y);
			}

			// Steps from `from` along `step` to the next jump point; false when a wall ends the line first.
			[[nodiscard]] bool jump(tile_coord from, tile_delta step, int g, tile_coord& found)
			{
				if (step.dx != 0 && step.dy != 0)
				{
					return jump_diagonal(from.x, from.y, step.dx, step.dy, g, found);
				}
				return jump_straight(from.x, from.y, step.dx, step.dy, g, found);
			}

			[[nodiscard]] tile_coord nearest() const
			{
				return m_nearest;
			}
			[[nodiscard]] int scanned() const
			{
				return m_scanned;
			}
			// the scan budget ran out: every jump since has stopped short, so the search must stop too
			[[nodiscard]] bool budget_spent() const
			{
				return m_scanned >= m_scan_budget;
			}

		private:
			void note_scanned(int x, int y, int g)
			{
				++m_scanned;
				const int h = octile_distance(x, y, m_goal.x, m_goal.y);
				if (h < m_nearest_h || (h == m_nearest_h && g < m_nearest_g))
				{
					m_nearest = tile_coord{x, y};
					m_nearest_h = h;
					m_nearest_g = g;
				}
			}

			[[nodiscard]] bool jump_straight(int x, int y, int dx, int dy, int g, tile_coord& found)
			{
				while (!budget_spent())
				{
					x += dx;
					y += dy;
					g += path_cost_orthogonal;
					if (!open_at(x, y))
					{
						return false;
					}
					note_scanned(x, y, g);
					// the goal, or a forced neighbour: a wall beside the line with open ground past it
					const bool forced = dx != 0
					                        ? (open_at(x + dx, y + 1) && !open_at(x, y + 1)) ||
					                              (open_at(x + dx, y - 1) && !open_at(x, y - 1))
					                        : (open_at(x + 1, y + dy) && !open_at(x + 1, y)) ||
					                              (open_at(x - 1, y + dy) && !open_at(x - 1, y));
					if ((x == m_goal.x && y == m_goal.y) || forced)
					{
						found = tile_coord{x, y};
						return true;
					}
				}
				return false;
			}

			[[nodiscard]] bool jump_diagonal(int x, int y, int dx, int dy, int g, tile_coord& found)
			{
				while (!budget_spent())
				{
					x += dx;
					y += dy;
					g += path_cost_diagonal;
					if (!open_at(x, y))
					{
						return false;
					}
					note_scanned(x, y, g);
					const bool forced = (open_at(x - dx, y + dy) && !open_at(x - dx, y)) ||
					                    (open_at(x + dx, y - dy) && !open_at(x, y - dy));
					tile_coord beyond{};
					// a diagonal tile is a jump point when either straight line out of it finds one
					if ((x == m_goal.x && y == m_goal.y) || forced || jump_straight(x, y, dx, 0, g, beyond) ||
					    jump_straight(x, y, 0, dy, g, beyond))
					{
						found = tile_coord{x, y};
						return true;
					}
				}
				return false;
			}

			const passability& m_map;
			const path_scratch& m_scratch;
			tile_coord m_goal;
			tile_coord m_nearest;
			int m_nearest_h = 0;
			int m_nearest_g = 0;
			int m_scanned = 0;
			int m_scan_budget = 0;
		};

		// The directions a jump point's successors can lie in: all eight from the start, else the natural ones of
		// its arrival direction plus the forced ones a wall beside it opens.
		[[nodiscard]] int successor_directions(const jump_walker& walker, tile_coord node, const tile_coord* parent,
		                                       std::array<tile_delta, direction_deltas.size()>& out)
		{
			int count = 0;
			if (parent == nullptr)
			{
				for (const tile_delta step : direction_deltas)
				{
					out[static_cast<std::size_t>(count++)] = step;
				}
				return count;
			}
			const int dx = step_sign(node.x - parent->x);
			const int dy = step_sign(node.y - parent->y);
			const auto add = [&out, &count](int step_x, int step_y)
			{
				out[static_cast<std::size_t>(count++)] = tile_delta{step_x, step_y};
			};
			if (dx != 0 && dy != 0)
			{
				add(dx, 0);
				add(0, dy);
				add(dx, dy);
				if (!walker.open_at(node.x - dx, node.y))
				{
					add(-dx, dy);
				}
				if (!walker.open_at(node.x, node.y - dy))
				{
					add(dx, -dy);
				}
			}
			else if (dx != 0)
			{
				add(dx, 0);
				if (!walker.open_at(node.x, node.y + 1))
				{
					add(dx, 1);
				}
				if (!walker.open_at(node.x, node.y - 1))
				{
					add(dx, -1);
				}
			}
			else
			{
				add(0, dy);
				if (!walker.open_at(node.x + 1, node.y))
				{
					add(1, dy);
				}
				if (!walker.open_at(node.x - 1, node.y))
				{
					add(-1, dy);
				}
			}
			return count;
		}

		// Where one jump search stopped: the goal, or (short of it) its expanded jump point nearest the goal.
		struct jump_result
		{
			bool reached = false;
			tile_coord end;
			tile_coord nearest_scanned;
		};

		[[nodiscard]] jump_result search_jump_points(const passability& map, tile_coord start, tile_coord goal,
		                                             path_scratch& scratch, int width, int height,
		                                             const path_options& options, jump_search_cost& cost)
		{
			scratch.prepare(width, height);
			++cost.searches;
			jump_result result{false, start, start};
			if (start == goal || !scratch.covers(start.x, start.y))
			{
				return result;
			}
			jump_walker walker(map, scratch, start, goal, options.max_expanded_nodes * jump_scan_tiles_per_node);
			std::vector<path_open_node>& open = scratch.open();
			open.clear();
			const path_open_greater later;
			scratch.note_start(start);
			open.push_back(path_open_node{octile_between(start, goal), 0, start.x, start.y});

			int best_h = octile_between(start, goal);
			int best_g = 0;
			int expanded = 0;
			std::array<tile_delta, direction_deltas.size()> directions{};
			while (!open.empty())
			{
				std::pop_heap(open.begin(), open.end(), later);
				const path_open_node current = open.back();
				open.pop_back();
				const int* known = scratch.cost_of(current.x, current.y);
				if (known != nullptr && current.g > *known)
				{
					continue; // superseded by a cheaper arrival
				}
				const tile_coord node{current.x, current.y};
				const int h = octile_between(node, goal);
				if (h < best_h || (h == best_h && current.g < best_g))
				{
					best_h = h;
					best_g = current.g;
					result.end = node;
				}
				if (node == goal)
				{
					result.reached = true;
					break;
				}
				if (expanded >= options.max_expanded_nodes || walker.budget_spent())
				{
					cost.budget_spent = true;
					break;
				}
				++expanded;

				tile_coord parent{};
				const bool has_parent = scratch.parent_of(node, parent);
				const int count = successor_directions(walker, node, has_parent ? &parent : nullptr, directions);
				for (int index = 0; index < count; ++index)
				{
					tile_coord point{};
					if (!walker.jump(node, directions[static_cast<std::size_t>(index)], current.g, point))
					{
						continue;
					}
					// a jump runs one straight or diagonal line, so its cost is the octile distance exactly
					const int tentative_g = current.g + octile_between(node, point);
					const int* existing = scratch.cost_of(point.x, point.y);
					if (existing == nullptr || tentative_g < *existing)
					{
						scratch.note(point, tentative_g, node);
						open.push_back(path_open_node{tentative_g + octile_between(point, goal), tentative_g, point.x,
						                              point.y});
						std::push_heap(open.begin(), open.end(), later);
					}
				}
			}
			cost.expanded_nodes += expanded;
			cost.scanned_tiles += walker.scanned();
			result.nearest_scanned = walker.nearest();
			return result;
		}

		// The tiles from start to `end` (start excluded), filled in along each jump's line.
		[[nodiscard]] std::vector<tile_coord> jump_path(const path_scratch& scratch, tile_coord start, tile_coord end)
		{
			std::vector<tile_coord> path;
			tile_coord node = end;
			while (node != start)
			{
				tile_coord parent{};
				if (!scratch.parent_of(node, parent))
				{
					break; // defensive: every noted jump point leads back to the start
				}
				const int dx = step_sign(parent.x - node.x);
				const int dy = step_sign(parent.y - node.y);
				for (tile_coord at = node; at != parent; at = tile_coord{at.x + dx, at.y + dy})
				{
					path.push_back(at);
				}
				node = parent;
			}
			std::reverse(path.begin(), path.end());
			return path;
		}

		// A bench grid of per-tile flags, out of bounds reading as unset.
		class tile_marks
		{
		public:
			tile_marks(int width, int height)
				: m_width(width), m_height(height),
				  m_marks(static_cast<std::size_t>(std::max(0, width)) * static_cast<std::size_t>(std::max(0, height)), 0)
			{
			}

			[[nodiscard]] bool at(int x, int y) const
			{
				return x >= 0 && y >= 0 && x < m_width && y < m_height && m_marks[index_of(x, y)] != 0;
			}

			void set(tile_coord tile)
			{
				if (tile.x >= 0 && tile.y >= 0 && tile.x < m_width && tile.y < m_height)
				{
					m_marks[index_of(tile.x, tile.y)] = 1;
				}
			}

			[[nodiscard]] bool empty() const
			{
				return std::find(m_marks.begin(), m_marks.end(), std::uint8_t{1}) == m_marks.end();
			}

		private:
			[[nodiscard]] std::size_t index_of(int x, int y) const
			{
				return static_cast<std::size_t>(y) * static_cast<std::size_t>(m_width) + static_cast<std::size_t>(x);
			}

			int m_width = 0;
			int m_height = 0;
			std::vector<std::uint8_t> m_marks;
		};

		// The fixture's terrain plane as the pathfinder sees it.
		class fixture_terrain final : public passability
		{
		public:
			explicit fixture_terrain(const path_fixture& fixture) : m_fixture(fixture)
			{
			}

			[[nodiscard]] bool is_walkable(int x, int y) const override
			{
				if (x < 0 || y < 0 || x >= m_fixture.width || y >= m_fixture.height)
				{
					return false;
				}
				const std::size_t at =
					static_cast<std::size_t>(y) * static_cast<std::size_t>(m_fixture.width) + static_cast<std::size_t>(x);
				return at < m_fixture.passable.size() && m_fixture.passable[at] != 0;
			}

		private:
			const path_fixture& m_fixture;
		};

		// An inner map with marked tiles walled, less an optional exempt set (the goal's teleport cluster).
		class walled_passability final : public passability
		{
		public:
			walled_passability(const passability& inner, const tile_marks& walls, const tile_marks* exempt)
				: m_inner(inner), m_walls(walls), m_exempt(exempt)
			{
			}

			[[nodiscard]] bool is_walkable(int x, int y) const override
			{
				if (!m_inner.is_walkable(x, y))
				{
					return false;
				}
				return !m_walls.at(x, y) || (m_exempt != nullptr && m_exempt->at(x, y));
			}

		private:
			const passability& m_inner;
			const tile_marks& m_walls;
			const tile_marks* m_exempt;
		};

		// The teleport tiles 8-connected to the goal, as the client's teleport_cluster_at gathers them.
		[[nodiscard]] tile_marks goal_cluster(const tile_marks& teleports, tile_coord goal, int width, int height)
		{
			tile_marks cluster(width, height);
			if (!teleports.at(goal.x, goal.y))
			{
				return cluster;
			}
			std::vector<tile_coord> frontier{goal};
			cluster.set(goal);
			while (!frontier.empty())
			{
				const tile_coord at = frontier.back();
				frontier.pop_back();
				for (const tile_delta step : direction_deltas)
				{
					const tile_coord next{at.x + step.dx, at.y + step.dy};
					if (teleports.at(next.x, next.y) && !cluster.at(next.x, next.y))
					{
						cluster.set(next);
						frontier.push_back(next);
					}
				}
			}
			return cluster;
		}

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

		void add_search(path_plan_stats& stats, const path_search_cost& cost)
		{
			++stats.searches;
			stats.expanded_nodes += cost.expanded_nodes;
			stats.budget_spent = stats.budget_spent || cost.budget_spent;
		}

		[[nodiscard]] std::vector<tile_coord> run_astar_hashed(const passability& map, tile_coord start, tile_coord goal,
		                                                       path_plan_stats& stats)
		{
			path_search_cost cost;
			std::vector<tile_coord> path = find_path(map, start, goal, path_options{}, &cost);
			add_search(stats, cost);
			return path;
		}

		[[nodiscard]] std::vector<tile_coord> run_astar_flat(const passability& map, tile_coord start, tile_coord goal,
		                                                     path_scratch& scratch, const path_request& request,
		                                                     path_plan_stats& stats)
		{
			path_search_cost cost;
			scratch.prepare(request.width, request.height);
			std::vector<tile_coord> path = find_path(map, start, goal, scratch, path_options{}, &cost);
			add_search(stats, cost);
			return path;
		}

		[[nodiscard]] std::vector<tile_coord> run_jump_point(const passability& map, tile_coord start, tile_coord goal,
		                                                     path_scratch& scratch, const path_request& request,
		                                                     path_plan_stats& stats)
		{
			jump_search_cost cost;
			std::vector<tile_coord> path =
				find_path_jump_point(map, start, goal, scratch, request.width, request.height, path_options{}, &cost);
			stats.searches += cost.searches;
			stats.expanded_nodes += cost.expanded_nodes;
			stats.scanned_tiles += cost.scanned_tiles;
			stats.budget_spent = stats.budget_spent || cost.budget_spent;
			return path;
		}

		// The median of the warm runs (every run after the first); the first alone when there is no other.
		[[nodiscard]] double warm_median(std::vector<double> runs)
		{
			if (runs.size() < 2)
			{
				return runs.empty() ? 0.0 : runs.front();
			}
			runs.erase(runs.begin());
			const std::size_t middle = runs.size() / 2;
			std::nth_element(runs.begin(), runs.begin() + static_cast<std::ptrdiff_t>(middle), runs.end());
			return runs[middle];
		}

		// A bench grid of walkable tiles the bench edits in step with a chunk_regions, as the truth to flood.
		class editable_grid final : public passability
		{
		public:
			editable_grid(const passability& source, int width, int height)
				: m_width(width), m_height(height),
				  m_open(static_cast<std::size_t>(std::max(0, width)) * static_cast<std::size_t>(std::max(0, height)), 0)
			{
				for (int y = 0; y < m_height; ++y)
				{
					for (int x = 0; x < m_width; ++x)
					{
						m_open[index_of(x, y)] = source.is_walkable(x, y) ? 1 : 0;
					}
				}
			}

			[[nodiscard]] bool is_walkable(int x, int y) const override
			{
				return x >= 0 && y >= 0 && x < m_width && y < m_height && m_open[index_of(x, y)] != 0;
			}

			void set(tile_coord tile, bool walkable)
			{
				if (tile.x >= 0 && tile.y >= 0 && tile.x < m_width && tile.y < m_height)
				{
					m_open[index_of(tile.x, tile.y)] = walkable ? 1 : 0;
				}
			}

		private:
			[[nodiscard]] std::size_t index_of(int x, int y) const
			{
				return static_cast<std::size_t>(y) * static_cast<std::size_t>(m_width) + static_cast<std::size_t>(x);
			}

			int m_width = 0;
			int m_height = 0;
			std::vector<std::uint8_t> m_open;
		};

		// Each side's region id names one id of the other: the first time it is met, and every time after.
		[[nodiscard]] bool pairs_with(std::vector<std::uint32_t>& seen, std::uint32_t from, std::uint32_t to)
		{
			if (from >= seen.size())
			{
				return false;
			}
			std::uint32_t& known = seen[from];
			if (known == region_map::no_region)
			{
				known = to;
			}
			return known == to;
		}

		// True when both name the same regions: one walkable set, and each region of one is exactly one of the other.
		[[nodiscard]] bool regions_agree(const chunk_regions& kept, const region_map& flooded, int width, int height)
		{
			std::vector<std::uint32_t> kept_to_flood(static_cast<std::size_t>(kept.region_count()) + 1,
			                                         region_map::no_region);
			std::vector<std::uint32_t> flood_to_kept(static_cast<std::size_t>(flooded.region_count()) + 1,
			                                         region_map::no_region);
			for (int y = 0; y < height; ++y)
			{
				for (int x = 0; x < width; ++x)
				{
					const std::uint32_t a = kept.region_of(x, y);
					const std::uint32_t b = flooded.region_of(x, y);
					if ((a == chunk_regions::no_region) != (b == region_map::no_region))
					{
						return false;
					}
					if (a == chunk_regions::no_region)
					{
						continue;
					}
					if (!pairs_with(kept_to_flood, a, b) || !pairs_with(flood_to_kept, b, a))
					{
						return false;
					}
				}
			}
			return true;
		}

		// The bench's change tiles: the fixture's own teleports, else walkable tiles spread evenly across the map.
		[[nodiscard]] std::vector<tile_coord> region_change_tiles(const path_fixture& fixture,
		                                                          const passability& terrain, bool& synthetic)
		{
			std::vector<tile_coord> tiles;
			for (const tile_coord tile : fixture.teleports)
			{
				if (terrain.is_walkable(tile.x, tile.y))
				{
					tiles.push_back(tile);
				}
			}
			synthetic = tiles.empty();
			if (!synthetic)
			{
				return tiles;
			}
			std::vector<tile_coord> walkable;
			for (int y = 0; y < fixture.height; ++y)
			{
				for (int x = 0; x < fixture.width; ++x)
				{
					if (terrain.is_walkable(x, y))
					{
						walkable.push_back(tile_coord{x, y});
					}
				}
			}
			const std::size_t stride = std::max<std::size_t>(1, walkable.size() / max_region_samples);
			for (std::size_t index = 0; index < walkable.size() && tiles.size() < max_region_samples; index += stride)
			{
				tiles.push_back(walkable[index]);
			}
			return tiles;
		}

	} // namespace

	std::string_view path_candidate_name(path_candidate which)
	{
		switch (which)
		{
		case path_candidate::astar_flat:
			return "astar_flat";
		case path_candidate::jump_point:
			return "jump_point";
		case path_candidate::astar_hashed:
		default:
			return "astar_hashed";
		}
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

	std::vector<tile_coord> find_path_jump_point(const passability& map, tile_coord start, tile_coord goal,
	                                             path_scratch& scratch, int width, int height,
	                                             const path_options& options, jump_search_cost* cost)
	{
		jump_search_cost spent;
		const jump_result first = search_jump_points(map, start, goal, scratch, width, height, options, spent);
		std::vector<tile_coord> path;
		if (first.reached)
		{
			path = jump_path(scratch, start, goal);
		}
		else if (options.allow_partial && first.nearest_scanned != start)
		{
			// A*'s partial ends on the reached tile nearest the goal; the jumps stepped over every tile it could
			// reach, so search again for the nearest of them, which is reachable
			const jump_result second =
				search_jump_points(map, start, first.nearest_scanned, scratch, width, height, options, spent);
			path = jump_path(scratch, start, second.reached ? first.nearest_scanned : second.end);
		}
		if (cost != nullptr)
		{
			*cost = spent;
		}
		return path;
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
		const plan_clock::time_point started = plan_clock::now();
		path_plan out;
		out.stats.candidate = m_candidate;
		out.stats.reach_check = m_reach_check;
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
		out.stats.milliseconds = elapsed_ms(started);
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
		switch (m_candidate)
		{
		case path_candidate::astar_flat:
			return run_astar_flat(map, start, goal, m_scratch, request, stats);
		case path_candidate::jump_point:
			return run_jump_point(map, start, goal, m_scratch, request, stats);
		case path_candidate::astar_hashed:
		default:
			return run_astar_hashed(map, start, goal, stats);
		}
	}

	std::vector<path_bench_case> make_path_bench_cases(const passability& terrain, const chunk_regions& regions,
	                                                   tile_coord start, const std::vector<tile_coord>& occupants,
	                                                   int width, int height)
	{
		std::vector<path_bench_case> cases;
		const std::uint32_t home = regions.region_of(start.x, start.y);
		if (home == chunk_regions::no_region)
		{
			return cases;
		}
		// one pass: the long walk is the start's farthest reachable tile; the short walk, the stand-in creature and
		// the unreachable click are the nearest of their kind at least a short walk out
		std::optional<tile_coord> long_goal;
		std::optional<tile_coord> short_goal;
		std::optional<tile_coord> spare_goal;
		std::optional<tile_coord> blocked_goal;
		int long_d = -1;
		int short_d = std::numeric_limits<int>::max();
		int spare_d = std::numeric_limits<int>::max();
		int blocked_d = std::numeric_limits<int>::max();
		for (int y = 0; y < height; ++y)
		{
			for (int x = 0; x < width; ++x)
			{
				const int d = octile_distance(start.x, start.y, x, y);
				const bool far_enough = chebyshev_distance(start.x, start.y, x, y) >= bench_short_walk_tiles;
				if (regions.region_of(x, y) != home)
				{
					if (far_enough && d < blocked_d)
					{
						blocked_d = d;
						blocked_goal = tile_coord{x, y};
					}
					continue;
				}
				if (!terrain.is_walkable(x, y))
				{
					continue;
				}
				if (d > long_d)
				{
					long_d = d;
					long_goal = tile_coord{x, y};
				}
				if (!far_enough)
				{
					continue;
				}
				if (d < short_d)
				{
					spare_d = short_d;
					spare_goal = short_goal;
					short_d = d;
					short_goal = tile_coord{x, y};
				}
				else if (d < spare_d)
				{
					spare_d = d;
					spare_goal = tile_coord{x, y};
				}
			}
		}
		// a click on a creature: the nearest real one standing on the start's ground, else a stand-in
		std::optional<tile_coord> creature_goal = spare_goal;
		int creature_d = std::numeric_limits<int>::max();
		for (const tile_coord occupant : occupants)
		{
			const int d = octile_between(start, occupant);
			if (regions.region_of(occupant.x, occupant.y) == home && occupant != start && d < creature_d)
			{
				creature_d = d;
				creature_goal = occupant;
			}
		}
		if (short_goal.has_value())
		{
			cases.push_back(path_bench_case{"short", start, *short_goal, false});
		}
		if (long_goal.has_value())
		{
			cases.push_back(path_bench_case{"long", start, *long_goal, false});
		}
		if (blocked_goal.has_value())
		{
			cases.push_back(path_bench_case{"unreachable", start, *blocked_goal, false});
		}
		if (creature_goal.has_value())
		{
			cases.push_back(path_bench_case{"occupied", start, *creature_goal, true});
		}
		return cases;
	}

	bool save_path_fixture(const path_fixture& fixture, const std::filesystem::path& file)
	{
		std::ofstream out(file, std::ios::binary | std::ios::trunc);
		if (!out)
		{
			hb::log::error("path fixture: cannot write {}", file.string());
			return false;
		}
		out << fixture_magic << ' ' << fixture_version << '\n';
		out << "map " << fixture.map_name << '\n';
		out << "size " << fixture.width << ' ' << fixture.height << '\n';
		const auto write_tiles = [&out](std::string_view name, const std::vector<tile_coord>& tiles)
		{
			out << name << ' ' << tiles.size() << '\n';
			for (const tile_coord tile : tiles)
			{
				out << tile.x << ' ' << tile.y << '\n';
			}
		};
		write_tiles("teleports", fixture.teleports);
		write_tiles("occupants", fixture.occupants);
		out << "cases " << fixture.cases.size() << '\n';
		for (const path_bench_case& entry : fixture.cases)
		{
			out << entry.label << ' ' << entry.start.x << ' ' << entry.start.y << ' ' << entry.goal.x << ' '
			    << entry.goal.y << ' ' << (entry.goal_occupied ? 1 : 0) << '\n';
		}
		out << "terrain\n";
		for (int y = 0; y < fixture.height; ++y)
		{
			std::string row(static_cast<std::size_t>(fixture.width), fixture_wall);
			for (int x = 0; x < fixture.width; ++x)
			{
				const std::size_t at =
					static_cast<std::size_t>(y) * static_cast<std::size_t>(fixture.width) + static_cast<std::size_t>(x);
				if (at < fixture.passable.size() && fixture.passable[at] != 0)
				{
					row[static_cast<std::size_t>(x)] = fixture_open;
				}
			}
			out << row << '\n';
		}
		out.flush();
		if (!out)
		{
			hb::log::error("path fixture: write to {} failed", file.string());
			return false;
		}
		return true;
	}

	std::optional<path_fixture> load_path_fixture(const std::filesystem::path& file)
	{
		std::ifstream in(file, std::ios::binary);
		if (!in)
		{
			hb::log::error("path fixture: cannot open {}", file.string());
			return std::nullopt;
		}
		path_fixture fixture;
		std::string word;
		int version = 0;
		const auto expect = [&in, &word](std::string_view name)
		{
			return static_cast<bool>(in >> word) && word == name;
		};
		const auto read_tiles = [&in, &expect](std::string_view name, std::vector<tile_coord>& tiles)
		{
			std::size_t count = 0;
			if (!expect(name) || !(in >> count))
			{
				return false;
			}
			tiles.resize(count);
			for (tile_coord& tile : tiles)
			{
				if (!(in >> tile.x >> tile.y))
				{
					return false;
				}
			}
			return true;
		};
		std::size_t case_count = 0;
		bool ok = expect(fixture_magic) && (in >> version) && version == fixture_version && expect("map") &&
		          (in >> fixture.map_name) && expect("size") && (in >> fixture.width >> fixture.height) &&
		          fixture.width > 0 && fixture.height > 0 && read_tiles("teleports", fixture.teleports) &&
		          read_tiles("occupants", fixture.occupants) && expect("cases") && (in >> case_count);
		for (std::size_t index = 0; ok && index < case_count; ++index)
		{
			path_bench_case entry;
			int occupied = 0;
			ok = static_cast<bool>(in >> entry.label >> entry.start.x >> entry.start.y >> entry.goal.x >>
			                       entry.goal.y >> occupied);
			entry.goal_occupied = occupied != 0;
			fixture.cases.push_back(std::move(entry));
		}
		ok = ok && expect("terrain");
		fixture.passable.assign(
			ok ? static_cast<std::size_t>(fixture.width) * static_cast<std::size_t>(fixture.height) : 0, 0);
		for (int y = 0; ok && y < fixture.height; ++y)
		{
			std::string row;
			ok = static_cast<bool>(in >> row) && row.size() == static_cast<std::size_t>(fixture.width);
			for (std::size_t x = 0; ok && x < row.size(); ++x)
			{
				fixture.passable[static_cast<std::size_t>(y) * row.size() + x] = row[x] == fixture_open ? 1 : 0;
			}
		}
		if (!ok)
		{
			hb::log::error("path fixture: {} is not a version {} fixture", file.string(), fixture_version);
			return std::nullopt;
		}
		return fixture;
	}

	std::vector<path_bench_row> run_path_bench(const path_fixture& fixture, int repeats)
	{
		const int width = fixture.width;
		const int height = fixture.height;
		const fixture_terrain terrain(fixture);
		tile_marks teleports(width, height);
		for (const tile_coord tile : fixture.teleports)
		{
			teleports.set(tile);
		}
		const bool has_teleports = !teleports.empty();
		chunk_regions open_regions;
		open_regions.build(terrain, width, height);
		const walled_passability terrain_less_teleports(terrain, teleports, nullptr);
		chunk_regions safe_regions;
		safe_regions.build(terrain_less_teleports, width, height);

		std::vector<path_bench_row> rows;
		const int runs = std::max(1, repeats);
		for (const path_bench_case& entry : fixture.cases)
		{
			tile_marks occupied(width, height);
			for (const tile_coord tile : fixture.occupants)
			{
				occupied.set(tile);
			}
			if (entry.goal_occupied)
			{
				occupied.set(entry.goal);
			}
			const walled_passability live(terrain, occupied, nullptr);
			const tile_marks cluster = goal_cluster(teleports, entry.goal, width, height);
			const walled_passability safe(live, teleports, &cluster);
			path_request request;
			request.open = &live;
			request.safe = has_teleports ? &safe : nullptr;
			request.open_regions = &open_regions;
			request.safe_regions = has_teleports ? &safe_regions : nullptr;
			request.start = entry.start;
			request.goal = entry.goal;
			request.width = width;
			request.height = height;
			for (const bool reach_check : {false, true})
			{
				for (const path_candidate candidate : path_candidates)
				{
					// a planner per row, so its first run pays for a cold scratch as a first click would
					path_planner planner;
					planner.set_candidate(candidate);
					planner.set_reach_check(reach_check);
					std::vector<double> timings;
					timings.reserve(static_cast<std::size_t>(runs));
					path_plan plan;
					for (int run = 0; run < runs; ++run)
					{
						plan = planner.plan(request);
						timings.push_back(plan.stats.milliseconds);
					}
					path_bench_row row;
					row.label = entry.label;
					row.candidate = candidate;
					row.reach_check = reach_check;
					row.first_ms = timings.front();
					row.median_ms = warm_median(timings);
					row.stats = plan.stats;
					row.end = plan.path.empty() ? entry.start : plan.path.back();
					row.refused = plan.refused;
					rows.push_back(std::move(row));
				}
			}
		}
		return rows;
	}

	region_update_report measure_region_updates(const path_fixture& fixture, int repeats)
	{
		region_update_report report;
		const int width = fixture.width;
		const int height = fixture.height;
		const int runs = std::max(1, repeats);
		const fixture_terrain terrain(fixture);
		tile_marks teleports(width, height);
		for (const tile_coord tile : fixture.teleports)
		{
			teleports.set(tile);
		}
		const walled_passability terrain_less_teleports(terrain, teleports, nullptr);

		// the map-load build the client pays once, against the two whole floods every change used to cost
		chunk_regions open_regions;
		chunk_regions safe_regions;
		std::vector<double> builds;
		std::vector<double> floods;
		for (int run = 0; run < runs; ++run)
		{
			const plan_clock::time_point built = plan_clock::now();
			open_regions.build(terrain, width, height);
			safe_regions.build(terrain_less_teleports, width, height);
			builds.push_back(elapsed_ms(built));
			const plan_clock::time_point flooded = plan_clock::now();
			region_map open_flood;
			open_flood.build(terrain, width, height);
			region_map safe_flood;
			safe_flood.build(terrain_less_teleports, width, height);
			floods.push_back(elapsed_ms(flooded));
		}
		report.build_first_ms = builds.front();
		report.build_median_ms = warm_median(builds);
		report.flood_median_ms = warm_median(floods);

		editable_grid safe_truth(terrain_less_teleports, width, height);
		const auto check = [&report, width, height](const chunk_regions& kept, const passability& truth)
		{
			region_map flooded;
			flooded.build(truth, width, height);
			++report.checkpoints;
			if (!regions_agree(kept, flooded, width, height))
			{
				++report.disagreements;
			}
		};
		// one tile of the safe map changes and the regions follow, timed as the client's next click pays it
		const auto change = [&safe_regions, &safe_truth](tile_coord tile, bool walkable)
		{
			const plan_clock::time_point started = plan_clock::now();
			safe_regions.set_walkable(tile.x, tile.y, walkable);
			safe_regions.refresh();
			const double spent = elapsed_ms(started);
			safe_truth.set(tile, walkable);
			return spent;
		};
		check(open_regions, terrain);
		check(safe_regions, safe_truth);

		// each teleport tile vanishes, then appears again (a stand-in tile appears, then vanishes)
		const std::vector<tile_coord> tiles = region_change_tiles(fixture, terrain, report.synthetic);
		report.changes = static_cast<int>(tiles.size());
		std::vector<double> timings;
		for (const tile_coord tile : tiles)
		{
			const bool walled = !safe_truth.is_walkable(tile.x, tile.y);
			timings.push_back(change(tile, walled));
			if (timings.size() == 1)
			{
				check(safe_regions, safe_truth);
			}
			timings.push_back(change(tile, !walled));
		}
		if (!timings.empty())
		{
			report.change_max_ms = *std::max_element(timings.begin(), timings.end());
			const std::size_t middle = timings.size() / 2;
			std::nth_element(timings.begin(), timings.begin() + static_cast<std::ptrdiff_t>(middle), timings.end());
			report.change_median_ms = timings[middle];
		}

		// every change tile at once, then one refresh: an interest area's worth arriving in one frame
		const plan_clock::time_point batched = plan_clock::now();
		for (const tile_coord tile : tiles)
		{
			const bool walkable = !safe_truth.is_walkable(tile.x, tile.y);
			safe_regions.set_walkable(tile.x, tile.y, walkable);
			safe_truth.set(tile, walkable);
		}
		safe_regions.refresh();
		report.batch_ms = elapsed_ms(batched);
		check(safe_regions, safe_truth);
		for (const tile_coord tile : tiles)
		{
			static_cast<void>(change(tile, !safe_truth.is_walkable(tile.x, tile.y)));
		}

		// a wall along a chunk seam, splitting ground the seam's links used to join: the joins must split with it
		std::vector<tile_coord> cut;
		for (int y = 0; y < height && width > chunk_regions::chunk_size; ++y)
		{
			cut.push_back(tile_coord{chunk_regions::chunk_size - 1, y});
		}
		for (int x = 0; x < width && height > chunk_regions::chunk_size; ++x)
		{
			cut.push_back(tile_coord{x, chunk_regions::chunk_size});
		}
		std::vector<tile_coord> walled;
		for (const tile_coord tile : cut)
		{
			if (safe_truth.is_walkable(tile.x, tile.y))
			{
				safe_regions.set_walkable(tile.x, tile.y, false);
				safe_truth.set(tile, false);
				walled.push_back(tile);
			}
		}
		safe_regions.refresh();
		check(safe_regions, safe_truth);
		for (const tile_coord tile : walled)
		{
			safe_regions.set_walkable(tile.x, tile.y, true);
			safe_truth.set(tile, true);
		}
		safe_regions.refresh();
		check(safe_regions, safe_truth);
		return report;
	}

	std::vector<std::size_t> path_bench_mismatches(const std::vector<path_bench_row>& rows)
	{
		std::vector<std::size_t> mismatched;
		for (std::size_t index = 0; index < rows.size(); ++index)
		{
			const path_bench_row& row = rows[index];
			const auto baseline = std::find_if(rows.begin(), rows.end(), [&row](const path_bench_row& other)
			{
				return other.label == row.label && other.reach_check == row.reach_check &&
				       other.candidate == path_candidate::astar_hashed;
			});
			if (baseline == rows.end())
			{
				continue;
			}
			if (baseline->stats.cost != row.stats.cost || baseline->end != row.end ||
			    baseline->refused != row.refused)
			{
				mismatched.push_back(index);
			}
		}
		return mismatched;
	}

} // namespace hb::shared::game
#endif
