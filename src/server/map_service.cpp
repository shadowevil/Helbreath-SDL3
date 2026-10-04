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
		m_name_by_id.clear();
		m_id_by_name.clear();
		m_gameobjects.clear();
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
		load_gameobject_catalog(world);
		load_gameobject_interactions(world);
		if (!load_gameobject_footprints(world))
		{
			return false;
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

			log::info("map service: active map '{}' loaded ({}x{}, {} spawn point(s), {} object(s), {} teleport(s), "
			          "{} blocking object(s) over {} footprint tile(s))",
			          name, entry.data.width, entry.data.height, entry.initial_points.size(), entry.objects.size(),
			          entry.teleports.size(), footprints.blocking_placements, footprints.tiles);
			m_active.emplace(name, std::move(entry));
		}

		index_map_objects();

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

	void map_service::load_gameobject_catalog(hb::shared::db::database& world)
	{
		const hb::shared::db::row_set rows =
			world.select_rows("gameobjects", {"id", "display_id", "category"}, {});
		const hb::shared::db::column_index id_at = rows.column("id");
		const hb::shared::db::column_index display_id_at = rows.column("display_id");
		const hb::shared::db::column_index category_at = rows.column("category");
		m_gameobjects.reserve(rows.size());
		for (const hb::shared::db::row_set::row_view row : rows)
		{
			const std::int64_t gameobject_id = row.int64(id_at);
			const std::int64_t display_id = row.int64(display_id_at);
			const std::int64_t category = row.int64(category_at);
			// object_appeared carries the catalog id as a u32, so a wider one could not reach a client intact
			if (!hb::shared::game::is_valid_gameobject_display_id(display_id) ||
			    !hb::shared::game::is_valid_gameobject_category(category) || gameobject_id < 1 ||
			    gameobject_id > std::numeric_limits<std::uint32_t>::max())
			{
				log::error("map service: gameobjects id {} has display_id {} and category {}, outside the table's "
				           "or the wire's ranges (left out of the catalog)", gameobject_id, display_id, category);
				continue;
			}
			gameobject_definition definition;
			definition.display_id = static_cast<std::uint16_t>(display_id);
			definition.category = static_cast<hb::shared::game::gameobject_category>(category);
			m_gameobjects.emplace(gameobject_id, definition);
		}
		log::info("map service: {} gameobject type(s) in the catalog", m_gameobjects.size());
	}

	void map_service::load_gameobject_interactions(hb::shared::db::database& world)
	{
		load_gameobject_use_rules(world);
		load_gameobject_dialogs(world);
		std::size_t inert = 0;
		for (const auto& [gameobject_id, definition] : m_gameobjects)
		{
			if (definition.use_rule.has_value() && !definition.interactive())
			{
				log::warning("map service: gameobject id {} has use rules but no action row (inert)", gameobject_id);
				++inert;
			}
		}
		log::info("map service: {} interactive gameobject type(s), {} with inert use rules",
		          interactive_gameobject_count(), inert);
	}

	void map_service::load_gameobject_use_rules(hb::shared::db::database& world)
	{
		namespace game = hb::shared::game;
		using columns = hb::shared::net::gameobject_use_rule_columns;
		const hb::shared::db::row_set rows =
			world.select_rows("gameobject_use_rules", hb::shared::net::column_list(columns::names), {});
		for (const hb::shared::db::row_set::row_view row : rows)
		{
			const std::int64_t gameobject_id = hb::shared::db::cell_int(row, columns::gameobject_id);
			const std::int64_t use_range = hb::shared::db::cell_int(row, columns::use_range);
			const std::int64_t cooldown_seconds = hb::shared::db::cell_int(row, columns::cooldown_seconds);
			const std::int64_t min_level = hb::shared::db::cell_int(row, columns::min_level);
			const auto found = m_gameobjects.find(gameobject_id);
			// the key and the CHECKs make every refusal below unreachable; never serve a guessed rule
			if (found == m_gameobjects.end() || !game::is_valid_gameobject_use_range(use_range) ||
			    cooldown_seconds < 0 || cooldown_seconds > std::numeric_limits<int>::max() || min_level < 1 ||
			    min_level > std::numeric_limits<int>::max())
			{
				log::error("map service: gameobject_use_rules row for id {} (range {}, cooldown {}, min level {}) is "
				           "outside the catalog or the table's ranges (left out)",
				           gameobject_id, use_range, cooldown_seconds, min_level);
				continue;
			}
			gameobject_use_rule rule;
			rule.use_range = static_cast<int>(use_range);
			rule.cooldown_seconds = static_cast<int>(cooldown_seconds);
			rule.min_level = static_cast<int>(min_level);
			if (!row.is_null(columns::faction))
			{
				const std::int64_t faction = hb::shared::db::cell_int(row, columns::faction);
				if (!is_player_faction(faction))
				{
					log::error("map service: gameobject_use_rules row for id {} names faction {}, not a player faction "
					           "(left out)", gameobject_id, faction);
					continue;
				}
				rule.faction = static_cast<game::faction>(faction);
			}
			if (!row.is_null(columns::required_item_id))
			{
				rule.required_item_id = hb::shared::db::cell_int(row, columns::required_item_id);
			}
			found->second.use_rule = rule;
		}
	}

	void map_service::load_gameobject_dialogs(hb::shared::db::database& world)
	{
		namespace game = hb::shared::game;
		using columns = hb::shared::net::gameobject_dialog_columns;
		const hb::shared::db::row_set rows =
			world.select_rows("gameobject_dialog", hb::shared::net::column_list(columns::names), {});
		for (const hb::shared::db::row_set::row_view row : rows)
		{
			const std::int64_t gameobject_id = hb::shared::db::cell_int(row, columns::gameobject_id);
			const std::int64_t dialog_id = hb::shared::db::cell_int(row, columns::dialog_id);
			const auto found = m_gameobjects.find(gameobject_id);
			// the key into gameobject_use_rules and the CHECK make these unreachable
			if (found == m_gameobjects.end() || !found->second.use_rule.has_value() ||
			    !game::is_valid_gameobject_dialog_kind(dialog_id))
			{
				log::error("map service: gameobject_dialog row for id {} (dialog {}) has no use rules or an unknown "
				           "dialog kind (left out)", gameobject_id, dialog_id);
				continue;
			}
			found->second.dialog = static_cast<game::gameobject_dialog_kind>(dialog_id);
		}
	}

	bool map_service::load_gameobject_footprints(hb::shared::db::database& world)
	{
		namespace game = hb::shared::game;
		using columns = hb::shared::net::gameobject_footprint_columns;
		const hb::shared::db::row_set rows =
			world.select_rows("gameobject_footprints", hb::shared::net::column_list(columns::names), {});
		bool offsets_fit = true;
		for (const hb::shared::db::row_set::row_view row : rows)
		{
			const std::int64_t gameobject_id = hb::shared::db::cell_int(row, columns::gameobject_id);
			const std::int64_t dx = hb::shared::db::cell_int(row, columns::dx);
			const std::int64_t dy = hb::shared::db::cell_int(row, columns::dy);
			if (!game::is_valid_footprint_offset(dx) || !game::is_valid_footprint_offset(dy))
			{
				log::error("map service: gameobject_footprints row for id {} has offset ({},{}), outside the cache's i8 "
				           "range - refusing to load", gameobject_id, dx, dy);
				offsets_fit = false;
				continue;
			}
			const auto found = m_gameobjects.find(gameobject_id);
			if (found == m_gameobjects.end())
			{
				// the key makes this unreachable while hb_world holds its constraints
				log::error("map service: gameobject_footprints row ({},{}) names gameobject id {}, which the catalog "
				           "lacks (left out)", dx, dy, gameobject_id);
				continue;
			}
			found->second.footprint.push_back(
				game::footprint_offset{.dx = static_cast<std::int8_t>(dx), .dy = static_cast<std::int8_t>(dy)});
		}
		if (!offsets_fit)
		{
			return false;
		}

		std::size_t tiles = 0;
		for (auto& [gameobject_id, definition] : m_gameobjects)
		{
			std::ranges::sort(definition.footprint, game::footprint_offset_before);
			const auto [first_duplicate, end] = std::ranges::unique(definition.footprint);
			definition.footprint.erase(first_duplicate, end);
			tiles += definition.footprint.size();
		}
		if (tiles == 0)
		{
			log::warning("map service: gameobject_footprints is empty - no placed object blocks a tile (world data "
			             "migration {} not applied?)", required_footprint_data);
			return true;
		}
		log::info("map service: {} gameobject type(s) block {} footprint tile(s)", footprint_type_count(), tiles);
		return true;
	}

	std::size_t map_service::footprint_type_count() const
	{
		return static_cast<std::size_t>(std::ranges::count_if(
			m_gameobjects, [](const auto& entry) { return !entry.second.footprint.empty(); }));
	}

	map_service::footprint_totals map_service::apply_map_footprints(loaded_map& entry, const std::string& name) const
	{
		footprint_totals totals;
		for (const map_object_instance& object : entry.objects)
		{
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

	bool map_service::is_player_faction(std::int64_t stored)
	{
		namespace game = hb::shared::game;
		return stored == static_cast<std::int64_t>(game::faction::traveler) ||
		       stored == static_cast<std::int64_t>(game::faction::aresden) ||
		       stored == static_cast<std::int64_t>(game::faction::elvine);
	}

	std::size_t map_service::interactive_gameobject_count() const
	{
		return static_cast<std::size_t>(std::ranges::count_if(
			m_gameobjects, [](const auto& entry) { return entry.second.interactive(); }));
	}

	void map_service::index_map_objects()
	{
		for (const auto& [name, entry] : m_active)
		{
			for (const map_object_instance& object : entry.objects)
			{
				m_objects_by_id.emplace(object.object_id, object_ref{&name, &object});
			}
		}
	}

	const map_object_instance* map_service::object_on(std::string_view map_name, std::uint32_t object_id) const
	{
		const auto found = m_objects_by_id.find(object_id);
		if (found == m_objects_by_id.end() || *found->second.map_name != map_name)
		{
			return nullptr;
		}
		return found->second.object;
	}

	const gameobject_definition* map_service::gameobject_of(std::int64_t gameobject_id) const
	{
		const auto found = m_gameobjects.find(gameobject_id);
		if (found == m_gameobjects.end())
		{
			return nullptr;
		}
		return &found->second;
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

	void map_service::objects_streamed_to(std::string_view map_name, int cx, int cy,
	                                      std::vector<map_object_instance>& out) const
	{
		const auto found = m_active.find(map_name);
		if (found == m_active.end())
		{
			return;
		}
		for (const map_object_instance& object : found->second.objects)
		{
			if (hb::shared::game::chebyshev_distance(object.x, object.y, cx, cy) <= object.stream_radius_tiles)
			{
				out.push_back(object);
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

		// 2. THE CACHE BLOB: u16 count, then u32 id, u16 tile count, (i8 dx, i8 dy) per tile.
		const std::vector<net::object_footprint_cache_row> rows = {
			{.gameobject_id = tree_type, .tiles = {{.dx = -17, .dy = -2}, {.dx = 0, .dy = 0}, {.dx = 18, .dy = 1}}},
			{.gameobject_id = wide_type, .tiles = {{.dx = -128, .dy = 127}}}};
		const std::vector<std::uint8_t> blob = net::serialize_object_footprints_blob(rows);
		const std::vector<net::object_footprint_cache_row> parsed = net::parse_object_footprints_blob(blob);
		const std::size_t first_row_bytes = u32_bytes + u16_bytes + rows[0].tiles.size() * tile_bytes;
		const std::size_t expected_bytes = u16_bytes + first_row_bytes + u32_bytes + u16_bytes + tile_bytes;
		const std::vector<std::uint8_t> truncated(blob.begin(), blob.end() - 1);
		check(blob.size() == expected_bytes && parsed.size() == rows.size() &&
		          parsed[0].gameobject_id == tree_type && parsed[0].tiles == rows[0].tiles &&
		          parsed[1].gameobject_id == wide_type && parsed[1].tiles == rows[1].tiles &&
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
		service.m_gameobjects.emplace(catalog_type, walled);
		const auto placed_world = [&blank_map](int teleport_x, int spawn_x)
		{
			loaded_map entry;
			entry.data = blank_map();
			entry.objects.push_back({.object_id = map_object_id_base, .gameobject_id = catalog_type, .x = anchor,
			                         .y = anchor});
			entry.teleports.push_back({.x = teleport_x, .y = anchor, .dest_map = "selftest"});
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

		// 3. THE SERVED BLOB carries exactly the footprints the server applied.
		std::vector<std::int64_t> ids;
		for (const auto& [gameobject_id, definition] : m_gameobjects)
		{
			if (!definition.footprint.empty())
			{
				ids.push_back(gameobject_id);
			}
		}
		std::ranges::sort(ids);
		std::vector<net::object_footprint_cache_row> loaded_rows;
		for (const std::int64_t gameobject_id : ids)
		{
			loaded_rows.push_back({.gameobject_id = static_cast<std::uint32_t>(gameobject_id),
			                       .tiles = m_gameobjects.at(gameobject_id).footprint});
		}
		net::cache_service cache;
		const std::array owned = {net::cache_resource::object_footprints};
		const std::array<std::string, 1> locales = {std::string(net::cache_default_locale)};
		net::cache_sync_request request;
		request.locale = std::string(net::cache_default_locale);
		request.resources.push_back({.resource = static_cast<std::uint16_t>(net::cache_resource::object_footprints),
		                             .client_hash = 0});
		const bool cache_loaded = cache.load(world, owned, locales);
		const net::cache_sync_response response = cache.handle(request);
		check(cache_loaded && response.resources.size() == 1 && response.resources[0].changed &&
		          response.resources[0].bytes == net::serialize_object_footprints_blob(loaded_rows),
		      "object footprints: served cache resource 7 is byte-identical to the footprints the server applied");
		return check.ok();
	}
#endif

} // namespace hb::server
