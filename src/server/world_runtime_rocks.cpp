#include "world_runtime.h"

#include "shared/game/rock_pool.h"
#include "shared/util/log.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

// The dungeon rock spawner in the world (HB-0676): settings from hb_world, the pool baked at boot, the state restored
// from and written through to hb_gamedata, the tick, and the depletion hook. The algorithm is rock_spawner.cpp.
// Members declared in world_runtime.h.

namespace hb::server
{

	namespace unix_time = hb::shared::util;

	void world_runtime::load_rock_settings(hb::shared::db::database& world)
	{
		m_rock_settings.clear();
		const hb::shared::db::row_set map_rows = world.select_rows("maps", {"id", "rock_density", "rock_tier"}, {});
		const bool maps_read = world.last_failure().kind == hb::shared::db::failure_kind::none;
		const hb::shared::db::row_set weight_rows =
			world.select_rows("rock_tier_weights", {"map_tier", "rock_tier", "weight_permille"}, {});
		const bool weights_read = world.last_failure().kind == hb::shared::db::failure_kind::none;
		const hb::shared::db::row_set type_rows =
			world.select_rows("rock_tier_gameobjects", {"rock_tier", "gameobject_id", "weight"}, {});
		if (!maps_read || !weights_read || world.last_failure().kind != hb::shared::db::failure_kind::none)
		{
			log::warning("rocks: the rock settings could not be read (maps.rock_density, rock_tier_weights, "
			             "rock_tier_gameobjects) - no rocks");
			return;
		}

		// Each tier's rock types; a row naming no resource type with a rule is a fault, left out.
		std::map<int, std::vector<std::pair<std::int64_t, int>>> types_by_tier;
		const hb::shared::db::column_index type_tier_at = type_rows.column("rock_tier");
		const hb::shared::db::column_index type_id_at = type_rows.column("gameobject_id");
		const hb::shared::db::column_index type_weight_at = type_rows.column("weight");
		for (const hb::shared::db::row_set::row_view row : type_rows)
		{
			const int rock_tier = static_cast<int>(row.int64(type_tier_at));
			const std::int64_t gameobject_id = row.int64(type_id_at);
			const int weight = static_cast<int>(row.int64(type_weight_at));
			const gameobject_definition* definition = m_maps.gameobject_of(gameobject_id);
			if (definition == nullptr || !definition->resource.has_value() || weight < 1)
			{
				log::error("rocks: tier {} names gameobject id {} (weight {}), which is no resource type with a rule - "
				           "left out",
				           rock_tier, gameobject_id, weight);
				continue;
			}
			types_by_tier[rock_tier].emplace_back(gameobject_id, weight);
		}
		std::map<int, std::vector<std::pair<int, int>>> weights_by_map_tier;
		const hb::shared::db::column_index map_tier_at = weight_rows.column("map_tier");
		const hb::shared::db::column_index weight_tier_at = weight_rows.column("rock_tier");
		const hb::shared::db::column_index permille_at = weight_rows.column("weight_permille");
		for (const hb::shared::db::row_set::row_view row : weight_rows)
		{
			weights_by_map_tier[static_cast<int>(row.int64(map_tier_at))].emplace_back(
				static_cast<int>(row.int64(weight_tier_at)), static_cast<int>(row.int64(permille_at)));
		}

		const hb::shared::db::column_index id_at = map_rows.column("id");
		const hb::shared::db::column_index density_at = map_rows.column("rock_density");
		const hb::shared::db::column_index tier_at = map_rows.column("rock_tier");
		for (const hb::shared::db::row_set::row_view row : map_rows)
		{
			rock_map_settings settings;
			settings.map_id = row.int64(id_at);
			settings.density = static_cast<int>(row.int64(density_at));
			settings.map_tier = static_cast<int>(row.int64(tier_at));
			if (settings.density <= 0 || !m_maps.is_active(settings.map_id))
			{
				continue;
			}
			// A tier the map rolls but that has no rock type left would place nothing: it is left out of the roll.
			for (const auto& [rock_tier, weight] : weights_by_map_tier[settings.map_tier])
			{
				const auto types = types_by_tier.find(rock_tier);
				if (types == types_by_tier.end() || types->second.empty())
				{
					log::error("rocks: map {} rolls tier {}, which has no rock type - left out of its roll",
					           m_maps.label_of(settings.map_id), rock_tier);
					continue;
				}
				settings.tables.tier_weights.emplace_back(rock_tier, weight);
				settings.tables.gameobjects_by_tier.insert_or_assign(rock_tier, types->second);
			}
			if (settings.tables.tier_weights.empty())
			{
				log::error("rocks: map {} has rock_density {} but rock_tier {} rolls no tier with a rock type - no rocks",
				           m_maps.label_of(settings.map_id), settings.density, settings.map_tier);
				continue;
			}
			m_rock_settings.push_back(std::move(settings));
		}
		log::info("rocks: {} map(s) spawn rocks", m_rock_settings.size());
	}

