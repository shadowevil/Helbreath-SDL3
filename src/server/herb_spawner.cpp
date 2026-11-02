#include "herb_spawner.h"

#include "shared/game/profession.h"
#include "shared/game/rock_pool.h"
#include "shared/game/tile_flags.h"
#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <exception>
#include <iterator>
#include <limits>
#include <string>
#include <utility>

// HB-0815: the herb spawner's pools (herbalism_contracts.md C.2-C.5) and its fill, claims and respawns (C.6).

namespace hb::server
{

	namespace
	{

		namespace game = hb::shared::game;

		// A summed-area table over a per-tile 0/1 mask: how many marked tiles a Chebyshev box holds, in O(1).
		class box_counter
		{
		public:
			box_counter(const std::vector<std::uint8_t>& mask, int width, int height)
				: m_width(width), m_height(height),
				  m_sums(static_cast<std::size_t>(width + 1) * static_cast<std::size_t>(height + 1), 0)
			{
				for (int y = 0; y < height; ++y)
				{
					int row = 0;
					for (int x = 0; x < width; ++x)
					{
						row += mask[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)];
						at(x + 1, y + 1) = at(x + 1, y) + row;
					}
				}
			}

			// Marked tiles with Chebyshev distance <= radius from (x, y), clipped to the map.
			[[nodiscard]] int count(int x, int y, int radius) const
			{
				const int x0 = std::max(0, x - radius);
				const int y0 = std::max(0, y - radius);
				const int x1 = std::min(m_width - 1, x + radius);
				const int y1 = std::min(m_height - 1, y + radius);
				if (x0 > x1 || y0 > y1)
				{
					return 0;
				}
				return value(x1 + 1, y1 + 1) - value(x0, y1 + 1) - value(x1 + 1, y0) + value(x0, y0);
			}

		private:
			[[nodiscard]] int& at(int x, int y)
			{
				return m_sums[static_cast<std::size_t>(y) * static_cast<std::size_t>(m_width + 1) + static_cast<std::size_t>(x)];
			}
			[[nodiscard]] int value(int x, int y) const
			{
				return m_sums[static_cast<std::size_t>(y) * static_cast<std::size_t>(m_width + 1) + static_cast<std::size_t>(x)];
			}

			int m_width = 0;
			int m_height = 0;
			std::vector<int> m_sums;
		};

		// Marks every in-map tile in the Chebyshev box of `radius` around each point.
		void stamp_boxes(std::vector<std::uint8_t>& mask, const game::map_data& map,
		                 const std::vector<game::tile_coord>& points, int radius)
		{
			for (const game::tile_coord& point : points)
			{
				for (int y = point.y - radius; y <= point.y + radius; ++y)
				{
					for (int x = point.x - radius; x <= point.x + radius; ++x)
					{
						if (map.in_bounds(x, y))
						{
							mask[map.index(x, y)] = 1;
						}
					}
				}
			}
		}

