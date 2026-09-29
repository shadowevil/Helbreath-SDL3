#pragma once

#include "shared/db/database.h"
#include "shared/game/map_file.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hb::server
{

	// A concrete, validated spawn location on a loaded map.
	struct spawn_point
	{
		int x = 0;
		int y = 0;
		int direction = 0;
	};

	// Server instance ids for static map objects start high so they never collide with entity object ids
	// (players/npcs, which count up from 1); the client keys both streams by the same uint32.
	inline constexpr std::uint32_t map_object_id_base = 0x40000000;

	// A static map object placed on a tile: a server instance id (the client keys its streamed-object map
	// by it), the stable store id into objects.pak (display_id), and the tile.
	struct map_object_instance
	{
		std::uint32_t object_id = 0;
		std::uint16_t display_id = 0;
		int x = 0;
		int y = 0;
	};

	// A teleport tile: stepping onto (x, y) warps the player to dest_map at (dest_x, dest_y); -1/-1 means
	// the destination's initial spawn point.
	struct map_teleport
	{
		int x = 0;
		int y = 0;
		std::string dest_map;
		int dest_x = 0;
		int dest_y = 0;
	};

	// Loads the active maps (world.db maps table, active = 1, each needing a compiled .map file) and answers
	// spawn queries - the world server's authority for "is this a valid place to enter the world".
	class map_service
	{
	public:
		// Returns false (logged) on a configuration error: an active map with no .map file, or a duplicate
		// map name in the files.
		[[nodiscard]] bool load(const std::filesystem::path& maps_dir, hb::shared::db::database& world);

		[[nodiscard]] bool is_active(std::string_view map_name) const;

		// Resolves a stored position into a validated spawn (map active/loaded, sentinel x/y resolved to the
		// map's first initial point, tile in-bounds and not blocked). nullopt (logged) when invalid.
		[[nodiscard]] std::optional<spawn_point> resolve_spawn(std::string_view map_name, int x, int y,
		                                                       int direction) const;

		[[nodiscard]] const hb::shared::game::map_data* map_of(std::string_view map_name) const;

		// Every stored initial spawn point, in point_index order. The world server rolls a random index itself
		// (the debug recall) - map_service has no rng and its readers are const.
		[[nodiscard]] std::vector<spawn_point> spawn_points_of(std::string_view map_name) const;

		// Whether combat damage is permitted anywhere on this map; an unknown/unloaded map reports true.
		// Per-tile no-damage pads are a separate check (map_data::is_nodamage).
		[[nodiscard]] bool damage_allowed(std::string_view map_name) const;

		// The world server's per-player object AOI query. Linear scan for now; a spatial bucket index is the
		// documented optimization once object counts demand it.
		void objects_in_interest(std::string_view map_name, int cx, int cy, int radius,
		                         std::vector<map_object_instance>& out) const;

		// The teleport tile at (x, y) on map_name, or nullopt if that tile is not a teleport (or the map is
		// not active). The world server calls this on every accepted step to detect a teleport.
		[[nodiscard]] std::optional<map_teleport> teleport_at(std::string_view map_name, int x, int y) const;

		// The distinct destination maps this map's teleports lead to, excluding the map itself. Used to
		// classify buildings for weather inheritance: exactly one distinct dest is a single door out.
		[[nodiscard]] std::vector<std::string> dest_maps_of(std::string_view map_name) const;

		// The per-player teleport-tile AOI query (the client renders these, e.g. a debug tint).
		void teleports_in_interest(std::string_view map_name, int cx, int cy, int radius,
		                           std::vector<map_teleport>& out) const;

		[[nodiscard]] std::size_t active_count() const { return m_active.size(); }

		// The internal names of every loaded map - the per-map sky simulation seeds one state each.
		[[nodiscard]] std::vector<std::string> map_names() const
		{
			std::vector<std::string> names;
			names.reserve(m_active.size());
			for (const auto& [name, entry] : m_active)
			{
				names.push_back(name);
			}
			return names;
		}

	private:
		// One map_spawn_points row with its point_index, sorted by index at load.
		struct ordered_point
		{
			int index = 0;
			spawn_point point;
		};

		struct loaded_map
		{
			hb::shared::game::map_data data;
			std::vector<spawn_point> initial_points;  // ordered by point_index
			std::vector<map_object_instance> objects; // static objects on this map (streamed to clients in AOI)
			std::vector<map_teleport> teleports;      // teleport tiles on this map (server-authoritative warps)
			bool damage_allowed = true;               // world.db maps.damage_allowed (false = safe zone/building)
		};

		// world.db gameobjects.object_id is streamed verbatim as display_id; assigns each a server instance id.
		void load_map_objects(loaded_map& entry, const std::string& name, hb::shared::db::database& world);

		void load_map_teleports(loaded_map& entry, const std::string& name, hb::shared::db::database& world);

		// Chebyshev AOI scan shared by objects and teleports, since both carry their own x/y tile.
		template <class container>
		static void within_radius(const container& entries, int cx, int cy, int radius,
		                          std::vector<typename container::value_type>& out);

		static int as_int(const hb::shared::db::value& column);

		std::map<std::string, loaded_map, std::less<>> m_active;
		std::uint32_t m_next_object_id = map_object_id_base;
	};

} // namespace hb::server
