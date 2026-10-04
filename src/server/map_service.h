#pragma once

#include "shared/db/database.h"
#include "shared/game/entity.h"
#include "shared/game/gameobject.h"
#include "shared/game/map_file.h"
#include "shared/game/object_footprint.h"
#include "shared/util/claude_testing.h"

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

	// One hb_world gameobject_use_rules row (HB-0326): the gates every click-to-use object type shares. nullopt
	// faction = any faction; nullopt required_item_id = no item.
	struct gameobject_use_rule
	{
		int use_range = 1;            // Chebyshev tiles from the player's tile to the object's anchor
		int cooldown_seconds = 0;     // per player per placed object; 0 = none
		int min_level = 1;            // 1 = every character
		std::optional<hb::shared::game::faction> faction;
		std::optional<std::int64_t> required_item_id; // hb_world items(id), carried in the bag or worn
	};

	// One hb_world gameobjects row (the object-type catalog): the client art id the server streams and what kind
	// of object it is. Keyed by the catalog's own id, never the display id: variants share art, so several rows
	// may carry one display_id. A type is click-to-use when it has use rules AND an action (today: a dialog).
	struct gameobject_definition
	{
		std::uint16_t display_id = 0;
		hb::shared::game::gameobject_category category = hb::shared::game::gameobject_category::tree;
		std::optional<gameobject_use_rule> use_rule;
		std::optional<hb::shared::game::gameobject_dialog_kind> dialog;
		// hb_world gameobject_footprints (HB-0321): the tiles a placement blocks, sorted by (dy, dx); empty = none.
		std::vector<hb::shared::game::footprint_offset> footprint;

		[[nodiscard]] bool interactive() const
		{
			return use_rule.has_value() && dialog.has_value();
		}
	};

	// A static map object placed on a tile: a server instance id (the client keys its streamed-object map
	// by it), the catalog id it was placed from, the client art id the catalog resolves it to (display_id,
	// the stable store id into objects.pak), and the tile.
	struct map_object_instance
	{
		std::uint32_t object_id = 0;
		std::int64_t gameobject_id = 0;
		std::uint16_t display_id = 0;
		int x = 0;
		int y = 0;
		// Chebyshev tiles from the anchor within which a player is streamed this object (HB-0340): its category's
		// view + art extent + margin, widened to its use range. Set at placement.
		int stream_radius_tiles = 0;
	};

	// One hb_world maps row's identity: the integer key the databases store, and the internal name the runtime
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

	// The active maps (each with a compiled .map file) and the authority on where a player may enter the world;
	// also the id <-> name catalog of EVERY maps row, active or not, that each map_id column resolves through.
	class map_service
	{
	public:
		// Returns false (logged) on a configuration error: an active map with no .map file, or a duplicate
		// map name in the files.
		[[nodiscard]] bool load(const std::filesystem::path& maps_dir, hb::shared::db::database& world);

		// The catalog both ways; an inactive map still resolves, so resolve_spawn refuses a stored reference to it
		// rather than losing it here. nullopt / nullptr when not in hb_world.
		[[nodiscard]] std::optional<std::int64_t> id_of(std::string_view map_name) const;
		[[nodiscard]] const std::string* name_of(std::int64_t map_id) const;

		[[nodiscard]] bool is_active(std::string_view map_name) const;

		// The object-type catalog (hb_world gameobjects), keyed by catalog id; nullptr when the id is not in it.
		[[nodiscard]] const gameobject_definition* gameobject_of(std::int64_t gameobject_id) const;
		[[nodiscard]] std::size_t gameobject_count() const { return m_gameobjects.size(); }
		// How many catalog types are click-to-use (use rules + an action), counted at load.
		[[nodiscard]] std::size_t interactive_gameobject_count() const;

		// The placed object with this server instance id on map_name; nullptr when unknown or on another map.
		[[nodiscard]] const map_object_instance* object_on(std::string_view map_name, std::uint32_t object_id) const;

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

		// Every object within radius tiles of (cx, cy), one radius for all. Linear scan for now; a spatial bucket
		// index is the documented optimization once object counts demand it.
		void objects_in_interest(std::string_view map_name, int cx, int cy, int radius,
		                         std::vector<map_object_instance>& out) const;

		// The objects streamed to a player at (cx, cy): each within its own stream_radius_tiles. Appear and vanish
		// both read this one answer, so an object cannot flicker at the boundary.
		void objects_streamed_to(std::string_view map_name, int cx, int cy,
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

		// How many catalog types block at least one tile (hb_world gameobject_footprints), counted at load.
		[[nodiscard]] std::size_t footprint_type_count() const;

#ifdef DEF_CLAUDE_TESTING
		// HB-0321, on synthetic maps: apply, overlap ref-count and removal, the cache blob round trip, and the boot
		// refusal of a footprint over a teleport source or a spawn point.
		[[nodiscard]] static bool self_test_object_footprints();
		// HB-0321, on the loaded world: a tree whose footprint is its anchor (0,0) blocks that tile at a real
		// placement, every tile's count matches its placements, and the served cache resource 7 carries exactly the
		// loaded footprints. SKIPS, warned, when no footprint is loaded (world data 0010 not applied).
		[[nodiscard]] bool self_test_footprints_applied(hb::shared::db::database& world) const;
#endif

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
		// The world data migration that fills gameobject_footprints (HB-0321); named in the warning when it is empty.
		static constexpr std::string_view required_footprint_data = "0010_object_footprints";

		struct loaded_map
		{
			std::int64_t id = 0;                      // hb_world maps.id
			hb::shared::game::map_data data;
			std::vector<spawn_point> initial_points;  // ordered by point_index
			std::vector<map_object_instance> objects; // static objects on this map (streamed to clients in AOI)
			std::vector<map_teleport> teleports;      // teleport tiles on this map (server-authoritative warps)
			bool damage_allowed = true;               // hb_world maps.damage_allowed (false = safe zone/building)
		};

		// Reads the whole hb_world gameobjects catalog once; a row with an out-of-range display id or category is
		// logged and left out (the table's CHECKs make that unreachable).
		void load_gameobject_catalog(hb::shared::db::database& world);

		// Reads gameobject_use_rules and gameobject_dialog onto the loaded catalog (HB-0326). A row outside its
		// table's CHECKs is logged and left out; use rules with no action row are logged as inert.
		void load_gameobject_interactions(hb::shared::db::database& world);
		void load_gameobject_use_rules(hb::shared::db::database& world);
		void load_gameobject_dialogs(hb::shared::db::database& world);

		// Reads gameobject_footprints onto the loaded catalog (HB-0321), each footprint sorted by (dy, dx). Returns
		// false (logged) on an offset outside the wire's i8; an empty table is a warning, and nothing blocks by footprint.
		[[nodiscard]] bool load_gameobject_footprints(hb::shared::db::database& world);

		// What applying one map's footprints did, for its load line.
		struct footprint_totals
		{
			int blocking_placements = 0; // placements whose type has a footprint
			int tiles = 0;               // in-map footprint tiles applied, counting a shared tile once per object
		};

		// Sets map_flags::object_blocked on every placement's footprint (before the region map is built); warns per
		// placement whose footprint falls partly off the map.
		footprint_totals apply_map_footprints(loaded_map& entry, const std::string& name) const;

		// The boot refusal: false (each offender logged) when a placed footprint blocks a teleport source or a spawn
		// point on this map.
		[[nodiscard]] bool footprints_clear_of_entry_tiles(const loaded_map& entry, const std::string& name) const;

		// Indexes every loaded map's objects by instance id, once all maps are in m_active (whose values never move).
		void index_map_objects();

		// A gameobject_use_rules.faction value a player can hold: traveler, aresden or elvine (the table's CHECK).
		[[nodiscard]] static bool is_player_faction(std::int64_t stored);

		// hb_world gameobject_spawns rows for the map; each gameobject_id resolves through the catalog to the
		// display_id streamed to clients, and each placement gets a server instance id. A spawn whose catalog id
		// is missing is logged and skipped.
		void load_map_objects(loaded_map& entry, hb::shared::db::database& world);

		// Each dest_map_id resolves through the catalog; a teleport to an id hb_world lacks is dropped (logged).
		void load_map_teleports(loaded_map& entry, const std::string& name, hb::shared::db::database& world);

		// Whether hb_world has applied required_world_seed or a later data migration; logs the refusal by name.
		[[nodiscard]] static bool has_id_form_content(const hb::shared::db::database& world);

		// Chebyshev AOI scan shared by objects and teleports, since both carry their own x/y tile.
		template <class container>
		static void within_radius(const container& entries, int cx, int cy, int radius,
		                          std::vector<typename container::value_type>& out);

		static int as_int(const hb::shared::db::value& column);

		std::map<std::string, loaded_map, std::less<>> m_active;
		std::unordered_map<std::int64_t, std::string> m_name_by_id;  // every maps row
		std::map<std::string, std::int64_t, std::less<>> m_id_by_name; // every maps row
		std::unordered_map<std::int64_t, gameobject_definition> m_gameobjects; // every gameobjects row
		// A placed object found by its instance id: the map it is on, and the object inside that map's vector.
		struct object_ref
		{
			const std::string* map_name = nullptr;
			const map_object_instance* object = nullptr;
		};
		std::unordered_map<std::uint32_t, object_ref> m_objects_by_id;
		std::uint32_t m_next_object_id = map_object_id_base;
	};

} // namespace hb::server
