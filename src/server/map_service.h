#pragma once

#include "gameobject_catalog.h"

#include "shared/db/database.h"
#include "shared/game/entity.h"
#include "shared/game/gameobject.h"
#include "shared/game/map_file.h"
#include "shared/game/object_footprint.h"
#include "shared/game/pathfinding.h"
#include "shared/game/tile_flags.h"
#include "shared/net/protocol.h"
#include "shared/util/claude_testing.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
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
		// HB-0750: a static tree felled by Wood Gathering: streamed as a stump (object_appeared felled=1), not strikable,
		// its footprint still blocked, until it returns at its own spot (the runtime's respawn). Runtime objects never set it.
		bool felled = false;
	};

	// HB-0750: a static placement whose type has a resource rule (a tree), as the runtime seeds its node state.
	struct static_resource_node
	{
		std::uint32_t object_id = 0;
		std::int64_t map_id = 0;
	};

	// The id an unresolved map reference holds: hb_world's maps ids auto-increment from 1, so 0 is never a row.
	inline constexpr std::int64_t no_map_id = 0;

	// One hb_world maps row's identity: the integer key the runtime and the databases share, and the internal
	// name, which only loading, log text and the wire read.
	struct map_identity
	{
		std::int64_t id = 0;
		std::string name;
	};

	// A teleport tile: stepping onto (x, y) warps the player to dest_map_id at (dest_x, dest_y); -1/-1 means
	// the destination's initial spawn point. dest_map_id is map_teleports.dest_map_id, checked against the catalog.
	struct map_teleport
	{
		int x = 0;
		int y = 0;
		std::int64_t dest_map_id = 0;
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
		// The internal name as log text and the wire carry it; unknown_map_label for an id hb_world lacks.
		[[nodiscard]] std::string_view label_of(std::int64_t map_id) const;

		[[nodiscard]] bool is_active(std::int64_t map_id) const;

		// HB-0752: the internal name of the map whose .map file holds this map's tiles (maps.layout_map_id); empty when
		// the map uses its own file. This is the wire's layout_name.
		[[nodiscard]] std::string_view layout_name_of(std::int64_t map_id) const;

		// The object-type catalog (hb_world gameobjects), keyed by catalog id; nullptr when the id is not in it.
		[[nodiscard]] const gameobject_definition* gameobject_of(std::int64_t gameobject_id) const
		{
			return m_gameobjects.definition_of(gameobject_id);
		}
		[[nodiscard]] std::size_t gameobject_count() const { return m_gameobjects.size(); }
		// How many catalog types are click-to-use (use rules + an action).
		[[nodiscard]] std::size_t interactive_gameobject_count() const { return m_gameobjects.interactive_count(); }
		// The whole catalog the placements are applied with, and cache resources 7 and 8 are serialized from.
		[[nodiscard]] const gameobject_catalog& gameobjects() const { return m_gameobjects; }

		// THE LIVE CATALOG RELOAD (HB-0330, HB-0334). Placements (gameobject_spawns), teleports and spawn points stay
		// as booted; only the types they resolve through change.
		// Why `fresh` may not replace the serving catalog, or empty: a placement whose type it lacks, or a footprint
		// that would block a teleport source or a spawn point (the boot refusal).
		[[nodiscard]] std::string catalog_refusal(const gameobject_catalog& fresh) const;
		// What one replace_gameobjects did to the maps, for the runtime's live copies.
		struct catalog_swap
		{
			std::vector<std::int64_t> blocking_changed_map_ids; // maps whose object blocking moved: rebuild regions
			std::vector<std::uint32_t> restyled_object_ids;     // placements whose streamed art id changed
			int footprint_tiles = 0;                            // in-map footprint tiles applied, all maps
		};
		// Swaps `fresh` in, re-resolves every placement's art id and stream radius through it, and re-applies every
		// map's footprints from it. Call only with a catalog catalog_refusal passed. The answer is also kept for the
		// runtime's swapped hook, which content_reload calls right after (last_catalog_swap).
		catalog_swap replace_gameobjects(gameobject_catalog fresh);
		[[nodiscard]] const catalog_swap& last_catalog_swap() const { return m_last_catalog_swap; }

		// The placed object with this server instance id on map_id; nullptr when unknown or on another map. A resource
		// node's pointer lives only until the next place or remove on its map.
		[[nodiscard]] const map_object_instance* object_on(std::int64_t map_id, std::uint32_t object_id) const;

		// --- resource nodes (HB-0645): placed and removed at runtime by the spawn areas, never stored ---
		// Whether a node of this type may stand at (x, y): the map is active, the type is a resource with a rule, and
		// the anchor and every footprint tile are in bounds, unblocked, and neither a teleport source nor a spawn
		// point. Entities standing there are the runtime's check.
		[[nodiscard]] bool resource_tile_free(std::int64_t map_id, std::int64_t gameobject_id, int x, int y) const;
		// Places a node (resource_tile_free first) and blocks its footprint; its new instance id, or nullopt.
		[[nodiscard]] std::optional<std::uint32_t> place_resource_node(std::int64_t map_id, std::int64_t gameobject_id,
		                                                               int x, int y);
		// HB-0660: whether a player-placed station of this type may stand at (x, y): the map is active, the type is
		// station-category, and the anchor and every footprint tile are in bounds, unblocked, and neither a teleport
		// source nor a spawn point. Entities, dead_spots and ground items are the runtime's check.
		[[nodiscard]] bool placed_object_tile_free(std::int64_t map_id, std::int64_t gameobject_id, int x, int y) const;
		// Places a station (placed_object_tile_free first) and blocks its footprint; its instance id, or nullopt.
		[[nodiscard]] std::optional<std::uint32_t> place_placed_object(std::int64_t map_id, std::int64_t gameobject_id,
		                                                               int x, int y);
		// HB-0815: places a herb plant (a type with a gameobject_herbs row) when the anchor is in bounds, passable, not an
		// entry tile, and no runtime object is anchored there; plants block nothing. Its instance id, or nullopt.
		[[nodiscard]] std::optional<std::uint32_t> place_herb_node(std::int64_t map_id, std::int64_t gameobject_id, int x,
		                                                           int y);
		// Unblocks the footprint and drops a runtime object (a resource node or a placed station); false when no such
		// object is placed.
		bool remove_runtime_object(std::uint32_t object_id);
		// Whether this instance id is a live resource node (on any map): a runtime node, or a standing static tree.
		[[nodiscard]] bool is_resource_node(std::uint32_t object_id) const;

		// --- static resource placements (HB-0750: trees), felled and returned in place, never stored ---
		// Every static tree placement whose type has a resource rule, standing or felled.
		[[nodiscard]] std::vector<static_resource_node> static_resource_nodes() const;
		// Whether this static placement is felled.
		[[nodiscard]] bool is_felled(std::uint32_t object_id) const;
		// Fells a standing static placement: it streams as a stump and stops being struck; its footprint stays blocked.
		// Its map id, or nullopt when it is not a standing static placement.
		std::optional<std::int64_t> fell_static_object(std::uint32_t object_id);
		// Stands a felled placement back up; false when it is not felled.
		bool restore_static_object(std::uint32_t object_id);
		// Whether this instance id is a live runtime object of either kind.
		[[nodiscard]] bool is_runtime_object(std::uint32_t object_id) const
		{
			return m_runtime_map_by_id.contains(object_id);
		}

		// Resolves a stored position into a validated spawn (map active/loaded, sentinel x/y resolved to the
		// map's first initial point, tile in-bounds and not blocked). nullopt (logged) when invalid.
		[[nodiscard]] std::optional<spawn_point> resolve_spawn(std::int64_t map_id, int x, int y,
		                                                       int direction) const;

		[[nodiscard]] const hb::shared::game::map_data* map_of(std::int64_t map_id) const;

		// Every stored initial spawn point, in point_index order. The world server rolls a random index itself
		// (the debug recall) - map_service has no rng and its readers are const.
		[[nodiscard]] std::vector<spawn_point> spawn_points_of(std::int64_t map_id) const;

		// Whether combat damage is permitted anywhere on this map; an unknown/unloaded map reports true.
		// Per-tile no-damage pads are a separate check (game::is_no_damage_tile, from the map_tile_flags rows).
		[[nodiscard]] bool damage_allowed(std::int64_t map_id) const;
		// HB-0781: the highest character level the map admits (maps.max_level); 0 = no cap, also for an unknown map.
		[[nodiscard]] int max_level_of(std::int64_t map_id) const;

		// Every object within radius tiles of (cx, cy), one radius for all. Linear scan for now; a spatial bucket
		// index is the documented optimization once object counts demand it.
		void objects_in_interest(std::int64_t map_id, int cx, int cy, int radius,
		                         std::vector<map_object_instance>& out) const;

		// The objects streamed to a player at (cx, cy): each within its own stream_radius_tiles. Appear and vanish
		// both read this one answer, so an object cannot flicker at the boundary.
		void objects_streamed_to(std::int64_t map_id, int cx, int cy,
		                         std::vector<map_object_instance>& out) const;

		// The teleport tile at (x, y) on map_id, or nullopt if that tile is not a teleport (or the map is
		// not active). The world server calls this on every accepted step to detect a teleport.
		[[nodiscard]] std::optional<map_teleport> teleport_at(std::int64_t map_id, int x, int y) const;

		// The distinct destination maps this map's teleports lead to, excluding the map itself. Used to
		// classify buildings for weather inheritance: exactly one distinct dest is a single door out.
		[[nodiscard]] std::vector<std::int64_t> dest_maps_of(std::int64_t map_id) const;

		// HB-0676: the tiles a rock keeps its distance from: this map's teleport exit tiles, and every fixed arrival tile
		// (dest x/y >= 0) of a teleport on any active map leading here.
		[[nodiscard]] std::vector<hb::shared::game::tile_coord> rock_entry_tiles(std::int64_t map_id) const;

		// The per-player teleport-tile AOI query (the client renders these, e.g. a debug tint).
		void teleports_in_interest(std::int64_t map_id, int cx, int cy, int radius,
		                           std::vector<map_teleport>& out) const;

		// Every teleport row of the map as booted; empty when the map is not active. Read-only (HB-0753 debug table).
		[[nodiscard]] std::vector<map_teleport> teleports_of(std::int64_t map_id) const;

		[[nodiscard]] std::size_t active_count() const { return m_active.size(); }

		// The id and internal name of every loaded map - the per-map sky simulation seeds one state each.
		[[nodiscard]] std::vector<map_identity> loaded_maps() const;

		// HB-0757: cache resource map_tile_flags - every loaded map's flagged tiles, maps by id, tiles by (y, x, flag).
		// Built from the planes the server applies, so the client is served exactly what the combat gate reads.
		[[nodiscard]] std::vector<std::uint8_t> tile_flags_blob() const;

		// How many tiles carry each flag, summed over the loaded maps (the load line and the self-tests).
		[[nodiscard]] std::size_t tile_flag_count(hb::shared::game::tile_flag flag) const;

		// How many catalog types block at least one tile (hb_world gameobject_footprints).
		[[nodiscard]] std::size_t footprint_type_count() const { return m_gameobjects.footprint_type_count(); }

#ifdef DEF_CLAUDE_TESTING
		// HB-0321, on synthetic maps: apply, overlap ref-count and removal, the cache blob round trip, and the boot
		// refusal of a footprint over a teleport source or a spawn point.
		[[nodiscard]] static bool self_test_object_footprints();
		// HB-0330/0334, on a synthetic map: a reloaded catalog re-applies footprints (blocking change reported), re-
		// resolves art ids, and is refused for a footprint over an entry tile or a placement whose type it lacks.
		[[nodiscard]] static bool self_test_catalog_reload();
		// HB-0321, on the loaded world: a tree whose footprint is its anchor (0,0) blocks that tile at a real
		// placement, every tile's count matches its placements, and the served cache resource 7 carries exactly the
		// loaded footprints. SKIPS, warned, when no footprint is loaded (world data 0010 not applied).
		[[nodiscard]] bool self_test_footprints_applied(hb::shared::db::database& world) const;
		// HB-0757, on synthetic maps: footprints leave the attribute byte untouched, a no-damage row stops damage on
		// its tile and nowhere else, two maps sharing a layout flag independently, and the map_tile_flags blob round-trips
		// with its caps and refuses a short or trailing body.
		[[nodiscard]] static bool self_test_tile_flags();
		// HB-0752, on synthetic maps: two entries sharing one layout hold identical tiles and keep their own ids,
		// names and teleports, and a dangling or chained layout is refused.
		[[nodiscard]] static bool self_test_shared_layouts();
		// HB-0752, on the loaded world: every map with a layout holds its layout map's tiles (width, height, tile ids,
		// content hash) under its own id. SKIPS, warned, when no map has a layout.
		[[nodiscard]] bool self_test_layouts_applied() const;
		// Test seams (HB-0375 review): no hb_world map is a safe zone and no compiled map has a no-damage pad, so
		// the zone gates are reached only by flipping them here. Each returns false when the map or tile is not
		// loaded; a test restores what it flipped.
		bool self_test_set_damage_allowed(std::int64_t map_id, bool allowed);
		bool self_test_set_nodamage(std::int64_t map_id, int x, int y, bool on);
		// HB-0483: no seeded map is inactive, so a test takes a loaded one out of service (still in the catalog, as an
		// active = 0 row) and puts it back. False when the map is not loaded.
		bool self_test_set_active(std::int64_t map_id, bool active);
		// HB-0781: sets (0 clears) a map's level cap, so a test reaches the gate without the barracks data.
		void self_test_set_max_level(std::int64_t map_id, int max_level);
		// HB-0750: a static placement added to a loaded map (its footprint applied, the map's objects re-indexed) and
		// taken off again; a test removes what it added. nullopt / false when the map or the type is not loaded.
		[[nodiscard]] std::optional<std::uint32_t> self_test_add_static_object(std::int64_t map_id,
		                                                                       std::int64_t gameobject_id, int x, int y);
		bool self_test_remove_static_object(std::uint32_t object_id);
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
		// What label_of names an id hb_world lacks: never a real internal name, so a log line cannot mislead.
		static constexpr std::string_view unknown_map_label = "<unknown map>";
		// The world data migration that fills gameobject_footprints (HB-0321); named when the self-test skips.
		static constexpr std::string_view required_footprint_data = "0010_object_footprints";

		struct loaded_map
		{
			std::int64_t id = 0;                      // hb_world maps.id
			hb::shared::game::map_data data;
			std::vector<spawn_point> initial_points;  // ordered by point_index
			std::vector<map_object_instance> objects; // static objects on this map (streamed to clients in AOI)
			// HB-0645: the live resource nodes and HB-0660 placed stations, placed and removed at runtime (small; found
			// by a scan)
			std::vector<map_object_instance> runtime_objects;
			std::vector<map_teleport> teleports;      // teleport tiles on this map (server-authoritative warps)
			bool damage_allowed = true;               // hb_world maps.damage_allowed (false = safe zone/building)
		};

		// What applying one map's footprints did, for its load line.
		struct footprint_totals
		{
			int blocking_placements = 0; // placements whose type has a footprint
			int tiles = 0;               // in-map footprint tiles applied, counting a shared tile once per object
		};

		// What applying one map's map_tile_flags rows did, for its load line.
		struct tile_flag_totals
		{
			int applied = 0;           // rows set on the plane
			int off_map = 0;           // rows whose tile is outside the map (skipped, warned)
			int unknown_flag = 0;      // rows naming a flag id this build lacks (skipped, warned)
		};

		// Sets each row's flag on the entry's plane. The rows are the entry's OWN map id's (a shared-layout instance
		// reads its own, never its layout map's). Farm is loaded and cached only: farming is unbuilt.
		static tile_flag_totals apply_tile_flag_rows(loaded_map& entry, const std::string& name,
		                                             std::span<const hb::shared::net::map_tile_flag_cache_row> rows);

		// Reads hb_world map_tile_flags for one map id and applies it.
		tile_flag_totals load_tile_flags(loaded_map& entry, const std::string& name, hb::shared::db::database& world) const;

		// Whether the anchor and every footprint tile of `definition` at (x, y) are open on the active map.
		[[nodiscard]] bool footprint_tiles_free(std::int64_t map_id, const gameobject_definition& definition, int x,
		                                        int y) const;
		// Appends a runtime object (instance id, footprint applied); shared by resource nodes and placed stations.
		[[nodiscard]] std::optional<std::uint32_t> add_runtime_object(std::int64_t map_id, std::int64_t gameobject_id,
		                                                              int x, int y, int use_range);

		// Counts every placement's footprint into the object-block plane (before the region map is built); warns per
		// placement whose footprint falls partly off the map.
		footprint_totals apply_map_footprints(loaded_map& entry, const std::string& name) const;

		// The boot refusal: false (each offender logged) when a placed footprint blocks a teleport source or a spawn
		// point on this map.
		[[nodiscard]] bool footprints_clear_of_entry_tiles(const loaded_map& entry, const std::string& name) const;

		// The reload's version of both boot rules for one map, judged against `fresh` before anything is applied:
		// the first placement whose type it lacks or whose footprint covers an entry tile, or empty.
		[[nodiscard]] static std::string placement_refusal(const loaded_map& entry, const std::string& name,
		                                                   const gameobject_catalog& fresh);

		// Whether two object-count planes block the same tiles (an empty plane blocks none).
		[[nodiscard]] static bool same_object_blocking(const std::vector<std::uint8_t>& before,
		                                               const std::vector<std::uint8_t>& after);

		// Indexes every loaded map by id and its objects by instance id, once all maps are in m_active (whose values
		// never move).
		void index_map_objects();

		// The active map with this id, or nullptr: the one lookup every runtime query goes through.
		[[nodiscard]] const loaded_map* active_of(std::int64_t map_id) const;
		// The same, writable: for the resource node place / remove (a scan of the few maps).
		[[nodiscard]] loaded_map* active_of_mutable(std::int64_t map_id);
		// HB-0750: a static placement by instance id, writable, with its map; nullptr when it is not a static one.
		[[nodiscard]] map_object_instance* static_object_mutable(std::uint32_t object_id);
		// Re-points m_objects_by_id at one map's static objects (after its vector changed).
		void index_static_objects(const loaded_map& entry);
		// Every placement on the map: the static objects, then the live resource nodes (HB-0645).
		[[nodiscard]] static std::vector<const map_object_instance*> placed_objects(const loaded_map& entry);
		// HB-0752: the first layout fault in map id -> layout map id (names are every maps row): a layout id hb_world
		// lacks, or a layout map that itself has a layout (a chain, or a map naming itself). Empty when sound.
		[[nodiscard]] static std::string layout_refusal(const std::unordered_map<std::int64_t, std::int64_t>& layouts,
		                                                const std::unordered_map<std::int64_t, std::string>& names);
		// Gives the entry the tiles read from its layout's file, under its own name.
		static void take_layout_tiles(loaded_map& entry, hb::shared::game::map_data tiles, const std::string& own_name);

		// Whether (x, y) is a teleport source or an initial spawn point of the map.
		[[nodiscard]] static bool is_entry_tile(const loaded_map& entry, int x, int y);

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

		// Keyed by name for its ORDER alone (load, the catalog sweeps and loaded_maps() walk it); looked up by id.
		std::map<std::string, loaded_map, std::less<>> m_active;
		std::unordered_map<std::int64_t, const loaded_map*> m_active_by_id; // into m_active, built by index_map_objects
		std::unordered_map<std::int64_t, std::string> m_name_by_id;  // every maps row
		std::map<std::string, std::int64_t, std::less<>> m_id_by_name; // every maps row
		std::unordered_map<std::int64_t, std::int64_t> m_layout_id_by_id; // maps.layout_map_id where not NULL (HB-0752)
		std::unordered_map<std::int64_t, int> m_max_level_by_id;          // maps.max_level where above 0 (HB-0781)
		gameobject_catalog m_gameobjects; // every gameobjects row, with its rules, dialog and footprint
		catalog_swap m_last_catalog_swap; // what the last replace_gameobjects moved
		// A placed object found by its instance id: the map it is on, and the object inside that map's vector.
		struct object_ref
		{
			std::int64_t map_id = 0;
			const map_object_instance* object = nullptr;
		};
		std::unordered_map<std::uint32_t, object_ref> m_objects_by_id;
		std::unordered_map<std::uint32_t, std::int64_t> m_runtime_map_by_id; // HB-0645: runtime object instance id -> map id
		std::uint32_t m_next_object_id = map_object_id_base;
	};

} // namespace hb::server
