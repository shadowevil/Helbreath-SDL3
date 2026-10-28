#include "map_service.h"

#include "shared/db/cell_readers.h"
#include "shared/game/map_file.h"
#include "shared/game/map_repository.h"
#include "shared/game/pathfinding.h"
#include "shared/game/spawn.h"
#include "shared/net/cache_catalog_columns.h"
#include "shared/net/cache_service.h"
#include "shared/net/protocol.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <array>
#include <format>
#include <initializer_list>
#include <limits>
#include <utility>

namespace hb::server
{

	int map_service::as_int(const hb::shared::db::value& column)
	{
		return static_cast<int>(std::get<std::int64_t>(column));
	}

	template <class container>
	void map_service::within_radius(const container& entries, int cx, int cy, int radius,
	                                std::vector<typename container::value_type>& out)
	{
		for (const auto& entry : entries)
		{
			if (hb::shared::game::chebyshev_distance(entry.x, entry.y, cx, cy) <= radius)
			{
				out.push_back(entry);
			}
		}
	}

	bool map_service::load(const std::filesystem::path& maps_dir, hb::shared::db::database& world)
	{
		m_active.clear();
		m_active_by_id.clear();
		m_name_by_id.clear();
		m_id_by_name.clear();
		m_gameobjects = gameobject_catalog{};
		m_objects_by_id.clear();

		hb::shared::game::map_repository repository;
		try
		{
			repository.scan(maps_dir);
		}
		catch (const std::exception& error)
		{
			log::error("map service: {}", error.what());
			return false;
		}

		// EVERY row, active or not: the catalog is built first, so a teleport into a later (or inactive) map
		// resolves while the active maps below are still loading.
		const hb::shared::db::row_set map_rows =
			world.select_rows("maps", {"id", "internal_name", "active", "damage_allowed"}, {});
		const hb::shared::db::column_index map_id_at = map_rows.column("id");
		const hb::shared::db::column_index map_name_at = map_rows.column("internal_name");
		const hb::shared::db::column_index map_active_at = map_rows.column("active");
		const hb::shared::db::column_index map_damage_allowed_at = map_rows.column("damage_allowed");
		for (const hb::shared::db::row_set::row_view map_row : map_rows)
		{
			const std::int64_t map_id = map_row.int64(map_id_at);
			const std::string& name = map_row.text(map_name_at);
			m_name_by_id.emplace(map_id, name);
			m_id_by_name.emplace(name, map_id);
		}

		// The object-type catalog comes before any map, since every placement resolves its art id through it.
		if (!m_gameobjects.load(world))
		{
			return false;
		}

		const bool serve_placements = has_id_form_content(world);
		const std::size_t active_count = static_cast<std::size_t>(std::ranges::count_if(
			map_rows, [&](const hb::shared::db::row_set::row_view row) { return as_int(row.cell(map_active_at)) != 0; }));
		log::info("map service: loading {} map(s), {} disabled", active_count, m_name_by_id.size() - active_count);
		for (const hb::shared::db::row_set::row_view map_row : map_rows)
		{
			if (as_int(map_row.cell(map_active_at)) == 0)
			{
				continue;
			}
			const std::int64_t map_id = map_row.int64(map_id_at);
			const std::string name = map_row.text(map_name_at);

			if (!repository.contains(name))
			{
				log::error("map service: active map '{}' has no .map file in {}", name, maps_dir.string());
				return false;
			}

			loaded_map entry;
			try
			{
				entry.data = repository.load(name);
			}
			catch (const std::exception& error)
			{
				log::error("map service: failed to load '{}': {}", name, error.what());
				return false;
			}
			// The planes must be the ones the header was baked for: a damaged file would otherwise load clean and
			// quietly move the walls the server validates every step against (HB-0240).
			const std::uint64_t computed_hash =
				hb::shared::game::compute_map_content_hash(entry.data.tile_id, entry.data.attributes);
			if (computed_hash != entry.data.content_hash)
			{
				log::error("map service: '{}' is damaged - its planes hash to {:016x} but its header records {:016x}",
				           name, computed_hash, entry.data.content_hash);
				return false;
			}

			// Spawn points, ordered by point_index (the access layer has no ORDER BY, so sort here).
			std::vector<ordered_point> points;
			const hb::shared::db::row_set point_rows =
				world.select_rows("map_spawn_points", {"point_index", "x", "y", "direction"}, {{"map_id", map_id}});
			const hb::shared::db::column_index point_index_at = point_rows.column("point_index");
			const hb::shared::db::column_index point_x_at = point_rows.column("x");
			const hb::shared::db::column_index point_y_at = point_rows.column("y");
			const hb::shared::db::column_index point_direction_at = point_rows.column("direction");
			for (const hb::shared::db::row_set::row_view point_row : point_rows)
			{
				ordered_point entry_point;
				entry_point.index = as_int(point_row.cell(point_index_at));
				entry_point.point.x = as_int(point_row.cell(point_x_at));
				entry_point.point.y = as_int(point_row.cell(point_y_at));
				entry_point.point.direction = as_int(point_row.cell(point_direction_at));
				points.push_back(entry_point);
			}
			std::ranges::sort(points, {}, &ordered_point::index);
			for (const ordered_point& ordered : points)
			{
				entry.initial_points.push_back(ordered.point);
			}

			entry.id = map_id;
			entry.damage_allowed = as_int(map_row.cell(map_damage_allowed_at)) != 0;

			// Footprints go on after the hash check (the bit is runtime only) and before world_runtime builds the
			// region map from these planes.
			footprint_totals footprints;
			if (serve_placements)
			{
				load_map_objects(entry, world);
				load_map_teleports(entry, name, world);
				footprints = apply_map_footprints(entry, name);
				if (!footprints_clear_of_entry_tiles(entry, name))
				{
					return false;
				}
			}

			log::debug("map service: map '{}' loaded ({}x{}, {} spawn point(s), {} object(s), {} teleport(s), "
			           "{} blocking object(s) over {} footprint tile(s))",
			           name, entry.data.width, entry.data.height, entry.initial_points.size(), entry.objects.size(),
			           entry.teleports.size(), footprints.blocking_placements, footprints.tiles);
			m_active.emplace(name, std::move(entry));
		}

		index_map_objects();

		// A mismatch returned above, so every map that reached m_active verified.
		log::debug("map service: content hash verified for {} map(s)", m_active.size());
		log::info("map service: {} of {} map(s) loaded", m_active.size(), active_count);
		return true;
	}