		// Per tile: the size of its 4-connected walkable component (0 when not walkable).
		std::vector<int> component_sizes(const std::vector<std::uint8_t>& walkable, int width, int height)
		{
			const std::size_t tiles = walkable.size();
			std::vector<int> label(tiles, -1);
			std::vector<int> sizes;
			std::vector<int> frontier;
			for (std::size_t start = 0; start < tiles; ++start)
			{
				if (walkable[start] == 0 || label[start] >= 0)
				{
					continue;
				}
				const int id = static_cast<int>(sizes.size());
				sizes.push_back(0);
				label[start] = id;
				frontier.assign(1, static_cast<int>(start));
				while (!frontier.empty())
				{
					const int tile = frontier.back();
					frontier.pop_back();
					++sizes.back();
					const int x = tile % width;
					const int y = tile / width;
					const std::array<std::pair<int, int>, 4> steps = {{{1, 0}, {-1, 0}, {0, 1}, {0, -1}}};
					for (const auto& [dx, dy] : steps)
					{
						const int nx = x + dx;
						const int ny = y + dy;
						if (nx < 0 || ny < 0 || nx >= width || ny >= height)
						{
							continue;
						}
						const int next = ny * width + nx;
						if (walkable[static_cast<std::size_t>(next)] != 0 && label[static_cast<std::size_t>(next)] < 0)
						{
							label[static_cast<std::size_t>(next)] = id;
							frontier.push_back(next);
						}
					}
				}
			}
			std::vector<int> size_of(tiles, 0);
			for (std::size_t tile = 0; tile < tiles; ++tile)
			{
				if (label[tile] >= 0)
				{
					size_of[tile] = sizes[static_cast<std::size_t>(label[tile])];
				}
			}
			return size_of;
		}

	} // namespace

	std::optional<herb_ground> parse_herb_ground(std::string_view text, std::string_view source)
	{
		nlohmann::json document;
		try
		{
			document = nlohmann::json::parse(std::string(text));
		}
		catch (const std::exception& failure)
		{
			log::warning("herbs: '{}' is not valid json - no grass tiles ({})", source, failure.what());
			return std::nullopt;
		}
		const auto version = document.is_object() ? document.find("version") : document.end();
		const auto share = document.is_object() ? document.find("min_share_permille") : document.end();
		const auto tiles = document.is_object() ? document.find("tiles") : document.end();
		if (!document.is_object() || version == document.end() || !version->is_number_integer() ||
		    version->get<int>() != herb_ground_file_version || share == document.end() || !share->is_number_integer() ||
		    tiles == document.end() || !tiles->is_array())
		{
			log::warning("herbs: '{}' is not a version {} herb ground file (version, min_share_permille, tiles) - no "
			             "grass tiles",
			             source, herb_ground_file_version);
			return std::nullopt;
		}
		herb_ground ground;
		ground.min_share_permille = share->get<int>();
		ground.grass_ids.assign(herb_ground_id_count, 0);
		for (const nlohmann::json& entry : *tiles)
		{
			if (!entry.is_number_integer() || entry.get<std::int64_t>() < 0 ||
			    entry.get<std::int64_t>() > std::numeric_limits<std::uint16_t>::max())
			{
				log::warning("herbs: '{}' lists a tile id that is no u16 - no grass tiles", source);
				return std::nullopt;
			}
			ground.grass_ids[static_cast<std::size_t>(entry.get<std::int64_t>())] = 1;
		}
		return ground;
	}

	herb_pools compute_herb_pools(const herb_terrain& terrain)
	{
		herb_pools pools;
		if (terrain.map == nullptr || terrain.map->width <= 0 || terrain.map->height <= 0)
		{
			return pools;
		}
		const game::map_data& map = *terrain.map;
		const int width = map.width;
		const int height = map.height;
		const std::size_t tiles = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);

		std::vector<std::uint8_t> walkable(tiles, 0);
		for (int y = 0; y < height; ++y)
		{
			for (int x = 0; x < width; ++x)
			{
				walkable[map.index(x, y)] = map.is_passable(x, y) ? 1 : 0;
			}
		}
		const std::vector<int> component = component_sizes(walkable, width, height);

		// C.3: the tiles kept clear.
		std::vector<std::uint8_t> excluded(tiles, 0);
		stamp_boxes(excluded, map, terrain.object_anchors, 0);
		stamp_boxes(excluded, map, terrain.building_tiles, herb_building_clearance_tiles - 1);
		stamp_boxes(excluded, map, terrain.fixed_spawn_points, herb_npc_clearance_tiles - 1);
		constexpr int entry_radius_squared = herb_entry_clearance_tiles * herb_entry_clearance_tiles;
		for (const game::tile_coord& entry : terrain.entry_tiles)
		{
			for (int dy = -herb_entry_clearance_tiles; dy <= herb_entry_clearance_tiles; ++dy)
			{
				for (int dx = -herb_entry_clearance_tiles; dx <= herb_entry_clearance_tiles; ++dx)
				{
					if (dx * dx + dy * dy <= entry_radius_squared && map.in_bounds(entry.x + dx, entry.y + dy))
					{
						excluded[map.index(entry.x + dx, entry.y + dy)] = 1;
					}
				}
			}
		}

		// C.2: the predicates' masks.
		const bool has_grass = terrain.ground != nullptr && !terrain.ground->grass_ids.empty();
		std::vector<std::uint8_t> grass(tiles, 0);
		std::vector<std::uint8_t> cover(tiles, 0);
		std::vector<std::uint8_t> anchors(tiles, 0);
		std::vector<std::uint8_t> shade(tiles, 0);
		for (int y = 0; y < height; ++y)
		{
			for (int x = 0; x < width; ++x)
			{
				const std::size_t at = map.index(x, y);
				grass[at] = has_grass && at < map.tile_id.size() && terrain.ground->is_grass(map.tile_id[at]) ? 1 : 0;
				cover[at] = game::rock_terrain_wall(map, x, y) ? 1 : 0;
			}
		}
		stamp_boxes(cover, map, terrain.tree_tiles, 0);
		stamp_boxes(anchors, map, terrain.tree_anchors, 0);
		for (const game::tile_coord& tree : terrain.tree_anchors)
		{
			for (int dy = -herb_shade_behind_tiles; dy <= 0; ++dy)
			{
				for (int dx = -herb_shade_side_tiles; dx <= herb_shade_side_tiles; ++dx)
				{
					if (map.in_bounds(tree.x + dx, tree.y + dy))
					{
						shade[map.index(tree.x + dx, tree.y + dy)] = 1;
					}
				}
			}
		}
		const box_counter cover_near(cover, width, height);
		const box_counter trees_near(anchors, width, height);
		const box_counter grass_near(grass, width, height);
		constexpr int open_grass_box = 9; // the tile and its 8 neighbours
		constexpr int neighbour_reach = 1;

		for (int y = 0; y < height; ++y)
		{
			for (int x = 0; x < width; ++x)
			{
				const std::size_t at = map.index(x, y);
				if (walkable[at] == 0)
				{
					continue;
				}
				++pools.counts.walkable;
				if (component[at] < game::rock_pool_min_component_tiles || excluded[at] != 0 ||
				    game::has_tile_flag(map, x, y, game::tile_flag::farm))
				{
					continue;
				}
				++pools.counts.eligible;
				const bool wall_beside = game::rock_terrain_wall(map, x + 1, y) || game::rock_terrain_wall(map, x - 1, y) ||
				                         game::rock_terrain_wall(map, x, y + 1) || game::rock_terrain_wall(map, x, y - 1);
				const bool root_cover = cover[at] == 0 && cover_near.count(x, y, herb_root_cover_max_tiles) > 0 &&
				                        (herb_root_cover_min_tiles <= 1 ||
				                         cover_near.count(x, y, herb_root_cover_min_tiles - 1) == 0);
				const bool forest_edge = trees_near.count(x, y, herb_forest_edge_min_tiles - 1) == 0 &&
				                         trees_near.count(x, y, herb_forest_edge_max_tiles) > 0 &&
				                         trees_near.count(x, y, herb_forest_edge_reach_tiles) >= herb_forest_edge_min_trees;
				const bool in_bounds_box = x >= neighbour_reach && y >= neighbour_reach && x + neighbour_reach < width &&
				                           y + neighbour_reach < height;
				const bool open_grass = in_bounds_box && grass_near.count(x, y, neighbour_reach) == open_grass_box;
				std::optional<game::herb_group> group;
				if (terrain.underground && wall_beside)
				{
					group = game::herb_group::glowcap;
				}
				else if (!terrain.underground && shade[at] != 0)
				{
					group = game::herb_group::mushroom;
				}
				else if (grass[at] != 0 && root_cover)
				{
					group = game::herb_group::root;
				}
				else if (grass[at] != 0 && forest_edge)
				{
					group = game::herb_group::berry;
				}
				else if (open_grass)
				{
					group = game::herb_group::flower;
				}
				if (group.has_value())
				{
					const std::size_t index = herb_group_index(*group);
					pools.by_group[index].push_back(static_cast<int>(at));
					++pools.counts.by_group[index];
				}
			}
		}
		return pools;
	}

	herb_spawner::herb_spawner(std::int64_t map_id, int map_width, int map_height, herb_pools pools, int density,
	                           std::vector<herb_kind> kinds)
		: m_map_id(map_id), m_width(map_width), m_height(map_height),
		  m_areas_across((map_width + herb_area_size_tiles - 1) / herb_area_size_tiles), m_pools(std::move(pools)),
		  m_kinds(std::move(kinds))
	{
		const std::size_t tiles = static_cast<std::size_t>(std::max(0, m_width)) * static_cast<std::size_t>(std::max(0, m_height));
		m_group_at.assign(tiles, 0);
		for (std::size_t group = 0; group < herb_group_count; ++group)
		{
			std::vector<int>& pool = m_pools.by_group[group];
			std::erase_if(pool, [tiles](int tile) { return tile < 0 || static_cast<std::size_t>(tile) >= tiles; });
			std::ranges::sort(pool);
			for (const int tile : pool)
			{
				m_group_at[static_cast<std::size_t>(tile)] = static_cast<std::uint8_t>(group + 1);
				m_area_tiles[group][area_of(tile)].push_back(tile);
			}
			const bool grown = std::ranges::any_of(m_kinds, [group](const herb_kind& kind)
			                                       { return herb_group_index(kind.group) == group && !kind.gameobject_ids.empty(); });
			m_caps[group] = grown ? herb_group_cap(static_cast<int>(pool.size()), density) : 0;
		}
	}

	int herb_spawner::area_of(int tile) const
	{
		const int x = tile % m_width;
		const int y = tile / m_width;
		return (y / herb_area_size_tiles) * m_areas_across + x / herb_area_size_tiles;
	}

	int herb_spawner::chebyshev(int tile_a, int tile_b) const
	{
		return hb::shared::game::chebyshev_distance(tile_a % m_width, tile_a / m_width, tile_b % m_width, tile_b / m_width);
	}

	std::vector<herb_kind> herbs_for_tier(const std::vector<herb_kind>& kinds, int map_tier)
	{
		std::vector<herb_kind> grown;
		std::ranges::copy_if(kinds, std::back_inserter(grown),
		                     [map_tier](const herb_kind& kind) { return kind.min_map_tier <= map_tier; });
		return grown;
	}

	int herb_spawner::tick(double now, hb::shared::util::rng& roll, const herb_place_fn& place, int players)
	{
		int placed = 0;
		// The waiting slots count down by the clock's elapsed time at the map's regrowth rate (C.9); one subtraction
		// for all keeps the list sorted.
		const double elapsed = m_clocked ? std::max(0.0, now - m_last_tick_seconds) : 0.0;
		m_clocked = true;
		m_last_tick_seconds = now;
		const double regrown = elapsed * herb_regrow_rate(players, m_regrow_players);
		for (pending_slot& slot : m_pending)
		{
			slot.remaining_seconds -= regrown;
		}
		if (!m_filled)
		{
			// The boot fill: every group to its cap at once (no cap exceeds herb_group_cap_max).
			m_filled = true;
			m_next_top_up_seconds = now + herb_retry_seconds;
			placed += fill_all(herb_group_cap_max, roll, place);
		}
		else if (now >= m_next_top_up_seconds)
		{
			// A group the boot fill left short keeps trying, bounded, until it holds its cap.
			m_next_top_up_seconds = now + herb_retry_seconds;
			placed += fill_all(herb_top_up_per_tick, roll, place);
		}
		// The due slots leave the list first: a failed one comes back with its retry time, past this tick's.
		std::vector<pending_slot> due;
		while (!m_pending.empty() && m_pending.front().remaining_seconds <= herb_due_epsilon_seconds)
		{
			due.push_back(m_pending.front());
			m_pending.erase(m_pending.begin());
		}
		for (pending_slot& slot : due)
		{
			if (fire_slot(slot, roll, place))
			{
				++placed;
				continue;
			}
			++slot.tries;
			slot.remaining_seconds = herb_retry_seconds;
			const auto at = std::ranges::upper_bound(m_pending, slot.remaining_seconds, {}, &pending_slot::remaining_seconds);
			m_pending.insert(at, slot);
		}
		return placed;
	}

	int herb_spawner::fill_all(int limit, hb::shared::util::rng& roll, const herb_place_fn& place)
	{
		int placed = 0;
		for (std::size_t group = 0; group < herb_group_count; ++group)
		{
			placed += group == herb_group_index(hb::shared::game::herb_group::berry) ? fill_berries(group, limit, roll, place)
			                                                                        : fill_group(group, limit, roll, place);
		}
		return placed;
	}

	int herb_spawner::taken_slots(std::size_t group_index) const
	{
		const auto waiting = std::ranges::count(m_pending, group_index, &pending_slot::group_index);
		return m_live_count[group_index] + static_cast<int>(waiting);
	}

	int herb_spawner::fill_group(std::size_t group_index, int limit, hb::shared::util::rng& roll,
	                             const herb_place_fn& place)
	{
		const std::vector<int>& pool = m_pools.by_group[group_index];
		int placed = 0;
		while (placed < limit && taken_slots(group_index) < m_caps[group_index] && !pool.empty())
		{
			const herb_kind* kind = roll_herb(group_index, roll);
			if (kind == nullptr)
			{
				break;
			}
			bool put = false;
			for (int probe = 0; probe < herb_fill_probes && !put; ++probe)
			{
				const int tile = pool[static_cast<std::size_t>(roll.range(0, static_cast<int>(pool.size()) - 1))];
				put = tile_free(tile) && put_plant(tile, *kind, 0, roll, place);
			}
			if (!put)
			{
				break; // the pool is crowded or refused: a later top-up tries again
			}
			++placed;
		}
		return placed;
	}

	int herb_spawner::fill_berries(std::size_t group_index, int limit, hb::shared::util::rng& roll,
	                               const herb_place_fn& place)
	{
		const std::vector<int>& pool = m_pools.by_group[group_index];
		int placed = 0;
		while (placed < limit && taken_slots(group_index) < m_caps[group_index] && !pool.empty())
		{
			const herb_kind* kind = roll_herb(group_index, roll);
			if (kind == nullptr)
			{
				break;
			}
			const std::int64_t cluster_id = m_next_cluster_id++;
			int seed = -1;
			for (int probe = 0; probe < herb_fill_probes && seed < 0; ++probe)
			{
				const int tile = pool[static_cast<std::size_t>(roll.range(0, static_cast<int>(pool.size()) - 1))];
				if (tile_free(tile) && put_plant(tile, *kind, cluster_id, roll, place))
				{
					seed = tile;
				}
			}
			if (seed < 0)
			{
				break;
			}
			++placed;
			// The rest of the cluster: one herb, within the radius of the seed, apart from each other (tile_free keeps
			// every plant two tiles from the next, the member spacing). Too few tiles keeps what it placed.
			const int size = roll.range(herb_berry_cluster_min, herb_berry_cluster_max);
			const int seed_x = seed % m_width;
			const int seed_y = seed / m_width;
			for (int member = 1; member < size && taken_slots(group_index) < m_caps[group_index]; ++member)
			{
				std::vector<int> near;
				for (int y = seed_y - herb_berry_cluster_radius_tiles; y <= seed_y + herb_berry_cluster_radius_tiles; ++y)
				{
					for (int x = seed_x - herb_berry_cluster_radius_tiles; x <= seed_x + herb_berry_cluster_radius_tiles; ++x)
					{
						if (x < 0 || y < 0 || x >= m_width || y >= m_height)
						{
							continue;
						}
						const int tile = y * m_width + x;
						if (in_pool(group_index, tile) && tile_free(tile))
						{
							near.push_back(tile);
						}
					}
				}
				if (!place_on_any(std::move(near), *kind, cluster_id, roll, place))
				{
					break;
				}
				++placed;
			}
		}
		return placed;
	}

	bool herb_spawner::fire_slot(pending_slot& slot, hb::shared::util::rng& roll, const herb_place_fn& place)
	{
		const herb_kind* kind = kind_of(slot.herb_id);
		if (kind == nullptr)
		{
			return true; // the herb left the map's kinds: the slot is dropped (never retried)
		}
		const std::size_t group = slot.group_index;
		const auto usable = [this, &slot, group](int tile)
		{
			return tile != slot.last_tile && in_pool(group, tile) && tile_free(tile);
		};
		if (slot.tries >= herb_area_retries)
		{
			// The area stayed full: any free tile of the group on the map, so the cap holds.
			const std::vector<int>& pool = m_pools.by_group[group];
			for (int probe = 0; probe < herb_fill_probes && !pool.empty(); ++probe)
			{
				const int tile = pool[static_cast<std::size_t>(roll.range(0, static_cast<int>(pool.size()) - 1))];
				if (usable(tile) && put_plant(tile, *kind, group == herb_group_index(hb::shared::game::herb_group::berry)
				                                               ? m_next_cluster_id++
				                                               : 0,
				                              roll, place))
				{
					return true;
				}
			}
			return false;
		}
		if (group == herb_group_index(hb::shared::game::herb_group::berry))
		{
			// A bush of the same herb in the area whose cluster is short takes the newcomer 2-3 tiles away.
			for (const auto& [bush_tile, plant] : m_live)
			{
				if (plant.herb_id != slot.herb_id || area_of(bush_tile) != slot.area || plant.cluster_id == 0 ||
				    live_in_cluster(plant.cluster_id) >= herb_berry_cluster_max)
				{
					continue;
				}
				const int bush_x = bush_tile % m_width;
				const int bush_y = bush_tile / m_width;
				std::vector<int> rejoin;
				for (int y = bush_y - herb_berry_rejoin_max_tiles; y <= bush_y + herb_berry_rejoin_max_tiles; ++y)
				{
					for (int x = bush_x - herb_berry_rejoin_max_tiles; x <= bush_x + herb_berry_rejoin_max_tiles; ++x)
					{
						if (x < 0 || y < 0 || x >= m_width || y >= m_height)
						{
							continue;
						}
						const int tile = y * m_width + x;
						if (chebyshev(tile, bush_tile) >= herb_berry_rejoin_min_tiles && area_of(tile) == slot.area &&
						    usable(tile))
						{
							rejoin.push_back(tile);
						}
					}
				}
				const std::int64_t cluster_id = plant.cluster_id; // put_plant rehashes m_live: copy before
				if (place_on_any(std::move(rejoin), *kind, cluster_id, roll, place))
				{
					return true;
				}
			}
		}
		const auto area = m_area_tiles[group].find(slot.area);
		if (area == m_area_tiles[group].end())
		{
			return false;
		}
		std::vector<int> candidates;
		for (const int tile : area->second)
		{
			if (usable(tile))
			{
				candidates.push_back(tile);
			}
		}
		const std::int64_t cluster_id =
			group == herb_group_index(hb::shared::game::herb_group::berry) ? m_next_cluster_id++ : 0;
		return place_on_any(std::move(candidates), *kind, cluster_id, roll, place);
	}

	bool herb_spawner::place_on_any(std::vector<int> candidates, const herb_kind& kind, std::int64_t cluster_id,
	                                hb::shared::util::rng& roll, const herb_place_fn& place)
	{
		for (int attempt = 0; attempt < herb_fill_probes && !candidates.empty(); ++attempt)
		{
			const std::size_t pick = static_cast<std::size_t>(roll.range(0, static_cast<int>(candidates.size()) - 1));
			const int tile = candidates[pick];
			candidates[pick] = candidates.back();
			candidates.pop_back();
			if (tile_free(tile) && put_plant(tile, kind, cluster_id, roll, place))
			{
				return true;
			}
		}
		return false;
	}

	bool herb_spawner::put_plant(int tile, const herb_kind& kind, std::int64_t cluster_id, hb::shared::util::rng& roll,
	                             const herb_place_fn& place)
	{
		const std::int64_t gameobject_id = roll_variant(kind, roll);
		const std::optional<std::uint32_t> object_id = place(tile % m_width, tile / m_width, gameobject_id);
		if (!object_id.has_value())
		{
			return false;
		}
		const std::size_t group = herb_group_index(kind.group);
		m_live.insert_or_assign(tile, live_plant{.object_id = *object_id,
		                                         .herb_id = kind.herb_id,
		                                         .group_index = group,
		                                         .cluster_id = cluster_id,
		                                         .claimed_by = 0});
		m_tile_by_object.insert_or_assign(*object_id, tile);
		++m_live_count[group];
		return true;
	}

	bool herb_spawner::used(std::uint32_t object_id, hb::shared::util::rng& roll)
	{
		const auto found = m_tile_by_object.find(object_id);
		if (found == m_tile_by_object.end())
		{
			return false;
		}
		const int tile = found->second;
		m_tile_by_object.erase(found);
		const auto plant = m_live.find(tile);
		if (plant == m_live.end())
		{
			return false; // unreachable: the two maps move together
		}
		const pending_slot slot{.herb_id = plant->second.herb_id,
		                        .group_index = plant->second.group_index,
		                        .area = area_of(tile),
		                        .last_tile = tile,
		                        .remaining_seconds = static_cast<double>(roll.range(hb::shared::game::herb_respawn_seconds_min,
		                                                                            hb::shared::game::herb_respawn_seconds_max)),
		                        .tries = 0};
		--m_live_count[plant->second.group_index];
		m_live.erase(plant);
		const auto at = std::ranges::upper_bound(m_pending, slot.remaining_seconds, {}, &pending_slot::remaining_seconds);
		m_pending.insert(at, slot);
		return true;
	}

	std::optional<std::int64_t> herb_spawner::herb_of(std::uint32_t object_id) const
	{
		const auto found = m_tile_by_object.find(object_id);
		if (found == m_tile_by_object.end())
		{
			return std::nullopt;
		}
		return m_live.at(found->second).herb_id;
	}

	std::uint32_t herb_spawner::claimant(std::uint32_t object_id) const
	{
		const auto found = m_tile_by_object.find(object_id);
		return found != m_tile_by_object.end() ? m_live.at(found->second).claimed_by : 0;
	}

	bool herb_spawner::claim(std::uint32_t object_id, std::uint32_t entity_id)
	{
		const auto found = m_tile_by_object.find(object_id);
		if (found == m_tile_by_object.end())
		{
			return false;
		}
		m_live.at(found->second).claimed_by = entity_id;
		return true;
	}

	void herb_spawner::release(std::uint32_t object_id, std::uint32_t entity_id)
	{
		const auto found = m_tile_by_object.find(object_id);
		if (found == m_tile_by_object.end())
		{
			return;
		}
		live_plant& plant = m_live.at(found->second);
		if (plant.claimed_by == entity_id)
		{
			plant.claimed_by = 0;
		}
	}

	const herb_kind* herb_spawner::roll_herb(std::size_t group_index, hb::shared::util::rng& roll) const
	{
		int total = 0;
		for (const herb_kind& kind : m_kinds)
		{
			if (herb_group_index(kind.group) == group_index && !kind.gameobject_ids.empty())
			{
				total += std::max(1, kind.spawn_weight);
			}
		}
		if (total == 0)
		{
			return nullptr;
		}
		int pick = roll.range(1, total);
		for (const herb_kind& kind : m_kinds)
		{
			if (herb_group_index(kind.group) != group_index || kind.gameobject_ids.empty())
			{
				continue;
			}
			pick -= std::max(1, kind.spawn_weight);
			if (pick <= 0)
			{
				return &kind;
			}
		}
		return nullptr; // unreachable: the picks sum to the total
	}

	const herb_kind* herb_spawner::kind_of(std::int64_t herb_id) const
	{
		const auto found = std::ranges::find(m_kinds, herb_id, &herb_kind::herb_id);
		return found != m_kinds.end() && !found->gameobject_ids.empty() ? &*found : nullptr;
	}

	std::int64_t herb_spawner::roll_variant(const herb_kind& kind, hb::shared::util::rng& roll)
	{
		return kind.gameobject_ids[static_cast<std::size_t>(roll.range(0, static_cast<int>(kind.gameobject_ids.size()) - 1))];
	}

	bool herb_spawner::in_pool(std::size_t group_index, int tile) const
	{
		return tile >= 0 && static_cast<std::size_t>(tile) < m_group_at.size() &&
		       m_group_at[static_cast<std::size_t>(tile)] == group_index + 1;
	}

	bool herb_spawner::tile_free(int tile) const
	{
		const int x = tile % m_width;
		const int y = tile / m_width;
		for (int ny = y - herb_live_spacing_tiles; ny <= y + herb_live_spacing_tiles; ++ny)
		{
			for (int nx = x - herb_live_spacing_tiles; nx <= x + herb_live_spacing_tiles; ++nx)
			{
				if (nx >= 0 && ny >= 0 && nx < m_width && ny < m_height && m_live.contains(ny * m_width + nx))
				{
					return false;
				}
			}
		}
		return true;
	}

	int herb_spawner::live_in_cluster(std::int64_t cluster_id) const
	{
		return static_cast<int>(std::ranges::count_if(m_live, [cluster_id](const auto& entry)
		                                              { return entry.second.cluster_id == cluster_id; }));
	}

	herb_spawner_report herb_spawner::report() const
	{
		herb_spawner_report state;
		for (std::size_t group = 0; group < herb_group_count; ++group)
		{
			state.pool[group] = static_cast<int>(m_pools.by_group[group].size());
			state.cap[group] = m_caps[group];
			state.live[group] = m_live_count[group];
		}
		state.pending_respawns = static_cast<int>(m_pending.size());
		state.claimed = static_cast<int>(
			std::ranges::count_if(m_live, [](const auto& entry) { return entry.second.claimed_by != 0; }));
		return state;
	}

