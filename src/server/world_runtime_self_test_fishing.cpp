#include "world_runtime.h"
#include "world_runtime_self_test_ids.h"

#include "fishing_rules.h"
#include "persistence_player.h"

#include "shared/game/attack_reach.h"
#include "shared/game/direction.h"
#include "shared/game/item.h"
#include "shared/game/profession.h"
#include "shared/game/tile_geometry.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <utility>
#include <vector>

// HB-0715: fishing on the self-test's real maps, with a synthetic rod, fish and catch table installed for the test.
// Debug builds only. Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	namespace
	{
		// Fixture ids, grepped unused across src/server and src/shared on 2026-10-22.
		constexpr int rod_item_id = self_test_ids::fishing_rod_item_id;
		constexpr std::uint64_t rod_row_id = self_test_ids::fishing_rod_item_id;
		constexpr std::uint64_t pole_row_id = self_test_ids::fishing_pole_row_id; // a rod of no profession: not a fishing rod
		constexpr int pole_item_id = self_test_ids::fishing_pole_row_id;
		constexpr int cheap_fish_id = self_test_ids::fishing_cheap_fish_id;
		constexpr int middle_fish_id = self_test_ids::fishing_middle_fish_id;
		constexpr int dear_fish_id = self_test_ids::fishing_dear_fish_id;
		constexpr int cheap_value = 200;  // the 1999 Crucian Carp
		constexpr int middle_value = 1200; // the 1999 Red Carp
		constexpr int dear_value = 3000;  // the 1999 Gold Carp
		constexpr int middle_difficulty = 66;
		// Seeded raw fish (migration 0128), both stacking to 25: the loop runs on real items.
		constexpr int crucian_carp_item_id = 137;
		constexpr int golden_carp_item_id = 141;
		constexpr std::uint64_t golden_stack_row_id = self_test_ids::fishing_golden_stack_row_id;
		constexpr int exploit_casts = 40; // both fish equally weighted: every one rolling golden is 2^-40
		constexpr std::uint16_t seq_max = 0xFFFF;
		constexpr std::uint32_t unknown_owner_id = 0x7F00071F; // a player the viewer does not know
		constexpr int busy_npc_ucid = 1;
		constexpr double almost_bite = 1.99; // three chance ticks (0.5, 1.0, 1.5 s) and before any first bite
		constexpr int ticks_before_bite = 3;
		constexpr double near_cap = 98.9;
		constexpr double long_wait = 30.0; // many chance ticks
		constexpr double dip_before_cap = 20.0; // a due dip past the minimum wait and short of the cap
		constexpr int wait_casts = 40;             // lines per end of the wait band
		constexpr double wait_probe_step = 0.1;    // the tick the wait test steps by
		constexpr double wait_probe_seconds = 40.0; // past the cap, so a missing forced pull reads as -1
		constexpr double sum_tolerance = 1.0e-9; // three float additions against one product
		constexpr std::uint16_t rod_durability = 200;
		constexpr std::uint32_t player_id = 0x7F000715;
		constexpr std::uint32_t viewer_id = 0x7F000716;
		constexpr std::int64_t player_character = 90'715;
		constexpr std::int64_t viewer_character = 90'716;
		constexpr std::int64_t minted_row_id_floor = 715'000;
		constexpr int fishing_skill_max = 100;
		constexpr int fishing_top_cost = 10000;
		constexpr int test_hp = 100;
		constexpr int shore_search_tiles = 3; // how far from the water the stand tile may be
		constexpr double now = 1000.0;
		constexpr double never = 1.0e9;            // a chance tick that never comes in a test
		constexpr double certain_pull = 1000.0;    // above every roll in [0, 100)
		constexpr double past_guard = 1.0;         // past the 0.5 s flood guard
		constexpr std::size_t bundle_overflow = 300; // past one bundle's 255 entries
		constexpr double clock_step = 0.01;           // just past, or just short of, a deadline

		// A map with water, a passable tile near it (with a passable neighbour to step to) and two passable tiles
		// beyond the attack reach of that water.
		struct shore
		{
			map_identity identity;
			hb::shared::game::tile_coord water;
			hb::shared::game::tile_coord stand;
			hb::shared::game::tile_coord step;
			hb::shared::game::tile_coord far;
			hb::shared::game::tile_coord viewer_spot; // another far tile, where the viewer stands
		};

		[[nodiscard]] std::optional<shore> find_shore(map_service& maps)
		{
			namespace game = hb::shared::game;
			for (const map_identity& candidate : maps.loaded_maps())
			{
				const game::map_data* map = maps.map_of(candidate.id);
				if (map == nullptr)
				{
					continue;
				}
				for (int y = 0; y < map->height; ++y)
				{
					for (int x = 0; x < map->width; ++x)
					{
						if (!map->is_water(x, y))
						{
							continue;
						}
						std::optional<shore> found;
						for (int dy = -shore_search_tiles; dy <= shore_search_tiles && !found.has_value(); ++dy)
						{
							for (int dx = -shore_search_tiles; dx <= shore_search_tiles && !found.has_value(); ++dx)
							{
								const int sx = x + dx;
								const int sy = y + dy;
								if (!map->is_passable(sx, sy))
								{
									continue;
								}
								for (const game::tile_coord next : {game::tile_coord{sx + 1, sy}, game::tile_coord{sx - 1, sy},
								                                    game::tile_coord{sx, sy + 1}, game::tile_coord{sx, sy - 1}})
								{
									if (map->is_passable(next.x, next.y))
									{
										found = shore{candidate, {x, y}, {sx, sy}, next, {}, {}};
										break;
									}
								}
							}
						}
						if (!found.has_value())
						{
							continue;
						}
						bool far_found = false;
						for (int fy = 0; fy < map->height; ++fy)
						{
							for (int fx = 0; fx < map->width; ++fx)
							{
								if (!map->is_passable(fx, fy) || game::within_attack_reach(x - fx, y - fy))
								{
									continue;
								}
								if (!far_found)
								{
									found->far = {fx, fy};
									far_found = true;
									continue;
								}
								found->viewer_spot = {fx, fy};
								return found;
							}
						}
					}
				}
			}
			return std::nullopt;
		}

		[[nodiscard]] std::int16_t pixel_of(int tile)
		{
			// the middle of the tile, as a click lands
			return static_cast<std::int16_t>(tile * hb::shared::game::tile_pixels + hb::shared::game::tile_pixels / 2);
		}
	} // namespace

	bool world_runtime::self_test_fishing(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		// 1. THE RULES' NUMBERS.
		check(fishing::difficulty_of(cheap_value, cheap_value, dear_value) == 0 &&
		          fishing::difficulty_of(middle_value, cheap_value, dear_value) == middle_difficulty &&
		          fishing::difficulty_of(dear_value, cheap_value, dear_value) == fishing::scale_max &&
		          fishing::difficulty_of(cheap_value, cheap_value, cheap_value) == 0,
		      "fishing rules: difficulty is log-spaced over the table's values (200 -> 0, 1200 -> 66, 3000 -> 100)");
		constexpr std::uint16_t window_easiest_ms = 1050;
		constexpr std::uint16_t window_hardest_ms = 450;
		check(fishing::window_ms(fishing::scale_max, 0) == window_easiest_ms &&
		          fishing::window_ms(0, fishing::scale_max) == window_hardest_ms &&
		          fishing::chance_skill(0, fishing::scale_max) == fishing::skill_floor &&
		          fishing::chance_skill(fishing::scale_max, 0) == fishing::skill_ceiling,
		      "fishing rules: the window runs 450..1050 ms and the chance skill clamps to 5..100");
		constexpr int mastery_mid = 50;
		check(fishing::catch_raises_mastery(mastery_mid, mastery_mid - fishing::gain_qualifying_gap) &&
		          !fishing::catch_raises_mastery(mastery_mid, mastery_mid - fishing::gain_qualifying_gap - 1) &&
		          fishing::mastery_percent(mastery_mid, fishing_skill_max) == mastery_mid &&
		          fishing::mastery_percent(game::profession_skill_max / 2, game::profession_skill_max) == mastery_mid,
		      "fishing rules: a catch gains at difficulty >= mastery - 20; mastery is a percent of skill_max");

		// 2. THE WIRE: ids, sizes, round trips, trailing bytes.
		const net::message cast_wire = net::fishing_cast_request{.rod_row_id = rod_row_id, .x = -3, .y = 16000}.serialize();
		const std::optional<net::fishing_cast_request> cast_back = net::fishing_cast_request::deserialize(cast_wire);
		const net::message strike_wire = net::fishing_strike_request{.event_seq = 0xBEEF}.serialize();
		const std::optional<net::fishing_strike_request> strike_back = net::fishing_strike_request::deserialize(strike_wire);
		const net::message cancel_wire = net::fishing_cancel_request{}.serialize();
		net::fishing_state state_out;
		state_out.state = net::fishing_line_state::pull;
		state_out.reason = net::fishing_end_reason::bag_full;
		state_out.event_seq = 0x1234;
		state_out.x = 16767;
		state_out.y = -1;
		state_out.window_ms = window_easiest_ms;
		state_out.item_id = 0xA1B2C3D4;
		const net::message state_wire = state_out.serialize();
		const std::optional<net::fishing_state> state_back = net::fishing_state::deserialize(state_wire);
		net::fishing_bobbers bobbers_out;
		bobbers_out.entries = {net::fishing_bobber_entry{.owner_id = 7, .x = 100, .y = -2, .state = net::fishing_bobber_state::under},
		                       net::fishing_bobber_entry{.owner_id = 8, .x = 0, .y = 0, .state = net::fishing_bobber_state::gone}};
		const net::message bobbers_wire = bobbers_out.serialize();
		const std::optional<net::fishing_bobbers> bobbers_back = net::fishing_bobbers::deserialize(bobbers_wire);
		constexpr std::size_t cast_bytes = 12;
		constexpr std::size_t strike_bytes = 2;
		constexpr std::size_t state_bytes = 14;
		constexpr std::size_t bobber_entry_bytes = 9;
		check(static_cast<int>(net::message_id::fishing_cast_request) == 0x0230 &&
		          static_cast<int>(net::message_id::fishing_strike_request) == 0x0231 &&
		          static_cast<int>(net::message_id::fishing_cancel_request) == 0x0232 &&
		          static_cast<int>(net::message_id::fishing_state) == 0x0233 &&
		          static_cast<int>(net::message_id::fishing_bobbers) == 0x0234 &&
		          static_cast<int>(net::notice_code::fishing_not_water) == 56 &&
		          static_cast<int>(net::notice_code::fishing_out_of_range) == 57 &&
		          static_cast<int>(net::notice_code::fishing_bag_full) == 58,
		      "fishing wire: ids 0x0230..0x0234 in every build, notices 56..58");
		check(cast_wire.payload.size() == net::message_id_size + cast_bytes && cast_back.has_value() &&
		          cast_back->rod_row_id == rod_row_id && cast_back->x == -3 && cast_back->y == 16000 &&
		          strike_wire.payload.size() == net::message_id_size + strike_bytes && strike_back.has_value() &&
		          strike_back->event_seq == 0xBEEF && cancel_wire.payload.size() == net::message_id_size &&
		          net::fishing_cancel_request::deserialize(cancel_wire).has_value(),
		      "fishing wire: cast 12 bytes (u64, i16, i16), strike 2 (u16), cancel empty; each round-trips");
		check(state_wire.payload.size() == net::message_id_size + state_bytes && state_back.has_value() &&
		          state_back->state == state_out.state && state_back->reason == state_out.reason &&
		          state_back->event_seq == state_out.event_seq && state_back->x == state_out.x &&
		          state_back->y == state_out.y && state_back->window_ms == state_out.window_ms &&
		          state_back->item_id == state_out.item_id &&
		          bobbers_wire.payload.size() == net::message_id_size + 1 + 2 * bobber_entry_bytes &&
		          bobbers_back.has_value() && bobbers_back->entries == bobbers_out.entries,
		      "fishing wire: fishing_state is 14 bytes and fishing_bobbers 1 + 9 per entry; both round-trip");
		bool trailing_refused = true;
		for (net::message wire : {cast_wire, strike_wire, cancel_wire, state_wire, bobbers_wire})
		{
			wire.payload.push_back(0);
			trailing_refused = trailing_refused && !net::fishing_cast_request::deserialize(wire).has_value() &&
			                   !net::fishing_strike_request::deserialize(wire).has_value() &&
			                   !net::fishing_cancel_request::deserialize(wire).has_value() &&
			                   !net::fishing_state::deserialize(wire).has_value() &&
			                   !net::fishing_bobbers::deserialize(wire).has_value();
		}
		check(trailing_refused, "fishing wire: a trailing byte is refused on all five");

		// 3. THE RIG: Fishing of the seeded shape, a rod, three fish, a one-fish catch table, a shore.
		self_test_rig rig(world, maps);
		const std::optional<shore> water = find_shore(maps);
		check(rig.loaded && water.has_value(), "fishing: the catalogs load and a map has water with a shore");
		if (!rig.loaded || !water.has_value())
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		static_cast<void>(sim.m_item_ids.self_test_seed(minted_row_id_floor));
		sim.m_now_seconds = now;
		sim.m_clients.reserve(2); // held by reference below
		constexpr std::int64_t fishing_id = game::profession_fishing_id;
		std::erase_if(sim.m_profession_roster, [](const profession_definition& row) { return row.id == fishing_id; });
		sim.m_profession_roster.push_back(profession_definition{.id = static_cast<std::uint16_t>(fishing_id),
		                                                        .internal_name = "fishing",
		                                                        .kind = game::profession_kind::secondary,
		                                                        .skill_max = fishing_skill_max,
		                                                        .top_step_cost = fishing_top_cost,
		                                                        .learn_cost_gold = 250});
		item_definition rod;
		rod.id = rod_item_id;
		rod.item_name = "self_test_rod";
		rod.profession_id = static_cast<int>(fishing_id);
		rod.max_durability = rod_durability;
		rig.items.self_test_define(rod);
		item_definition pole = rod;
		pole.id = pole_item_id;
		pole.item_name = "self_test_pole";
		pole.profession_id = 0;
		rig.items.self_test_define(pole);
		for (const auto& [id, value] : {std::pair{cheap_fish_id, cheap_value}, std::pair{middle_fish_id, middle_value},
		                                std::pair{dear_fish_id, dear_value}})
		{
			item_definition fish;
			fish.id = id;
			fish.item_name = "self_test_fish";
			fish.value = value;
			rig.items.self_test_define(fish);
		}
		const gameobject_catalog served = maps.gameobjects();
		const auto install_table = [&maps, &served](const std::vector<drop_list_entry>& entries)
		{
			gameobject_catalog with_table = served;
			with_table.self_test_define_drop_table(fishing::catch_table_id, entries);
			static_cast<void>(maps.replace_gameobjects(with_table));
		};
		const auto entry_of = [](int item_id) { return drop_list_entry{.item_id = item_id, .chance = drop_chance_scale, .qty_min = 1, .qty_max = 1}; };
		install_table({entry_of(cheap_fish_id), entry_of(middle_fish_id), entry_of(dear_fish_id)});
		check(sim.fishing_difficulty_of(cheap_fish_id) == 0 &&
		          sim.fishing_difficulty_of(middle_fish_id) == middle_difficulty &&
		          sim.fishing_difficulty_of(dear_fish_id) == fishing::scale_max &&
		          sim.fishing_difficulty_of(rod_item_id) == 0,
		      "fishing: difficulty derives from the catch table's item values at the cast (0 / 66 / 100)");
		const item_definition* crucian = rig.items.definition_of(crucian_carp_item_id);
		const item_definition* golden = rig.items.definition_of(golden_carp_item_id);
		check(crucian != nullptr && golden != nullptr && crucian->max_stack > 1 && golden->max_stack > 1,
		      "fishing: the seeded raw crucian and golden carp exist and stack");
		if (crucian == nullptr || golden == nullptr)
		{
			static_cast<void>(maps.replace_gameobjects(served));
			return check.ok();
		}
		install_table({entry_of(crucian_carp_item_id)}); // one real fish from here on, so every cast rolls it

		client_session& player = sim.self_test_enter_player(player_id, player_character, water->identity,
		                                                    water->stand.x, water->stand.y);
		client_session& viewer = sim.self_test_enter_player(viewer_id, viewer_character, water->identity,
		                                                    water->viewer_spot.x, water->viewer_spot.y);
		player.max_hp = test_hp;
		player.current_hp = test_hp;
		viewer.known_ids.push_back(player_id); // the viewer sees the fisher
		const auto hold = [&player](std::uint64_t row_id, int item_id, std::uint16_t durability)
		{
			net::inventory_item item;
			item.id = row_id;
			item.item_id = static_cast<std::uint32_t>(item_id);
			item.location = location_inventory;
			item.quantity = 1;
			item.max_durability = rod_durability;
			item.current_durability = durability;
			player.inventory.push_back(item);
		};
		const auto mark_of = [](const client_session& who) { return who.conn.queued_bytes().size(); };
		const auto states_since = [](const client_session& who, std::size_t mark)
		{
			std::vector<net::fishing_state> seen;
			for (const net::message& sent : self_test_queued_messages(who, mark))
			{
				if (const auto state = net::fishing_state::deserialize(sent); state.has_value())
				{
					seen.push_back(*state);
				}
			}
			return seen;
		};
		const auto notice_since = [](const client_session& who, std::size_t mark) -> std::optional<net::notice_code>
		{
			for (const net::message& sent : self_test_queued_messages(who, mark))
			{
				if (const auto notice = net::action_notice::deserialize(sent); notice.has_value())
				{
					return static_cast<net::notice_code>(notice->code);
				}
			}
			return std::nullopt;
		};
		const auto bobbers_since = [](const client_session& who, std::size_t mark)
		{
			std::vector<net::fishing_bobbers> seen;
			for (const net::message& sent : self_test_queued_messages(who, mark))
			{
				if (const auto bundle = net::fishing_bobbers::deserialize(sent); bundle.has_value())
				{
					seen.push_back(*bundle);
				}
			}
			return seen;
		};
		double clock = now;
		const auto cast_at = [&sim, &player, &clock](std::uint64_t row_id, int tile_x, int tile_y)
		{
			clock += past_guard;
			sim.handle_fishing_cast(player, net::fishing_cast_request{.rod_row_id = row_id, .x = pixel_of(tile_x),
			                                                          .y = pixel_of(tile_y)},
			                        clock);
		};
		const auto cast = [&cast_at, &water]() { cast_at(rod_row_id, water->water.x, water->water.y); };
		// The next dip now: a certain pull, or a certain nibble; no chance tick moves it.
		const auto dip = [&sim, &player, &clock](bool pull)
		{
			if (!player.fishing.has_value())
			{
				return;
			}
			player.fishing->chance_percent = pull ? certain_pull : 0.0;
			player.fishing->next_chance_tick_seconds = never;
			player.fishing->next_dip_seconds = clock;
			sim.step_fishing(clock);
		};
		const auto strike = [&sim, &player](std::uint16_t seq, double at)
		{ sim.handle_fishing_strike(player, net::fishing_strike_request{.event_seq = seq}, at); };
		const auto ended_as = [](const std::vector<net::fishing_state>& seen, net::fishing_line_state state,
		                         net::fishing_end_reason reason)
		{ return !seen.empty() && seen.back().state == state && seen.back().reason == reason; };

		// 4. THE REFUSALS: each answers its notice alone, never a fishing_state; nothing is cast.
		hold(rod_row_id, rod_item_id, rod_durability);
		std::size_t mark = mark_of(player);
		cast();
		check(notice_since(player, mark) == net::notice_code::profession_not_learned && states_since(player, mark).empty() &&
		          !player.fishing.has_value(),
		      "fishing: a player who has not learned Fishing is refused with profession_not_learned alone");
		constexpr int low_skill = 10;
		sim.load_character_professions(player, {stored_profession{fishing_id, low_skill, 0}});
		hold(pole_row_id, pole_item_id, rod_durability);
		mark = mark_of(player);
		cast_at(pole_row_id, water->water.x, water->water.y);
		const bool pole_refused = notice_since(player, mark) == net::notice_code::profession_tool_required;
		mark = mark_of(player);
		cast_at(rod_row_id + 1000, water->water.x, water->water.y);
		check(pole_refused && notice_since(player, mark) == net::notice_code::profession_tool_required &&
		          !player.fishing.has_value(),
		      "fishing: an item of no profession, or a row not held, is refused with profession_tool_required");
		find_inventory_item(player, rod_row_id)->current_durability = 0;
		mark = mark_of(player);
		cast();
		check(notice_since(player, mark) == net::notice_code::item_broken && !player.fishing.has_value(),
		      "fishing: a broken rod is refused with item_broken");
		find_inventory_item(player, rod_row_id)->current_durability = rod_durability;
		mark = mark_of(player);
		cast_at(rod_row_id, water->stand.x, water->stand.y);
		check(notice_since(player, mark) == net::notice_code::fishing_not_water && !player.fishing.has_value(),
		      "fishing: a land tile is refused with fishing_not_water");
		sim.handle_fishing_cast(player, net::fishing_cast_request{.rod_row_id = rod_row_id, .x = -1, .y = -1}, clock += past_guard);
		check(!player.fishing.has_value(), "fishing: a negative pixel is off the map, so never water");
		sim.self_test_place(player, water->far.x, water->far.y);
		mark = mark_of(player);
		cast();
		check(notice_since(player, mark) == net::notice_code::fishing_out_of_range && states_since(player, mark).empty() &&
		          !player.fishing.has_value(),
		      "fishing: water beyond the attack reach circle is refused with fishing_out_of_range alone");
		sim.self_test_place(player, water->stand.x, water->stand.y);
		const int bag_limit = sim.m_ground.inventory_max;
		sim.m_ground.inventory_max = sim.bag_slots_used(player);
		mark = mark_of(player);
		cast();
		check(notice_since(player, mark) == net::notice_code::fishing_bag_full && states_since(player, mark).empty() &&
		          !player.fishing.has_value(),
		      "fishing: a bag with no room refuses the cast with fishing_bag_full alone");
		sim.m_ground.inventory_max = bag_limit;

		// 5. A CAST: accepted to the owner, a floating bobber to the viewer (bundled, never to the owner).
		mark = mark_of(player);
		std::size_t viewer_mark = mark_of(viewer);
		cast();
		sim.flush_fishing_bobbers();
		const std::vector<net::fishing_state> accepted = states_since(player, mark);
		const std::vector<net::fishing_bobbers> floating = bobbers_since(viewer, viewer_mark);
		check(player.fishing.has_value() && accepted.size() == 1 &&
		          accepted[0].state == net::fishing_line_state::accepted && accepted[0].event_seq != 0 &&
		          accepted[0].x == pixel_of(water->water.x) && accepted[0].y == pixel_of(water->water.y) &&
		          bobbers_since(player, mark).empty() && floating.size() == 1 && floating[0].entries.size() == 1 &&
		          floating[0].entries[0].owner_id == player_id &&
		          floating[0].entries[0].state == net::fishing_bobber_state::floating,
		      "fishing: a cast is accepted at the clicked pixel; the viewer gets one floating bobber, the owner none");
		mark = mark_of(player);
		sim.handle_fishing_cast(player, net::fishing_cast_request{.rod_row_id = rod_row_id, .x = pixel_of(water->water.x),
		                                                          .y = pixel_of(water->water.y)},
		                        clock + fishing::cast_flood_guard_seconds / 2);
		check(mark_of(player) == mark && player.fishing.has_value(),
		      "fishing: a recast inside the 0.5 s flood guard is dropped without a word");

		// 6. THE STRIKE TABLE.
		const std::uint16_t accepted_seq = player.fishing_event_seq;
		mark = mark_of(player);
		strike(static_cast<std::uint16_t>(accepted_seq + 5), clock);
		check(mark_of(player) == mark && player.fishing.has_value(),
		      "fishing: a strike at a seq never issued is dropped; the line stays out");
		strike(accepted_seq, clock);
		check(ended_as(states_since(player, mark), net::fishing_line_state::lost, net::fishing_end_reason::spooked) &&
		          !player.fishing.has_value(),
		      "fishing: a strike before any pull (before the first nibble) spooks the fish");
		mark = mark_of(player);
		cast_at(rod_row_id, water->water.x, water->water.y); // a loss lifts the flood guard, but the helper waits anyway
		dip(false);
		const std::uint16_t nibble_seq = player.fishing_event_seq;
		dip(true);
		const std::uint16_t pull_seq = player.fishing_event_seq;
		const std::vector<net::fishing_state> crossed = states_since(player, mark);
		strike(nibble_seq, clock);
		check(crossed.size() == 3 && crossed[1].state == net::fishing_line_state::nibble &&
		          crossed[2].state == net::fishing_line_state::pull && crossed[2].window_ms != 0 &&
		          pull_seq != nibble_seq &&
		          ended_as(states_since(player, mark), net::fishing_line_state::lost, net::fishing_end_reason::spooked),
		      "fishing: a strike aimed at a nibble that crossed the pull on the wire stays spooked");
		check(nibble_seq > accepted_seq, "fishing: event_seq rises for the whole session, across casts");

		// The window and its allowance.
		mark = mark_of(player);
		cast();
		dip(true);
		const double window = static_cast<double>(player.fishing->window_ms) / fishing::milliseconds_per_second;
		strike(player.fishing_event_seq, clock + window + fishing::latency_allowance_seconds + clock_step);
		check(ended_as(states_since(player, mark), net::fishing_line_state::lost, net::fishing_end_reason::missed),
		      "fishing: a strike past the window and the 0.25 s allowance misses");
		mark = mark_of(player);
		cast();
		dip(true);
		sim.step_fishing(clock + window + fishing::latency_allowance_seconds + clock_step);
		check(ended_as(states_since(player, mark), net::fishing_line_state::lost, net::fishing_end_reason::missed) &&
		          !player.fishing.has_value(),
		      "fishing: a pull with no strike by the deadline ends lost/missed on the tick");

		// 7. A CATCH: the fish in the bag, the rod worn by one, the mastery up; caught before the inventory update.
		const net::profession_skill_entry before = *learned_profession(player, fishing_id);
		mark = mark_of(player);
		viewer_mark = mark_of(viewer);
		viewer.pending_bobbers.clear(); // the lines above were never flushed: start the bundle clean
		cast();
		dip(true);
		strike(player.fishing_event_seq, clock + window + fishing::latency_allowance_seconds - clock_step);
		sim.flush_fishing_bobbers();
		const std::vector<net::fishing_state> caught = states_since(player, mark);
		std::size_t caught_index = 0;
		std::size_t inventory_index = 0;
		std::size_t index = 0;
		for (const net::message& sent : self_test_queued_messages(player, mark))
		{
			++index;
			if (const auto state = net::fishing_state::deserialize(sent);
			    state.has_value() && state->state == net::fishing_line_state::caught)
			{
				caught_index = index;
			}
			if (net::inventory_update::deserialize(sent).has_value())
			{
				inventory_index = index;
			}
		}
		const net::profession_skill_entry after = *learned_profession(player, fishing_id);
		check(ended_as(caught, net::fishing_line_state::caught, net::fishing_end_reason::none) &&
		          caught.back().item_id == static_cast<std::uint32_t>(crucian_carp_item_id) &&
		          bag_units_of(player, crucian_carp_item_id) == 1 &&
		          caught_index != 0 && inventory_index > caught_index,
		      "fishing: a strike on the pull inside the allowance catches; caught comes before the inventory update");
		check(find_inventory_item(player, rod_row_id)->current_durability == rod_durability - game::profession_tool_wear,
		      "fishing: the rod wears one durability per catch");
		check(after.skill > before.skill || after.progress > before.progress,
		      "fishing: a catch of a fish no more than 20 below the mastery raises it");
		std::vector<net::fishing_bobber_state> viewer_states;
		for (const net::fishing_bobbers& bundle : bobbers_since(viewer, viewer_mark))
		{
			for (const net::fishing_bobber_entry& entry : bundle.entries)
			{
				viewer_states.push_back(entry.state);
			}
		}
		check(viewer_states == std::vector<net::fishing_bobber_state>{net::fishing_bobber_state::floating,
		                                                              net::fishing_bobber_state::under,
		                                                              net::fishing_bobber_state::gone},
		      "fishing: the viewer saw floating, under, gone in one bundle for the tick");
		// A fish far below the mastery gains nothing.
		constexpr int high_skill = 60;
		sim.load_character_professions(player, {stored_profession{fishing_id, high_skill, 0}});
		const net::profession_skill_entry high_before = *learned_profession(player, fishing_id);
		cast();
		dip(true);
		strike(player.fishing_event_seq, clock);
		const net::profession_skill_entry high_after = *learned_profession(player, fishing_id);
		check(bag_units_of(player, crucian_carp_item_id) == 2 && high_after.skill == high_before.skill &&
		          high_after.progress == high_before.progress,
		      "fishing: a fish more than 20 below the mastery is caught but gains nothing");

		// 8. A BAG THAT FILLED during the wait loses the fish: no wear, no gain.
		const std::uint16_t worn_before = find_inventory_item(player, rod_row_id)->current_durability;
		const auto drop_fish = [&player](int item_id)
		{ std::erase_if(player.inventory, [item_id](const net::inventory_item& item) { return item.item_id == static_cast<std::uint32_t>(item_id); }); };
		drop_fish(crucian_carp_item_id); // a held stack would top up
		mark = mark_of(player);
		cast();
		dip(true);
		sim.m_ground.inventory_max = sim.bag_slots_used(player);
		strike(player.fishing_event_seq, clock);
		sim.m_ground.inventory_max = bag_limit;
		check(ended_as(states_since(player, mark), net::fishing_line_state::lost, net::fishing_end_reason::bag_full) &&
		          bag_units_of(player, crucian_carp_item_id) == 0 &&
		          find_inventory_item(player, rod_row_id)->current_durability == worn_before,
		      "fishing: a bag that filled during the wait loses the catch as lost/bag_full, without wear");

		// 8b. THE FISH-PICKING EXPLOIT is gone: with a full bag and one golden carp stack, every cast is accepted
		//     whatever the hidden roll, and a crucian rolled under it is lost at the landing, never refused for free.
		install_table({entry_of(crucian_carp_item_id), entry_of(golden_carp_item_id)});
		net::inventory_item golden_stack;
		golden_stack.id = golden_stack_row_id;
		golden_stack.item_id = static_cast<std::uint32_t>(golden_carp_item_id);
		golden_stack.location = location_inventory;
		golden_stack.quantity = 1;
		player.inventory.push_back(golden_stack);
		sim.m_ground.inventory_max = sim.bag_slots_used(player);
		bool every_cast_accepted = true;
		int crucian_rolls = 0;
		for (int attempt = 0; attempt < exploit_casts; ++attempt)
		{
			mark = mark_of(player);
			cast();
			every_cast_accepted = every_cast_accepted && player.fishing.has_value() && !notice_since(player, mark).has_value();
			crucian_rolls += player.fishing.has_value() && player.fishing->fish_item_id == crucian_carp_item_id ? 1 : 0;
		}
		check(every_cast_accepted && crucian_rolls > 0,
		      std::format("fishing: a full bag with a stack that tops up accepts all {} casts, {} of them rolling the "
		                  "fish that cannot land: no refusal tells the roll",
		                  exploit_casts, crucian_rolls));
		player.fishing->fish_item_id = crucian_carp_item_id;
		mark = mark_of(player);
		dip(true);
		strike(player.fishing_event_seq, clock);
		check(ended_as(states_since(player, mark), net::fishing_line_state::lost, net::fishing_end_reason::bag_full) &&
		          bag_units_of(player, crucian_carp_item_id) == 0,
		      "fishing: the fish that cannot land is lost at the landing (lost/bag_full)");
		cast();
		player.fishing->fish_item_id = golden_carp_item_id;
		const int rows_before = static_cast<int>(player.inventory.size());
		dip(true);
		strike(player.fishing_event_seq, clock);
		check(bag_units_of(player, golden_carp_item_id) == 2 && static_cast<int>(player.inventory.size()) == rows_before,
		      "fishing: the fish that tops up lands into its stack with no new row");
		sim.m_ground.inventory_max = bag_limit;
		drop_fish(golden_carp_item_id);
		install_table({entry_of(crucian_carp_item_id)});

		// 8c. THE CHANCE AND THE FIRST BITE through the tick alone.
		cast();
		const double cast_time = clock;
		const double first_bite = player.fishing->next_dip_seconds;
		const int line_mastery = player.fishing->mastery;
		const int line_difficulty = player.fishing->difficulty;
		mark = mark_of(player);
		sim.step_fishing(cast_time + almost_bite);
		const double built = player.fishing->chance_percent;
		check(first_bite >= cast_time + fishing::first_bite_min_seconds &&
		          first_bite <= cast_time + fishing::first_bite_max_seconds && states_since(player, mark).empty() &&
		          built + sum_tolerance >=
		              ticks_before_bite * fishing::chance_gain(line_mastery, line_difficulty, fishing::unit_draw_min) &&
		          built - sum_tolerance <=
		              ticks_before_bite * fishing::chance_gain(line_mastery, line_difficulty, fishing::unit_draw_max),
		      std::format("fishing: the first bite is 10-12 s out ({:.2f} s) and three 0.5 s ticks build the chance to "
		                  "{:.2f}% with nothing sent",
		                  first_bite - cast_time, built));
		player.fishing->chance_percent = near_cap;
		player.fishing->next_dip_seconds = never;
		sim.step_fishing(cast_time + long_wait);
		const bool capped = player.fishing->chance_percent == fishing::chance_cap_percent;
		player.fishing->next_dip_seconds = cast_time + dip_before_cap;
		sim.step_fishing(cast_time + dip_before_cap);
		const std::vector<net::fishing_state> dipped = states_since(player, mark);
		check(capped && dipped.size() == 1 &&
		          (dipped[0].state == net::fishing_line_state::nibble || dipped[0].state == net::fishing_line_state::pull),
		      "fishing: the chance caps at 99% and a due dip sends exactly one nibble or pull");
		sim.handle_fishing_cancel(player, net::fishing_cancel_request{});

		// 8c2. THE WAIT (HB-0730): the pull never comes before the minimum wait and always by the cap, from the easiest
		//      line (mastery 100 on difficulty 0) to the hardest (mastery 0 on difficulty 100), stepped on the tick alone.
		bool cap_lost = false;
		bool cap_pulled = false;
		const auto pull_wait = [&](int mastery, int difficulty)
		{
			cast();
			const double cast_clock = clock;
			player.fishing->mastery = mastery;
			player.fishing->difficulty = difficulty;
			const std::size_t wait_mark = mark_of(player);
			for (double at = cast_clock; at <= cast_clock + wait_probe_seconds; at += wait_probe_step)
			{
				sim.step_fishing(at);
				for (const net::fishing_state& seen : states_since(player, wait_mark))
				{
					if (seen.state == net::fishing_line_state::pull || seen.state == net::fishing_line_state::lost)
					{
						const bool at_cap = at - cast_clock >= fishing::forced_pull_seconds;
						cap_lost = cap_lost || (at_cap && seen.state == net::fishing_line_state::lost);
						cap_pulled = cap_pulled || (at_cap && seen.state == net::fishing_line_state::pull);
						sim.handle_fishing_cancel(player, net::fishing_cancel_request{});
						return at - cast_clock;
					}
				}
			}
			sim.handle_fishing_cancel(player, net::fishing_cancel_request{});
			return -1.0;
		};
		bool wait_in_band = true;
		double shortest_wait = wait_probe_seconds;
		double longest_wait = 0.0;
		for (int attempt = 0; attempt < wait_casts; ++attempt)
		{
			for (const bool easy : {true, false})
			{
				const double waited = easy ? pull_wait(fishing::scale_max, 0) : pull_wait(0, fishing::scale_max);
				wait_in_band = wait_in_band && waited >= fishing::first_bite_min_seconds &&
				               waited <= fishing::forced_pull_seconds + wait_probe_step;
				shortest_wait = std::min(shortest_wait, waited);
				longest_wait = std::max(longest_wait, waited);
			}
		}
		check(wait_in_band && cap_lost && cap_pulled,
		      std::format("fishing: over {} easy and {} hard casts the line never resolves before {:.0f} s and always by "
		                  "{:.0f} s, as a pull or a loss, both seen at the cap (shortest {:.1f} s, longest {:.1f} s)",
		                  wait_casts, wait_casts, fishing::first_bite_min_seconds, fishing::forced_pull_seconds,
		                  shortest_wait, longest_wait));

		// 8d. THE SEQ WRAPS past 65535 to 1 (0 is never issued). The distance is wrap-aware: 65535, issued just before
		//     the wrap, still spooks; a seq ahead of the newest is forged.
		constexpr std::uint16_t ahead_of_newest = 6;
		player.fishing_event_seq = seq_max;
		mark = mark_of(player);
		cast();
		const std::vector<net::fishing_state> wrapped = states_since(player, mark);
		const std::size_t before_forged = mark_of(player);
		strike(ahead_of_newest, clock);
		const bool forged_dropped =
			mark_of(player) == before_forged && player.fishing.has_value() && player.fishing->forged_strike_logged;
		check(wrapped.size() == 1 && wrapped[0].event_seq == 1 && forged_dropped,
		      "fishing: the seq wraps 65535 -> 1; a strike ahead of the newest is dropped and warned once for the line");
		mark = mark_of(player);
		strike(seq_max, clock);
		check(ended_as(states_since(player, mark), net::fishing_line_state::lost, net::fishing_end_reason::spooked) &&
		          !player.fishing.has_value(),
		      "fishing: a stale seq from just before the wrap (65535) spooks the fish, never reads as forged");

		// 8e. THE ROD GONE at the strike reels the line in, with no fish.
		cast();
		dip(true);
		std::erase_if(player.inventory, [](const net::inventory_item& item) { return item.id == rod_row_id; });
		mark = mark_of(player);
		strike(player.fishing_event_seq, clock);
		check(ended_as(states_since(player, mark), net::fishing_line_state::cancelled,
		               net::fishing_end_reason::interrupted) &&
		          bag_units_of(player, crucian_carp_item_id) == 0,
		      "fishing: a strike after the rod left the bag reels in as cancelled/interrupted, no fish");
		hold(rod_row_id, rod_item_id, rod_durability);

		// 8f. BUSY: a station, object window or NPC conversation drops the cast; every attempt starts the guard.
		player.station_locked = true;
		mark = mark_of(player);
		cast();
		const bool station_dropped = mark_of(player) == mark && !player.fishing.has_value();
		player.station_locked = false;
		player.talk_npc_ucid = busy_npc_ucid;
		cast();
		const bool npc_dropped = mark_of(player) == mark && !player.fishing.has_value();
		player.talk_npc_ucid = 0;
		check(station_dropped && npc_dropped,
		      "fishing: a cast with a station or an NPC conversation open is dropped without a word");
		cast_at(rod_row_id, water->stand.x, water->stand.y); // refused: land
		mark = mark_of(player);
		sim.handle_fishing_cast(player, net::fishing_cast_request{.rod_row_id = rod_row_id, .x = pixel_of(water->water.x),
		                                                          .y = pixel_of(water->water.y)},
		                        clock + fishing::cast_flood_guard_seconds / 2);
		check(mark_of(player) == mark && !player.fishing.has_value(),
		      "fishing: a refused cast starts the flood guard too");
		// A window opening AFTER the cast reels the line in: on the tick, and at a strike.
		cast();
		player.talk_npc_ucid = busy_npc_ucid;
		mark = mark_of(player);
		sim.step_fishing(clock);
		player.talk_npc_ucid = 0;
		const bool talk_reeled = ended_as(states_since(player, mark), net::fishing_line_state::cancelled,
		                                  net::fishing_end_reason::interrupted);
		cast();
		dip(true);
		player.station_locked = true;
		mark = mark_of(player);
		strike(player.fishing_event_seq, clock);
		player.station_locked = false;
		check(talk_reeled &&
		          ended_as(states_since(player, mark), net::fishing_line_state::cancelled,
		                   net::fishing_end_reason::interrupted) &&
		          bag_units_of(player, crucian_carp_item_id) == 0,
		      "fishing: an NPC conversation opened after the cast reels in on the tick, a station at the strike, no fish");

		// 8g. GHOSTS: an entry for an owner the viewer no longer knows travels only as gone.
		viewer.pending_bobbers = {
			net::fishing_bobber_entry{.owner_id = unknown_owner_id, .state = net::fishing_bobber_state::floating},
			net::fishing_bobber_entry{.owner_id = unknown_owner_id, .state = net::fishing_bobber_state::gone}};
		viewer_mark = mark_of(viewer);
		sim.flush_fishing_bobbers();
		const std::vector<net::fishing_bobbers> ghosts = bobbers_since(viewer, viewer_mark);
		check(ghosts.size() == 1 && ghosts[0].entries.size() == 1 &&
		          ghosts[0].entries[0].state == net::fishing_bobber_state::gone,
		      "fishing: a floating entry for an owner out of view is dropped at the send; its gone entry still goes");

		// 9. THE INTERRUPTS, each cancelled/interrupted; the player's own cancel is cancelled/none.
		mark = mark_of(player);
		cast();
		cast();
		const std::vector<net::fishing_state> recast = states_since(player, mark);
		check(recast.size() == 3 && recast[1].state == net::fishing_line_state::cancelled &&
		          recast[1].reason == net::fishing_end_reason::interrupted &&
		          recast[2].state == net::fishing_line_state::accepted && player.fishing.has_value(),
		      "fishing: a cast while a line is out replaces it: cancelled/interrupted, then accepted");
		mark = mark_of(player);
		sim.handle_fishing_cancel(player, net::fishing_cancel_request{});
		check(ended_as(states_since(player, mark), net::fishing_line_state::cancelled, net::fishing_end_reason::none) &&
		          !player.fishing.has_value(),
		      "fishing: the player's cancel reels in as cancelled/none");
		// HB-0815: a cast ends a herb pick in hand, as a pick start reels a line in.
		constexpr std::uint32_t picked_plant_id = self_test_ids::fishing_picked_plant_id; // no plant needs to exist: only the pick's end is read
		player.herb_gather = client_session::herb_gather_job{
			.object_id = picked_plant_id, .map_id = player.map_id, .finishes_at_seconds = clock, .direction = 0};
		mark = mark_of(player);
		cast();
		bool pick_interrupted = false;
		for (const net::message& sent : self_test_queued_messages(player, mark))
		{
			const std::optional<net::herb_gather_state> pick = net::herb_gather_state::deserialize(sent);
			pick_interrupted = pick_interrupted ||
			                   (pick.has_value() && pick->state == net::herb_gather_phase::cancelled &&
			                    pick->reason == net::herb_gather_end_reason::interrupted && pick->object_id == picked_plant_id);
		}
		check(pick_interrupted && !player.herb_gather.has_value() && player.fishing.has_value(),
		      "fishing: a cast ends a herb pick in hand as cancelled/interrupted");
		sim.handle_fishing_cancel(player, net::fishing_cancel_request{});
		cast();
		sim.apply_health_delta(player, -1, health_source{}, nullptr, clock, damage_delivery::status_tick);
		check(player.fishing.has_value(), "fishing: a damage-over-time tick does not reel the line in");
		mark = mark_of(player);
		sim.apply_health_delta(player, -1, health_source{}, nullptr, clock, damage_delivery::melee);
		check(ended_as(states_since(player, mark), net::fishing_line_state::cancelled,
		               net::fishing_end_reason::interrupted),
		      "fishing: a flinching blow reels the line in as cancelled/interrupted");
		cast();
		net::move_request step;
		step.from_x = static_cast<std::int16_t>(water->stand.x);
		step.from_y = static_cast<std::int16_t>(water->stand.y);
		step.to_x = static_cast<std::int16_t>(water->step.x);
		step.to_y = static_cast<std::int16_t>(water->step.y);
		step.direction = static_cast<std::uint8_t>(
			game::direction_from_delta(water->step.x - water->stand.x, water->step.y - water->stand.y));
		mark = mark_of(player);
		sim.handle_move(player, step, clock);
		const bool stepped = player.entity.tile_x() == water->step.x && player.entity.tile_y() == water->step.y;
		check(stepped && ended_as(states_since(player, mark), net::fishing_line_state::cancelled,
		                          net::fishing_end_reason::interrupted),
		      "fishing: an accepted step reels the line in as cancelled/interrupted");
		sim.self_test_place(player, water->stand.x, water->stand.y);
		cast();
		std::erase_if(player.inventory, [](const net::inventory_item& item) { return item.id == rod_row_id; });
		mark = mark_of(player);
		sim.step_fishing(clock);
		check(ended_as(states_since(player, mark), net::fishing_line_state::cancelled,
		               net::fishing_end_reason::interrupted),
		      "fishing: the rod leaving the bag reels the line in on the next tick");
		hold(rod_row_id, rod_item_id, rod_durability);

		// 10. A VIEWER ARRIVING sees a line already out; bundles split at the u8 cap, one message per 255 entries.
		cast();
		dip(true);
		viewer.pending_bobbers.clear();
		sim.note_bobber_on_appear(viewer, player_id);
		check(viewer.pending_bobbers.size() == 1 && viewer.pending_bobbers[0].state == net::fishing_bobber_state::under,
		      "fishing: a fisher coming into view brings its bobber (under, on a pull) into the next bundle");
		// The step in section 9 restreamed the fisher out of the far viewer's range: it sees the fisher again.
		if (!known_contains(viewer.known_ids, player_id))
		{
			viewer.known_ids.push_back(player_id);
		}
		viewer.pending_bobbers.assign(bundle_overflow, net::fishing_bobber_entry{.owner_id = player_id});
		viewer_mark = mark_of(viewer);
		sim.flush_fishing_bobbers();
		const std::vector<net::fishing_bobbers> split = bobbers_since(viewer, viewer_mark);
		check(split.size() == 2 && split[0].entries.size() == net::max_fishing_bobbers &&
		          split[1].entries.size() == bundle_overflow - net::max_fishing_bobbers && viewer.pending_bobbers.empty(),
		      "fishing: 300 pending entries go as two bundles (255 + 45), and the pending list empties");
		sim.handle_fishing_cancel(player, net::fishing_cancel_request{});

		// 11. CATCHES IN A ROW (the 2026-10-22 dev data-loss report): each non-stacking catch mints a fresh row id from
		//     the shared item allocator, and each queues one atomic unit holding its player_items insert.
		constexpr int catches_in_a_row = 5;
		install_table({entry_of(cheap_fish_id)}); // max_stack 1: every catch is a new row
		const auto catch_units = [&rig]()
		{
			std::vector<write_unit> found;
			for (write_unit& unit : rig.writer.self_test_outgoing_units())
			{
				if (unit.label == unit_fishing_catch)
				{
					found.push_back(std::move(unit));
				}
			}
			return found;
		};
		const std::size_t units_before = catch_units().size();
		for (int caught_count = 0; caught_count < catches_in_a_row; ++caught_count)
		{
			cast();
			dip(true);
			strike(player.fishing_event_seq, clock);
		}
		std::vector<std::uint64_t> fish_row_ids;
		for (const net::inventory_item& item : player.inventory)
		{
			if (item.item_id == static_cast<std::uint32_t>(cheap_fish_id))
			{
				fish_row_ids.push_back(item.id);
			}
		}
		std::ranges::sort(fish_row_ids);
		const bool row_ids_unique = std::ranges::adjacent_find(fish_row_ids) == fish_row_ids.end();
		const bool row_ids_minted = std::ranges::all_of(
			fish_row_ids, [](std::uint64_t row_id) { return row_id >= static_cast<std::uint64_t>(minted_row_id_floor); });
		const std::vector<write_unit> units = catch_units();
		const bool one_insert_each =
			units.size() == units_before + catches_in_a_row &&
			std::ranges::all_of(units.begin() + static_cast<std::ptrdiff_t>(units_before), units.end(),
			                    [](const write_unit& unit)
			                    {
				                    return unit.atomic &&
				                           std::ranges::count_if(unit.ops, [](const write_op& op)
				                                                 {
					                                                 return op.kind == write_kind::insert &&
					                                                        op.table == player_items_table;
				                                                 }) == 1;
			                    });
		check(fish_row_ids.size() == static_cast<std::size_t>(catches_in_a_row) && row_ids_unique && row_ids_minted &&
		          one_insert_each,
		      std::format("fishing: {} catches in a row mint {} distinct row ids from the shared allocator, each queued "
		                  "as one atomic unit with its player_items insert",
		                  catches_in_a_row, fish_row_ids.size()));

		// 12. HB-0845: a refused catch leaves the bag - its row never landed, so memory matches the database
		{
			const std::vector<write_unit> landed = catch_units();
			const bool has_last = !landed.empty() && static_cast<bool>(landed.back().on_refused) && !fish_row_ids.empty();
			const std::uint64_t refused_row = has_last ? fish_row_ids.back() : 0;
			if (has_last)
			{
				sim.undo_ledger_postings(landed.back().ledger); // the worker's hook, then the unit's own handler
				landed.back().on_refused();
			}
			const bool gone = std::ranges::none_of(player.inventory, [refused_row](const net::inventory_item& item)
			                                       { return item.id == refused_row; });
			const bool others_kept = std::ranges::count_if(player.inventory, [](const net::inventory_item& item)
			                                               { return item.item_id == static_cast<std::uint32_t>(cheap_fish_id); }) ==
			                         catches_in_a_row - 1;
			check(has_last && gone && others_kept,
			      "fishing (HB-0845): a refused catch's row leaves the bag; the catches that landed stay");
		}

		static_cast<void>(maps.replace_gameobjects(served));
		return check.ok();
	}

} // namespace hb::server

#endif
