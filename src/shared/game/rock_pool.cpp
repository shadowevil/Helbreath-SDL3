#include "shared/game/rock_pool.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <limits>
#include <utility>

namespace hb::shared::game
{

	namespace
	{
		// The 4-neighbourhood in render_walkability.py's NEIGHBOURS_4 order (the Tarjan walk visits in this order).
		constexpr std::array<std::pair<int, int>, 4> neighbours_4 = {{{1, 0}, {-1, 0}, {0, 1}, {0, -1}}};
		// The passage-width axes: horizontal, vertical and the two diagonals (WIDTH_AXES).
		constexpr std::array<std::pair<int, int>, 4> width_axes = {{{1, 0}, {0, 1}, {1, 1}, {1, -1}}};
		constexpr int no_label = -1;
		// One frame of rock_articulation_points' iterative walk: the tile, the tile it was reached from (or none), and
		// the next 4-neighbour direction to try.
		constexpr int rock_tarjan_no_parent = -1;
		struct rock_tarjan_frame
		{
			int node = 0;
			int parent = rock_tarjan_no_parent;
			std::size_t direction = 0;
		};
	} // namespace

	bool rock_terrain_walkable(const map_data& map, int x, int y)
	{
		if (!map.in_bounds(x, y))
		{
			return false;
		}
		return (map.attributes[map.index(x, y)] & (map_flags::blocked | map_flags::water)) == 0;
	}

	bool rock_terrain_wall(const map_data& map, int x, int y)
	{
		if (!map.in_bounds(x, y))
		{
			return false;
		}
		const std::uint8_t bits = map.attributes[map.index(x, y)];
		return (bits & map_flags::blocked) != 0 && (bits & map_flags::water) == 0;
	}

	std::vector<std::uint8_t> rock_articulation_points(const map_data& map)
	{
		const std::size_t count = static_cast<std::size_t>(map.width) * static_cast<std::size_t>(map.height);
		std::vector<int> disc(count, 0);
		std::vector<int> low(count, 0);
		std::vector<std::uint8_t> found(count, 0);
		std::vector<rock_tarjan_frame> stack;
		int timer = 0;
		for (int root = 0; root < static_cast<int>(count); ++root)
		{
			if (disc[static_cast<std::size_t>(root)] != 0 ||
			    !rock_terrain_walkable(map, root % map.width, root / map.width))
			{
				continue;
			}
			++timer;
			disc[static_cast<std::size_t>(root)] = timer;
			low[static_cast<std::size_t>(root)] = timer;
			int root_children = 0;
			stack.push_back(rock_tarjan_frame{.node = root, .parent = rock_tarjan_no_parent, .direction = 0});
			while (!stack.empty())
			{
				rock_tarjan_frame& top = stack.back();
				const int node = top.node;
				if (top.direction < neighbours_4.size())
				{
					const auto [dx, dy] = neighbours_4[top.direction];
					++top.direction;
					const int next_x = node % map.width + dx;
					const int next_y = node / map.width + dy;
					if (!rock_terrain_walkable(map, next_x, next_y))
					{
						continue;
					}
					const int next = next_y * map.width + next_x;
					if (next == top.parent)
					{
						continue;
					}
					if (disc[static_cast<std::size_t>(next)] != 0)
					{
						low[static_cast<std::size_t>(node)] =
							std::min(low[static_cast<std::size_t>(node)], disc[static_cast<std::size_t>(next)]);
						continue;
					}
					++timer;
					disc[static_cast<std::size_t>(next)] = timer;
					low[static_cast<std::size_t>(next)] = timer;
					if (node == root)
					{
						++root_children;
					}
					stack.push_back(rock_tarjan_frame{.node = next, .parent = node, .direction = 0}); // `top` is stale from here
					continue;
				}
				stack.pop_back();
				if (stack.empty())
				{
					continue;
				}
				const int up = stack.back().node;
				low[static_cast<std::size_t>(up)] =
					std::min(low[static_cast<std::size_t>(up)], low[static_cast<std::size_t>(node)]);
				if (up != root && low[static_cast<std::size_t>(node)] >= disc[static_cast<std::size_t>(up)])
				{
					found[static_cast<std::size_t>(up)] = 1;
				}
			}
			if (root_children > 1)
			{
				found[static_cast<std::size_t>(root)] = 1;
			}
		}
		return found;
	}

	std::vector<int> rock_passage_widths(const map_data& map)
	{
		const std::size_t count = static_cast<std::size_t>(map.width) * static_cast<std::size_t>(map.height);
		std::vector<int> width(count, 0);
		for (int y = 0; y < map.height; ++y)
		{
			for (int x = 0; x < map.width; ++x)
			{
				if (rock_terrain_walkable(map, x, y))
				{
					width[map.index(x, y)] = std::numeric_limits<int>::max();
				}
			}
		}
		std::vector<std::size_t> run;
		for (const auto& [dx, dy] : width_axes)
		{
			for (int y = 0; y < map.height; ++y)
			{
				for (int x = 0; x < map.width; ++x)
				{
					// a run starts where the tile behind it on this axis is not walkable
					if (!rock_terrain_walkable(map, x, y) || rock_terrain_walkable(map, x - dx, y - dy))
					{
						continue;
					}
					run.clear();
					for (int at_x = x, at_y = y; rock_terrain_walkable(map, at_x, at_y); at_x += dx, at_y += dy)
					{
						run.push_back(map.index(at_x, at_y));
					}
					const int length = static_cast<int>(run.size());
					for (const std::size_t tile : run)
					{
						width[tile] = std::min(width[tile], length);
					}
				}
			}
		}
		return width;
	}

