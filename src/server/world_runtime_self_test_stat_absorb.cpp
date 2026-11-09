#include "world_runtime.h"
#include "world_runtime_self_test_ids.h"

#include "shared/game/affix.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>

// HB-0488 / HB-0776: the per-element absorb kinds (47-51) under the shared cap and the stat-bonus kinds (52-58) in
// the full stats. Effect rows are built in memory. Debug builds only. Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	bool world_runtime::self_test_stat_absorb(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 6;
		constexpr std::uint32_t wearer_id = 0x7F000197;
		constexpr std::int64_t wearer_character = 9197;
		// effect and item ids fit a u16, clear of authored rows
		constexpr int fire_effect_id = 64197;
		constexpr int ice_effect_id = 64198;
		constexpr int magic_effect_id = 64199;
		constexpr int strength_effect_id = 64200;
		constexpr int agility_effect_id = 64201;
		constexpr int fire_item_id = 64297;
		constexpr int fire_second_item_id = 64298;
		constexpr int magic_item_id = 64299;
		constexpr int pendant_item_id = 64300;
		constexpr int second_pendant_item_id = 64301;
		constexpr std::uint64_t fire_row_id = self_test_ids::stat_absorb_fire_row_id;
		constexpr std::uint64_t fire_second_row_id = self_test_ids::stat_absorb_fire_second_row_id;
		constexpr std::uint64_t magic_row_id = self_test_ids::stat_absorb_magic_row_id;
		constexpr std::uint64_t pendant_row_id = self_test_ids::stat_absorb_pendant_row_id;
		constexpr std::uint64_t second_pendant_row_id = self_test_ids::stat_absorb_second_pendant_row_id;
		constexpr int fire_step = 50;      // two such pieces sum 100, past the cap
		constexpr int ice_value = 30;
		constexpr int magic_value = 25;
		constexpr int pendant_value = 5;   // user: every pendant gives +5
		constexpr int piece_durability = 100;
		constexpr int stat_base = 200;     // the per-stat cap: gear may add past it (user, 2026-10-29)
		constexpr double tolerance = 1e-9;
		constexpr int whole = 100;

		const auto near = [](double a, double b) { return std::abs(a - b) <= tolerance; };

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const bool ready = rig.loaded && field.has_value();
		check(ready, "stat absorb: the catalogs load and the test ground exists");
		if (!ready)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const game::tile_coord centre = field->centre;
		const int cap = sim.m_combat.physical.absorb_cap_pct;

		const game::effect_trigger equip = game::effect_trigger::on_equip;
		const auto define_effect = [&rig, equip](int id, game::item_effect kind, int value)
		{
			effect_definition row;
			row.id = id;
			row.effect_name = std::format("self_test_stat_absorb_effect_{}", id);
			row.kind = static_cast<int>(kind);
			row.trigger = static_cast<int>(equip);
			row.value_min = value;
			row.value_max = value;
			rig.items.self_test_define_effect(row);
		};
		define_effect(fire_effect_id, game::item_effect::fire_absorb, fire_step);
		define_effect(ice_effect_id, game::item_effect::ice_absorb, ice_value);
		define_effect(magic_effect_id, game::item_effect::magic_absorb, magic_value);
		define_effect(strength_effect_id, game::item_effect::strength_bonus, pendant_value);
		define_effect(agility_effect_id, game::item_effect::agility_bonus, pendant_value);

		constexpr int none = game::no_item_effect;
		const auto define_item = [&rig](int id, game::equip_position slot, game::item_type type, int effect_id,
		                                int second_effect_id)
		{
			item_definition def;
			def.id = id;
			def.item_name = std::format("self_test_stat_absorb_item_{}", id);
			def.equip_position = static_cast<int>(slot);
			def.item_type = static_cast<int>(type);
			def.is_equippable = true;
			def.max_durability = piece_durability;
			def.effect_ids = {effect_id, second_effect_id, none, none};
			rig.items.self_test_define(def);
			return *rig.items.definition_of(id);
		};
		const item_definition fire_piece = define_item(fire_item_id, game::equip_position::body, game::item_type::armor,
		                                               fire_effect_id, ice_effect_id);
		const item_definition fire_second = define_item(fire_second_item_id, game::equip_position::head,
		                                                game::item_type::armor, fire_effect_id, none);
		const item_definition magic_piece = define_item(magic_item_id, game::equip_position::feet,
		                                                game::item_type::clothing, magic_effect_id, none);
		const item_definition pendant = define_item(pendant_item_id, game::equip_position::neck, game::item_type::armor,
		                                            strength_effect_id, none);
		const item_definition second_pendant = define_item(second_pendant_item_id, game::equip_position::left_finger,
		                                                   game::item_type::armor, agility_effect_id, none);

		sim.m_clients.reserve(1); // the session is held by reference below
		client_session& wearer =
			sim.self_test_enter_player(wearer_id, wearer_character, field->identity, centre.x, centre.y);
		wearer.dead = false;
		const auto give = [&wearer](std::uint64_t row_id, const item_definition& def)
		{
			hb::shared::net::inventory_item row;
			row.id = row_id;
			row.item_id = static_cast<std::uint32_t>(def.id);
			row.quantity = 1;
			row.location = location_equipped;
			row.worn_slot = static_cast<std::uint8_t>(def.equip_position);
			row.max_durability = static_cast<std::uint16_t>(def.max_durability);
			row.current_durability = row.max_durability;
			wearer.inventory.push_back(row);
			invalidate_combat_profile(wearer);
		};

		const auto aspects_of = [](game::damage_type element)
		{
			game::aspect_set carried;
			carried.add(element);
			carried.add(game::damage_type::elemental);
			return carried;
		};
		const game::aspect_set fire_hit = aspects_of(game::damage_type::fire);
		const game::aspect_set ice_hit = aspects_of(game::damage_type::ice);
		const game::aspect_set earth_hit = aspects_of(game::damage_type::earth);
		const game::aspect_set magic_hit = game::magic_pass_aspects();

		// --- HB-0488: bare, then one piece: fire 50 and ice 30 on the body ---
		check(near(sim.worn_element_scale(wearer, fire_hit), 1.0), "stat absorb: a bare wearer lets a fire hit through whole");
		give(fire_row_id, fire_piece);
		check(near(sim.worn_element_scale(wearer, fire_hit), (whole - fire_step) / 100.0) &&
		          near(sim.worn_element_scale(wearer, ice_hit), (whole - ice_value) / 100.0) &&
		          near(sim.worn_element_scale(wearer, earth_hit), 1.0) && near(sim.worn_element_scale(wearer, magic_hit), 1.0),
		      "stat absorb: fire 50 and ice 30 cut only their own element; earth and magic are untouched");
		check(sim.protection_scaled_damage(whole, sim.worn_element_scale(wearer, fire_hit)) == whole - fire_step,
		      "stat absorb: a 100 fire hit lands as 50");

		// --- stacking over pieces, then the cap ---
		give(fire_second_row_id, fire_second);
		check(sim.combat_profile_of(wearer).element_absorb_pct[*game::element_slot_of(game::damage_type::fire)] ==
		          2 * fire_step,
		      "stat absorb: two fire pieces sum 100 on the profile");
		check(near(sim.worn_element_scale(wearer, fire_hit), (whole - cap) / 100.0),
		      std::format("stat absorb: the summed fire 100 is held at the physical cap {}", cap));

		// --- a hit carrying two elements takes both ---
		game::aspect_set both = fire_hit;
		both.add(game::damage_type::ice);
		check(near(sim.worn_element_scale(wearer, both), (whole - cap) / 100.0 * (whole - ice_value) / 100.0),
		      "stat absorb: a fire+ice hit multiplies both elements' remainders");

		// --- the magic element, and a broken piece ---
		give(magic_row_id, magic_piece);
		check(near(sim.worn_element_scale(wearer, magic_hit), (whole - magic_value) / 100.0),
		      "stat absorb: magic absorb cuts a Magic hit (the status-tick pass)");
		std::ranges::find(wearer.inventory, magic_row_id, &hb::shared::net::inventory_item::id)->current_durability = 0;
		invalidate_combat_profile(wearer);
		check(near(sim.worn_element_scale(wearer, magic_hit), 1.0), "stat absorb: a broken piece absorbs nothing");

		// --- HB-0776: stat bonuses add on top of the per-stat cap ---
		wearer.stats.strength = stat_base;
		wearer.stats.agility = stat_base;
		invalidate_combat_profile(wearer);
		check(sim.full_stats_of(wearer).strength == stat_base && sim.full_stats_of(wearer).agility == stat_base,
		      "stat absorb: no pendant, full stats equal the base");
		give(pendant_row_id, pendant);
		check(sim.full_stats_of(wearer).strength == stat_base + pendant_value &&
		          sim.full_stats_of(wearer).agility == stat_base,
		      "stat absorb: a +5 STR pendant lifts STR past 200 and leaves the other stats");
		give(second_pendant_row_id, second_pendant);
		check(sim.full_stats_of(wearer).agility == stat_base + pendant_value &&
		          sim.full_stats_of(wearer).strength == stat_base + pendant_value,
		      "stat absorb: a second pendant stacks its own stat");
		check(wearer.stats.strength == stat_base, "stat absorb: the base stat is never raised");
		std::ranges::find(wearer.inventory, pendant_row_id, &hb::shared::net::inventory_item::id)->location = location_inventory;
		invalidate_combat_profile(wearer);
		check(sim.full_stats_of(wearer).strength == stat_base, "stat absorb: a pendant out of the equipped slots gives nothing");

		// --- the shared tables ---
		check(game::item_effect_key(game::item_effect::ice_absorb) == "ice_absorb" &&
		          game::item_effect_of_key("agility_bonus") == game::item_effect::agility_bonus &&
		          game::item_effect_last == game::item_effect::agility_bonus,
		      "stat absorb: the new kinds have localization keys and the last kind moved");
		check(game::is_affix_effect_kind(game::item_effect::fire_absorb) &&
		          !game::is_affix_effect_kind(game::item_effect::strength_bonus) &&
		          game::affix_trigger_of(game::item_effect::ice_absorb) == game::effect_trigger::on_equip &&
		          game::affix_kind_classes(game::item_effect::earth_absorb) == game::affix_item_class_all,
		      "stat absorb: an affix may carry an element absorb on every class, never a stat bonus");

		// --- HB-0776 data (migration 0218): each pendant by name carries its stat kind at +5; no vitality pendant ---
		struct pendant_stat
		{
			int item_id;
			std::string_view name;
			game::item_effect kind;
		};
		constexpr std::array<pendant_stat, 6> pendants = {{
			{62, "pendant_of_geburiel", game::item_effect::strength_bonus},
			{63, "phylactery_of_agiliel", game::item_effect::dexterity_bonus},
			{64, "kamea_of_raziel", game::item_effect::magic_bonus},
			{65, "icon_of_jophiel", game::item_effect::intelligence_bonus},
			{66, "talisman_of_raphael", game::item_effect::agility_bonus},
			{67, "amulet_of_ruhiel", game::item_effect::spirit_bonus},
		}};
		const auto pendant_gives = [&rig](const pendant_stat& expected)
		{
			const item_definition* def = rig.items.definition_of(expected.item_id);
			if (def == nullptr || def->item_name != expected.name)
			{
				return false;
			}
			game::requirement_stats gear;
			int matched = 0;
			for (const effect_definition* effect : rig.items.copy_effects(*def, game::no_affix))
			{
				if (effect->trigger == static_cast<int>(game::effect_trigger::on_equip) &&
				    effect->kind == static_cast<int>(expected.kind) && effect->value_min == pendant_value &&
				    game::add_stat_bonus(gear, expected.kind, effect->value_min))
				{
					++matched;
				}
			}
			return matched == 1;
		};
		const bool all_pendants = std::ranges::all_of(pendants, pendant_gives);
		check(all_pendants, "stat absorb data: all six angel pendants carry their own +5 stat bonus (migration 0218)");

		return check.ok();
	}

} // namespace hb::server

#endif // DEF_CLAUDE_TESTING
