#pragma once

#include "persistence_player.h"

#include "shared/util/claude_testing.h"
#include "shared/util/rng.h"
#include "shared/util/unix_time.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace hb::server
{

	// HB-0676: the dungeon rock spawner, one per map with rock_density > 0. A port of render_walkability.py's
	// simulate_pool (--pool-sim, halving decay, one roll against one open cluster per spawn). Every rock rolls its own
	// tier and type, so one cluster may mix tiers and colours (user, 2026-10-19). It knows tiles, clusters, cooldowns
	// and respawns; the world places the node itself (rock_place_fn) and persists the writes it journals.

	// A new cluster's near-chance (P), per mille.
	inline constexpr int rock_cluster_start_chance_permille = 500;
	// A hit places within this many tiles (Euclidean) of any rock of the cluster (R).
	inline constexpr int rock_cluster_radius_tiles = 4;
	// Each hit divides the cluster's chance by this (halve).
	inline constexpr int rock_cluster_decay_divisor = 2;
	// A chance under this closes the cluster (0.05).
	inline constexpr int rock_cluster_close_below_permille = 50;
	// The per-mille roll's top: a chance of c hits when range(1, this) <= c.
	inline constexpr int rock_permille_scale = 1000;
	// A mined rock's slot respawns this long after the mining.
	inline constexpr std::chrono::hours rock_respawn_delay{2};
	// A tile that held a rock cannot hold another for this long after the rock was mined.
	inline constexpr std::chrono::hours rock_tile_cooldown{24};
	// Random pool probes for a new cluster's free tile before a full scan (FREE_TILE_SAMPLES).
	inline constexpr int rock_free_tile_probes = 300;
	// After the probes, how many free tiles of the full scan are offered to the world before the spawn waits a tick.
	inline constexpr int rock_scan_place_tries = 32;
	// After a tick in which no tile took a due rock, the spawner waits this long before it tries again.
	inline constexpr std::chrono::seconds rock_retry_interval{5};
	// Expired tile cooldowns are dropped (memory and row) at most this often.
	inline constexpr std::chrono::minutes rock_cooldown_sweep_interval{1};

	// The world's placement: a node of `gameobject_id` at (x, y), every world check passed; its instance id, or nullopt.
	using rock_place_fn = std::function<std::optional<std::uint32_t>(int x, int y, std::int64_t gameobject_id)>;

	// A map's draw tables: its cumulative tier weights and each tier's rock types, both (value, weight > 0).
	struct rock_tier_tables
	{
		std::vector<std::pair<int, int>> tier_weights;                                // (rock_tier, weight_permille)
		std::map<int, std::vector<std::pair<std::int64_t, int>>> gameobjects_by_tier; // tier -> (gameobject_id, weight)
	};

	// What the spawner changed, in the order it happened; the world turns each into a gamedata statement.
	enum class rock_write_kind
	{
		// Ordered by what the keys need inside one unit: a cluster before its rocks, a rock before its cluster goes.
		cluster_put = 0,
		rock_remove = 1,
		rock_put = 2,
		cluster_remove = 3,
		cooldown_put = 4,
		cooldown_remove = 5,
		respawn_put = 6,
		respawn_remove = 7,
	};

	struct rock_write
	{
		rock_write_kind kind = rock_write_kind::rock_put;
		int x = 0;
		int y = 0;
		std::int64_t cluster_id = 0;
		int chance_permille = 0;
		std::int64_t gameobject_id = 0;
		std::int64_t respawn_id = 0;
		hb::shared::util::unix_seconds at{}; // spawned_at, available_at or due_at
	};

	// One map's persisted state as boot read it from hb_gamedata.
	struct rock_saved_state
	{
		struct rock_row
		{
			int x = 0;
			int y = 0;
			std::int64_t gameobject_id = 0;
			std::int64_t cluster_id = 0;
			hb::shared::util::unix_seconds spawned_at{};
		};
		struct cooldown_row
		{
			int x = 0;
			int y = 0;
			hb::shared::util::unix_seconds available_at{};
		};
		struct respawn_row
		{
			std::int64_t id = 0;
			hb::shared::util::unix_seconds due_at{};
		};
		std::vector<rock_row> rocks;
		std::map<std::int64_t, int> clusters; // cluster_id -> chance_permille
		std::vector<cooldown_row> cooldowns;
		std::vector<respawn_row> respawns;
	};

	// How a map comes up at boot (user rule): no cooling tile and no live rock -> fill at once; otherwise continue.
	enum class rock_boot_mode
	{
		fresh_fill,
		restore,
	};

	// The numbers the /rocks report and the tests read.
	struct rock_spawner_report
	{
		int pool = 0;
		int cap = 0;
		int live = 0;
		int clusters = 0;
		int open_clusters = 0;
		int pending_respawns = 0;
		int cooling_tiles = 0;
		std::optional<hb::shared::util::unix_seconds> next_respawn;
	};

	class rock_spawner
	{
	public:
		// `pool` as y * width + x ascending (compute_rock_pool); `respawn_ids` numbers rock_respawns rows for every map.
		rock_spawner(std::int64_t map_id, int map_width, std::vector<int> pool, int cap, rock_tier_tables tables,
		             row_id_sequence* respawn_ids);

		[[nodiscard]] static rock_boot_mode boot_mode_for(int cooling_tiles, int live_rocks);

		// Boot: drops expired cooldowns, re-places the stored rocks (a rock whose tile no longer takes it goes and, on a
		// restore, queues a 2 h respawn), keeps the clusters that still hold one, then decides the mode. Fresh fill
		// forgets stored respawns; restore trims them to the cap. The fill itself is the first tick's.
		rock_boot_mode restore(const rock_saved_state& saved, hb::shared::util::unix_seconds now, const rock_place_fn& place);

		// Fills toward the cap (a slot neither live nor waiting), fires due respawns, sweeps expired cooldowns. Returns
		// how many rocks were placed.
		int tick(hb::shared::util::unix_seconds now, hb::shared::util::rng& roll, const rock_place_fn& place);

		// A rock of this spawner was mined out (its node already removed by the caller): the tile cools, the slot
		// waits for its respawn, an emptied cluster dies. False when the id is not one of this spawner's rocks.
		bool mined(std::uint32_t object_id, hb::shared::util::unix_seconds now);

		// One spawn attempt (the simulation's place()): a roll against one random open cluster, else a new cluster.
		bool place_one(hb::shared::util::unix_seconds now, hb::shared::util::rng& roll, const rock_place_fn& place);

		// The writes since the last take, ordered for one unit (stable by rock_write_kind).
		[[nodiscard]] std::vector<rock_write> take_writes();

		[[nodiscard]] rock_spawner_report report(hb::shared::util::unix_seconds now) const;
		[[nodiscard]] std::int64_t map_id() const { return m_map_id; }
		[[nodiscard]] bool owns(std::uint32_t object_id) const { return m_tile_by_object.contains(object_id); }

#ifdef DEF_CLAUDE_TESTING
		// The tests read each cluster's size, chance and live tiles.
		struct cluster_view
		{
			std::int64_t id = 0;
			int chance_permille = 0;
			int total = 0;
			std::vector<int> tiles; // its live rocks
		};
		[[nodiscard]] std::vector<cluster_view> self_test_clusters() const;
		[[nodiscard]] bool self_test_tile_free(int x, int y, hb::shared::util::unix_seconds now) const;
		// The object id of the live rock on (x, y), or nullopt.
		[[nodiscard]] std::optional<std::uint32_t> self_test_rock_at(int x, int y) const;
		// The tier a new rock rolls (the weights' draw), exposed for the statistical test.
		[[nodiscard]] int self_test_roll_tier(hb::shared::util::rng& roll) const { return roll_tier(roll); }
#endif

	private:
		struct live_rock
		{
			std::uint32_t object_id = 0;
			std::int64_t gameobject_id = 0;
			std::int64_t cluster_id = 0;
			hb::shared::util::unix_seconds spawned_at{};
		};
		struct cluster_state
		{
			int chance_permille = rock_cluster_start_chance_permille;
			std::vector<int> rocks; // live tiles
			int total = 0;          // rocks placed over its life
		};
		struct pending_respawn
		{
			std::int64_t id = 0;
			hb::shared::util::unix_seconds due_at{};
		};

		[[nodiscard]] bool tile_free(int tile, hb::shared::util::unix_seconds now) const;
		[[nodiscard]] int roll_tier(hb::shared::util::rng& roll) const;
		[[nodiscard]] std::optional<std::int64_t> roll_gameobject(int rock_tier, hb::shared::util::rng& roll) const;
		// One rock's type: its own tier roll, then a type of that tier.
		[[nodiscard]] std::optional<std::int64_t> roll_rock_type(hb::shared::util::rng& roll) const;
		[[nodiscard]] static int decayed(int chance_permille);
		// A hit's free tiles within the radius of the cluster's rocks, ascending.
		[[nodiscard]] std::vector<int> near_free_tiles(const cluster_state& cluster, hb::shared::util::unix_seconds now) const;
		bool try_cluster_hit(std::int64_t cluster_id, hb::shared::util::unix_seconds now, hb::shared::util::rng& roll,
		                     const rock_place_fn& place);
		bool start_cluster(hb::shared::util::unix_seconds now, hb::shared::util::rng& roll, const rock_place_fn& place);
		// Places one rock at `tile` through the world; on success records it (and journals the rock).
		bool put_rock(int tile, std::int64_t gameobject_id, std::int64_t cluster_id, hb::shared::util::unix_seconds now,
		              const rock_place_fn& place);
		void journal_cluster(std::int64_t cluster_id, int chance_permille);
		void add_respawn(hb::shared::util::unix_seconds due_at);
		void sweep_cooldowns(hb::shared::util::unix_seconds now);
		[[nodiscard]] int open_slots() const;

		std::int64_t m_map_id = 0;
		int m_width = 0;
		std::vector<int> m_pool;
		std::vector<std::uint8_t> m_in_pool; // per tile of the map, for the cluster neighbourhood
		int m_cap = 0;
		rock_tier_tables m_tables;
		row_id_sequence* m_respawn_ids = nullptr;

		std::unordered_map<int, live_rock> m_live;                                   // by tile
		std::unordered_map<std::uint32_t, int> m_tile_by_object;                     // live rock instance id -> tile
		std::map<std::int64_t, cluster_state> m_clusters;                            // ordered: the open pick is by id
		std::int64_t m_next_cluster_id = 1;
		std::unordered_map<int, hb::shared::util::unix_seconds> m_cooldowns;          // tile -> available_at
		std::vector<pending_respawn> m_respawns;                                     // kept sorted by due_at
		hb::shared::util::unix_seconds m_next_cooldown_sweep{};
		hb::shared::util::unix_seconds m_retry_after{};
		std::vector<rock_write> m_writes;
	};

} // namespace hb::server
