#include "rock_spawner.h"

#include <algorithm>
#include <utility>

namespace hb::server
{

	namespace unix_time = hb::shared::util;

	rock_spawner::rock_spawner(std::int64_t map_id, int map_width, std::vector<int> pool, int cap, rock_tier_tables tables,
	                           row_id_sequence* respawn_ids)
		: m_map_id(map_id), m_width(map_width), m_pool(std::move(pool)), m_cap(cap), m_tables(std::move(tables)),
		  m_respawn_ids(respawn_ids)
	{
		std::ranges::sort(m_pool);
		m_in_pool.assign(m_pool.empty() ? 0 : static_cast<std::size_t>(m_pool.back()) + 1, 0);
		for (const int tile : m_pool)
		{
			m_in_pool[static_cast<std::size_t>(tile)] = 1;
		}
	}

	rock_boot_mode rock_spawner::boot_mode_for(int cooling_tiles, int live_rocks)
	{
		if (cooling_tiles == 0 && live_rocks == 0)
		{
			return rock_boot_mode::fresh_fill;
		}
		return rock_boot_mode::restore;
	}

	rock_boot_mode rock_spawner::restore(const rock_saved_state& saved, unix_time::unix_seconds now,
	                                     const rock_place_fn& place)
	{
		const auto tile_of = [this](int x, int y) -> std::optional<int>
		{
			if (x < 0 || y < 0 || x >= m_width)
			{
				return std::nullopt;
			}
			return y * m_width + x;
		};

		// Expired cooldowns are cleared; the rest still bar their tile.
		for (const rock_saved_state::cooldown_row& row : saved.cooldowns)
		{
			const std::optional<int> tile = tile_of(row.x, row.y);
			if (row.available_at <= now || !tile.has_value())
			{
				m_writes.push_back(rock_write{.kind = rock_write_kind::cooldown_remove, .x = row.x, .y = row.y});
				continue;
			}
			m_cooldowns.insert_or_assign(*tile, row.available_at);
		}

		for (const auto& [cluster_id, chance] : saved.clusters)
		{
			m_clusters.emplace(cluster_id, cluster_state{.chance_permille = chance, .rocks = {}, .total = 0});
			m_next_cluster_id = std::max(m_next_cluster_id, cluster_id + 1);
		}

		// The stored rocks go back where they stood; one whose tile left the pool or no longer takes it goes, and its
		// slot waits the normal respawn delay (it does not return at once).
		int dropped_rocks = 0;
		for (const rock_saved_state::rock_row& row : saved.rocks)
		{
			const std::optional<int> tile = tile_of(row.x, row.y);
			const auto cluster = m_clusters.find(row.cluster_id);
			const bool in_pool = tile.has_value() && static_cast<std::size_t>(*tile) < m_in_pool.size() &&
			                     m_in_pool[static_cast<std::size_t>(*tile)] != 0 && !m_live.contains(*tile);
			const std::optional<std::uint32_t> object_id =
				in_pool && cluster != m_clusters.end() ? place(row.x, row.y, row.gameobject_id) : std::nullopt;
			if (!object_id.has_value())
			{
				m_writes.push_back(rock_write{.kind = rock_write_kind::rock_remove, .x = row.x, .y = row.y});
				++dropped_rocks;
				continue;
			}
			m_live.insert_or_assign(*tile, live_rock{.object_id = *object_id,
			                                         .gameobject_id = row.gameobject_id,
			                                         .cluster_id = row.cluster_id,
			                                         .spawned_at = row.spawned_at});
			m_tile_by_object.insert_or_assign(*object_id, *tile);
			cluster->second.rocks.push_back(*tile);
			++cluster->second.total;
		}

		// A cluster with no rock left is dead.
		for (auto cluster = m_clusters.begin(); cluster != m_clusters.end();)
		{
			if (cluster->second.rocks.empty())
			{
				m_writes.push_back(rock_write{.kind = rock_write_kind::cluster_remove, .cluster_id = cluster->first});
				cluster = m_clusters.erase(cluster);
				continue;
			}
			++cluster;
		}

		const rock_boot_mode mode =
			boot_mode_for(static_cast<int>(m_cooldowns.size()), static_cast<int>(m_live.size()));
		for (const rock_saved_state::respawn_row& row : saved.respawns)
		{
			if (mode == rock_boot_mode::fresh_fill)
			{
				m_writes.push_back(rock_write{.kind = rock_write_kind::respawn_remove, .respawn_id = row.id});
				continue;
			}
			m_respawns.push_back(pending_respawn{.id = row.id, .due_at = row.due_at});
		}
		std::ranges::stable_sort(m_respawns, {}, &pending_respawn::due_at);
		if (mode == rock_boot_mode::restore)
		{
			for (int dropped = 0; dropped < dropped_rocks; ++dropped)
			{
				add_respawn(now + rock_respawn_delay);
			}
		}
		// More waiting slots than the cap leaves (the density was lowered): the latest go.
		while (!m_respawns.empty() && static_cast<int>(m_live.size() + m_respawns.size()) > m_cap)
		{
			m_writes.push_back(rock_write{.kind = rock_write_kind::respawn_remove, .respawn_id = m_respawns.back().id});
			m_respawns.pop_back();
		}
		m_next_cooldown_sweep = now + rock_cooldown_sweep_interval;
		return mode;
	}

