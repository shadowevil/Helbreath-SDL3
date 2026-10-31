#include "map_service.h"

#include "shared/db/cell_readers.h"
#include "shared/game/map_file.h"
#include "shared/game/map_repository.h"
#include "shared/game/pathfinding.h"
#include "shared/game/profession.h"
#include "shared/game/spawn.h"
#include "shared/net/cache_catalog_columns.h"
#include "shared/net/cache_service.h"
#include "shared/net/protocol.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"
#include "shared/util/units.h"

#include <algorithm>
#include <array>
#include <format>
#include <initializer_list>
#include <limits>
#include <stdexcept>
#include <string>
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
		m_layout_id_by_id.clear();
		m_max_level_by_id.clear();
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
			world.select_rows("maps", {"id", "internal_name", "active", "damage_allowed", "layout_map_id", "max_level"}, {});
		const hb::shared::db::column_index map_id_at = map_rows.column("id");
		const hb::shared::db::column_index map_name_at = map_rows.column("internal_name");
		const hb::shared::db::column_index map_active_at = map_rows.column("active");
		const hb::shared::db::column_index map_damage_allowed_at = map_rows.column("damage_allowed");
		const hb::shared::db::column_index map_layout_at = map_rows.column("layout_map_id");
		const hb::shared::db::column_index map_max_level_at = map_rows.column("max_level");
		for (const hb::shared::db::row_set::row_view map_row : map_rows)
		{
			const std::int64_t map_id = map_row.int64(map_id_at);
			const std::string& name = map_row.text(map_name_at);
			m_name_by_id.emplace(map_id, name);
			m_id_by_name.emplace(name, map_id);
			// HB-0781: the cap is read for every row, so a catalog-only map still refuses; 0 = no cap.
			const int map_max_level = as_int(map_row.cell(map_max_level_at));
			if (map_max_level > 0)
			{
				m_max_level_by_id.emplace(map_id, map_max_level);
			}
			if (!map_row.is_null(map_layout_at))
			{
				m_layout_id_by_id.emplace(map_id, map_row.int64(map_layout_at));
			}
		}

		// HB-0752: a dangling or chained layout is a data error; refuse it at boot, active or not.
		const std::string layout_error = layout_refusal(m_layout_id_by_id, m_name_by_id);
		if (!layout_error.empty())
		{
			log::error("map service: {}", layout_error);
			return false;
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

			// HB-0752: the tiles come from the layout map's file when the map has one; all else stays this map's own.
			const std::string_view layout = layout_name_of(map_id);
			const std::string file_name = layout.empty() ? name : std::string(layout);
			if (!repository.contains(file_name))
			{
				log::error("map service: active map '{}' has no .map file '{}' in {}", name, file_name, maps_dir.string());
				return false;
			}

			loaded_map entry;
			try
			{
				take_layout_tiles(entry, repository.load(file_name), name);
			}
			catch (const std::exception& error)
			{
				log::error("map service: failed to load '{}' (file '{}'): {}", name, file_name, error.what());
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
			// HB-0757: the server-owned tile flags of THIS map id (a shared-layout instance flags independently).
			const tile_flag_totals flagged = load_tile_flags(entry, name, world);
			if (flagged.applied > 0)
			{
				log::debug("map service: map '{}' carries {} tile flag(s)", name, flagged.applied);
			}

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

	map_service::tile_flag_totals map_service::apply_tile_flag_rows(
		loaded_map& entry, const std::string& name, std::span<const hb::shared::net::map_tile_flag_cache_row> rows)
	{
		namespace game = hb::shared::game;
		tile_flag_totals totals;
		for (const hb::shared::net::map_tile_flag_cache_row& row : rows)
		{
			if (!game::is_known_tile_flag_id(row.flag_id))
			{
				if (totals.unknown_flag++ == 0)
				{
					log::warning("map service: '{}' has a map_tile_flags row ({},{}) naming flag id {}, which this build "
					             "lacks - skipped",
					             name, row.x, row.y, row.flag_id);
				}
				continue;
			}
			if (!game::set_tile_flag(entry.data, row.x, row.y, static_cast<game::tile_flag>(row.flag_id)))
			{
				if (totals.off_map++ == 0)
				{
					log::warning("map service: '{}' has a map_tile_flags row ({},{}) outside its {}x{} tiles - skipped",
					             name, row.x, row.y, entry.data.width, entry.data.height);
				}
				continue;
			}
			++totals.applied;
		}
		return totals;
	}

	map_service::tile_flag_totals map_service::load_tile_flags(loaded_map& entry, const std::string& name,
	                                                           hb::shared::db::database& world) const
	{
		const hb::shared::db::row_set rows =
			world.select_rows("map_tile_flags", {"x", "y", "flag_id"}, {{"map_id", entry.id}});
		const hb::shared::db::column_index x_at = rows.column("x");
		const hb::shared::db::column_index y_at = rows.column("y");
		const hb::shared::db::column_index flag_at = rows.column("flag_id");
		std::vector<hb::shared::net::map_tile_flag_cache_row> read;
		read.reserve(rows.size());
		for (const hb::shared::db::row_set::row_view row : rows)
		{
			// a column past the u16 / u8 wire range cannot be a tile or a known flag: carried as an out-of-range row
			const std::int64_t x = row.int64(x_at);
			const std::int64_t y = row.int64(y_at);
			const std::int64_t flag = row.int64(flag_at);
			read.push_back({.x = static_cast<std::uint16_t>(x < 0 || x > std::numeric_limits<std::uint16_t>::max()
			                                                    ? std::numeric_limits<std::uint16_t>::max()
			                                                    : x),
			                .y = static_cast<std::uint16_t>(y < 0 || y > std::numeric_limits<std::uint16_t>::max()
			                                                    ? std::numeric_limits<std::uint16_t>::max()
			                                                    : y),
			                .flag_id = static_cast<std::uint8_t>(flag < 0 || flag > std::numeric_limits<std::uint8_t>::max()
			                                                         ? std::numeric_limits<std::uint8_t>::max()
			                                                         : flag)});
		}
		return apply_tile_flag_rows(entry, name, read);
	}

	std::vector<std::uint8_t> map_service::tile_flags_blob() const
	{
		namespace game = hb::shared::game;
		std::vector<hb::shared::net::map_tile_flags_cache_map> maps;
		for (const auto& [name, entry] : m_active)
		{
			static_cast<void>(name);
			hb::shared::net::map_tile_flags_cache_map listed;
			listed.map_id = static_cast<std::uint32_t>(entry.id);
			for (int y = 0; y < entry.data.height; ++y)
			{
				for (int x = 0; x < entry.data.width; ++x)
				{
					for (std::uint8_t id = static_cast<std::uint8_t>(game::tile_flag::no_damage); id <= game::tile_flag_id_max;
					     ++id)
					{
						if (game::has_tile_flag(entry.data, x, y, static_cast<game::tile_flag>(id)))
						{
							listed.rows.push_back({.x = static_cast<std::uint16_t>(x),
							                       .y = static_cast<std::uint16_t>(y),
							                       .flag_id = id});
						}
					}
				}
			}
			if (!listed.rows.empty())
			{
				maps.push_back(std::move(listed));
			}
		}
		std::ranges::sort(maps, {}, &hb::shared::net::map_tile_flags_cache_map::map_id);
		std::optional<std::vector<std::uint8_t>> blob = hb::shared::net::serialize_map_tile_flags_blob(maps);
		if (!blob.has_value())
		{
			log::error("map service: the map_tile_flags cache is over its caps ({} map(s)) - serving none", maps.size());
			blob = hb::shared::net::serialize_map_tile_flags_blob({});
		}
		return std::move(*blob);
	}

	std::size_t map_service::tile_flag_count(hb::shared::game::tile_flag flag) const
	{
		std::size_t count = 0;
		for (const auto& [name, entry] : m_active)
		{
			static_cast<void>(name);
			for (int y = 0; y < entry.data.height; ++y)
			{
				for (int x = 0; x < entry.data.width; ++x)
				{
					count += hb::shared::game::has_tile_flag(entry.data, x, y, flag) ? 1 : 0;
				}
			}
		}
		return count;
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

	std::string_view map_service::layout_name_of(std::int64_t map_id) const
	{
		const auto layout = m_layout_id_by_id.find(map_id);
		if (layout == m_layout_id_by_id.end())
		{
			return {};
		}
		const std::string* name = name_of(layout->second);
		return name == nullptr ? std::string_view{} : std::string_view(*name);
	}

	std::string map_service::layout_refusal(const std::unordered_map<std::int64_t, std::int64_t>& layouts,
	                                        const std::unordered_map<std::int64_t, std::string>& names)
	{
		for (const auto& [map_id, layout_id] : layouts)
		{
			const auto map_name = names.find(map_id);
			const std::string own = map_name == names.end() ? std::to_string(map_id) : map_name->second;
			if (!names.contains(layout_id))
			{
				return std::format("map '{}' names layout map id {}, which is not in hb_world maps", own, layout_id);
			}
			if (layout_id == map_id || layouts.contains(layout_id))
			{
				return std::format("map '{}' uses layout '{}', which itself uses a layout (no chains)", own,
				                   names.at(layout_id));
			}
		}
		return {};
	}

	void map_service::take_layout_tiles(loaded_map& entry, hb::shared::game::map_data tiles, const std::string& own_name)
	{
		entry.data = std::move(tiles);
		entry.data.internal_name = own_name;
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

	int map_service::max_level_of(std::int64_t map_id) const
	{
		const auto found = m_max_level_by_id.find(map_id);
		return found != m_max_level_by_id.end() ? found->second : 0;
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

	std::optional<std::uint32_t> map_service::place_herb_node(std::int64_t map_id, std::int64_t gameobject_id, int x,
	                                                          int y)
	{
		const gameobject_definition* definition = gameobject_of(gameobject_id);
		const loaded_map* entry = active_of(map_id);
		if (definition == nullptr || !definition->herb_id.has_value() || entry == nullptr ||
		    !footprint_tiles_free(map_id, *definition, x, y))
		{
			return std::nullopt;
		}
		const bool anchored = std::ranges::any_of(entry->runtime_objects, [x, y](const map_object_instance& object)
		                                          { return object.x == x && object.y == y; });
		if (anchored)
		{
			return std::nullopt;
		}
		return add_runtime_object(map_id, gameobject_id, x, y, hb::shared::game::herb_gather_range_tiles);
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

	bool map_service::self_test_tile_flags()
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr int side = 8;
		constexpr int padded_x = 2;
		constexpr int padded_y = 3;
		constexpr int farm_x = 6;
		constexpr int farm_y = 6;
		constexpr int second_pad_x = 5;
		constexpr int second_pad_y = 5;
		constexpr int far_off_map = 99;
		constexpr std::uint8_t unknown_flag_id = 77;
		constexpr std::int64_t first_map_id = 101;
		constexpr std::int64_t second_map_id = 102;
		constexpr std::size_t u16_bytes = 2;
		constexpr std::size_t u32_bytes = 4;

		game::map_data layout;
		layout.width = side;
		layout.height = side;
		layout.tile_id.assign(static_cast<std::size_t>(side * side), 0);
		layout.attributes.assign(static_cast<std::size_t>(side * side), game::map_flags::none);
		layout.attributes[layout.index(4, 3)] = game::map_flags::blocked;
		layout.attributes[layout.index(1, 6)] = game::map_flags::water;

		// 1. THE OBJECT PLANE: blocking and unblocking a footprint never touches the attribute byte (HB-0757).
		const std::vector<game::footprint_offset> wall = {{.dx = -1, .dy = 0}, {.dx = 0, .dy = 0}, {.dx = 1, .dy = 0}};
		game::map_data walled = layout;
		const std::vector<std::uint8_t> attributes_before = walled.attributes;
		static_cast<void>(game::apply_object_footprint(walled, 4, 3, wall));
		check(walled.attributes == attributes_before && walled.is_object_blocked(3, 3) && walled.is_object_blocked(4, 3) &&
		          walled.is_object_blocked(5, 3) && !walled.is_object_blocked(2, 3) && walled.is_blocked(5, 3),
		      "tile flags: an applied footprint counts into its own plane and leaves the attribute byte as it was");
		static_cast<void>(game::remove_object_footprint(walled, 4, 3, wall));
		check(walled.attributes == attributes_before && !walled.is_object_blocked(3, 3) && !walled.is_object_blocked(5, 3) &&
		          !walled.is_blocked(5, 3) && walled.is_blocked(4, 3) && walled.is_water(1, 6),
		      "tile flags: removing it leaves the attribute byte as it was, terrain blocking and water intact");

		// 2. A NO-DAMAGE ROW STOPS DAMAGE ON ITS TILE AND NOWHERE ELSE; two maps on one layout flag independently.
		loaded_map first;
		first.id = first_map_id;
		first.data = layout;
		loaded_map second;
		second.id = second_map_id;
		second.data = layout;
		check(!game::is_no_damage_tile(first.data, padded_x, padded_y) && first.data.tile_flag_bits.empty(),
		      "tile flags: a fresh map has no flag plane and no no-damage tile");
		const std::vector<net::map_tile_flag_cache_row> first_rows = {
			{.x = padded_x, .y = padded_y, .flag_id = static_cast<std::uint8_t>(game::tile_flag::no_damage)},
			{.x = farm_x, .y = farm_y, .flag_id = static_cast<std::uint8_t>(game::tile_flag::farm)},
			{.x = far_off_map, .y = far_off_map, .flag_id = static_cast<std::uint8_t>(game::tile_flag::no_damage)},
			{.x = 1, .y = 1, .flag_id = unknown_flag_id}};
		const tile_flag_totals first_totals = apply_tile_flag_rows(first, "first", first_rows);
		check(first_totals.applied == 2 && first_totals.off_map == 1 && first_totals.unknown_flag == 1,
		      "tile flags: rows apply; one off the map and one naming an unknown flag are skipped and counted");
		bool only_the_pad = true;
		for (int y = 0; y < side; ++y)
		{
			for (int x = 0; x < side; ++x)
			{
				only_the_pad = only_the_pad && (game::is_no_damage_tile(first.data, x, y) == (x == padded_x && y == padded_y));
			}
		}
		check(only_the_pad && game::has_tile_flag(first.data, farm_x, farm_y, game::tile_flag::farm) &&
		          !game::is_no_damage_tile(first.data, farm_x, farm_y) &&
		          !game::has_tile_flag(first.data, padded_x, padded_y, game::tile_flag::farm) &&
		          !game::is_no_damage_tile(first.data, -1, padded_y) && !game::is_no_damage_tile(first.data, side, padded_y),
		      "tile flags: no-damage reads true on its tile alone (farm is a separate flag; out of bounds is not one)");
		check(second.data.tile_flag_bits.empty() && !game::is_no_damage_tile(second.data, padded_x, padded_y) &&
		          !game::has_tile_flag(second.data, farm_x, farm_y, game::tile_flag::farm),
		      "tile flags: a second map on the same layout is untouched by the first one's rows");
		const std::vector<net::map_tile_flag_cache_row> second_rows = {
			{.x = second_pad_x, .y = second_pad_y, .flag_id = static_cast<std::uint8_t>(game::tile_flag::no_damage)}};
		static_cast<void>(apply_tile_flag_rows(second, "second", second_rows));
		check(game::is_no_damage_tile(second.data, second_pad_x, second_pad_y) &&
		          !game::is_no_damage_tile(first.data, second_pad_x, second_pad_y) &&
		          game::is_no_damage_tile(first.data, padded_x, padded_y) &&
		          !game::is_no_damage_tile(second.data, padded_x, padded_y) && first.data.attributes == layout.attributes &&
		          second.data.attributes == layout.attributes,
		      "tile flags: two maps sharing a layout flag independently, and the attribute planes stay the layout's");
		game::clear_tile_flag(first.data, padded_x, padded_y, game::tile_flag::no_damage);
		check(!game::is_no_damage_tile(first.data, padded_x, padded_y) &&
		          game::has_tile_flag(first.data, farm_x, farm_y, game::tile_flag::farm),
		      "tile flags: clearing no-damage leaves the farm flag");
		game::set_tile_flag(first.data, padded_x, padded_y, game::tile_flag::no_damage);

		// 3. THE CACHE: built from the applied planes, maps by id, rows by (y, x); the codec's caps and bad bodies.
		map_service service;
		service.m_active.emplace("first", std::move(first));
		service.m_active.emplace("second", std::move(second));
		const std::vector<std::uint8_t> blob = service.tile_flags_blob();
		const std::optional<std::vector<net::map_tile_flags_cache_map>> parsed = net::parse_map_tile_flags_blob(blob);
		const std::size_t row_bytes = net::map_tile_flag_row_size;
		const std::size_t expected_bytes =
			u16_bytes + (u32_bytes + u16_bytes + 2 * row_bytes) + (u32_bytes + u16_bytes + row_bytes);
		check(blob.size() == expected_bytes && parsed.has_value() && parsed->size() == 2 &&
		          (*parsed)[0].map_id == first_map_id && (*parsed)[0].rows.size() == 2 &&
		          (*parsed)[0].rows[0] ==
		              net::map_tile_flag_cache_row{.x = padded_x, .y = padded_y,
		                                           .flag_id = static_cast<std::uint8_t>(game::tile_flag::no_damage)} &&
		          (*parsed)[0].rows[1] ==
		              net::map_tile_flag_cache_row{.x = farm_x, .y = farm_y,
		                                           .flag_id = static_cast<std::uint8_t>(game::tile_flag::farm)} &&
		          (*parsed)[1].map_id == second_map_id && (*parsed)[1].rows.size() == 1 &&
		          net::serialize_map_tile_flags_blob(*parsed) == blob,
		      "tile flags: the map_tile_flags blob is built from the applied planes and round-trips byte for byte");
		check(static_cast<std::uint16_t>(net::cache_resource::map_tile_flags) == 29 &&
		          !net::is_localized_cache_resource(net::cache_resource::map_tile_flags),
		      "tile flags: cache resource 29, a structure resource");
		const std::vector<std::uint8_t> short_body(blob.begin(), blob.end() - 1);
		std::vector<std::uint8_t> trailing_body = blob;
		trailing_body.push_back(0);
		const std::vector<std::uint8_t> overlong_count = {1, 0, 0, 0, 0, 0, 0xff, 0xff};
		const std::vector<std::uint8_t> zero_flag = {1, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0};
		const std::optional<std::vector<net::map_tile_flags_cache_map>> none_listed =
			net::parse_map_tile_flags_blob(net::serialize_map_tile_flags_blob({}).value_or(std::vector<std::uint8_t>{}));
		check(!net::parse_map_tile_flags_blob(short_body).has_value() &&
		          !net::parse_map_tile_flags_blob(trailing_body).has_value() &&
		          !net::parse_map_tile_flags_blob({}).has_value() &&
		          !net::parse_map_tile_flags_blob(overlong_count).has_value() &&
		          !net::parse_map_tile_flags_blob(zero_flag).has_value() && none_listed.has_value() && none_listed->empty(),
		      "tile flags: a short body, trailing bytes, an empty body, a row count past the body and a zero flag id all "
		      "parse as nothing; zero maps is a valid blob");

		std::vector<net::map_tile_flags_cache_map> too_many_maps(net::max_map_tile_flag_maps + 1);
		for (net::map_tile_flags_cache_map& map : too_many_maps)
		{
			map.map_id = 1;
		}
		net::map_tile_flags_cache_map crowded;
		crowded.map_id = 1;
		crowded.rows.assign(net::max_map_tile_flags_per_map + 1, {.x = 0, .y = 0, .flag_id = 1});
		std::vector<net::map_tile_flags_cache_map> over_blob_size;
		for (std::size_t i = 0; i * net::max_map_tile_flags_per_map * net::map_tile_flag_row_size <= net::max_cache_blob_size;
		     ++i)
		{
			net::map_tile_flags_cache_map full;
			full.map_id = static_cast<std::uint32_t>(i + 1);
			full.rows.assign(net::max_map_tile_flags_per_map, {.x = 0, .y = 0, .flag_id = 1});
			over_blob_size.push_back(std::move(full));
		}
		net::map_tile_flags_cache_map zeroed;
		zeroed.map_id = 1;
		zeroed.rows.push_back({.x = 0, .y = 0, .flag_id = 0});
		check(!net::serialize_map_tile_flags_blob(too_many_maps).has_value() &&
		          !net::serialize_map_tile_flags_blob({crowded}).has_value() &&
		          !net::serialize_map_tile_flags_blob(over_blob_size).has_value() &&
		          !net::serialize_map_tile_flags_blob({zeroed}).has_value(),
		      "tile flags: the serializer refuses more than 65535 maps, 65535 rows on a map, a blob over 1 MiB, and a zero flag id");

		// 4. THE FILE: version 3 only, and nothing but blocked/water in the attribute plane (HB-0757). A synthetic 2x2
		// map, uncompressed: header, three-field section table, then the two planes.
		constexpr std::uint16_t synthetic_side = 2;
		constexpr std::size_t synthetic_tiles = synthetic_side * synthetic_side;
		constexpr std::uint16_t old_version = 2;
		constexpr std::uint8_t stray_farm_bit = 0x02;
		constexpr std::size_t stray_tile_x = 1;
		constexpr std::size_t stray_tile_y = 1;
		constexpr std::uint16_t synthetic_section_count = 2;
		const auto synthetic_map = [&](std::uint16_t version, std::uint8_t stray_bits)
		{
			std::vector<std::uint8_t> bytes;
			const auto put = [&bytes](std::uint64_t value, std::size_t width)
			{
				for (std::size_t k = 0; k < width; ++k)
				{
					bytes.push_back(static_cast<std::uint8_t>(value >> (k * hb::shared::units::bits_per_byte)));
				}
			};
			bytes.insert(bytes.end(), game::map_magic.begin(), game::map_magic.end());
			put(version, sizeof(std::uint16_t));
			put(0, sizeof(std::uint16_t)); // flags
			std::string name = "synthetic";
			name.resize(game::map_internal_name_size, '\0');
			bytes.insert(bytes.end(), name.begin(), name.end());
			put(synthetic_side, sizeof(std::uint16_t));
			put(synthetic_side, sizeof(std::uint16_t));
			put(0, sizeof(std::uint64_t)); // content hash: not checked by the parser
			put(synthetic_section_count, sizeof(std::uint16_t));
			const std::size_t tile_id_bytes = synthetic_tiles * sizeof(std::uint16_t);
			const std::size_t data_start = bytes.size() + synthetic_section_count * game::map_section_entry_size;
			const auto put_entry = [&](game::map_section::id id, std::size_t offset, std::size_t size)
			{
				put(id, sizeof(std::uint16_t));
				put(game::map_section_flags::none, sizeof(std::uint16_t));
				put(offset, sizeof(std::uint32_t));
				put(size, sizeof(std::uint32_t));
				put(size, sizeof(std::uint32_t));
			};
			put_entry(game::map_section::tile_id, data_start, tile_id_bytes);
			put_entry(game::map_section::attributes, data_start + tile_id_bytes, synthetic_tiles);
			bytes.insert(bytes.end(), tile_id_bytes, 0);
			std::vector<std::uint8_t> attributes(synthetic_tiles, game::map_flags::none);
			attributes[0] = game::map_flags::blocked;
			attributes[stray_tile_y * synthetic_side + stray_tile_x] = stray_bits;
			bytes.insert(bytes.end(), attributes.begin(), attributes.end());
			return bytes;
		};
		const auto parse_error = [](const std::vector<std::uint8_t>& bytes)
		{
			try
			{
				static_cast<void>(game::parse_map(bytes, "synthetic.map"));
			}
			catch (const std::runtime_error& error)
			{
				return std::string(error.what());
			}
			return std::string();
		};
		const std::string good_error = parse_error(synthetic_map(game::map_format_version, game::map_flags::water));
		const std::string old_error = parse_error(synthetic_map(old_version, game::map_flags::water));
		const std::string stray_error = parse_error(synthetic_map(game::map_format_version, stray_farm_bit));
		const std::string stray_tile = std::format("({},{})", stray_tile_x, stray_tile_y);
		check(good_error.empty() && old_error.find("synthetic.map") != std::string::npos &&
		          old_error.find("version 2") != std::string::npos,
		      "map file: a version 3 file parses; a version 2 file is refused, naming the map and its version");
		check(stray_error.find("synthetic.map") != std::string::npos && stray_error.find(stray_tile) != std::string::npos,
		      "map file: a version 3 file with a stray attribute bit is refused, naming the map and the first bad tile");
		return check.ok();
	}

	bool map_service::self_test_shared_layouts()
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr int side = 6;
		constexpr std::uint16_t marker_tile = 7;
		constexpr std::int64_t first_id = 11;
		constexpr std::int64_t second_id = 12;
		constexpr std::int64_t layout_id = 13;
		constexpr std::int64_t unknown_id = 99;
		const std::string first_name = "selftest_a";
		const std::string second_name = "selftest_b";

		// One layout read once, handed to two maps as two separate copies (as the loader does per map).
		game::map_data layout;
		layout.internal_name = "selftest_layout";
		layout.width = side;
		layout.height = side;
		layout.tile_id.assign(static_cast<std::size_t>(side * side), marker_tile);
		layout.attributes.assign(static_cast<std::size_t>(side * side), game::map_flags::none);
		layout.content_hash = game::compute_map_content_hash(layout.tile_id, layout.attributes);

		loaded_map first;
		loaded_map second;
		take_layout_tiles(first, layout, first_name);
		take_layout_tiles(second, layout, second_name);
		first.id = first_id;
		second.id = second_id;
		first.teleports.push_back({.x = 1, .y = 1, .dest_map_id = second_id});
		second.teleports.push_back({.x = 4, .y = 4, .dest_map_id = first_id});
		first.data.attributes[first.data.index(2, 2)] |= game::map_flags::blocked;

		check(first.data.tile_id == second.data.tile_id && first.data.width == second.data.width &&
		          first.data.height == second.data.height && first.data.content_hash == second.data.content_hash &&
		          first.data.tile_id == layout.tile_id,
		      "map layouts: two maps sharing one layout hold identical tiles");
		check(first.id != second.id && first.data.internal_name == first_name && second.data.internal_name == second_name &&
		          first.teleports[0].x != second.teleports[0].x && first.teleports[0].dest_map_id == second_id &&
		          second.teleports[0].dest_map_id == first_id,
		      "map layouts: the two maps keep separate ids, names and teleports");
		check(first.data.is_blocked(2, 2) && !second.data.is_blocked(2, 2),
		      "map layouts: each map owns its copy, so one map's runtime flags never reach the other");

		std::unordered_map<std::int64_t, std::string> names = {
			{first_id, first_name}, {second_id, second_name}, {layout_id, "selftest_layout"}};
		check(layout_refusal({{first_id, layout_id}, {second_id, layout_id}}, names).empty(),
		      "map layouts: two maps pointing at one layout map are sound");
		check(layout_refusal({{first_id, unknown_id}}, names).find("not in hb_world") != std::string::npos,
		      "map layouts: a layout id the catalog lacks is refused");
		check(layout_refusal({{first_id, layout_id}, {layout_id, second_id}}, names).find("no chains") != std::string::npos,
		      "map layouts: a layout map that itself has a layout is refused");
		check(layout_refusal({{first_id, first_id}}, names).find("no chains") != std::string::npos,
		      "map layouts: a map naming itself as its layout is refused");
		return check.ok();
	}

	bool map_service::self_test_layouts_applied() const
	{
		hb::shared::util::self_test_checks check;
		int shared_count = 0;
		for (const auto& [map_id, layout_id] : m_layout_id_by_id)
		{
			const loaded_map* entry = active_of(map_id);
			const loaded_map* layout = active_of(layout_id);
			if (entry == nullptr || layout == nullptr)
			{
				continue; // an inactive pair is not loaded; the boot already checked its file
			}
			++shared_count;
			check(entry->id != layout->id && entry->data.width == layout->data.width &&
			          entry->data.height == layout->data.height && entry->data.tile_id == layout->data.tile_id &&
			          entry->data.content_hash == layout->data.content_hash,
			      std::format("map layouts: '{}' holds the tiles of its layout '{}'", label_of(map_id), label_of(layout_id)));
		}
		if (shared_count == 0)
		{
			log::warning("map layouts self-test: no loaded map has a layout (maps.layout_map_id unset?) - SKIPPED");
		}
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
			!served.supply_structure(net::cache_resource::object_footprints, applied_footprints).empty();
		const bool interactions_supplied =
			!served.supply_structure(net::cache_resource::gameobject_interactions, applied_interactions).empty();
		const net::cache_sync_response answered = served.handle(request);
		check(footprints_supplied && interactions_supplied && answered.resources.size() == owned.size() &&
		          answered.resources[0].changed && answered.resources[0].bytes == applied_footprints &&
		          answered.resources[1].changed && answered.resources[1].bytes == applied_interactions &&
		          served.supply_structure(net::cache_resource::object_footprints, applied_footprints).empty(),
		      "object footprints: a supplied resource is served as given, and supplying the same bytes again moves nothing");
		return check.ok();
	}

	void map_service::self_test_set_max_level(std::int64_t map_id, int max_level)
	{
		if (max_level > 0)
		{
			m_max_level_by_id[map_id] = max_level;
		}
		else
		{
			m_max_level_by_id.erase(map_id);
		}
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
			if (on)
			{
				game::set_tile_flag(loaded.data, x, y, game::tile_flag::no_damage);
			}
			else
			{
				game::clear_tile_flag(loaded.data, x, y, game::tile_flag::no_damage);
			}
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
