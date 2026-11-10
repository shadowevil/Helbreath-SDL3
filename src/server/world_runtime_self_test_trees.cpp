#include "world_runtime.h"
#include "world_runtime_self_test_ids.h"

#include "shared/game/gameobject.h"
#include "shared/game/item.h"
#include "shared/game/profession.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"
#include "shared/util/units.h"

#include "schema/models/models.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <vector>

// HB-0750: Wood Gathering on a synthetic static tree placed on the self-test's clear ground, with a synthetic profession,
// Hatchet, War Axe and log; plus the real catalog's trees and Hatchet once world data 0142 is applied. Debug builds
// only. Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	bool world_runtime::self_test_trees(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		// 1. THE STRIKES PER LOG: both ends move from 10-20 at skill 1 to 5-10 at skill 400, never crossing.
		bool ends_ordered = true;
		for (int skill = game::profession_skill_start; skill <= game::profession_skill_max; ++skill)
		{
			const int low = game::wood_strikes_per_log(skill, 0);
			const int high = game::wood_strikes_per_log(skill, game::wood_log_draw_scale - 1);
			const int next_low = game::wood_strikes_per_log(skill + 1, 0);
			const int next_high = game::wood_strikes_per_log(skill + 1, game::wood_log_draw_scale - 1);
			ends_ordered = ends_ordered && low <= high && next_low <= low && next_high <= high;
		}
		check(ends_ordered && game::wood_strikes_per_log(1, 0) == game::wood_strikes_low_at_start &&
		          game::wood_strikes_per_log(1, game::wood_log_draw_scale - 1) == game::wood_strikes_high_at_start &&
		          game::wood_strikes_per_log(game::profession_skill_max, 0) == game::wood_strikes_low_at_max &&
		          game::wood_strikes_per_log(game::profession_skill_max, game::wood_log_draw_scale - 1) ==
		              game::wood_strikes_high_at_max,
		      "trees: a log takes 10-20 strikes at skill 1 and 5-10 at 400, both ends falling with the skill");

		// 2. THE RIG: a synthetic profession, Hatchet, War Axe, log and tree type, the tree placed beside the player.
		constexpr int field_half = 4;
		constexpr std::uint32_t player_id = 0x7F000750;
		constexpr std::uint32_t partner_id = 0x7F000751;
		constexpr std::int64_t player_character = 90'750;
		constexpr std::int64_t partner_character = 90'751;
		constexpr std::int64_t minted_row_id_floor = 750'000;
		constexpr std::uint16_t test_profession = 251;  // outside every seeded professions id
		constexpr int hatchet_id = self_test_ids::trees_hatchet_id;             // outside every seeded item id
		constexpr int war_axe_id = self_test_ids::trees_war_axe_id;
		constexpr int log_id = self_test_ids::trees_log_id;
		constexpr std::uint64_t hatchet_row_id = self_test_ids::trees_hatchet_id;
		constexpr std::uint64_t war_axe_row_id = self_test_ids::trees_war_axe_id;
		constexpr std::uint64_t partner_hatchet_row_id = self_test_ids::trees_log_id;
		constexpr std::int64_t tree_type = self_test_ids::trees_hatchet_id;     // outside every seeded gameobjects id
		constexpr std::int64_t log_table = self_test_ids::trees_hatchet_id;
		constexpr std::uint16_t tree_display = 1;       // any art id: nothing draws in a test
		constexpr int tree_logs_ceiling = 6;
		constexpr int hatchet_durability = 100;
		constexpr int mining_top_cost = 2500;
		constexpr double now = 300.0;
		constexpr double tick_margin = 0.01;
		constexpr double impact_delay = 0.27;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "trees: the catalogs load and a map has clear ground");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;

		// 2a. THE REAL DATA (world data 0142): every tree type is struck with the Hatchet, which stays a weapon.
		{
			std::size_t tree_types = 0;
			std::size_t tree_rules = 0;
			for (const auto& [gameobject_id, definition] : maps.gameobjects().definitions())
			{
				if (definition.category != game::gameobject_category::tree)
				{
					continue;
				}
				++tree_types;
				const bool hatchet_rule = definition.resource.has_value() &&
				                          definition.resource->profession_id == game::profession_wood_gathering_id &&
				                          definition.resource->required_skill == game::profession_skill_start;
				tree_rules += hatchet_rule ? 1 : 0;
			}
			constexpr int seeded_hatchet_id = 5;
			const item_definition* hatchet = rig.items.definition_of(seeded_hatchet_id);
			if (tree_rules == 0)
			{
				log::warning("trees: no tree type has a resource rule - world data 0142 is not applied; the real-data "
				             "checks are skipped");
			}
			else
			{
				check(tree_rules == tree_types && hatchet != nullptr &&
				          hatchet->item_type == static_cast<int>(game::item_type::weapon) &&
				          hatchet->item_sub_type == static_cast<int>(game::item_sub_type::one_handed_axe) &&
				          hatchet->profession_id == game::profession_wood_gathering_id,
				      std::format("trees: every tree type ({} of {}) has a Wood Gathering rule at skill 1, and the Hatchet "
				                  "is a one-handed axe weapon of Wood Gathering",
				                  tree_rules, tree_types));
				// the items cache names the Hatchet's profession, so the tooltip can (HB-0750)
				net::cache_service items_cache;
				const std::array owned = {net::cache_resource::items};
				const std::array<std::string, 0> no_locales{};
				const bool cache_loaded = items_cache.load(world, owned, no_locales);
				const net::item_catalog_cache cached =
					net::parse_items_blob(items_cache.structure_bytes(net::cache_resource::items));
				const auto hatchet_row = std::ranges::find(cached.items, static_cast<std::uint16_t>(seeded_hatchet_id),
				                                           &net::item_cache_row::id);
				check(cache_loaded && hatchet_row != cached.items.end() &&
				          hatchet_row->profession_id == game::profession_wood_gathering_id,
				      "trees: the items cache row of the Hatchet carries profession_id 4");
			}
		}

		static_cast<void>(sim.m_item_ids.self_test_seed(minted_row_id_floor));
		sim.m_now_seconds = now;
		sim.m_clients.reserve(2); // held by reference below
		sim.m_profession_roster.push_back(profession_definition{.id = test_profession,
		                                                        .internal_name = "self_test_wood_gathering",
		                                                        .skill_max = game::profession_skill_max,
		                                                        .top_step_cost = mining_top_cost,
		                                                        .learn_cost_gold = 0});
		item_definition hatchet;
		hatchet.id = hatchet_id;
		hatchet.item_name = "self_test_hatchet";
		hatchet.is_equippable = true;
		hatchet.equip_position = static_cast<int>(game::equip_position::right_hand);
		hatchet.item_type = static_cast<int>(game::item_type::weapon);
		hatchet.item_sub_type = static_cast<int>(game::item_sub_type::one_handed_axe);
		hatchet.profession_id = test_profession;
		hatchet.max_durability = hatchet_durability;
		rig.items.self_test_define(hatchet);
		item_definition war_axe = hatchet;
		war_axe.id = war_axe_id;
		war_axe.item_name = "self_test_war_axe";
		war_axe.profession_id = 0; // the same weapon type, no profession: refused
		rig.items.self_test_define(war_axe);
		item_definition log_item;
		log_item.id = log_id;
		log_item.item_name = "self_test_log";
		log_item.item_type = static_cast<int>(game::item_type::resource);
		log_item.item_sub_type = static_cast<int>(game::item_sub_type::log);
		constexpr int log_stack = 100; // as 0142 stacks the real log
		log_item.max_stack = log_stack;
		rig.items.self_test_define(log_item);

		const gameobject_catalog served = maps.gameobjects();
		gameobject_catalog with_tree = served;
		with_tree.self_test_define_drop_table(log_table, {drop_list_entry{.item_id = log_id, .chance = drop_chance_scale, .qty_min = 1, .qty_max = 1}});
		constexpr int permille_full = hb::shared::schema::models::drop_chance_permille_max;
		gameobject_definition tree_definition;
		tree_definition.display_id = tree_display;
		tree_definition.category = game::gameobject_category::tree;
		tree_definition.footprint = {game::footprint_offset{.dx = 0, .dy = 0}};
		tree_definition.resource = gameobject_resource_rule{.profession_id = test_profession,
		                                                    .required_item_type = hatchet.item_type,
		                                                    .required_item_sub_type = hatchet.item_sub_type,
		                                                    .required_skill = game::profession_skill_start,
		                                                    .hits_to_deplete = tree_logs_ceiling,
		                                                    .yields = {resource_yield{log_table, permille_full,
		                                                                              permille_full}}};
		with_tree.self_test_define(tree_type, tree_definition);
		static_cast<void>(maps.replace_gameobjects(with_tree));

		const game::tile_coord centre = field->centre;
		const std::int64_t map_id = field->identity.id;
		const int tree_x = centre.x + 1;
		const int tree_y = centre.y;
		const std::optional<std::uint32_t> placed = maps.self_test_add_static_object(map_id, tree_type, tree_x, tree_y);
		const std::uint32_t tree_id = placed.value_or(0);
		const game::map_data* tiles = maps.map_of(map_id);
		const auto region_at_tree = [&sim, map_id, tree_x, tree_y]()
		{
			const game::region_map* regions = sim.regions_of(map_id);
			return regions != nullptr ? regions->region_of(tree_x, tree_y) : game::region_map::no_region;
		};
		static_cast<void>(sim.rebuild_regions_of(map_id)); // as the boot built them, with the tree standing
		sim.seed_tree_nodes();
		const auto tree_state = [&sim, tree_id]() -> resource_node_state*
		{
			const auto found = sim.m_resource_nodes.find(tree_id);
			return found != sim.m_resource_nodes.end() ? &found->second : nullptr;
		};
		check(tree_id != 0 && tiles != nullptr && maps.is_resource_node(tree_id) && tiles->is_object_blocked(tree_x, tree_y) &&
		          tree_state() != nullptr && tree_state()->tree_map_id == map_id &&
		          tree_state()->hits_left >= game::wood_logs_min && tree_state()->hits_left <= tree_logs_ceiling &&
		          region_at_tree() == game::region_map::no_region,
		      "trees: a static tree with a rule stands strikable with 3-6 logs, blocking its tile");
		if (tree_id == 0 || tiles == nullptr || tree_state() == nullptr)
		{
			static_cast<void>(maps.self_test_remove_static_object(tree_id));
			static_cast<void>(maps.replace_gameobjects(served));
			return check.ok();
		}

		// The logs roll in [3, ceiling]: both ends seen over seeded draws.
		{
			constexpr int samples = 400;
			constexpr std::uint64_t logs_seed = 20'261'027;
			const gameobject_resource_rule& rule = *maps.gameobject_of(tree_type)->resource;
			int lowest = tree_logs_ceiling;
			int highest = 0;
			sim.m_roll.seed(logs_seed);
			for (int sample = 0; sample < samples; ++sample)
			{
				const resource_node_state fresh = sim.fresh_tree_state(map_id, rule);
				lowest = std::min(lowest, fresh.hits_left);
				highest = std::max(highest, fresh.hits_left);
			}
			check(lowest == game::wood_logs_min && highest == tree_logs_ceiling,
			      std::format("trees: a tree's logs roll in [3, 6] and both ends occur (saw {}..{})", lowest, highest));
		}

		client_session& player =
			sim.self_test_enter_player(player_id, player_character, field->identity, centre.x, centre.y);
		sim.stream_objects(player);
		const bool streamed = known_contains(player.known_object_ids, tree_id);
		check(streamed, "trees: a standing tree streams to a player beside it");
		const auto notice_sent = [](client_session& who, std::size_t mark, net::notice_code code)
		{
			for (const net::message& sent : self_test_queued_messages(who, mark))
			{
				const std::optional<net::action_notice> notice = net::action_notice::deserialize(sent);
				if (notice.has_value() && notice->code == static_cast<std::uint16_t>(code))
				{
					return true;
				}
			}
			return false;
		};
		const auto resolution_of = [tree_id](client_session& who, std::size_t mark) -> std::optional<net::swing_resolution>
		{
			for (const net::swing_resolution& entry : self_test_swing_resolutions(who, mark))
			{
				if (entry.target_id == tree_id)
				{
					return entry;
				}
			}
			return std::nullopt;
		};
		net::attack_request strike;
		strike.target_id = tree_id;
		strike.stance = 1; // combat stance: a peace-stance strike is ignored (HB-0654)
		const auto strike_to_impact = [&sim, &strike, impact_delay](client_session& who, double at)
		{
			sim.handle_resource_strike(who, strike, at, impact_delay);
			sim.flush_pending_swing(who.entity.id(), at + impact_delay);
		};
		const auto logs_under = [&sim, map_id](const client_session& who)
		{
			return std::ranges::count_if(sim.m_ground_items, [&who, map_id](const auto& item)
			                             { return item.item_id == log_id && item.map_id == map_id &&
			                                      item.x == who.entity.tile_x() && item.y == who.entity.tile_y(); });
		};
		const auto give = [](client_session& who, std::uint64_t row_id, int item_id, int location)
		{
			net::inventory_item held;
			held.id = row_id;
			held.item_id = static_cast<decltype(held.item_id)>(item_id);
			held.location = static_cast<decltype(held.location)>(location);
			held.max_durability = static_cast<std::uint16_t>(hatchet_durability);
			held.current_durability = static_cast<std::uint16_t>(hatchet_durability);
			who.inventory.push_back(held);
		};

		// 3. THE GATES: no tool, the War Axe (the Hatchet's weapon type without its profession), then unlearned.
		const int logs_at_start = tree_state()->hits_left;
		std::size_t mark = player.conn.queued_bytes().size();
		sim.handle_resource_strike(player, strike, now, impact_delay);
		check(notice_sent(player, mark, net::notice_code::profession_tool_required) && tree_state()->log_strikes == 0,
		      "trees: no tool equipped is refused with profession_tool_required");
		give(player, war_axe_row_id, war_axe_id, location_equipped);
		mark = player.conn.queued_bytes().size();
		sim.handle_resource_strike(player, strike, now, impact_delay);
		check(notice_sent(player, mark, net::notice_code::profession_tool_required) && tree_state()->log_strikes == 0,
		      "trees: another one-handed axe (no Wood Gathering) is refused with profession_tool_required");
		find_inventory_item(player, war_axe_row_id)->location = location_inventory;
		give(player, hatchet_row_id, hatchet_id, location_equipped);
		mark = player.conn.queued_bytes().size();
		sim.handle_resource_strike(player, strike, now, impact_delay);
		check(notice_sent(player, mark, net::notice_code::profession_not_learned) && tree_state()->log_strikes == 0,
		      "trees: the Hatchet without Wood Gathering learned is refused with profession_not_learned");

		// 4. ONE LOG at skill 1 with the lowest draw: ten landed strikes, nine showing 0, the tenth cutting the log.
		sim.load_character_professions(player, {stored_profession{test_profession, game::profession_skill_start, 0}});
		tree_state()->log_draw = 0;
		tree_state()->log_strikes = 0;
		const int strikes_needed = game::wood_strikes_per_log(game::profession_skill_start, 0);
		bool quiet_strikes = true;
		std::uint64_t trained_before = 0;
		bool always_trained = true;
		const auto trained = [&player]()
		{
			const net::profession_skill_entry* learned = learned_profession(player, test_profession);
			constexpr std::uint64_t skill_weight = 1ULL << 32U; // a level outweighs any progress
			return learned != nullptr ? learned->skill * skill_weight + learned->progress : 0;
		};
		trained_before = trained();
		for (int blow = 1; blow < strikes_needed; ++blow)
		{
			mark = player.conn.queued_bytes().size();
			strike_to_impact(player, now);
			const std::optional<net::swing_resolution> landed = resolution_of(player, mark);
			quiet_strikes = quiet_strikes && landed.has_value() && landed->outcome == net::swing_outcome::landed &&
			                landed->damage == 0 && landed->killed == 0;
			always_trained = always_trained && trained() > trained_before;
			trained_before = trained();
		}
		check(quiet_strikes && tree_state()->log_strikes == strikes_needed - 1 &&
		          tree_state()->hits_left == logs_at_start && logs_under(player) == 0,
		      "trees: the strikes before the log lands show damage 0, spend no log and drop nothing");
		check(always_trained, "trees: every landed strike raises the skill");
		check(find_inventory_item(player, hatchet_row_id)->current_durability ==
		          hatchet_durability - (strikes_needed - 1) / game::profession_strikes_per_wear * game::profession_tool_wear,
		      "trees: the Hatchet wears one durability every second landed strike");
		mark = player.conn.queued_bytes().size();
		strike_to_impact(player, now);
		const std::optional<net::swing_resolution> cut = resolution_of(player, mark);
		check(cut.has_value() && cut->outcome == net::swing_outcome::landed &&
		          cut->damage == game::resource_strike_charges && cut->killed == 0 &&
		          tree_state()->hits_left == logs_at_start - 1 && tree_state()->log_strikes == 0 && logs_under(player) == 1,
		      std::format("trees: strike {} cuts the log: damage 1, a log under the striker, one log off the tree",
		                  strikes_needed));

		// 4b. AN EMPTY GRANT spends no log (as mining): the due strike lands at 0 and the next one rolls again.
		{
			constexpr std::int64_t empty_table = self_test_ids::trees_war_axe_id;
			gameobject_catalog empty_drops = with_tree;
			empty_drops.self_test_define_drop_table(empty_table, {});
			gameobject_definition barren = tree_definition;
			barren.resource->yields = {resource_yield{empty_table, permille_full, permille_full}};
			empty_drops.self_test_define(tree_type, barren);
			static_cast<void>(maps.replace_gameobjects(empty_drops));
			tree_state()->log_draw = 0;
			tree_state()->log_strikes = strikes_needed - 1;
			const int logs_before_empty = tree_state()->hits_left;
			const auto ground_before_empty = logs_under(player);
			mark = player.conn.queued_bytes().size();
			strike_to_impact(player, now);
			const std::optional<net::swing_resolution> empty = resolution_of(player, mark);
			check(empty.has_value() && empty->outcome == net::swing_outcome::landed && empty->damage == 0 &&
			          tree_state()->hits_left == logs_before_empty && tree_state()->log_strikes == strikes_needed &&
			          logs_under(player) == ground_before_empty,
			      "trees: a due log whose table grants nothing lands at 0 and spends no log");
			static_cast<void>(maps.replace_gameobjects(with_tree));
			tree_state()->log_strikes = 0;
		}

		// 4c. A STATIC NON-TREE with a rule is never seeded or struck as a tree.
		{
			constexpr std::int64_t rock_type = self_test_ids::trees_log_id;
			gameobject_catalog with_rock = with_tree;
			gameobject_definition rock_definition = tree_definition;
			rock_definition.category = game::gameobject_category::resource;
			with_rock.self_test_define(rock_type, rock_definition);
			static_cast<void>(maps.replace_gameobjects(with_rock));
			const std::optional<std::uint32_t> rock =
				maps.self_test_add_static_object(map_id, rock_type, centre.x - 1, centre.y);
			sim.seed_tree_nodes();
			const bool skipped = rock.has_value() && !maps.is_resource_node(*rock) &&
			                     !sim.m_resource_nodes.contains(*rock) && tree_state() != nullptr;
			if (rock.has_value())
			{
				static_cast<void>(maps.self_test_remove_static_object(*rock));
			}
			static_cast<void>(maps.replace_gameobjects(with_tree));
			check(skipped, "trees: a static placement of a non-tree type with a rule is neither seeded nor strikable");
		}

		// 4b. GATHERING IS NEVER SLOWED (HB-0775): a Hatchet the player lacks the STR for would swing slower at a
		//     creature, yet its chop at STR 10 keeps the full swing's floor and impact, and says so on the wire.
		{
			constexpr int heavy_tool_str = 104; // far past STR 10, so a swing at a creature would be at its slowest
			constexpr double chop_at = now + 10.0; // past the last strike's floor
			constexpr int tool_damage = 1; // a damaging weapon, as the seeded Hatchet is, so it is a melee weapon
			item_definition heavy_hatchet = hatchet;
			heavy_hatchet.required_str = heavy_tool_str;
			heavy_hatchet.damage_min = tool_damage;
			heavy_hatchet.damage_max = tool_damage;
			rig.items.self_test_define(heavy_hatchet);
			player.stats.strength = net::character_stat_base;
			const int creature_slow_pct = sim.swing_slow_pct_of(player);
			const bool would_slow = creature_slow_pct > no_swing_slow_pct;
			const double full_floor = sim.player_swing_floor_seconds(1.0, no_swing_slow_pct);
			const double full_impact = sim.player_impact_delay_seconds(1.0, full_floor, no_swing_slow_pct);
			mark = player.conn.queued_bytes().size();
			sim.handle_attack(player, strike, chop_at);
			const auto pending = sim.m_pending_swings.find(player.entity.id());
			constexpr double no_pending = -1.0;
			const double impact_seen =
				pending != sim.m_pending_swings.end() ? pending->second.resolve_at_seconds - chop_at : no_pending;
			const bool impact_full = std::abs(impact_seen - full_impact) < tick_margin;
			bool event_full = false;
			player.conn.close_batch();
			for (const net::message& sent : self_test_queued_messages(player, mark))
			{
				if (const std::optional<net::attack_event> event = net::attack_event::deserialize(sent))
				{
					event_full = event->target_id == tree_id && event->swing_slow_pct == no_swing_slow_pct;
				}
			}
			sim.cancel_pending_swing(player.entity.id()); // nothing lands: the log counts below stay as they are
			// the next chop one full floor later is accepted (a slowed floor would refuse it)
			sim.handle_attack(player, strike, chop_at + full_floor + tick_margin);
			const bool floor_full = sim.m_pending_swings.contains(player.entity.id());
			sim.cancel_pending_swing(player.entity.id());
			rig.items.self_test_define(hatchet);
			check(would_slow && impact_full && event_full && floor_full,
			      std::format("trees: a Hatchet chop at STR 10 keeps the full swing's floor and impact, swing_slow_pct 0, "
			                  "though the same tool would swing slower at a creature (creature slow {}%, impact {:.3f}s "
			                  "of {:.3f}s, event full {}, next chop at the full floor {:.3f}s accepted {})",
			                  creature_slow_pct, impact_seen, full_impact, event_full, full_floor, floor_full));
		}

		// 5. THE SHARED LOG: four strikes by a skill-1 player, then a skill-400 partner's fifth cuts it and takes it.
		const int partner_x = tree_x + 1;
		client_session& partner =
			sim.self_test_enter_player(partner_id, partner_character, field->identity, partner_x, tree_y);
		give(partner, partner_hatchet_row_id, hatchet_id, location_equipped);
		sim.load_character_professions(partner, {stored_profession{test_profession, game::profession_skill_max, 0}});
		tree_state()->log_draw = 0;
		const int partner_needs = game::wood_strikes_per_log(game::profession_skill_max, 0);
		for (int blow = 1; blow < partner_needs; ++blow)
		{
			strike_to_impact(player, now);
		}
		const auto player_logs_before = logs_under(player);
		const int logs_before_partner = tree_state()->hits_left;
		mark = partner.conn.queued_bytes().size();
		strike_to_impact(partner, now);
		const std::optional<net::swing_resolution> shared = resolution_of(partner, mark);
		check(shared.has_value() && shared->damage == game::resource_strike_charges && logs_under(partner) == 1 &&
		          logs_under(player) == player_logs_before && tree_state()->hits_left == logs_before_partner - 1,
		      "trees: every striker counts toward one shared log, and the finishing strike's striker gets it");

		// 6. THE FELL: the last log's strike kills the tree; it streams as a stump and its footprint stays blocked.
		tree_state()->hits_left = 1;
		tree_state()->log_draw = 0;
		tree_state()->log_strikes = partner_needs - 1;
		mark = partner.conn.queued_bytes().size();
		const std::size_t player_mark = player.conn.queued_bytes().size();
		strike_to_impact(partner, now);
		const std::optional<net::swing_resolution> last = resolution_of(partner, mark);
		// a viewer's message of the tree, from `from` on: its felled flag, or -1 when none was sent
		const auto felled_flag_sent = [tree_id](client_session& viewer, std::size_t from)
		{
			int flag = -1;
			for (const net::message& sent : self_test_queued_messages(viewer, from))
			{
				const std::optional<net::object_appeared> back = net::object_appeared::deserialize(sent);
				if (back.has_value() && back->object_id == tree_id)
				{
					flag = back->felled;
				}
			}
			return flag;
		};
		const double felled_at = now + impact_delay; // the fell happens at the strike's impact
		check(last.has_value() && last->killed == 1 && maps.is_felled(tree_id) && !maps.is_resource_node(tree_id) &&
		          tree_state() == nullptr && tiles->is_object_blocked(tree_x, tree_y) &&
		          region_at_tree() == game::region_map::no_region && sim.m_felled_trees.size() == 1 &&
		          sim.m_felled_trees.front().due_seconds == felled_at + game::tree_respawn_seconds,
		      "trees: the last log fells the tree (killed 1): not strikable, tile still blocked, return queued 30 min out");
		check(felled_flag_sent(player, player_mark) == 1 && known_contains(player.known_object_ids, tree_id),
		      "trees: everyone who knew a felled tree is sent object_appeared felled=1 (its stump), not object_vanished");
		// a viewer arriving later is shown the stump
		player.known_object_ids.clear();
		player.known_felled_object_ids.clear();
		mark = player.conn.queued_bytes().size();
		sim.stream_objects(player);
		check(felled_flag_sent(player, mark) == 1, "trees: a viewer entering range of a felled tree is sent felled=1");
		// walking out of range forgets the stump, and walking back is sent it again
		const map_object_instance* stump = maps.object_on(map_id, tree_id);
		const int out_of_range = centre.x + (stump != nullptr ? stump->stream_radius_tiles : 0) + 2;
		sim.self_test_place(player, out_of_range, centre.y);
		sim.stream_objects(player);
		const bool forgotten = !known_contains(player.known_object_ids, tree_id) &&
		                       !known_contains(player.known_felled_object_ids, tree_id);
		sim.self_test_place(player, centre.x, centre.y);
		mark = player.conn.queued_bytes().size();
		sim.stream_objects(player);
		check(stump != nullptr && forgotten && felled_flag_sent(player, mark) == 1 &&
		          known_contains(player.known_felled_object_ids, tree_id),
		      "trees: leaving range forgets a stump (known_felled_object_ids empties), re-entering sends felled=1");
		mark = player.conn.queued_bytes().size();
		sim.handle_resource_strike(player, strike, now, impact_delay);
		check(self_test_queued_messages(player, mark).empty() && !sim.m_pending_swings.contains(player.entity.id()),
		      "trees: a strike at a felled tree is dropped silently");

		// A catalog swap keeps a felled tree's footprint blocked.
		static_cast<void>(maps.replace_gameobjects(with_tree));
		sim.seed_tree_nodes();
		check(tiles->is_object_blocked(tree_x, tree_y) && tree_state() == nullptr && maps.is_felled(tree_id),
		      "trees: a catalog swap leaves a felled tree down, its tile still blocked");

		// 7. THE RETURN at its own spot, 30 minutes on; nothing holds it, the tile never opened.
		const double due = felled_at + game::tree_respawn_seconds;
		sim.tick_felled_trees(due - tick_margin);
		check(maps.is_felled(tree_id), "trees: a felled tree waits its 30 minutes");
		mark = player.conn.queued_bytes().size();
		sim.tick_felled_trees(due + tick_margin);
		check(!maps.is_felled(tree_id) && maps.is_resource_node(tree_id) && tiles->is_object_blocked(tree_x, tree_y) &&
		          region_at_tree() == game::region_map::no_region && sim.m_felled_trees.empty() &&
		          tree_state() != nullptr && tree_state()->hits_left >= game::wood_logs_min &&
		          tree_state()->hits_left <= tree_logs_ceiling && tree_state()->log_strikes == 0,
		      "trees: the tree returns at its own spot with fresh logs, its tile blocked throughout");
		check(felled_flag_sent(player, mark) == 0 && known_contains(player.known_object_ids, tree_id),
		      "trees: a returned tree streams again as object_appeared felled=0 under the same instance id");

		// Leave the world as it was: the tree, its state and its type go; the regions follow.
		sim.m_resource_nodes.erase(tree_id);
		sim.m_felled_trees.clear();
		static_cast<void>(maps.self_test_remove_static_object(tree_id));
		static_cast<void>(maps.replace_gameobjects(served));
		static_cast<void>(sim.rebuild_regions_of(map_id));
		check(!tiles->is_object_blocked(tree_x, tree_y) && !maps.is_resource_node(tree_id),
		      "trees: the test's tree is gone and its tile open again");
		return check.ok();
	}

} // namespace hb::server

#endif