	int rock_spawner::tick(unix_time::unix_seconds now, hb::shared::util::rng& roll, const rock_place_fn& place)
	{
		int placed = 0;
		if (now >= m_retry_after)
		{
			// Slots neither live nor waiting (a fresh map, a raised density) fill at once; then the due respawns.
			while (open_slots() > 0 && place_one(now, roll, place))
			{
				++placed;
			}
			while (!m_respawns.empty() && m_respawns.front().due_at <= now)
			{
				if (!place_one(now, roll, place))
				{
					break;
				}
				m_writes.push_back(
					rock_write{.kind = rock_write_kind::respawn_remove, .respawn_id = m_respawns.front().id});
				m_respawns.erase(m_respawns.begin());
				++placed;
			}
			const bool starved = open_slots() > 0 || (!m_respawns.empty() && m_respawns.front().due_at <= now);
			if (starved)
			{
				m_retry_after = now + rock_retry_interval; // no tile took a rock: try again shortly, not every tick
			}
		}
		if (now >= m_next_cooldown_sweep)
		{
			sweep_cooldowns(now);
			m_next_cooldown_sweep = now + rock_cooldown_sweep_interval;
		}
		return placed;
	}

	bool rock_spawner::mined(std::uint32_t object_id, unix_time::unix_seconds now)
	{
		const auto found = m_tile_by_object.find(object_id);
		if (found == m_tile_by_object.end())
		{
			return false;
		}
		const int tile = found->second;
		m_tile_by_object.erase(found);
		const auto rock = m_live.find(tile);
		const std::int64_t cluster_id = rock != m_live.end() ? rock->second.cluster_id : 0;
		if (rock != m_live.end())
		{
			m_live.erase(rock);
		}
		const int x = tile % m_width;
		const int y = tile / m_width;
		const unix_time::unix_seconds available_at = now + rock_tile_cooldown;
		m_cooldowns.insert_or_assign(tile, available_at);
		m_writes.push_back(rock_write{.kind = rock_write_kind::rock_remove, .x = x, .y = y});
		m_writes.push_back(rock_write{.kind = rock_write_kind::cooldown_put, .x = x, .y = y, .at = available_at});
		const auto cluster = m_clusters.find(cluster_id);
		if (cluster != m_clusters.end())
		{
			std::erase(cluster->second.rocks, tile);
			if (cluster->second.rocks.empty())
			{
				m_writes.push_back(rock_write{.kind = rock_write_kind::cluster_remove, .cluster_id = cluster_id});
				m_clusters.erase(cluster);
			}
		}
		if (open_slots() > 0)
		{
			add_respawn(now + rock_respawn_delay);
		}
		return true;
	}