	void world_runtime::build_rock_spawners(hb::shared::db::database& gamedata)
	{
		namespace game = hb::shared::game;
		m_rock_spawners.clear();
		if (!m_rock_respawn_ids.seed(gamedata.max_of(std::string(rock_respawns_table), std::string(rock_respawns_key))))
		{
			log::error("rocks: could not read the highest rock_respawns id - no rocks");
			return;
		}
		const hb::shared::db::row_set cooldown_rows =
			gamedata.select_rows(std::string(rock_tile_cooldowns_table), {"map_id", "x", "y", "available_at"}, {});
		const bool cooldowns_read = gamedata.last_failure().kind == hb::shared::db::failure_kind::none;
		const hb::shared::db::row_set cluster_rows =
			gamedata.select_rows(std::string(rock_clusters_table), {"map_id", "cluster_id", "chance_permille"}, {});
		const bool clusters_read = gamedata.last_failure().kind == hb::shared::db::failure_kind::none;
		const hb::shared::db::row_set node_rows = gamedata.select_rows(
			std::string(rock_nodes_table), {"map_id", "x", "y", "gameobject_id", "cluster_id", "spawned_at"}, {});
		const bool nodes_read = gamedata.last_failure().kind == hb::shared::db::failure_kind::none;
		const hb::shared::db::row_set respawn_rows =
			gamedata.select_rows(std::string(rock_respawns_table), {"id", "map_id", "due_at"}, {});
		if (!cooldowns_read || !clusters_read || !nodes_read ||
		    gamedata.last_failure().kind != hb::shared::db::failure_kind::none)
		{
			log::error("rocks: the hb_gamedata rock state could not be read - no rocks (nothing overwritten)");
			return;
		}

		std::unordered_map<std::int64_t, rock_saved_state> saved;
		{
			const hb::shared::db::column_index map_at = cooldown_rows.column("map_id");
			const hb::shared::db::column_index x_at = cooldown_rows.column("x");
			const hb::shared::db::column_index y_at = cooldown_rows.column("y");
			const hb::shared::db::column_index at_at = cooldown_rows.column("available_at");
			for (const hb::shared::db::row_set::row_view row : cooldown_rows)
			{
				saved[row.int64(map_at)].cooldowns.push_back(rock_saved_state::cooldown_row{
					.x = static_cast<int>(row.int64(x_at)),
					.y = static_cast<int>(row.int64(y_at)),
					.available_at = unix_time::unix_seconds_from_db(row.int64(at_at))});
			}
		}
		{
			const hb::shared::db::column_index map_at = cluster_rows.column("map_id");
			const hb::shared::db::column_index id_at = cluster_rows.column("cluster_id");
			const hb::shared::db::column_index chance_at = cluster_rows.column("chance_permille");
			for (const hb::shared::db::row_set::row_view row : cluster_rows)
			{
				saved[row.int64(map_at)].clusters.insert_or_assign(row.int64(id_at),
				                                                   static_cast<int>(row.int64(chance_at)));
			}
		}
		{
			const hb::shared::db::column_index map_at = node_rows.column("map_id");
			const hb::shared::db::column_index x_at = node_rows.column("x");
			const hb::shared::db::column_index y_at = node_rows.column("y");
			const hb::shared::db::column_index type_at = node_rows.column("gameobject_id");
			const hb::shared::db::column_index cluster_at = node_rows.column("cluster_id");
			const hb::shared::db::column_index spawned_at = node_rows.column("spawned_at");
			for (const hb::shared::db::row_set::row_view row : node_rows)
			{
				saved[row.int64(map_at)].rocks.push_back(rock_saved_state::rock_row{
					.x = static_cast<int>(row.int64(x_at)),
					.y = static_cast<int>(row.int64(y_at)),
					.gameobject_id = row.int64(type_at),
					.cluster_id = row.int64(cluster_at),
					.spawned_at = unix_time::unix_seconds_from_db(row.int64(spawned_at))});
			}
		}
		{
			const hb::shared::db::column_index id_at = respawn_rows.column("id");
			const hb::shared::db::column_index map_at = respawn_rows.column("map_id");
			const hb::shared::db::column_index due_at = respawn_rows.column("due_at");
			for (const hb::shared::db::row_set::row_view row : respawn_rows)
			{
				saved[row.int64(map_at)].respawns.push_back(rock_saved_state::respawn_row{
					.id = row.int64(id_at), .due_at = unix_time::unix_seconds_from_db(row.int64(due_at))});
			}
		}

		// THE BAKE: each rock map's pool from its terrain, once (a derived bake reports its cost).
		const unix_time::unix_seconds now = unix_time::now_unix_seconds();
		double bake_ms_total = 0.0;
		for (const rock_map_settings& settings : m_rock_settings)
		{
			const game::map_data* map = m_maps.map_of(settings.map_id);
			if (map == nullptr)
			{
				continue;
			}
			const std::vector<game::tile_coord> entries = m_maps.rock_entry_tiles(settings.map_id);
			const auto bake_started = std::chrono::steady_clock::now();
			game::rock_pool pool = game::compute_rock_pool(*map, entries);
			const double bake_ms =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - bake_started).count();
			bake_ms_total += bake_ms;
			const int cap = game::rock_cap(static_cast<int>(pool.tiles.size()), settings.density);
			log::debug("rocks: {} pool {} (wall-adjacent {}, reachable {}, not a choke {}, wide enough {}, room for 3x3 {}, "
			           "clear of {} entry tiles {}), {:.1f} ms",
			           m_maps.label_of(settings.map_id), pool.tiles.size(), pool.counts.wall_adjacent,
			           pool.counts.reachable, pool.counts.not_choke, pool.counts.wide_enough, pool.counts.roomy, entries.size(),
			           pool.counts.clear_of_entries, bake_ms);
			rock_spawner spawner(settings.map_id, map->width, std::move(pool.tiles), cap, settings.tables,
			                     &m_rock_respawn_ids);
			const std::int64_t map_id = settings.map_id;
			const rock_boot_mode mode = spawner.restore(saved[map_id], now, rock_placer(map_id));
			const rock_spawner_report state = spawner.report(now);
			log::info("rocks: {} density {} tier {} - pool {}, cap {}; {} ({} live, {} cooling, {} waiting)",
			          m_maps.label_of(map_id), settings.density, settings.map_tier, state.pool, state.cap,
			          mode == rock_boot_mode::fresh_fill ? "fills now" : "restored", state.live, state.cooling_tiles,
			          state.pending_respawns);
			persist_rock_writes(spawner, unit_rock_boot);
			saved.erase(map_id);
			m_rock_spawners.push_back(std::move(spawner));
		}
		log::info("rocks: pool bake for {} map(s) took {:.1f} ms", m_rock_spawners.size(), bake_ms_total);