#ifdef DEF_CLAUDE_TESTING
	std::vector<int> herb_spawner::self_test_live_tiles(hb::shared::game::herb_group group) const
	{
		std::vector<int> tiles;
		for (const auto& [tile, plant] : m_live)
		{
			if (plant.group_index == herb_group_index(group))
			{
				tiles.push_back(tile);
			}
		}
		std::ranges::sort(tiles);
		return tiles;
	}

	std::optional<std::uint32_t> herb_spawner::self_test_plant_at(int x, int y) const
	{
		if (x < 0 || y < 0 || x >= m_width || y >= m_height)
		{
			return std::nullopt;
		}
		const auto found = m_live.find(y * m_width + x);
		return found != m_live.end() ? std::optional<std::uint32_t>(found->second.object_id) : std::nullopt;
	}

	std::vector<std::vector<int>> herb_spawner::self_test_berry_clusters() const
	{
		std::unordered_map<std::int64_t, std::vector<int>> by_cluster;
		for (const auto& [tile, plant] : m_live)
		{
			if (plant.cluster_id != 0)
			{
				by_cluster[plant.cluster_id].push_back(tile);
			}
		}
		std::vector<std::vector<int>> clusters;
		for (auto& [cluster_id, members] : by_cluster)
		{
			std::ranges::sort(members);
			clusters.push_back(std::move(members));
		}
		return clusters;
	}

	std::vector<double> herb_spawner::self_test_due_times() const
	{
		std::vector<double> due;
		for (const pending_slot& slot : m_pending)
		{
			due.push_back(slot.remaining_seconds);
		}
		return due;
	}
#endif

} // namespace hb::server
