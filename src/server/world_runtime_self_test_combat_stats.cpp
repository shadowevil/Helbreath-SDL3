#include "world_runtime.h"
#include "world_runtime_self_test_ids.h"

#include "scripts/probe_scripts.h"

#include "shared/game/affix.h"
#include "shared/game/item.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// HB-0770: the physical resolve in the world - the player's combat profile from worn gear, the dodged and blocked
// melee and bow outcomes, the Defense Shield absorb, the creature block hook and the combat_stats send (combat_stats_contract.md sect. 2.3). Debug builds
// only. Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	namespace
	{
		namespace sc = scripts;

		// The combat_stats among `sent`.
		std::vector<hb::shared::net::combat_stats> combat_stats_since(const std::vector<hb::shared::net::message>& sent)
		{
			std::vector<hb::shared::net::combat_stats> found;
			for (const hb::shared::net::message& one : sent)
			{
				if (const auto stats = hb::shared::net::combat_stats::deserialize(one))
				{
					found.push_back(*stats);
				}
			}
			return found;
		}
	}

	bool world_runtime::self_test_combat_stats(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 3;
		constexpr std::uint32_t player_id = 0x7F000770;
		constexpr std::int64_t player_character = 9770;
		constexpr std::uint32_t foe_id = 0x7F000771;
		constexpr std::int64_t foe_character = 9771;
		constexpr std::uint32_t watcher_id = 0x7F000772; // an observer, then the defender of an unprovoked attack
		constexpr std::int64_t watcher_character = 9772;
		constexpr std::uint32_t creature_ucid = creature_ucid_base + 770;
		constexpr int self_test_creature_id = 1; // the slime self_test_creature places
		// ids above any seeded row
		constexpr int ring_item_id = self_test_ids::combat_stats_ring_item_id;
		constexpr int helm_item_id = self_test_ids::combat_stats_helm_item_id;
		constexpr int shield_item_id = self_test_ids::combat_stats_shield_item_id;
		constexpr int sure_shield_item_id = self_test_ids::combat_stats_sure_shield_item_id;
		constexpr int chest_item_id = self_test_ids::combat_stats_chest_item_id;
		constexpr int hit_effect_id = self_test_ids::combat_stats_hit_effect_id;
		constexpr int defense_effect_id = self_test_ids::combat_stats_defense_effect_id;
		constexpr int dodge_effect_id = self_test_ids::combat_stats_dodge_effect_id;
		constexpr int block_effect_id = self_test_ids::combat_stats_block_effect_id;
		constexpr std::uint64_t ring_row_id = self_test_ids::combat_stats_ring_row_id;
		constexpr std::uint64_t bag_ring_row_id = self_test_ids::combat_stats_bag_ring_row_id;
		constexpr std::uint64_t helm_row_id = self_test_ids::combat_stats_helm_row_id;
		constexpr std::uint64_t shield_row_id = self_test_ids::combat_stats_shield_row_id;
		constexpr std::uint64_t chest_row_id = self_test_ids::combat_stats_chest_row_id;
		// the authored numbers and what the contract derives from them (sect. 2.1)
		constexpr int ring_hit_bonus = 7;
		constexpr int ring_defense_bonus = 4;
		constexpr int ring_dodge_bonus = 3;
		constexpr int shield_block_bonus = 5;
		constexpr int helm_defense = 8;
		constexpr int shield_defense = 20;
		constexpr int shield_share = 10;    // 50% of 20
		constexpr int shield_column = 20;   // block_chance at mastery 100
		constexpr int full_block_column = 200; // with the caps lifted to 100, any mastery of 50 or more blocks always
		constexpr int test_durability = 100;
		constexpr int player_dexterity = 80; // 30 above the 50 that starts the bonus
		constexpr int player_agility = 10;   // dodge 20 at AGI x 2
		constexpr int seeded_base_hit_ratio = 20;
		constexpr int dexterity_bonus = 30;
		constexpr int agility_dodge = 20;
		constexpr int expected_hit_ratio_base = seeded_base_hit_ratio + dexterity_bonus + ring_hit_bonus;
		constexpr int expected_dodge = agility_dodge + ring_dodge_bonus;
		constexpr int expected_body_cut = shield_share + ring_defense_bonus;
		constexpr int expected_head_cut = helm_defense + shield_share + ring_defense_bonus + ring_defense_bonus;
		constexpr int expected_shield_cut = shield_defense + ring_defense_bonus;
		constexpr int shield_skill_gain = 10; // full Shield skill adds 50% of the column 20
		constexpr int block_at_mastery_zero = shield_column + shield_block_bonus;
		constexpr int block_at_mastery_full = shield_column + shield_skill_gain + shield_block_bonus;
		constexpr int half_mastery = 50;
		constexpr int hook_block_over_cap = 90;
		constexpr int hook_block_full = 100;
		constexpr int sturdy_hp = 100'000;
		constexpr int arrow_raw_damage = 50;
		constexpr int defense_shield_absorb = 10;         // status_effects.physical_absorb_pct, world data 0161
		constexpr int greater_defense_shield_absorb = 20;
		constexpr int raised_level = 180;      // critical flat 18
		constexpr int raised_level_flat = 18;
		constexpr int tuned_hit_ratio_bonus = 10; // a reload lifting base_hit_ratio by this
		constexpr int far_spawn_tiles = 100;      // a spawn this far: the striker stands outside a 0-tile leash
		constexpr double long_grace_seconds = 1000.0;
		constexpr double between_swings = 10.0;
		constexpr std::uint8_t safe_off = 0;      // attack_modes with neither safe mode nor Ctrl
		constexpr std::uint8_t stance_combat = 1; // a swing needs the combat stance

		sc::probe_journal journal;
		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		int shield_mastery_id = 0;
		if (rig.loaded)
		{
			for (const auto& [id, def] : rig.items.definitions())
			{
				if (is_shield(def) && def.mastery_id != 0)
				{
					shield_mastery_id = def.mastery_id;
					break;
				}
			}
		}
		const bool ready = rig.loaded && field.has_value() && shield_mastery_id != 0 &&
		                   maps.damage_allowed(field->identity.id);
		check(ready, "combat stats: the catalogs load, a map has clear ground and a seeded shield names its mastery");
		if (!ready)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const game::tile_coord centre = field->centre;

		// The test gear: a ring (hit, defense, dodge everywhere), a helm (defense at the head), a shield (a dodge
		// bonus that never counts, a flat block bonus).
		const auto effect = [&rig](int id, game::item_effect kind, int value)
		{
			effect_definition row;
			row.id = id;
			row.effect_name = std::format("self_test_combat_effect_{}", id);
			row.kind = static_cast<int>(kind);
			row.trigger = static_cast<int>(game::effect_trigger::on_equip);
			row.value_min = value;
			row.value_max = value;
			rig.items.self_test_define_effect(row);
		};
		effect(hit_effect_id, game::item_effect::hit_ratio_bonus, ring_hit_bonus);
		effect(defense_effect_id, game::item_effect::defense_bonus, ring_defense_bonus);
		effect(dodge_effect_id, game::item_effect::dodge_bonus, ring_dodge_bonus);
		effect(block_effect_id, game::item_effect::block_chance_bonus, shield_block_bonus);
		item_definition ring;
		ring.id = ring_item_id;
		ring.item_name = "self_test_combat_ring";
		ring.equip_position = static_cast<int>(game::equip_position::finger);
		ring.is_equippable = true;
		ring.effect_ids = {hit_effect_id, defense_effect_id, dodge_effect_id, game::no_item_effect};
		rig.items.self_test_define(ring);
		item_definition helm;
		helm.id = helm_item_id;
		helm.item_name = "self_test_combat_helm";
		helm.equip_position = static_cast<int>(game::equip_position::head);
		helm.item_type = static_cast<int>(game::item_type::armor);
		helm.is_equippable = true;
		helm.defense = helm_defense;
		helm.effect_ids = {defense_effect_id, game::no_item_effect, game::no_item_effect, game::no_item_effect};
		rig.items.self_test_define(helm);
		item_definition shield;
		shield.id = shield_item_id;
		shield.item_name = "self_test_combat_shield";
		shield.equip_position = static_cast<int>(game::equip_position::left_hand);
		shield.item_type = static_cast<int>(game::item_type::armor);
		shield.item_sub_type = static_cast<int>(game::item_sub_type::shield);
		shield.is_equippable = true;
		shield.defense = shield_defense;
		shield.block_chance = shield_column;
		shield.mastery_id = shield_mastery_id;
		shield.max_durability = test_durability;
		shield.effect_ids = {dodge_effect_id, block_effect_id, game::no_item_effect, game::no_item_effect};
		rig.items.self_test_define(shield);

		sim.m_clients.reserve(3); // every session is held by reference below
		client_session& player = sim.self_test_enter_player(player_id, player_character, field->identity, centre.x,
		                                                    centre.y);
		client_session& foe =
			sim.self_test_enter_player(foe_id, foe_character, field->identity, centre.x + 1, centre.y);
		client_session& watcher =
			sim.self_test_enter_player(watcher_id, watcher_character, field->identity, centre.x, centre.y - 1);
		player.entity.set_faction(game::faction::aresden);
		foe.entity.set_faction(game::faction::aresden);
		watcher.entity.set_faction(game::faction::aresden);
		foe.max_hp = sturdy_hp;
		foe.current_hp = sturdy_hp;
		watcher.max_hp = sturdy_hp;
		watcher.current_hp = sturdy_hp;
		watcher.known_ids.push_back(player_id); // it streams both fighters, as a bystander would
		watcher.known_ids.push_back(foe_id);
		const auto give = [](client_session& holder, std::uint64_t row_id, const item_definition& def,
		                     std::uint8_t location)
		{
			net::inventory_item row;
			row.id = row_id;
			row.item_id = static_cast<std::uint32_t>(def.id);
			row.quantity = 1;
			row.location = location;
			row.max_durability = static_cast<std::uint16_t>(def.max_durability);
			row.current_durability = row.max_durability;
			holder.inventory.push_back(row);
		};
		const auto worn_shield = [shield_row_id](client_session& holder) -> net::inventory_item&
		{ return *std::ranges::find(holder.inventory, shield_row_id, &net::inventory_item::id); };
		const auto entry_of = [](const client_session& holder, int mastery_id)
		{
			const auto held = std::ranges::find(holder.masteries, static_cast<std::uint8_t>(mastery_id),
			                                     &net::character_mastery_entry::mastery_id);
			return held == holder.masteries.end()
			           ? net::character_mastery_entry{.mastery_id = static_cast<std::uint8_t>(mastery_id)}
			           : *held;
		};
		// Did `after` come from `before` by exactly `units` of gain (a step up included)?
		const auto advanced_by = [&sim](const net::character_mastery_entry& before,
		                                const net::character_mastery_entry& after, std::uint32_t units)
		{
			const auto cost = sim.m_mastery_top_step_cost.find(before.mastery_id);
			if (cost == sim.m_mastery_top_step_cost.end())
			{
				return false;
			}
			const mastery_advance next = advance_mastery(before.mastery, before.progress, units, cost->second);
			return next.mastery == after.mastery && next.progress == after.progress;
		};

		// 8. THE ATTACKER PROFILE: DEX 80 adds 30, the worn ring's hit bonus counts and its bag copy does not.
		player.stats.dexterity = player_dexterity;
		player.stats.agility = player_agility;
		give(player, ring_row_id, ring, location_equipped);
		give(player, bag_ring_row_id, ring, location_inventory);
		give(player, helm_row_id, helm, location_equipped);
		give(player, shield_row_id, shield, location_equipped);
		invalidate_combat_profile(player);
		const session_combat_profile built = sim.combat_profile_of(player);
		check(built.hit_ratio_base == expected_hit_ratio_base,
		      std::format("combat stats: hit ratio 50 + DEX 30 + the worn ring's {}, the bag copy adding 0 (got {})",
		                  ring_hit_bonus, built.hit_ratio_base));
		check(built.defender.dodge == expected_dodge,
		      std::format("combat stats: dodge AGI x 2 + the ring's {}, the shield's dodge bonus ignored (got {})",
		                  ring_dodge_bonus, built.defender.dodge));
		// HB-0840 G.3: an Evasion affix on the shield counts, as 1999's did; the type's own dodge slot still does not
		constexpr int evasion_affix_id = 60860;
		constexpr int evasion_effect_id = self_test_ids::combat_stats_evasion_effect_id;
		constexpr int evasion_value = 5;
		effect_definition evasion_effect;
		evasion_effect.id = evasion_effect_id;
		evasion_effect.kind = static_cast<int>(game::item_effect::dodge_bonus);
		evasion_effect.trigger = static_cast<int>(game::affix_trigger_of(game::item_effect::dodge_bonus));
		evasion_effect.value_min = evasion_value;
		evasion_effect.value_max = evasion_value;
		rig.items.self_test_define_effect(evasion_effect);
		affix_definition evasion;
		evasion.id = evasion_affix_id;
		evasion.internal_name = "hb0840_combat_evasion";
		evasion.affix_kind = static_cast<int>(game::affix_kind::suffix);
		evasion.item_classes = game::affix_kind_classes(game::item_effect::dodge_bonus);
		evasion.effect_ids[0] = evasion_effect_id;
		rig.items.self_test_define_affix(evasion);
		worn_shield(player).affix.affix_id = static_cast<std::uint16_t>(evasion_affix_id);
		invalidate_combat_profile(player);
		const int evasive_dodge = sim.combat_profile_of(player).defender.dodge;
		worn_shield(player).affix.affix_id = 0;
		invalidate_combat_profile(player);
		check(evasive_dodge == expected_dodge + evasion_value,
		      std::format("combat stats (G.3): an Evasion affix on the shield adds its {}, the type's slot still 0 "
		                  "(got {})",
		                  evasion_value, evasive_dodge));
		// HB-0840 G.7: an Absorption affix on a chestplate absorbs at the body only
		constexpr int absorption_affix_id = 60861;
		constexpr int absorption_effect_id = self_test_ids::combat_stats_absorption_effect_id;
		constexpr int absorption_value = 30;
		constexpr game::item_effect absorb_kind = game::item_effect::physical_absorb_location;
		effect_definition absorption_effect;
		absorption_effect.id = absorption_effect_id;
		absorption_effect.kind = static_cast<int>(absorb_kind);
		absorption_effect.trigger = static_cast<int>(game::affix_trigger_of(absorb_kind));
		absorption_effect.value_min = absorption_value;
		absorption_effect.value_max = absorption_value;
		rig.items.self_test_define_effect(absorption_effect);
		affix_definition absorption;
		absorption.id = absorption_affix_id;
		absorption.internal_name = "hb0840_combat_absorption";
		absorption.affix_kind = static_cast<int>(game::affix_kind::suffix);
		absorption.item_classes = game::affix_kind_classes(absorb_kind);
		absorption.effect_ids[0] = absorption_effect_id;
		rig.items.self_test_define_affix(absorption);
		item_definition chest;
		chest.id = chest_item_id;
		chest.item_name = "self_test_combat_chestplate";
		chest.equip_position = static_cast<int>(game::equip_position::body);
		chest.item_type = static_cast<int>(game::item_type::armor);
		chest.is_equippable = true;
		chest.max_durability = test_durability;
		rig.items.self_test_define(chest);
		give(player, chest_row_id, chest, location_equipped);
		std::ranges::find(player.inventory, chest_row_id, &net::inventory_item::id)->affix.affix_id =
			static_cast<std::uint16_t>(absorption_affix_id);
		invalidate_combat_profile(player);
		const location_values chest_absorb = sim.combat_profile_of(player).defender.absorb_location;
		std::erase_if(player.inventory,
		              [chest_row_id](const net::inventory_item& row) { return row.id == chest_row_id; });
		invalidate_combat_profile(player);
		const auto absorb_at = [&chest_absorb](game::hit_location where)
		{ return chest_absorb[static_cast<std::size_t>(where)]; };
		check(absorb_at(game::hit_location::body) == absorption_value && absorb_at(game::hit_location::head) == 0 &&
		          absorb_at(game::hit_location::legs) == 0 && absorb_at(game::hit_location::shield) == 0,
		      "combat stats (G.7): a chestplate's Absorption counts at the body only");
		const physical_rules& rules = sim.m_combat.physical;
		check(flat_cut_at(rules, built.defender, game::hit_location::body) == expected_body_cut &&
		          flat_cut_at(rules, built.defender, game::hit_location::head) == expected_head_cut &&
		          flat_cut_at(rules, built.defender, game::hit_location::shield) == expected_shield_cut,
		      std::format("combat stats: body {} (half the shield + the ring), head {} (the helm and its bonus there), "
		                  "shield {}",
		                  expected_body_cut, expected_head_cut, expected_shield_cut));
		// 19. The boot check's rule: a dodge bonus on a shield and a block bonus off one never count.
		constexpr int dodge_kind = static_cast<int>(game::item_effect::dodge_bonus);
		constexpr int block_kind = static_cast<int>(game::item_effect::block_chance_bonus);
		constexpr int block_percent_kind = static_cast<int>(game::item_effect::block_chance_percent_bonus);
		check(combat_effect_misplaced(dodge_kind, true) && !combat_effect_misplaced(dodge_kind, false) &&
		          combat_effect_misplaced(block_kind, false) && combat_effect_misplaced(block_percent_kind, false) &&
		          !combat_effect_misplaced(block_kind, true),
		      "combat stats: a dodge bonus is misplaced on a shield, a block bonus anywhere else");
		check(is_combat_stat_effect(static_cast<int>(game::item_effect::hit_ratio_bonus)) &&
		          is_combat_stat_effect(block_percent_kind) &&
		          !is_combat_stat_effect(static_cast<int>(game::item_effect::places_gameobject)) &&
		          !is_combat_stat_effect(block_percent_kind + 1),
		      "combat stats: kinds 15-22 are the combat stat kinds the on_equip boot check covers");
		check(built.defender.block_chance_pct == block_at_mastery_zero,
		      "combat stats: a shield at mastery 0 blocks its column plus the flat bonus");
		sim.held_mastery(player, shield_mastery_id).mastery = static_cast<std::uint8_t>(mastery_full);
		invalidate_combat_profile(player);
		check(sim.combat_profile_of(player).defender.block_chance_pct == block_at_mastery_full,
		      "combat stats: at mastery 100 the column's 30 plus the flat bonus");
		worn_shield(player).current_durability = 0;
		invalidate_combat_profile(player);
		check(!sim.combat_profile_of(player).defender.shield_worn &&
		          sim.combat_profile_of(player).defender.block_chance_pct == 0,
		      "combat stats: a broken shield is no shield and never blocks");
		worn_shield(player).current_durability = static_cast<std::uint16_t>(test_durability);

		// THE WIRE (contract sect. 3.2): 24 bytes after the id, read back whole; one byte short is refused.
		constexpr std::size_t combat_stats_payload_bytes = 24;
		const net::combat_stats wire_sample = sim.combat_stats_of(player);
		net::message packed = wire_sample.serialize();
		const bool sized = packed.payload.size() == net::message_id_size + combat_stats_payload_bytes;
		const bool round_trip = net::combat_stats::deserialize(packed) == wire_sample;
		packed.payload.pop_back();
		check(sized && round_trip && !net::combat_stats::deserialize(packed).has_value(),
		      "combat stats: the message is 24 bytes, round-trips, and a short one is refused");
		// The roll fields: the live settings, and the average the resolver derives from the profile the sample was
		// built from (the shield was broken just above and not re-invalidated, so `built` is no longer that profile).
		check(wire_sample.defense_roll_min_pct == rules.defense_roll_min_pct &&
		          wire_sample.defense_flat_cap_pct == rules.defense_flat_cap_pct &&
		          wire_sample.defense_average == defense_average_of(rules, sim.combat_profile_of(player).defender) &&
		          wire_sample.defense_average > 0,
		      std::format("combat stats: the wire carries roll_min {}, cap {} and the average cut {}",
		                  wire_sample.defense_roll_min_pct, wire_sample.defense_flat_cap_pct,
		                  wire_sample.defense_average));

		// 17. THE SEND: two changes in a pass are one combat_stats, equal to the profile; no change sends nothing.
		invalidate_combat_profile(player);
		std::size_t mark = player.conn.queued_bytes().size();
		invalidate_combat_profile(player);
		sim.flush_combat_stats();
		const std::vector<net::combat_stats> first_flush =
			combat_stats_since(self_test_queued_messages(player, mark));
		mark = player.conn.queued_bytes().size();
		sim.flush_combat_stats();
		invalidate_combat_profile(player);
		sim.flush_combat_stats(); // stale, but nothing moved
		const std::vector<net::combat_stats> idle_flush = combat_stats_since(self_test_queued_messages(player, mark));
		check(first_flush.size() == 1 && first_flush.front() == sim.combat_stats_of(player) &&
		          first_flush.front().block_chance_pct == block_at_mastery_full && idle_flush.empty(),
		      "combat stats: one message per pass, equal to the profile; an unchanged profile sends none");
		mark = player.conn.queued_bytes().size();
		std::ranges::find(player.inventory, helm_row_id, &net::inventory_item::id)->location = location_inventory;
		invalidate_combat_profile(player);
		sim.flush_combat_stats();
		const std::vector<net::combat_stats> after_unequip =
			combat_stats_since(self_test_queued_messages(player, mark));
		check(after_unequip.size() == 1 &&
		          after_unequip.front().defense[static_cast<std::size_t>(game::hit_location::head)] ==
		              shield_share + ring_defense_bonus,
		      "combat stats: taking the helm off sends the head's new cut");
		// 17 (cont.): a mastery step, a level up, a status on and a config reload each send the new numbers.
		const auto sent_after = [&sim, &player](const auto& change)
		{
			const std::size_t before = player.conn.queued_bytes().size();
			change();
			sim.flush_combat_stats();
			return combat_stats_since(self_test_queued_messages(player, before));
		};
		const auto hand_step = [&sim, &player]()
		{
			net::character_mastery_entry& hand = sim.held_mastery(player, hand_to_hand_mastery_id);
			const auto cost = sim.m_mastery_top_step_cost.find(hand_to_hand_mastery_id);
			if (cost != sim.m_mastery_top_step_cost.end())
			{
				hand.progress = mastery_step_cost(hand.mastery, cost->second) - 1; // one unit short of a step
			}
			static_cast<void>(sim.raise_mastery(player, hand_to_hand_mastery_id, mastery_units_attempt));
		};
		const int hit_before_step = sim.combat_stats_of(player).hit_ratio;
		const std::vector<net::combat_stats> after_step = sent_after(hand_step);
		check(after_step.size() == 1 && after_step.front().hit_ratio == hit_before_step + 1,
		      "combat stats: a weapon mastery step sends the hit ratio one higher");
		const std::vector<net::combat_stats> after_level = sent_after(
			[&]()
			{
				player.stats.level = raised_level;
				sim.recompute_max_pools(player);
			});
		check(after_level.size() == 1 && after_level.front().critical_flat == raised_level_flat,
		      "combat stats: a level up sends the new critical flat (level 180 -> 18)");
		const status_effect_definition* ward_status = sim.m_spells.status_of_name("defense_shield");
		const std::vector<net::combat_stats> after_status = sent_after(
			[&]()
			{
				if (ward_status != nullptr)
				{
					active_status warded;
					warded.status_effect_id = ward_status->id;
					player.statuses = {warded};
					sim.broadcast_status_effects(player_id, player.statuses, 0.0);
				}
			});
		check(ward_status != nullptr && after_status.size() == 1 &&
		          after_status.front().physical_absorb_pct == ward_status->physical_absorb_pct,
		      "combat stats: a status coming on sends its physical absorb");
		player.statuses.clear();
		sim.broadcast_status_effects(player_id, player.statuses, 0.0);
		sim.flush_combat_stats();
		const int hit_before_reload = sim.combat_stats_of(player).hit_ratio;
		const std::vector<net::combat_stats> after_reload = sent_after(
			[&]()
			{
				world_config tuned = build_world_config(nlohmann::json::object());
				tuned.max_players = sim.m_max_players;
				tuned.combat.physical = sim.m_combat.physical;
				tuned.combat.physical.base_hit_ratio += tuned_hit_ratio_bonus;
				sim.apply_config(tuned);
			});
		check(after_reload.size() == 1 && after_reload.front().hit_ratio == hit_before_reload + tuned_hit_ratio_bonus,
		      "combat stats: a config reload that moves the rules sends the new hit ratio");
		sim.m_combat.physical.base_hit_ratio -= tuned_hit_ratio_bonus;
		invalidate_combat_profile(player);

		// Melee against the foe from the front, every blow a hit; the attacker's facing is set by the swing.
		const physical_rules seeded_rules = rules;
		constexpr double first_swing_at = 1000.0;
		double at = first_swing_at;
		const double swing_seconds =
			static_cast<double>(sim.m_combat.attack_swing_ms) / hb::shared::units::milliseconds_per_second;
		const auto swing_at = [&](std::uint32_t target_id, std::uint8_t attack_modes, bool from_behind)
		{
			at += between_swings;
			net::attack_request request;
			request.target_id = target_id;
			request.attack_type = attack_type_basic;
			request.stance = stance_combat;
			request.attack_modes = attack_modes;
			const std::size_t before = player.conn.queued_bytes().size();
			sim.handle_attack(player, request, at);
			const std::uint8_t facing = player.entity.facing();
			const std::uint8_t opposite =
				static_cast<std::uint8_t>((facing + game::direction_count / 2) % game::direction_count);
			if (client_session* struck = sim.find_session(target_id))
			{
				struck->entity.set_direction(from_behind ? facing : opposite);
			}
			else if (npc* creature = sim.find_npc(target_id))
			{
				creature->entity.set_direction(from_behind ? facing : opposite);
			}
			sim.resolve_pending_swings(at + swing_seconds);
			const std::vector<net::swing_resolution> resolved = self_test_swing_resolutions(player, before);
			return resolved.empty() ? std::optional<net::swing_resolution>()
			                        : std::optional<net::swing_resolution>(resolved.back());
		};
		const std::uint8_t pvp_modes = net::pack_attack_modes(false, true); // a same-nation target needs Ctrl

		// 5. BLOCKED: the caps lifted so the foe's shield always holds; no harm, the shield alone wears and trains +2,
		// the attacker trains +1, and both sides are told "blocked".
		sim.m_combat.physical.block_hard_cap_pct = percent_dice_sides;
		item_definition sure_shield = shield;
		sure_shield.id = sure_shield_item_id;
		sure_shield.item_name = "self_test_combat_sure_shield";
		sure_shield.block_chance = full_block_column;
		rig.items.self_test_define(sure_shield);
		give(foe, shield_row_id, sure_shield, location_equipped);
		sim.held_mastery(foe, shield_mastery_id).mastery = static_cast<std::uint8_t>(half_mastery);
		invalidate_combat_profile(foe);
		const net::character_mastery_entry foe_shield_before = entry_of(foe, shield_mastery_id);
		const net::character_mastery_entry hand_before = entry_of(player, hand_to_hand_mastery_id);
		const std::size_t foe_mark = foe.conn.queued_bytes().size();
		const std::size_t watcher_mark = watcher.conn.queued_bytes().size();
		const std::optional<net::swing_resolution> blocked = swing_at(foe_id, pvp_modes, false);
		const std::vector<net::swing_resolution> foe_told = self_test_swing_resolutions(foe, foe_mark);
		const std::vector<net::swing_resolution> watcher_told = self_test_swing_resolutions(watcher, watcher_mark);
		check(blocked.has_value() && blocked->outcome == net::swing_outcome::blocked && blocked->damage == 0 &&
		          foe.current_hp == sturdy_hp && !foe_told.empty() &&
		          foe_told.back().outcome == net::swing_outcome::blocked && !watcher_told.empty() &&
		          watcher_told.back().outcome == net::swing_outcome::blocked,
		      "combat stats: a blocked blow does no harm and the attacker, the target and an observer are told blocked");
		check(worn_shield(foe).current_durability == test_durability - sim.m_combat.armor_wear_per_hit &&
		          advanced_by(foe_shield_before, entry_of(foe, shield_mastery_id), mastery_units_success) &&
		          advanced_by(hand_before, entry_of(player, hand_to_hand_mastery_id), mastery_units_attempt),
		      "combat stats: a block wears the shield, trains it +2 and the attacker +1");
		// 4. FROM BEHIND a shield never blocks (block.from_behind false): the blow lands.
		const std::optional<net::swing_resolution> behind = swing_at(foe_id, pvp_modes, true);
		check(behind.has_value() && behind->outcome == net::swing_outcome::landed && foe.current_hp < sturdy_hp,
		      "combat stats: a blow from behind is never blocked");

		// 3. DODGED: a chance of 0 always misses; no harm, no wear, the attacker trains +1, the creature wakes.
		npc placed = self_test_creature(creature_ucid, field->identity.id, centre.x - 1, centre.y);
		placed.entity.set_faction(game::faction::enemy);
		placed.is_aggressive = false; // passive, but it wanders: a blow, landed or not, turns it on the striker
		placed.max_hp = sturdy_hp;
		placed.current_hp = sturdy_hp;
		npc& added = sim.add_npc(std::move(placed), at);
		added.is_aggressive = false; // as placed, whatever the add applied
		added.target_id = 0;
		sim.m_combat.physical.chance_min_pct = 0;
		sim.m_combat.physical.chance_max_pct = 0;
		const net::character_mastery_entry before_dodge = entry_of(player, hand_to_hand_mastery_id);
		const std::optional<net::swing_resolution> dodged = swing_at(creature_ucid, safe_off, false);
		npc* creature = sim.find_npc(creature_ucid);
		check(dodged.has_value() && dodged->outcome == net::swing_outcome::dodged && creature != nullptr &&
		          creature->current_hp == sturdy_hp && creature->awake &&
		          advanced_by(before_dodge, entry_of(player, hand_to_hand_mastery_id), mastery_units_attempt),
		      "combat stats: a dodged blow does no harm, wakes the creature and trains the attacker +1");
		check(creature != nullptr && creature->wander_radius > 0 && !creature->is_aggressive &&
		          creature->target_id == player_id,
		      "combat stats: a passive wandering creature whose every blow received was dodged still turns on the "
		      "striker");

		// THE AGGRESSOR OF RECORD: an unprovoked attack that never lands still marks the striker, so the defender who
		// kills them back is not branded (review of HB-0770).
		const int watcher_brands_before = watcher.entity.get_criminal_count();
		const std::optional<net::swing_resolution> unprovoked = swing_at(watcher_id, pvp_modes, false);
		const std::optional<net::swing_resolution> unprovoked_again = swing_at(watcher_id, pvp_modes, false);
		const bool all_dodged = unprovoked.has_value() && unprovoked->outcome == net::swing_outcome::dodged &&
		                        unprovoked_again.has_value() &&
		                        unprovoked_again->outcome == net::swing_outcome::dodged &&
		                        watcher.current_hp == sturdy_hp;
		sim.judge_player_kill(watcher, player, at);
		check(all_dodged && is_retaliating_against(watcher, player_id, at) &&
		          watcher.entity.get_criminal_count() == watcher_brands_before,
		      "combat stats: every swing dodged, the defender kills the attacker back and is not branded");

		// 15. THE REFUSALS decide before the hit roll: with every roll a miss, none of them is a Miss.
		const auto refused_unharmed = [&](std::uint32_t target_id, net::swing_outcome expected)
		{
			const std::optional<net::swing_resolution> told = swing_at(target_id, pvp_modes, false);
			return told.has_value() && told->outcome == expected && told->damage == 0;
		};
		const int watcher_shield_hp = watcher.current_hp;
		watcher.gm_god = true;
		const bool god_refused = refused_unharmed(watcher_id, net::swing_outcome::landed);
		watcher.gm_god = false;
		watcher.arrival_grace_until = at + long_grace_seconds;
		const bool grace_refused = refused_unharmed(watcher_id, net::swing_outcome::missed);
		watcher.arrival_grace_until = 0.0;
		watcher.invulnerable = true;
		const bool invulnerable_refused = refused_unharmed(watcher_id, net::swing_outcome::landed);
		watcher.invulnerable = false;
		check(god_refused && grace_refused && invulnerable_refused && watcher.current_hp == watcher_shield_hp,
		      "combat stats: god mode and invulnerable land as nothing, arrival grace misses - never a Miss");
		if (creature != nullptr)
		{
			const int home_x = creature->spawn_x;
			const int home_radius = creature->leash_radius;
			creature->leash_pulled = true;
			creature->leash_radius = 0;
			creature->spawn_x = centre.x + far_spawn_tiles;
			const bool evaded = refused_unharmed(creature_ucid, net::swing_outcome::evaded);
			creature = sim.find_npc(creature_ucid);
			if (creature != nullptr)
			{
				creature->leash_pulled = false;
				creature->leash_radius = home_radius;
				creature->spawn_x = home_x;
			}
			check(evaded, "combat stats: a leash-pulled creature evades a blow from outside its leash, never a Miss");
		}

		// 3 / 5 FOR A BOW: an arrow landing now, shot facing `facing`, resolved as a swing is; the shooter is told.
		const auto land_arrow_now = [&](std::uint32_t target_id, std::uint8_t facing)
		{
			at += between_swings;
			pending_arrow arrow;
			arrow.attacker_id = player_id;
			arrow.target_id = target_id;
			arrow.map_id = field->identity.id;
			arrow.attack_type = attack_type_basic;
			arrow.raw_damage = arrow_raw_damage;
			arrow.mastery_id = hand_to_hand_mastery_id;
			arrow.shooter_facing = facing;
			arrow.impact_at_seconds = at;
			sim.m_pending_arrows.push_back(arrow);
			const std::size_t before = player.conn.queued_bytes().size();
			sim.resolve_pending_arrows(at);
			std::optional<net::ranged_impact> impact;
			for (const net::message& sent : self_test_queued_messages(player, before))
			{
				if (const auto landed = net::ranged_impact::deserialize(sent))
				{
					impact = landed;
				}
			}
			return impact;
		};
		const auto facing_away_from = [](std::uint8_t facing)
		{ return static_cast<std::uint8_t>((facing + game::direction_count / 2) % game::direction_count); };
		const net::character_mastery_entry before_arrow_dodge = entry_of(player, hand_to_hand_mastery_id);
		const std::optional<net::ranged_impact> arrow_dodged =
			land_arrow_now(creature_ucid, facing_away_from(creature != nullptr ? creature->entity.facing() : 0));
		creature = sim.find_npc(creature_ucid);
		check(arrow_dodged.has_value() && arrow_dodged->hit == net::attack_hit_dodged && arrow_dodged->damage == 0 &&
		          creature != nullptr && creature->current_hp == sturdy_hp && sim.m_pending_arrows.empty() &&
		          advanced_by(before_arrow_dodge, entry_of(player, hand_to_hand_mastery_id), mastery_units_attempt),
		      "combat stats: a dodged arrow is sent as dodged, does no harm, is spent, and trains the shooter +1");
		sim.m_combat.physical.chance_min_pct = percent_dice_sides;
		sim.m_combat.physical.chance_max_pct = percent_dice_sides;
		const int foe_hp_before_arrow = foe.current_hp;
		const int foe_shield_before_arrow = worn_shield(foe).current_durability;
		const std::optional<net::ranged_impact> arrow_blocked =
			land_arrow_now(foe_id, facing_away_from(foe.entity.facing()));
		check(arrow_blocked.has_value() && arrow_blocked->hit == net::attack_hit_blocked &&
		          arrow_blocked->damage == 0 && foe.current_hp == foe_hp_before_arrow &&
		          worn_shield(foe).current_durability == foe_shield_before_arrow - sim.m_combat.armor_wear_per_hit,
		      "combat stats: a shield blocks an arrow from the front as it blocks a swing, and wears for it");
		// 15 FOR A BOW: an arriving or an invulnerable target is decided before the roll - the sure shield neither
		// blocks nor wears nor trains, the arrow is no Miss and lands as nothing.
		const auto arrow_refused = [&]()
		{
			const int hp_before = foe.current_hp;
			const int shield_before = worn_shield(foe).current_durability;
			const net::character_mastery_entry shield_mastery_before = entry_of(foe, shield_mastery_id);
			const std::optional<net::ranged_impact> impact =
				land_arrow_now(foe_id, facing_away_from(foe.entity.facing()));
			const net::character_mastery_entry shield_mastery_after = entry_of(foe, shield_mastery_id);
			return impact.has_value() && impact->hit == net::attack_hit_landed && impact->damage == 0 &&
			       foe.current_hp == hp_before && worn_shield(foe).current_durability == shield_before &&
			       shield_mastery_after.mastery == shield_mastery_before.mastery &&
			       shield_mastery_after.progress == shield_mastery_before.progress;
		};
		foe.arrival_grace_until = at + long_grace_seconds + between_swings;
		const bool arriving_refused = arrow_refused();
		foe.arrival_grace_until = 0.0;
		foe.invulnerable = true;
		const bool invulnerable_arrow_refused = arrow_refused();
		foe.invulnerable = false;
		check(arriving_refused && invulnerable_arrow_refused,
		      "combat stats: an arrow at an arriving or an invulnerable player draws no roll, no block, wear or Miss");

		// 13. DEFENSE SHIELD / GREATER: a 10% and a 20% physical absorb, on a player and on a creature.
		const status_effect_definition* lesser_ward = sim.m_spells.status_of_name("defense_shield");
		const status_effect_definition* greater_ward = sim.m_spells.status_of_name("greater_defense_shield");
		check(lesser_ward != nullptr && greater_ward != nullptr &&
		          lesser_ward->physical_absorb_pct == defense_shield_absorb &&
		          greater_ward->physical_absorb_pct == greater_defense_shield_absorb,
		      "combat stats: Defense Shield absorbs 10%, Greater Defense Shield 20% (world data 0161)");
		if (lesser_ward != nullptr && greater_ward != nullptr && creature != nullptr)
		{
			active_status lesser;
			lesser.status_effect_id = lesser_ward->id;
			active_status greater;
			greater.status_effect_id = greater_ward->id;
			player.statuses = {lesser};
			invalidate_combat_profile(player);
			creature->statuses = {greater};
			const defender_profile warded_creature =
				sim.creature_defender_profile(*creature);
			check(sim.combat_profile_of(player).defender.absorb_pct == defense_shield_absorb &&
			          warded_creature.absorb_pct == greater_defense_shield_absorb &&
			          absorbed_damage(arrow_raw_damage, warded_creature.absorb_pct) ==
			              arrow_raw_damage - arrow_raw_damage * greater_defense_shield_absorb / game::percent_whole,
			      "combat stats: the wards' absorb reaches a player's profile and a creature's");
			player.statuses.clear();
			invalidate_combat_profile(player);
			creature->statuses.clear();
		}

		// 7. THE CREATURE BLOCK HOOK: none listening -> 0; a script's 90 is clamped to the hard cap; its 100 blocks.
		sim.m_combat.physical = seeded_rules;
		sim.m_combat.physical.chance_min_pct = percent_dice_sides;
		sim.m_combat.physical.chance_max_pct = percent_dice_sides;
		check(creature != nullptr &&
		          sim.creature_block_chance(*creature, player_id, damage_delivery::melee, at) == 0,
		      "combat stats: with no script listening a creature blocks nothing");
		const auto install = [&sim, &journal](int block_to)
		{
			sc::probe_config config;
			config.hooks = sc::hook_bit(sc::hook_id::creature_before_block);
			config.journal = &journal;
			config.amount_to = block_to;
			config.creature_ids = {self_test_creature_id};
			sc::script_registry registry;
			registry.add(sc::make_probe(sc::entity_script_id::probe_first, "probe_creature", std::move(config)));
			sim.m_scripts.self_test_replace_registry(std::move(registry));
			static_cast<void>(sim.m_scripts.relink_creatures(sim.m_npcs));
			journal.calls.clear();
		};
		install(hook_block_over_cap);
		creature = sim.find_npc(creature_ucid);
		check(creature != nullptr &&
		          sim.creature_block_chance(*creature, player_id, damage_delivery::melee, at) ==
		              seeded_rules.block_hard_cap_pct,
		      "combat stats: a script's block chance of 90 is clamped to the hard cap");
		sim.m_combat.physical.block_hard_cap_pct = percent_dice_sides;
		install(hook_block_full);
		const std::optional<net::swing_resolution> creature_blocked = swing_at(creature_ucid, safe_off, false);
		creature = sim.find_npc(creature_ucid);
		check(creature_blocked.has_value() && creature_blocked->outcome == net::swing_outcome::blocked &&
		          creature != nullptr && creature->current_hp == sturdy_hp && !journal.calls.empty(),
		      "combat stats: a script's block chance of 100 blocks every front blow on a creature");
		sim.m_combat.physical = seeded_rules;
		return check.ok();
	}

} // namespace hb::server

#endif
