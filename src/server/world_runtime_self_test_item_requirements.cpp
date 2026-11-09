#include "world_runtime.h"
#include "world_runtime_self_test_ids.h"

#include "shared/game/affix.h"
#include "shared/game/entity_action.h"
#include "shared/game/item_requirements.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <optional>
#include <ranges>
#include <vector>

// HB-0775: item requirements, the full swing, auto-unequip and the AGI bow bonus. Debug builds only. Members declared
// in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	bool world_runtime::self_test_requirement_rules()
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr int heavy_str = 104;      // a full swing at 104 STR, equippable at 52
		constexpr int heavy_min = 52;
		constexpr int light_str = 14;       // half is 7, raised to the starting stat
		constexpr int below_base = 9;       // a requirement under the starting stat never applies
		constexpr int armor_str = 50;
		constexpr int item_level = 20;
		constexpr int slowest = game::full_swing_slowest_pct_default;
		constexpr int halfway_str = 78;     // halfway from 52 to 104
		constexpr int halfway_pct = 25;

		// 1. THE MELEE EQUIP MINIMUM: ceil(R / 2), never below the starting stat; none below it.
		check(game::melee_equip_min_strength(heavy_str) == heavy_min &&
		          game::melee_equip_min_strength(heavy_str + 1) == heavy_min + 1 &&
		          game::melee_equip_min_strength(light_str) == net::character_stat_base &&
		          game::melee_equip_min_strength(below_base) == 0 && game::melee_equip_min_strength(0) == 0,
		      "requirements: a melee weapon equips at ceil(STR / 2), at least the starting stat, none under it");

		// 2. HARD REQUIREMENTS: a non-melee STR, the level and a stat must be met in full.
		const game::item_requirements armor{.level = item_level, .strength = armor_str, .dexterity = below_base};
		const game::requirement_stats short_str{.level = item_level, .strength = armor_str - 1};
		const game::requirement_stats short_level{.level = item_level - 1, .strength = armor_str};
		const game::requirement_stats meets{.level = item_level, .strength = armor_str};
		const game::requirement_check str_miss = game::check_requirements(short_str, armor);
		const game::requirement_check level_miss = game::check_requirements(short_level, armor);
		check(str_miss.unmet == game::requirement_kind::strength && str_miss.required == armor_str &&
		          level_miss.unmet == game::requirement_kind::level && level_miss.required == item_level &&
		          game::check_requirements(meets, armor).met(),
		      "requirements: armour STR and the level are hard; DEX 9 (under the starting stat) never applies");

		// 3. THE MELEE GATE: equippable at half STR, refused one below it.
		const game::item_requirements heavy{.strength = heavy_str, .melee = true};
		const game::requirement_check below_half =
			game::check_requirements(game::requirement_stats{.strength = heavy_min - 1}, heavy);
		check(below_half.unmet == game::requirement_kind::strength && below_half.required == heavy_min &&
		          game::check_requirements(game::requirement_stats{.strength = heavy_min}, heavy).met(),
		      "requirements: a melee weapon equips at half its STR and is refused one below, quoting the half");

		// 4. FULL STATS COUNT GEAR: 100 base + 4 gear STR swings a 104 weapon full; never capped past the stat cap.
		constexpr int base_str = 100;
		constexpr int gear_str = 4;
		constexpr int past_cap = 230;
		const game::requirement_stats full = game::full_stats(game::requirement_stats{.strength = base_str},
		                                                      game::requirement_stats{.strength = gear_str}, {});
		check(full.strength == heavy_str && game::swing_slow_pct(full.strength, heavy, slowest) == 0 &&
		          game::swing_slow_pct(base_str, heavy, slowest) > 0 &&
		          game::full_stats(game::requirement_stats{.strength = past_cap - gear_str},
		                           game::requirement_stats{.strength = gear_str}, {})
		                  .strength == past_cap,
		      "requirements: full STR = base + gear + status (104 swings full where base 100 does not), uncapped");

		// 5. THE SWING: +slowest% at half STR, linear to 0 at the requirement; a non-melee item never slows.
		check(game::swing_slow_pct(heavy_min, heavy, slowest) == slowest &&
		          game::swing_slow_pct(halfway_str, heavy, slowest) == halfway_pct &&
		          game::swing_slow_pct(heavy_str, heavy, slowest) == 0 &&
		          game::swing_slow_pct(heavy_min, game::item_requirements{.strength = heavy_str}, slowest) == 0,
		      "requirements: the swing is +50% at half STR, +25% halfway, full at the requirement, never for a non-melee");

		// 6. THE WIND-UP: total S x (1 + k), the impact moved by the whole extra, the follow-through unchanged.
		constexpr double swing_ms = 600.0;
		constexpr double slow_total_ms = 900.0;
		const game::swing_timing full_swing = game::wind_up_timing(swing_ms, game::attack_impact_fraction, 0);
		const game::swing_timing half_str = game::wind_up_timing(swing_ms, game::attack_impact_fraction, slowest);
		check(full_swing.total == swing_ms && full_swing.impact == game::attack_impact_fraction * swing_ms &&
		          half_str.total == slow_total_ms &&
		          half_str.impact - full_swing.impact == half_str.total - full_swing.total &&
		          half_str.total - half_str.impact == full_swing.total - full_swing.impact,
		      std::format("requirements: at half STR the swing is {} ms (+50%) and the impact {} ms, moved by the whole "
		                  "extra",
		                  half_str.total, half_str.impact));

		// 7. THE WIRE: the items row appends the five u8, action_notice the u16 value.
		net::item_catalog_cache catalog;
		net::item_cache_row row;
		row.id = 1;
		row.required_level = item_level;
		row.required_str = heavy_str;
		row.required_dex = armor_str;
		row.required_spi = light_str;
		row.required_agi = net::character_stat_base;
		catalog.items.push_back(row);
		const std::vector<net::item_cache_row> parsed = net::parse_items_blob(net::serialize_items_blob(catalog)).items;
		net::action_notice notice;
		notice.code = static_cast<std::uint16_t>(net::notice_code::equip_requires_str);
		notice.subject_item_id = 1;
		notice.required_value = heavy_min;
		const std::optional<net::action_notice> notice_back = net::action_notice::deserialize(notice.serialize());
		check(parsed.size() == 1 && parsed[0].required_level == item_level && parsed[0].required_str == heavy_str &&
		          parsed[0].required_dex == armor_str && parsed[0].required_spi == light_str &&
		          parsed[0].required_agi == net::character_stat_base && notice_back.has_value() &&
		          notice_back->required_value == heavy_min && notice_back->subject_item_id == 1 &&
		          static_cast<int>(net::notice_code::equip_requires_level) == 60 &&
		          static_cast<int>(net::notice_code::item_unequipped_requirements) == 65,
		      "requirements wire: the items row carries the five requirements; action_notice appends the value");

		// 8. ONE ADAPTER AND ONE NOTICE MAP for both sides: a cache row reads as the same rule as a definition.
		net::item_cache_row sword_row;
		sword_row.item_type = static_cast<std::uint16_t>(game::item_type::weapon);
		sword_row.damage_max = 1;
		sword_row.required_str = heavy_str;
		const game::item_requirements from_row = game::requirements_of(sword_row);
		check(from_row.melee && from_row.strength == heavy_str &&
		          game::equip_notice_of(game::requirement_kind::level) == net::notice_code::equip_requires_level &&
		          game::equip_notice_of(game::requirement_kind::strength) == net::notice_code::equip_requires_str &&
		          game::equip_notice_of(game::requirement_kind::agility) == net::notice_code::equip_requires_agi &&
		          game::equip_notice_of(game::requirement_kind::none) == net::notice_code::none,
		      "requirements: an items cache row adapts to the same melee rule, and each kind maps to its notice");

		// 9. ROUND 2 STATS: VIT / INT / MAG are hard, checked in the canonical order, each with its own notice.
		constexpr int vit_need = 30;
		constexpr int int_need = 60;
		constexpr int mag_need = 40;
		const game::item_requirements mage{.vitality = vit_need, .intelligence = int_need, .magic = mag_need};
		const game::requirement_check vit_miss = game::check_requirements({}, mage);
		const game::requirement_check int_miss =
			game::check_requirements(game::requirement_stats{.vitality = vit_need}, mage);
		const game::requirement_check mag_miss =
			game::check_requirements(game::requirement_stats{.vitality = vit_need, .intelligence = int_need}, mage);
		check(vit_miss.unmet == game::requirement_kind::vitality && vit_miss.required == vit_need &&
		          int_miss.unmet == game::requirement_kind::intelligence && int_miss.required == int_need &&
		          mag_miss.unmet == game::requirement_kind::magic && mag_miss.required == mag_need &&
		          game::check_requirements(game::requirement_stats{.vitality = vit_need, .intelligence = int_need,
		                                                           .magic = mag_need},
		                                   mage)
		              .met() &&
		          game::equip_notice_of(game::requirement_kind::vitality) == net::notice_code::equip_requires_vit &&
		          game::equip_notice_of(game::requirement_kind::intelligence) == net::notice_code::equip_requires_int &&
		          game::equip_notice_of(game::requirement_kind::magic) == net::notice_code::equip_requires_mag &&
		          static_cast<int>(net::notice_code::equip_requires_vit) == 66 &&
		          static_cast<int>(net::notice_code::equip_requires_mag) == 68,
		      "requirements: VIT, INT and MAG are hard in the order STR, VIT, DEX, INT, MAG, SPI, AGI, with notices 66-68");

		// 10. 10 IS THE MINIMUM: a requirement of exactly 10 never applies (and 11 does); a melee STR 10 has no gate.
		constexpr int base_stat = net::character_stat_base;
		const game::item_requirements ten{.strength = base_stat, .dexterity = base_stat, .spirit = base_stat,
		                                  .agility = base_stat};
		const game::item_requirements eleven{.dexterity = base_stat + 1};
		check(!game::stat_requirement_applies(base_stat) && game::stat_requirement_applies(base_stat + 1) &&
		          game::check_requirements({}, ten).met() &&
		          game::check_requirements({}, eleven).unmet == game::requirement_kind::dexterity &&
		          game::melee_equip_min_strength(base_stat) == 0,
		      "requirements: a requirement of exactly 10 never applies; 11 does");

		// 11. A MAGIC WAND (sub-type wand, right hand) is never melee: STR 14 is a hard gate and it never slows the swing;
		// a battle staff (wand worn two-handed) stays a full-swing melee weapon.
		constexpr int wand_str = 14;
		net::item_cache_row wand_row;
		wand_row.item_type = static_cast<std::uint16_t>(game::item_type::weapon);
		wand_row.item_sub_type = static_cast<std::uint16_t>(game::item_sub_type::wand);
		wand_row.equip_position = static_cast<std::uint16_t>(game::equip_position::right_hand);
		wand_row.damage_max = 1;
		wand_row.required_str = wand_str;
		net::item_cache_row staff_row = wand_row;
		staff_row.equip_position = static_cast<std::uint16_t>(game::equip_position::two_hand);
		const game::item_requirements wand = game::requirements_of(wand_row);
		const game::item_requirements staff = game::requirements_of(staff_row);
		const game::requirement_check wand_short =
			game::check_requirements(game::requirement_stats{.strength = wand_str - 1}, wand);
		check(game::is_magic_wand(static_cast<int>(game::item_sub_type::wand),
		                          static_cast<int>(game::equip_position::right_hand)) &&
		          !game::is_magic_wand(static_cast<int>(game::item_sub_type::wand),
		                               static_cast<int>(game::equip_position::two_hand)) &&
		          !wand.melee && staff.melee && wand_short.unmet == game::requirement_kind::strength &&
		          wand_short.required == wand_str &&
		          game::check_requirements(game::requirement_stats{.strength = wand_str}, wand).met() &&
		          game::swing_slow_pct(wand_str - 1, wand, slowest) == 0,
		      "requirements: a magic wand's STR 14 is a hard gate (quoting 14) and never slows; a battle staff is melee");
		return check.ok();
	}

	bool world_runtime::self_test_item_requirements(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 4;
		constexpr std::uint32_t player_id = 0x7F000775;
		constexpr std::int64_t player_character = 9775;
		constexpr int sword_item_id = self_test_ids::item_requirements_sword_item_id;
		constexpr int armor_item_id = self_test_ids::item_requirements_armor_item_id;
		constexpr int bow_item_id = self_test_ids::item_requirements_bow_item_id;
		constexpr std::uint64_t sword_row_id = 0x7751;
		constexpr std::uint64_t armor_row_id = 0x7752;
		constexpr int heavy_str = 104;
		constexpr int heavy_min = 52;
		constexpr int armor_str = 50;
		constexpr int sword_damage = 5;
		constexpr int bow_damage = 100; // large, so a percent bonus rounds cleanly

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "item requirements: the catalogs load and a map has clear ground");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		const game::tile_coord centre = field->centre;

		item_definition sword;
		sword.id = sword_item_id;
		sword.item_name = "self_test_heavy_sword";
		sword.item_type = static_cast<int>(game::item_type::weapon);
		sword.item_sub_type = static_cast<int>(game::item_sub_type::long_sword);
		sword.equip_position = static_cast<int>(game::equip_position::right_hand);
		sword.is_equippable = true;
		sword.damage_min = sword_damage;
		sword.damage_max = sword_damage;
		sword.required_str = heavy_str;
		rig.items.self_test_define(sword);
		item_definition armor;
		armor.id = armor_item_id;
		armor.item_name = "self_test_heavy_armor";
		armor.item_type = static_cast<int>(game::item_type::armor);
		armor.equip_position = static_cast<int>(game::equip_position::body);
		armor.is_equippable = true;
		armor.required_str = armor_str;
		rig.items.self_test_define(armor);
		item_definition bow;
		bow.id = bow_item_id;
		bow.item_name = "self_test_agile_bow";
		bow.item_type = static_cast<int>(game::item_type::weapon);
		bow.damage_min = bow_damage;
		bow.damage_max = bow_damage;
		rig.items.self_test_define(bow);

		world_runtime& sim = *rig.sim;
		sim.m_clients.reserve(1);
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, field->identity, centre.x, centre.y);
		const auto hold = [&player](std::uint64_t row_id, int item_id)
		{
			net::inventory_item item;
			item.id = row_id;
			item.item_id = static_cast<std::uint32_t>(item_id);
			item.quantity = 1;
			item.location = location_inventory;
			player.inventory.push_back(item);
		};
		hold(sword_row_id, sword_item_id);
		hold(armor_row_id, armor_item_id);
		const auto worn = [&player](std::uint64_t row_id)
		{
			const auto row = std::ranges::find(player.inventory, row_id, &net::inventory_item::id);
			return row != player.inventory.end() && row->location == location_equipped;
		};
		const auto bagged = [&player](std::uint64_t row_id)
		{
			const auto row = std::ranges::find(player.inventory, row_id, &net::inventory_item::id);
			return row != player.inventory.end() && row->location == location_inventory;
		};
		const auto mark_now = [&player]()
		{
			player.conn.close_batch();
			return player.conn.queued_bytes().size();
		};
		const auto notice_since = [&player](std::size_t from, net::notice_code code) -> std::optional<net::action_notice>
		{
			player.conn.close_batch();
			for (const net::message& sent : self_test_queued_messages(player, from))
			{
				const std::optional<net::action_notice> notice = net::action_notice::deserialize(sent);
				if (notice.has_value() && notice->code == static_cast<std::uint16_t>(code))
				{
					return notice;
				}
			}
			return std::nullopt;
		};
		const auto set_strength = [&sim, &player](int strength)
		{
			player.stats.strength = strength;
			invalidate_combat_profile(player);
			sim.settle_worn_requirements();
		};

		// 1. A HARD REQUIREMENT REFUSES: armour needing 50 STR at 49, with the item and the value quoted.
		set_strength(armor_str - 1);
		std::size_t from = mark_now();
		sim.handle_equip(player, net::equip_request{.row_id = armor_row_id});
		const std::optional<net::action_notice> armor_refused = notice_since(from, net::notice_code::equip_requires_str);
		check(bagged(armor_row_id) && armor_refused.has_value() && armor_refused->subject_item_id == armor_item_id &&
		          armor_refused->required_value == armor_str,
		      "item requirements: armour needing 50 STR is refused at 49 with equip_requires_str, the item and 50");

		// 2. THE MELEE GATE: refused one below half, worn at half.
		set_strength(heavy_min - 1);
		from = mark_now();
		sim.handle_equip(player, net::equip_request{.row_id = sword_row_id});
		const std::optional<net::action_notice> sword_refused = notice_since(from, net::notice_code::equip_requires_str);
		check(bagged(sword_row_id) && sword_refused.has_value() && sword_refused->required_value == heavy_min,
		      "item requirements: a 104-STR sword is refused at 51 STR, quoting 52");
		set_strength(heavy_min);
		sim.handle_equip(player, net::equip_request{.row_id = sword_row_id});
		check(worn(sword_row_id), "item requirements: the 104-STR sword is worn at 52 STR (half)");

		// 3. THE SWING AT HALF STR: +50% in all, the impact moved by the whole extra.
		const int slow_pct = sim.swing_slow_pct_of(player);
		const double full_seconds = sim.player_swing_seconds(no_swing_slow_pct);
		const double slow_seconds = sim.player_swing_seconds(slow_pct);
		const double full_floor = sim.player_swing_floor_seconds(1.0, no_swing_slow_pct);
		const double slow_floor = sim.player_swing_floor_seconds(1.0, slow_pct);
		const double full_impact = sim.player_impact_delay_seconds(1.0, full_floor, no_swing_slow_pct);
		const double slow_impact = sim.player_impact_delay_seconds(1.0, slow_floor, slow_pct);
		constexpr double half_again = 1.5;
		constexpr double tolerance = 1e-9;
		check(slow_pct == sim.m_combat.full_swing_slowest_pct &&
		          sim.m_combat.full_swing_slowest_pct == game::full_swing_slowest_pct_default &&
		          std::abs(slow_seconds - full_seconds * half_again) < tolerance &&
		          std::abs((slow_floor - full_floor) - (slow_seconds - full_seconds)) < tolerance &&
		          std::abs((slow_impact - full_impact) - (slow_seconds - full_seconds)) < tolerance &&
		          slow_impact < slow_floor,
		      std::format("item requirements: at half STR the swing is {:.3f}s (+50%), its floor {:.3f}s and the impact "
		                  "{:.3f}s, moved by the whole extra",
		                  slow_seconds, slow_floor, slow_impact));
		player.stats.strength = heavy_str;
		check(sim.swing_slow_pct_of(player) == no_swing_slow_pct, "item requirements: at 104 STR the swing is full");

		// 4. AUTO-UNEQUIP: STR falls below half - the sword goes to the bag with its event.
		set_strength(heavy_min);
		from = mark_now();
		set_strength(heavy_min - 1);
		const std::optional<net::action_notice> shed = notice_since(from, net::notice_code::item_unequipped_requirements);
		check(bagged(sword_row_id) && shed.has_value() && shed->subject_item_id == sword_item_id &&
		          !player.requirements_stale,
		      "item requirements: STR falling under half takes the sword to the bag with item_unequipped_requirements");

		// 5. THE BAG FULL: worn rows count, so a bag over its limit has no room - the sword drops at the feet.
		set_strength(heavy_min);
		sim.handle_equip(player, net::equip_request{.row_id = sword_row_id});
		const int kept_limit = sim.m_ground.inventory_max;
		sim.m_ground.inventory_max = 0;
		from = mark_now();
		set_strength(heavy_min - 1);
		sim.m_ground.inventory_max = kept_limit;
		const bool on_ground = std::ranges::any_of(sim.m_ground_items,
			[&player](const ground_item& item)
			{
				return item.item_id == sword_item_id && item.map_id == player.map_id &&
				       item.x == player.entity.tile_x() && item.y == player.entity.tile_y();
			});
		check(sim.find_inventory_item(player, sword_row_id) == player.inventory.end() && on_ground &&
		          notice_since(from, net::notice_code::item_unequipped_requirements).has_value(),
		      "item requirements: with the bag over its limit the unqualified sword drops at the player's feet");

		// 6. AGI SCALES A SHOT: +agi_damage_bonus_max (0.5) at the AGI cap, nothing at the base.
		constexpr double unscaled = 1.0;
		constexpr int adjacent = 1;
		constexpr double seeded_agi_bonus = 0.5;
		const int at_base = sim.roll_shot_damage(bow, nullptr, adjacent, 0, net::character_stat_base, unscaled);
		const int at_cap = sim.roll_shot_damage(bow, nullptr, adjacent, 0, sim.m_combat.stat_cap_per, unscaled);
		check(sim.m_combat.agi_damage_bonus_max == seeded_agi_bonus &&
		          at_cap == static_cast<int>(std::lround(at_base * (1.0 + seeded_agi_bonus))) && at_base > 0,
		      std::format("item requirements: a shot at the AGI cap deals {} where the base deals {} (+50%)", at_cap,
		                  at_base));

		// 7. HB-0840 G.6: dice sides raise a shot's max by sides x the bow's damage_dice; the min stays
		constexpr int fixed_damage = 10;
		constexpr int bow_dice = 3;
		constexpr int added_sides = 2;
		constexpr int shots = 200; // a roll past the floor is all but certain: (1/7)^200 misses
		item_definition dice_bow = bow;
		dice_bow.damage_min = fixed_damage;
		dice_bow.damage_max = fixed_damage;
		dice_bow.damage_dice = bow_dice;
		item_definition top_bow = dice_bow;
		top_bow.damage_min = fixed_damage + added_sides * bow_dice;
		top_bow.damage_max = top_bow.damage_min;
		constexpr int base_agility = net::character_stat_base;
		const int floor_shot = sim.roll_shot_damage(dice_bow, nullptr, adjacent, 0, base_agility, unscaled, 0, 0);
		const int top_shot = sim.roll_shot_damage(top_bow, nullptr, adjacent, 0, base_agility, unscaled);
		bool within = true;
		bool rose = false;
		for (int shot = 0; shot < shots; ++shot)
		{
			const int dealt =
				sim.roll_shot_damage(dice_bow, nullptr, adjacent, 0, base_agility, unscaled, 0, added_sides);
			within = within && dealt >= floor_shot && dealt <= top_shot;
			rose = rose || dealt > floor_shot;
		}
		check(within && rose && top_shot > floor_shot,
		      std::format("item requirements (G.6): a 3-die bow with 2 added sides shoots {}..{}", floor_shot,
		                  top_shot));
		const game::affix_damage_range one_die = game::affixed_damage_range(fixed_damage, fixed_damage, 0, added_sides);
		const game::affix_damage_range three_dice =
			game::affixed_damage_range(fixed_damage, fixed_damage, 0, added_sides, bow_dice);
		check(one_die.min == fixed_damage && one_die.max == fixed_damage + added_sides &&
		          three_dice.min == fixed_damage && three_dice.max == fixed_damage + added_sides * bow_dice &&
		          game::affixed_damage_range(fixed_damage, fixed_damage, 0).max == fixed_damage,
		      "item requirements (G.6): dice sides add sides x damage_dice to the max only, one die when unset");
		return check.ok();
	}

} // namespace hb::server

#endif // DEF_CLAUDE_TESTING