	bool rock_spawner::place_one(unix_time::unix_seconds now, hb::shared::util::rng& roll, const rock_place_fn& place)
	{
		if (static_cast<int>(m_live.size()) >= m_cap || m_pool.empty())
		{
			return false;
		}
		// ONE open cluster, uniformly at random, and only its chance is rolled; a miss, or no free tile in its range,
		// starts a new cluster (never a roll against several clusters per spawn).
		std::vector<std::int64_t> open_ids;
		for (const auto& [cluster_id, cluster] : m_clusters)
		{
			if (cluster.chance_permille > 0)
			{
				open_ids.push_back(cluster_id);
			}
		}
		if (!open_ids.empty())
		{
			const std::int64_t picked = open_ids[static_cast<std::size_t>(roll.range(0, static_cast<int>(open_ids.size()) - 1))];
			if (roll.range(1, rock_permille_scale) <= m_clusters.at(picked).chance_permille &&
			    try_cluster_hit(picked, now, roll, place))
			{
				return true;
			}
		}
		return start_cluster(now, roll, place);
	}

	bool rock_spawner::try_cluster_hit(std::int64_t cluster_id, unix_time::unix_seconds now, hb::shared::util::rng& roll,
	                                   const rock_place_fn& place)
	{
		cluster_state& cluster = m_clusters.at(cluster_id);
		const std::optional<std::int64_t> gameobject_id = roll_rock_type(roll);
		if (!gameobject_id.has_value())
		{
			return false;
		}
		std::vector<int> candidates = near_free_tiles(cluster, now);
		while (!candidates.empty())
		{
			const auto pick = static_cast<std::size_t>(roll.range(0, static_cast<int>(candidates.size()) - 1));
			if (put_rock(candidates[pick], *gameobject_id, cluster_id, now, place))
			{
				cluster.rocks.push_back(candidates[pick]);
				++cluster.total;
				cluster.chance_permille = decayed(cluster.chance_permille);
				journal_cluster(cluster_id, cluster.chance_permille);
				return true;
			}
			candidates.erase(candidates.begin() + static_cast<std::ptrdiff_t>(pick)); // the world refused it
		}
		return false;
	}

	bool rock_spawner::start_cluster(unix_time::unix_seconds now, hb::shared::util::rng& roll, const rock_place_fn& place)
	{
		const std::optional<std::int64_t> gameobject_id = roll_rock_type(roll);
		if (!gameobject_id.has_value())
		{
			return false;
		}
		const std::int64_t cluster_id = m_next_cluster_id;
		std::optional<int> placed_tile;
		const int last = static_cast<int>(m_pool.size()) - 1;
		for (int probe = 0; probe < rock_free_tile_probes && !placed_tile.has_value(); ++probe)
		{
			const int tile = m_pool[static_cast<std::size_t>(roll.range(0, last))];
			if (tile_free(tile, now) && put_rock(tile, *gameobject_id, cluster_id, now, place))
			{
				placed_tile = tile;
			}
		}
		if (!placed_tile.has_value())
		{
			std::vector<int> frees;
			for (const int tile : m_pool)
			{
				if (tile_free(tile, now))
				{
					frees.push_back(tile);
				}
			}
			for (int attempt = 0; attempt < rock_scan_place_tries && !frees.empty() && !placed_tile.has_value(); ++attempt)
			{
				const auto pick = static_cast<std::size_t>(roll.range(0, static_cast<int>(frees.size()) - 1));
				if (put_rock(frees[pick], *gameobject_id, cluster_id, now, place))
				{
					placed_tile = frees[pick];
				}
				else
				{
					frees.erase(frees.begin() + static_cast<std::ptrdiff_t>(pick));
				}
			}
		}
		if (!placed_tile.has_value())
		{
			return false;
		}
		m_clusters.insert_or_assign(cluster_id, cluster_state{.chance_permille = rock_cluster_start_chance_permille,
		                                                      .rocks = {*placed_tile},
		                                                      .total = 1});
		journal_cluster(cluster_id, rock_cluster_start_chance_permille);
		++m_next_cluster_id;
		return true;
	}

