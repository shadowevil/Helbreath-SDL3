#pragma once

#include "shared/db/database.h"
#include "shared/game/map_file.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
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

	// One world.db maps row's identity: the integer key the databases store, and the internal name the runtime
	// is keyed by. Ids are converted to names only at load and save, so no tick pays for a lookup.
	struct map_identity
	{
		std::int64_t id = 0;
		std::string name;
	};

	// A teleport tile: stepping onto (x, y) warps the player to dest_map at (dest_x, dest_y); -1/-1 means
	// the destination's initial spawn point. dest_map is resolved from map_teleports.dest_map_id at load.
	struct map_teleport
	{
		int x = 0;
		int y = 0;
		std::string dest_map;
		int dest_x = 0;
		int dest_y = 0;
	};

	// Loads the active maps (world.db maps table, active = 1, each needing a compiled .map file) and answers
	// spawn queries - the world server's authority for "is this a valid place to enter the world". It also
	// holds the id <-> name catalog of EVERY maps row, active or not, which every map_id column resolves through.
	class map_service
	{
	public:
		// Returns false (logged) on a configuration error: an active map with no .map file, or a duplicate
		// map name in the files.
		[[nodiscard]] bool load(const std::filesystem::path& maps_dir, hb::shared::db::database& world);

		// The catalog, both directions, over every maps row (an inactive map still resolves, so a stored
		// reference to one is refused later by resolve_spawn rather than lost here). nullopt / nullptr when the
		// id or name is not in world.db.
		[[nodiscard]] std::optional<std::int64_t> id_of(std::string_view map_name) const;
		[[nodiscard]] const std::string* name_of(std::int64_t map_id) const;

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

		// The id and internal name of every loaded map - the per-map sky simulation seeds one state each.
		[[nodiscard]] std::vector<map_identity> loaded_maps() const;

	private:
		// One map_spawn_points row with its point_index, sorted by index at load.
		struct ordered_point
		{
			int index = 0;
			spawn_point point;
		};

		// The world data migration that stores map references as integer ids (the C1 reshape). Older content
		// names maps in columns the P1 model no longer has, so without it objects and teleports are not served.
		static constexpr std::string_view required_world_seed = "0003_seed_world_content";

		struct loaded_map
		{
			std::int64_t id = 0;                      // world.db maps.id
			hb::shared::game::map_data data;
			std::vector<spawn_point> initial_points;  // ordered by point_index
			std::vector<map_object_instance> objects; // static objects on this map (streamed to clients in AOI)
			std::vector<map_teleport> teleports;      // teleport tiles on this map (server-authoritative warps)
			bool damage_allowed = true;               // world.db maps.damage_allowed (false = safe zone/building)
		};

		// world.db gameobjects.object_id is streamed verbatim as display_id; assigns each a server instance id.
		void load_map_objects(loaded_map& entry, hb::shared::db::database& world);

		// Each dest_map_id resolves through the catalog; a teleport to an id world.db lacks is dropped (logged).
		void load_map_teleports(loaded_map& entry, const std::string& name, hb::shared::db::database& world);

		// Whether world.db has applied required_world_seed or a later data migration; logs the refusal by name.
		[[nodiscard]] static bool has_id_form_content(const hb::shared::db::database& world);

		// Chebyshev AOI scan shared by objects and teleports, since both carry their own x/y tile.
		template <class container>
		static void within_radius(const container& entries, int cx, int cy, int radius,
		                          std::vector<typename container::value_type>& out);

		static int as_int(const hb::shared::db::value& column);

		std::map<std::string, loaded_map, std::less<>> m_active;
		std::unordered_map<std::int64_t, std::string> m_name_by_id;  // every maps row
		std::map<std::string, std::int64_t, std::less<>> m_id_by_name; // every maps row
		std::uint32_t m_next_object_id = map_object_id_base;
	};

} // namespace hb::server