	std::vector<std::uint8_t> rock_clearance_squares(const map_data& map)
	{
		constexpr int side = rock_pool_clearance_square;
		const int width = map.width;
		const int height = map.height;
		const std::size_t stride = static_cast<std::size_t>(width) + 1;
		// sat[(y * stride) + x] = walkable tiles in [0, x) x [0, y)
		std::vector<int> sat(stride * (static_cast<std::size_t>(height) + 1), 0);
		for (int y = 0; y < height; ++y)
		{
			int row = 0;
			for (int x = 0; x < width; ++x)
			{
				row += rock_terrain_walkable(map, x, y) ? 1 : 0;
				sat[static_cast<std::size_t>(y + 1) * stride + static_cast<std::size_t>(x + 1)] =
					sat[static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x + 1)] + row;
			}
		}
		const auto at = [&sat, stride](int x, int y)
		{ return sat[static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x)]; };
		std::vector<std::uint8_t> roomy(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), 0);
		for (int y = 0; y + side <= height; ++y)
		{
			for (int x = 0; x + side <= width; ++x)
			{
				if (at(x + side, y + side) - at(x, y + side) - at(x + side, y) + at(x, y) != side * side)
				{
					continue;
				}
				for (int offset_y = 0; offset_y < side; ++offset_y)
				{
					for (int offset_x = 0; offset_x < side; ++offset_x)
					{
						roomy[map.index(x + offset_x, y + offset_y)] = 1;
					}
				}
			}
		}
		return roomy;
	}

	rock_pool compute_rock_pool(const map_data& map, std::span<const tile_coord> entry_tiles)
	{
		rock_pool pool;
		const std::size_t count = static_cast<std::size_t>(map.width) * static_cast<std::size_t>(map.height);
		if (count == 0 || map.attributes.size() < count)
		{
			return pool;
		}

		// 1. walkable against a real wall
		std::vector<int> candidates;
		for (int y = 0; y < map.height; ++y)
		{
			for (int x = 0; x < map.width; ++x)
			{
				if (!rock_terrain_walkable(map, x, y))
				{
					continue;
				}
				const bool against_wall = std::ranges::any_of(neighbours_4, [&map, x, y](const std::pair<int, int>& step)
				                                              { return rock_terrain_wall(map, x + step.first, y + step.second); });
				if (against_wall)
				{
					candidates.push_back(y * map.width + x);
				}
			}
		}
		pool.counts.wall_adjacent = static_cast<int>(candidates.size());

		// 2. reachable: in a 4-connected walkable component of rock_pool_min_component_tiles or more
		std::vector<int> label(count, no_label);
		std::vector<int> sizes;
		std::vector<int> frontier;
		for (int start = 0; start < static_cast<int>(count); ++start)
		{
			if (label[static_cast<std::size_t>(start)] != no_label ||
			    !rock_terrain_walkable(map, start % map.width, start / map.width))
			{
				continue;
			}
			const int component = static_cast<int>(sizes.size());
			label[static_cast<std::size_t>(start)] = component;
			frontier.assign(1, start);
			int size = 0;
			while (!frontier.empty())
			{
				const int at = frontier.back();
				frontier.pop_back();
				++size;
				for (const auto& [dx, dy] : neighbours_4)
				{
					const int next_x = at % map.width + dx;
					const int next_y = at / map.width + dy;
					if (!rock_terrain_walkable(map, next_x, next_y))
					{
						continue;
					}
					const std::size_t next = map.index(next_x, next_y);
					if (label[next] == no_label)
					{
						label[next] = component;
						frontier.push_back(static_cast<int>(next));
					}
				}
			}
			sizes.push_back(size);
		}
		std::erase_if(candidates, [&label, &sizes](int tile)
		              { return sizes[static_cast<std::size_t>(label[static_cast<std::size_t>(tile)])] <
		                       rock_pool_min_component_tiles; });
		pool.counts.reachable = static_cast<int>(candidates.size());

		// 3. not a choke point
		const std::vector<std::uint8_t> cuts = rock_articulation_points(map);
		std::erase_if(candidates, [&cuts](int tile) { return cuts[static_cast<std::size_t>(tile)] != 0; });
		pool.counts.not_choke = static_cast<int>(candidates.size());

		// 4. passage width
		const std::vector<int> widths = rock_passage_widths(map);
		std::erase_if(candidates, [&widths](int tile)
		              { return widths[static_cast<std::size_t>(tile)] < rock_pool_min_passage_width; });
		pool.counts.wide_enough = static_cast<int>(candidates.size());

		// 5. inside a fully walkable square (slanted two-wide gaps cross no width axis)
		const std::vector<std::uint8_t> roomy = rock_clearance_squares(map);
		std::erase_if(candidates, [&roomy](int tile) { return roomy[static_cast<std::size_t>(tile)] == 0; });
		pool.counts.roomy = static_cast<int>(candidates.size());

		// 6. strictly farther than the clearance from every entry tile
		constexpr int clearance_squared = rock_pool_entrance_clearance_tiles * rock_pool_entrance_clearance_tiles;
		std::erase_if(candidates, [&map, entry_tiles](int tile)
		              {
			              const int x = tile % map.width;
			              const int y = tile / map.width;
			              return std::ranges::any_of(entry_tiles, [x, y](const tile_coord& entry)
			                                         {
				                                         const int dx = x - entry.x;
				                                         const int dy = y - entry.y;
				                                         return dx * dx + dy * dy <= clearance_squared;
			                                         });
		              });
		pool.counts.clear_of_entries = static_cast<int>(candidates.size());
		pool.tiles = std::move(candidates);
		return pool;
	}

} // namespace hb::shared::game