	bool rock_spawner::put_rock(int tile, std::int64_t gameobject_id, std::int64_t cluster_id,
	                            unix_time::unix_seconds now, const rock_place_fn& place)
	{
		const int x = tile % m_width;
		const int y = tile / m_width;
		const std::optional<std::uint32_t> object_id = place(x, y, gameobject_id);
		if (!object_id.has_value())
		{
			return false;
		}
		m_live.insert_or_assign(tile, live_rock{.object_id = *object_id,
		                                        .gameobject_id = gameobject_id,
		                                        .cluster_id = cluster_id,
		                                        .spawned_at = now});
		m_tile_by_object.insert_or_assign(*object_id, tile);
		m_writes.push_back(rock_write{.kind = rock_write_kind::rock_put,
		                              .x = x,
		                              .y = y,
		                              .cluster_id = cluster_id,
		                              .gameobject_id = gameobject_id,
		                              .at = now});
		return true;
	}

	std::vector<int> rock_spawner::near_free_tiles(const cluster_state& cluster, unix_time::unix_seconds now) const
	{
		constexpr int radius_squared = rock_cluster_radius_tiles * rock_cluster_radius_tiles;
		std::vector<int> out;
		for (const int rock : cluster.rocks)
		{
			const int x = rock % m_width;
			const int y = rock / m_width;
			for (int dy = -rock_cluster_radius_tiles; dy <= rock_cluster_radius_tiles; ++dy)
			{
				for (int dx = -rock_cluster_radius_tiles; dx <= rock_cluster_radius_tiles; ++dx)
				{
					const int near_x = x + dx;
					const int near_y = y + dy;
					if ((dx == 0 && dy == 0) || dx * dx + dy * dy > radius_squared || near_x < 0 || near_y < 0 ||
					    near_x >= m_width)
					{
						continue;
					}
					const int tile = near_y * m_width + near_x;
					if (static_cast<std::size_t>(tile) < m_in_pool.size() && m_in_pool[static_cast<std::size_t>(tile)] != 0 &&
					    tile_free(tile, now))
					{
						out.push_back(tile);
					}
				}
			}
		}
		std::ranges::sort(out);
		const auto duplicates = std::ranges::unique(out);
		out.erase(duplicates.begin(), duplicates.end());
		return out;
	}

	bool rock_spawner::tile_free(int tile, unix_time::unix_seconds now) const
	{
		if (m_live.contains(tile))
		{
			return false;
		}
		const auto cooling = m_cooldowns.find(tile);
		return cooling == m_cooldowns.end() || cooling->second <= now;
	}

	int rock_spawner::roll_tier(hb::shared::util::rng& roll) const
	{
		int total = 0;
		for (const auto& [rock_tier, weight] : m_tables.tier_weights)
		{
			total += weight;
		}
		if (total <= 0)
		{
			return 0;
		}
		int pick = roll.range(1, total);
		for (const auto& [rock_tier, weight] : m_tables.tier_weights)
		{
			if (pick <= weight)
			{
				return rock_tier;
			}
			pick -= weight;
		}
		return m_tables.tier_weights.back().first;
	}

	std::optional<std::int64_t> rock_spawner::roll_gameobject(int rock_tier, hb::shared::util::rng& roll) const
	{
		const auto found = m_tables.gameobjects_by_tier.find(rock_tier);
		if (found == m_tables.gameobjects_by_tier.end() || found->second.empty())
		{
			return std::nullopt;
		}
		int total = 0;
		for (const auto& [gameobject_id, weight] : found->second)
		{
			total += weight;
		}
		int pick = roll.range(1, total);
		for (const auto& [gameobject_id, weight] : found->second)
		{
			if (pick <= weight)
			{
				return gameobject_id;
			}
			pick -= weight;
		}
		return found->second.back().first;
	}

