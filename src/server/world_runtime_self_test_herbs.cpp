#include "world_runtime.h"
#include "world_runtime_self_test_ids.h"

#include "shared/game/direction.h"
#include "shared/game/gameobject.h"
#include "shared/game/herbalism.h"
#include "shared/game/item.h"
#include "shared/game/profession.h"
#include "shared/game/tile_flags.h"
#include "shared/util/self_test.h"
#include "shared/util/units.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// HB-0815: herbalism - the herb pools on a synthetic map (each group's rule, the exclusions, disjoint groups, the
// underground and no-grass variants), the cap, the boot fill and spacing, berry clusters and their rejoin, claims, the
// respawn in area and its fallback, the weighted herb and variant pick, the three messages' wire, and in a world rig
// every gate, each cancel, the yield, the ruin, the gain and the viewers' motion bundle. Debug builds only.
//
// Fixture ids (unique across the self-tests; grep 990xxx / 990'xxx before adding one):
//   990'815 - the rig's herb gameobject type, its herb and its item
//   990'816 - the rig's weapon item
//   990'817 - the synthetic map id of the pure spawner tests (no hb_world row; the spawner never reads it)
//   990'818 - the plant id the fishing suite's cast-ends-a-pick check names (world_runtime_self_test_fishing.cpp)

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	namespace
	{

		namespace game = hb::shared::game;
		namespace net = hb::shared::net;

		constexpr std::int64_t pure_map_id = self_test_ids::herbs_pure_map_id;
		constexpr std::uint64_t spawner_seed = 815;
		constexpr std::uint16_t grass_tile_id = 7;
		constexpr std::uint16_t bare_tile_id = 0;
		constexpr double epoch = 10'000.0;
		// The pick's wait in the world clock's seconds.
		constexpr double gather_seconds =
			static_cast<double>(game::herb_gather_ms) / hb::shared::units::milliseconds_per_second;
		// Skill and progress folded into one rising number: a point outweighs any progress toward the next.
		constexpr std::uint64_t skill_weight = 1'000'000;

		// A stand-in world: takes every tile it is offered, except the refused ones, and remembers what went where.
		struct herb_test_world
		{
			std::uint32_t next_id = 1;
			std::unordered_map<std::uint32_t, std::int64_t> type_of; // object id -> gameobject placed
			std::unordered_set<int> refused;                         // tiles (y * width + x) it turns down
			int width = 0;
		};

		herb_place_fn placer_for(herb_test_world& world)
		{
			return [&world](int x, int y, std::int64_t gameobject_id) -> std::optional<std::uint32_t>
			{
				if (world.refused.contains(y * world.width + x))
				{
					return std::nullopt;
				}
				const std::uint32_t id = world.next_id++;
				world.type_of.insert_or_assign(id, gameobject_id);
				return id;
			};
		}

		// The group a pool tile joined, or nullopt.
		std::optional<game::herb_group> group_at(const herb_pools& pools, const game::map_data& map, int x, int y)
		{
			const int tile = static_cast<int>(map.index(x, y));
			for (std::size_t group = 0; group < herb_group_count; ++group)
			{
				if (std::ranges::binary_search(pools.by_group[group], tile))
				{
					return static_cast<game::herb_group>(static_cast<std::int64_t>(group) + game::herb_group_first);
				}
			}
			return std::nullopt;
		}

		herb_pools whole_map_pool(int width, int height, game::herb_group group)
		{
			herb_pools pools;
			std::vector<int>& tiles = pools.by_group[herb_group_index(group)];
			for (int tile = 0; tile < width * height; ++tile)
			{
				tiles.push_back(tile);
			}
			return pools;
		}

		int chebyshev_of(int width, int a, int b)
		{
			return game::chebyshev_distance(a % width, a / width, b % width, b / width);
		}

	} // namespace

	bool world_runtime::self_test_herbs(hb::shared::db::database& world, map_service& maps)
	{
		hb::shared::util::self_test_checks check;

		// 1. THE CONSTANTS AND THE WIRE: ids, notices, sizes, round trips, trailing bytes.
		check(static_cast<int>(net::message_id::herb_gather_cancel_request) == 0x023D &&
		          static_cast<int>(net::message_id::herb_gather_state) == 0x023E &&
		          static_cast<int>(net::message_id::herb_gather_motions) == 0x023F &&
		          static_cast<int>(net::notice_code::herb_weapon_equipped) == 73 &&
		          static_cast<int>(net::notice_code::herb_bag_full) == 74 &&
		          static_cast<int>(net::notice_code::herb_in_use) == 75 &&
		          static_cast<int>(game::gameobject_action::gather) == 4 && game::profession_herbalism_id == 5 &&
		          static_cast<int>(game::item_sub_type::herb) == 38 && static_cast<int>(game::material_type::plant) == 12 &&
		          game::herb_group_first == 1 && game::herb_group_last == 5,
		      "herb wire: ids 0x023D..0x023F in every build, notices 73..75, gather 4, Herbalism 5, sub-type 38, plant 12");
		check(game::herb_success_permille(1) == 200 && game::herb_success_permille(400) == 800 &&
		          game::herb_gather_ms == 2000 && game::herb_gather_range_tiles == 1 &&
		          game::herb_respawn_seconds_min == 900 && game::herb_respawn_seconds_max == 1800,
		      "herb rules: 20% at skill 1, 80% at 400, a 2 s pick from range 1, a respawn within 15-30 min");
		const net::message cancel_wire = net::herb_gather_cancel_request{}.serialize();
		net::herb_gather_state state_out;
		state_out.state = net::herb_gather_phase::gathered;
		state_out.reason = net::herb_gather_end_reason::gone;
		state_out.object_id = 0xA1B2C3D4;
		state_out.item_id = 0x01020304;
		state_out.qty = 0xBEEF;
		state_out.gather_ms = 2000;
		const net::message state_wire = state_out.serialize();
		const std::optional<net::herb_gather_state> state_back = net::herb_gather_state::deserialize(state_wire);
		net::herb_gather_motions motions_out;
		motions_out.entries = {
			net::herb_gather_motion_entry{.entity_id = 7, .phase = net::herb_motion_phase::hold, .direction = 3},
			net::herb_gather_motion_entry{.entity_id = 0xFFFFFFFF, .phase = net::herb_motion_phase::finish, .direction = 7}};
		const net::message motions_wire = motions_out.serialize();
		const std::optional<net::herb_gather_motions> motions_back = net::herb_gather_motions::deserialize(motions_wire);
		constexpr std::size_t state_bytes = 14;
		constexpr std::size_t motion_entry_bytes = 6;
		check(cancel_wire.payload.size() == net::message_id_size &&
		          net::herb_gather_cancel_request::deserialize(cancel_wire).has_value() &&
		          state_wire.payload.size() == net::message_id_size + state_bytes && state_back.has_value() &&
		          *state_back == state_out &&
		          motions_wire.payload.size() == net::message_id_size + 1 + 2 * motion_entry_bytes &&
		          motions_back.has_value() && motions_back->entries == motions_out.entries,
		      "herb wire: cancel is empty, herb_gather_state 14 bytes, herb_gather_motions 1 + 6 per entry; all round-trip");
		bool trailing_refused = true;
		for (net::message wire : {cancel_wire, state_wire, motions_wire})
		{
			wire.payload.push_back(0);
			trailing_refused = trailing_refused && !net::herb_gather_cancel_request::deserialize(wire).has_value() &&
			                   !net::herb_gather_state::deserialize(wire).has_value() &&
			                   !net::herb_gather_motions::deserialize(wire).has_value();
		}
		check(trailing_refused, "herb wire: a trailing byte is refused on all three");

		// 2. THE GRASS FILE (C.1).
		const std::optional<herb_ground> ground_read =
			parse_herb_ground(R"({"version": 1, "min_share_permille": 500, "tiles": [3, 7, 65535]})", "self-test");
		check(ground_read.has_value() && ground_read->is_grass(3) && ground_read->is_grass(grass_tile_id) &&
		          ground_read->is_grass(65535) && !ground_read->is_grass(4) && ground_read->min_share_permille == 500 &&
		          !parse_herb_ground(R"({"version": 2, "min_share_permille": 500, "tiles": []})", "self-test").has_value() &&
		          !parse_herb_ground(R"({"version": 1, "min_share_permille": 500, "tiles": [65536]})", "self-test").has_value() &&
		          !parse_herb_ground(R"({"version": 1, "tiles": []})", "self-test").has_value() &&
		          !parse_herb_ground("{not json", "self-test").has_value(),
		      "herb ground: the version 1 file reads its tile ids; another version, an id past u16, a missing field "
		      "or broken json is refused");

		// 3. THE POOLS on a synthetic 64 x 64 map: grass west of x 32, bare east of it.
		constexpr int side = 64;
		constexpr int grass_columns = 32;
		game::map_data synthetic;
		synthetic.internal_name = "self_test_herbs";
		synthetic.width = side;
		synthetic.height = side;
		synthetic.tile_id.assign(static_cast<std::size_t>(side * side), bare_tile_id);
		synthetic.attributes.assign(static_cast<std::size_t>(side * side), game::map_flags::none);
		for (int y = 0; y < side; ++y)
		{
			for (int x = 0; x < grass_columns; ++x)
			{
				synthetic.tile_id[synthetic.index(x, y)] = grass_tile_id;
			}
		}
		for (int x = 8; x <= 10; ++x)
		{
			synthetic.attributes[synthetic.index(x, 8)] = game::map_flags::blocked; // a wall in the meadow
		}
		constexpr int pocket_low = 55;
		constexpr int pocket_high = 61;
		for (int y = pocket_low; y <= pocket_high; ++y)
		{
			for (int x = pocket_low; x <= pocket_high; ++x)
			{
				if (x == pocket_low || x == pocket_high || y == pocket_low || y == pocket_high)
				{
					synthetic.attributes[synthetic.index(x, y)] = game::map_flags::blocked; // a walled 5 x 5 pocket
				}
			}
		}
		static_cast<void>(game::set_tile_flag(synthetic, 3, 3, game::tile_flag::farm));
		herb_ground meadow;
		meadow.grass_ids.assign(herb_ground_id_count, 0);
		meadow.grass_ids[grass_tile_id] = 1;
		herb_terrain terrain;
		terrain.map = &synthetic;
		terrain.ground = &meadow;
		terrain.tree_anchors = {game::tile_coord{.x = 48, .y = 20}, game::tile_coord{.x = 16, .y = 40},
		                        game::tile_coord{.x = 18, .y = 40}};
		terrain.tree_tiles = terrain.tree_anchors;
		terrain.building_tiles = {game::tile_coord{.x = 24, .y = 4}};
		terrain.object_anchors = {game::tile_coord{.x = 48, .y = 20}, game::tile_coord{.x = 16, .y = 40},
		                          game::tile_coord{.x = 18, .y = 40}, game::tile_coord{.x = 24, .y = 4},
		                          game::tile_coord{.x = 20, .y = 20}};
		terrain.entry_tiles = {game::tile_coord{.x = 5, .y = 30}};
		terrain.fixed_spawn_points = {game::tile_coord{.x = 12, .y = 55}};
		const herb_pools pools = compute_herb_pools(terrain);
		const auto is = [&pools, &synthetic](int x, int y, std::optional<game::herb_group> expected)
		{ return group_at(pools, synthetic, x, y) == expected; };
		using game::herb_group;
		check(is(9, 9, herb_group::root) && is(9, 10, herb_group::root) && is(17, 42, herb_group::root) &&
		          is(9, 11, herb_group::flower),
		      "herb pools: grass within 1-2 tiles of a wall or a tree is a root; three tiles off is meadow");
		check(is(47, 18, herb_group::mushroom) && is(50, 17, herb_group::mushroom) && is(48, 21, std::nullopt) &&
		          is(51, 18, std::nullopt),
		      "herb pools: the 5 x 4 box at and north of a tree is mushroom shade; south of it or 3 to the side is not");
		check(is(17, 45, herb_group::berry) && is(17, 47, herb_group::flower) && is(5, 50, herb_group::flower),
		      "herb pools: grass 3-5 tiles from the nearest of two trees is a forest edge (berry); farther is meadow");
		check(is(24, 6, std::nullopt) && is(24, 7, herb_group::flower) && is(5, 34, std::nullopt) &&
		          is(8, 33, herb_group::flower) && is(13, 55, std::nullopt) && is(14, 55, herb_group::flower) &&
		          is(3, 3, std::nullopt) && is(3, 5, herb_group::flower) && is(20, 20, std::nullopt) &&
		          is(20, 22, herb_group::flower) && is(58, 58, std::nullopt),
		      "herb pools: a building's 2-tile yard, a 4-tile circle round an entry, an NPC's neighbours, a farm tile, "
		      "an object anchor and a walled pocket under 100 tiles are all kept clear");
		std::set<int> seen;
		std::size_t joined = 0;
		for (const std::vector<int>& group_tiles : pools.by_group)
		{
			seen.insert(group_tiles.begin(), group_tiles.end());
			joined += group_tiles.size();
		}
		check(seen.size() == joined && static_cast<int>(joined) <= pools.counts.eligible &&
		          pools.by_group[herb_group_index(herb_group::glowcap)].empty(),
		      std::format("herb pools: the groups are disjoint and above ground no tile is a glowcap ({} of {} eligible "
		                  "joined a group)",
		                  joined, pools.counts.eligible));
		herb_terrain cave = terrain;
		cave.underground = true;
		const herb_pools cave_pools = compute_herb_pools(cave);
		const auto in_cave = [&cave_pools, &synthetic](int x, int y, std::optional<herb_group> expected)
		{ return group_at(cave_pools, synthetic, x, y) == expected; };
		check(in_cave(9, 9, herb_group::glowcap) && in_cave(9, 10, herb_group::root) && in_cave(47, 18, std::nullopt),
		      "herb pools: underground, a floor tile beside a wall is a glowcap and tree shade grows no mushroom");
		herb_terrain bare = terrain;
		bare.ground = nullptr;
		const herb_pools bare_pools = compute_herb_pools(bare);
		check(group_at(bare_pools, synthetic, 5, 50) == std::nullopt &&
		          group_at(bare_pools, synthetic, 47, 18) == herb_group::mushroom &&
		          bare_pools.by_group[herb_group_index(herb_group::flower)].empty(),
		      "herb pools: with no grass file the grass groups are empty; shade still grows mushrooms");

		// 4. THE CAP (C.5).
		check(herb_group_cap(5'000, 100) == 100 && herb_group_cap(10'000, 50) == 100 &&
		          herb_group_cap(2'000'000, 100) == herb_group_cap_max && herb_group_cap(49, 100) == 0 &&
		          herb_group_cap(5'000, 0) == 0,
		      "herb cap: pool x density / 5000, at most 300 per group");

		// 5. THE FILL, spacing, claims and the respawn in its area.
		const herb_kind flower_kind{.herb_id = 1, .group = herb_group::flower, .spawn_weight = 1, .gameobject_ids = {101}};
		const herb_kind berry_kind{.herb_id = 2, .group = herb_group::berry, .spawn_weight = 1, .gameobject_ids = {201}};
		constexpr int full_density = 100;
		constexpr int field_cap = side * side * full_density / (herb_density_scale * herb_pool_fraction_divisor);
		{
			hb::shared::util::rng roll(spawner_seed);
			herb_test_world fake;
			fake.width = side;
			herb_spawner spawner(pure_map_id, side, side, whole_map_pool(side, side, herb_group::flower), full_density,
			                     {flower_kind, berry_kind});
			const int placed = spawner.tick(epoch, roll, placer_for(fake));
			const std::vector<int> live = spawner.self_test_live_tiles(herb_group::flower);
			bool spaced = true;
			for (std::size_t a = 0; a < live.size(); ++a)
			{
				for (std::size_t b = a + 1; b < live.size(); ++b)
				{
					spaced = spaced && chebyshev_of(side, live[a], live[b]) > herb_live_spacing_tiles;
				}
			}
			const herb_spawner_report filled = spawner.report();
			check(placed == field_cap && static_cast<int>(live.size()) == field_cap &&
			          filled.cap[herb_group_index(herb_group::flower)] == field_cap &&
			          filled.cap[herb_group_index(herb_group::berry)] == 0 && spaced &&
			          spawner.tick(epoch + 1.0, roll, placer_for(fake)) == 0,
			      std::format("herb fill: the first tick fills the group to its cap ({} of {}), no two plants touch, a "
			                  "group with an empty pool caps at 0, and the next tick adds nothing",
			                  placed, field_cap));
			const std::optional<std::uint32_t> first = spawner.self_test_plant_at(live.front() % side, live.front() / side);
			constexpr std::uint32_t picker = 0x7F000815;
			constexpr std::uint32_t other_picker = 0x7F000816;
			const bool claimed = first.has_value() && spawner.claim(*first, picker) && spawner.claimant(*first) == picker;
			if (first.has_value())
			{
				spawner.release(*first, other_picker);
			}
			const bool kept = first.has_value() && spawner.claimant(*first) == picker;
			if (first.has_value())
			{
				spawner.release(*first, picker);
			}
			check(claimed && kept && first.has_value() && spawner.claimant(*first) == 0 &&
			          !spawner.claim(0xDEAD, picker) && spawner.herb_of(*first) == flower_kind.herb_id,
			      "herb claims: a claim holds until its own holder releases it; an unknown plant takes none");

			// Used: the slot waits 900-1800 s, then a new spot in the SAME area, never the tile just used.
			const int used_tile = live.front();
			const int used_area = spawner.area_of(used_tile);
			check(first.has_value() && spawner.used(*first, roll) && !spawner.owns(*first) && !spawner.used(*first, roll),
			      "herb respawn: a used plant leaves the spawner once");
			const std::vector<double> due = spawner.self_test_due_times();
			const double last_tick = epoch + 1.0; // the clock of the spawner's latest tick
			const bool due_in_window = due.size() == 1 && due.front() >= game::herb_respawn_seconds_min &&
			                           due.front() <= game::herb_respawn_seconds_max;
			const int early = due_in_window ? spawner.tick(last_tick + due.front() - 1.0, roll, placer_for(fake)) : -1;
			const int on_time = due_in_window ? spawner.tick(last_tick + due.front(), roll, placer_for(fake)) : -1;
			const std::vector<int> after = spawner.self_test_live_tiles(herb_group::flower);
			std::vector<int> fresh;
			std::ranges::set_difference(after, live, std::back_inserter(fresh));
			check(due_in_window && early == 0 && on_time == 1 && fresh.size() == 1 &&
			          spawner.area_of(fresh.front()) == used_area && fresh.front() != used_tile,
			      "herb respawn: due 15-30 min after the use, it returns at a new tile of the same 32 x 32 area");

			// An area with no free tile retries each minute; after 5 failed tries any free tile of the map takes it.
			const int moved_tile = fresh.front();
			const std::optional<std::uint32_t> moved = spawner.self_test_plant_at(moved_tile % side, moved_tile / side);
			for (int tile = 0; tile < side * side; ++tile)
			{
				if (spawner.area_of(tile) == spawner.area_of(moved_tile))
				{
					fake.refused.insert(tile);
				}
			}
			static_cast<void>(moved.has_value() && spawner.used(*moved, roll));
			double clock = last_tick + (due_in_window ? due.front() : 0.0); // the spawner's latest tick
			clock += spawner.self_test_due_times().empty() ? 0.0 : spawner.self_test_due_times().back();
			int failed_tries = 0;
			for (int attempt = 0; attempt < herb_area_retries; ++attempt)
			{
				failed_tries += spawner.tick(clock, roll, placer_for(fake)) == 0 ? 1 : 0;
				clock += herb_retry_seconds;
			}
			const int fallback = spawner.tick(clock, roll, placer_for(fake));
			std::vector<int> elsewhere;
			const std::vector<int> settled = spawner.self_test_live_tiles(herb_group::flower);
			std::ranges::set_difference(settled, after, std::back_inserter(elsewhere));
			check(moved.has_value() && failed_tries == herb_area_retries && fallback == 1 && elsewhere.size() == 1 &&
			          spawner.area_of(elsewhere.front()) != spawner.area_of(moved_tile) &&
			          spawner.report().live[herb_group_index(herb_group::flower)] == field_cap,
			      "herb respawn: an area whose tiles all refuse retries 5 times, a minute apart, then the map takes the "
			      "plant and the cap holds");
		}

		// 5b. A SHORT GROUP TOPS UP: a boot fill the world refused keeps trying, bounded per retry interval, to its cap.
		{
			hb::shared::util::rng roll(spawner_seed);
			herb_test_world fake;
			fake.width = side;
			for (int tile = 0; tile < side * side; ++tile)
			{
				fake.refused.insert(tile); // every tile turned down at boot (bodies, rocks, a crowded pool)
			}
			herb_spawner spawner(pure_map_id, side, side, whole_map_pool(side, side, herb_group::flower), full_density,
			                     {flower_kind});
			const int at_boot = spawner.tick(epoch, roll, placer_for(fake));
			fake.refused.clear();
			const int too_soon = spawner.tick(epoch + herb_retry_seconds / 2, roll, placer_for(fake));
			std::vector<int> per_top_up;
			double clock = epoch;
			while (spawner.report().live[herb_group_index(herb_group::flower)] < field_cap &&
			       per_top_up.size() < static_cast<std::size_t>(field_cap))
			{
				clock += herb_retry_seconds;
				per_top_up.push_back(spawner.tick(clock, roll, placer_for(fake)));
			}
			constexpr int top_ups_needed = (field_cap + herb_top_up_per_tick - 1) / herb_top_up_per_tick;
			const bool bounded = std::ranges::all_of(per_top_up, [](int placed) { return placed <= herb_top_up_per_tick; });
			check(at_boot == 0 && too_soon == 0 && bounded && static_cast<int>(per_top_up.size()) == top_ups_needed &&
			          spawner.report().live[herb_group_index(herb_group::flower)] == field_cap &&
			          spawner.tick(clock + herb_retry_seconds, roll, placer_for(fake)) == 0,
			      std::format("herb fill: a group the boot fill left short tops up once a minute, at most {} a time, "
			                  "until it holds its cap ({} top-ups)",
			                  herb_top_up_per_tick, per_top_up.size()));
		}

		// 5c. HB-0834 C.8: THE TIER FILTER, and C.9: THE REGROWTH RATE.
		{
			const auto tiered = [](std::int64_t herb_id, int tier, std::int64_t variant)
			{
				return herb_kind{.herb_id = herb_id,
				                 .group = herb_group::flower,
				                 .spawn_weight = 1,
				                 .gameobject_ids = {variant},
				                 .min_map_tier = tier};
			};
			const auto ids_of = [](const std::vector<herb_kind>& kinds)
			{
				std::vector<std::int64_t> ids;
				for (const herb_kind& kind : kinds)
				{
					ids.push_back(kind.herb_id);
				}
				return ids;
			};
			constexpr std::int64_t easy_id = 21;
			constexpr std::int64_t medium_id = 22;
			constexpr std::int64_t hard_id = 23;
			const std::vector<herb_kind> catalog{tiered(easy_id, 1, 211), tiered(medium_id, 2, 221), tiered(hard_id, 3, 231)};
			const std::vector<std::int64_t> tier_easy{easy_id};
			const std::vector<std::int64_t> tier_medium{easy_id, medium_id};
			const std::vector<std::int64_t> tier_hard{easy_id, medium_id, hard_id};
			constexpr int tier_unrated = 0;
			constexpr int tier_easy_value = 1;
			constexpr int tier_medium_value = 2;
			constexpr int tier_very_hard_value = 4;
			check(ids_of(herbs_for_tier(catalog, tier_easy_value)) == tier_easy &&
			          ids_of(herbs_for_tier(catalog, tier_medium_value)) == tier_medium &&
			          ids_of(herbs_for_tier(catalog, tier_very_hard_value)) == tier_hard &&
			          herbs_for_tier(catalog, tier_unrated).empty(),
			      "herb tier: a map grows the herbs whose min_map_tier is at or under its tier; an unrated map grows none");
			{
				hb::shared::util::rng roll(spawner_seed);
				herb_test_world fake;
				fake.width = side;
				herb_spawner hard_only(pure_map_id, side, side, whole_map_pool(side, side, herb_group::flower), full_density,
				                       herbs_for_tier({tiered(hard_id, 3, 231)}, tier_easy_value));
				check(hard_only.tick(epoch, roll, placer_for(fake)) == 0 &&
				          hard_only.report().cap[herb_group_index(herb_group::flower)] == 0,
				      "herb tier: a group whose herbs are all filtered out places nothing");
			}
			constexpr std::int64_t rated_map = self_test_ids::herbs_pure_map_id;
			constexpr int sample_density = 50;
			check(!herb_map_rated(herb_map_settings{.map_id = rated_map, .density = sample_density, .difficulty_tier = tier_unrated}) &&
			          herb_map_rated(herb_map_settings{.map_id = rated_map, .density = sample_density, .difficulty_tier = tier_easy_value}),
			      "herb tier: a herb map at difficulty_tier 0 is refused with a warning, a rated one is kept");

			constexpr int scale_players = 6;
			constexpr int half_players = 3;
			constexpr int surplus_players = 9;
			check(herb_regrow_rate(0, 0) == 1.0 && herb_regrow_rate(5, 0) == 1.0 && herb_regrow_rate(0, scale_players) == 0.0 &&
			          herb_regrow_rate(half_players, scale_players) == 0.5 &&
			          herb_regrow_rate(scale_players, scale_players) == 1.0 &&
			          herb_regrow_rate(surplus_players, scale_players) == 1.0,
			      "herb regrow rate: N 0 is the clock; N 6 is 0 at 0 players, half at 3, full at 6 and beyond");

			hb::shared::util::rng roll(spawner_seed);
			herb_test_world fake;
			fake.width = side;
			herb_spawner spawner(pure_map_id, side, side, whole_map_pool(side, side, herb_group::flower), full_density,
			                     {flower_kind});
			spawner.set_regrow_players(scale_players);
			double clock = epoch;
			static_cast<void>(spawner.tick(clock, roll, placer_for(fake)));
			const auto wait_for = [&](int players, double seconds)
			{
				clock += seconds;
				return spawner.tick(clock, roll, placer_for(fake), players);
			};
			const auto use_one = [&]()
			{
				const std::vector<int> live = spawner.self_test_live_tiles(herb_group::flower);
				const std::optional<std::uint32_t> plant = spawner.self_test_plant_at(live.front() % side, live.front() / side);
				return plant.has_value() && spawner.used(*plant, roll);
			};
			const auto waiting_seconds = [&spawner]()
			{
				const std::vector<double> waits = spawner.self_test_due_times();
				return waits.size() == 1 ? waits.front() : -1.0;
			};
			constexpr double idle_factor = 2.0;
			const bool first_used = use_one();
			const double wait_one = waiting_seconds();
			const int idle = wait_for(0, idle_factor * wait_one);
			const bool unmoved = spawner.report().pending_respawns == 1 && waiting_seconds() == wait_one;
			const int half_first = wait_for(half_players, wait_one);
			const bool halfway = spawner.report().pending_respawns == 1;
			const int half_second = wait_for(half_players, wait_one);
			check(first_used && wait_one > 0.0 && idle == 0 && unmoved && half_first == 0 && halfway && half_second == 1 &&
			          spawner.report().pending_respawns == 0,
			      "herb regrow: with N 6, 0 players stand still and 3 players take twice as long as the clock");
			const bool second_used = use_one();
			const double wait_two = waiting_seconds();
			const int full_speed = wait_for(surplus_players, wait_two);
			check(second_used && wait_two > 0.0 && full_speed == 1,
			      "herb regrow: with N 6, 9 players regrow at the full 15-30 min clock");
			spawner.set_regrow_players(0);
			const bool third_used = use_one();
			const double wait_three = waiting_seconds();
			const int on_clock = wait_for(0, wait_three);
			check(third_used && wait_three > 0.0 && on_clock == 1,
			      "herb regrow: with N 0 the clock rules whatever the head count");
		}

		// 6. BERRY CLUSTERS: 2-4 bushes of one herb, within 3 of the seed, 2 apart; a respawn rejoins a short cluster.
		{
			hb::shared::util::rng roll(spawner_seed);
			herb_test_world fake;
			fake.width = side;
			herb_spawner spawner(pure_map_id, side, side, whole_map_pool(side, side, herb_group::berry), full_density,
			                     {berry_kind});
			static_cast<void>(spawner.tick(epoch, roll, placer_for(fake)));
			const std::vector<std::vector<int>> clusters = spawner.self_test_berry_clusters();
			bool shaped = !clusters.empty();
			bool any_pair = false;
			for (const std::vector<int>& members : clusters)
			{
				shaped = shaped && static_cast<int>(members.size()) <= herb_berry_cluster_max;
				any_pair = any_pair || members.size() >= 2;
				for (std::size_t a = 0; a < members.size(); ++a)
				{
					for (std::size_t b = a + 1; b < members.size(); ++b)
					{
						const int apart = chebyshev_of(side, members[a], members[b]);
						shaped = shaped && apart >= herb_berry_member_spacing_tiles &&
						         apart <= 2 * herb_berry_cluster_radius_tiles;
					}
				}
			}
			check(shaped && any_pair && spawner.report().live[herb_group_index(herb_group::berry)] == field_cap,
			      std::format("herb berries: {} clusters of at most 4, members 2-6 tiles apart, the cap of {} filled",
			                  clusters.size(), field_cap));
			const auto pair = std::ranges::find_if(clusters, [](const std::vector<int>& members) { return members.size() >= 2; });
			const int bush = pair != clusters.end() ? pair->front() : 0;
			const std::optional<std::uint32_t> bush_id = spawner.self_test_plant_at(bush % side, bush / side);
			const std::vector<int> before = spawner.self_test_live_tiles(herb_group::berry);
			static_cast<void>(bush_id.has_value() && spawner.used(*bush_id, roll));
			const std::vector<double> due = spawner.self_test_due_times();
			const int returned = due.empty() ? 0 : spawner.tick(epoch + due.front(), roll, placer_for(fake));
			const std::vector<int> after = spawner.self_test_live_tiles(herb_group::berry);
			std::vector<int> fresh;
			std::ranges::set_difference(after, before, std::back_inserter(fresh));
			const bool rejoined = fresh.size() == 1 && std::ranges::any_of(after, [&fresh](int other)
			{
				const int apart = chebyshev_of(side, other, fresh.front());
				return other != fresh.front() && apart >= herb_berry_rejoin_min_tiles && apart <= herb_berry_rejoin_max_tiles;
			});
			check(bush_id.has_value() && returned == 1 && rejoined && spawner.area_of(fresh.front()) == spawner.area_of(bush),
			      "herb berries: a used bush returns in its area 2-3 tiles from a live bush whose cluster is short");
		}

		// 7. THE PICK: a herb by spawn_weight, then one of its variants uniformly.
		{
			constexpr int wide = 256;
			constexpr int light_weight = 1;
			constexpr int heavy_weight = 3;
			hb::shared::util::rng roll(spawner_seed);
			herb_test_world fake;
			fake.width = wide;
			const herb_kind light{.herb_id = 11, .group = herb_group::flower, .spawn_weight = light_weight, .gameobject_ids = {111}};
			const herb_kind heavy{
				.herb_id = 12, .group = herb_group::flower, .spawn_weight = heavy_weight, .gameobject_ids = {121, 122}};
			herb_spawner spawner(pure_map_id, wide, wide, whole_map_pool(wide, wide, herb_group::flower), full_density,
			                     {light, heavy});
			const int placed = spawner.tick(epoch, roll, placer_for(fake));
			int heavy_count = 0;
			std::set<std::int64_t> heavy_variants;
			for (const auto& [object_id, gameobject_id] : fake.type_of)
			{
				if (spawner.herb_of(object_id) == heavy.herb_id)
				{
					++heavy_count;
					heavy_variants.insert(gameobject_id);
				}
			}
			constexpr int share_low_percent = 60;  // 75% expected (weight 3 of 4); a wide band for 300 draws
			constexpr int share_high_percent = 90;
			constexpr int percent = 100;
			check(placed == herb_group_cap_max && heavy_count * percent >= placed * share_low_percent &&
			          heavy_count * percent <= placed * share_high_percent && heavy_variants.size() == 2,
			      std::format("herb pick: a 256 x 256 pool caps at 300; weight 3 of 4 drew {} of {}; both variants grew",
			                  heavy_count, placed));
		}

		// 8. THE RIG: Herbalism, a herb plant type, its herb and item, a weapon, a field, a player and a viewer.
		constexpr int field_half = 4;
		constexpr std::int64_t herb_type = self_test_ids::herbs_herb_type;
		constexpr std::int64_t herb_id = self_test_ids::herbs_herb_type;
		constexpr int herb_item_id = self_test_ids::herbs_herb_type;
		constexpr int weapon_item_id = self_test_ids::herbs_weapon_item_id;
		constexpr std::uint64_t weapon_row_id = self_test_ids::herbs_weapon_item_id;
		constexpr int herb_skill = 50;
		constexpr int herb_yield = 2;
		constexpr int stack_max = 100;
		constexpr std::uint16_t herb_display = 1; // any art id: nothing draws in a test
		constexpr std::uint32_t player_id = 0x7F000815;
		constexpr std::uint32_t viewer_id = 0x7F000816;
		constexpr std::int64_t player_character = 90'815;
		constexpr std::int64_t viewer_character = 90'816;
		constexpr std::int64_t minted_row_id_floor = 815'000;
		constexpr int test_hp = 100;
		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "herbs: the catalogs load and a map has clear ground");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		static_cast<void>(sim.m_item_ids.self_test_seed(minted_row_id_floor));
		sim.m_now_seconds = epoch;
		sim.m_clients.reserve(2); // held by reference below
		constexpr std::int64_t herbalism_id = game::profession_herbalism_id;
		constexpr int herbalism_top_cost = 2500;
		std::erase_if(sim.m_profession_roster, [](const profession_definition& row) { return row.id == herbalism_id; });
		sim.m_profession_roster.push_back(profession_definition{.id = static_cast<std::uint16_t>(herbalism_id),
		                                                        .internal_name = "herbalism",
		                                                        .kind = game::profession_kind::primary,
		                                                        .skill_max = game::profession_skill_max,
		                                                        .top_step_cost = herbalism_top_cost,
		                                                        .learn_cost_gold = 1000});
		item_definition herb_item;
		herb_item.id = herb_item_id;
		herb_item.item_name = "self_test_herb";
		herb_item.item_type = static_cast<int>(game::item_type::resource);
		herb_item.item_sub_type = static_cast<int>(game::item_sub_type::herb);
		herb_item.max_stack = stack_max;
		rig.items.self_test_define(herb_item);
		item_definition weapon;
		weapon.id = weapon_item_id;
		weapon.item_name = "self_test_herb_weapon";
		weapon.item_type = static_cast<int>(game::item_type::weapon);
		rig.items.self_test_define(weapon);
		const gameobject_catalog served = maps.gameobjects();
		gameobject_catalog with_herb = served;
		gameobject_definition plant_type;
		plant_type.display_id = herb_display;
		plant_type.category = game::gameobject_category::resource;
		with_herb.self_test_define(herb_type, plant_type);
		with_herb.self_test_define_herb(herb_definition{.id = herb_id,
		                                                .internal_name = "self_test_herb",
		                                                .group = herb_group::flower,
		                                                .item_id = herb_item_id,
		                                                .yield_qty = herb_yield,
		                                                .required_skill = herb_skill,
		                                                .spawn_weight = 1,
		                                                .gameobject_ids = {herb_type}});
		static_cast<void>(maps.replace_gameobjects(with_herb));
		const std::vector<net::gameobject_interaction_cache_row> rows =
			net::parse_gameobject_interactions_blob(maps.gameobjects().interactions_blob());
		const auto gather_row = std::ranges::find(rows, static_cast<std::uint32_t>(herb_type),
		                                          &net::gameobject_interaction_cache_row::gameobject_id);
		check(gather_row != rows.end() && gather_row->action == static_cast<std::uint8_t>(game::gameobject_action::gather) &&
		          gather_row->action_kind == herbalism_id && gather_row->use_range == game::herb_gather_range_tiles &&
		          gather_row->required_item_type == 0 && gather_row->required_item_sub_type == 0 &&
		          gather_row->required_skill == herb_skill && gather_row->display_id == herb_display,
		      "herbs: a herb type's interactions row is gather / Herbalism, range 1, no tool, the herb's skill");

		const std::int64_t map_id = field->identity.id;
		const game::map_data* tiles = maps.map_of(map_id);
		const game::tile_coord centre = field->centre;
		const int width = tiles != nullptr ? tiles->width : 0;
		const int height = tiles != nullptr ? tiles->height : 0;
		const game::tile_coord east{.x = centre.x + 1, .y = centre.y};
		const game::tile_coord west{.x = centre.x - 1, .y = centre.y};
		herb_pools rig_pools;
		rig_pools.by_group[herb_group_index(herb_group::flower)] = {east.y * width + east.x, west.y * width + west.x};
		sim.m_herb_spawners.clear();
		// The rig's herb alone: herb_kinds() would add the seeded herbs, whose flowers would share the pick.
		const herb_kind rig_kind{.herb_id = herb_id, .group = herb_group::flower, .spawn_weight = 1, .gameobject_ids = {herb_type}};
		sim.m_herb_spawners.emplace_back(map_id, width, height, std::move(rig_pools), full_density,
		                                 std::vector<herb_kind>{rig_kind});
		herb_spawner& spawner = sim.m_herb_spawners.front();
		spawner.self_test_set_cap(herb_group::flower, 1);
		client_session& player = sim.self_test_enter_player(player_id, player_character, field->identity, centre.x, centre.y);
		client_session& viewer =
			sim.self_test_enter_player(viewer_id, viewer_character, field->identity, centre.x, centre.y + 1);
		player.max_hp = test_hp;
		player.current_hp = test_hp;
		viewer.known_ids.push_back(player_id); // the viewer sees the picker
		double clock = epoch;
		sim.tick_herb_spawners(clock);
		const auto plant_now = [&spawner, east, west]() -> std::optional<std::uint32_t>
		{
			const std::optional<std::uint32_t> at_east = spawner.self_test_plant_at(east.x, east.y);
			return at_east.has_value() ? at_east : spawner.self_test_plant_at(west.x, west.y);
		};
		const auto mark_of = [](const client_session& session) { return session.conn.queued_bytes().size(); };
		const auto states_since = [](const client_session& session, std::size_t mark)
		{
			std::vector<net::herb_gather_state> seen;
			for (const net::message& sent : self_test_queued_messages(session, mark))
			{
				if (const auto state = net::herb_gather_state::deserialize(sent); state.has_value())
				{
					seen.push_back(*state);
				}
			}
			return seen;
		};
		const auto notice_since = [](const client_session& session, std::size_t mark, net::notice_code code)
		{
			for (const net::message& sent : self_test_queued_messages(session, mark))
			{
				const std::optional<net::action_notice> notice = net::action_notice::deserialize(sent);
				if (notice.has_value() && notice->code == static_cast<std::uint16_t>(code))
				{
					return true;
				}
			}
			return false;
		};
		const auto motions_since = [](const client_session& session, std::size_t mark)
		{
			std::vector<net::herb_gather_motion_entry> seen;
			for (const net::message& sent : self_test_queued_messages(session, mark))
			{
				if (const auto bundle = net::herb_gather_motions::deserialize(sent); bundle.has_value())
				{
					seen.insert(seen.end(), bundle->entries.begin(), bundle->entries.end());
				}
			}
			return seen;
		};
		const auto ended_as = [](const std::vector<net::herb_gather_state>& seen, net::herb_gather_phase phase,
		                         net::herb_gather_end_reason reason)
		{ return !seen.empty() && seen.back().state == phase && seen.back().reason == reason; };
		const std::optional<std::uint32_t> first_plant = plant_now();
		check(first_plant.has_value() && maps.object_on(map_id, *first_plant) != nullptr &&
		          known_contains(player.known_object_ids, *first_plant) && !maps.is_resource_node(*first_plant) &&
		          tiles != nullptr && !tiles->is_object_blocked(east.x, east.y) && !tiles->is_object_blocked(west.x, west.y),
		      "herbs: the spawner's plant stands beside the player, streamed to it, blocking nothing, never a strike node");
		if (!first_plant.has_value())
		{
			sim.m_herb_spawners.clear();
			static_cast<void>(maps.replace_gameobjects(served));
			return check.ok();
		}
		std::uint32_t plant_id = *first_plant;
		const auto start = [&sim, &player, &plant_id, &clock]()
		{ sim.handle_object_interact(player, net::object_interact_request{.object_id = plant_id}, clock); };

		// 9. THE GATES, in order, each with its notice and no herb_gather_state.
		std::size_t mark = mark_of(player);
		start();
		check(notice_since(player, mark, net::notice_code::profession_not_learned) && states_since(player, mark).empty() &&
		          !player.herb_gather.has_value(),
		      "herbs: a player who has not learned Herbalism is refused with profession_not_learned");
		sim.load_character_professions(player, {stored_profession{herbalism_id, herb_skill - 1, 0}});
		mark = mark_of(player);
		start();
		check(notice_since(player, mark, net::notice_code::profession_skill_too_low) && !player.herb_gather.has_value(),
		      "herbs: a herb above the player's skill is refused with profession_skill_too_low");
		constexpr int picker_skill = 60;
		sim.load_character_professions(player, {stored_profession{herbalism_id, picker_skill, 0}});
		sim.load_character_professions(viewer, {stored_profession{herbalism_id, picker_skill, 0}});
		net::inventory_item worn;
		worn.id = weapon_row_id;
		worn.item_id = static_cast<std::uint32_t>(weapon_item_id);
		worn.quantity = 1;
		worn.location = location_equipped;
		player.inventory.push_back(worn);
		mark = mark_of(player);
		start();
		check(notice_since(player, mark, net::notice_code::herb_weapon_equipped) && !player.herb_gather.has_value(),
		      "herbs: a pick with a weapon in hand is refused with herb_weapon_equipped");
		std::erase_if(player.inventory, [](const net::inventory_item& item) { return item.id == weapon_row_id; });
		const int bag_limit = sim.m_ground.inventory_max;
		sim.m_ground.inventory_max = 0;
		mark = mark_of(player);
		start();
		check(notice_since(player, mark, net::notice_code::herb_bag_full) && !player.herb_gather.has_value(),
		      "herbs: a bag with no room for the yield is refused with herb_bag_full before any wait");
		sim.m_ground.inventory_max = bag_limit;
		constexpr int far_offset = 3;
		sim.self_test_place(player, centre.x, centre.y - far_offset);
		mark = mark_of(player);
		start();
		check(notice_since(player, mark, net::notice_code::too_far) && !player.herb_gather.has_value(),
		      "herbs: a pick from past range 1 is refused with the object-use range notice");
		sim.self_test_place(player, centre.x, centre.y);
		sim.handle_object_interact(viewer, net::object_interact_request{.object_id = plant_id}, clock);
		mark = mark_of(player);
		start();
		check(viewer.herb_gather.has_value() && notice_since(player, mark, net::notice_code::herb_in_use) &&
		          !player.herb_gather.has_value(),
		      "herbs: a plant another player is picking is refused with herb_in_use");
		viewer.herb_gather.reset(); // the holder left without ending its gather, as a disconnect does
		mark = mark_of(player);
		start();
		check(player.herb_gather.has_value() && spawner.claimant(plant_id) == player_id,
		      "herbs: a claim whose holder no longer picks is stale; the next picker takes the plant");

		// 10. THE START: herb_gather_state started (2000 ms), the viewers' hold, a re-click ignored, the explicit cancel.
		const std::vector<net::herb_gather_state> started = states_since(player, mark);
		std::size_t viewer_mark = mark_of(viewer);
		sim.flush_herb_gather_motions();
		const std::vector<net::herb_gather_motion_entry> held = motions_since(viewer, viewer_mark);
		check(started.size() == 1 && started[0].state == net::herb_gather_phase::started &&
		          started[0].object_id == plant_id && started[0].gather_ms == game::herb_gather_ms &&
		          started[0].item_id == 0 && started[0].qty == 0 && held.size() == 1 && held[0].entity_id == player_id &&
		          held[0].phase == net::herb_motion_phase::hold && player.pending_herb_motions.empty(),
		      "herbs: a pick starts as started / 2000 ms to the owner and one hold to each viewer, never to the picker");
		mark = mark_of(player);
		start();
		sim.step_herb_gathering(clock + 1.0);
		check(states_since(player, mark).empty() && player.herb_gather.has_value(),
		      "herbs: a second click on the plant in hand is ignored, and nothing completes before 2 s");
		mark = mark_of(player);
		sim.handle_herb_gather_cancel(player, net::herb_gather_cancel_request{});
		viewer_mark = mark_of(viewer);
		sim.flush_herb_gather_motions();
		const std::vector<net::herb_gather_motion_entry> finished = motions_since(viewer, viewer_mark);
		check(ended_as(states_since(player, mark), net::herb_gather_phase::cancelled, net::herb_gather_end_reason::none) &&
		          !player.herb_gather.has_value() && spawner.claimant(plant_id) == 0 && finished.size() == 1 &&
		          finished[0].phase == net::herb_motion_phase::finish,
		      "herbs: the player's own cancel ends as cancelled / none, frees the plant and finishes the viewers' motion");
		mark = mark_of(player);
		sim.handle_herb_gather_cancel(player, net::herb_gather_cancel_request{});
		check(states_since(player, mark).empty(), "herbs: a cancel with no gather running is dropped silently");

		// 11. THE CANCELS: an accepted step and a flinching blow end as cancelled / interrupted, the plant untouched.
		// The step goes first: the blow's flinch refuses any step (staggered) until it has played out.
		start();
		net::move_request step;
		step.from_x = static_cast<std::int16_t>(centre.x);
		step.from_y = static_cast<std::int16_t>(centre.y);
		step.to_x = static_cast<std::int16_t>(centre.x);
		step.to_y = static_cast<std::int16_t>(centre.y - 1);
		step.direction = static_cast<std::uint8_t>(game::direction_from_delta(0, -1));
		mark = mark_of(player);
		sim.handle_move(player, step, clock);
		const bool stepped = player.entity.tile_y() == centre.y - 1;
		check(stepped && ended_as(states_since(player, mark), net::herb_gather_phase::cancelled,
		                          net::herb_gather_end_reason::interrupted),
		      "herbs: an accepted step interrupts the pick");
		sim.self_test_place(player, centre.x, centre.y);
		start();
		mark = mark_of(player);
		sim.apply_health_delta(player, -1, health_source{}, nullptr, clock, damage_delivery::melee);
		check(ended_as(states_since(player, mark), net::herb_gather_phase::cancelled,
		               net::herb_gather_end_reason::interrupted) &&
		          spawner.owns(plant_id),
		      "herbs: a flinching blow interrupts the pick; the plant stays");

		// 12. THE BAG FILLS DURING THE PICK: cancelled / bag_full, no roll, the plant left as it was.
		start();
		sim.m_ground.inventory_max = 0;
		mark = mark_of(player);
		clock += gather_seconds;
		sim.step_herb_gathering(clock);
		sim.m_ground.inventory_max = bag_limit;
		check(ended_as(states_since(player, mark), net::herb_gather_phase::cancelled, net::herb_gather_end_reason::bag_full) &&
		          spawner.owns(plant_id) && maps.object_on(map_id, plant_id) != nullptr && spawner.claimant(plant_id) == 0 &&
		          bag_units_of(player, herb_item_id) == 0,
		      "herbs: a bag that filled during the pick ends as cancelled / bag_full and leaves the plant untouched");

		// 13. GATHERED: the herb x2 into the bag, the plant gone, its slot waiting, the skill trained.
		const auto progress_of = [&player]()
		{
			const net::profession_skill_entry* learned = learned_profession(player, herbalism_id);
			return learned != nullptr ? static_cast<std::uint64_t>(learned->skill) * skill_weight + learned->progress : 0;
		};
		std::uint64_t trained = progress_of();
		sim.m_forced_herb_success = true;
		start();
		mark = mark_of(player);
		clock += gather_seconds;
		sim.step_herb_gathering(clock);
		const std::vector<net::herb_gather_state> picked = states_since(player, mark);
		check(ended_as(picked, net::herb_gather_phase::gathered, net::herb_gather_end_reason::none) &&
		          picked.back().item_id == static_cast<std::uint32_t>(herb_item_id) && picked.back().qty == herb_yield &&
		          bag_units_of(player, herb_item_id) == herb_yield && maps.object_on(map_id, plant_id) == nullptr &&
		          !spawner.owns(plant_id) && spawner.report().pending_respawns == 1 && progress_of() > trained &&
		          !known_contains(player.known_object_ids, plant_id),
		      "herbs: a success grants the herb x2, the plant vanishes for its viewers, its slot waits, and skill rises");
		// The grant's one atomic unit reaches the writer (the rig's writer never runs, so it is dropped at teardown).
		const std::vector<write_unit> queued = rig.writer.self_test_outgoing_units();
		check(std::ranges::count(queued, std::string(unit_herb_gather), &write_unit::label) == 1,
		      "herbs: a gathered herb queues exactly one 'herb gather' unit");

		// 14. RUINED: the respawn returns on the other tile; a failed roll grants nothing but still uses it and teaches.
		clock += game::herb_respawn_seconds_max;
		sim.tick_herb_spawners(clock);
		const std::optional<std::uint32_t> second_plant = plant_now();
		check(second_plant.has_value() && *second_plant != plant_id && known_contains(player.known_object_ids, *second_plant),
		      "herbs: the used slot returns on the area's other tile, never the one just used");
		if (second_plant.has_value())
		{
			plant_id = *second_plant;
		}
		trained = progress_of();
		sim.m_forced_herb_success = false;
		start();
		mark = mark_of(player);
		clock += gather_seconds;
		sim.step_herb_gathering(clock);
		const std::vector<net::herb_gather_state> spoiled = states_since(player, mark);
		check(second_plant.has_value() && ended_as(spoiled, net::herb_gather_phase::ruined, net::herb_gather_end_reason::none) &&
		          spoiled.back().item_id == static_cast<std::uint32_t>(herb_item_id) && spoiled.back().qty == 0 &&
		          bag_units_of(player, herb_item_id) == herb_yield && maps.object_on(map_id, plant_id) == nullptr &&
		          progress_of() > trained,
		      "herbs: a ruin grants nothing, names the herb, uses the plant up and still trains the skill");
		sim.m_forced_herb_success.reset();

		// 15. GONE: the plant leaves the world during the pick - cancelled / gone, and its slot still respawns.
		clock += game::herb_respawn_seconds_max;
		sim.tick_herb_spawners(clock);
		const std::optional<std::uint32_t> third_plant = plant_now();
		if (third_plant.has_value())
		{
			plant_id = *third_plant;
		}
		start();
		const int waiting_before = spawner.report().pending_respawns;
		static_cast<void>(maps.remove_runtime_object(plant_id));
		mark = mark_of(player);
		clock += gather_seconds;
		sim.step_herb_gathering(clock);
		check(third_plant.has_value() &&
		          ended_as(states_since(player, mark), net::herb_gather_phase::cancelled, net::herb_gather_end_reason::gone) &&
		          !spawner.owns(plant_id) && spawner.report().pending_respawns == waiting_before + 1,
		      "herbs: a plant that left the world mid-pick ends as cancelled / gone and its slot respawns");

		// 16. A VIEWER ARRIVING sees a pick already held; bundles split at the u8 cap.
		clock += game::herb_respawn_seconds_max;
		sim.tick_herb_spawners(clock);
		if (const std::optional<std::uint32_t> fourth_plant = plant_now(); fourth_plant.has_value())
		{
			plant_id = *fourth_plant;
		}
		start();
		viewer.pending_herb_motions.clear();
		sim.note_herb_motion_on_appear(viewer, player_id);
		check(player.herb_gather.has_value() && viewer.pending_herb_motions.size() == 1 &&
		          viewer.pending_herb_motions[0].phase == net::herb_motion_phase::hold,
		      "herbs: a picker coming into view brings its hold into the next bundle");
		constexpr std::size_t bundle_overflow = 300;
		viewer.pending_herb_motions.assign(bundle_overflow, net::herb_gather_motion_entry{.entity_id = player_id});
		viewer_mark = mark_of(viewer);
		sim.flush_herb_gather_motions();
		std::size_t bundles = 0;
		for (const net::message& sent : self_test_queued_messages(viewer, viewer_mark))
		{
			bundles += net::herb_gather_motions::deserialize(sent).has_value() ? 1 : 0;
		}
		check(bundles == 2 && motions_since(viewer, viewer_mark).size() == bundle_overflow &&
		          viewer.pending_herb_motions.empty(),
		      "herbs: 300 pending motions go as two bundles (255 + 45), and the pending list empties");
		sim.handle_herb_gather_cancel(player, net::herb_gather_cancel_request{});

		// 17. HB-0834 C.9 IN THE WORLD: P counts every entered session - dead and invisible ones included.
		if (const std::optional<std::uint32_t> standing = plant_now(); standing.has_value())
		{
			static_cast<void>(maps.remove_runtime_object(*standing));
		}
		sim.m_herb_spawners.clear();
		herb_pools scaled_pools;
		scaled_pools.by_group[herb_group_index(herb_group::flower)] = {east.y * width + east.x, west.y * width + west.x};
		sim.m_herb_spawners.emplace_back(map_id, width, height, std::move(scaled_pools), full_density,
		                                 std::vector<herb_kind>{rig_kind});
		herb_spawner& scaled = sim.m_herb_spawners.front();
		scaled.self_test_set_cap(herb_group::flower, 1);
		constexpr int scale_players = 6;
		scaled.set_regrow_players(scale_players);
		clock += game::herb_respawn_seconds_max;
		sim.tick_herb_spawners(clock); // the boot fill
		const auto scaled_plant = [&scaled, east, west]() -> std::optional<std::uint32_t>
		{
			const std::optional<std::uint32_t> at_east = scaled.self_test_plant_at(east.x, east.y);
			return at_east.has_value() ? at_east : scaled.self_test_plant_at(west.x, west.y);
		};
		const std::optional<std::uint32_t> to_use = scaled_plant();
		if (to_use.has_value())
		{
			static_cast<void>(maps.remove_runtime_object(*to_use));
			static_cast<void>(scaled.used(*to_use, sim.m_herb_roll));
		}
		const std::vector<double> scaled_waits = scaled.self_test_due_times();
		const double scaled_wait = scaled_waits.size() == 1 ? scaled_waits.front() : -1.0;
		const status_effect_definition* invisible = rig.spells.status_of_name("invisible");
		constexpr int no_magnitude = 0;
		constexpr int no_period_ms = 0;
		constexpr int ward_ms = 60'000;
		const bool hidden = invisible != nullptr && sim.apply_status(sim.carrier_of(viewer), viewer.statuses, *invisible,
		                                                              no_magnitude, ward_ms, no_period_ms, status_source{}, clock);
		player.dead = true; // dead and invisible both still count
		const int counted = sim.players_on_map(map_id);
		player.dead = false;
		player.entered = false;
		viewer.entered = false;
		const int empty_count = sim.players_on_map(map_id);
		constexpr double empty_map_waits = 2.0;        // a span well past the wait: still nothing on an empty map
		constexpr int present_players = 2;             // the player and the viewer
		constexpr int slowdown = scale_players / present_players; // 6 / 2: a third of the speed
		constexpr double seconds_short = 1.0;          // the tick that stops just before the slot is due
		const double slow_span = slowdown * scaled_wait;
		sim.tick_herb_spawners(clock + empty_map_waits * scaled_wait); // an empty map regrows nothing
		const bool stood_still = scaled.report().pending_respawns == 1 && scaled_plant() == std::nullopt;
		clock += empty_map_waits * scaled_wait;
		player.entered = true;
		viewer.entered = true;
		sim.tick_herb_spawners(clock + slow_span - seconds_short);
		const bool still_waiting = scaled.report().pending_respawns == 1;
		clock += slow_span;
		sim.tick_herb_spawners(clock);
		check(to_use.has_value() && scaled_wait > 0.0 && hidden && counted == 2 && empty_count == 0 && stood_still &&
		          still_waiting && scaled_plant().has_value() && scaled.report().pending_respawns == 0,
		      "herbs: an empty map (N 6) regrows nothing, and two players (one dead, one invisible) regrow at a third of "
		      "the clock");

		// The live catalog back as it was.
		sim.m_herb_spawners.clear();
		static_cast<void>(maps.replace_gameobjects(served));
		return check.ok();
	}

} // namespace hb::server

#endif