	bool map_service::has_id_form_content(const hb::shared::db::database& world)
	{
		// Ids sort as text in NNNN order, so a later migration compares above the required one; a later
		// baseline supersedes it on a fresh database and still carries the id form.
		const std::vector<std::string> applied = world.applied_data_migrations();
		const bool present = std::ranges::any_of(applied, [](const std::string& migration_id)
		                                         { return migration_id >= required_world_seed; });
		if (!present)
		{
			log::error("map service: world data migration {} is not applied - map objects and teleports are NOT "
			           "served (the content predates integer map keys; deploy stage/server/db/world/data/{}.sql)",
			           required_world_seed, required_world_seed);
		}
		return present;
	}

	std::optional<std::int64_t> map_service::id_of(std::string_view map_name) const
	{
		const auto found = m_id_by_name.find(map_name);
		if (found == m_id_by_name.end())
		{
			return std::nullopt;
		}
		return found->second;
	}

	const std::string* map_service::name_of(std::int64_t map_id) const
	{
		const auto found = m_name_by_id.find(map_id);
		if (found == m_name_by_id.end())
		{
			return nullptr;
		}
		return &found->second;
	}

	std::vector<map_identity> map_service::loaded_maps() const
	{
		std::vector<map_identity> identities;
		identities.reserve(m_active.size());
		for (const auto& [name, entry] : m_active)
		{
			identities.push_back({entry.id, name});
		}
		return identities;
	}

	const map_service::loaded_map* map_service::active_of(std::int64_t map_id) const
	{
		const auto found = m_active_by_id.find(map_id);
		if (found == m_active_by_id.end())
		{
			return nullptr;
		}
		return found->second;
	}

	std::string_view map_service::label_of(std::int64_t map_id) const
	{
		const std::string* name = name_of(map_id);
		if (name == nullptr)
		{
			return unknown_map_label;
		}
		return *name;
	}

	bool map_service::is_active(std::int64_t map_id) const
	{
		return active_of(map_id) != nullptr;
	}

	const hb::shared::game::map_data* map_service::map_of(std::int64_t map_id) const
	{
		const loaded_map* found = active_of(map_id);
		if (found == nullptr)
			return nullptr;
		return &found->data;
	}

	bool map_service::damage_allowed(std::int64_t map_id) const
	{
		const loaded_map* found = active_of(map_id);
		if (found == nullptr)
			return true; // unknown map: no special restriction
		return found->damage_allowed;
	}

	std::optional<spawn_point> map_service::resolve_spawn(std::int64_t map_id, int x, int y,
	                                                      int direction) const
	{
		const std::string* known_name = name_of(map_id);
		if (known_name == nullptr)
		{
			log::warning("spawn rejected: map id {} is not in hb_world", map_id);
			return std::nullopt;
		}
		const std::string_view map_name = *known_name;
		const loaded_map* found = active_of(map_id);
		if (found == nullptr)
		{
			log::warning("spawn rejected: map '{}' is not active/loaded", map_name);
			return std::nullopt;
		}
		const loaded_map& entry = *found;

		spawn_point result;
		const bool use_initial = x == hb::shared::game::position_use_initial_point ||
		                         y == hb::shared::game::position_use_initial_point;
		if (use_initial)
		{
			if (entry.initial_points.empty())
			{
				log::warning("spawn rejected: map '{}' has no initial point", map_name);
				return std::nullopt;
			}
			result = entry.initial_points.front();
		}
		else
		{
			result = {x, y, direction};
		}

		if (!entry.data.is_walkable(result.x, result.y))
		{
			log::warning("spawn rejected: ({},{}) on '{}' is out of bounds or blocked", result.x, result.y,
			             map_name);
			return std::nullopt;
		}
		return result;
	}

	std::vector<spawn_point> map_service::spawn_points_of(std::int64_t map_id) const
	{
		const loaded_map* found = active_of(map_id);
		return found == nullptr ? std::vector<spawn_point>{} : found->initial_points;
	}

	map_service::footprint_totals map_service::apply_map_footprints(loaded_map& entry, const std::string& name) const
	{
		footprint_totals totals;
		for (const map_object_instance* placed_object : placed_objects(entry))
		{
			const map_object_instance& object = *placed_object;
			const gameobject_definition* definition = gameobject_of(object.gameobject_id);
			if (definition == nullptr || definition->footprint.empty())
			{
				continue;
			}
			const hb::shared::game::footprint_change change =
				hb::shared::game::apply_object_footprint(entry.data, object.x, object.y, definition->footprint);
			++totals.blocking_placements;
			totals.tiles += change.changed;
			if (change.off_map > 0)
			{
				log::warning("map service: '{}' - gameobject id {} at ({},{}) has {} footprint tile(s) off the map "
				             "(skipped)", name, object.gameobject_id, object.x, object.y, change.off_map);
			}
		}
		return totals;
	}

	bool map_service::footprints_clear_of_entry_tiles(const loaded_map& entry, const std::string& name) const
	{
		bool clear = true;
		// logs every placement whose footprint covers (x, y), when one does
		const auto refuse_if_blocked = [&](int x, int y, std::string_view what)
		{
			if (!entry.data.is_object_blocked(x, y))
			{
				return;
			}
			clear = false;
			for (const map_object_instance& object : entry.objects)
			{
				const gameobject_definition* definition = gameobject_of(object.gameobject_id);
				if (definition == nullptr)
				{
					continue;
				}
				for (const hb::shared::game::footprint_offset& tile : definition->footprint)
				{
					if (object.x + tile.dx == x && object.y + tile.dy == y)
					{
						log::error("map service: '{}' - the footprint of gameobject id {} placed at ({},{}) blocks the "
						           "{} at ({},{}) - refusing to load", name, object.gameobject_id, object.x, object.y,
						           what, x, y);
					}
				}
			}
		};
		for (const map_teleport& teleport : entry.teleports)
		{
			refuse_if_blocked(teleport.x, teleport.y, "teleport source");
		}
		for (const spawn_point& point : entry.initial_points)
		{
			refuse_if_blocked(point.x, point.y, "spawn point");
		}
		return clear;
	}

	std::string map_service::placement_refusal(const loaded_map& entry, const std::string& name,
	                                           const gameobject_catalog& fresh)
	{
		for (const map_object_instance* placed_object : placed_objects(entry))
		{
			const map_object_instance& object = *placed_object;
			const gameobject_definition* definition = fresh.definition_of(object.gameobject_id);
			if (definition == nullptr)
			{
				return std::format("'{}' places gameobject id {} at ({},{}), which the new catalog lacks - a placement "
				                   "edit needs a restart",
				                   name, object.gameobject_id, object.x, object.y);
			}
			for (const hb::shared::game::footprint_offset& tile : definition->footprint)
			{
				if (is_entry_tile(entry, object.x + tile.dx, object.y + tile.dy))
				{
					return std::format("on '{}' the new footprint of gameobject id {} placed at ({},{}) would block "
					                   "the teleport source or spawn point at ({},{})",
					                   name, object.gameobject_id, object.x, object.y, object.x + tile.dx,
					                   object.y + tile.dy);
				}
			}
		}
		return {};
	}

