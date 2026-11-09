#include "world_runtime.h"
#include "world_runtime_self_test_ids.h"

#include "persistence_character.h"
#include "persistence_player.h"

#include "shared/db/connection.h"
#include "shared/game/affix.h"
#include "shared/game/entity_action.h"
#include "shared/game/item_requirements.h"
#include "shared/game/shop.h"
#include "shared/game/spell.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

// HB-0840 item affixes along their live paths (item_affixes_contracts.md E.7, E.8, D11, the carriers and the wire):
// Agile's haste, Poisonous on a landed blow and its tick band, the copy's price, drop / pickup and sell / buy-back
// keeping the roll, and every new wire field round-tripping. Debug builds only. Declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	namespace
	{
		namespace net = hb::shared::net;
		namespace game = hb::shared::game;

		// E.7: the shared haste rule and the floor, pure.
		void check_agile_rule(hb::shared::util::self_test_checks& check)
		{
			constexpr int swing_ms = 600;
			constexpr int floor_ms = 300;
			constexpr int ten_percent = 10;
			constexpr int sixty_percent = 60;
			constexpr int hasted_at_ten = 540;
			check(game::hasted_swing_ms(swing_ms, ten_percent, floor_ms) == hasted_at_ten &&
			          game::hasted_swing_ms(swing_ms, sixty_percent, floor_ms) == floor_ms &&
			          game::hasted_swing_ms(swing_ms, 0, floor_ms) == swing_ms,
			      "agile: a 600 ms swing at 10% haste is 540 ms; at 60% it stops at the 300 ms floor; none is 600");
		}

		// W.1-W.6: every field HB-0840 put on the wire reads back.
		void check_affix_wire(hb::shared::util::self_test_checks& check)
		{
			constexpr std::uint16_t wire_affix_id = 9;
			constexpr std::int32_t wire_unit_value = 77;
			const net::item_affix_block block{.affix_id = wire_affix_id};
			constexpr std::size_t pre_affix_row = 31;
			constexpr std::size_t affixed_row = 41; // F.4: + u16 affix_id + i32 unit_value; HB-0898: + u32 uiid
			check(net::item_affix_block_wire_size == sizeof(std::uint16_t) &&
			          net::inventory_item_pre_affix_wire_size == pre_affix_row &&
			          net::inventory_item_wire_size == affixed_row,
			      "affix wire: the affix block is a u16 affix_id and an inventory row is 41 bytes");

			net::inventory_update update;
			net::inventory_item row;
			row.id = 1;
			row.affix = block;
			row.unit_value = wire_unit_value;
			update.items.push_back(row);
			const std::optional<net::inventory_update> update_back = net::inventory_update::deserialize(update.serialize());
			check(update_back.has_value() && update_back->items.size() == 1 && update_back->items[0].affix == block &&
			          update_back->items[0].unit_value == wire_unit_value,
			      "affix wire: an inventory row carries its affix block and unit value");

			net::shop_state state;
			state.sold.push_back(net::shop_sold_row{.buyback_id = 2, .item_id = 3, .quantity = 1, .sale_value = 4,
			                                        .affix = block});
			const std::optional<net::shop_state> state_back = net::shop_state::deserialize(state.serialize());
			check(state_back.has_value() && state_back->sold.size() == 1 && state_back->sold[0].affix == block,
			      "affix wire: a buy-back row carries the sold copy's affix block");

			net::ground_item_appeared appeared;
			appeared.ground_instance_id = 5;
			appeared.affix_id = wire_affix_id;
			const std::optional<net::ground_item_appeared> appeared_back =
				net::ground_item_appeared::deserialize(appeared.serialize());
			check(appeared_back.has_value() && appeared_back->affix_id == wire_affix_id,
			      "affix wire: ground_item_appeared carries the copy's affix id");

			net::chat_value_options options;
			options.status = net::chat_value_status::ok;
			options.entries.push_back(net::chat_value_entry{.item_id = 6, .quantity = 1, .affix_id = wire_affix_id});
			const std::optional<net::chat_value_options> options_back =
				net::chat_value_options::deserialize(options.serialize());
			check(options_back.has_value() && options_back->entries == options.entries,
			      "affix wire: a held-item entry carries its affix id");

			constexpr std::uint16_t ancient_attribute = 2;
			constexpr std::uint8_t ancient_version = 3;
			net::affix_attribute_cache_row attribute;
			attribute.id = ancient_attribute;
			attribute.internal_name = "ancient";
			attribute.affix_kind = static_cast<std::uint8_t>(game::affix_kind::prefix);
			attribute.item_classes = static_cast<std::uint8_t>(game::affix_item_class::weapon);
			attribute.color_id = 26;
			net::affix_cache_row cached;
			cached.id = wire_affix_id;
			cached.internal_name = "ancient_v3";
			cached.attribute_id = ancient_attribute;
			cached.version = ancient_version;
			cached.effect_ids = {101, 102, 0, 0};
			const net::affix_catalog_cache affix_catalog{.attributes = {attribute}, .affixes = {cached}};
			const std::vector<std::uint8_t> blob = net::serialize_affixes_blob(affix_catalog);
			std::vector<std::uint8_t> truncated = blob;
			truncated.pop_back();
			// #2: u16 count + attributes {u16 id, string, u8 kind, u8 classes, u16 colour}, then u16 count + affixes
			// {u16 id, string, u16 attribute, u8 version, 4 x u16 effects}; a string is a u16 length + bytes
			constexpr std::size_t count_bytes = sizeof(std::uint16_t);
			constexpr std::size_t string_length_bytes = sizeof(std::uint16_t);
			constexpr std::size_t attribute_fixed_bytes = sizeof(std::uint16_t) + string_length_bytes +
			                                              2 * sizeof(std::uint8_t) + sizeof(std::uint16_t);
			// HB-0843 appended the u16 unique_group_id to each affix
			constexpr std::size_t affix_fixed_bytes = sizeof(std::uint16_t) + string_length_bytes + sizeof(std::uint16_t) +
			                                          sizeof(std::uint8_t) +
			                                          game::affix_effect_slot_count * sizeof(std::uint16_t) +
			                                          sizeof(std::uint16_t);
			const net::affix_catalog_cache parsed = net::parse_affixes_blob(blob);
			const net::affix_catalog_cache short_parsed = net::parse_affixes_blob(truncated);
			check(parsed == affix_catalog &&
			          blob.size() == 2 * count_bytes + attribute_fixed_bytes + attribute.internal_name.size() +
			                             affix_fixed_bytes + cached.internal_name.size() &&
			          short_parsed.attributes.empty() && short_parsed.affixes.empty(),
			      "affix wire: the affixes cache blob round-trips the attribute rows, then each affix's attribute, "
			      "version and four effect ids, and a short one parses as no rows");

			// F.9 / W.6: the item-effect cache row carries what a poison tooltip quotes (26 bytes a row since HB-0857)
			constexpr std::uint16_t chance_ticks = 1300; // proc_chance 0.1300
			constexpr std::int32_t lifetime = 7;
			constexpr std::uint16_t status_id = 6;
			constexpr std::size_t effect_count_bytes = sizeof(std::uint16_t);
			constexpr std::size_t effect_row_bytes = net::item_effect_cache_row_bytes;
			constexpr std::size_t empty_list_bytes = sizeof(std::uint16_t);
			net::item_catalog_cache catalog;
			catalog.effects.push_back(net::item_effect_cache_row{
				.id = 101, .kind = static_cast<std::uint8_t>(game::item_effect::poison_on_hit),
				.trigger = static_cast<std::uint8_t>(game::effect_trigger::on_attack), .value_min = 1, .value_max = 3,
				.proc_chance = chance_ticks, .lifetime_seconds = lifetime, .status_effect_id = status_id});
			const std::vector<std::uint8_t> items_blob = net::serialize_items_blob(catalog);
			const net::item_catalog_cache items_back = net::parse_items_blob(items_blob);
			// the empty items, sets and unique groups (HB-0843) lists
			check(items_blob.size() == effect_count_bytes + effect_row_bytes + 3 * empty_list_bytes &&
			          items_back.effects.size() == 1 && items_back.effects[0].proc_chance == chance_ticks &&
			          items_back.effects[0].lifetime_seconds == lifetime &&
			          items_back.effects[0].status_effect_id == status_id,
			      "affix wire: an item-effect cache row (28 bytes since HB-0843) carries proc_chance, lifetime_seconds "
			      "and status_effect_id");

			// G.6: the item cache row carries damage_dice, the last byte of its row
			constexpr std::uint8_t three_dice = 3;
			net::item_catalog_cache with_item;
			with_item.items.push_back(net::item_cache_row{});
			with_item.items[0].damage_dice = three_dice;
			const std::vector<std::uint8_t> dice_blob = net::serialize_items_blob(with_item);
			const net::item_catalog_cache dice_back = net::parse_items_blob(dice_blob);
			check(dice_back.items.size() == 1 && dice_back.items[0].damage_dice == three_dice &&
			          net::item_cache_row{}.damage_dice == game::single_damage_die,
			      "affix wire: the item cache row round-trips damage_dice, 1 when none is authored");
		}
	} // namespace

	bool world_runtime::self_test_affix_paths(hb::shared::db::database& world, map_service& maps)
	{
		hb::shared::util::self_test_checks check;
		check_agile_rule(check);
		check_affix_wire(check);

		// #6: a /reload whose affix id now names another attribute is refused; a new id, or the same attribute
		// at a new version, is not
		constexpr int reload_reused_id = 60870;
		constexpr int reload_new_id = 60871;
		constexpr int reload_sharp_attribute = 1;
		constexpr int reload_evasion_attribute = 8;
		constexpr int reload_raised_version = 2;
		affix_definition reload_was_sharp;
		reload_was_sharp.id = reload_reused_id;
		reload_was_sharp.internal_name = "hb0840_reused_v1";
		reload_was_sharp.attribute_id = reload_sharp_attribute;
		reload_was_sharp.version = game::affix_version_first;
		item_service reload_serving;
		reload_serving.self_test_define_affix(reload_was_sharp);
		item_service reload_same;
		affix_definition reload_raised = reload_was_sharp;
		reload_raised.version = reload_raised_version;
		reload_same.self_test_define_affix(reload_raised);
		affix_definition reload_added = reload_was_sharp;
		reload_added.id = reload_new_id;
		reload_added.attribute_id = reload_evasion_attribute;
		reload_same.self_test_define_affix(reload_added);
		item_service reload_moved;
		affix_definition reload_now_evasion = reload_was_sharp;
		reload_now_evasion.attribute_id = reload_evasion_attribute;
		reload_moved.self_test_define_affix(reload_now_evasion);
		// a faulted affix still holds its copies, so a later reload may not repoint it either
		item_service reload_faulted;
		reload_faulted.self_test_define_affix(reload_was_sharp);
		reload_faulted.self_test_fault_affix(reload_reused_id);
		check(affix_attribute_moved_fault(reload_same, reload_serving).empty() &&
		          !affix_attribute_moved_fault(reload_moved, reload_serving).empty() &&
		          !affix_attribute_moved_fault(reload_moved, reload_faulted).empty() &&
		          reload_faulted.affix_of(reload_reused_id) == nullptr,
		      "affix reload (#6): an affix id that now names another attribute refuses the reload, a faulted one "
		      "too; a new id, or a new version of the same attribute, passes");

		constexpr int field_half = 4;
		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const status_effect_definition* poison = rig.spells.status_of_name("poison");
		check(rig.loaded && field.has_value() && poison != nullptr,
		      "affix paths: the catalogs load, a map has clear ground and the seeded poison status exists");
		if (!rig.loaded || !field.has_value() || poison == nullptr)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;

		// --- E.7 Agile on the world: haste first, then the STR slow stretches the hasted swing ---
		constexpr int swing_ms = 600;
		constexpr int floor_ms = 300;
		constexpr int haste_pct = 10;
		constexpr int slow_pct = 50;
		constexpr double seconds_tolerance = 1e-9;
		constexpr double ms_per_second = 1000.0;
		constexpr double unslowed = 1.0; // no slowing status
		sim.m_combat.attack_swing_ms = swing_ms;
		sim.m_combat.attack_swing_floor_ms = floor_ms;
		const double hasted_then_slowed =
			game::wind_up_timing(game::hasted_swing_ms(swing_ms, haste_pct, floor_ms) / ms_per_second,
			                     game::attack_impact_fraction, slow_pct)
				.total;
		check(sim.hasted_swing_ms(haste_pct) == game::hasted_swing_ms(swing_ms, haste_pct, floor_ms) &&
		          std::abs(sim.player_swing_seconds(slow_pct, haste_pct) - hasted_then_slowed) < seconds_tolerance &&
		          sim.player_swing_seconds(slow_pct, haste_pct) < sim.player_swing_seconds(slow_pct) &&
		          sim.player_swing_floor_seconds(unslowed, slow_pct, haste_pct) <
		              sim.player_swing_floor_seconds(unslowed, slow_pct),
		      "agile: the world hastes the full swing first, then the STR slow stretches it; the swing floor shortens "
		      "with it");

		// --- the test catalog: a weapon and one affix of each kind these paths read ---
		constexpr int blade_id = self_test_ids::affix_paths_blade_id;
		constexpr int blade_value = 100;
		constexpr int blade_durability = 100;
		constexpr int sharp_id = 60850;
		constexpr int sharp_multiplier_pct = 150;
		constexpr int sharp_flat = 10;
		constexpr int sharp_copy_value = blade_value * sharp_multiplier_pct / game::percent_whole + sharp_flat;
		constexpr int sharp_value = 3;
		affix_definition sharp;
		sharp.id = sharp_id;
		sharp.internal_name = "hb0840_paths_sharp";
		sharp.affix_kind = static_cast<int>(game::affix_kind::prefix);
		sharp.item_classes = static_cast<int>(game::affix_item_class::weapon);
		sharp.price_flat = sharp_flat;
		sharp.price_multiplier_pct = sharp_multiplier_pct;
		// F.9: each test affix acts through its own effect row
		const auto own_effect = [&rig](int effect_id, game::item_effect kind, int low, int high)
		{
			effect_definition effect;
			effect.id = effect_id;
			effect.kind = static_cast<int>(kind);
			effect.trigger = static_cast<int>(game::affix_trigger_of(kind));
			effect.value_min = low;
			effect.value_max = high;
			rig.items.self_test_define_effect(effect);
			return effect_id;
		};
		constexpr int sharp_effect_id = self_test_ids::affix_paths_sharp_effect_id;
		sharp.effect_ids[0] = own_effect(sharp_effect_id, game::item_effect::weapon_damage_bonus, sharp_value, sharp_value);
		rig.items.self_test_define_affix(sharp);
		item_definition blade;
		blade.id = blade_id;
		blade.item_name = "hb0840_paths_blade";
		blade.item_type = static_cast<int>(game::item_type::weapon);
		blade.max_stack = 1;
		blade.value = blade_value;
		blade.max_durability = blade_durability;
		rig.items.self_test_define(blade);
		const game::item_affix_roll sharp_roll{.affix_id = sharp_id};

		// --- D11 prices: the copy's own value prices the sale and the repair; unit_value is that value after tax ---
		constexpr int tax_percent = 10;
		sim.m_city_tax_percent = tax_percent;
		const item_affix_copy copy = sim.affix_copy_of(blade, sharp_roll);
		check(sim.copy_value(blade, sharp_id) == sharp_copy_value && sim.copy_value(blade, 0) == blade_value &&
		          sim.taxed_copy_value(blade, sharp_id) == game::after_city_tax(sharp_copy_value, tax_percent) &&
		          copy.unit_value == sim.taxed_copy_value(blade, sharp_id) && copy.block.affix_id == sharp_id,
		      "affix prices: a copy is worth value x multiplier + flat; unit_value is that after tax; a plain copy is "
		      "the type's value");

		constexpr std::uint32_t player_object = 0x7F000140;
		constexpr std::int64_t player_character = 9140;
		constexpr std::uint32_t victim_object = 0x7F000141;
		constexpr std::int64_t victim_character = 9141;
		constexpr std::uint32_t keeper_guid = 0x7F000142;
		constexpr int sell_shop_id = self_test_ids::affix_paths_blade_id;
		constexpr std::size_t sessions = 2;
		sim.m_clients.reserve(sessions);
		const game::tile_coord centre = field->centre;
		client_session& player =
			sim.self_test_enter_player(player_object, player_character, field->identity, centre.x, centre.y);
		client_session& victim =
			sim.self_test_enter_player(victim_object, victim_character, field->identity, centre.x + 1, centre.y);
		player.entity.set_faction(game::faction::aresden); // a citizen: no traveler halving (HB-0588)

		shop_definition shop;
		shop.id = sell_shop_id;
		shop.internal_name = "hb0840_paths_shop";
		shop.can_sell = true;
		shop.can_repair = true;
		shop.buy_rate_per_mille = static_cast<std::int32_t>(game::shop_per_mille_unit);
		rig.shops.self_test_add_listing(shop, {});
		net::inventory_item affixed_row;
		affixed_row.item_id = static_cast<std::uint32_t>(blade_id);
		affixed_row.affix = copy.block;
		affixed_row.current_durability = static_cast<std::uint16_t>(blade_durability);
		affixed_row.max_durability = static_cast<std::uint16_t>(blade_durability);
		net::inventory_item plain_row = affixed_row;
		plain_row.affix = {};
		const shop_definition* held_shop = rig.shops.shop_of(sell_shop_id);
		check(held_shop != nullptr &&
		          sim.sale_offer(player, affixed_row, blade, *held_shop).unit ==
		              game::shop_sale_unit_offer(sharp_copy_value, held_shop->buy_rate_per_mille, blade_durability,
		                                         blade_durability, false, tax_percent)
		                  .unit &&
		          sim.sale_offer(player, affixed_row, blade, *held_shop).unit >
		              sim.sale_offer(player, plain_row, blade, *held_shop).unit,
		      "affix prices: a shop offers the affixed copy's own value, above the plain copy's");

		// --- carriers: a granted copy keeps its roll through drop and pickup, then sell and buy-back ---
		std::vector<item_row_change> rows;
		const affix_grant placed{.affix = &rig.items.affixes().at(sharp_id)};
		const int granted = sim.give_affixed_item(player_character, blade_id, 1, false, placed, rows);
		const auto held_roll = [&player]() -> std::optional<game::item_affix_roll>
		{
			for (const net::inventory_item& owned : player.inventory)
			{
				if (static_cast<int>(owned.item_id) == blade_id && player.item_affixes.contains(owned.id))
				{
					return player.item_affixes.at(owned.id);
				}
			}
			return std::nullopt;
		};
		const std::optional<game::item_affix_roll> minted = held_roll();
		check(granted == 1 && rows.size() == 1 && minted.has_value() && minted->affix_id == sharp_id,
		      "affix carriers: a granted copy holds its roll");
		if (!minted.has_value() || rows.size() != 1)
		{
			return check.ok();
		}
		const auto blade_row_id = static_cast<std::uint64_t>(rows[0].row_id);
		sim.handle_drop(player, net::drop_item_request{.row_id = blade_row_id, .quantity = 1});
		const auto on_ground = std::ranges::find_if(sim.m_ground_items, [](const ground_item& lying)
		                                            { return lying.item_id == blade_id; });
		const bool dropped = on_ground != sim.m_ground_items.end() && on_ground->affix == minted &&
		                     !held_roll().has_value() && !player.item_affixes.contains(blade_row_id);
		sim.handle_pickup(player, net::pickup_request{});
		const std::optional<game::item_affix_roll> picked = held_roll();
		const auto picked_row = std::ranges::find_if(player.inventory, [](const net::inventory_item& owned)
		                                             { return static_cast<int>(owned.item_id) == blade_id; });
		check(dropped && picked == minted && picked_row != player.inventory.end() &&
		          picked_row->affix.affix_id == sharp_id,
		      "affix carriers: a dropped copy lies with its roll and a pickup brings the same roll back, resolved");
		if (picked_row == player.inventory.end())
		{
			return check.ok();
		}

		static_cast<void>(sim.add_npc(self_test_creature(keeper_guid, field->identity.id, centre.x, centre.y + 1), 0.0));
		player.talk_npc_guid = keeper_guid;
		player.shop_id = static_cast<std::uint32_t>(sell_shop_id);
		net::shop_sell_request sell;
		sell.npc_guid = keeper_guid;
		sell.row_id = picked_row->id;
		sell.quantity = 1;
		sim.handle_shop_sell(player, sell);
		sim.self_test_land_shop_sales(); // HB-0885: the sale landed, so its credit is spendable
		const bool sold =!held_roll().has_value() && !player.buyback_pool.empty() &&
		                  player.buyback_pool.back().affix == minted;
		net::shop_buyback_request back;
		back.npc_guid = keeper_guid;
		back.buyback_id = sold ? static_cast<std::uint64_t>(player.buyback_pool.back().id) : 0;
		sim.handle_shop_buyback(player, back);
		check(sold && held_roll() == minted,
		      "affix carriers: a sold copy's buy-back row keeps its roll and the buy-back returns it");

		// --- E.8 Poisonous: the chance, the tick band, the reapply policies ---
		constexpr int tick_min = 4;
		constexpr int tick_max = 6;
		constexpr int poison_seconds = 60;
		constexpr int certain_ticks = game::affix_roll_chance_scale; // proc_chance 1.0
		constexpr int never_ticks = 0;
		constexpr int victim_hp = 5000;
		constexpr int ticks_watched = 3; // G.5: 12 s ticks, so three and the shake's fourth end inside the 60 s
		constexpr double just_after = 0.001;
		const worn_poison sure{.status_effect_id = poison->id, .chance = certain_ticks, .seconds = poison_seconds,
		                       .tick_min = tick_min, .tick_max = tick_max};
		worn_poison never = sure;
		never.chance = never_ticks;
		sim.end_arrival_grace(victim);
		victim.max_hp = victim_hp; // apply_health_delta clamps to the maximum, so both are raised
		victim.current_hp = victim_hp;
		constexpr double poison_start = 1000.0; // any clock past the entry
		double at = poison_start;
		const auto poisoned = [&victim, poison]()
		{
			return std::ranges::find_if(victim.statuses, [poison](const active_status& live)
			                            { return live.status_effect_id == poison->id; });
		};
		sim.apply_weapon_poison(player, never, &victim, nullptr, at);
		const bool spared = poisoned() == victim.statuses.end();
		sim.apply_weapon_poison(player, sure, &victim, nullptr, at);
		const auto landed = poisoned();
		check(spared && landed != victim.statuses.end() && landed->magnitude == tick_max &&
		          landed->magnitude_min == tick_min,
		      "poisonous: proc_chance 0 never poisons; 1.0 always does, at tick max with the tick min carried");
		// G.5: a weapon poison ticks at the world's interval and shakes off at max(10, resistance - 10) percent
		const double tick_seconds = status_tick_seconds_of(sim.m_combat.weapon_poison_tick_ms);
		const int first_level = landed != victim.statuses.end() ? landed->magnitude : 0;
		const bool shake_set = landed != victim.statuses.end() &&
		                       landed->shake_pct == poison_shake_pct(sim.poison_resistance_of(&victim)) &&
		                       std::abs(landed->tick_interval - tick_seconds) < just_after;
		worn_poison stronger = sure;
		stronger.tick_max = tick_max + tick_max;
		sim.apply_weapon_poison(player, stronger, &victim, nullptr, at);
		const auto still = poisoned();
		check(shake_set && still != victim.statuses.end() && still->magnitude == first_level &&
		          std::ranges::count_if(victim.statuses, [poison](const active_status& live)
		                                { return live.status_effect_id == poison->id; }) == 1,
		      "poisonous (G.5): it ticks at combat.weapon_poison_tick_ms with the landing's shake chance, and an "
		      "already-poisoned target takes no new poison");
		constexpr int low_resistance = 0;
		constexpr int mid_resistance = 40;
		constexpr int mid_shake = 30;
		check(poison_shake_pct(low_resistance) == poison_shake_floor_pct && poison_shake_pct(mid_resistance) == mid_shake &&
		          sim.poison_resistance_of(nullptr) == 0,
		      "poisonous (G.5): the shake chance is max(10, resistance - 10); a creature resists nothing");
		const int resist_mastery = sim.mastery_for_gain(mastery_gain_type::poison);
		if (resist_mastery != no_mastery)
		{
			const std::vector<net::character_mastery_entry> held = victim.masteries;
			victim.masteries = {net::character_mastery_entry{.mastery_id = static_cast<std::uint8_t>(resist_mastery),
			                                                 .mastery = static_cast<std::uint8_t>(mid_resistance)}};
			const int read = sim.poison_resistance_of(&victim);
			victim.masteries = held;
			check(read == mid_resistance, "poisonous (G.5): a player's poison resistance is its Poison Resistance mastery");
		}
		bool ticks_in_band = landed != victim.statuses.end();
		if (ticks_in_band)
		{
			landed->shake_pct = 0; // the band is watched over many ticks, so no shake ends it early
		}
		for (int tick = 0; ticks_in_band && tick_seconds > 0.0 && tick < ticks_watched; ++tick)
		{
			const int before = victim.current_hp;
			at += tick_seconds + just_after;
			sim.tick_status_effects(at);
			const int taken = before - victim.current_hp;
			ticks_in_band = taken >= tick_min && taken <= tick_max;
		}
		check(ticks_in_band && tick_seconds > 0.0,
		      "poisonous: every tick takes between value_min and value_max, never below value_min");
		// G.5: a certain shake ends it after its next tick; lifetime NULL (0 s) never expires
		const auto shaken_off = poisoned();
		const bool still_poisoned = shaken_off != victim.statuses.end();
		if (still_poisoned)
		{
			shaken_off->shake_pct = game::percent_whole;
		}
		at += tick_seconds + just_after;
		sim.tick_status_effects(at);
		const bool shook = still_poisoned && poisoned() == victim.statuses.end();
		worn_poison lifelong = sure;
		lifelong.seconds = 0;
		sim.apply_weapon_poison(player, lifelong, &victim, nullptr, at);
		const auto forever = poisoned();
		check(shook && forever != victim.statuses.end() && forever->expires_at == status_indefinite_expiry,
		      "poisonous (G.5): a shake ends the poison after its tick, and a NULL lifetime never expires");
		if (forever != victim.statuses.end())
		{
			victim.statuses.erase(forever);
		}

		// each policy keeps the tick min of the magnitude it keeps
		constexpr int first_magnitude = 6;
		constexpr int first_min = 4;
		constexpr int stronger_magnitude = 9;
		constexpr int stronger_min = 7;
		constexpr int weaker_magnitude = 3;
		constexpr int weaker_min = 2;
		constexpr int duration_ms = 60000;
		const auto reapplied_min = [&sim, &victim, poison, at](game::reapply_policy policy, int magnitude, int minimum)
		{
			status_effect_definition rule = *poison;
			rule.reapply_policy = static_cast<int>(policy);
			rule.exclusive_group = 0;
			std::vector<active_status> list;
			static_cast<void>(sim.apply_status(carrier_of(victim), list, rule, first_magnitude, duration_ms,
			                                   rule.default_tick_ms, status_source{}, at, first_min));
			static_cast<void>(sim.apply_status(carrier_of(victim), list, rule, magnitude, duration_ms,
			                                   rule.default_tick_ms, status_source{}, at, minimum));
			return list.size() == 1 ? list.front().magnitude_min : -1;
		};
		check(reapplied_min(game::reapply_policy::overwrite, weaker_magnitude, weaker_min) == weaker_min &&
		          reapplied_min(game::reapply_policy::refresh, stronger_magnitude, stronger_min) == first_min &&
		          reapplied_min(game::reapply_policy::stack, stronger_magnitude, stronger_min) == first_min &&
		          reapplied_min(game::reapply_policy::refuse, stronger_magnitude, stronger_min) == first_min &&
		          reapplied_min(game::reapply_policy::strongest, stronger_magnitude, stronger_min) == stronger_min &&
		          reapplied_min(game::reapply_policy::strongest, weaker_magnitude, weaker_min) == first_min,
		      "poisonous: a reapply keeps the tick min of the magnitude it keeps - overwrite the arrival's, refresh / "
		      "stack / refuse the first, strongest the stronger");
		check(game::poison_duration_ms(game::poison_seconds_max) > 0 &&
		          game::poison_duration_ms(game::poison_seconds_max + 1) == std::numeric_limits<int>::max(),
		      "poisonous: the duration in ms is computed wide and held inside an int");

		// --- a swing whose wear breaks the weapon still poisons (PM ruling: it was made with the unbroken weapon) ---
		constexpr int venom_id = 60851;
		constexpr int venom_blade_id = self_test_ids::affix_paths_venom_blade_id;
		constexpr int bow_like_id = self_test_ids::affix_paths_bow_like_id;
		constexpr int bow_ammo = 1; // any ammo sub-type
		constexpr std::uint32_t target_guid = 0x7F000143;
		constexpr int target_hp = 100000;
		constexpr std::uint16_t last_durability = 1; // one more hit breaks it
		constexpr int one_tile = 1;
		affix_definition venom = sharp;
		venom.id = venom_id;
		venom.internal_name = "hb0840_paths_venom";
		venom.item_classes = game::affix_kind_classes(game::item_effect::poison_on_hit);
		// F.9: the poison row - status, lifetime_seconds the duration, value band the tick, proc_chance the chance
		constexpr int venom_effect_id = self_test_ids::affix_paths_venom_effect_id;
		effect_definition venom_effect;
		venom_effect.id = venom_effect_id;
		venom_effect.kind = static_cast<int>(game::item_effect::poison_on_hit);
		venom_effect.trigger = static_cast<int>(game::affix_trigger_of(game::item_effect::poison_on_hit));
		venom_effect.value_min = tick_min;
		venom_effect.value_max = tick_max;
		venom_effect.proc_chance = certain_ticks;
		venom_effect.status_effect_id = poison->id;
		venom_effect.lifetime_seconds = poison_seconds;
		rig.items.self_test_define_effect(venom_effect);
		venom.effect_ids[0] = venom_effect_id;
		rig.items.self_test_define_affix(venom);
		const worn_poison read_back = worn_poison_of(venom_effect);
		check(read_back.status_effect_id == poison->id && read_back.chance == certain_ticks &&
		          read_back.seconds == poison_seconds && read_back.tick_min == tick_min && read_back.tick_max == tick_max,
		      "poisonous: the hit path reads its effect row - status, proc_chance, lifetime_seconds, value band");
		item_definition venom_blade = blade;
		venom_blade.id = venom_blade_id;
		venom_blade.item_name = "hb0840_paths_venom_blade";
		venom_blade.equip_position = static_cast<int>(game::equip_position::right_hand);
		rig.items.self_test_define(venom_blade);
		std::vector<item_row_change> venom_rows;
		const affix_grant venom_grant{.affix = &rig.items.affixes().at(venom_id)};
		static_cast<void>(sim.give_affixed_item(player_character, venom_blade_id, 1, false, venom_grant, venom_rows));
		const std::uint64_t venom_row_id = venom_rows.empty() ? 0 : static_cast<std::uint64_t>(venom_rows[0].row_id);
		sim.handle_equip(player, net::equip_request{.row_id = venom_row_id});
		auto venom_row = find_inventory_item(player, venom_row_id);
		const bool armed = venom_row != player.inventory.end() && venom_row->location == location_equipped;
		if (armed)
		{
			venom_row->current_durability = last_durability;
		}
		npc venom_target = self_test_creature(target_guid, field->identity.id, centre.x - 1, centre.y);
		venom_target.max_hp = target_hp;
		venom_target.current_hp = target_hp;
		npc& target = sim.add_npc(std::move(venom_target), at);
		target.entity.set_faction(game::faction::enemy);
		pending_swing swing;
		swing.target_id = target.entity.id();
		swing.attack_type = attack_type_basic;
		swing.rolled_type = attack_type_basic;
		swing.reach_tiles = one_tile;
		swing.weapon_row_id = venom_row_id;
		// a certain hit draws no hit roll, so the creature's dodge never turns the blow aside
		const int seeded_chance_max = sim.m_combat.physical.chance_max_pct;
		const int seeded_chance_min = sim.m_combat.physical.chance_min_pct;
		sim.m_combat.physical.chance_min_pct = percent_dice_sides;
		sim.m_combat.physical.chance_max_pct = percent_dice_sides;
		sim.land_player_swing(player, swing, at);
		sim.m_combat.physical.chance_min_pct = seeded_chance_min;
		sim.m_combat.physical.chance_max_pct = seeded_chance_max;
		venom_row = find_inventory_item(player, venom_row_id);
		const bool broke = venom_row != player.inventory.end() && venom_row->current_durability == 0 &&
		                   venom_row->location != location_equipped;
		const bool target_poisoned = std::ranges::any_of(target.statuses, [poison](const active_status& live)
		                                                 { return live.status_effect_id == poison->id; });
		check(armed && broke && target_poisoned,
		      "poisonous: the blow whose wear breaks the weapon still poisons, and the weapon comes off broken");

		// --- PM ruling: an affix its item's class no longer admits reads plain, the roll kept ---
		item_definition bow_like = venom_blade;
		bow_like.id = bow_like_id;
		bow_like.ammo_sub_type = bow_ammo;
		const game::item_affix_roll venom_roll{.affix_id = venom_id};
		const item_affix_copy unadmitted = sim.affix_copy_of(bow_like, venom_roll);
		check(sim.admitted_affix_of(venom_blade, venom_id) != nullptr &&
		          sim.admitted_affix_of(bow_like, venom_id) == nullptr && unadmitted.block.affix_id == 0 &&
		          unadmitted.unit_value == 0 && unadmitted.roll == venom_roll &&
		          sim.copy_tint(bow_like, 0, unadmitted.block.affix_id, true) == bow_like.color_id,
		      "affix classes: a Poisonous copy whose item became ranged reads plain - no effect, tint or price - its "
		      "roll kept");

		// --- user ruling 2026-11-03: an affix tints weapons only; armour keeps its own colour, a dye still wins ---
		constexpr int strong_id = 60853;
		constexpr int strong_color = 40; // an appearance_colors usage-6 id
		constexpr int chest_id = self_test_ids::affix_paths_chest_id;
		constexpr int chest_color = 12;
		constexpr int sword_color = 7;
		constexpr int dye_color = 3;
		affix_definition strong = sharp;
		strong.id = strong_id;
		strong.internal_name = "hb0840_paths_strong";
		strong.color_id = strong_color;
		strong.item_classes = static_cast<int>(game::affix_item_class::weapon) |
		                      static_cast<int>(game::affix_item_class::ranged); // 9: it admits the bow below
		rig.items.self_test_define_affix(strong);
		item_definition chest;
		chest.id = chest_id;
		chest.item_name = "hb0840_paths_chest";
		chest.item_type = static_cast<int>(game::item_type::armor);
		chest.max_stack = 1;
		chest.color_id = chest_color;
		item_definition sword = blade;
		sword.color_id = sword_color;
		check(item_service::affix_class_of(chest) == game::affix_item_class::armor &&
		          sim.copy_tint(chest, 0, strong_id, true) == chest_color &&
		          sim.copy_tint(sword, 0, strong_id, true) == strong_color &&
		          sim.copy_tint(sword, dye_color, strong_id, true) == dye_color &&
		          sim.copy_tint(chest, dye_color, strong_id, true) == dye_color,
		      "affix tint: a Strong chestplate keeps its type colour, a Strong sword takes the affix colour, a dye wins "
		      "on both");
		item_definition bow = bow_like; // a weapon naming an ammo sub-type: the ranged class
		bow.color_id = sword_color;
		check(item_service::affix_class_of(bow) == game::affix_item_class::ranged &&
		          game::affix_admits(strong.item_classes, game::affix_item_class::ranged) &&
		          sim.copy_tint(bow, 0, strong_id, true) == strong_color,
		      "affix tint: a bow with an affix it admits takes the affix colour (the ranged half of affix_tints)");

		// --- D12 on a plain copy: a type slotting durability_percent mints and loads at the raised maximum, through
		// the one rule an affixed copy uses (item_service::copy_max_durability) ---
		constexpr int sturdy_id = self_test_ids::affix_paths_sturdy_id;
		constexpr int sturdy_effect_id = self_test_ids::affix_paths_sturdy_effect_id;
		constexpr int sturdy_pct = 50;
		constexpr int sturdy_max = blade_durability * (game::percent_whole + sturdy_pct) / game::percent_whole;
		item_definition sturdy = blade;
		sturdy.id = sturdy_id;
		sturdy.item_name = "hb0840_paths_sturdy";
		sturdy.effect_ids[0] =
			own_effect(sturdy_effect_id, game::item_effect::durability_percent, sturdy_pct, sturdy_pct);
		rig.items.self_test_define(sturdy); // the effect first: the definition is raised as it is defined
		const item_definition* sturdy_def = rig.items.definition_of(sturdy_id);
		std::vector<item_row_change> sturdy_rows;
		const int sturdy_granted = sim.give_item(player_character, sturdy_id, 1, false, sturdy_rows);
		const auto sturdy_row = sturdy_rows.size() == 1
		                            ? find_inventory_item(player, static_cast<std::uint64_t>(sturdy_rows[0].row_id))
		                            : player.inventory.end();
		check(sturdy_def != nullptr && sturdy_def->base_max_durability == blade_durability &&
		          sturdy_def->max_durability == sturdy_max && sturdy_granted == 1 &&
		          sturdy_row != player.inventory.end() && sturdy_row->max_durability == sturdy_max &&
		          sturdy_row->current_durability == sturdy_max &&
		          sim.affix_copy_of(*sturdy_def, sharp_roll).max_durability == sturdy_max,
		      "affix durability: a plain copy of a type slotting durability_percent mints at the raised maximum, and "
		      "an affixed copy of it keeps the type's raise");

		// --- an affixed row is never "the stack": a top-up joins the plain row ---
		constexpr int stacking_id = self_test_ids::affix_paths_stacking_id;
		constexpr int stack_cap_units = 10;
		constexpr std::uint64_t affixed_row_id = 0x7F001001;
		constexpr std::uint64_t plain_guid = 0x7F001002;
		item_definition stacking;
		stacking.id = stacking_id;
		stacking.item_name = "hb0840_paths_stacking";
		stacking.item_type = static_cast<int>(game::item_type::consumable);
		stacking.max_stack = stack_cap_units;
		rig.items.self_test_define(stacking);
		const auto stack_row = [](std::uint64_t row_id)
		{
			net::inventory_item row;
			row.id = row_id;
			row.item_id = static_cast<std::uint32_t>(stacking_id);
			row.quantity = 1;
			row.location = location_inventory;
			return row;
		};
		player.inventory.push_back(stack_row(affixed_row_id));
		player.inventory.push_back(stack_row(plain_guid));
		player.item_affixes[affixed_row_id] = sharp_roll;
		const net::inventory_item* stack = bag_stack_of(player, stacking_id);
		write_unit stack_unit;
		const int topped = grant_item(player, stacking, 1, 0, sim.m_item_ids, hb::shared::util::now_unix_seconds(),
		                              stack_unit, item_origin::granted);
		const auto quantity_of = [&player](std::uint64_t row_id)
		{
			const auto found = find_inventory_item(player, row_id);
			return found != player.inventory.end() ? static_cast<int>(found->quantity) : -1;
		};
		check(stack != nullptr && stack->id == plain_guid && topped == 1 && quantity_of(plain_guid) == 2 &&
		          quantity_of(affixed_row_id) == 1,
		      "affix stacks: bag_stack_of and a grant's top-up pass over an affixed row to the plain one");

		// --- F.8: the affix's row is deleted and a reload drops it: the copy is the base item and stacks again ---
		const auto full_plain = find_inventory_item(player, plain_guid);
		if (full_plain != player.inventory.end())
		{
			full_plain->quantity = static_cast<std::uint32_t>(stack_cap_units); // only the reverted row has room
		}
		rig.items.forget_affix(sharp_id);
		sim.drop_removed_affixes();
		write_unit reverted_unit;
		const int reverted_topped = grant_item(player, stacking, 1, 0, sim.m_item_ids,
		                                       hb::shared::util::now_unix_seconds(), reverted_unit, item_origin::granted);
		check(!player.item_affixes.contains(affixed_row_id) && !sim.live_affix(sharp_roll).has_value() &&
		          reverted_topped == 1 && quantity_of(affixed_row_id) == 2,
		      "affix removal: a reload that drops an affix reverts its copy to the base item, which stacks again");

		// --- F.8 on the sweep: an affix row deleted in hb_world reverts its copy on the next check, the items group
		// unchanged, and the sale after it writes a NULL affix_id, never the gone id (F.10) ---
		constexpr std::int64_t gone_id = 60852;
		constexpr std::int64_t gone_effect_id = self_test_ids::affix_paths_gone_effect_id;
		constexpr std::int64_t gone_value = 2;
		const game::item_effect gone_kind = game::item_effect::weapon_damage_bonus;
		// #2: the row is a version of the seeded Sharp attribute, at a version no seed uses
		const hb::shared::db::row_set sharp_rows =
			world.select_rows("affix_attributes", {"id"}, {{"internal_name", std::string("sharp")}}, 1);
		const std::int64_t gone_attribute = sharp_rows.size() == 1 ? sharp_rows[0].int64(sharp_rows.column("id")) : 0;
		const bool gone_written =
			gone_attribute != 0 &&
			world.insert("item_effects", {{"id", gone_effect_id},
		                                  {"effect_name", std::string("hb0840_paths_gone")},
		                                  {"kind", static_cast<std::int64_t>(gone_kind)},
		                                  {"trigger_type", static_cast<std::int64_t>(game::affix_trigger_of(gone_kind))},
		                                  {"value_min", gone_value},
		                                  {"value_max", gone_value}}) != hb::shared::db::database::failed_call &&
			world.insert("affixes", {{"id", gone_id},
		                             {"internal_name", std::string("hb0840_paths_gone")},
		                             {"attribute_id", gone_attribute},
		                             {"version", static_cast<std::int64_t>(game::affix_version_max)},
		                             {"effect_id1", gone_effect_id}}) != hb::shared::db::database::failed_call;
		affix_definition gone = sharp;
		gone.id = static_cast<int>(gone_id);
		gone.internal_name = "hb0840_paths_gone";
		gone.effect_ids[0] = own_effect(static_cast<int>(gone_effect_id), gone_kind, static_cast<int>(gone_value),
		                            static_cast<int>(gone_value));
		rig.items.self_test_define_affix(gone);
		std::vector<item_row_change> gone_rows;
		const int gone_granted = sim.give_affixed_item(player_character, blade_id, 1, false,
		                                               affix_grant{.affix = &rig.items.affixes().at(gone.id)}, gone_rows);
		const bool gone_held = gone_granted == 1 && gone_rows.size() == 1;
		const auto gone_row_id = gone_held ? static_cast<std::uint64_t>(gone_rows[0].row_id) : 0;
		const bool gone_deleted = world.remove("affixes", {{"id", gone_id}}) == 1;
		content_fingerprints settled{};
		for (const content_group group : all_content_groups)
		{
			settled[content_group_index(group)] = content_reload::fingerprint(world, group);
		}
		const content_build swept = content_reload::build(world, settled);
		sim.m_inventory_refresh_owed = false;
		sim.apply_affix_rows(swept);
		const bool items_unchanged = !swept.groups[content_group_index(content_group::items)].changed;
		const bool reverted_on_sweep = swept.trusted && !player.item_affixes.contains(gone_row_id) &&
		                               rig.items.affix_of(gone.id) == nullptr && sim.m_inventory_refresh_owed;
		sell.row_id = gone_row_id;
		sim.handle_shop_sell(player, sell);
		const hb::shared::db::value sold_item{static_cast<std::int64_t>(blade_id)};
		bool null_sale = false;
		for (const write_unit& unit : rig.writer.self_test_outgoing_units())
		{
			for (const write_op& op : unit.ops)
			{
				const auto affix = op.values.find("affix_id");
				const auto item = op.values.find("item_id");
				null_sale |= unit.label == unit_shop_sell && op.kind == write_kind::insert &&
				             op.table == buyback_history_table && item != op.values.end() &&
				             item->second == sold_item && affix != op.values.end() &&
				             std::holds_alternative<std::nullptr_t>(affix->second);
			}
		}
		const bool gone_cleaned = world.remove("item_effects", {{"id", gone_effect_id}}) == 1;
		check(gone_written && gone_held && gone_deleted && items_unchanged && reverted_on_sweep && null_sale &&
		          !player.buyback_pool.empty() && !player.buyback_pool.back().affix.has_value() && gone_cleaned,
		      "affix removal: a check with the items group unchanged still reverts a copy whose affix row was "
		      "deleted, and the sale after it writes a NULL affix_id");

		// --- F.10: a failed affixes read never queues the cleanup (its empty set would clear every copy) ---
		const auto cleanup_units = [&rig]()
		{
			return std::ranges::count_if(rig.writer.self_test_outgoing_units(), [](const write_unit& unit)
			                             { return unit.label == unit_affix_cleanup; });
		};
		const auto units_before = cleanup_units();
		sim.null_dead_affix_ids();
		const bool read_queues = cleanup_units() == units_before + 1;
		rig.items.self_test_fail_affix_read();
		sim.null_dead_affix_ids();
		check(read_queues && cleanup_units() == units_before + 1,
		      "affix cleanup: an answered affixes read queues the cleanup; after a failed read none is queued");
		return check.ok();
	}

	bool self_test_affix_cleanup(hb::shared::db::connection& shared)
	{
		using hb::shared::db::schema_kind;
		using hb::shared::db::database;
		if (!shared.attached(schema_kind::player) || !shared.attached(schema_kind::gamedata))
		{
			log::error("self-test: affix cleanup needs the player and gamedata views attached");
			return false;
		}
		hb::shared::util::self_test_checks check;
		database& world = shared.view(schema_kind::world);
		database& player = shared.view(schema_kind::player);
		database& gamedata = shared.view(schema_kind::gamedata);
		// Never committed: one guard spans the connection's three schemas, so every probe row goes with it.
		database::transaction guard(player);
		static constexpr std::int64_t probe_seconds = 0;
		static constexpr std::int64_t probe_zero = 0;
		static constexpr std::int64_t probe_appearance = 1; // appearance_colors ids start at 1
		static constexpr std::int64_t probe_value = 1;
		static constexpr std::int64_t dead_affix = game::affix_id_max; // no seeded affix holds the top id
		static constexpr std::string_view probe_account = "hb0840prb";
		static constexpr std::string_view probe_character = "hb0840hold";
		static constexpr std::string_view probe_email = "hb0840@probe.invalid";
		static constexpr std::string_view probe_secret = "probe";
		static constexpr std::array<std::string_view, 8> zero_columns{
			"sex", "hair_style", "strength", "vitality", "dexterity", "intelligence", "magic", "charisma"};
		static constexpr std::array<std::string_view, 3> colour_columns{"skin", "hair_color", "underwear_color"};

		// what the probe rows name: every live affix id (the set the server passes), an item, a map and a shop
		std::vector<std::int64_t> live_ids;
		for (const hb::shared::db::row_set::row_view row : world.select_rows("affixes", {"id"}, {}))
		{
			live_ids.push_back(row.int64(0));
		}
		const auto first_id = [&world](const std::string& table)
		{
			const hb::shared::db::row_set rows = world.select_rows(table, {"id"}, {}, 1);
			return rows.empty() ? std::int64_t{0} : rows[0].int64(0);
		};
		const std::int64_t item_id = first_id("items");
		const std::int64_t map_id = first_id("maps");
		const std::int64_t shop_id = first_id("shops");
		const bool dead_is_dead = std::ranges::find(live_ids, dead_affix) == live_ids.end();
		check(!live_ids.empty() && item_id != 0 && map_id != 0 && shop_id != 0 && dead_is_dead,
		      "affix cleanup: the verify world holds a live affix, an item, a map and a shop, and no affix at the top "
		      "id");
		if (!check.ok())
		{
			return false;
		}
		const std::int64_t live_affix = live_ids.front();

		const std::int64_t account_id = player.insert(std::string(accounts_table),
		                                              {{"name", std::string(probe_account)},
		                                               {"email", std::string(probe_email)},
		                                               {"password_hash", std::string(probe_secret)},
		                                               {"password_salt", std::string(probe_secret)},
		                                               {"created_at", probe_seconds}});
		hb::shared::db::fields character_values;
		for (const std::string_view column : zero_columns)
		{
			character_values[std::string(column)] = probe_zero;
		}
		for (const std::string_view column : colour_columns)
		{
			character_values[std::string(column)] = probe_appearance;
		}
		character_values["account_id"] = account_id;
		character_values["created_at"] = probe_seconds;
		character_values["name"] = std::string(probe_character);
		const std::int64_t character_id =
			account_id == database::failed_call ? database::failed_call
			                                    : player.insert(std::string(characters_table), character_values);
		check(character_id != database::failed_call, "affix cleanup: the probe account and character are written");
		if (!check.ok())
		{
			return false;
		}

		// a dead and a live copy in each carrier. HB-0898: an affixed bag row is whole, so it links its provenance
		// row, written first (the key is checked per statement).
		constexpr std::int64_t probe_uiid_base = 898000;
		std::int64_t next_probe_uiid = probe_uiid_base;
		const auto bag_row = [&](std::int64_t affix)
		{
			const std::int64_t uiid = ++next_probe_uiid;
			const std::int64_t provenance =
				player.insert(std::string(item_provenance_table),
				              {{std::string(item_provenance_key), uiid},
				               {std::string(uiid_column), uiid},
				               {"item_id", item_id},
				               {std::string(holder_kind_column), static_cast<std::int64_t>(item_holder::player_items)}});
			if (provenance == database::failed_call)
			{
				return database::failed_call;
			}
			return player.insert(std::string(player_items_table), {{"account_id", account_id},
			                                                       {"character_id", character_id},
			                                                       {"item_id", item_id},
			                                                       {"obtained_when", probe_seconds},
			                                                       {"last_updated", probe_seconds},
			                                                       {std::string(affix_id_column), affix},
			                                                       {std::string(item_provenance_link), uiid}});
		};
		const auto ground_row = [&](std::int64_t affix)
		{
			return gamedata.insert(std::string(ground_items_table), {{"item_id", item_id},
			                                                         {"map_id", map_id},
			                                                         {"x", probe_zero},
			                                                         {"y", probe_zero},
			                                                         {"dropped_at", probe_seconds},
			                                                         {"despawn_at", probe_seconds},
			                                                         {std::string(affix_id_column), affix}});
		};
		const auto pool_row = [&](std::int64_t affix)
		{
			return gamedata.insert(std::string(buyback_history_table), {{"account_id", account_id},
			                                                            {"character_id", character_id},
			                                                            {"shop_id", shop_id},
			                                                            {"item_id", item_id},
			                                                            {"sale_value", probe_value},
			                                                            {"sold_at", probe_seconds},
			                                                            {std::string(affix_id_column), affix}});
		};
		const std::int64_t dead_bag = bag_row(dead_affix);
		const std::int64_t live_bag = bag_row(live_affix);
		const std::int64_t dead_ground = ground_row(dead_affix);
		const std::int64_t live_ground = ground_row(live_affix);
		const std::int64_t dead_pool = pool_row(dead_affix);
		const std::int64_t live_pool = pool_row(live_affix);
		const std::array written{dead_bag, live_bag, dead_ground, live_ground, dead_pool, live_pool};
		check(std::ranges::none_of(written, [](std::int64_t id) { return id == database::failed_call; }),
		      "affix cleanup: a dangling and a live affix_id are written into each carrier (no key refuses them)");
		if (!check.ok())
		{
			return false;
		}

		// the cleanup as the worker runs it
		bool every_update_ran = true;
		for (const write_op& op : dead_affix_cleanup_ops(live_ids))
		{
			every_update_ran = every_update_ran && execute_conditioned(shared.view(op.schema), op) >= 0;
		}
		const auto affix_of = [](database& view, std::string_view table, std::string_view key, std::int64_t id)
		{
			const hb::shared::db::row_set rows =
				view.select_rows(std::string(table), {std::string(affix_id_column)}, {{std::string(key), id}}, 1);
			return rows.size() == 1 && !rows[0].is_null(0) ? rows[0].int64(0) : std::int64_t{0};
		};
		constexpr std::string_view ground_key = "ground_instance_id";
		const bool dead_cleared = affix_of(player, player_items_table, player_items_key, dead_bag) == 0 &&
		                          affix_of(gamedata, ground_items_table, ground_key, dead_ground) == 0 &&
		                          affix_of(gamedata, buyback_history_table, buyback_history_key, dead_pool) == 0;
		const bool live_kept = affix_of(player, player_items_table, player_items_key, live_bag) == live_affix &&
		                       affix_of(gamedata, ground_items_table, ground_key, live_ground) == live_affix &&
		                       affix_of(gamedata, buyback_history_table, buyback_history_key, live_pool) == live_affix;
		check(every_update_ran && dead_cleared && live_kept,
		      "affix cleanup: one update per carrier clears every dangling affix_id and leaves the live ones");
		return check.ok();
	}

} // namespace hb::server

#endif // DEF_CLAUDE_TESTING
