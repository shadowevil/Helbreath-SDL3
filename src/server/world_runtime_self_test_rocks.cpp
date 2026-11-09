#include "world_runtime.h"
#include "world_runtime_self_test_ids.h"

#include "shared/game/gameobject.h"
#include "shared/game/rock_pool.h"
#include "shared/util/self_test.h"

#include "schema/models/models.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// HB-0676: the dungeon rock spawner - the pool filters against render_walkability.py's answer on one synthetic map,
// the cap, cluster decay and closure, one roll per spawn, the tier weights, the tile cooldown, the boot decision and
// restore, and the depletion hook in a world rig. Debug builds only. Members declared in world_runtime.h.
//
// Fixture ids (unique across the self-tests; grep 990xxx / 990'xxx / 60xxx before adding one):
//   990'676 - the rig's synthetic rock gameobject type
//   990'677 - the synthetic map id of the pure spawner tests (no hb_world row; the spawner never reads it)

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	bool world_runtime::self_test_rocks(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace unix_time = hb::shared::util;
		hb::shared::util::self_test_checks check;

		// 1. THE POOL FILTERS, against render_walkability.py --pool-sim's narrow_rocks on the same synthetic map (its
		// answer computed by running the tool's functions on this layout, 2026-10-19).
		constexpr int synthetic_width = 140;
		constexpr int synthetic_height = 40;
		game::map_data synthetic;
		synthetic.internal_name = "self_test_rocks";
		synthetic.width = synthetic_width;
		synthetic.height = synthetic_height;
		synthetic.tile_id.assign(static_cast<std::size_t>(synthetic_width * synthetic_height), 0);
		synthetic.attributes.assign(static_cast<std::size_t>(synthetic_width * synthetic_height), game::map_flags::blocked);
		const auto open_rect = [&synthetic](int x0, int y0, int x1, int y1)
		{
			for (int y = y0; y <= y1; ++y)
			{
				for (int x = x0; x <= x1; ++x)
				{
					synthetic.attributes[synthetic.index(x, y)] = game::map_flags::none;
				}
			}
		};
		open_rect(5, 5, 24, 24);       // room A, around the entry tile: inside the clearance
		open_rect(100, 5, 119, 24);    // room B
		open_rect(120, 10, 134, 11);   // a 2-wide corridor off B: too narrow
		open_rect(110, 25, 110, 27);   // a 1-wide door from B to D: choke points
		open_rect(100, 28, 119, 37);   // room D
		open_rect(60, 5, 64, 9);       // a 25-tile pocket: unreachable
		constexpr game::tile_coord water_tile{.x = 115, .y = 15};
		synthetic.attributes[synthetic.index(water_tile.x, water_tile.y)] = game::map_flags::water;
		const std::array entries = {game::tile_coord{.x = 14, .y = 14}};
		const game::rock_pool pool = game::compute_rock_pool(synthetic, entries);
		constexpr game::rock_pool_counts reference{
			.wall_adjacent = 253, .reachable = 237, .not_choke = 234, .wide_enough = 168, .roomy = 168, .clear_of_entries = 104};
		check(pool.counts.wall_adjacent == reference.wall_adjacent && pool.counts.reachable == reference.reachable &&
		          pool.counts.not_choke == reference.not_choke && pool.counts.wide_enough == reference.wide_enough &&
		          pool.counts.roomy == reference.roomy &&
		          pool.counts.clear_of_entries == reference.clear_of_entries &&
		          static_cast<int>(pool.tiles.size()) == reference.clear_of_entries,
		      std::format("rocks: the pool filters match render_walkability.py (wall {} reach {} choke {} width {} room {} clear {})",
		                  pool.counts.wall_adjacent, pool.counts.reachable, pool.counts.not_choke,
		                  pool.counts.wide_enough, pool.counts.roomy, pool.counts.clear_of_entries));

		// The 3x3 clearance: a slanted two-wide gap (a window of edungeonlv1 around (166,147), cut at (155,138)) crosses none
		// of the four width axes, so the old width rule kept its tiles; the clearance drops the 7 that fit no 3x3 square.
		// Counts from render_walkability.py's narrow_rocks on the same layout, 2026-10-19.
		constexpr int slant_width = 27;
		constexpr int slant_height = 20;
		constexpr std::array<std::string_view, slant_height> slant_rows = {
			"#.....o########....########", ".......o########...########", "........o.######o.o########",
			"...........#####o..oo######", "........o#######o....oo####", ".......o..###..##o.....o###",
			"......o#...##...##o......##", ".....o.##...#D...##o...o.##", "....o#####..D.D####o..o####",
			"...o#######D.D..###o.o#####", "..o####.oo..D#...##o.o#####", "#.#####o.....##...#o.o#####",
			"####..o...o.####..o..o#####", "####.....o#######o....#####", "####o...o###ooooo..o#######",
			"####o..o###o.......########", "####o.o###........o########", "#..##D...##o......o########",
			"#...##....##oo.....########", "#....##....###o....########"};
		game::map_data slant;
		slant.internal_name = "self_test_rocks_slant";
		slant.width = slant_width;
		slant.height = slant_height;
		slant.tile_id.assign(static_cast<std::size_t>(slant_width * slant_height), 0);
		slant.attributes.assign(static_cast<std::size_t>(slant_width * slant_height), game::map_flags::blocked);
		for (int y = 0; y < slant_height; ++y)
		{
			for (int x = 0; x < slant_width; ++x)
			{
				if (slant_rows[static_cast<std::size_t>(y)][static_cast<std::size_t>(x)] != '#')
				{
					slant.attributes[slant.index(x, y)] = game::map_flags::none;
				}
			}
		}
		const game::rock_pool slant_pool = game::compute_rock_pool(slant, {});
		constexpr game::rock_pool_counts slant_reference{
			.wall_adjacent = 123, .reachable = 117, .not_choke = 115, .wide_enough = 66, .roomy = 59, .clear_of_entries = 59};
		const auto slant_holds = [&slant, &slant_pool](int x, int y)
		{ return std::ranges::binary_search(slant_pool.tiles, static_cast<int>(slant.index(x, y))); };
		check(slant_pool.counts.wide_enough == slant_reference.wide_enough && slant_pool.counts.roomy == slant_reference.roomy &&
		          slant_pool.counts.clear_of_entries == slant_reference.clear_of_entries &&
		          slant_pool.counts.wall_adjacent == slant_reference.wall_adjacent &&
		          slant_pool.counts.reachable == slant_reference.reachable &&
		          slant_pool.counts.not_choke == slant_reference.not_choke &&
		          !slant_holds(12, 8) && !slant_holds(11, 9) && !slant_holds(14, 8) && slant_holds(16, 2),
		      std::format("rocks: the 3x3 clearance drops a slanted two-wide gap the width rule kept (width {} room {})",
		                  slant_pool.counts.wide_enough, slant_pool.counts.roomy));
		const std::vector<std::uint8_t> cuts = game::rock_articulation_points(synthetic);
		const std::array door = {game::tile_coord{.x = 110, .y = 24}, game::tile_coord{.x = 110, .y = 25},
		                         game::tile_coord{.x = 110, .y = 26}, game::tile_coord{.x = 110, .y = 27},
		                         game::tile_coord{.x = 110, .y = 28}};
		constexpr int door_cut_count = 5;
		const bool door_cut = std::ranges::all_of(door, [&cuts, &synthetic](const game::tile_coord& tile)
		                                          { return cuts[synthetic.index(tile.x, tile.y)] != 0; });
		check(door_cut && std::ranges::count(cuts, std::uint8_t{1}) == door_cut_count,
		      "rocks: the articulation points are exactly the door and its two mouths (iterative Tarjan)");
		const auto in_pool = [&pool, &synthetic](int x, int y)
		{ return std::ranges::binary_search(pool.tiles, static_cast<int>(synthetic.index(x, y))); };
		check(in_pool(111, 24) && in_pool(102, 5) && !in_pool(114, 15) && !in_pool(121, 10) && !in_pool(60, 5) &&
		          !in_pool(5, 5) && !in_pool(100, 5),
		      "rocks: a wall tile's neighbour is in; water is no wall; a 2-wide corridor, a pocket, the entry room and a "
		      "corner are out");
		// The clearance is STRICTLY more than 50 tiles: an entry exactly 50 from a pool tile drops it, 51 keeps it.
		constexpr game::tile_coord edge_tile{.x = 111, .y = 24};
		const std::array at_clearance = {
			game::tile_coord{.x = edge_tile.x - game::rock_pool_entrance_clearance_tiles, .y = edge_tile.y}};
		const std::array past_clearance = {
			game::tile_coord{.x = edge_tile.x - game::rock_pool_entrance_clearance_tiles - 1, .y = edge_tile.y}};
		const auto pool_holds = [&synthetic](const game::rock_pool& candidate, game::tile_coord tile)
		{ return std::ranges::binary_search(candidate.tiles, static_cast<int>(synthetic.index(tile.x, tile.y))); };
		check(!pool_holds(game::compute_rock_pool(synthetic, at_clearance), edge_tile) &&
		          pool_holds(game::compute_rock_pool(synthetic, past_clearance), edge_tile),
		      "rocks: a tile exactly 50 tiles from an entry is out, 51 is in (strictly more than the clearance)");
		constexpr int reference_cap_density_50 = 2;
		constexpr int reference_cap_density_100 = 5;
		constexpr int standard_density = 50;
		constexpr int full_density = 100;

		// 2. THE CAP: floor(pool * density / 100 / 20).
		constexpr int dungeonlv2_pool = 8275; // dungeonlv2's pool by the render tool (3x3 clearance): 206 at density 50
		constexpr int dungeonlv2_cap = 206;
		check(game::rock_cap(static_cast<int>(pool.tiles.size()), standard_density) == reference_cap_density_50 &&
		          game::rock_cap(static_cast<int>(pool.tiles.size()), full_density) == reference_cap_density_100 &&
		          game::rock_cap(dungeonlv2_pool, standard_density) == dungeonlv2_cap && game::rock_cap(dungeonlv2_pool, 0) == 0,
		      "rocks: the cap is floor(pool * density / 2000) (104 -> 2 at 50, 5 at 100; 8275 -> 206 at 50; 0 at 0)");

		// DEAD SPOTS: a rock floods 4-way, so it is refused where the route past it survives only as a corner cut; a
		// station (8-way) is still allowed there. Wall column with a 2-tall gap; rock A fills the gap's lower tile and the
		// second rock B would sit at the right of its upper tile, leaving only the diagonal (6,6) -> (7,7).
		constexpr int squeeze_side = 13;
		constexpr int squeeze_wall_x = 6;
		constexpr int squeeze_gap_y = 6;
		game::map_data squeeze;
		squeeze.width = squeeze_side;
		squeeze.height = squeeze_side;
		squeeze.tile_id.assign(static_cast<std::size_t>(squeeze_side * squeeze_side), 0);
		squeeze.attributes.assign(static_cast<std::size_t>(squeeze_side * squeeze_side), game::map_flags::none);
		for (int wall_y = 0; wall_y < squeeze_side; ++wall_y)
		{
			squeeze.attributes[squeeze.index(squeeze_wall_x, wall_y)] = game::map_flags::blocked;
		}
		squeeze.attributes[squeeze.index(squeeze_wall_x, squeeze_gap_y)] = game::map_flags::none;
		squeeze.attributes[squeeze.index(squeeze_wall_x, squeeze_gap_y + 1)] = game::map_flags::none;
		const std::array<game::footprint_offset, 1> squeeze_single = {game::footprint_offset{.dx = 0, .dy = 0}};
		const bool first_rock_ok = !is_dead_spot(squeeze, squeeze_wall_x, squeeze_gap_y + 1, squeeze_single,
		                                         dead_spot_flood::four_way);
		squeeze.attributes[squeeze.index(squeeze_wall_x, squeeze_gap_y + 1)] = game::map_flags::blocked; // rock A placed
		const bool second_rock_refused = is_dead_spot(squeeze, squeeze_wall_x + 1, squeeze_gap_y, squeeze_single,
		                                              dead_spot_flood::four_way);
		const bool station_allowed = !is_dead_spot(squeeze, squeeze_wall_x + 1, squeeze_gap_y, squeeze_single,
		                                           dead_spot_flood::eight_way);
		const bool default_is_eight_way =
			!is_dead_spot(squeeze, squeeze_wall_x + 1, squeeze_gap_y, squeeze_single);
		check(first_rock_ok && second_rock_refused && station_allowed && default_is_eight_way,
		      "rocks: the second rock of a corner-squeeze pair is refused under the 4-way check; a station beside it "
		      "(8-way, the default) is still allowed");

		// The pure spawner rig: a 40x40 block of pool on a 100-wide map, tier tables of a tier-5 map, and a world that
		// takes every tile it is offered unless told otherwise.
		constexpr std::int64_t pure_map_id = self_test_ids::rocks_pure_map_id;
		constexpr int pure_width = 100;
		constexpr int block_low = 10;
		constexpr int block_high = 49;
		std::vector<int> block;
		for (int y = block_low; y <= block_high; ++y)
		{
			for (int x = block_low; x <= block_high; ++x)
			{
				block.push_back(y * pure_width + x);
			}
		}
		rock_tier_tables tables;
		// indexed by rock tier 1..rock_tier_max (slot 0 must stay empty)
		constexpr std::size_t tier_slots = hb::shared::schema::models::rock_tier_max + 1;
		tables.tier_weights = {{1, 250}, {2, 250}, {3, 250}, {4, 150}, {5, 100}};
		constexpr std::int64_t type_stride = 10; // tier t draws types t*10+1 and t*10+2
		for (const auto& [rock_tier, weight] : tables.tier_weights)
		{
			tables.gameobjects_by_tier[rock_tier] = {{rock_tier * type_stride + 1, 1}, {rock_tier * type_stride + 2, 1}};
		}
		const unix_time::unix_seconds epoch{std::chrono::seconds{1'800'000'000}};
		const auto placer_for = [pure_width](self_test_rock_world& fake) -> rock_place_fn
		{
			return [&fake, pure_width](int x, int y, std::int64_t gameobject_id) -> std::optional<std::uint32_t>
			{
				const int tile = y * pure_width + x;
				if (fake.refused.contains(tile))
				{
					return std::nullopt;
				}
				fake.type_at.insert_or_assign(tile, gameobject_id);
				return fake.next_id++;
			};
		};

		// 3. FRESH FILL to the cap, cluster decay and closure, a tier per rock, hits within R.
		constexpr int block_cap = 80; // density 100 on 1600 tiles
		constexpr int fill_runs = 20;
		constexpr std::uint64_t fill_seed = 1999;
		constexpr int largest_cluster = 5;
		constexpr std::size_t cluster_size_slots = largest_cluster + 1; // indexed by a cluster's rock count
		constexpr std::array<int, cluster_size_slots> chance_after_total = {0, 500, 250, 125, 62, 0};
		int hits = 0;
		int spawns = 0;
		int singles = 0;
		int clusters_seen = 0;
		bool filled_to_cap = true;
		bool decay_ok = true;
		bool types_known = true;
		bool mixed_cluster = false; // some cluster holds rocks of two tiers
		std::array<int, tier_slots> placed_by_tier{};
		bool hits_near = true;
		for (int run = 0; run < fill_runs; ++run)
		{
			row_id_sequence ids;
			static_cast<void>(ids.seed(0));
			rock_spawner spawner(pure_map_id, pure_width, block,
			                     game::rock_cap(static_cast<int>(block.size()), full_density), tables, &ids);
			self_test_rock_world fake;
			hb::shared::util::rng roll(fill_seed + static_cast<std::uint64_t>(run));
			const rock_boot_mode mode = spawner.restore(rock_saved_state{}, epoch, placer_for(fake));
			const int placed = spawner.tick(epoch, roll, placer_for(fake));
			filled_to_cap = filled_to_cap && mode == rock_boot_mode::fresh_fill && placed == block_cap &&
			                spawner.report(epoch).live == block_cap && spawner.tick(epoch, roll, placer_for(fake)) == 0;
			const std::vector<rock_spawner::cluster_view> clusters = spawner.self_test_clusters();
			spawns += placed;
			hits += placed - static_cast<int>(clusters.size());
			clusters_seen += static_cast<int>(clusters.size());
			for (const rock_spawner::cluster_view& cluster : clusters)
			{
				singles += cluster.total == 1 ? 1 : 0;
				decay_ok = decay_ok && cluster.total >= 1 && cluster.total <= largest_cluster &&
				           cluster.chance_permille == chance_after_total[static_cast<std::size_t>(cluster.total)];
				std::set<std::int64_t> cluster_tiers;
				for (const int tile : cluster.tiles)
				{
					// type t*10+1 or t*10+2 is tier t
					const std::int64_t rock_tier = fake.type_at.at(tile) / type_stride;
					const auto members = tables.gameobjects_by_tier.find(static_cast<int>(rock_tier));
					types_known = types_known && members != tables.gameobjects_by_tier.end() &&
					              std::ranges::any_of(members->second, [&fake, tile](const auto& member)
					                                  { return member.first == fake.type_at.at(tile); });
					if (types_known)
					{
						cluster_tiers.insert(rock_tier);
						++placed_by_tier[static_cast<std::size_t>(rock_tier)];
					}
					// every rock of a cluster of two or more lies within R of another of its rocks
					hits_near = hits_near && (cluster.tiles.size() == 1 ||
					                          std::ranges::any_of(cluster.tiles, [tile, pure_width](int other)
					                                              {
						                                              const int dx = other % pure_width - tile % pure_width;
						                                              const int dy = other / pure_width - tile / pure_width;
						                                              return other != tile &&
						                                                     dx * dx + dy * dy <= rock_cluster_radius_tiles *
						                                                                              rock_cluster_radius_tiles;
					                                              }));
				}
				mixed_cluster = mixed_cluster || cluster_tiers.size() > 1;
			}
		}
		check(filled_to_cap, "rocks: a map with no state fills to its cap on the first tick, and no further");
		check(decay_ok, "rocks: a cluster's chance halves per hit (500, 250, 125, 62) and closes under 50 after its fifth rock");
		check(types_known, "rocks: every rock is a type of a tier its map rolls");
		check(mixed_cluster, "rocks: the tiers inside one cluster can differ (each rock rolls its own)");
		{
			// the placed rocks themselves follow the weights (1,600 seeded rocks, each tier within 40 per mille)
			constexpr int placed_tolerance_permille = 40;
			bool placed_hold = placed_by_tier[0] == 0;
			std::string placed_shares;
			for (const auto& [rock_tier, weight] : tables.tier_weights)
			{
				const int permille = spawns > 0 ? placed_by_tier[static_cast<std::size_t>(rock_tier)] * rock_permille_scale / spawns : 0;
				placed_hold = placed_hold && std::abs(permille - weight) <= placed_tolerance_permille;
				placed_shares += std::format(" T{} {}/{}", rock_tier, permille, weight);
			}
			check(placed_hold, std::format("rocks: the placed rocks' tiers follow the cumulative weights:{}", placed_shares));
		}
		check(hits_near, "rocks: a cluster hit lands within R = 4 tiles of a rock of that cluster");

		// 4. ONE ROLL PER SPAWN: hits stay under P (the reference's single-roll fills average 0.37; rolling every open
		// cluster each spawn averages 0.76).
		constexpr double single_roll_ceiling = 0.5;
		constexpr double single_roll_floor = 0.2;
		const double hit_share = spawns > 0 ? static_cast<double>(hits) / static_cast<double>(spawns) : 0.0;
		check(hit_share > single_roll_floor && hit_share < single_roll_ceiling,
		      std::format("rocks: one roll against one open cluster per spawn ({} hits in {} spawns, {} clusters, {} single)",
		                  hits, spawns, clusters_seen, singles));

		// 5. THE TIER ROLL follows the weights (seeded, 20,000 draws, each tier within 15 per mille).
		{
			row_id_sequence ids;
			static_cast<void>(ids.seed(0));
			const rock_spawner spawner(pure_map_id, pure_width, block, block_cap, tables, &ids);
			hb::shared::util::rng roll(fill_seed);
			constexpr int draws = 20'000;
			constexpr int tolerance_permille = 15;
			std::array<int, tier_slots> counts{};
			for (int draw = 0; draw < draws; ++draw)
			{
				++counts[static_cast<std::size_t>(spawner.self_test_roll_tier(roll))];
			}
			bool weights_hold = counts[0] == 0;
			std::string shares;
			for (const auto& [rock_tier, weight] : tables.tier_weights)
			{
				const int permille = counts[static_cast<std::size_t>(rock_tier)] * rock_permille_scale / draws;
				weights_hold = weights_hold && std::abs(permille - weight) <= tolerance_permille;
				shares += std::format(" T{} {}/{}", rock_tier, permille, weight);
			}
			check(weights_hold, std::format("rocks: a tier-5 map's per-rock tier roll follows the cumulative weights:{}", shares));
		}

		// 6. THE TILE COOLDOWN: a one-tile pool, cap 1. Mined, the tile is barred for 24 h; the 2 h respawn waits on it.
		{
			row_id_sequence ids;
			static_cast<void>(ids.seed(0));
			const int only_tile = block.front();
			rock_spawner spawner(pure_map_id, pure_width, {only_tile}, 1, tables, &ids);
			self_test_rock_world fake;
			hb::shared::util::rng roll(fill_seed);
			static_cast<void>(spawner.restore(rock_saved_state{}, epoch, placer_for(fake)));
			static_cast<void>(spawner.tick(epoch, roll, placer_for(fake)));
			const std::optional<std::uint32_t> rock = spawner.self_test_rock_at(only_tile % pure_width, only_tile / pure_width);
			static_cast<void>(spawner.take_writes());
			const bool mined = rock.has_value() && spawner.mined(*rock, epoch);
			const std::vector<rock_write> writes = spawner.take_writes();
			const std::array expected_kinds = {rock_write_kind::rock_remove, rock_write_kind::cluster_remove,
			                                   rock_write_kind::cooldown_put, rock_write_kind::respawn_put};
			const bool journal_ok =
				writes.size() == expected_kinds.size() &&
				std::ranges::equal(writes, expected_kinds, {}, &rock_write::kind) &&
				writes[2].at == epoch + rock_tile_cooldown && writes[3].at == epoch + rock_respawn_delay;
			const int x = only_tile % pure_width;
			const int y = only_tile / pure_width;
			constexpr std::chrono::seconds one_second{1};
			const bool barred = !spawner.self_test_tile_free(x, y, epoch + rock_tile_cooldown - one_second) &&
			                    spawner.self_test_tile_free(x, y, epoch + rock_tile_cooldown);
			const int at_respawn = spawner.tick(epoch + rock_respawn_delay, roll, placer_for(fake));
			const rock_spawner_report waiting = spawner.report(epoch + rock_respawn_delay);
			const int at_cooldown = spawner.tick(epoch + rock_tile_cooldown, roll, placer_for(fake));
			check(mined && journal_ok && barred && at_respawn == 0 && waiting.live == 0 && waiting.pending_respawns == 1 &&
			          waiting.cooling_tiles == 1 && at_cooldown == 1 && spawner.report(epoch + rock_tile_cooldown).live == 1,
			      std::format("rocks: a mined tile cools 24 h (the 2 h respawn waits on it, placing {} then {}); the journal "
			                  "removes the rock and its cluster, then writes the cooldown and the respawn",
			                  at_respawn, at_cooldown));
		}

		// A tile the world refuses (a body, a dead_spot) is passed over for the next free one.
		{
			row_id_sequence ids;
			static_cast<void>(ids.seed(0));
			rock_spawner spawner(pure_map_id, pure_width, {block[0], block[1]}, 1, tables, &ids);
			self_test_rock_world fake;
			fake.refused.insert(block[0]);
			hb::shared::util::rng roll(fill_seed);
			static_cast<void>(spawner.restore(rock_saved_state{}, epoch, placer_for(fake)));
			const int placed = spawner.tick(epoch, roll, placer_for(fake));
			check(placed == 1 && fake.type_at.size() == 1 && fake.type_at.contains(block[1]),
			      "rocks: a tile the world refuses is passed over for another free pool tile");
		}

		// 7. THE BOOT DECISION and the restore.
		check(rock_spawner::boot_mode_for(0, 0) == rock_boot_mode::fresh_fill &&
		          rock_spawner::boot_mode_for(1, 0) == rock_boot_mode::restore &&
		          rock_spawner::boot_mode_for(0, 1) == rock_boot_mode::restore,
		      "rocks: no cooling tile and no live rock fills at once; either one restores and continues");
		{
			constexpr std::int64_t stored_cluster = 7;
			constexpr int stored_chance = 250;
			constexpr int restore_cap = 3;
			constexpr std::chrono::hours an_hour{1};
			constexpr std::chrono::seconds overdue{10};
			constexpr std::int64_t stored_type_tier = 2;
			constexpr std::int64_t stored_type = stored_type_tier * type_stride + 1;
			constexpr std::int64_t overdue_respawn = 41;
			constexpr std::int64_t next_respawn = 42;
			constexpr std::int64_t latest_respawn = 43; // past the cap of 3 with the live rock: trimmed
			constexpr std::int64_t stale_respawn = 44;
			const int rock_x = block_low;
			const int rock_y = block_low;
			rock_saved_state saved;
			saved.clusters = {{stored_cluster, stored_chance}};
			saved.rocks = {rock_saved_state::rock_row{.x = rock_x, .y = rock_y, .gameobject_id = stored_type,
			                                          .cluster_id = stored_cluster, .spawned_at = epoch - an_hour},
			               rock_saved_state::rock_row{.x = 0, .y = 0, .gameobject_id = stored_type,
			                                          .cluster_id = stored_cluster, .spawned_at = epoch - an_hour}}; // off the pool
			saved.cooldowns = {rock_saved_state::cooldown_row{.x = rock_x + 1, .y = rock_y, .available_at = epoch + an_hour},
			                   rock_saved_state::cooldown_row{.x = rock_x + 2, .y = rock_y, .available_at = epoch - overdue}};
			saved.respawns = {rock_saved_state::respawn_row{.id = overdue_respawn, .due_at = epoch - overdue},
			                  rock_saved_state::respawn_row{.id = next_respawn, .due_at = epoch + an_hour},
			                  rock_saved_state::respawn_row{.id = latest_respawn, .due_at = epoch + an_hour + an_hour}};
			row_id_sequence ids;
			static_cast<void>(ids.seed(latest_respawn));
			rock_spawner spawner(pure_map_id, pure_width, block, restore_cap, tables, &ids);
			self_test_rock_world fake;
			hb::shared::util::rng roll(fill_seed);
			const rock_boot_mode mode = spawner.restore(saved, epoch, placer_for(fake));
			const rock_spawner_report restored = spawner.report(epoch);
			const std::vector<rock_write> boot_writes = spawner.take_writes();
			const auto wrote = [&boot_writes](rock_write_kind kind, int x, int y, std::int64_t respawn_id)
			{
				return std::ranges::any_of(boot_writes, [kind, x, y, respawn_id](const rock_write& write)
				                           { return write.kind == kind && write.x == x && write.y == y &&
				                                    write.respawn_id == respawn_id; });
			};
			const bool boot_ok = mode == rock_boot_mode::restore && restored.live == 1 && restored.cooling_tiles == 1 &&
			                     restored.pending_respawns == 2 && wrote(rock_write_kind::rock_remove, 0, 0, 0) &&
			                     wrote(rock_write_kind::cooldown_remove, rock_x + 2, rock_y, 0) &&
			                     wrote(rock_write_kind::respawn_remove, 0, 0, latest_respawn) && !fake.type_at.contains(0);
			const int fired = spawner.tick(epoch, roll, placer_for(fake));
			const rock_spawner_report after = spawner.report(epoch);
			const std::vector<rock_spawner::cluster_view> clusters = spawner.self_test_clusters();
			const bool kept_cluster = std::ranges::any_of(clusters, [](const rock_spawner::cluster_view& cluster)
			                                              { return cluster.id == stored_cluster; });
			const bool ids_past = std::ranges::all_of(clusters, [](const rock_spawner::cluster_view& cluster)
			                                          { return cluster.id == stored_cluster || cluster.id > stored_cluster; });
			check(boot_ok && fired == 1 && after.live == 2 && after.pending_respawns == 1 && kept_cluster && ids_past,
			      std::format("rocks: restore keeps the live rock and its cluster 7, drops the rock off the "
			                  "pool and the expired cooldown, trims the respawns to the cap, then fires the overdue one "
			                  "({} live, {} cooling, {} waiting; {} fired)",
			                  restored.live, restored.cooling_tiles, restored.pending_respawns, fired));

			// A stored rock the world refuses at boot frees its slot for the normal 2 h respawn, not at once.
			rock_saved_state refused;
			refused.clusters = {{stored_cluster, stored_chance}};
			refused.rocks = {rock_saved_state::rock_row{.x = rock_x, .y = rock_y, .gameobject_id = stored_type,
			                                            .cluster_id = stored_cluster, .spawned_at = epoch - an_hour},
			                 rock_saved_state::rock_row{.x = rock_x + 1, .y = rock_y, .gameobject_id = stored_type,
			                                            .cluster_id = stored_cluster, .spawned_at = epoch - an_hour}};
			rock_spawner held(pure_map_id, pure_width, block, restore_cap, tables, &ids);
			self_test_rock_world held_world;
			held_world.refused.insert(rock_y * pure_width + rock_x + 1);
			const rock_boot_mode held_mode = held.restore(refused, epoch, placer_for(held_world));
			const rock_spawner_report held_state = held.report(epoch);
			const int held_placed = held.tick(epoch, roll, placer_for(held_world)); // the cap's third slot fills now
			check(held_mode == rock_boot_mode::restore && held_state.live == 1 && held_state.pending_respawns == 1 &&
			          held_state.next_respawn == epoch + rock_respawn_delay && held_placed == 1 &&
			          held.report(epoch).pending_respawns == 1,
			      "rocks: a stored rock refused at boot waits the 2 h respawn; only the slot never stored fills at once");

			rock_saved_state stale;
			stale.respawns = {rock_saved_state::respawn_row{.id = stale_respawn, .due_at = epoch + an_hour}};
			rock_spawner fresh(pure_map_id, pure_width, block, restore_cap, tables, &ids);
			self_test_rock_world fresh_world;
			const rock_boot_mode fresh_mode = fresh.restore(stale, epoch, placer_for(fresh_world));
			const std::vector<rock_write> fresh_writes = fresh.take_writes();
			const int fresh_placed = fresh.tick(epoch, roll, placer_for(fresh_world));
			check(fresh_mode == rock_boot_mode::fresh_fill && fresh_writes.size() == 1 &&
			          fresh_writes.front().kind == rock_write_kind::respawn_remove && fresh_placed == restore_cap,
			      "rocks: a map with neither cooling tiles nor live rocks forgets its waiting respawns and fills now");
		}

		// 8. THE HOOK in a world: a rock placed through the world's checks, mined through deplete_resource_node.
		constexpr int field_half = 4;
		constexpr std::int64_t rock_type = self_test_ids::rocks_rock_type;
		constexpr std::uint16_t rock_display = 1; // any art id: nothing draws in a test
		constexpr int rock_hits = 3;
		constexpr int rock_tile_offset = 2;
		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "rocks: the catalogs load and a map has clear ground");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const gameobject_catalog served = maps.gameobjects();
		gameobject_catalog with_rock = served;
		gameobject_definition rock_definition;
		rock_definition.display_id = rock_display;
		rock_definition.category = game::gameobject_category::resource;
		rock_definition.footprint = {game::footprint_offset{.dx = 0, .dy = 0}};
		rock_definition.resource = gameobject_resource_rule{.hits_to_deplete = rock_hits}; // no strike lands in this test
		with_rock.self_test_define(rock_type, rock_definition);
		static_cast<void>(maps.replace_gameobjects(with_rock));
		const std::int64_t map_id = field->identity.id;
		const game::map_data* tiles = maps.map_of(map_id);
		const game::tile_coord spot{.x = field->centre.x + rock_tile_offset, .y = field->centre.y};
		rock_tier_tables rig_tables;
		rig_tables.tier_weights = {{1, rock_permille_scale}};
		rig_tables.gameobjects_by_tier[1] = {{rock_type, 1}};
		static_cast<void>(sim.m_rock_respawn_ids.seed(0));
		sim.m_rock_spawners.clear();
		sim.m_rock_spawners.emplace_back(map_id, tiles != nullptr ? tiles->width : 0,
		                                 std::vector<int>{spot.y * (tiles != nullptr ? tiles->width : 0) + spot.x}, 1,
		                                 rig_tables, &sim.m_rock_respawn_ids);
		static_cast<void>(sim.m_rock_spawners.front().restore(rock_saved_state{}, epoch, sim.rock_placer(map_id)));
		sim.tick_rock_spawners(epoch);
		const std::optional<std::uint32_t> placed = sim.m_rock_spawners.front().self_test_rock_at(spot.x, spot.y);
		const auto node = placed.has_value() ? sim.m_resource_nodes.find(*placed) : sim.m_resource_nodes.end();
		const bool on_map = placed.has_value() && maps.is_resource_node(*placed) && node != sim.m_resource_nodes.end() &&
		                    node->second.rock_map_id == map_id && node->second.hits_left >= hb::shared::game::resource_min_charges &&
		                    node->second.hits_left <= rock_hits && tiles != nullptr &&
		                    tiles->is_object_blocked(spot.x, spot.y);
		check(on_map, "rocks: the spawner's rock is a resource node on the map, blocking its tile, with its type's hits");
		if (placed.has_value())
		{
			sim.deplete_resource_node(*placed, sim.m_now_seconds);
		}
		const rock_spawner_report mined = sim.m_rock_spawners.front().report(unix_time::now_unix_seconds());
		check(placed.has_value() && !maps.is_resource_node(*placed) && !sim.m_resource_nodes.contains(*placed) &&
		          tiles != nullptr && !tiles->is_object_blocked(spot.x, spot.y) && mined.live == 0 &&
		          mined.pending_respawns == 1 && mined.cooling_tiles == 1,
		      "rocks: a depleted rock leaves the map through the resource path; its spawner cools the tile and holds the "
		      "slot for the respawn");

		// The live catalog back as it was.
		sim.m_rock_spawners.clear();
		static_cast<void>(maps.replace_gameobjects(served));
		return check.ok();
	}

} // namespace hb::server

#endif