	std::string map_service::catalog_refusal(const gameobject_catalog& fresh) const
	{
		for (const auto& [name, entry] : m_active)
		{
			std::string refusal = placement_refusal(entry, name, fresh);
			if (!refusal.empty())
			{
				return refusal;
			}
		}
		return {};
	}

	bool map_service::same_object_blocking(const std::vector<std::uint8_t>& before,
	                                       const std::vector<std::uint8_t>& after)
	{
		const std::size_t tiles = std::max(before.size(), after.size());
		for (std::size_t tile = 0; tile < tiles; ++tile)
		{
			const bool was_blocked = tile < before.size() && before[tile] != 0;
			const bool is_blocked = tile < after.size() && after[tile] != 0;
			if (was_blocked != is_blocked)
			{
				return false;
			}
		}
		return true;
	}

	map_service::catalog_swap map_service::replace_gameobjects(gameobject_catalog fresh)
	{
		m_gameobjects = std::move(fresh);
		catalog_swap swap;
		for (auto& [name, entry] : m_active)
		{
			// Instances keep their ids and tiles (m_objects_by_id points at them); only what the type decides moves.
			std::vector<map_object_instance*> placed;
			for (map_object_instance& object : entry.objects)
			{
				placed.push_back(&object);
			}
			for (map_object_instance& node : entry.runtime_objects)
			{
				placed.push_back(&node);
			}
			for (map_object_instance* placed_object : placed)
			{
				map_object_instance& object = *placed_object;
				const gameobject_definition* definition = gameobject_of(object.gameobject_id);
				if (definition == nullptr)
				{
					continue; // catalog_refusal refuses a catalog that lacks a placed type
				}
				if (object.display_id != definition->display_id)
				{
					object.display_id = definition->display_id;
					swap.restyled_object_ids.push_back(object.object_id);
				}
				object.stream_radius_tiles = hb::shared::game::gameobject_stream_radius_tiles(
					definition->category, definition->use_rule.has_value() ? definition->use_rule->use_range : 0);
			}
			const std::vector<std::uint8_t> counts_before = entry.data.object_block_counts;
			hb::shared::game::clear_object_footprints(entry.data);
			const footprint_totals applied = apply_map_footprints(entry, name);
			swap.footprint_tiles += applied.tiles;
			if (!same_object_blocking(counts_before, entry.data.object_block_counts))
			{
				swap.blocking_changed_map_ids.push_back(entry.id);
			}
		}
		log::info("map service: gameobject catalog replaced - {} type(s), {} interactive, {} blocking over {} footprint "
		          "tile(s); blocking moved on {} map(s), {} placement(s) changed art",
		          m_gameobjects.size(), m_gameobjects.interactive_count(), m_gameobjects.footprint_type_count(),
		          swap.footprint_tiles, swap.blocking_changed_map_ids.size(), swap.restyled_object_ids.size());
		m_last_catalog_swap = swap;
		return swap;
	}

	void map_service::index_map_objects()
	{
		for (const auto& [name, entry] : m_active)
		{
			m_active_by_id.emplace(entry.id, &entry);
			index_static_objects(entry);
		}
	}

	void map_service::index_static_objects(const loaded_map& entry)
	{
		std::erase_if(m_objects_by_id, [&entry](const auto& indexed) { return indexed.second.map_id == entry.id; });
		for (const map_object_instance& object : entry.objects)
		{
			m_objects_by_id.emplace(object.object_id, object_ref{entry.id, &object});
		}
	}

	map_object_instance* map_service::static_object_mutable(std::uint32_t object_id)
	{
		const auto found = m_objects_by_id.find(object_id);
		loaded_map* entry = found != m_objects_by_id.end() ? active_of_mutable(found->second.map_id) : nullptr;
		if (entry == nullptr)
		{
			return nullptr;
		}
		const auto object = std::ranges::find(entry->objects, object_id, &map_object_instance::object_id);
		return object != entry->objects.end() ? &*object : nullptr;
	}

	const map_object_instance* map_service::object_on(std::int64_t map_id, std::uint32_t object_id) const
	{
		const auto found = m_objects_by_id.find(object_id);
		if (found != m_objects_by_id.end())
		{
			return found->second.map_id == map_id ? found->second.object : nullptr;
		}
		const auto node_map = m_runtime_map_by_id.find(object_id);
		const loaded_map* entry = node_map != m_runtime_map_by_id.end() && node_map->second == map_id
		                              ? active_of(map_id)
		                              : nullptr;
		if (entry == nullptr)
		{
			return nullptr;
		}
		const auto node = std::ranges::find(entry->runtime_objects, object_id, &map_object_instance::object_id);
		return node != entry->runtime_objects.end() ? &*node : nullptr;
	}

	std::vector<const map_object_instance*> map_service::placed_objects(const loaded_map& entry)
	{
		std::vector<const map_object_instance*> placed;
		placed.reserve(entry.objects.size() + entry.runtime_objects.size());
		for (const std::vector<map_object_instance>* group : {&entry.objects, &entry.runtime_objects})
		{
			for (const map_object_instance& object : *group)
			{
				placed.push_back(&object);
			}
		}
		return placed;
	}

	map_service::loaded_map* map_service::active_of_mutable(std::int64_t map_id)
	{
		for (auto& [name, entry] : m_active)
		{
			if (entry.id == map_id)
			{
				return &entry;
			}
		}
		return nullptr;
	}

	bool map_service::is_entry_tile(const loaded_map& entry, int x, int y)
	{
		return std::ranges::any_of(entry.teleports, [x, y](const map_teleport& teleport)
		                           { return teleport.x == x && teleport.y == y; }) ||
		       std::ranges::any_of(entry.initial_points, [x, y](const spawn_point& point)
		                           { return point.x == x && point.y == y; });
	}

	bool map_service::is_resource_node(std::uint32_t object_id) const
	{
		if (const auto placed = m_objects_by_id.find(object_id); placed != m_objects_by_id.end())
		{
			// HB-0750: a static placement is struck only as a standing tree
			const map_object_instance& tree = *placed->second.object;
			const gameobject_definition* type = tree.felled ? nullptr : gameobject_of(tree.gameobject_id);
			return type != nullptr && type->resource.has_value() &&
			       type->category == hb::shared::game::gameobject_category::tree;
		}
		const auto node_map = m_runtime_map_by_id.find(object_id);
		const map_object_instance* node = node_map != m_runtime_map_by_id.end() ? object_on(node_map->second, object_id) : nullptr;
		const gameobject_definition* definition = node != nullptr ? gameobject_of(node->gameobject_id) : nullptr;
		return definition != nullptr && definition->resource.has_value();
	}

