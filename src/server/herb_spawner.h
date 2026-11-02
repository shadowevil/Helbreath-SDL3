#pragma once

#include "shared/game/herbalism.h"
#include "shared/game/map_file.h"
#include "shared/game/pathfinding.h"
#include "shared/util/claude_testing.h"
#include "shared/util/rng.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::server
{

	// HB-0815: the herb spawner, one per map with herb_density > 0 (herbalism_contracts.md C). The pools come from the
	// map's terrain at boot and are never stored; plants are runtime objects, never persisted, so a boot fills fresh. It
	// knows tiles, areas, berry clusters, claims and respawns; the world places the node itself (herb_place_fn).

	// --- C.1: the server's notion of grass (<assets>/data/herb_ground.json) ---
	inline constexpr std::string_view herb_ground_directory = "data";
	inline constexpr std::string_view herb_ground_file_name = "herb_ground.json";
	// The only file version this build reads.
	inline constexpr int herb_ground_file_version = 1;
	// A tile id is a u16 on the map file, so the set is one flag per possible id.
	inline constexpr std::size_t herb_ground_id_count = 65536;

	// --- C.3: exclusions ---
	// A tile this close (Chebyshev) to a building anchor or footprint tile is a yard or a doorstep, not the wild.
	inline constexpr int herb_building_clearance_tiles = 3;
	// A tile within this Euclidean radius of a teleport source or an arrival tile is kept clear for travellers.
	inline constexpr int herb_entry_clearance_tiles = 4;
	// A tile this close (Chebyshev) to a fixed NPC or guard spawn point is kept clear of the NPC's stand.
	inline constexpr int herb_npc_clearance_tiles = 2;
	// No live plant within this Chebyshev distance of a new one: plants never touch.
	inline constexpr int herb_live_spacing_tiles = 1;

	// --- C.2 / C.4: the group predicates ---
	// A root grows this near (Chebyshev, both ends inclusive) to a tree tile or a wall.
	inline constexpr int herb_root_cover_min_tiles = 1;
	inline constexpr int herb_root_cover_max_tiles = 2;
	// Tree shade: dx in [-this, this] of a tree anchor ...
	inline constexpr int herb_shade_side_tiles = 2;
	// ... and dy in [-this, 0] ("behind" = north, the canopy side).
	inline constexpr int herb_shade_behind_tiles = 3;
	// A forest edge: the nearest tree anchor is this far (Chebyshev, both ends inclusive) ...
	inline constexpr int herb_forest_edge_min_tiles = 3;
	inline constexpr int herb_forest_edge_max_tiles = 5;
	// ... and at least herb_forest_edge_min_trees tree anchors lie within this Chebyshev distance.
	inline constexpr int herb_forest_edge_reach_tiles = 6;
	inline constexpr int herb_forest_edge_min_trees = 2;

	// --- C.5: the cap ---
	// density 0-100 is a percentage of the full cap; the full cap is 1/50 of a group's pool (2% live at once). Measured
	// 2026-10-31: 1/200 grew 9 plants on travelerzone and no berry bush on most maps.
	inline constexpr int herb_density_scale = 100;
	inline constexpr int herb_pool_fraction_divisor = 50;
	// No group of one map holds more live plants than this.
	inline constexpr int herb_group_cap_max = 300;

	// --- C.6: fill, areas, respawn ---
	// The map is cut into squares of this side, aligned at (0, 0); a respawn stays in its area.
	inline constexpr int herb_area_size_tiles = 32;
	// A berry cluster rolls this many bushes (both ends inclusive) ...
	inline constexpr int herb_berry_cluster_min = 2;
	inline constexpr int herb_berry_cluster_max = 4;
	// ... within this Chebyshev distance of its seed, at least herb_berry_member_spacing_tiles from each other.
	inline constexpr int herb_berry_cluster_radius_tiles = 3;
	inline constexpr int herb_berry_member_spacing_tiles = 2;
	// A respawning bush first tries a tile this far (Chebyshev, both ends inclusive) from a live bush of its herb.
	inline constexpr int herb_berry_rejoin_min_tiles = 2;
	inline constexpr int herb_berry_rejoin_max_tiles = 3;
	// A slot whose area has no free tile tries again this often ...
	inline constexpr double herb_retry_seconds = 60.0;
	// ... and after this many failed tries takes any free tile of its group on the map, so the cap holds.
	inline constexpr int herb_area_retries = 5;
	// Random pool probes for one boot-fill plant before it gives up (a near-empty pool or a crowded one).
	inline constexpr int herb_fill_probes = 64;
	// A group the boot fill left short tops up at most this many plants per group per herb_retry_seconds, so a crowded
	// or refusing pool costs a bounded number of probes and the map still converges on its cap.
	inline constexpr int herb_top_up_per_tick = 8;
	// A waiting slot is due within this of zero, so a float-rounded subtraction never strands it (HB-0834 C.9).
	inline constexpr double herb_due_epsilon_seconds = 1e-6;
	// The regrowth speed with no player scaling (maps.herb_regrow_players = 0): the clock.
	inline constexpr double herb_regrow_rate_full = 1.0;

	inline constexpr std::size_t herb_group_count = static_cast<std::size_t>(hb::shared::game::herb_group_last);

	// The set of tile ids that count as grass: one flag per id; empty = no grass known (the file was missing).
	struct herb_ground
	{
		std::vector<std::uint8_t> grass_ids;
		int min_share_permille = 0;
		[[nodiscard]] bool is_grass(std::uint16_t tile_id) const
		{
			return tile_id < grass_ids.size() && grass_ids[tile_id] != 0;
		}
	};

	// Parses herb_ground.json's text; nullopt (logged with `source`) when it is not the C.1 format.
	[[nodiscard]] std::optional<herb_ground> parse_herb_ground(std::string_view text, std::string_view source);

	// What a map's pools are built from: its terrain, the placements on it, and the tiles kept clear.
	struct herb_terrain
	{
		const hb::shared::game::map_data* map = nullptr;
		const herb_ground* ground = nullptr; // nullptr or empty: no grass tile (the grass groups get none)
		std::vector<hb::shared::game::tile_coord> tree_anchors;   // category-1 placements
		std::vector<hb::shared::game::tile_coord> tree_tiles;     // the anchors plus their footprint tiles
		std::vector<hb::shared::game::tile_coord> building_tiles; // category-2 anchors plus their footprint tiles
		std::vector<hb::shared::game::tile_coord> object_anchors; // every placement's anchor
		std::vector<hb::shared::game::tile_coord> entry_tiles;    // teleport sources and arrivals into the map
		std::vector<hb::shared::game::tile_coord> fixed_spawn_points; // creature_spawns with a 0 x 0 range
		bool underground = false; // maps.rock_density > 0
	};

	// How many tiles survived the exclusions and joined each group, for the load line and the tests.
	struct herb_pool_counts
	{
		int walkable = 0;
		int eligible = 0; // after every C.3 exclusion
		std::array<int, herb_group_count> by_group{};
	};

	// Each group's tiles as y * width + x, ascending; disjoint (a tile joins its first group, C.4).
	struct herb_pools
	{
		std::array<std::vector<int>, herb_group_count> by_group;
		herb_pool_counts counts;
	};

	[[nodiscard]] herb_pools compute_herb_pools(const herb_terrain& terrain);

	// A group's live-plant cap: min(herb_group_cap_max, pool * density / (100 * 50)), integer arithmetic.
	[[nodiscard]] constexpr int herb_group_cap(int pool_size, int density)
	{
		const int cap = pool_size * density / (herb_density_scale * herb_pool_fraction_divisor);
		return cap < herb_group_cap_max ? cap : herb_group_cap_max;
	}

	// The 0-based index of a group in the per-group arrays.
	[[nodiscard]] constexpr std::size_t herb_group_index(hb::shared::game::herb_group group)
	{
		return static_cast<std::size_t>(static_cast<std::int64_t>(group) - hb::shared::game::herb_group_first);
	}

	// One herb the spawner may place: its group, draw weight and world variants (gameobject ids, never empty).
	struct herb_kind
	{
		std::int64_t herb_id = 0;
		hb::shared::game::herb_group group = hb::shared::game::herb_group::flower;
		int spawn_weight = 1;
		std::vector<std::int64_t> gameobject_ids;
		int min_map_tier = 1; // HB-0834 C.8: the easiest map tier it grows on
	};

	// HB-0834 C.8: the herbs a map of this difficulty tier grows (min_map_tier <= tier); tier 0 (unrated) grows none.
	[[nodiscard]] std::vector<herb_kind> herbs_for_tier(const std::vector<herb_kind>& kinds, int map_tier);

	// HB-0834 C.9: regrowth speed. regrow_players 0 = the clock; N > 0 = min(players, N) / N, so an empty map stands still.
	[[nodiscard]] constexpr double herb_regrow_rate(int players, int regrow_players)
	{
		if (regrow_players <= 0)
		{
			return herb_regrow_rate_full;
		}
		const int counted = std::clamp(players, 0, regrow_players);
		return static_cast<double>(counted) / static_cast<double>(regrow_players);
	}

	// The world's placement: a plant of `gameobject_id` at (x, y), every world check passed; its instance id, or nullopt.
	using herb_place_fn = std::function<std::optional<std::uint32_t>(int x, int y, std::int64_t gameobject_id)>;

	// The numbers the load line and the tests read.
	struct herb_spawner_report
	{
		std::array<int, herb_group_count> pool{};
		std::array<int, herb_group_count> cap{};
		std::array<int, herb_group_count> live{};
		int pending_respawns = 0;
		int claimed = 0;
	};

	class herb_spawner
	{
	public:
		// `kinds` are the herbs the map may grow; a group with no kind places nothing. Times are world clock seconds.
		herb_spawner(std::int64_t map_id, int map_width, int map_height, herb_pools pools, int density,
		             std::vector<herb_kind> kinds);

		// The first call fills every group to its cap; a group left short (its probes refused) tops up every
		// herb_retry_seconds, herb_top_up_per_tick plants at a time; every call fires the due respawns. Returns plants
		// placed. `players` is the entered sessions on the map: with a regrow_players N the waiting slots count down at
		// herb_regrow_rate(players, N) of the clock (HB-0834 C.9); the fill and top-up stay on the clock.
		int tick(double now, hb::shared::util::rng& roll, const herb_place_fn& place, int players = 0);

		// maps.herb_regrow_players for this map (0 = clock regrowth).
		void set_regrow_players(int regrow_players) { m_regrow_players = regrow_players; }
		[[nodiscard]] int regrow_players() const { return m_regrow_players; }

		// A plant of this spawner was used up, or left the world some other way (its node already removed by the
		// caller): its slot waits 15-30 min (of regrowth time) for a new spot in the same area. False when the id is not
		// one of this spawner's live plants.
		bool used(std::uint32_t object_id, hb::shared::util::rng& roll);

		// The herb a live plant grows, or nullopt when it is not one of this spawner's.
		[[nodiscard]] std::optional<std::int64_t> herb_of(std::uint32_t object_id) const;
		[[nodiscard]] bool owns(std::uint32_t object_id) const { return m_tile_by_object.contains(object_id); }

		// A3 gate 3: one picker per plant. The entity id holding the claim, 0 = none.
		[[nodiscard]] std::uint32_t claimant(std::uint32_t object_id) const;
		// False when the plant is not live; claiming replaces any holder (the caller judged it stale).
		bool claim(std::uint32_t object_id, std::uint32_t entity_id);
		// Drops the claim when `entity_id` holds it.
		void release(std::uint32_t object_id, std::uint32_t entity_id);

		[[nodiscard]] herb_spawner_report report() const;
		[[nodiscard]] std::int64_t map_id() const { return m_map_id; }
		// The area of a tile: (y / 32) * ceil(width / 32) + x / 32.
		[[nodiscard]] int area_of(int tile) const;

#ifdef DEF_CLAUDE_TESTING
		// The live plants' tiles (y * width + x) of one group, ascending.
		[[nodiscard]] std::vector<int> self_test_live_tiles(hb::shared::game::herb_group group) const;
		// The live plant on (x, y): its object id, or nullopt.
		[[nodiscard]] std::optional<std::uint32_t> self_test_plant_at(int x, int y) const;
		// Each live berry cluster's member tiles, by cluster id.
		[[nodiscard]] std::vector<std::vector<int>> self_test_berry_clusters() const;
		// The seconds of regrowth the waiting slots still need, ascending.
		[[nodiscard]] std::vector<double> self_test_due_times() const;
		// A group's cap in place of the density's, for a rig whose pool is a handful of tiles.
		void self_test_set_cap(hb::shared::game::herb_group group, int cap) { m_caps[herb_group_index(group)] = cap; }
#endif

	private:
		struct live_plant
		{
			std::uint32_t object_id = 0;
			std::int64_t herb_id = 0;
			std::size_t group_index = 0;
			std::int64_t cluster_id = 0; // berries only; 0 = none
			std::uint32_t claimed_by = 0;
		};
		struct pending_slot
		{
			std::int64_t herb_id = 0;
			std::size_t group_index = 0;
			int area = 0;
			int last_tile = -1; // never re-placed on the tile just used
			double remaining_seconds = 0.0; // regrowth time still to run; due at <= 0
			int tries = 0;
		};

		// The fill of one group toward its cap, live and waiting slots counted, at most `limit` plants (berries in
		// clusters: a cluster under way finishes, so a berry fill may pass `limit` by its last cluster's members).
		int fill_group(std::size_t group_index, int limit, hb::shared::util::rng& roll, const herb_place_fn& place);
		int fill_berries(std::size_t group_index, int limit, hb::shared::util::rng& roll, const herb_place_fn& place);
		// Every group's fill, each at most `limit` plants.
		int fill_all(int limit, hb::shared::util::rng& roll, const herb_place_fn& place);
		// The group's slots taken: live plants plus slots waiting to respawn.
		[[nodiscard]] int taken_slots(std::size_t group_index) const;
		// One due slot: its area first (a berry rejoins a small cluster first), then, after the retries, the map.
		bool fire_slot(pending_slot& slot, hb::shared::util::rng& roll, const herb_place_fn& place);
		// A herb of the group by spawn_weight; nullptr when the group has no kind.
		[[nodiscard]] const herb_kind* roll_herb(std::size_t group_index, hb::shared::util::rng& roll) const;
		[[nodiscard]] const herb_kind* kind_of(std::int64_t herb_id) const;
		// One of the herb's variants, uniformly.
		[[nodiscard]] static std::int64_t roll_variant(const herb_kind& kind, hb::shared::util::rng& roll);
		// Whether the tile is in this group's pool.
		[[nodiscard]] bool in_pool(std::size_t group_index, int tile) const;
		// No live plant within herb_live_spacing_tiles.
		[[nodiscard]] bool tile_free(int tile) const;
		// Places through the world; on success records the plant.
		bool put_plant(int tile, const herb_kind& kind, std::int64_t cluster_id, hb::shared::util::rng& roll,
		               const herb_place_fn& place);
		// Tries the candidates in a random order until one takes; true when one did.
		bool place_on_any(std::vector<int> candidates, const herb_kind& kind, std::int64_t cluster_id,
		                  hb::shared::util::rng& roll, const herb_place_fn& place);
		[[nodiscard]] int live_in_cluster(std::int64_t cluster_id) const;
		[[nodiscard]] int chebyshev(int tile_a, int tile_b) const;

		std::int64_t m_map_id = 0;
		int m_width = 0;
		int m_height = 0;
		int m_areas_across = 0;
		herb_pools m_pools;
		// Per tile: its group's index + 1, 0 = in no pool (the groups are disjoint, C.4). One byte a tile, since
		// the big maps hold most of a million tiles each.
		std::vector<std::uint8_t> m_group_at;
		// Per group: area -> its pool tiles, ascending.
		std::array<std::unordered_map<int, std::vector<int>>, herb_group_count> m_area_tiles;
		std::array<int, herb_group_count> m_caps{};
		std::vector<herb_kind> m_kinds;
		bool m_filled = false;
		double m_next_top_up_seconds = 0.0; // when a short group next tries to reach its cap

		std::unordered_map<std::uint32_t, int> m_tile_by_object;  // live plant -> tile
		std::unordered_map<int, live_plant> m_live;               // by tile
		std::array<int, herb_group_count> m_live_count{};         // live plants per group
		std::int64_t m_next_cluster_id = 1;
		std::vector<pending_slot> m_pending;                      // kept sorted by remaining_seconds
		int m_regrow_players = 0;
		bool m_clocked = false;           // a tick has run, so m_last_tick_seconds is real
		double m_last_tick_seconds = 0.0; // the world clock at the last tick
	};

} // namespace hb::server
