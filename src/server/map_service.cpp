#include "map_service.h"

#include "shared/game/map_file.h"
#include "shared/game/map_repository.h"
#include "shared/game/pathfinding.h"
#include "shared/game/spawn.h"
#include "shared/util/log.h"

#include <algorithm>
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
		m_name_by_id.clear();
		m_id_by_name.clear();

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

		const bool serve_placements = has_id_form_content(world);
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

			if (serve_placements)
			{
				load_map_objects(entry, world);
				load_map_teleports(entry, name, world);
			}

			log::info("map service: active map '{}' loaded ({}x{}, {} spawn point(s), {} object(s), {} teleport(s))",
			          name, entry.data.width, entry.data.height, entry.initial_points.size(), entry.objects.size(),
			          entry.teleports.size());
			m_active.emplace(name, std::move(entry));
		}

		// A mismatch returned above, so every map that reached m_active verified.
		log::debug("map service: content hash verified for {} map(s)", m_active.size());
		log::info("map service: {} active map(s) of {} in the catalog", m_active.size(), m_name_by_id.size());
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

	bool map_service::is_active(std::string_view map_name) const
	{
		return m_active.find(map_name) != m_active.end();
	}

	const hb::shared::game::map_data* map_service::map_of(std::string_view map_name) const
	{
		const auto found = m_active.find(map_name);
		if (found == m_active.end())
			return nullptr;
		return &found->second.data;
	}

	bool map_service::damage_allowed(std::string_view map_name) const
	{
		const auto found = m_active.find(map_name);
		if (found == m_active.end())
			return true; // unknown map: no special restriction
		return found->second.damage_allowed;
	}

	std::optional<spawn_point> map_service::resolve_spawn(std::string_view map_name, int x, int y,
	                                                      int direction) const
	{
		const auto found = m_active.find(map_name);
		if (found == m_active.end())
		{
			log::warning("spawn rejected: map '{}' is not active/loaded", map_name);
			return std::nullopt;
		}
		const loaded_map& entry = found->second;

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

	std::vector<spawn_point> map_service::spawn_points_of(std::string_view map_name) const
	{
		const auto found = m_active.find(map_name);
		return found == m_active.end() ? std::vector<spawn_point>{} : found->second.initial_points;
	}

	void map_service::load_map_objects(loaded_map& entry, hb::shared::db::database& world)
	{
		// object_id is streamed verbatim as display_id; the original sprite band id + frame were resolved
		// away when the seed was built and never reach the server.
		const hb::shared::db::row_set rows =
			world.select_rows("gameobjects", {"object_id", "x_pos", "y_pos"}, {{"map_id", entry.id}});
		const hb::shared::db::column_index object_id_at = rows.column("object_id");
		const hb::shared::db::column_index x_at = rows.column("x_pos");
		const hb::shared::db::column_index y_at = rows.column("y_pos");
		entry.objects.reserve(rows.size());
		for (const hb::shared::db::row_set::row_view row : rows)
		{
			map_object_instance object;
			object.object_id = m_next_object_id++;
			object.display_id = static_cast<std::uint16_t>(as_int(row.cell(object_id_at)));
			object.x = as_int(row.cell(x_at));
			object.y = as_int(row.cell(y_at));
			entry.objects.push_back(object);
		}
	}

	void map_service::objects_in_interest(std::string_view map_name, int cx, int cy, int radius,
	                                      std::vector<map_object_instance>& out) const
	{
		const auto found = m_active.find(map_name);
		if (found == m_active.end())
		{
			return;
		}
		within_radius(found->second.objects, cx, cy, radius, out);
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
			const std::string* dest_name = name_of(dest_map_id);
			if (dest_name == nullptr)
			{
				// the FK makes this unreachable while hb_world holds its constraints; never warp into a guess
				log::warning("map service: teleport at ({},{}) on '{}' leads to map id {}, which hb_world lacks "
				             "(dropped)", teleport.x, teleport.y, name, dest_map_id);
				continue;
			}
			teleport.dest_map = *dest_name;
			teleport.dest_x = as_int(row.cell(dest_x_at));
			teleport.dest_y = as_int(row.cell(dest_y_at));
			entry.teleports.push_back(std::move(teleport));
		}
	}

	std::optional<map_teleport> map_service::teleport_at(std::string_view map_name, int x, int y) const
	{
		const auto found = m_active.find(map_name);
		if (found == m_active.end())
		{
			return std::nullopt;
		}
		for (const map_teleport& teleport : found->second.teleports)
		{
			if (teleport.x == x && teleport.y == y)
			{
				return teleport;
			}
		}
		return std::nullopt;
	}

	std::vector<std::string> map_service::dest_maps_of(std::string_view map_name) const
	{
		std::vector<std::string> dests;
		const auto found = m_active.find(map_name);
		if (found == m_active.end())
		{
			return dests;
		}
		for (const map_teleport& teleport : found->second.teleports)
		{
			// skip intra-map warps (dest == this map) - only exits to other maps count
			if (teleport.dest_map == found->first)
			{
				continue;
			}
			if (std::find(dests.begin(), dests.end(), teleport.dest_map) == dests.end())
			{
				dests.push_back(teleport.dest_map);
			}
		}
		return dests;
	}

	void map_service::teleports_in_interest(std::string_view map_name, int cx, int cy, int radius,
	                                        std::vector<map_teleport>& out) const
	{
		const auto found = m_active.find(map_name);
		if (found == m_active.end())
		{
			return;
		}
		within_radius(found->second.teleports, cx, cy, radius, out);
	}

} // namespace hb::server