	std::vector<static_resource_node> map_service::static_resource_nodes() const
	{
		std::vector<static_resource_node> nodes;
		for (const auto& [name, entry] : m_active)
		{
			for (const map_object_instance& object : entry.objects)
			{
				const gameobject_definition* definition = gameobject_of(object.gameobject_id);
				if (definition != nullptr && definition->resource.has_value() &&
				    definition->category == hb::shared::game::gameobject_category::tree)
				{
					nodes.push_back(static_resource_node{.object_id = object.object_id, .map_id = entry.id});
				}
			}
		}
		return nodes;
	}

	bool map_service::is_felled(std::uint32_t object_id) const
	{
		const auto placed = m_objects_by_id.find(object_id);
		return placed != m_objects_by_id.end() && placed->second.object->felled;
	}

	std::optional<std::int64_t> map_service::fell_static_object(std::uint32_t object_id)
	{
		map_object_instance* object = static_object_mutable(object_id);
		loaded_map* entry = object != nullptr ? active_of_mutable(m_objects_by_id.at(object_id).map_id) : nullptr;
		if (entry == nullptr || object->felled)
		{
			return std::nullopt;
		}
		// the stump keeps the footprint blocked (user 2026-10-27): only the flag changes
		object->felled = true;
		return entry->id;
	}

	bool map_service::restore_static_object(std::uint32_t object_id)
	{
		map_object_instance* object = static_object_mutable(object_id);
		if (object == nullptr || !object->felled)
		{
			return false;
		}
		object->felled = false; // the footprint never opened, so nothing to re-block
		return true;
	}

	bool map_service::resource_tile_free(std::int64_t map_id, std::int64_t gameobject_id, int x, int y) const
	{
		const gameobject_definition* definition = gameobject_of(gameobject_id);
		if (definition == nullptr || !definition->resource.has_value())
		{
			return false;
		}
		return footprint_tiles_free(map_id, *definition, x, y);
	}

	bool map_service::placed_object_tile_free(std::int64_t map_id, std::int64_t gameobject_id, int x, int y) const
	{
		const gameobject_definition* definition = gameobject_of(gameobject_id);
		if (definition == nullptr || definition->category != hb::shared::game::gameobject_category::station)
		{
			return false;
		}
		return footprint_tiles_free(map_id, *definition, x, y);
	}

	bool map_service::footprint_tiles_free(std::int64_t map_id, const gameobject_definition& definition, int x, int y) const
	{
		const loaded_map* entry = active_of(map_id);
		if (entry == nullptr)
		{
			return false;
		}
		const auto tile_free = [entry](int tile_x, int tile_y)
		{
			return entry->data.is_passable(tile_x, tile_y) && !is_entry_tile(*entry, tile_x, tile_y);
		};
		if (!tile_free(x, y))
		{
			return false;
		}
		return std::ranges::all_of(definition.footprint, [&tile_free, x, y](const hb::shared::game::footprint_offset& tile)
		                           { return tile_free(x + tile.dx, y + tile.dy); });
	}

	std::optional<std::uint32_t> map_service::place_resource_node(std::int64_t map_id, std::int64_t gameobject_id,
	                                                              int x, int y)
	{
		if (!resource_tile_free(map_id, gameobject_id, x, y))
		{
			return std::nullopt;
		}
		return add_runtime_object(map_id, gameobject_id, x, y, hb::shared::game::resource_strike_range_tiles);
	}

	std::optional<std::uint32_t> map_service::place_placed_object(std::int64_t map_id, std::int64_t gameobject_id,
	                                                              int x, int y)
	{
		if (!placed_object_tile_free(map_id, gameobject_id, x, y))
		{
			return std::nullopt;
		}
		const gameobject_definition* definition = gameobject_of(gameobject_id);
		const int use_range = definition != nullptr && definition->use_rule.has_value() ? definition->use_rule->use_range : 0;
		return add_runtime_object(map_id, gameobject_id, x, y, use_range);
	}

	std::optional<std::uint32_t> map_service::add_runtime_object(std::int64_t map_id, std::int64_t gameobject_id, int x,
	                                                             int y, int use_range)
	{
		loaded_map* entry = active_of_mutable(map_id);
		const gameobject_definition* definition = gameobject_of(gameobject_id);
		if (entry == nullptr || definition == nullptr)
		{
			return std::nullopt;
		}
		map_object_instance object;
		object.object_id = m_next_object_id++;
		object.gameobject_id = gameobject_id;
		object.display_id = definition->display_id;
		object.x = x;
		object.y = y;
		object.stream_radius_tiles = hb::shared::game::gameobject_stream_radius_tiles(definition->category, use_range);
		static_cast<void>(hb::shared::game::apply_object_footprint(entry->data, x, y, definition->footprint));
		entry->runtime_objects.push_back(object);
		m_runtime_map_by_id.emplace(object.object_id, map_id);
		return object.object_id;
	}

	bool map_service::remove_runtime_object(std::uint32_t object_id)
	{
		const auto node_map = m_runtime_map_by_id.find(object_id);
		loaded_map* entry = node_map != m_runtime_map_by_id.end() ? active_of_mutable(node_map->second) : nullptr;
		if (entry == nullptr)
		{
			return false;
		}
		const auto node = std::ranges::find(entry->runtime_objects, object_id, &map_object_instance::object_id);
		if (node == entry->runtime_objects.end())
		{
			return false;
		}
		// the footprint it was placed with: a reload re-applied the current type's, so remove that one
		if (const gameobject_definition* definition = gameobject_of(node->gameobject_id))
		{
			static_cast<void>(
				hb::shared::game::remove_object_footprint(entry->data, node->x, node->y, definition->footprint));
		}
		*node = entry->runtime_objects.back();
		entry->runtime_objects.pop_back();
		m_runtime_map_by_id.erase(node_map);
		return true;
	}