		// A map that no longer spawns rocks keeps no rock state: its rows go (the clusters take their rocks).
		write_unit stale{.label = std::string(unit_rock_boot), .ops = {}, .atomic = true};
		for (const auto& [map_id, state] : saved)
		{
			for (const std::string_view table : {rock_clusters_table, rock_tile_cooldowns_table, rock_respawns_table})
			{
				stale.ops.push_back(write_op{.kind = write_kind::remove,
				                             .schema = hb::shared::db::schema_kind::gamedata,
				                             .table = std::string(table),
				                             .values = {},
				                             .condition = {{"map_id", map_id}}});
			}
			log::info("rocks: {} spawns no rocks - its stored rock state is cleared", m_maps.label_of(map_id));
		}
		if (!stale.ops.empty())
		{
			m_persistence.enqueue(std::move(stale));
		}
	}

	void world_runtime::tick_rock_spawners(unix_time::unix_seconds now)
	{
		for (rock_spawner& spawner : m_rock_spawners)
		{
			const std::int64_t map_id = spawner.map_id();
			const int placed = spawner.tick(now, m_rock_roll, rock_placer(map_id));
			if (placed > 0)
			{
				restream_objects_on(map_id); // once per map, however many came up
			}
			persist_rock_writes(spawner, unit_rock_change);
		}
	}

	std::optional<std::uint32_t> world_runtime::place_rock_node(std::int64_t map_id, int x, int y,
	                                                            std::int64_t gameobject_id)
	{
		const resource_placement placement = place_checked_resource_node(map_id, gameobject_id, x, y, dead_spot_flood::four_way);
		if (!placement.object_id.has_value())
		{
			return std::nullopt;
		}
		const gameobject_definition* definition = m_maps.gameobject_of(gameobject_id);
		m_resource_nodes.insert_or_assign(*placement.object_id,
		                                  resource_node_state{.area_index = 0,
		                                                      .hits_left = roll_resource_charges(*definition->resource),
		                                                      .rock_map_id = map_id});
		return placement.object_id;
	}

	rock_place_fn world_runtime::rock_placer(std::int64_t map_id)
	{
		return [this, map_id](int x, int y, std::int64_t gameobject_id) { return place_rock_node(map_id, x, y, gameobject_id); };
	}

	void world_runtime::rock_mined(std::int64_t map_id, std::uint32_t object_id, unix_time::unix_seconds now)
	{
		rock_spawner* spawner = rock_spawner_of(map_id);
		if (spawner != nullptr && spawner->mined(object_id, now))
		{
			persist_rock_writes(*spawner, unit_rock_change);
		}
	}

	rock_spawner* world_runtime::rock_spawner_of(std::int64_t map_id)
	{
		const auto found = std::ranges::find(m_rock_spawners, map_id, &rock_spawner::map_id);
		return found != m_rock_spawners.end() ? &*found : nullptr;
	}

	void world_runtime::persist_rock_writes(rock_spawner& spawner, std::string_view label)
	{
		const std::vector<rock_write> writes = spawner.take_writes();
		if (writes.empty())
		{
			return;
		}
		write_unit unit{.label = std::string(label), .ops = {}, .atomic = true};
		unit.ops.reserve(writes.size());
		for (const rock_write& write : writes)
		{
			unit.ops.push_back(rock_write_op(spawner.map_id(), write));
		}
		m_persistence.enqueue(std::move(unit));
	}

	const row_shape& world_runtime::rock_node_row_shape()
	{
		static const row_shape shape{hb::shared::db::schema_kind::gamedata,
		                             std::string(rock_nodes_table),
		                             {"map_id", "x", "y", "gameobject_id", "cluster_id", "spawned_at"},
		                             {"map_id", "x", "y"}};
		return shape;
	}

	const row_shape& world_runtime::rock_cluster_row_shape()
	{
		static const row_shape shape{hb::shared::db::schema_kind::gamedata,
		                             std::string(rock_clusters_table),
		                             {"map_id", "cluster_id", "chance_permille"},
		                             {"map_id", "cluster_id"}};
		return shape;
	}

	const row_shape& world_runtime::rock_cooldown_row_shape()
	{
		static const row_shape shape{hb::shared::db::schema_kind::gamedata,
		                             std::string(rock_tile_cooldowns_table),
		                             {"map_id", "x", "y", "available_at"},
		                             {"map_id", "x", "y"}};
		return shape;
	}

	const row_shape& world_runtime::rock_respawn_row_shape()
	{
		static const row_shape shape{hb::shared::db::schema_kind::gamedata,
		                             std::string(rock_respawns_table),
		                             {"id", "map_id", "due_at"},
		                             {"id"}};
		return shape;
	}

	write_op world_runtime::rock_write_op(std::int64_t map_id, const rock_write& write)
	{
		const auto remove_where = [](std::string_view table, hb::shared::db::where condition)
		{
			return write_op{.kind = write_kind::remove,
			                .schema = hb::shared::db::schema_kind::gamedata,
			                .table = std::string(table),
			                .values = {},
			                .condition = std::move(condition)};
		};
		const std::int64_t x = write.x;
		const std::int64_t y = write.y;
		switch (write.kind)
		{
		case rock_write_kind::cluster_put:
			return shaped_row(write_kind::overwrite, rock_cluster_row_shape(),
			                  {map_id, write.cluster_id, static_cast<std::int64_t>(write.chance_permille)});
		case rock_write_kind::rock_remove:
			return remove_where(rock_nodes_table, {{"map_id", map_id}, {"x", x}, {"y", y}});
		case rock_write_kind::rock_put:
			return shaped_row(write_kind::overwrite, rock_node_row_shape(),
			                  {map_id, x, y, write.gameobject_id, write.cluster_id, unix_time::to_db(write.at)});
		case rock_write_kind::cluster_remove:
			return remove_where(rock_clusters_table, {{"map_id", map_id}, {"cluster_id", write.cluster_id}});
		case rock_write_kind::cooldown_put:
			return shaped_row(write_kind::overwrite, rock_cooldown_row_shape(), {map_id, x, y, unix_time::to_db(write.at)});
		case rock_write_kind::cooldown_remove:
			return remove_where(rock_tile_cooldowns_table, {{"map_id", map_id}, {"x", x}, {"y", y}});
		case rock_write_kind::respawn_put:
			return shaped_row(write_kind::overwrite, rock_respawn_row_shape(),
			                  {write.respawn_id, map_id, unix_time::to_db(write.at)});
		case rock_write_kind::respawn_remove:
			return remove_where(rock_respawns_table, {{"id", write.respawn_id}});
		}
		return remove_where(rock_respawns_table, {{"id", write.respawn_id}});
	}

	bool world_runtime::report_rocks(std::int64_t map_id) const
	{
		const auto found = std::ranges::find(m_rock_spawners, map_id, &rock_spawner::map_id);
		if (found == m_rock_spawners.end())
		{
			return false;
		}
		const unix_time::unix_seconds now = unix_time::now_unix_seconds();
		const rock_spawner_report state = found->report(now);
		const std::int64_t next_in_seconds =
			state.next_respawn.has_value() ? std::max<std::int64_t>(0, (*state.next_respawn - now).count()) : 0;
		log::info("rocks: {} - pool {}, cap {}, live {}, clusters {} ({} open), respawns waiting {} (next in {} s), "
		          "cooling tiles {}",
		          m_maps.label_of(map_id), state.pool, state.cap, state.live, state.clusters, state.open_clusters,
		          state.pending_respawns, next_in_seconds, state.cooling_tiles);
		return true;
	}

	std::optional<std::int64_t> world_runtime::map_by_ref(std::string_view text) const
	{
		std::int64_t id = 0;
		const std::from_chars_result parsed = std::from_chars(text.data(), text.data() + text.size(), id);
		if (text.empty() || parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size())
		{
			return m_maps.id_of(text); // not a whole number: an internal name
		}
		if (m_maps.name_of(id) == nullptr)
		{
			return std::nullopt;
		}
		return id;
	}

} // namespace hb::server