	std::optional<std::int64_t> rock_spawner::roll_rock_type(hb::shared::util::rng& roll) const
	{
		return roll_gameobject(roll_tier(roll), roll);
	}

	int rock_spawner::decayed(int chance_permille)
	{
		const int halved = chance_permille / rock_cluster_decay_divisor;
		return halved < rock_cluster_close_below_permille ? 0 : halved;
	}

	void rock_spawner::journal_cluster(std::int64_t cluster_id, int chance_permille)
	{
		m_writes.push_back(
			rock_write{.kind = rock_write_kind::cluster_put, .cluster_id = cluster_id, .chance_permille = chance_permille});
	}

	void rock_spawner::add_respawn(unix_time::unix_seconds due_at)
	{
		const std::int64_t id = m_respawn_ids != nullptr ? m_respawn_ids->take() : 0;
		const auto at = std::ranges::upper_bound(m_respawns, due_at, {}, &pending_respawn::due_at);
		m_respawns.insert(at, pending_respawn{.id = id, .due_at = due_at});
		m_writes.push_back(rock_write{.kind = rock_write_kind::respawn_put, .respawn_id = id, .at = due_at});
	}

	void rock_spawner::sweep_cooldowns(unix_time::unix_seconds now)
	{
		for (auto cooling = m_cooldowns.begin(); cooling != m_cooldowns.end();)
		{
			if (cooling->second > now)
			{
				++cooling;
				continue;
			}
			m_writes.push_back(rock_write{.kind = rock_write_kind::cooldown_remove,
			                              .x = cooling->first % m_width,
			                              .y = cooling->first / m_width});
			cooling = m_cooldowns.erase(cooling);
		}
	}

	int rock_spawner::open_slots() const
	{
		return m_cap - static_cast<int>(m_live.size()) - static_cast<int>(m_respawns.size());
	}

	std::vector<rock_write> rock_spawner::take_writes()
	{
		// Stable by kind: the keys' order inside one unit (clusters before their rocks, rocks before their cluster goes).
		std::ranges::stable_sort(m_writes, {}, &rock_write::kind);
		return std::exchange(m_writes, {});
	}

	rock_spawner_report rock_spawner::report(unix_time::unix_seconds now) const
	{
		rock_spawner_report out;
		out.pool = static_cast<int>(m_pool.size());
		out.cap = m_cap;
		out.live = static_cast<int>(m_live.size());
		out.clusters = static_cast<int>(m_clusters.size());
		out.open_clusters = static_cast<int>(std::ranges::count_if(
			m_clusters, [](const auto& entry) { return entry.second.chance_permille > 0; }));
		out.pending_respawns = static_cast<int>(m_respawns.size());
		out.cooling_tiles = static_cast<int>(
			std::ranges::count_if(m_cooldowns, [now](const auto& entry) { return entry.second > now; }));
		if (!m_respawns.empty())
		{
			out.next_respawn = m_respawns.front().due_at;
		}
		return out;
	}

#ifdef DEF_CLAUDE_TESTING
	std::vector<rock_spawner::cluster_view> rock_spawner::self_test_clusters() const
	{
		std::vector<cluster_view> out;
		for (const auto& [cluster_id, cluster] : m_clusters)
		{
			out.push_back(cluster_view{.id = cluster_id,
			                           .chance_permille = cluster.chance_permille,
			                           .total = cluster.total,
			                           .tiles = cluster.rocks});
		}
		return out;
	}

	bool rock_spawner::self_test_tile_free(int x, int y, unix_time::unix_seconds now) const
	{
		return tile_free(y * m_width + x, now);
	}

	std::optional<std::uint32_t> rock_spawner::self_test_rock_at(int x, int y) const
	{
		const auto found = m_live.find(y * m_width + x);
		if (found == m_live.end())
		{
			return std::nullopt;
		}
		return found->second.object_id;
	}
#endif

} // namespace hb::server