	void map_service::load_map_objects(loaded_map& entry, hb::shared::db::database& world)
	{
		// The catalog's display_id is streamed verbatim; the original sprite band id + frame were resolved
		// away when the seed was built and never reach the server.
		const hb::shared::db::row_set rows =
			world.select_rows("gameobject_spawns", {"gameobject_id", "x_pos", "y_pos"}, {{"map_id", entry.id}});
		const hb::shared::db::column_index gameobject_id_at = rows.column("gameobject_id");
		const hb::shared::db::column_index x_at = rows.column("x_pos");
		const hb::shared::db::column_index y_at = rows.column("y_pos");
		entry.objects.reserve(rows.size());
		for (const hb::shared::db::row_set::row_view row : rows)
		{
			const std::int64_t gameobject_id = row.int64(gameobject_id_at);
			const gameobject_definition* definition = gameobject_of(gameobject_id);
			if (definition == nullptr)
			{
				// the FK makes this unreachable while hb_world holds its constraints; never stream a guessed art id
				log::error("map service: object spawn at ({},{}) on map id {} names gameobject id {}, which the "
				           "catalog lacks (skipped)", as_int(row.cell(x_at)), as_int(row.cell(y_at)), entry.id,
				           gameobject_id);
				continue;
			}
			map_object_instance object;
			object.object_id = m_next_object_id++;
			object.gameobject_id = gameobject_id;
			object.display_id = definition->display_id;
			object.x = as_int(row.cell(x_at));
			object.y = as_int(row.cell(y_at));
			object.stream_radius_tiles = hb::shared::game::gameobject_stream_radius_tiles(
				definition->category, definition->use_rule.has_value() ? definition->use_rule->use_range : 0);
			entry.objects.push_back(object);
		}
	}

	void map_service::objects_in_interest(std::int64_t map_id, int cx, int cy, int radius,
	                                      std::vector<map_object_instance>& out) const
	{
		const loaded_map* found = active_of(map_id);
		if (found == nullptr)
		{
			return;
		}
		within_radius(found->objects, cx, cy, radius, out);
		within_radius(found->runtime_objects, cx, cy, radius, out);
	}

	void map_service::objects_streamed_to(std::int64_t map_id, int cx, int cy,
	                                      std::vector<map_object_instance>& out) const
	{
		const loaded_map* found = active_of(map_id);
		if (found == nullptr)
		{
			return;
		}
		for (const std::vector<map_object_instance>* placed : {&found->objects, &found->runtime_objects})
		{
			for (const map_object_instance& object : *placed)
			{
				// a felled tree streams too, flagged felled (HB-0750: its stump)
				if (hb::shared::game::chebyshev_distance(object.x, object.y, cx, cy) <= object.stream_radius_tiles)
				{
					out.push_back(object);
				}
			}
		}
	}

	void map_service::load_map_teleports(loaded_map& entry, const std::string& name,
	                                     hb::shared::db::database& world)
	{
		// dest_x/dest_y of -1 means "use the destination map's initial spawn point", resolved at warp time.
		const hb::shared::db::row_set rows =
			world.select_rows("map_teleports", {"source_x", "source_y", "dest_map_id", "dest_x", "dest_y"},
		                          {{"source_map_id", entry.id}});
		const hb::shared::db::column_index source_x_at = rows.column("source_x");
		const hb::shared::db::column_index source_y_at = rows.column("source_y");
		const hb::shared::db::column_index dest_map_id_at = rows.column("dest_map_id");
		const hb::shared::db::column_index dest_x_at = rows.column("dest_x");
		const hb::shared::db::column_index dest_y_at = rows.column("dest_y");
		entry.teleports.reserve(rows.size());
		for (const hb::shared::db::row_set::row_view row : rows)
		{
			map_teleport teleport;
			teleport.x = as_int(row.cell(source_x_at));
			teleport.y = as_int(row.cell(source_y_at));
			const std::int64_t dest_map_id = row.int64(dest_map_id_at);
			if (name_of(dest_map_id) == nullptr)
			{
				// the FK makes this unreachable while hb_world holds its constraints; never warp into a guess
				log::warning("map service: teleport at ({},{}) on '{}' leads to map id {}, which hb_world lacks "
				             "(dropped)", teleport.x, teleport.y, name, dest_map_id);
				continue;
			}
			teleport.dest_map_id = dest_map_id;
			teleport.dest_x = as_int(row.cell(dest_x_at));
			teleport.dest_y = as_int(row.cell(dest_y_at));
			entry.teleports.push_back(std::move(teleport));
		}
	}

	std::optional<map_teleport> map_service::teleport_at(std::int64_t map_id, int x, int y) const
	{
		const loaded_map* found = active_of(map_id);
		if (found == nullptr)
		{
			return std::nullopt;
		}
		for (const map_teleport& teleport : found->teleports)
		{
			if (teleport.x == x && teleport.y == y)
			{
				return teleport;
			}
		}
		return std::nullopt;
	}

	std::vector<std::int64_t> map_service::dest_maps_of(std::int64_t map_id) const
	{
		std::vector<std::int64_t> dests;
		const loaded_map* found = active_of(map_id);
		if (found == nullptr)
		{
			return dests;
		}
		for (const map_teleport& teleport : found->teleports)
		{
			// skip intra-map warps (dest == this map) - only exits to other maps count
			if (teleport.dest_map_id == map_id)
			{
				continue;
			}
			if (std::find(dests.begin(), dests.end(), teleport.dest_map_id) == dests.end())
			{
				dests.push_back(teleport.dest_map_id);
			}
		}
		return dests;
	}

	std::vector<hb::shared::game::tile_coord> map_service::rock_entry_tiles(std::int64_t map_id) const
	{
		std::vector<hb::shared::game::tile_coord> tiles;
		const loaded_map* found = active_of(map_id);
		if (found == nullptr)
		{
			return tiles;
		}
		for (const map_teleport& teleport : found->teleports)
		{
			tiles.push_back(hb::shared::game::tile_coord{.x = teleport.x, .y = teleport.y});
		}
		// A teleport onto -1/-1 lands on the map's initial point, which is no fixed arrival tile (the render tool's rule).
		for (const auto& [name, entry] : m_active)
		{
			for (const map_teleport& teleport : entry.teleports)
			{
				if (teleport.dest_map_id == map_id && teleport.dest_x >= 0 && teleport.dest_y >= 0)
				{
					tiles.push_back(hb::shared::game::tile_coord{.x = teleport.dest_x, .y = teleport.dest_y});
				}
			}
		}
		return tiles;
	}

	void map_service::teleports_in_interest(std::int64_t map_id, int cx, int cy, int radius,
	                                        std::vector<map_teleport>& out) const
	{
		const loaded_map* found = active_of(map_id);
		if (found == nullptr)
		{
			return;
		}
		within_radius(found->teleports, cx, cy, radius, out);
	}

	std::vector<map_teleport> map_service::teleports_of(std::int64_t map_id) const
	{
		const loaded_map* found = active_of(map_id);
		if (found == nullptr)
		{
			return {};
		}
		return found->teleports;
	}

#ifdef DEF_CLAUDE_TESTING
	bool map_service::self_test_object_footprints()
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr int side = 8;
		constexpr int anchor = 3;
		constexpr std::size_t u16_bytes = 2;
		constexpr std::size_t u32_bytes = 4;
		constexpr std::size_t tile_bytes = 2;
		constexpr std::size_t flag_bytes = 1; // the trailing no_see_through byte (HB-0655)
		constexpr std::uint32_t wide_type = 0x00A1B2C3;
		constexpr std::uint32_t tree_type = 17;
		constexpr std::int64_t catalog_type = 5;
		constexpr std::uint8_t i8_min_byte = 0x80;
		const std::vector<game::footprint_offset> tree = {{.dx = 0, .dy = 0}};
		const std::vector<game::footprint_offset> wall = {{.dx = -1, .dy = 0}, {.dx = 0, .dy = 0}, {.dx = 1, .dy = 0}};

