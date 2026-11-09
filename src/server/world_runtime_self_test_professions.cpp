#include "world_runtime.h"
#include "world_runtime_self_test_ids.h"

#include "shared/game/dialogue.h"
#include "shared/game/gameobject.h"
#include "shared/game/item.h"
#include "shared/game/profession.h"
#include "shared/game/skill_curve.h"
#include "shared/util/self_test.h"

#include "schema/models/models.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// HB-0645: resource nodes and professions on the self-test's real catalogs, with a synthetic node type, tool and
// profession installed for the test. Debug builds only. Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	namespace
	{
		// The pre-HB-0645 curve divisor: steep, cubed (user, 2026-10-13), (n+1)^3 over 100^3.
		constexpr std::uint64_t mastery_curve_divisor = 100ULL * 100ULL * 100ULL;

		// The pre-HB-0645 mastery step cost, kept here verbatim as the reference the shared lift must match.
		[[nodiscard]] std::uint32_t reference_mastery_step_cost(int from_mastery, int top_step_cost,
		                                                        std::uint64_t divisor, std::uint32_t floor)
		{
			const auto reach = static_cast<std::uint64_t>(std::max(0, from_mastery + 1));
			const auto top = static_cast<std::uint64_t>(std::max(0, top_step_cost));
			const std::uint64_t cost = (top * reach * reach * reach + divisor - 1) / divisor;
			return static_cast<std::uint32_t>(std::max<std::uint64_t>(floor, cost));
		}
	} // namespace

	bool world_runtime::self_test_professions(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		// 1. THE MASTERY CURVE IS UNCHANGED by the shared lift: every step of three top costs, and a long advance.
		const std::array reference_top_costs = {3000, 5000, 10000};
		bool steps_match = true;
		for (const int top : reference_top_costs)
		{
			for (int from = 0; from < net::mastery_max; ++from)
			{
				steps_match = steps_match && mastery_step_cost(from, top) ==
				                                 reference_mastery_step_cost(from, top, mastery_curve_divisor,
				                                                             mastery_step_cost_floor);
			}
		}
		check(steps_match, "professions: every mastery step cost (tops 3000/5000/10000) equals the pre-lift formula");
		constexpr std::uint32_t long_advance_units = 250'000; // past the whole 0..100 climb at 10000
		constexpr int reference_top = 10000;
		int expected_value = 0;
		std::uint64_t expected_pool = long_advance_units;
		while (expected_value < net::mastery_max)
		{
			const std::uint32_t cost = reference_mastery_step_cost(expected_value, reference_top, mastery_curve_divisor,
			                                                       mastery_step_cost_floor);
			if (expected_pool < cost)
			{
				break;
			}
			expected_pool -= cost;
			++expected_value;
		}
		expected_pool = expected_value >= net::mastery_max ? 0 : expected_pool;
		const mastery_advance long_advance = advance_mastery(0, 0, long_advance_units, reference_top);
		check(long_advance.mastery == expected_value && long_advance.progress == expected_pool,
		      std::format("professions: a long mastery advance lands where the pre-lift loop did ({} / {})",
		                  long_advance.mastery, long_advance.progress));

		// The profession curve: the floor at the bottom, the quarter-cost top, the 251,606-strike climb at gap 0.
		constexpr int mining_top_cost = 2500;
		constexpr std::uint64_t mining_climb_strikes = 251'606;
		std::uint64_t climb = 0;
		for (int skill = game::profession_skill_start; skill < game::profession_skill_max; ++skill)
		{
			climb += game::skill_step_cost(game::profession_curve, skill, mining_top_cost);
		}
		check(climb == mining_climb_strikes,
		      std::format("professions: the 1..400 climb at top 2500 is 251,606 full strikes ({})", climb));

		// 2. THE RIG: a synthetic profession, tool, node type, and area on clear ground.
		constexpr int field_half = 4;
		constexpr std::uint32_t player_id = 0x7F000645;
		constexpr std::int64_t player_character = 90'645;
		constexpr std::int64_t player_account = 90'646;
		constexpr std::int64_t minted_row_id_floor = 645'000;
		constexpr std::uint16_t test_profession = 250;      // outside every seeded professions id
		constexpr int pick_id = self_test_ids::professions_pick;                     // outside every seeded item id
		constexpr std::uint64_t pick_row_id = self_test_ids::professions_pick;
		constexpr std::int64_t node_type = self_test_ids::professions_pick;          // outside every seeded gameobjects id
		constexpr std::uint16_t node_display = 1;            // any art id: nothing draws in a test
		constexpr int required_skill = 10;
		constexpr int hits_to_deplete = 3;
		constexpr int pick_durability = 100;
		constexpr double respawn_delay = 2.0;
		constexpr double now = 200.0;
		constexpr double tick_margin = 0.01;
		constexpr std::int64_t learn_cost = 1000;
		constexpr std::int64_t purse = 1500;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "professions: the catalogs load and a map has clear ground");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		static_cast<void>(sim.m_item_ids.self_test_seed(minted_row_id_floor));
		sim.m_now_seconds = now;
		sim.m_clients.reserve(1); // held by reference below
		sim.m_profession_roster.push_back(profession_definition{.id = test_profession,
		                                                        .internal_name = "self_test_profession",
		                                                        .skill_max = game::profession_skill_max,
		                                                        .top_step_cost = mining_top_cost,
		                                                        .learn_cost_gold = learn_cost});
		item_definition pick;
		pick.id = pick_id;
		pick.item_name = "self_test_pick";
		pick.is_equippable = true;
		pick.equip_position = static_cast<int>(game::equip_position::right_hand);
		pick.item_type = static_cast<int>(game::item_type::tool);
		pick.item_sub_type = static_cast<int>(game::item_sub_type::pickaxe);
		pick.profession_id = test_profession;
		pick.max_durability = pick_durability;
		rig.items.self_test_define(pick);

		const gameobject_catalog served = maps.gameobjects();
		gameobject_catalog with_node = served;
		gameobject_definition node_definition;
		node_definition.display_id = node_display;
		node_definition.category = game::gameobject_category::resource;
		node_definition.footprint = {game::footprint_offset{.dx = 0, .dy = 0}};
		constexpr std::int64_t gem_table = self_test_ids::professions_gem;
		constexpr int gem_item_id = self_test_ids::professions_gem;
		constexpr int permille_full = hb::shared::schema::models::drop_chance_permille_max;
		item_definition gem;
		gem.id = gem_item_id;
		gem.item_name = "self_test_gem";
		gem.max_durability = 0;
		rig.items.self_test_define(gem);
		with_node.self_test_define_drop_table(gem_table, {drop_list_entry{.item_id = gem_item_id, .chance = drop_chance_scale, .qty_min = 1, .qty_max = 1}});
		constexpr std::int64_t ore_table = self_test_ids::professions_ore;
		constexpr int ore_item_id = self_test_ids::professions_ore;
		item_definition ore;
		ore.id = ore_item_id;
		ore.item_name = "self_test_ore";
		rig.items.self_test_define(ore);
		with_node.self_test_define_drop_table(ore_table, {drop_list_entry{.item_id = ore_item_id, .chance = drop_chance_scale, .qty_min = 1, .qty_max = 1}});
		node_definition.resource = gameobject_resource_rule{.profession_id = test_profession,
		                                                    .required_item_type = pick.item_type,
		                                                    .required_item_sub_type = pick.item_sub_type,
		                                                    .required_skill = required_skill,
		                                                    .hits_to_deplete = hits_to_deplete,
		                                                    .yields = {resource_yield{gem_table, permille_full, permille_full},
		                                                               resource_yield{ore_table, permille_full, permille_full}}};
		with_node.self_test_define(node_type, node_definition);
		static_cast<void>(maps.replace_gameobjects(with_node));

		const game::tile_coord centre = field->centre;
		const std::int64_t map_id = field->identity.id;
		resource_area area;
		area.id = node_type;
		area.map_id = map_id;
		area.range_x = centre.x + 1;
		area.range_y = centre.y;
		area.range_width = 1;
		area.range_height = 1; // one tile: the node always returns beside the player
		area.spawn_limit = 1;
		area.respawn_delay_seconds = respawn_delay;
		area.members = {{node_type, 1}};
		sim.m_resource_areas = {area};
		sim.m_resource_nodes.clear();
		sim.tick_resource_areas(now);
		const std::uint32_t node_id =
			sim.m_resource_areas.front().alive.empty() ? 0 : sim.m_resource_areas.front().alive.front();
		const game::map_data* tiles = maps.map_of(map_id);
		check(node_id != 0 && maps.is_resource_node(node_id) && tiles != nullptr &&
		          tiles->is_object_blocked(centre.x + 1, centre.y),
		      "professions: an area places its node on the tick, and the node blocks its tile");

		// A node's charges roll in [2, ceiling] (user 2026-10-23); pinned below to the ceiling so the strikes are exact.
		{
			constexpr int charge_ceiling = 5;
			constexpr int charge_samples = 400; // seeded draws: both ends of a 4-value range show with near certainty
			constexpr std::uint64_t charge_seed = 20'261'023;
			const auto rolled_node = sim.m_resource_nodes.find(node_id);
			check(rolled_node != sim.m_resource_nodes.end() && rolled_node->second.hits_left >= game::resource_min_charges &&
			          rolled_node->second.hits_left <= hits_to_deplete,
			      "professions: a placed node's charges fall in [2, its ceiling]");
			gameobject_resource_rule tall;
			tall.hits_to_deplete = charge_ceiling;
			int lowest = charge_ceiling;
			int highest = 0;
			sim.m_roll.seed(charge_seed);
			for (int sample = 0; sample < charge_samples; ++sample)
			{
				const int charges = sim.roll_resource_charges(tall);
				lowest = std::min(lowest, charges);
				highest = std::max(highest, charges);
			}
			check(lowest == game::resource_min_charges && highest == charge_ceiling,
			      std::format("professions: rolled charges stay in [2, {}] and both ends occur (saw {}..{})", charge_ceiling,
			                  lowest, highest));
			gameobject_resource_rule one;
			one.hits_to_deplete = 1;
			gameobject_resource_rule two;
			two.hits_to_deplete = game::resource_min_charges;
			check(sim.roll_resource_charges(one) == 1 && sim.roll_resource_charges(two) == game::resource_min_charges,
			      "professions: a ceiling of 1 is exactly 1 and a ceiling of 2 is exactly 2");
			sim.m_resource_nodes.at(node_id).hits_left = hits_to_deplete;
		}

		client_session& player = sim.self_test_enter_player(player_id, player_character, field->identity, centre.x,
		                                                    centre.y);
		player.account_id = player_account;
		const auto notice_sent = [&player](std::size_t mark, net::notice_code code)
		{
			for (const net::message& sent : self_test_queued_messages(player, mark))
			{
				const std::optional<net::action_notice> notice = net::action_notice::deserialize(sent);
				if (notice.has_value() && notice->code == static_cast<std::uint16_t>(code))
				{
					return true;
				}
			}
			return false;
		};
		// The swing plays at the request (attack_hit_pending) and the strike lands in a swing resolution at the impact.
		const auto swing_pending = [&player, node_id](std::size_t mark)
		{
			for (const net::message& sent : self_test_queued_messages(player, mark))
			{
				const std::optional<net::attack_event> event = net::attack_event::deserialize(sent);
				if (event.has_value() && event->target_id == node_id && event->hit == net::attack_hit_pending)
				{
					return true;
				}
			}
			return false;
		};
		const auto resolution_of = [&player, node_id](std::size_t mark) -> std::optional<net::swing_resolution>
		{
			for (const net::swing_resolution& entry : self_test_swing_resolutions(player, mark))
			{
				if (entry.target_id == node_id)
				{
					return entry;
				}
			}
			return std::nullopt;
		};
		const auto strike_landed = [&resolution_of](std::size_t mark)
		{
			const std::optional<net::swing_resolution> landed = resolution_of(mark);
			return landed.has_value() && landed->outcome == net::swing_outcome::landed &&
			       landed->damage == game::resource_strike_charges;
		};
		const auto hits_left = [&sim, node_id]()
		{
			const auto found = sim.m_resource_nodes.find(node_id);
			return found != sim.m_resource_nodes.end() ? found->second.hits_left : -1;
		};
		net::attack_request strike;
		strike.target_id = node_id;
		strike.stance = 1; // combat stance: a peace-stance strike is ignored (HB-0654)
		constexpr double impact_delay = 0.27; // the 600 ms swing's impact (0.45)
		// A strike requested at `at` and flushed at its impact.
		const auto strike_to_impact = [&sim, &player, &strike, impact_delay](double at)
		{
			sim.handle_resource_strike(player, strike, at, impact_delay);
			sim.flush_pending_swing(player.entity.id(), at + impact_delay);
		};

		// 3. THE GATES, each refusing with its notice and leaving the node whole.
		std::size_t mark = player.conn.queued_bytes().size();
		sim.handle_resource_strike(player, strike, now, impact_delay);
		check(notice_sent(mark, net::notice_code::profession_tool_required) && hits_left() == hits_to_deplete,
		      "professions: no tool equipped is refused with profession_tool_required");
		net::inventory_item held_pick;
		held_pick.id = pick_row_id;
		held_pick.item_id = static_cast<decltype(held_pick.item_id)>(pick_id);
		held_pick.location = location_inventory;
		held_pick.max_durability = static_cast<std::uint16_t>(pick_durability);
		held_pick.current_durability = static_cast<std::uint16_t>(pick_durability);
		player.inventory.push_back(held_pick);
		mark = player.conn.queued_bytes().size();
		sim.handle_resource_strike(player, strike, now, impact_delay);
		check(notice_sent(mark, net::notice_code::profession_tool_required) && hits_left() == hits_to_deplete,
		      "professions: the tool in the bag, not equipped, is refused with profession_tool_required");
		find_inventory_item(player, pick_row_id)->location = location_equipped;
		mark = player.conn.queued_bytes().size();
		sim.handle_resource_strike(player, strike, now, impact_delay);
		check(notice_sent(mark, net::notice_code::profession_not_learned) && hits_left() == hits_to_deplete,
		      "professions: an unlearned profession is refused with profession_not_learned");
		sim.load_character_professions(player, {stored_profession{test_profession, required_skill - 1, 0}});
		mark = player.conn.queued_bytes().size();
		sim.handle_resource_strike(player, strike, now, impact_delay);
		check(notice_sent(mark, net::notice_code::profession_skill_too_low) && hits_left() == hits_to_deplete,
		      "professions: a skill one below required_skill is refused with profession_skill_too_low");

		// 4. A LANDED STRIKE at gap 0: the swing with damage 1, one hit spent, a full unit (100 hundredths) gained.
		sim.load_character_professions(player, {stored_profession{test_profession, required_skill, 0}});

		// A PEACE-STANCE strike with every gate passing changes nothing and says nothing (HB-0654).
		constexpr double stamp_sentinel = -500.0; // a time no real strike stamps, so an overwrite shows
		player.last_attack_seconds = stamp_sentinel;
		const double hold_before = player.move_hold_until;
		const std::size_t pending_before = sim.m_pending_swings.size();
		net::attack_request peace_strike = strike;
		peace_strike.stance = world_runtime::stance_peace;
		mark = player.conn.queued_bytes().size();
		sim.handle_resource_strike(player, peace_strike, now, impact_delay);
		check(player.conn.queued_bytes().size() == mark && !swing_pending(mark) &&
		          !notice_sent(mark, net::notice_code::profession_tool_required) && hits_left() == hits_to_deplete &&
		          player.last_attack_seconds == stamp_sentinel && player.move_hold_until == hold_before &&
		          sim.m_pending_swings.size() == pending_before && !sim.m_pending_swings.contains(player.entity.id()),
		      "professions: a peace-stance strike queues nothing, spends no hit and leaves the cooldown, hold and swings alone");

		mark = player.conn.queued_bytes().size();
		sim.handle_resource_strike(player, strike, now, impact_delay);
		const bool pending_untouched = swing_pending(mark) && hits_left() == hits_to_deplete &&
		                               sim.m_pending_swings.contains(player.entity.id()) &&
		                               learned_profession(player, test_profession)->progress == 0;
		check(pending_untouched, "professions: the strike plays as a pending swing and spends nothing at the request");
		sim.cancel_pending_swing(player.entity.id()); // what a flinch, a step and a warp call
		const std::optional<net::swing_resolution> cancelled = resolution_of(mark);
		check(cancelled.has_value() && cancelled->outcome == net::swing_outcome::cancelled &&
		          hits_left() == hits_to_deplete && learned_profession(player, test_profession)->progress == 0,
		      "professions: a cancelled strike resolves cancelled, spends no hit and gains nothing");
		mark = player.conn.queued_bytes().size();
		sim.handle_resource_strike(player, strike, now, impact_delay);
		find_inventory_item(player, pick_row_id)->location = location_inventory; // unequipped mid-swing
		sim.flush_pending_swing(player.entity.id(), now + impact_delay);
		const std::optional<net::swing_resolution> unarmed = resolution_of(mark);
		check(unarmed.has_value() && unarmed->outcome == net::swing_outcome::missed &&
		          hits_left() == hits_to_deplete && learned_profession(player, test_profession)->progress == 0,
		      "professions: a tool taken off before the impact misses: the gates are judged again at the impact");
		find_inventory_item(player, pick_row_id)->location = location_equipped;
		// The harvest roll is the first draw after a seed: find a seed whose first draw lands (or misses) at gap 0.
		const auto seed_harvest = [&sim](bool succeed)
		{
			const int chance = game::profession_harvest_chance_percent(required_skill, required_skill);
			for (std::uint64_t seed = 1;; ++seed)
			{
				hb::shared::util::rng probe(seed);
				if ((probe.range(1, game::profession_harvest_chance_full) <= chance) == succeed)
				{
					sim.m_roll.seed(seed);
					return;
				}
			}
		};
		const auto gems_and_ore_on_ground = [&sim]()
		{
			return std::ranges::count_if(sim.m_ground_items, [](const auto& item)
			                             { return item.item_id == gem_item_id || item.item_id == ore_item_id; });
		};

		// A swing that finds nothing: lands with damage 0, spends no charge, still gains skill and drops nothing.
		seed_harvest(false);
		const auto ground_before_miss = gems_and_ore_on_ground();
		mark = player.conn.queued_bytes().size();
		strike_to_impact(now);
		const std::optional<net::swing_resolution> empty_swing = resolution_of(mark);
		const net::profession_skill_entry* learned = learned_profession(player, test_profession);
		check(empty_swing.has_value() && empty_swing->outcome == net::swing_outcome::landed && empty_swing->damage == 0 &&
		          empty_swing->killed == 0 && hits_left() == hits_to_deplete && gems_and_ore_on_ground() == ground_before_miss &&
		          learned != nullptr && learned->skill == required_skill &&
		          learned->progress == game::profession_progress_scale &&
		          player.professions_unsent && player.professions_unsaved.contains(test_profession),
		      "professions: a swing that drops nothing lands with damage 0, spends no charge and still gains 100 hundredths");
		check(find_inventory_item(player, pick_row_id)->current_durability == pick_durability,
		      "professions: the first strike does not wear the tool");

		// A swing that drops: damage 1, one charge spent.
		seed_harvest(true);
		mark = player.conn.queued_bytes().size();
		strike_to_impact(now);
		check(strike_landed(mark) && hits_left() == hits_to_deplete - 1 && gems_and_ore_on_ground() == ground_before_miss + 1,
		      "professions: a swing that drops lands (damage 1), spends one charge and leaves its item");
		check(find_inventory_item(player, pick_row_id)->current_durability == pick_durability - game::profession_tool_wear,
		      "professions: the second strike wears the tool by one");

		// 4b. THE GEM DROP (HB-0662): a certain chance drops the table's item on the miner's own tile; chance 0 drops none.
		{
			const gameobject_resource_rule& rule = *maps.gameobject_of(node_type)->resource;
			const auto gems_on_miner_tile = [&sim, &player, map_id]()
			{
				return std::ranges::count_if(sim.m_ground_items, [&player, map_id](const auto& item)
				                             { return item.item_id == gem_item_id && item.map_id == map_id &&
				                                      item.x == player.entity.tile_x() && item.y == player.entity.tile_y(); });
			};
			const auto before = gems_on_miner_tile();
			const auto ore_on_ground = [&sim]()
			{ return std::ranges::count_if(sim.m_ground_items, [](const auto& item) { return item.item_id == ore_item_id; }); };
			// rolls, then places what was rolled; true when a drop was rolled
			const auto roll_and_place = [&sim, &player](const gameobject_resource_rule& from)
			{
				const std::optional<world_runtime::resource_drop> rolled = sim.roll_resource_drop(from, required_skill);
				if (rolled.has_value())
				{
					sim.place_resource_drop(player, *rolled, node_type);
				}
				return rolled.has_value();
			};
			static_cast<void>(roll_and_place(rule));
			check(gems_on_miner_tile() == before + 1 && ore_on_ground() == 0,
			      "professions: a hit on the rare tier drops its item under the miner and rolls no common tier (no ore)");
			{
				// HB-0845: a refused gather's pile leaves the ground (its insert never landed)
				const auto gems_then = gems_on_miner_tile();
				const bool rolled_again = roll_and_place(rule);
				std::optional<write_unit> refused;
				for (write_unit& unit : rig.writer.self_test_outgoing_units())
				{
					if (unit.label == unit_drop)
					{
						refused = std::move(unit);
					}
				}
				const bool placed_again = gems_on_miner_tile() == gems_then + 1;
				const bool watched = refused.has_value() && static_cast<bool>(refused->on_refused);
				if (watched)
				{
					sim.undo_ledger_postings(refused->ledger);
					refused->on_refused();
				}
				check(rolled_again && placed_again && watched && gems_on_miner_tile() == gems_then,
				      "professions (HB-0845): a refused gather unit's pile leaves the miner's tile");
			}
			gameobject_resource_rule gem_missed = rule;
			gem_missed.yields.front().chance_at_requirement_permille = 0;
			gem_missed.yields.front().chance_at_max_permille = 0;
			static_cast<void>(roll_and_place(gem_missed));
			check(ore_on_ground() == 1 && gems_on_miner_tile() == before + 1,
			      "professions: a miss on the rare tier falls through to the common tier (ore, no second gem)");
			// a full miner's tile (per_tile_max = what lies there) loses the gem, silently
			const int per_tile_before = sim.m_ground.per_tile_max;
			sim.m_ground.per_tile_max = static_cast<int>(gems_on_miner_tile());
			const auto total_gems = [&sim]()
			{ return std::ranges::count_if(sim.m_ground_items, [](const auto& item) { return item.item_id == gem_item_id; }); };
			const auto gems_before_full = total_gems();
			const std::size_t full_mark = player.conn.queued_bytes().size();
			check(roll_and_place(rule) && total_gems() == gems_before_full &&
			          !notice_sent(full_mark, net::notice_code::ground_tile_full),
			      "professions: a gem rolled onto a full tile is lost (nothing placed, no notice) but still counts as a drop");
			sim.m_ground.per_tile_max = per_tile_before;
			gameobject_resource_rule none = rule;
			for (resource_yield& tier : none.yields)
			{
				tier.chance_at_requirement_permille = 0;
				tier.chance_at_max_permille = 0;
			}
			check(!roll_and_place(none) && gems_on_miner_tile() == before + 1 && ore_on_ground() == 1,
			      "professions: zero drop chances drop nothing");
			// the interpolation: T2 20 -> 50 from 85, T4 100 -> 250 from 325, flat T5 500 at 400
			check(game::profession_drop_chance_permille(85, 85, 20, 50) == 20 &&
			          game::profession_drop_chance_permille(400, 85, 20, 50) == 50 &&
			          game::profession_drop_chance_permille(243, 85, 20, 50) == 35 &&
			          game::profession_drop_chance_permille(400, 400, 500, 500) == 500 &&
			          game::profession_drop_chance_permille(1, 400, 500, 500) == 500,
			      "professions: the drop chance runs linearly from the requirement to 400 and is flat at requirement 400");
			check(game::profession_harvest_chance_percent(325, 325) == 10 &&
			          game::profession_harvest_chance_percent(375, 325) == 100 &&
			          game::profession_harvest_chance_percent(350, 325) == 55 &&
			          game::profession_harvest_chance_percent(400, 400) == 100 &&
			          game::profession_harvest_chance_percent(399, 400) == 0,
			      "professions: the strike success runs 10% at the requirement to 100% at +50, and is 100% at requirement 400");
		}

		// 5. THE GAIN FALLOFF: gap 25 gains 55 hundredths, gap 50 and beyond the floor of 10.
		constexpr int half_gap = 25;
		constexpr std::uint32_t half_gap_gain = 55;
		constexpr int far_gap = 120;
		check(game::profession_gain_hundredths(required_skill + half_gap, required_skill) == half_gap_gain &&
		          game::profession_gain_hundredths(required_skill + far_gap, required_skill) ==
		              static_cast<std::uint32_t>(game::profession_gain_floor_percent),
		      "professions: the gain falls linearly from 100 at gap 0 to the floor 10 at gap 50 and beyond");
		sim.load_character_professions(player, {stored_profession{test_profession, required_skill + far_gap, 0}});
		mark = player.conn.queued_bytes().size();
		strike_to_impact(now);
		learned = learned_profession(player, test_profession);
		check(strike_landed(mark) && learned != nullptr &&
		          learned->progress == static_cast<std::uint32_t>(game::profession_gain_floor_percent),
		      "professions: a strike at gap 120 gains the floor of 10 hundredths");
		check(strike_landed(mark) && hits_left() == hits_to_deplete - 2 &&
		          find_inventory_item(player, pick_row_id)->current_durability == pick_durability - game::profession_tool_wear,
		      "professions: the third strike drops again (second charge) and does not wear the tool");

		// 6. DEPLETION: the last hit kills the node, frees its tile and holds the area's slot for the delay.
		mark = player.conn.queued_bytes().size();
		strike_to_impact(now);
		const std::optional<net::swing_resolution> last_blow = resolution_of(mark);
		const bool killed = last_blow.has_value() && last_blow->killed == 1;
		check(killed && !maps.is_resource_node(node_id) && sim.m_resource_nodes.empty() &&
		          !tiles->is_object_blocked(centre.x + 1, centre.y) && sim.m_resource_areas.front().alive.empty() &&
		          sim.m_resource_areas.front().respawn_due.size() == 1,
		      "professions: the last hit kills the node (killed 1), unblocks its tile and holds the slot");
		check(find_inventory_item(player, pick_row_id)->current_durability == pick_durability - 2 * game::profession_tool_wear,
		      "professions: the fourth strike wears the tool again (one wear per two strikes)");
		mark = player.conn.queued_bytes().size();
		sim.handle_resource_strike(player, strike, now, impact_delay);
		check(self_test_queued_messages(player, mark).empty() && !sim.m_pending_swings.contains(player.entity.id()),
		      "professions: a strike at a gone node is dropped silently");

		// 7. RESPAWN after the delay from the depleting impact, not before (the player stands clear of the area's one tile).
		sim.tick_resource_areas(now + impact_delay + respawn_delay - tick_margin);
		const bool held_before = sim.m_resource_areas.front().alive.empty();
		// A corpse on the area's one tile holds it too, though the tile index lists living bodies only.
		player.entity.set_tile(static_cast<std::int16_t>(centre.x + 1), static_cast<std::int16_t>(centre.y));
		player.dead = true;
		sim.sync_tile(player);
		sim.tick_resource_areas(now + impact_delay + respawn_delay + tick_margin);
		const bool corpse_held =
			sim.m_resource_areas.front().alive.empty() && !tiles->is_object_blocked(centre.x + 1, centre.y);
		check(corpse_held, "professions: no node spawns on a dead player's tile");
		player.entity.set_tile(static_cast<std::int16_t>(centre.x), static_cast<std::int16_t>(centre.y));
		player.dead = false;
		sim.sync_tile(player);
		sim.tick_resource_areas(now + impact_delay + respawn_delay + tick_margin);
		const bool back_after = sim.m_resource_areas.front().alive.size() == 1 &&
		                        sim.m_resource_areas.front().respawn_due.empty() &&
		                        tiles->is_object_blocked(centre.x + 1, centre.y);
		check(held_before && back_after,
		      std::format("professions: the node returns once its respawn delay has passed, not before (held {}, alive {}, "
		                  "due {}, blocked {}, dead_spots {})",
		                  held_before, sim.m_resource_areas.front().alive.size(),
		                  sim.m_resource_areas.front().respawn_due.size(), tiles->is_object_blocked(centre.x + 1, centre.y),
		                  sim.m_resource_areas.front().dead_spots_rejected));

		// 7b. THE BACKSTOP: a body on a rock's tile stands up on the nearest free passable tile, by resurrection in
		// place and by any warp (revive's home warp included).
		const auto off_the_rock = [&player, tiles]()
		{
			return !player.dead && tiles->is_passable(player.entity.tile_x(), player.entity.tile_y()) &&
			       !tiles->is_object_blocked(player.entity.tile_x(), player.entity.tile_y());
		};
		player.entity.set_tile(static_cast<std::int16_t>(centre.x + 1), static_cast<std::int16_t>(centre.y));
		player.dead = true;
		sim.sync_tile(player);
		const bool resurrected = sim.revive_player_in_place(player, now);
		check(back_after && resurrected && off_the_rock(),
		      "professions: a resurrection on a rock's tile stands the player on the nearest free passable tile");
		map_teleport onto_rock{};
		onto_rock.dest_map_id = map_id;
		onto_rock.dest_x = centre.x + 1;
		onto_rock.dest_y = centre.y;
		const bool warped = sim.perform_warp(player, onto_rock);
		check(warped && off_the_rock(),
		      "professions: a warp aimed at a rock's tile lands on the nearest free passable tile");
		player.entity.set_tile(static_cast<std::int16_t>(centre.x), static_cast<std::int16_t>(centre.y));
		sim.sync_tile(player);

		// 8. LEARN at a trainer for its cost, and UNLEARN anywhere.
		int trainer_creature = 0;
		std::uint16_t trained_profession = 0;
		constexpr int creature_id_scan_end = 1000; // past every authored creature id
		for (int id = 1; id < creature_id_scan_end && trainer_creature == 0; ++id)
		{
			for (const npc_offering& offering : rig.dialogue.offerings_of(id))
			{
				if (offering.kind == static_cast<int>(game::offering_kind::profession_trainer))
				{
					trainer_creature = id;
					trained_profession = static_cast<std::uint16_t>(offering.profession_id);
				}
			}
		}
		const profession_definition* trained = sim.profession_of(trained_profession);
		check(trainer_creature != 0 && trained != nullptr,
		      std::format("professions: a creature carries a profession_trainer offering ({})", trainer_creature));
		if (trainer_creature != 0 && trained != nullptr)
		{
			constexpr std::uint32_t trainer_guid = creature_guid_base + 645;
			npc trainer = self_test_creature(trainer_guid, map_id, centre.x - 1, centre.y);
			trainer.creature_id = trainer_creature;
			static_cast<void>(sim.add_npc(std::move(trainer), now));
			const auto result_of = [&player](std::size_t from) -> std::optional<net::profession_outcome>
			{
				std::optional<net::profession_outcome> found;
				for (const net::message& sent : self_test_queued_messages(player, from))
				{
					if (const auto reply = net::profession_learn_result::deserialize(sent); reply.has_value())
					{
						found = reply->result;
					}
				}
				return found;
			};
			const net::profession_learn_request learn{.npc_guid = trainer_guid, .profession_id = trained->id};
			// A character with a chosen non-Traveler path may learn (HB-0661); the Traveler rules are self_test_cooking's.
			constexpr std::uint8_t test_path_id = 200;
			sim.m_archetype_roster = {net::archetype_cache_row{.id = test_path_id, .internal_name = "self_test_path"}};
			player.archetype_id = test_path_id;
			player.professions.clear();
			mark = player.conn.queued_bytes().size();
			sim.handle_profession_learn(player, learn);
			check(result_of(mark) == net::profession_outcome::not_a_trainer && learned_profession(player, trained->id) == nullptr,
			      "professions: a learn with no open conversation is refused as not_a_trainer");
			player.talk_npc_guid = trainer_guid;
			if (trained->learn_cost_gold > 0)
			{
				mark = player.conn.queued_bytes().size();
				sim.handle_profession_learn(player, learn);
				check(result_of(mark) == net::profession_outcome::cannot_afford &&
				          learned_profession(player, trained->id) == nullptr,
				      "professions: a learn without the gold is refused as cannot_afford");
			}
			write_unit gold_unit = atomic_unit(unit_profession_learn);
			static_cast<void>(sim.grant_gold(player, trained->learn_cost_gold + purse, gold_source::sale, gold_unit));
			mark = player.conn.queued_bytes().size();
			sim.handle_profession_learn(player, learn);
			const net::profession_skill_entry* fresh = learned_profession(player, trained->id);
			check(result_of(mark) == net::profession_outcome::done && fresh != nullptr &&
			          fresh->skill == game::profession_skill_start && sim.player_gold(player) == purse,
			      std::format("professions: the trainer teaches at skill 1 for {} gold", trained->learn_cost_gold));
			mark = player.conn.queued_bytes().size();
			sim.handle_profession_learn(player, learn);
			check(result_of(mark) == net::profession_outcome::already_learned && sim.player_gold(player) == purse,
			      "professions: a second learn is refused as already_learned and charges nothing");
			const auto unlearn_result = [&player](std::size_t from) -> std::optional<net::profession_outcome>
			{
				std::optional<net::profession_outcome> found;
				for (const net::message& sent : self_test_queued_messages(player, from))
				{
					if (const auto reply = net::profession_unlearn_result::deserialize(sent); reply.has_value())
					{
						found = reply->result;
					}
				}
				return found;
			};
			player.talk_npc_guid = 0; // unlearning needs no trainer
			mark = player.conn.queued_bytes().size();
			sim.handle_profession_unlearn(player, net::profession_unlearn_request{.profession_id = trained->id});
			check(unlearn_result(mark) == net::profession_outcome::done && learned_profession(player, trained->id) == nullptr,
			      "professions: unlearn anywhere forgets the profession");
			mark = player.conn.queued_bytes().size();
			sim.handle_profession_unlearn(player, net::profession_unlearn_request{.profession_id = trained->id});
			check(unlearn_result(mark) == net::profession_outcome::not_learned,
			      "professions: unlearning what is not learned answers not_learned");
		}

		// 9. DEAD_SPOTS: a node never closes the only route through. On a synthetic map first: a one-tile gap in a wall
		// is refused, open ground is not.
		constexpr int grid_side = 13;
		constexpr int grid_mid = grid_side / 2;
		game::map_data grid;
		grid.width = grid_side;
		grid.height = grid_side;
		grid.tile_id.assign(static_cast<std::size_t>(grid_side * grid_side), 0);
		grid.attributes.assign(static_cast<std::size_t>(grid_side * grid_side), game::map_flags::none);
		const std::array<game::footprint_offset, 1> single = {game::footprint_offset{.dx = 0, .dy = 0}};
		const bool open_accepted = !is_dead_spot(grid, grid_mid, grid_mid, single);
		for (int wall_y = 0; wall_y < grid_side; ++wall_y)
		{
			if (wall_y != grid_mid)
			{
				grid.attributes[grid.index(grid_mid, wall_y)] = game::map_flags::blocked;
			}
		}
		const bool gap_refused = is_dead_spot(grid, grid_mid, grid_mid, single);
		const bool beside_gap_accepted = !is_dead_spot(grid, grid_mid + 2, grid_mid, single);
		check(open_accepted && gap_refused && beside_gap_accepted,
		      "professions: a dead_spot (the one gap in a wall) is refused; open ground and a tile beside the gap are not");

		// Then live: a wall of nodes with one gap, and an area over the gap and the open tile past it. The gap is
		// refused, counted, and the area fills from the open tile alone.
		for (const std::uint32_t alive : sim.m_resource_areas.front().alive)
		{
			static_cast<void>(maps.remove_runtime_object(alive));
			sim.m_resource_nodes.erase(alive);
		}
		const int wall_x = centre.x + 2;
		std::vector<std::uint32_t> wall;
		for (int wall_y = centre.y - field_half; wall_y <= centre.y + field_half; ++wall_y)
		{
			if (wall_y != centre.y)
			{
				if (const std::optional<std::uint32_t> placed = maps.place_resource_node(map_id, node_type, wall_x, wall_y))
				{
					wall.push_back(*placed);
				}
			}
		}
		resource_area gap_area = area;
		gap_area.range_x = wall_x;
		gap_area.range_y = centre.y;
		gap_area.range_width = 2;
		gap_area.range_height = 1;
		gap_area.spawn_limit = 2;
		sim.m_resource_areas = {gap_area};
		constexpr int fill_ticks = 20; // every tick draws up to resource_place_attempts_per_tick tiles of the two
		for (int tick = 0; tick < fill_ticks; ++tick)
		{
			sim.tick_resource_areas(now + respawn_delay * 2.0);
		}
		const resource_area& filled = sim.m_resource_areas.front();
		check(wall.size() == static_cast<std::size_t>(field_half * 2) && filled.alive.size() == 1 &&
		          filled.dead_spots_rejected > 0 && !tiles->is_object_blocked(wall_x, centre.y) &&
		          tiles->is_object_blocked(wall_x + 1, centre.y),
		      std::format("professions: the gap is refused as a dead_spot ({} counted) and the area fills from the "
		                  "open tile alone",
		                  filled.dead_spots_rejected));
		for (const std::uint32_t placed : wall)
		{
			static_cast<void>(maps.remove_runtime_object(placed));
		}

		// The live catalog back as it was; the rig's node goes with its area.
		for (const std::uint32_t alive : sim.m_resource_areas.front().alive)
		{
			static_cast<void>(maps.remove_runtime_object(alive));
		}
		static_cast<void>(maps.replace_gameobjects(served));
		return check.ok();
	}

} // namespace hb::server

#endif
