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
	// by it), the single stable store id into objects.pak (display_id - what the gameobjects table calls
	// object_id), and the tile.
	struct map_object_instance
	{
		std::uint32_t object_id = 0;
		std::uint16_t display_id = 0;
		int x = 0;
		int y = 0;
	};

	// A teleport tile: stepping onto (x, y) on this map warps the player to dest_map at (dest_x, dest_y).
	// dest_x/dest_y of -1 means "use the destination map's initial spawn point" (the spawn sentinel,
	// resolved at warp time). Per-teleport requirements are a future addition (extra fields/columns).
	struct map_teleport
	{
		int x = 0;
		int y = 0;
		std::string dest_map;
		int dest_x = 0;
		int dest_y = 0;
	};

	// Loads the active maps the world server admits players to, and answers spawn queries.
	// "Active" = registered in world.db's maps table with active = 1; every active map must
	// have a compiled .map in the maps directory (a registered-active map with no file is a
	// configuration error). Each map's initial spawn points come from world.db. This is the
	// world server's authority for "is this a valid place to enter the world".
	class map_service
	{
	public:
		// Scans the maps directory, then loads every active map from the world.db registry
		// (with its initial spawn points). Returns false (logged) on a configuration error
		// such as an active map with no .map file, or a duplicate map name in the files.
		[[nodiscard]] bool load(const std::filesystem::path& maps_dir, hb::shared::db::database& world);

		[[nodiscard]] bool is_active(std::string_view map_name) const;

		// Resolves a stored character position into a concrete, validated spawn:
		//   - the map must be active and loaded,
		//   - sentinel x/y (position_use_initial_point) resolve to the map's first initial point,
		//   - the resulting tile must be in-bounds and not blocked.
		// Returns nullopt (with a logged reason) when the position is invalid.
		[[nodiscard]] std::optional<spawn_point> resolve_spawn(std::string_view map_name, int x, int y,
		                                                       int direction) const;

		[[nodiscard]] const hb::shared::game::map_data* map_of(std::string_view map_name) const;

		// Every stored initial spawn point of a loaded map, in point_index order (empty if the map is not
		// active/loaded). The world server uses this to pick a RANDOM spawn (the debug recall), rolling the index
		// with its own rng - map_service has no rng and its readers are const.
		[[nodiscard]] std::vector<spawn_point> spawn_points_of(std::string_view map_name) const;

		// Whether combat damage is permitted anywhere on this map (world.db maps.damage_allowed). Buildings /
		// safe towns set it false; the wilderness and dungeons leave it true. An unknown/unloaded map reports
		// true (no special restriction). Per-tile no-damage pads are a separate check (map_data::is_nodamage).
		[[nodiscard]] bool damage_allowed(std::string_view map_name) const;

		// Appends every object on map_name within Chebyshev `radius` tiles of (cx, cy) to `out` - the world
		// server's per-player object AOI query. A linear scan over the map's objects for now; a spatial
		// bucket index is the documented optimization once object counts demand it.
		void objects_in_interest(std::string_view map_name, int cx, int cy, int radius,
		                         std::vector<map_object_instance>& out) const;

		// The teleport tile at (x, y) on map_name, or nullopt if that tile is not a teleport (or the map is
		// not active). The world server calls this on every accepted step to detect a teleport.
		[[nodiscard]] std::optional<map_teleport> teleport_at(std::string_view map_name, int x, int y) const;

		// The DISTINCT destination maps this map's teleports lead to, EXCLUDING the map itself (a teleport
		// whose dest == the source is an intra-map warp, not an exit). Empty if the map is unknown or has no
		// teleports. Used to classify buildings for weather inheritance: exactly one distinct dest == a single
		// door out (a building), whose dest is its outdoor reference map.
		[[nodiscard]] std::vector<std::string> dest_maps_of(std::string_view map_name) const;

		// Appends every teleport tile on map_name within Chebyshev `radius` tiles of (cx, cy) to `out` - the
		// per-player teleport-tile AOI query (the client renders these, e.g. a debug tint). Linear scan, like
		// objects_in_interest; teleport tiles are few per map.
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
		struct loaded_map
		{
			hb::shared::game::map_data data;
			std::vector<spawn_point> initial_points;  // ordered by point_index
			std::vector<map_object_instance> objects; // static objects on this map (streamed to clients in AOI)
			std::vector<map_teleport> teleports;      // teleport tiles on this map (server-authoritative warps)
			bool damage_allowed = true;               // world.db maps.damage_allowed (false = safe zone/building)
		};

		// Loads a map's static objects from the world.db gameobjects table: each row's object_id is the
		// single stable store id (streamed verbatim as the display_id), with x_pos/y_pos the tile. Assigns
		// each a server instance id and appends to entry.objects. A map with no rows simply has no objects.
		void load_map_objects(loaded_map& entry, const std::string& name, hb::shared::db::database& world);

		// Loads a map's teleport tiles from the world.db map_teleports table (source_map = name) into
		// entry.teleports. A map with no rows simply has no teleports.
		void load_map_teleports(loaded_map& entry, const std::string& name, hb::shared::db::database& world);

		std::map<std::string, loaded_map, std::less<>> m_active;
		std::uint32_t m_next_object_id = map_object_id_base;
	};

} // namespace hb::server