		const auto blank_map = []()
		{
			game::map_data map;
			map.width = side;
			map.height = side;
			map.tile_id.assign(static_cast<std::size_t>(side * side), 0);
			map.attributes.assign(static_cast<std::size_t>(side * side), game::map_flags::none);
			return map;
		};

		// 1. APPLY, OVERLAP AND REMOVAL: a shared tile stays blocked until its last object leaves; terrain is untouched.
		game::map_data map = blank_map();
		map.attributes[map.index(anchor + 1, anchor)] = game::map_flags::blocked;
		const std::uint64_t hash_before = game::compute_map_content_hash(map.tile_id, map.attributes);
		check(map.object_block_counts.empty() && !map.is_blocked(anchor, anchor),
		      "object footprints: a fresh map has no count plane and nothing object-blocked");
		const game::footprint_change tree_on = game::apply_object_footprint(map, anchor, anchor, tree);
		check(tree_on.changed == 1 && map.is_object_blocked(anchor, anchor) && map.is_blocked(anchor, anchor) &&
		          !map.is_passable(anchor, anchor) && game::object_block_count(map, anchor, anchor) == 1 &&
		          !map.is_blocked(anchor - 1, anchor),
		      "object footprints: a tree's (0,0) blocks its anchor tile alone");
		const game::footprint_change wall_on = game::apply_object_footprint(map, anchor, anchor, wall);
		check(wall_on.changed == 3 && game::object_block_count(map, anchor, anchor) == 2 &&
		          map.is_object_blocked(anchor - 1, anchor) && map.is_object_blocked(anchor + 1, anchor),
		      "object footprints: an overlapping wall counts the shared tile twice");
		const game::footprint_change tree_off = game::remove_object_footprint(map, anchor, anchor, tree);
		check(tree_off.changed == 1 && map.is_object_blocked(anchor, anchor) &&
		          game::object_block_count(map, anchor, anchor) == 1,
		      "object footprints: removing one of two overlapping objects leaves the shared tile blocked");
		const game::footprint_change wall_off = game::remove_object_footprint(map, anchor, anchor, wall);
		check(wall_off.changed == 3 && !map.is_object_blocked(anchor, anchor) &&
		          !map.is_object_blocked(anchor - 1, anchor) && !map.is_object_blocked(anchor + 1, anchor) &&
		          map.is_blocked(anchor + 1, anchor) && !map.is_blocked(anchor, anchor),
		      "object footprints: removing the last object clears the bit and leaves terrain blocking as it was");
		const game::footprint_change stray = game::remove_object_footprint(map, anchor, anchor, wall);
		check(stray.changed == 0 && map.is_blocked(anchor + 1, anchor),
		      "object footprints: removing a footprint that was never applied changes nothing");
		const game::footprint_change edge = game::apply_object_footprint(map, 0, 0, wall);
		check(edge.changed == 2 && edge.off_map == 1 && map.is_object_blocked(0, 0) && map.is_object_blocked(1, 0),
		      "object footprints: a tile off the map is skipped and counted, the rest apply");
		game::clear_object_footprints(map);
		check(map.object_block_counts.empty() && !map.is_object_blocked(0, 0) && map.is_blocked(anchor + 1, anchor) &&
		          game::compute_map_content_hash(map.tile_id, map.attributes) == hash_before,
		      "object footprints: clearing leaves the planes hashing as the file did");

		// 2. THE CACHE BLOB: u16 count, then u32 id, u16 tile count, (i8 dx, i8 dy) per tile, u8 no_see_through.
		const std::vector<net::object_footprint_cache_row> rows = {
			{.gameobject_id = tree_type, .tiles = {{.dx = -17, .dy = -2}, {.dx = 0, .dy = 0}, {.dx = 18, .dy = 1}}},
			{.gameobject_id = wide_type, .tiles = {{.dx = -128, .dy = 127}}, .no_see_through = 1}};
		const std::vector<std::uint8_t> blob = net::serialize_object_footprints_blob(rows);
		const std::vector<net::object_footprint_cache_row> parsed = net::parse_object_footprints_blob(blob);
		const std::size_t first_row_bytes = u32_bytes + u16_bytes + rows[0].tiles.size() * tile_bytes + flag_bytes;
		const std::size_t expected_bytes = u16_bytes + first_row_bytes + u32_bytes + u16_bytes + tile_bytes + flag_bytes;
		const std::vector<std::uint8_t> truncated(blob.begin(), blob.end() - 1);
		check(blob.size() == expected_bytes && parsed.size() == rows.size() &&
		          parsed[0].gameobject_id == tree_type && parsed[0].tiles == rows[0].tiles &&
		          parsed[1].gameobject_id == wide_type && parsed[1].tiles == rows[1].tiles &&
		          parsed[0].no_see_through == 0 && parsed[1].no_see_through == 1 &&
		          blob[u16_bytes + first_row_bytes + u32_bytes + u16_bytes] == i8_min_byte &&
		          net::parse_object_footprints_blob(truncated).empty() &&
		          net::serialize_object_footprints_blob({}).size() == u16_bytes,
		      "object footprints: the cache blob round-trips i8 offsets and a truncated one parses as nothing");
		check(static_cast<std::uint16_t>(net::cache_resource::object_footprints) == 7 &&
		          game::is_valid_footprint_offset(-128) && game::is_valid_footprint_offset(127) &&
		          !game::is_valid_footprint_offset(-129) && !game::is_valid_footprint_offset(128),
		      "object footprints: cache resource 7, and the i8 bounds the server refuses outside of");

