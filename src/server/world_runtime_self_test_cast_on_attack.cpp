#include "world_runtime.h"
#include "world_runtime_self_test_ids.h"

#include "shared/game/caster_gear.h"
#include "shared/game/entity_action.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// HB-0630: cast-on-attack - a hit with a cast_on_attack weapon casts its spell at the target for free. Debug builds
// only. Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	namespace
	{
		constexpr std::uint8_t safe_off = 0; // attack_modes with neither safe mode nor Ctrl
	} // namespace

	bool world_runtime::self_test_cast_on_attack(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = battle_staff_critical_reach_tiles + 2; // room for a target one past the staff's reach
		constexpr std::uint32_t player_id = 0x7F000141;
		constexpr std::int64_t player_character = 9141;
		constexpr std::uint32_t target_ucid = creature_ucid_base + 141;
		constexpr std::uint32_t unknown_target = creature_ucid_base + 142; // never placed
		// ids above any seeded row
		constexpr int cast_effect_id = self_test_ids::cast_on_attack_cast_effect_id;
		constexpr int bonus_effect_id = self_test_ids::cast_on_attack_bonus_effect_id;
		constexpr int staff_item_id = self_test_ids::cast_on_attack_cast_effect_id;
		constexpr int ring_item_id = self_test_ids::cast_on_attack_bonus_effect_id;
		constexpr std::uint64_t staff_row_id = 0x6001;
		constexpr std::uint64_t ring_row_id = 0x6002;
		constexpr std::uint64_t cast_ring_row_id = 0x6003;
		constexpr int cast_ring_item_id = self_test_ids::cast_on_attack_cast_ring_item_id;
		constexpr int sword_item_id = self_test_ids::cast_on_attack_sword_item_id;
		constexpr int bolt_mana_cost = 7; // a cost a test pool can just meet or miss
		constexpr std::uint64_t sword_row_id = 0x6004;
		constexpr int missing_effect_id = self_test_ids::cast_on_attack_missing_effect_id; // no item_effects row
		constexpr int missing_spell_id = self_test_ids::cast_on_attack_missing_effect_id;  // no spells row
		constexpr int staff_and_wand_mastery_id = 6; // hb_world masteries 'staff_and_wand' (0050)
		constexpr int staff_damage = 1;
		constexpr int staff_durability = 300;
		constexpr int ring_bonus_pct = 15;
		constexpr int sturdy_hp = 100000; // outlives any swing and any bolt
		constexpr int one_blow_hp = 1;    // the swing itself kills
		constexpr std::uint8_t stance_combat = 1;
		constexpr double between_swings = 5.0; // past the swing floor and every beat of the bolt
		constexpr std::uint64_t progress_per_level = 1'000'000; // orders level above progress in one comparable number

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "cast on attack: the catalogs load and a map has clear ground");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		const spell_definition* missile = rig.spells.definition_of_name("magic_missile");
		check(missile != nullptr, "cast on attack: hb_world holds magic_missile, as seeded");
		if (missile == nullptr)
		{
			return check.ok();
		}

		effect_definition cast;
		cast.id = cast_effect_id;
		cast.effect_name = "self_test_cast_on_attack";
		cast.kind = static_cast<int>(game::item_effect::cast_on_attack);
		cast.trigger = static_cast<int>(game::effect_trigger::on_attack);
		cast.spell_id = missile->id;
		rig.items.self_test_define_effect(cast);
		effect_definition bonus;
		bonus.id = bonus_effect_id;
		bonus.effect_name = "self_test_magic_bonus";
		bonus.kind = static_cast<int>(game::item_effect::magic_damage_bonus);
		bonus.trigger = static_cast<int>(game::effect_trigger::on_cast);
		bonus.value_min = ring_bonus_pct;
		bonus.value_max = ring_bonus_pct;
		rig.items.self_test_define_effect(bonus);

		item_definition staff;
		staff.id = staff_item_id;
		staff.item_name = "self_test_battle_staff";
		staff.item_type = static_cast<int>(game::item_type::weapon);
		staff.item_sub_type = static_cast<int>(game::item_sub_type::wand); // the staff and wand family, as seeded
		staff.equip_position = static_cast<int>(game::equip_position::two_hand);
		staff.is_equippable = true;
		staff.damage_min = staff_damage;
		staff.damage_max = staff_damage;
		staff.max_durability = staff_durability;
		staff.mastery_id = staff_and_wand_mastery_id;
		staff.effect_ids[0] = cast_effect_id;
		rig.items.self_test_define(staff);
		item_definition ring;
		ring.id = ring_item_id;
		ring.item_name = "self_test_magic_ring";
		ring.item_type = static_cast<int>(game::item_type::accessory);
		ring.equip_position = static_cast<int>(game::equip_position::finger);
		ring.is_equippable = true;
		ring.effect_ids[0] = bonus_effect_id;
		rig.items.self_test_define(ring);

		world_runtime& sim = *rig.sim;
		const game::tile_coord centre = field->centre;
		const game::map_data* field_map = maps.map_of(field->identity.id);
		const bool zone_allows = maps.damage_allowed(field->identity.id) && field_map != nullptr &&
		                         !hb::shared::game::is_no_damage_tile(*field_map, centre.x, centre.y) &&
		                         !hb::shared::game::is_no_damage_tile(*field_map, centre.x + 1, centre.y);
		check(zone_allows, "cast on attack: the test ground allows damage");
		if (!zone_allows)
		{
			return check.ok();
		}
		sim.m_clients.reserve(1);
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, field->identity, centre.x, centre.y);
		const auto wear = [&player](std::uint64_t row_id, const item_definition& def)
		{
			net::inventory_item row;
			row.id = row_id;
			row.item_id = static_cast<std::uint32_t>(def.id);
			row.quantity = 1;
			row.location = location_equipped;
			row.max_durability = static_cast<std::uint16_t>(def.max_durability);
			row.current_durability = row.max_durability;
			player.inventory.push_back(row);
		};
		wear(staff_row_id, staff);
		wear(ring_row_id, ring);
		npc placed = self_test_creature(target_ucid, field->identity.id, centre.x + 1, centre.y);
		placed.entity.set_faction(game::faction::enemy);
		placed.max_hp = sturdy_hp;
		placed.current_hp = sturdy_hp;
		npc& target = sim.add_npc(std::move(placed), 0.0);

		double at = 1000.0;
		// The swing's whole length: its waiting bolt fires by then (on_attack_bolt_swing_fraction <= 1).
		const double swing_seconds =
			static_cast<double>(sim.m_combat.attack_swing_ms) / hb::shared::units::milliseconds_per_second;
		// One swing and its finish: the casts it scheduled, counting the bolt fired at the swing's fire point.
		const auto swing = [&sim, &player, &at, swing_seconds](std::uint32_t target_id, std::uint8_t stance,
		                                                       std::uint8_t attack_type = attack_type_basic,
		                                                       std::uint8_t attack_modes = safe_off)
		{
			at += between_swings;
			net::attack_request request;
			request.target_id = target_id;
			request.attack_type = attack_type;
			request.stance = stance;
			request.attack_modes = attack_modes;
			const std::size_t before = sim.m_pending_casts.size();
			sim.handle_attack(player, request, at);
			sim.resolve_pending_swings(at + swing_seconds);
			return sim.m_pending_casts.size() - before;
		};
		const auto mastery_points = [&player, progress_per_level](int mastery_id)
		{
			const auto entry =
				std::ranges::find(player.masteries, mastery_id, &net::character_mastery_entry::mastery_id);
			return entry == player.masteries.end()
			           ? std::uint64_t{0}
			           : static_cast<std::uint64_t>(entry->mastery) * progress_per_level + entry->progress;
		};
		const int magic_mastery_id = sim.mastery_for_gain(mastery_gain_type::magic_cast);
		// The stat gate read, not bypassed: INT exactly at the requirement is enough (the boundary), level and SPI met.
		sim.m_combat.spells.ignore_int_requirement = false;
		player.stats.intelligence = missile->required_int;
		player.stats.level = std::max(player.stats.level, missile->required_level);
		player.stats.spirit = std::max(player.stats.spirit, missile->required_spirit);

		// 1. A hit at INT == required casts: one free pending cast at the target's tile, and the blow deals nothing.
		const int mp_before = player.current_mp;
		const int hp_before_hit = target.current_hp;
		const std::uint64_t staff_before = mastery_points(staff_and_wand_mastery_id);
		const std::uint64_t magic_before = mastery_points(magic_mastery_id);
		const std::size_t cast_count = swing(target.entity.id(), stance_combat);
		const bool one_cast = cast_count == 1;
		check(one_cast && sim.m_pending_casts.back().caster_id == player.entity.id() &&
		          sim.m_pending_casts.back().spell.id == missile->id &&
		          sim.m_pending_casts.back().aim_x == target.entity.tile_x() && player.current_mp == mp_before &&
		          !player.cast_armed && !player.spell_cooldown_until.contains(missile->id),
		      std::format("cast on attack: a hit at INT == required ({}) schedules one free magic_missile ({} cast(s))",
		                  missile->required_int, cast_count));
		check(target.current_hp == hp_before_hit, "cast on attack: the bolt swing deals no physical damage");
		// 2. The gear switch: the cast's damage factor follows on_attack_cast_applies_worn_gear.
		if (one_cast)
		{
			const double with_gear = sim.player_cast_caster(player, false, false, true).magic_damage_factor;
			const double without_gear = sim.player_cast_caster(player, false, false, false).magic_damage_factor;
			const double expected = on_attack_cast_applies_worn_gear ? with_gear : without_gear;
			check(with_gear > without_gear &&
			          sim.m_pending_casts.back().caster_magic_damage_factor == expected,
			      std::format("cast on attack: worn magic gear is {} by the switch (factor {} vs {} bare)",
			                  on_attack_cast_applies_worn_gear ? "applied" : "left out", with_gear, without_gear));
		}
		sim.advance_pending_casts(at + between_swings);
		check(target.current_hp < hp_before_hit, "cast on attack: the bolt is the hit's damage");
		check(mastery_points(staff_and_wand_mastery_id) > staff_before,
		      "cast on attack: the swing trains staff mastery (the staff's mastery_id)");
		check(magic_mastery_id != no_mastery && mastery_points(magic_mastery_id) > magic_before,
		      "cast on attack: the free cast trains Magic like a normal cast");

		// 2b. The hand rule: a battle staff (a wand-family two-hander) leaves a requires_wand spell castable; a
		//     two-handed axe and a bow still tie up the hands.
		{
			spell_definition wand_spell = *missile;
			wand_spell.requires_wand = true;
			const auto hands_with = [](int position, int sub_type)
			{
				return game::hands_free_to_cast(game::add_worn_to_hands(game::casting_hands{}, position, sub_type));
			};
			check(spell_hands_gate_open(wand_spell, player.inventory, rig.items),
			      "cast on attack: a worn battle staff leaves the hands free to cast");
			check(!hands_with(static_cast<int>(game::equip_position::two_hand),
			                  static_cast<int>(game::item_sub_type::two_handed_axe)) &&
			          !hands_with(static_cast<int>(game::equip_position::bow), static_cast<int>(game::item_sub_type::bow)) &&
			          hands_with(static_cast<int>(game::equip_position::two_hand), static_cast<int>(game::item_sub_type::wand)),
			      "cast on attack: a two-handed axe or a bow still blocks casting; a wand-family two-hander does not");
		}

		// 3. No target: a swing at nobody never casts. A peace swing never casts either.
		check(swing(unknown_target, stance_combat) == 0, "cast on attack: a swing with no target casts nothing");
		check(swing(target.entity.id(), stance_peace) == 0, "cast on attack: a peace swing casts nothing");

		// 3b. Silence: an inhibiting status lets the swing land and stops the spell.
		const status_effect_definition* inhibited = rig.spells.status_of_name("inhibited");
		check(inhibited != nullptr && inhibited->blocks_cast && !inhibited->blocks_attack,
		      "cast on attack: hb_world holds 'inhibited', blocking casts and not attacks");
		if (inhibited != nullptr)
		{
			active_status silence;
			silence.status_effect_id = inhibited->id;
			player.statuses.push_back(silence);
			const int hp_silenced = target.current_hp;
			check(swing(target.entity.id(), stance_combat) == 0 && target.current_hp < hp_silenced,
			      "cast on attack: a silenced wielder who meets INT falls back to a melee hit, no cast");
			player.statuses.clear();
		}

		// 3b2. The item-cast zone rule: a caster on a no-damage pad gets no bolt (a pad there also makes the swing
		//      harmless, so this asks the chooser directly).
		const bool caster_pad = maps.self_test_set_nodamage(field->identity.id, player.entity.tile_x(),
		                                                    player.entity.tile_y(), true);
		const std::optional<on_attack_bolt> refused_bolt =
			sim.choose_on_attack_bolt(player, nullptr, &target, false, false, at);
		const bool caster_pad_cleared = maps.self_test_set_nodamage(field->identity.id, player.entity.tile_x(),
		                                                            player.entity.tile_y(), false);
		check(caster_pad && caster_pad_cleared && !refused_bolt.has_value() &&
		          sim.choose_on_attack_bolt(player, nullptr, &target, false, false, at).value_or(on_attack_bolt{}).spell ==
		              missile,
		      "cast on attack: the zone rule refuses the bolt, so the hit is melee; off the pad the bolt is chosen");

		// 3b3. The critical charge: a critical spends it whether it bolts or falls back to melee (no free bolts at
		//      critical reach).
		sim.m_combat.critical_strikes_unlimited = false;
		// A critical needs full mastery in the weapon's skill (HB-0774); the staff (and the sword cloned from it) train it.
		check(sim.set_mastery(player, staff_and_wand_mastery_id, hb::shared::net::mastery_max, 0),
		      "cast on attack: the staff's mastery is raised to full for the critical cases");
		player.critical_strikes = 1;
		check(swing(target.entity.id(), stance_combat, attack_type_critical) == 1 && player.critical_strikes == 0,
		      "cast on attack: a bolt critical spends the held critical");
		player.critical_strikes = 1;
		player.stats.intelligence = missile->required_int - 1;
		const int hp_crit = target.current_hp;
		check(swing(target.entity.id(), stance_combat, attack_type_critical) == 0 && player.critical_strikes == 0 &&
		          target.current_hp < hp_crit,
		      "cast on attack: short of INT, a critical is a melee hit and spends the charge");
		player.stats.intelligence = missile->required_int;

		// 3c. A no-damage pad under the target: the swing is harmless, so nothing casts.
		const bool pad_set = maps.self_test_set_nodamage(field->identity.id, target.entity.tile_x(),
		                                                 target.entity.tile_y(), true);
		const std::size_t on_pad = swing(target.entity.id(), stance_combat);
		const bool pad_cleared = maps.self_test_set_nodamage(field->identity.id, target.entity.tile_x(),
		                                                     target.entity.tile_y(), false);
		check(pad_set && pad_cleared && on_pad == 0, "cast on attack: a swing into a no-damage zone casts nothing");

		// 3d. The swing that breaks the staff is its last bolt; the broken staff then swings bare-handed, no bolt.
		const auto staff_row = std::ranges::find(player.inventory, staff_row_id, &net::inventory_item::id);
		staff_row->current_durability = static_cast<std::uint16_t>(sim.m_combat.weapon_wear_per_hit);
		const std::size_t breaking = swing(target.entity.id(), stance_combat);
		check(staff_row->current_durability == 0 && breaking == 0,
		      "cast on attack: the swing that breaks the staff fires no bolt (the staff is broken at the fire point)");
		const int hp_broken = target.current_hp;
		check(swing(target.entity.id(), stance_combat) == 0 && target.current_hp < hp_broken,
		      "cast on attack: a broken staff swings a bare-handed melee hit and casts nothing");
		staff_row->current_durability = static_cast<std::uint16_t>(staff_durability);
		staff_row->location = location_equipped;

		// 3d2. INT one short of the requirement: a plain melee hit with its damage, and no bolt.
		check(missile->required_int > 0, "cast on attack: magic_missile needs INT, so the short-INT branch is real");
		player.stats.intelligence = missile->required_int - 1;
		const int hp_short = target.current_hp;
		check(swing(target.entity.id(), stance_combat) == 0 && target.current_hp < hp_short,
		      "cast on attack: INT one below the requirement swings full melee damage and casts nothing");
		player.stats.intelligence = missile->required_int;

		// 3e. Only the swung weapon casts: a ring carrying cast_on_attack, staff off, casts nothing.
		item_definition cast_ring = ring;
		cast_ring.id = cast_ring_item_id;
		cast_ring.item_name = "self_test_cast_ring";
		cast_ring.effect_ids[0] = cast_effect_id;
		rig.items.self_test_define(cast_ring);
		staff_row->location = location_inventory;
		wear(cast_ring_row_id, cast_ring);
		check(swing(target.entity.id(), stance_combat) == 0, "cast on attack: a ring carrying the effect casts nothing");
		player.inventory.pop_back();
		// re-found: the ring's push may have moved the bag
		std::ranges::find(player.inventory, staff_row_id, &net::inventory_item::id)->location = location_equipped;

		// 3f. The boot refusals, each over a catalog holding the one faulty item.
		const auto refused = [&rig](const item_definition& def, const effect_definition& effect)
		{
			item_service catalog;
			catalog.self_test_define_effect(effect);
			catalog.self_test_define(def);
			std::string fault;
			return !item_effects_resolve(catalog, rig.spells, fault) && !fault.empty();
		};
		std::string clean_fault;
		{
			item_service clean;
			clean.self_test_define_effect(cast);
			clean.self_test_define(staff);
			check(item_effects_resolve(clean, rig.spells, clean_fault), "cast on attack: the staff passes the boot check");
		}
		item_definition dangling = staff;
		dangling.effect_ids[0] = missing_effect_id;
		check(refused(dangling, cast), "cast on attack: boot refuses an effect slot naming no item_effects row");
		effect_definition wrong_kind = cast;
		wrong_kind.kind = static_cast<int>(game::item_effect::heal);
		check(refused(staff, wrong_kind), "cast on attack: boot refuses on_attack paired with another kind");
		effect_definition wrong_trigger = cast;
		wrong_trigger.trigger = static_cast<int>(game::effect_trigger::on_item_use);
		check(refused(staff, wrong_trigger), "cast on attack: boot refuses cast_on_attack on another trigger");
		check(refused(cast_ring, cast), "cast on attack: boot refuses cast_on_attack off a melee weapon slot");
		effect_definition no_spell = cast;
		no_spell.spell_id = missing_spell_id;
		check(refused(staff, no_spell), "cast on attack: boot refuses a cast_on_attack spell that is not castable");
		// 4. Exp: a target the bolt kills pays the wielder's kill exp, as a normal cast's kill does.
		const std::uint64_t exp_before = player.experience;
		check(swing(target.entity.id(), stance_combat) == 1, "cast on attack: the second hit casts again");
		target.current_hp = one_blow_hp; // the bolt, not the swing, lands the kill
		sim.advance_pending_casts(at + between_swings);
		check(target.dead && player.experience > exp_before,
		      std::format("cast on attack: the bolt's kill pays exp ({} -> {})", exp_before, player.experience));

		// 5. A bolt swing cannot kill: a 1-hp target outlives the blow and the bolt is cast at it. Short of INT, the
		//    melee blow kills and nothing casts.
		npc fresh = self_test_creature(target_ucid + 1, field->identity.id, centre.x - 1, centre.y);
		fresh.entity.set_faction(game::faction::enemy);
		fresh.max_hp = one_blow_hp;
		fresh.current_hp = one_blow_hp;
		const std::uint32_t frail_id = sim.add_npc(std::move(fresh), 0.0).entity.id();
		check(swing(frail_id, stance_combat) == 1 && !sim.find_npc(frail_id)->dead,
		      "cast on attack: a bolt swing leaves a 1-hp target standing and casts at it");
		sim.advance_pending_casts(at + between_swings);
		npc fresh_two = self_test_creature(target_ucid + 2, field->identity.id, centre.x, centre.y - 1);
		fresh_two.entity.set_faction(game::faction::enemy);
		fresh_two.max_hp = one_blow_hp;
		fresh_two.current_hp = one_blow_hp;
		const std::uint32_t frail_two_id = sim.add_npc(std::move(fresh_two), 0.0).entity.id();
		player.stats.intelligence = missile->required_int - 1;
		check(swing(frail_two_id, stance_combat) == 0 && sim.find_npc(frail_two_id)->dead,
		      "cast on attack: short of INT, the melee blow kills and nothing casts");
		player.stats.intelligence = missile->required_int;
		// 6. The target gates (last: adding a creature may move the ones held by reference above): a Ctrl-forced hit on a same-faction creature bolts only when the spell may strike a
		//      friendly (can_target_friendly); otherwise it is a melee hit.
		{
			npc friendly_rolled = self_test_creature(target_ucid + 3, field->identity.id, centre.x, centre.y + 1);
			friendly_rolled.entity.set_faction(game::faction::aresden);
			player.entity.set_faction(game::faction::aresden);
			friendly_rolled.max_hp = sturdy_hp;
			friendly_rolled.current_hp = sturdy_hp;
			const std::uint32_t friendly_id = sim.add_npc(std::move(friendly_rolled), 0.0).entity.id();
			const std::size_t forced = swing(friendly_id, stance_combat, attack_type_basic, net::attack_mode_force);
			player.entity.set_faction(game::faction::traveler);
			const npc* friendly = sim.find_npc(friendly_id);
			const bool melee_hit = forced == 0 && friendly != nullptr && friendly->current_hp < sturdy_hp;
			const bool bolt_hit = forced == 1 && friendly != nullptr && friendly->current_hp == sturdy_hp;
			check(missile->can_target_friendly ? bolt_hit : melee_hit,
			      std::format("cast on attack: a forced hit on a friendly falls back to melee unless the spell may strike "
			                  "friendlies (can_target_friendly {}, casts {})",
			                  missile->can_target_friendly ? 1 : 0, forced));
		}

		// 7. The battle staff's critical (user, 2026-10-18): reach to battle_staff_critical_reach_tiles, no damage bonus,
		//    the charge spent. The reach wins over the bolt spell's own cast range, which the bolt never checks.
		const auto place_at = [&sim, &field](std::uint32_t ucid, int x, int y)
		{
			npc rolled = self_test_creature(ucid, field->identity.id, x, y);
			rolled.entity.set_faction(game::faction::enemy);
			rolled.max_hp = sturdy_hp;
			rolled.current_hp = sturdy_hp;
			return sim.add_npc(std::move(rolled), 0.0).entity.id();
		};
		const auto hp_of = [&sim](std::uint32_t id) { return sim.find_npc(id)->current_hp; };
		player.stats.intelligence = missile->required_int;
		const std::uint32_t at_reach = place_at(target_ucid + 4, centre.x - battle_staff_critical_reach_tiles, centre.y);
		const std::uint32_t past_reach =
			place_at(target_ucid + 5, centre.x, centre.y - (battle_staff_critical_reach_tiles + 1));
		player.critical_strikes = 1;
		check(swing(at_reach, stance_combat, attack_type_critical) == 1 && player.critical_strikes == 0,
		      std::format("cast on attack: a staff critical bolts at {} tiles and spends the charge (spell range {})",
		                  battle_staff_critical_reach_tiles, missile->cast_range_tiles));
		player.critical_strikes = 1;
		check(swing(past_reach, stance_combat, attack_type_critical) == 0 && player.critical_strikes == 1 &&
		          hp_of(past_reach) == sturdy_hp,
		      "cast on attack: a staff critical one tile past its reach is refused, nothing spent");

		// The melee fallback (short of INT) adds no critical bonus: an adjacent critical deals what a basic does.
		const std::uint32_t adjacent = place_at(target_ucid + 6, centre.x + 1, centre.y + 1);
		player.stats.intelligence = missile->required_int - 1;
		const int before_basic = hp_of(adjacent);
		static_cast<void>(swing(adjacent, stance_combat, attack_type_basic));
		const int basic_damage = before_basic - hp_of(adjacent);
		player.critical_strikes = 1;
		const int before_critical = hp_of(adjacent);
		static_cast<void>(swing(adjacent, stance_combat, attack_type_critical));
		const int staff_critical_damage = before_critical - hp_of(adjacent);
		check(basic_damage > 0 && staff_critical_damage == basic_damage && player.critical_strikes == 0,
		      std::format("cast on attack: a staff's melee critical adds no bonus ({} vs basic {}), charge spent",
		                  staff_critical_damage, basic_damage));

		// A dash needs full mastery too (HB-0777, user 2026-10-29): below it the request is a basic swing, which at the
		// dash's two tiles is out of reach and dropped (the wielder stays put); at full mastery the lunge steps in.
		{
			const std::uint32_t dash_target = place_at(target_ucid + 9, centre.x + dash_distance_tiles, centre.y);
			check(sim.set_mastery(player, staff_and_wand_mastery_id, hb::shared::net::mastery_max - 1, 0),
			      "dash: the staff's mastery is lowered below full");
			static_cast<void>(swing(dash_target, stance_combat, attack_type_dash));
			check(player.entity.tile_x() == centre.x && hp_of(dash_target) == sturdy_hp,
			      "dash: below full mastery a dash is a basic swing, out of reach at two tiles, so nothing happens");
			check(sim.set_mastery(player, staff_and_wand_mastery_id, hb::shared::net::mastery_max, 0),
			      "dash: the staff's mastery is full again");
			static_cast<void>(swing(dash_target, stance_combat, attack_type_dash));
			check(player.entity.tile_x() == centre.x + 1, "dash: at full mastery the dash lunges one tile toward the target");
			sim.self_test_place(player, centre.x, centre.y);
		}

		// Other weapons are unchanged: a sword's critical adds its bonus and keeps crit_attack_range.
		item_definition sword = staff;
		sword.id = sword_item_id;
		sword.item_name = "self_test_sword";
		sword.item_sub_type = static_cast<int>(game::item_sub_type::long_sword);
		sword.equip_position = static_cast<int>(game::equip_position::right_hand);
		sword.effect_ids[0] = game::no_item_effect;
		rig.items.self_test_define(sword);
		std::ranges::find(player.inventory, staff_row_id, &net::inventory_item::id)->location = location_inventory;
		wear(sword_row_id, sword);
		const int sword_basic_before = hp_of(adjacent);
		static_cast<void>(swing(adjacent, stance_combat, attack_type_basic));
		const int sword_basic = sword_basic_before - hp_of(adjacent);
		player.critical_strikes = 1;
		const int sword_critical_before = hp_of(adjacent);
		static_cast<void>(swing(adjacent, stance_combat, attack_type_critical));
		const int sword_critical = sword_critical_before - hp_of(adjacent);
		check(sim.m_combat.physical.critical_flat_min <= 0 || sword_critical > sword_basic,
		      std::format("cast on attack: another weapon's critical keeps its bonus ({} vs basic {})", sword_critical,
		                  sword_basic));
		player.critical_strikes = 1;
		const bool sword_reaches = swing(at_reach, stance_combat, attack_type_critical) == 0 &&
		                           hp_of(at_reach) < sturdy_hp;
		check(sword_reaches == (sim.m_combat.crit_attack_range >= battle_staff_critical_reach_tiles),
		      std::format("cast on attack: another weapon's critical keeps crit_attack_range ({})",
		                  sim.m_combat.crit_attack_range));
		// 8. The bolt's mana (item_effects.mana_cost): enough mana bolts and pays exactly the shared, gear-saved cost
		//    once; short of it the hit is melee and nothing is paid. Cost 0 (above) never touched the pool.
		player.inventory.pop_back(); // the sword off
		std::ranges::find(player.inventory, staff_row_id, &net::inventory_item::id)->location = location_equipped;
		player.stats.intelligence = missile->required_int;
		effect_definition costly = cast;
		costly.mana_cost = bolt_mana_cost;
		rig.items.self_test_define_effect(costly);
		const int bolt_cost = sim.on_attack_bolt_mana(player);
		player.max_mp = std::max(player.max_mp, bolt_cost * 2);
		player.current_mp = bolt_cost + 1;
		check(bolt_cost == sim.mana_cost_after_worn_save(player, bolt_mana_cost) && bolt_cost > 0 &&
		          swing(adjacent, stance_combat) == 1 && player.current_mp == 1,
		      std::format("cast on attack: enough mana bolts and pays the saved cost once ({} of base {})", bolt_cost,
		                  bolt_mana_cost));
		player.current_mp = bolt_cost - 1;
		const int hp_poor = hp_of(adjacent);
		check(swing(adjacent, stance_combat) == 0 && player.current_mp == bolt_cost - 1 && hp_of(adjacent) < hp_poor,
		      "cast on attack: short of the bolt's mana, the hit is melee and nothing is paid");
		// The breaking swing: the staff is broken when the bolt would fire, so no bolt and no mana.
		rig.items.self_test_define_effect(costly);
		player.current_mp = bolt_cost + 1;
		auto mana_staff = std::ranges::find(player.inventory, staff_row_id, &net::inventory_item::id);
		mana_staff->current_durability = static_cast<std::uint16_t>(sim.m_combat.weapon_wear_per_hit);
		check(swing(adjacent, stance_combat) == 0 && player.current_mp == bolt_cost + 1,
		      "cast on attack: the swing that breaks the staff fires no bolt and pays nothing");
		mana_staff = std::ranges::find(player.inventory, staff_row_id, &net::inventory_item::id);
		mana_staff->current_durability = static_cast<std::uint16_t>(staff_durability);
		mana_staff->location = location_equipped;

		// The staff's reach needs the bolt (battle_staff_reach_needs_bolt): short of mana a critical takes the normal
		// reach, so at the staff's reach it is refused; with mana it bolts there.
		player.critical_strikes = 1;
		player.current_mp = bolt_cost - 1;
		const bool beyond_normal = sim.m_combat.crit_attack_range < battle_staff_critical_reach_tiles;
		check(!battle_staff_reach_needs_bolt || !beyond_normal ||
		          (swing(at_reach, stance_combat, attack_type_critical) == 0 && player.critical_strikes == 1 &&
		           hp_of(at_reach) == sturdy_hp),
		      "cast on attack: a manaless staff critical takes the normal critical reach");
		player.current_mp = bolt_cost;
		check(swing(at_reach, stance_combat, attack_type_critical) == 1 && player.critical_strikes == 0 &&
		          player.current_mp == 0,
		      "cast on attack: a staff critical with mana reaches the staff's reach and bolts");
		rig.items.self_test_define_effect(cast);
		// 9. The deferred bolt (user, 2026-10-18): it leaves the staff at the swing's fire point, never before; a target
		//    gone or out of reach by then, or a wielder interrupted, gets no bolt and pays nothing; one waits at a time.
		{
			rig.items.self_test_define_effect(costly);
			// The swing floor (unslowed): the next swing's earliest start, and the bolt's latest fire point.
			const double swing_floor = swing_seconds - attack_swing_grace_seconds;
			// The adjacent target is one tile off: the bolt's travel to it sets its fire point.
			const double fire_after =
				sim.on_attack_bolt_delay_seconds(*missile, hand_melee_reach_tiles, swing_floor, no_swing_slow_pct);
			constexpr double just_before = 0.001;
			player.current_mp = bolt_cost * 3;
			const auto raw_swing = [&sim, &player](std::uint32_t target_id, double when,
			                                       std::uint8_t attack_modes = safe_off)
			{
				net::attack_request request;
				request.target_id = target_id;
				request.attack_type = attack_type_basic;
				request.stance = stance_combat;
				request.attack_modes = attack_modes;
				sim.handle_attack(player, request, when);
			};
			at += between_swings;
			std::size_t casts = sim.m_pending_casts.size();
			raw_swing(adjacent, at);
			const bool waiting = sim.m_pending_swings.contains(player.entity.id());
			sim.resolve_pending_swings(at + fire_after - just_before);
			const bool early = sim.m_pending_casts.size() != casts;
			sim.resolve_pending_swings(at + fire_after);
			check(waiting && !early && sim.m_pending_casts.size() == casts + 1 && player.current_mp == bolt_cost * 2,
			      "cast on attack: the bolt waits for the swing's fire point, then fires and pays");

			// Back to back at the floor, no tick between: the second swing flushes the first's bolt, then waits its own -
			// a bolt every swing, never two waiting.
			at += between_swings;
			casts = sim.m_pending_casts.size();
			raw_swing(adjacent, at);
			const int hp_back_to_back = hp_of(adjacent);
			raw_swing(adjacent, at + swing_floor);
			const bool second_swung = player.last_attack_seconds == at + swing_floor;
			const bool one_waiting = sim.m_pending_swings.size() == 1;
			const bool first_fired = sim.m_pending_casts.size() == casts + 1;
			sim.resolve_pending_swings(at + swing_floor + swing_seconds);
			check(second_swung && one_waiting && first_fired && sim.m_pending_casts.size() == casts + 2 &&
			          hp_of(adjacent) == hp_back_to_back,
			      "cast on attack: back-to-back swings at the floor each bolt, no melee, one waiting at a time");

			// A target that steps onto a no-damage pad before the fire point is spared.
			at += between_swings;
			player.current_mp = bolt_cost * 3;
			const int mp_pad = player.current_mp;
			casts = sim.m_pending_casts.size();
			raw_swing(adjacent, at);
			const bool pad_waiting = sim.m_pending_swings.contains(player.entity.id());
			const npc* padded = sim.find_npc(adjacent);
			const bool pad_on = maps.self_test_set_nodamage(field->identity.id, padded->entity.tile_x(),
			                                                padded->entity.tile_y(), true);
			sim.resolve_pending_swings(at + swing_seconds);
			const bool pad_off = maps.self_test_set_nodamage(field->identity.id, padded->entity.tile_x(),
			                                                 padded->entity.tile_y(), false);
			check(pad_waiting && pad_on && pad_off && sim.m_pending_casts.size() == casts && player.current_mp == mp_pad,
			      "cast on attack: a target on a no-damage pad at the fire point gets no bolt, no mana spent");

			// Safe mode turned on mid-swing is honoured: a Ctrl-forced swing at a friendly, then safe mode and no Ctrl.
			player.entity.set_faction(game::faction::aresden);
			npc friend_rolled = self_test_creature(target_ucid + 8, field->identity.id, centre.x + 1, centre.y - 1);
			friend_rolled.entity.set_faction(game::faction::aresden);
			friend_rolled.max_hp = sturdy_hp;
			friend_rolled.current_hp = sturdy_hp;
			const std::uint32_t friend_id = sim.add_npc(std::move(friend_rolled), 0.0).entity.id();
			at += between_swings;
			player.current_mp = bolt_cost * 3;
			casts = sim.m_pending_casts.size();
			raw_swing(friend_id, at, net::attack_mode_force);
			const bool friend_waiting = sim.m_pending_swings.contains(player.entity.id());
			player.last_attack_modes = net::attack_mode_safe; // the player's next request said: safe mode on
			const int mp_safe = player.current_mp;
			sim.resolve_pending_swings(at + swing_seconds);
			player.entity.set_faction(game::faction::traveler);
			check(friend_waiting && sim.m_pending_casts.size() == casts && player.current_mp == mp_safe,
			      "cast on attack: safe mode turned on before the fire point refuses the bolt at a friendly, unpaid");

			// A target that dies before the fire point: no bolt, no mana.
			at += between_swings;
			player.current_mp = bolt_cost * 3;
			const int mp_kept = player.current_mp;
			casts = sim.m_pending_casts.size();
			raw_swing(adjacent, at);
			const bool dead_waiting = sim.m_pending_swings.contains(player.entity.id());
			sim.find_npc(adjacent)->current_hp = 0;
			sim.find_npc(adjacent)->dead = true;
			sim.resolve_pending_swings(at + swing_seconds);
			check(dead_waiting && sim.m_pending_casts.size() == casts && player.current_mp == mp_kept,
			      "cast on attack: a target dead before the fire point gets no bolt, no mana spent");

			// A target out of reach by the fire point: no bolt, no mana.
			const std::uint32_t walker = place_at(target_ucid + 7, centre.x - 1, centre.y - 1);
			at += between_swings;
			casts = sim.m_pending_casts.size();
			raw_swing(walker, at);
			const bool walker_waiting = sim.m_pending_swings.contains(player.entity.id());
			sim.self_test_place(*sim.find_npc(walker), centre.x - battle_staff_critical_reach_tiles, centre.y - 1);
			sim.resolve_pending_swings(at + swing_seconds);
			check(walker_waiting && sim.m_pending_casts.size() == casts && player.current_mp == mp_kept,
			      "cast on attack: a target out of reach by the fire point gets no bolt, no mana spent");

			// An interrupt: a blow on the wielder before the fire point cancels the bolt, unpaid.
			sim.self_test_place(*sim.find_npc(walker), centre.x - 1, centre.y - 1);
			at += between_swings;
			casts = sim.m_pending_casts.size();
			raw_swing(walker, at);
			const bool hit_waiting = sim.m_pending_swings.contains(player.entity.id());
			constexpr int interrupting_blow = -1;
			static_cast<void>(sim.apply_health_delta(player, interrupting_blow, sim.struck_by(*sim.find_npc(walker)),
			                                         nullptr, at, damage_delivery::melee));
			sim.resolve_pending_swings(at + swing_seconds);
			check(hit_waiting && !sim.m_pending_swings.contains(player.entity.id()) && sim.m_pending_casts.size() == casts &&
			          player.current_mp == mp_kept,
			      "cast on attack: a wielder hit before the fire point gets no bolt and pays no mana");
		}
		// 10. The bolt's travel (user, 2026-10-18): it leaves earlier the farther it flies, so it lands by the swing's
		//     end, and never before the blow connects (attack_impact_fraction of the swing).
		{
			const double floor_seconds = swing_seconds - attack_swing_grace_seconds;
			const double impact_point = hb::shared::game::attack_impact_fraction * swing_seconds;
			constexpr int far_tiles = 1000; // a flight longer than any swing
			const double near_delay =
				sim.on_attack_bolt_delay_seconds(*missile, hand_melee_reach_tiles, floor_seconds, no_swing_slow_pct);
			const double reach_delay = sim.on_attack_bolt_delay_seconds(*missile, battle_staff_critical_reach_tiles,
			                                                            floor_seconds, no_swing_slow_pct);
			const double far_delay =
				sim.on_attack_bolt_delay_seconds(*missile, far_tiles, floor_seconds, no_swing_slow_pct);
			check(missile->beat_step_ms > 0 && reach_delay < near_delay && near_delay <= floor_seconds &&
			          far_delay == impact_point && reach_delay >= impact_point,
			      std::format("cast on attack: the bolt leaves earlier with distance ({:.3f}s at 1, {:.3f}s at {}) and "
			                  "never before the impact point ({:.3f}s; beat_step_ms {})",
			                  near_delay, reach_delay, battle_staff_critical_reach_tiles, impact_point,
			                  missile->beat_step_ms));
		}
		return check.ok();
	}

} // namespace hb::server

#endif