		// 3. THE BOOT REFUSAL: a footprint over a teleport source or a spawn point refuses; one beside them passes.
		map_service service;
		gameobject_definition walled;
		walled.footprint = wall;
		service.m_gameobjects.self_test_define(catalog_type, walled);
		constexpr std::int64_t teleport_dest_map_id = 1; // where the teleport leads plays no part in the refusal
		const auto placed_world = [&blank_map](int teleport_x, int spawn_x)
		{
			loaded_map entry;
			entry.data = blank_map();
			entry.objects.push_back({.object_id = map_object_id_base, .gameobject_id = catalog_type, .x = anchor,
			                         .y = anchor});
			entry.teleports.push_back({.x = teleport_x, .y = anchor, .dest_map_id = teleport_dest_map_id});
			entry.initial_points.push_back({.x = spawn_x, .y = anchor});
			return entry;
		};
		constexpr int clear_x = anchor + 3;
		log::info("object footprints self-test: the two refusals logged next are expected");
		loaded_map over_teleport = placed_world(anchor + 1, clear_x);
		const footprint_totals applied = service.apply_map_footprints(over_teleport, "selftest");
		check(applied.blocking_placements == 1 && applied.tiles == 3 &&
		          !service.footprints_clear_of_entry_tiles(over_teleport, "selftest"),
		      "object footprints: a footprint over a teleport source refuses the load");
		loaded_map over_spawn = placed_world(clear_x, anchor - 1);
		static_cast<void>(service.apply_map_footprints(over_spawn, "selftest"));
		check(!service.footprints_clear_of_entry_tiles(over_spawn, "selftest"),
		      "object footprints: a footprint over a spawn point refuses the load");
		loaded_map beside = placed_world(clear_x, clear_x);
		static_cast<void>(service.apply_map_footprints(beside, "selftest"));
		check(service.footprints_clear_of_entry_tiles(beside, "selftest"),
		      "object footprints: a footprint beside the teleport and the spawn point passes");
		return check.ok();
	}

	bool map_service::self_test_catalog_reload()
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr int side = 10;
		constexpr int anchor = 4;
		constexpr int teleport_x = 8;
		constexpr std::int64_t map_id = 3;
		constexpr std::int64_t placed_type = 5;
		constexpr std::uint16_t first_art = 11;
		constexpr std::uint16_t second_art = 12;
		const std::string name = "selftest";
		const std::vector<game::footprint_offset> tree = {{.dx = 0, .dy = 0}};
		const std::vector<game::footprint_offset> wall = {{.dx = -1, .dy = 0}, {.dx = 0, .dy = 0}, {.dx = 1, .dy = 0}};
		const std::vector<game::footprint_offset> reaching = {{.dx = 0, .dy = 0}, {.dx = teleport_x - anchor, .dy = 0}};

		const auto catalog_of = [placed_type](std::uint16_t art, const std::vector<game::footprint_offset>& tiles)
		{
			gameobject_definition definition;
			definition.display_id = art;
			definition.footprint = tiles;
			gameobject_catalog catalog;
			catalog.self_test_define(placed_type, definition);
			return catalog;
		};

		// One placed tree beside a teleport source, applied as a boot leaves it.
		map_service service;
		service.m_gameobjects = catalog_of(first_art, tree);
		loaded_map entry;
		entry.id = map_id;
		entry.data.width = side;
		entry.data.height = side;
		entry.data.tile_id.assign(static_cast<std::size_t>(side * side), 0);
		entry.data.attributes.assign(static_cast<std::size_t>(side * side), game::map_flags::none);
		entry.objects.push_back({.object_id = map_object_id_base, .gameobject_id = placed_type, .display_id = first_art,
		                         .x = anchor, .y = anchor});
		entry.teleports.push_back({.x = teleport_x, .y = anchor, .dest_map_id = map_id});
		static_cast<void>(service.apply_map_footprints(entry, name));
		service.m_active.emplace(name, std::move(entry));
		const game::map_data& data = service.m_active.at(name).data;

		// 1. THE SAME FOOTPRINT, new art: nothing to rebuild, the placement shown again.
		const gameobject_catalog same_tiles = catalog_of(second_art, tree);
		const std::string same_refusal = service.catalog_refusal(same_tiles);
		const catalog_swap restyled = service.replace_gameobjects(catalog_of(second_art, tree));
		check(same_refusal.empty() && restyled.blocking_changed_map_ids.empty() &&
		          restyled.restyled_object_ids == std::vector<std::uint32_t>{map_object_id_base} &&
		          service.m_active.at(name).objects[0].display_id == second_art && data.is_object_blocked(anchor, anchor),
		      "catalog reload: new art on the same footprint re-resolves the placement and moves no blocking");

		// 2. A WIDER FOOTPRINT: the map's blocking moves, exactly to the new tiles.
		const catalog_swap widened = service.replace_gameobjects(catalog_of(second_art, wall));
		check(widened.blocking_changed_map_ids == std::vector<std::int64_t>{map_id} &&
		          widened.footprint_tiles == static_cast<int>(wall.size()) && widened.restyled_object_ids.empty() && data.is_object_blocked(anchor - 1, anchor) &&
		          data.is_object_blocked(anchor + 1, anchor) && game::object_block_count(data, anchor, anchor) == 1,
		      "catalog reload: a changed footprint is cleared and re-applied once, and the map is reported for regions");

		// 3. REFUSALS: a footprint over the teleport source, and a catalog without the placed type.
		log::info("catalog reload self-test: the two refusals named next are expected");
		const std::string over_teleport = service.catalog_refusal(catalog_of(second_art, reaching));
		gameobject_catalog empty;
		const std::string missing_type = service.catalog_refusal(empty);
		log::info("catalog reload self-test: {} | {}", over_teleport, missing_type);
		check(!over_teleport.empty() && over_teleport.find("teleport source") != std::string::npos &&
		          !missing_type.empty() && missing_type.find("lacks") != std::string::npos &&
		          data.is_object_blocked(anchor + 1, anchor) && !data.is_object_blocked(teleport_x, anchor),
		      "catalog reload: a footprint over an entry tile, or a missing placed type, is refused before anything moves");
		return check.ok();
	}

	bool map_service::self_test_footprints_applied(hb::shared::db::database& world) const
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		if (footprint_type_count() == 0)
		{
			log::warning("object footprints self-test: no footprint is loaded (world data {} not applied?) - SKIPPED",
			             required_footprint_data);
			return check.ok();
		}

		// 1. A TREE WHOSE FOOTPRINT IS ITS ANCHOR blocks that tile at a real placement.
		const game::footprint_offset trunk{};
		bool found_tree = false;
		bool tree_blocks = false;
		for (const auto& [name, entry] : m_active)
		{
			for (const map_object_instance& object : entry.objects)
			{
				const gameobject_definition* definition = gameobject_of(object.gameobject_id);
				if (definition == nullptr || definition->category != game::gameobject_category::tree ||
				    std::ranges::find(definition->footprint, trunk) == definition->footprint.end())
				{
					continue;
				}
				found_tree = true;
				tree_blocks = entry.data.is_object_blocked(object.x, object.y) &&
				              entry.data.is_blocked(object.x, object.y) &&
				              game::object_block_count(entry.data, object.x, object.y) >= 1;
				log::info("object footprints self-test: tree gameobject id {} at ({},{}) on '{}'", object.gameobject_id,
				          object.x, object.y, name);
				break;
			}
			if (found_tree)
			{
				break;
			}
		}
		check(found_tree && tree_blocks, "object footprints: a placed tree with footprint (0,0) blocks its anchor tile");

		// 2. EVERY TILE'S COUNT is the number of placements whose footprint covers it, and the bit is set exactly there.
		bool counts_exact = true;
		for (const auto& [name, entry] : m_active)
		{
			std::vector<int> expected(entry.data.attributes.size(), 0);
			for (const map_object_instance& object : entry.objects)
			{
				const gameobject_definition* definition = gameobject_of(object.gameobject_id);
				if (definition == nullptr)
				{
					continue;
				}
				for (const game::footprint_offset& tile : definition->footprint)
				{
					if (entry.data.in_bounds(object.x + tile.dx, object.y + tile.dy))
					{
						++expected[entry.data.index(object.x + tile.dx, object.y + tile.dy)];
					}
				}
			}
			for (int y = 0; y < entry.data.height && counts_exact; ++y)
			{
				for (int x = 0; x < entry.data.width && counts_exact; ++x)
				{
					const int want = std::min<int>(expected[entry.data.index(x, y)], game::object_block_count_max);
					counts_exact = game::object_block_count(entry.data, x, y) == want &&
					               entry.data.is_object_blocked(x, y) == (want > 0);
				}
			}
			if (!counts_exact)
			{
				log::error("object footprints self-test: '{}' has a tile whose count or bit disagrees with its placements",
				           name);
				break;
			}
		}
		check(counts_exact, "object footprints: every tile's count and bit match the placements covering it");

		// 3. ONE SOURCE (HB-0334): resources 7 and 8 are served from the catalog the server applied. Resource 7's
		// catalog serializes to exactly what the tables project; resource 8 has no table projection (HB-0645): the
		// catalog is its only builder.
		const std::array owned = {net::cache_resource::object_footprints, net::cache_resource::gameobject_interactions};
		const std::array projected_owned = {net::cache_resource::object_footprints};
		const std::array<std::string, 1> locales = {std::string(net::cache_default_locale)};
		net::cache_sync_request request;
		request.locale = std::string(net::cache_default_locale);
		for (const net::cache_resource resource : owned)
		{
			request.resources.push_back({.resource = static_cast<std::uint16_t>(resource), .client_hash = 0});
		}
		net::cache_sync_request projected_request;
		projected_request.locale = request.locale;
		projected_request.resources.push_back(request.resources.front());
		net::cache_service from_tables;
		const bool cache_loaded = from_tables.load(world, projected_owned, locales);
		const net::cache_sync_response projected = from_tables.handle(projected_request);
		const std::vector<std::uint8_t> applied_footprints = m_gameobjects.footprints_blob();
		const std::vector<std::uint8_t> applied_interactions = m_gameobjects.interactions_blob();
		check(cache_loaded && projected.resources.size() == projected_owned.size() &&
		          projected.resources[0].bytes == applied_footprints,
		      "object footprints: the applied catalog serializes to the same resource 7 the tables project");
		net::cache_service served;
		const bool footprints_supplied =
			served.supply_structure(net::cache_resource::object_footprints, applied_footprints).has_value();
		const bool interactions_supplied =
			served.supply_structure(net::cache_resource::gameobject_interactions, applied_interactions).has_value();
		const net::cache_sync_response answered = served.handle(request);
		check(footprints_supplied && interactions_supplied && answered.resources.size() == owned.size() &&
		          answered.resources[0].changed && answered.resources[0].bytes == applied_footprints &&
		          answered.resources[1].changed && answered.resources[1].bytes == applied_interactions &&
		          !served.supply_structure(net::cache_resource::object_footprints, applied_footprints).has_value(),
		      "object footprints: a supplied resource is served as given, and supplying the same bytes again moves nothing");
		return check.ok();
	}

	bool map_service::self_test_set_damage_allowed(std::int64_t map_id, bool allowed)
	{
		for (auto& [name, loaded] : m_active)
		{
			static_cast<void>(name);
			if (loaded.id == map_id)
			{
				loaded.damage_allowed = allowed;
				return true;
			}
		}
		return false;
	}

	bool map_service::self_test_set_nodamage(std::int64_t map_id, int x, int y, bool on)
	{
		namespace game = hb::shared::game;
		for (auto& [name, loaded] : m_active)
		{
			static_cast<void>(name);
			if (loaded.id != map_id || !loaded.data.in_bounds(x, y))
			{
				continue;
			}
			std::uint8_t& attributes = loaded.data.attributes[loaded.data.index(x, y)];
			attributes = static_cast<std::uint8_t>(on ? (attributes | game::map_flags::nodamage)
			                                          : (attributes & ~game::map_flags::nodamage));
			return true;
		}
		return false;
	}

	bool map_service::self_test_set_active(std::int64_t map_id, bool active)
	{
		for (const auto& [name, loaded] : m_active)
		{
			static_cast<void>(name);
			if (loaded.id != map_id)
			{
				continue;
			}
			if (active)
			{
				m_active_by_id.insert_or_assign(map_id, &loaded);
			}
			else
			{
				m_active_by_id.erase(map_id);
			}
			return true;
		}
		return false;
	}

	std::optional<std::uint32_t> map_service::self_test_add_static_object(std::int64_t map_id, std::int64_t gameobject_id,
	                                                                      int x, int y)
	{
		loaded_map* entry = active_of_mutable(map_id);
		const gameobject_definition* definition = gameobject_of(gameobject_id);
		if (entry == nullptr || definition == nullptr)
		{
			return std::nullopt;
		}
		map_object_instance object;
		object.object_id = m_next_object_id++;
		object.gameobject_id = gameobject_id;
		object.display_id = definition->display_id;
		object.x = x;
		object.y = y;
		object.stream_radius_tiles = hb::shared::game::gameobject_stream_radius_tiles(definition->category, 0);
		static_cast<void>(hb::shared::game::apply_object_footprint(entry->data, x, y, definition->footprint));
		entry->objects.push_back(object);
		index_static_objects(*entry); // the push may have moved every placement of the map
		return object.object_id;
	}

	bool map_service::self_test_remove_static_object(std::uint32_t object_id)
	{
		const map_object_instance* object = static_object_mutable(object_id);
		loaded_map* entry = object != nullptr ? active_of_mutable(m_objects_by_id.at(object_id).map_id) : nullptr;
		if (entry == nullptr)
		{
			return false;
		}
		const gameobject_definition* definition = gameobject_of(object->gameobject_id);
		if (definition != nullptr)
		{
			static_cast<void>(
				hb::shared::game::remove_object_footprint(entry->data, object->x, object->y, definition->footprint));
		}
		std::erase_if(entry->objects, [object_id](const map_object_instance& placed) { return placed.object_id == object_id; });
		index_static_objects(*entry);
		return true;
	}
#endif

} // namespace hb::server
