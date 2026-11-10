#include "world_runtime.h"
#include "world_runtime_self_test_ids.h"

#include "chat_commands/cmd_ability_ready.h"
#include "persistence_character.h"
#include "persistence_player.h"
#include "shared/game/chat_command_parse.h"
#include "shared/util/self_test.h"
#include "shared/util/unix_time.h"
#include "shared/util/units.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

// HB-0856..0863: the special items (special_items_contracts.md) - the wire, the ability state machine, the one-ability
// rule, the ability hits, the Blood cut, the day / night, category and reach bonuses, and the boot faults. Debug builds
// only. Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	bool world_runtime::self_test_special_items_wire()
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;
		constexpr std::size_t id_bytes = sizeof(std::uint16_t);
		constexpr std::size_t count_bytes = sizeof(std::uint16_t);
		constexpr std::uint16_t effect_id = 216;
		constexpr std::uint16_t item_id = 287;
		constexpr std::uint32_t remaining_ms = 60000;
		constexpr std::uint32_t cooldown_ms = 1200000;
		constexpr std::uint16_t category_id = 1;
		constexpr std::uint8_t red = static_cast<std::uint8_t>(game::item_glow::red);
		constexpr std::uint8_t blue = static_cast<std::uint8_t>(game::item_glow::blue);
		constexpr std::int32_t category_pct = 20;
		constexpr std::uint16_t blade_display = 195; // Xelima Blade's art, two-handed
		constexpr std::uint16_t plate_display = 149;
		constexpr std::uint8_t two_hand_slot = static_cast<std::uint8_t>(game::equip_position::two_hand);
		constexpr std::uint8_t body_slot = static_cast<std::uint8_t>(game::equip_position::body);
		constexpr std::uint16_t demon_id = 37;
		constexpr std::uint16_t demon_display = 31;
		constexpr std::uint16_t request_id = 0x0247; // W.1, measured free 2026-11-04
		constexpr std::uint16_t state_id = 0x0248;

		// W.1: the state is 10 bytes after its id, round-trips, and refuses a trailing byte; the request carries nothing
		const net::special_ability_state state{.phase = net::special_ability_phase::active,
		                                       .cause = net::special_ability_cause::activated,
		                                       .effect_id = effect_id,
		                                       .item_id = item_id,
		                                       .remaining_ms = remaining_ms};
		const net::message packed = state.serialize();
		net::message padded = packed;
		padded.payload.push_back(0);
		check(packed.payload.size() == id_bytes + net::special_ability_state_payload_bytes &&
		          net::special_ability_state::deserialize(packed) == state &&
		          !net::special_ability_state::deserialize(padded).has_value(),
		      "special items wire: special_ability_state is 10 bytes, round-trips and refuses a trailing byte");
		const net::message request = net::special_ability_request{}.serialize();
		net::message long_request = request;
		long_request.payload.push_back(0);
		check(request.payload.size() == id_bytes && net::special_ability_request::deserialize(request).has_value() &&
		          !net::special_ability_request::deserialize(long_request).has_value() &&
		          static_cast<std::uint16_t>(net::message_id::special_ability_request) == request_id &&
		          static_cast<std::uint16_t>(net::message_id::special_ability_state) == state_id,
		      "special items wire: special_ability_request has no payload and ids 0x0247 / 0x0248 hold");

		// W.3 / W.4: the effect row is 26 bytes with the cooldown and category; the item row carries the glow last
		net::item_catalog_cache catalog;
		catalog.effects.push_back(net::item_effect_cache_row{
			.id = effect_id, .kind = static_cast<std::uint8_t>(game::item_effect::damage_percent_vs_category),
			.trigger = static_cast<std::uint8_t>(game::effect_trigger::on_equip), .value_min = category_pct,
			.value_max = category_pct,
			.cooldown_ms = cooldown_ms, .creature_category_id = category_id});
		const std::vector<std::uint8_t> effect_blob = net::serialize_items_blob(catalog);
		const net::item_catalog_cache effect_back = net::parse_items_blob(effect_blob);
		// four section counts since HB-0843 (effects, items, sets, unique groups)
		check(effect_blob.size() == 4 * count_bytes + net::item_effect_cache_row_bytes && effect_back.effects.size() == 1 &&
		          effect_back.effects[0].cooldown_ms == cooldown_ms &&
		          effect_back.effects[0].creature_category_id == category_id,
		      "special items wire: an item-effect cache row (28 bytes since HB-0843) carries cooldown_ms and "
		      "creature_category_id");
		net::item_catalog_cache with_item;
		with_item.items.push_back(net::item_cache_row{});
		with_item.items[0].glow = blue;
		const net::item_catalog_cache item_back = net::parse_items_blob(net::serialize_items_blob(with_item));
		check(item_back.items.size() == 1 && item_back.items[0].glow == blue && net::item_cache_row{}.glow == 0,
		      "special items wire: the item cache row round-trips glow, 0 when none is authored");

		// W.5: worn_glow rides last on both entity messages, one per worn piece
		net::entity_appeared appeared;
		appeared.worn = {net::worn_item{.display_id = blade_display, .equip_position = two_hand_slot},
		                 net::worn_item{.display_id = plate_display, .equip_position = body_slot}};
		appeared.worn_glow = {red, 0};
		const std::optional<net::entity_appeared> appeared_back = net::entity_appeared::deserialize(appeared.serialize());
		net::entity_equipment_updated updated;
		updated.worn = appeared.worn;
		updated.worn_glow = appeared.worn_glow;
		const std::optional<net::entity_equipment_updated> updated_back =
			net::entity_equipment_updated::deserialize(updated.serialize());
		check(appeared_back.has_value() && appeared_back->worn_glow == appeared.worn_glow && updated_back.has_value() &&
		          updated_back->worn_glow == updated.worn_glow && updated_back->worn.size() == updated.worn.size(),
		      "special items wire: entity_appeared and entity_equipment_updated round-trip worn_glow");

		// HB-0869: ability_aura is the last byte of both, after worn_glow
		appeared.ability_aura = static_cast<std::uint8_t>(net::special_ability_aura::protect);
		updated.ability_aura = static_cast<std::uint8_t>(net::special_ability_aura::attack);
		const net::message appeared_wire = appeared.serialize();
		const net::message updated_wire = updated.serialize();
		const auto appeared_aura = net::entity_appeared::deserialize(appeared_wire);
		const auto updated_aura = net::entity_equipment_updated::deserialize(updated_wire);
		net::message appeared_short = appeared_wire;
		appeared_short.payload.pop_back();
		net::message updated_short = updated_wire;
		updated_short.payload.pop_back();
		check(appeared_aura.has_value() && appeared_aura->ability_aura == 2 && appeared_wire.payload.back() == 2 &&
		          updated_aura.has_value() && updated_aura->ability_aura == 1 && updated_wire.payload.back() == 1 &&
		          !net::entity_appeared::deserialize(appeared_short).has_value() &&
		          !net::entity_equipment_updated::deserialize(updated_short).has_value(),
		      "special items wire: ability_aura rides last on entity_appeared and entity_equipment_updated, round-trips, and "
		      "a missing byte is refused");

		// W.6: the creatures blob's trailing category section; the template parse still reads the rows
		const std::vector<net::creature_cache_row> creatures = {
			net::creature_cache_row{.id = demon_id, .display_id = demon_display, .internal_name = "demon", .walk_ms = 0}};
		const std::vector<net::creature_category_cache_row> categories = {
			net::creature_category_cache_row{.id = category_id, .internal_name = "demon"}};
		const std::vector<std::uint8_t> creature_blob = net::serialize_creatures_blob(creatures, categories);
		std::vector<std::uint8_t> truncated = creature_blob;
		truncated.pop_back();
		check(net::parse_creatures_blob(creature_blob).size() == 1 &&
		          net::parse_creature_categories_blob(creature_blob) == categories &&
		          net::parse_creature_categories_blob(net::serialize_creatures_blob(creatures, {})).empty() &&
		          net::parse_creature_categories_blob(truncated).empty(),
		      "special items wire: the creatures blob round-trips its category section; none and a short blob read empty");
		return check.ok();
	}

	bool world_runtime::self_test_special_items(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 6;
		constexpr std::uint32_t wearer_id = 0x7F000181;
		constexpr std::int64_t wearer_character = 9181;
		constexpr std::uint32_t foe_id = 0x7F000182;
		constexpr std::int64_t foe_character = 9182;
		constexpr std::uint32_t creature_ucid = creature_ucid_base + 181;
		// effect ids fit the u16 of 0x0248 and the cache (W.3), clear of authored rows
		constexpr int strike_effect_id = 64181; // kind 34
		constexpr int chill_effect_id = 64182;  // kind 35
		constexpr int break_effect_id = 64183;  // kind 36
		constexpr int untouchable_effect_id = 64184; // kind 37
		constexpr int blood_effect_id = 64185;  // kind 38
		constexpr int day_effect_id = 64186;    // kind 39
		constexpr int night_effect_id = 64187;  // kind 40
		constexpr int category_effect_id = 64188; // kind 41
		constexpr int reach_effect_id = 64189;  // kind 42
		constexpr int ability_group_id = 64190; // HB-0843: the one-ability uniqueness group, clear of authored rows
		// item ids fit the u16 of 0x0248 (W.2), clear of authored rows
		constexpr int strike_item_id = 64281;    // a two-handed ability weapon
		constexpr int second_strike_item_id = 64282;
		constexpr int plate_item_id = 64283;     // a body plate with the break ability
		constexpr int blood_item_id = 64285;
		constexpr int storm_item_id = 64286;
		constexpr int sword_item_id = 64287;
		constexpr int durable_item_id = 64288;   // an indestructible weapon
		constexpr int fault_item_id = 64289;     // the S.6 cases' item
		constexpr int full_ward_status_id = 9181; // a synthetic status, clear of authored rows
		constexpr std::uint64_t strike_row_id = self_test_ids::special_items_strike_row_id;
		constexpr std::uint64_t second_strike_row_id = self_test_ids::special_items_second_strike_row_id;
		constexpr std::uint64_t plate_row_id = self_test_ids::special_items_plate_row_id;
		constexpr std::uint64_t blood_row_id = self_test_ids::special_items_blood_row_id;
		constexpr std::uint64_t storm_row_id = self_test_ids::special_items_storm_row_id;
		constexpr std::uint64_t sword_row_id = self_test_ids::special_items_sword_row_id;
		constexpr std::uint64_t durable_row_id = self_test_ids::special_items_durable_row_id;
		constexpr int lifetime_seconds = 60;
		constexpr int lifetime_ms = 60000;
		constexpr int cooldown_ms = 1200000;
		constexpr double cooldown_seconds = 1200.0;
		constexpr int chill_seconds = 30;
		constexpr int blood_pct = 20;
		constexpr int flat_bonus = 4;
		constexpr int category_pct = 20;
		constexpr int test_category = 9181;
		constexpr int demon_creature = 37;
		constexpr int other_creature = 6;
		constexpr int reach_tiles = 4;
		constexpr int weapon_durability = 500;
		constexpr int sturdy_hp = 100000;
		constexpr int struck_hp = 300;
		constexpr int small_blow = 10;
		constexpr int raw_hundred = 100;
		constexpr double noon = 0.5;
		constexpr double midnight = 0.0;
		constexpr double between_swings = 10.0;
		constexpr double regen_share = 0.05;
		constexpr double tolerance = 1e-9;
		constexpr std::uint8_t no_modes = 0;
		constexpr std::uint8_t combat_stance = 1;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const status_effect_definition* chilled = rig.loaded ? rig.spells.status_of_name("chilled") : nullptr;
		const bool ready = rig.loaded && field.has_value() && chilled != nullptr && maps.damage_allowed(field->identity.id);
		check(ready, "special items: the catalogs load, a map has clear ground and hb_world holds 'chilled'");
		if (!ready)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const game::tile_coord centre = field->centre;
		const std::int64_t map_id = field->identity.id;

		// HB-0843: E.2 is a uniqueness group (equipped, one) every ability row points at, as 0220 seeds group 1
		rig.items.self_test_define_unique_group({.id = ability_group_id, .internal_name = "self_test_special_ability",
		                                         .scope = game::unique_scope::equipped, .max_count = 1});
		// The test rows: four abilities, then the five on_equip kinds.
		const auto define_effect = [&rig](int id, game::item_effect kind, game::effect_trigger trigger, int value)
		{
			effect_definition row;
			row.id = id;
			row.effect_name = std::format("self_test_special_effect_{}", id);
			row.kind = static_cast<int>(kind);
			row.trigger = static_cast<int>(trigger);
			row.value_min = value;
			row.value_max = value;
			if (trigger == game::effect_trigger::on_equipped_use)
			{
				row.lifetime_seconds = lifetime_seconds;
				row.cooldown_ms = cooldown_ms;
				row.unique_group_id = ability_group_id;
			}
			rig.items.self_test_define_effect(row);
		};
		const game::effect_trigger use = game::effect_trigger::on_equipped_use;
		const game::effect_trigger equip = game::effect_trigger::on_equip;
		define_effect(strike_effect_id, game::item_effect::ability_half_health_strike, use, 0);
		define_effect(chill_effect_id, game::item_effect::ability_status_on_hit, use, chill_seconds);
		define_effect(break_effect_id, game::item_effect::ability_break_attacker_weapon, use, 0);
		define_effect(untouchable_effect_id, game::item_effect::ability_untouchable, use, 0);
		define_effect(blood_effect_id, game::item_effect::max_hp_penalty_percent, equip, blood_pct);
		define_effect(day_effect_id, game::item_effect::damage_bonus_by_day, equip, flat_bonus);
		define_effect(night_effect_id, game::item_effect::damage_bonus_at_night, equip, flat_bonus);
		define_effect(category_effect_id, game::item_effect::damage_percent_vs_category, equip, category_pct);
		define_effect(reach_effect_id, game::item_effect::melee_reach_tiles, equip, reach_tiles);
		effect_definition chill_row = *rig.items.effect_of(chill_effect_id);
		chill_row.status_effect_id = chilled->id;
		rig.items.self_test_define_effect(chill_row);
		effect_definition category_row = *rig.items.effect_of(category_effect_id);
		category_row.creature_category_id = test_category;
		rig.items.self_test_define_effect(category_row);
		rig.creatures.self_test_define_category_member(test_category, demon_creature);

		const auto define_item = [&rig](int id, game::equip_position slot, game::item_type type, int durability,
		                                std::array<int, game::item_effect_slot_count> effects, int glow)
		{
			item_definition def;
			def.id = id;
			def.item_name = std::format("self_test_special_item_{}", id);
			def.equip_position = static_cast<int>(slot);
			def.item_type = static_cast<int>(type);
			def.is_equippable = true;
			def.max_durability = durability;
			def.effect_ids = effects;
			def.glow = glow;
			rig.items.self_test_define(def);
			return *rig.items.definition_of(id);
		};
		constexpr int none = game::no_item_effect;
		const int red = static_cast<int>(game::item_glow::red);
		const int green = static_cast<int>(game::item_glow::green);
		const game::item_type weapon = game::item_type::weapon;
		const game::item_type armor = game::item_type::armor;
		const item_definition strike = define_item(strike_item_id, game::equip_position::two_hand, weapon,
		                                           weapon_durability, {strike_effect_id, none, none, none}, red);
		const item_definition second_strike = define_item(second_strike_item_id, game::equip_position::two_hand, weapon,
		                                                  weapon_durability, {chill_effect_id, none, none, none}, 0);
		const item_definition plate = define_item(plate_item_id, game::equip_position::body, armor, 0,
		                                          {break_effect_id, none, none, none}, green);
		const item_definition blood = define_item(blood_item_id, game::equip_position::two_hand, weapon,
		                                          weapon_durability, {blood_effect_id, none, none, none}, 0);
		const item_definition storm =
			define_item(storm_item_id, game::equip_position::two_hand, weapon, weapon_durability,
			            {reach_effect_id, day_effect_id, night_effect_id, category_effect_id}, 0);
		const item_definition sword = define_item(sword_item_id, game::equip_position::two_hand, weapon,
		                                          weapon_durability, {none, none, none, none}, 0);
		const item_definition durable =
			define_item(durable_item_id, game::equip_position::two_hand, weapon, 0, {none, none, none, none}, 0);

		sim.m_clients.reserve(2); // both sessions are held by reference below
		client_session& wearer =
			sim.self_test_enter_player(wearer_id, wearer_character, field->identity, centre.x, centre.y);
		client_session& foe =
			sim.self_test_enter_player(foe_id, foe_character, field->identity, centre.x + 1, centre.y);
		wearer.entity.set_faction(game::faction::aresden);
		foe.entity.set_faction(game::faction::aresden);
		const auto give = [](client_session& holder, std::uint64_t row_id, const item_definition& def, std::uint8_t at)
		{
			net::inventory_item row;
			row.id = row_id;
			row.item_id = static_cast<std::uint32_t>(def.id);
			row.quantity = 1;
			row.location = at;
			row.worn_slot = at == location_equipped ? static_cast<std::uint8_t>(def.equip_position) : 0;
			row.max_durability = static_cast<std::uint16_t>(def.max_durability);
			row.current_durability = row.max_durability;
			holder.inventory.push_back(row);
			invalidate_combat_profile(holder);
		};
		const auto held = [](client_session& holder, std::uint64_t row_id) -> net::inventory_item&
		{ return *std::ranges::find(holder.inventory, row_id, &net::inventory_item::id); };
		const auto states_since = [](const client_session& session, std::size_t mark)
		{
			std::vector<net::special_ability_state> states;
			for (const net::message& sent : self_test_queued_messages(session, mark))
			{
				if (const std::optional<net::special_ability_state> state = net::special_ability_state::deserialize(sent))
				{
					states.push_back(*state);
				}
			}
			return states;
		};
		const auto notices_since = [](const client_session& session, std::size_t mark)
		{
			std::vector<net::action_notice> notices;
			for (const net::message& sent : self_test_queued_messages(session, mark))
			{
				if (const std::optional<net::action_notice> notice = net::action_notice::deserialize(sent))
				{
					notices.push_back(*notice);
				}
			}
			return notices;
		};
		const auto mark_of = [](const client_session& session) { return session.conn.queued_bytes().size(); };
		const auto switch_on = [](client_session& session, int effect_id, game::item_effect kind, double now)
		{
			session.ability_effect_id = effect_id;
			session.ability_kind = static_cast<int>(kind);
			session.ability_active_until = now + lifetime_seconds;
		};
		const auto switch_off = [](client_session& session)
		{
			session.ability_effect_id = 0;
			session.ability_kind = 0;
			session.ability_active_until = 0.0;
		};

		// --- E.1: the state machine over a scripted clock; the timer is the character's (HB-0868) ---
		namespace units = hb::shared::units;
		const auto units_since = [&sim](std::size_t before)
		{
			std::vector<write_unit> units = sim.m_persistence.self_test_outgoing_units();
			return std::vector<write_unit>(units.begin() + static_cast<std::ptrdiff_t>(before), units.end());
		};
		const auto timer_ops = [](const std::vector<write_unit>& units)
		{
			std::vector<write_op> ops;
			for (const write_unit& unit : units)
			{
				for (const write_op& op : unit.ops)
				{
					const write_op plain = unshaped(op);
					if (plain.table == special_ability_timers_table)
					{
						ops.push_back(plain);
					}
				}
			}
			return ops;
		};
		const auto stored_ms = [](const write_op& op, const std::string& column) -> std::int64_t
		{
			const auto cell = op.values.find(column);
			return cell != op.values.end() && std::holds_alternative<std::int64_t>(cell->second)
			           ? std::get<std::int64_t>(cell->second)
			           : -1;
		};
		const auto wall_ms = [] { return hb::shared::util::now_unix_millis().time_since_epoch().count(); };
		double at = 1000.0;
		give(wearer, strike_row_id, strike, location_equipped);
		wearer.special_items_stale = true;
		std::size_t mark = mark_of(wearer);
		sim.settle_special_items(wearer, at);
		const std::vector<net::special_ability_state> worn_states = states_since(wearer, mark);
		check(worn_states.size() == 1 && worn_states[0].cause == net::special_ability_cause::worn &&
		          worn_states[0].phase == net::special_ability_phase::ready &&
		          worn_states[0].effect_id == strike_effect_id && worn_states[0].item_id == strike_item_id &&
		          worn_states[0].remaining_ms == 0,
		      std::format("special items E.1: an ability item going on, never used, is ready (cause worn; {} states, "
		                  "item {}, {} ms)",
		                  worn_states.size(), worn_states.empty() ? 0 : worn_states[0].item_id,
		                  worn_states.empty() ? 0 : worn_states[0].remaining_ms));
		at += 1.0;
		mark = mark_of(wearer);
		std::size_t unit_mark = sim.m_persistence.self_test_outgoing_units().size();
		const std::int64_t wall_before = wall_ms();
		sim.handle_special_ability_request(wearer, net::special_ability_request{}, at);
		const std::int64_t wall_after = wall_ms();
		const std::vector<net::special_ability_state> activated = states_since(wearer, mark);
		const std::vector<write_op> activation_ops = timer_ops(units_since(unit_mark));
		mark = mark_of(wearer);
		sim.handle_special_ability_request(wearer, net::special_ability_request{}, at + 0.1);
		const bool floor_dropped = self_test_queued_messages(wearer, mark).empty();
		mark = mark_of(wearer);
		sim.handle_special_ability_request(wearer, net::special_ability_request{}, at + 1.0);
		const std::vector<net::action_notice> already = notices_since(wearer, mark);
		check(activated.size() == 1 && activated[0].cause == net::special_ability_cause::activated &&
		          activated[0].phase == net::special_ability_phase::active &&
		          activated[0].remaining_ms == static_cast<std::uint32_t>(lifetime_ms) && floor_dropped &&
		          already.size() == 1 &&
		          already[0].code == static_cast<std::uint16_t>(net::notice_code::special_ability_already_active) &&
		          already[0].required_value == lifetime_seconds - 1,
		      "special items E.1: a ready request switches it on for 60 s; one inside 250 ms is dropped; another while "
		      "on is notice 82 with 59 s");
		const std::int64_t stored_active = activation_ops.size() == 1 ? stored_ms(activation_ops[0], "active_until_unix_ms") : -1;
		const std::int64_t stored_ready = activation_ops.size() == 1 ? stored_ms(activation_ops[0], "ready_at_unix_ms") : -1;
		check(activation_ops.size() == 1 && activation_ops[0].kind == write_kind::overwrite &&
		          stored_ms(activation_ops[0], "character_id") == wearer_character &&
		          stored_active >= wall_before + lifetime_ms && stored_active <= wall_after + lifetime_ms &&
		          stored_ready == stored_active + cooldown_ms,
		      std::format("special items E.1 / HB-0868: the activation stores the character's row once (active_until = "
		                  "now + lifetime, ready_at = active_until + cooldown; {} ops, {} / {})",
		                  activation_ops.size(), stored_active, stored_ready));
		// the row the activation wrote is the row an entry reads back (memory_row_store applies it as the database would)
		memory_row_store timer_store;
		for (const write_op& op : activation_ops)
		{
			timer_store.apply(op);
		}
		const auto read_back = timer_store.select(hb::shared::db::schema_kind::gamedata,
		                                          std::string(special_ability_timers_table),
		                                          {"active_until_unix_ms", "ready_at_unix_ms"},
		                                          {{"character_id", wearer_character}});
		check(read_back.has_value() && read_back->size() == 1,
		      "special items HB-0868: the stored timer row reads back by character_id");

		const double expiry = at + lifetime_seconds;
		mark = mark_of(wearer);
		sim.sweep_special_ability(wearer, expiry);
		const std::vector<net::special_ability_state> expired = states_since(wearer, mark);
		check(expired.size() == 1 && expired[0].cause == net::special_ability_cause::expired &&
		          expired[0].phase == net::special_ability_phase::cooling &&
		          expired[0].remaining_ms == static_cast<std::uint32_t>(cooldown_ms) &&
		          std::abs(wearer.ability_ready_at - (expiry + cooldown_seconds)) < tolerance,
		      "special items E.1 / M2: the expiry hands over to the cooldown from the END of the window (cause expired)");
		at = expiry + 1.0;
		mark = mark_of(wearer);
		sim.handle_special_ability_request(wearer, net::special_ability_request{}, at);
		const std::vector<net::action_notice> cooling = notices_since(wearer, mark);
		check(cooling.size() == 1 && cooling[0].code == static_cast<std::uint16_t>(net::notice_code::special_ability_cooling) &&
		          cooling[0].subject_item_id == strike_item_id && cooling[0].required_value == static_cast<int>(cooldown_seconds) - 1,
		      "special items E.1: a request while cooling is notice 81 with 1199 s");

		// HB-0868: a swap reads the timer and never restarts it
		at += 1.0;
		const double cooling_left = wearer.ability_ready_at - at;
		mark = mark_of(wearer);
		sim.unequip_item(wearer, held(wearer, strike_row_id), unequip_cause::requested);
		sim.settle_special_items(wearer, at);
		give(wearer, second_strike_row_id, second_strike, location_equipped);
		wearer.special_items_stale = true;
		sim.settle_special_items(wearer, at);
		const std::vector<net::special_ability_state> swapped = states_since(wearer, mark);
		check(swapped.size() == 2 && swapped[0].cause == net::special_ability_cause::removed &&
		          swapped[1].cause == net::special_ability_cause::worn &&
		          swapped[1].phase == net::special_ability_phase::cooling &&
		          swapped[1].effect_id == chill_effect_id &&
		          swapped[1].remaining_ms ==
		              static_cast<std::uint32_t>(std::lround(cooling_left * units::milliseconds_per_second)) &&
		          swapped[1].remaining_ms < static_cast<std::uint32_t>(cooldown_ms),
		      std::format("special items E.1 / HB-0868: a swap keeps the running cooldown ({} states)", swapped.size()));
		sim.unequip_item(wearer, held(wearer, second_strike_row_id), unequip_cause::requested);
		wearer.inventory.erase(std::ranges::find(wearer.inventory, second_strike_row_id, &net::inventory_item::id));
		held(wearer, strike_row_id).location = location_equipped;
		held(wearer, strike_row_id).worn_slot = static_cast<std::uint8_t>(strike.equip_position);
		wearer.special_items_stale = true;
		sim.settle_special_items(wearer, at);

		// HB-0868: a re-entry restores the stored row onto the new session clock, the wall clock having run on
		constexpr double entry_now = 5.0;               // a fresh process's monotonic clock
		constexpr std::int64_t offline_ms = 100000;      // 100 s logged out
		constexpr std::int64_t entry_wall_ms = 2'000'000'000'000; // a fixed wall clock, so the sums are exact
		constexpr double one_ms_seconds = 0.001;                  // the stored row's resolution
		// as a fresh session after the restore: nothing resolved yet, no request on its clock
		const auto fresh_entry = [](client_session& session)
		{
			session.ability_effect_id = 0;
			session.ability_kind = 0;
			session.ability_item_row_id = 0;
			session.ability_item_id = 0;
			session.ability_item_came_off = false;
			session.ability_last_request.reset();
			session.special_items_stale = true;
		};
		const stored_ability_timer saved = special_ability_timer_row(wearer, at, entry_wall_ms);
		const double saved_left = wearer.ability_ready_at - at;
		restore_special_ability_timer(wearer, saved, entry_now, entry_wall_ms + offline_ms);
		const bool cooling_restored =
			saved.active_until_unix_ms == 0 && wearer.ability_active_until == 0.0 &&
			std::abs(wearer.ability_ready_at -
			         (entry_now + saved_left - static_cast<double>(offline_ms) / units::milliseconds_per_second)) <
				one_ms_seconds;
		fresh_entry(wearer);
		mark = mark_of(wearer);
		sim.settle_special_items(wearer, entry_now);
		const std::vector<net::special_ability_state> reentered = states_since(wearer, mark);
		check(cooling_restored && reentered.size() == 1 && reentered[0].cause == net::special_ability_cause::restored &&
		          reentered[0].phase == net::special_ability_phase::cooling &&
		          std::llabs(static_cast<std::int64_t>(reentered[0].remaining_ms) -
		                     (std::llround(saved_left * units::milliseconds_per_second) - offline_ms)) <= 1,
		      "special items HB-0868: a stored cooldown survives a re-entry with the remainder (offline time counted)");
		restore_special_ability_timer(wearer, saved, entry_now, saved.ready_at_unix_ms + 1);
		const bool offline_ready = wearer.ability_active_until == 0.0 && wearer.ability_ready_at == 0.0;
		restore_special_ability_timer(wearer, std::nullopt, entry_now, entry_wall_ms);
		const bool never_used_ready = wearer.ability_active_until == 0.0 && wearer.ability_ready_at == 0.0;
		fresh_entry(wearer);
		mark = mark_of(wearer);
		sim.settle_special_items(wearer, entry_now);
		const std::vector<net::special_ability_state> ready_entry = states_since(wearer, mark);
		check(offline_ready && never_used_ready && ready_entry.size() == 1 &&
		          ready_entry[0].phase == net::special_ability_phase::ready,
		      "special items HB-0868: logged out past ready_at (or never used) enters ready");
		constexpr std::int64_t window_left_ms = 30000;
		constexpr std::int64_t window_offline_ms = 10000;
		const stored_ability_timer mid_window{entry_wall_ms + window_left_ms, entry_wall_ms + window_left_ms + cooldown_ms};
		restore_special_ability_timer(wearer, mid_window, entry_now, entry_wall_ms + window_offline_ms);
		fresh_entry(wearer);
		mark = mark_of(wearer);
		sim.settle_special_items(wearer, entry_now);
		const std::vector<net::special_ability_state> window_entry = states_since(wearer, mark);
		const double window_end = entry_now + static_cast<double>(window_left_ms - window_offline_ms) /
		                                          units::milliseconds_per_second;
		check(window_entry.size() == 1 && window_entry[0].phase == net::special_ability_phase::active &&
		          window_entry[0].remaining_ms == static_cast<std::uint32_t>(window_left_ms - window_offline_ms) &&
		          special_ability_active(wearer, game::item_effect::ability_half_health_strike, entry_now) &&
		          std::abs(wearer.ability_ready_at - (window_end + cooldown_seconds)) < one_ms_seconds,
		      "special items HB-0868: an active window spans a re-entry; the rest is active, the cooldown after it");

		// User ruling 2026-11-04 (1999): taking it off mid-window ends the window; ready_at stays; re-wearing inside
		// the original window does not revive it
		const auto rewear_strike = [&]
		{
			held(wearer, strike_row_id).location = location_equipped;
			held(wearer, strike_row_id).worn_slot = static_cast<std::uint8_t>(strike.equip_position);
			wearer.special_items_stale = true;
		};
		const double kept_ready_at = wearer.ability_ready_at;
		double mid = entry_now + 1.0;
		unit_mark = sim.m_persistence.self_test_outgoing_units().size();
		sim.unequip_item(wearer, held(wearer, strike_row_id), unequip_cause::requested);
		sim.settle_special_items(wearer, mid);
		const std::vector<write_op> ended_ops = timer_ops(units_since(unit_mark));
		const bool removal_ended = wearer.ability_active_until == 0.0 && wearer.ability_ready_at == kept_ready_at &&
		                           ended_ops.size() == 1 && ended_ops[0].kind == write_kind::overwrite &&
		                           stored_ms(ended_ops[0], "active_until_unix_ms") == 0 &&
		                           stored_ms(ended_ops[0], "ready_at_unix_ms") > 0;
		mid += 1.0; // still inside the original window
		rewear_strike();
		mark = mark_of(wearer);
		sim.settle_special_items(wearer, mid);
		const std::vector<net::special_ability_state> rewear_states = states_since(wearer, mark);
		check(removal_ended && rewear_states.size() == 1 &&
		          rewear_states[0].phase == net::special_ability_phase::cooling &&
		          !special_ability_active(wearer, game::item_effect::ability_half_health_strike, mid),
		      std::format("special items HB-0868: removal mid-window ends it (row active 0, ready_at kept; {} ops) and "
		                  "re-wearing inside it does not revive it",
		                  ended_ops.size()));
		// the same item off and on again before a settle ends it too
		restore_special_ability_timer(wearer, mid_window, entry_now, entry_wall_ms + window_offline_ms);
		fresh_entry(wearer);
		sim.settle_special_items(wearer, entry_now);
		sim.unequip_item(wearer, held(wearer, strike_row_id), unequip_cause::requested);
		rewear_strike();
		sim.settle_special_items(wearer, entry_now + 1.0);
		const bool same_poll_ended = wearer.ability_active_until == 0.0;
		// a swap mid-window does not carry the window to the new item
		restore_special_ability_timer(wearer, mid_window, entry_now, entry_wall_ms + window_offline_ms);
		fresh_entry(wearer);
		sim.settle_special_items(wearer, entry_now);
		sim.unequip_item(wearer, held(wearer, strike_row_id), unequip_cause::requested);
		give(wearer, second_strike_row_id, second_strike, location_equipped);
		wearer.special_items_stale = true;
		mark = mark_of(wearer);
		sim.settle_special_items(wearer, entry_now + 1.0);
		const std::vector<net::special_ability_state> swap_states = states_since(wearer, mark);
		check(same_poll_ended && swap_states.size() == 1 && swap_states[0].effect_id == chill_effect_id &&
		          swap_states[0].phase == net::special_ability_phase::cooling &&
		          !special_ability_active(wearer, game::item_effect::ability_status_on_hit, entry_now + 1.0) &&
		          std::abs(wearer.ability_ready_at - kept_ready_at) < one_ms_seconds,
		      "special items HB-0868: a swap mid-window ends it (the new item cools, ready_at kept); off and on before a "
		      "settle ends it too");
		sim.unequip_item(wearer, held(wearer, second_strike_row_id), unequip_cause::requested);
		wearer.inventory.erase(std::ranges::find(wearer.inventory, second_strike_row_id, &net::inventory_item::id));
		rewear_strike();
		sim.settle_special_items(wearer, entry_now + 1.0);

		// entered with a live window and nothing worn: an equip inside the window comes back cooling
		sim.unequip_item(wearer, held(wearer, strike_row_id), unequip_cause::requested);
		restore_special_ability_timer(wearer, mid_window, entry_now, entry_wall_ms + window_offline_ms);
		fresh_entry(wearer);
		sim.settle_special_items(wearer, entry_now);
		const bool unworn_entry_ended = wearer.ability_active_until == 0.0 &&
		                                std::abs(wearer.ability_ready_at - kept_ready_at) < one_ms_seconds;
		rewear_strike();
		mark = mark_of(wearer);
		sim.settle_special_items(wearer, entry_now + 1.0);
		const std::vector<net::special_ability_state> unworn_states = states_since(wearer, mark);
		check(unworn_entry_ended && unworn_states.size() == 1 &&
		          unworn_states[0].phase == net::special_ability_phase::cooling &&
		          !special_ability_active(wearer, game::item_effect::ability_half_health_strike, entry_now + 1.0),
		      "special items HB-0868: entering with a live window and nothing worn ends it; an equip inside it cools");

		// a far-future row (a clock correction, an edited row) is capped to the worn effect, and rewritten
		constexpr std::int64_t ten_hours_ms = 36'000'000;
		const stored_ability_timer far_row{entry_wall_ms + ten_hours_ms, entry_wall_ms + 2 * ten_hours_ms};
		restore_special_ability_timer(wearer, far_row, entry_now, entry_wall_ms);
		fresh_entry(wearer);
		unit_mark = sim.m_persistence.self_test_outgoing_units().size();
		sim.settle_special_items(wearer, entry_now);
		const std::vector<write_op> cap_ops = timer_ops(units_since(unit_mark));
		check(std::abs(wearer.ability_active_until - (entry_now + lifetime_seconds)) < one_ms_seconds &&
		          std::abs(wearer.ability_ready_at - (entry_now + lifetime_seconds + cooldown_seconds)) < one_ms_seconds &&
		          cap_ops.size() == 1 && cap_ops[0].kind == write_kind::overwrite,
		      std::format("special items HB-0868: a far-future row caps to the worn effect's lifetime and cooldown and is "
		                  "rewritten ({} ops)",
		                  cap_ops.size()));

		// E.12: /abilityready clears the character's timer (cause gm_ready, the row removed); no second ready
		at = window_end + 5.0; // the capped window is still on
		sim.m_now_seconds = at;
		sim.sweep_special_ability(wearer, at); // the window's expiry is told before the command
		chat_commands::cmd_ability_ready command;
		game::chat_command_def command_def;
		command_def.id = static_cast<std::uint16_t>(chat_commands::chat_command_id::ability_ready);
		command_def.invoker = "abilityready";
		command_def.role_level = game::gm_role_level;
		command_def.parameters.push_back(game::chat_command_parameter_def{
			0, game::chat_value_kind::player_name, true, game::gm_role_level, "chatcmd.ability_ready.param.player", ""});
		const auto run = [&command, &command_def](chat_commands::chat_command_context& context,
		                                          std::vector<std::string> words)
		{
			std::vector<game::parsed_argument> args;
			const game::chat_command_parse_result parsed =
				game::validate_chat_command(words, command_def, game::gm_role_level, args);
			if (parsed.code != net::chat_command_notice::ok)
			{
				chat_commands::chat_command_result refused;
				refused.code = parsed.code;
				return refused;
			}
			return command.execute(context, args);
		};
		chat_commands::chat_command_context wearer_context{sim, wearer_character, 0, game::gm_role_level, "wearer"};
		chat_commands::chat_command_context foe_context{sim, foe_character, 0, game::gm_role_level, "foe"};
		mark = mark_of(wearer);
		unit_mark = sim.m_persistence.self_test_outgoing_units().size();
		const chat_commands::chat_command_result readied = run(wearer_context, {});
		sim.sweep_special_ability(wearer, at + 1.0);
		const std::vector<net::special_ability_state> gm_states = states_since(wearer, mark);
		const std::vector<write_op> gm_ops = timer_ops(units_since(unit_mark));
		unit_mark = sim.m_persistence.self_test_outgoing_units().size();
		const chat_commands::chat_command_result none_worn = run(foe_context, {});
		const std::vector<write_op> none_worn_ops = timer_ops(units_since(unit_mark));
		const auto removes_foe = [&none_worn_ops]
		{
			if (none_worn_ops.size() != 1 || none_worn_ops[0].kind != write_kind::remove)
			{
				return false;
			}
			const auto key = none_worn_ops[0].condition.find("character_id");
			return key != none_worn_ops[0].condition.end() && std::holds_alternative<std::int64_t>(key->second) &&
			       std::get<std::int64_t>(key->second) == foe_character;
		};
		check(removes_foe(),
		      "special items HB-0868: /abilityready with nothing worn still removes the character's row");
		const chat_commands::chat_command_result nobody = run(wearer_context, {"nobodyhere"});
		check(readied.code == net::chat_command_notice::ok &&
		          readied.args == std::vector<std::string>{"chatcmd.ability_ready.done"} && gm_states.size() == 1 &&
		          gm_states[0].cause == net::special_ability_cause::gm_ready &&
		          gm_states[0].phase == net::special_ability_phase::ready && wearer.ability_active_until == 0.0 &&
		          wearer.ability_ready_at == 0.0 && gm_ops.size() == 1 && gm_ops[0].kind == write_kind::remove &&
		          none_worn.args == std::vector<std::string>{"chatcmd.ability_ready.none"} &&
		          nobody.code == net::chat_command_notice::command_failed && !nobody.args.empty() &&
		          nobody.args[0] == "chatcmd.ability_ready.fail.player",
		      "special items E.12: /abilityready clears the timer and removes its row (cause 6, no second ready); none "
		      "worn and an absent player answer apart");

		// HB-0867: a broken worn ability item still holds the one-ability slot but is refused with notice 7
		at += 2.0;
		constexpr double broken_window_seconds = 30.0;
		wearer.ability_active_until = at + broken_window_seconds; // on when it breaks
		wearer.ability_ready_at = wearer.ability_active_until + cooldown_seconds;
		const double broken_ready_at = wearer.ability_ready_at;
		held(wearer, strike_row_id).current_durability = 0;
		wearer.special_items_stale = true;
		mark = mark_of(wearer);
		sim.settle_special_items(wearer, at);
		const std::vector<net::special_ability_state> broke_states = states_since(wearer, mark);
		check(wearer.ability_active_until == 0.0 && wearer.ability_ready_at == broken_ready_at &&
		          broke_states.size() == 1 && broke_states[0].cause == net::special_ability_cause::expired &&
		          broke_states[0].phase == net::special_ability_phase::cooling,
		      "special items HB-0868: a worn ability item broken mid-window ends it as a removal does (ready_at kept)");
		wearer.ability_ready_at = 0.0; // ready again, so the request below meets only the broken gate
		const std::optional<worn_ability> broken_worn = sim.worn_ability_of(wearer);
		const bool broken_holds_slot =
			broken_worn.has_value() && broken_worn->item->id == strike_row_id &&
			sim.equip_limit_breach(wearer, plate, net::inventory_item{.id = plate_row_id, .item_id = plate_item_id},
			                       game::equip_position::body) == ability_group_id;
		mark = mark_of(wearer);
		sim.handle_special_ability_request(wearer, net::special_ability_request{}, at);
		const std::vector<net::action_notice> broken_refused = notices_since(wearer, mark);
		check(broken_holds_slot && broken_refused.size() == 1 &&
		          broken_refused[0].code == static_cast<std::uint16_t>(net::notice_code::item_broken) &&
		          wearer.ability_active_until == 0.0,
		      "special items HB-0867: a broken worn ability item counts for E.2 in both readers but is refused with "
		      "notice 7, never switched on");
		held(wearer, strike_row_id).current_durability = held(wearer, strike_row_id).max_durability;

		// Removal clears the item (cause removed, phase none); a request then is notice 80
		at += 2.0;
		mark = mark_of(wearer);
		sim.unequip_item(wearer, held(wearer, strike_row_id), unequip_cause::requested);
		sim.settle_special_items(wearer, at);
		const std::vector<net::special_ability_state> removed = states_since(wearer, mark);
		mark = mark_of(wearer);
		sim.handle_special_ability_request(wearer, net::special_ability_request{}, at + 1.0);
		const std::vector<net::action_notice> no_item = notices_since(wearer, mark);
		check(removed.size() == 1 && removed[0].cause == net::special_ability_cause::removed &&
		          removed[0].phase == net::special_ability_phase::none && removed[0].effect_id == 0 &&
		          no_item.size() == 1 && no_item[0].code == static_cast<std::uint16_t>(net::notice_code::special_ability_none),
		      "special items E.1: the item coming off clears the ability; a request then is notice 80");
		held(wearer, strike_row_id).location = location_equipped;
		held(wearer, strike_row_id).worn_slot = static_cast<std::uint8_t>(strike.equip_position);
		wearer.special_items_stale = true;
		sim.settle_special_items(wearer, at + 2.0);

		// --- E.2: one ability item worn at a time - the special_ability uniqueness group since HB-0843 ---
		give(wearer, plate_row_id, plate, location_inventory);
		mark = mark_of(wearer);
		sim.handle_equip(wearer, net::equip_request{.row_id = plate_row_id});
		const std::vector<net::action_notice> refused = notices_since(wearer, mark);
		check(refused.size() == 1 && refused[0].code == static_cast<std::uint16_t>(net::notice_code::item_equip_limit) &&
		          refused[0].subject_item_id == plate_item_id && refused[0].required_value == ability_group_id &&
		          held(wearer, plate_row_id).location == location_inventory,
		      "special items E.2: a second ability item is refused with notice 29 naming it and the group");
		give(wearer, second_strike_row_id, second_strike, location_inventory);
		check(!sim.equip_limit_breach(wearer, second_strike, held(wearer, second_strike_row_id),
		                              game::equip_position::two_hand)
		           .has_value() &&
		          !sim.equip_limit_breach(wearer, sword, net::inventory_item{.id = sword_row_id, .item_id = sword_item_id},
		                                  game::equip_position::two_hand)
		               .has_value(),
		      "special items E.2: a same-slot swap of ability weapons is allowed, and so is any plain item");
		held(wearer, plate_row_id).location = location_equipped; // as a row written outside the game would load
		held(wearer, plate_row_id).worn_slot = static_cast<std::uint8_t>(plate.equip_position);
		const int saved_bag_limit = sim.m_ground.inventory_max;
		sim.m_ground.inventory_max = 0; // an over-limit bag still takes it: the worn row already counted
		write_unit shed_unit = atomic_unit(unit_equip);
		const int shed = sim.shed_unique_worn(wearer, shed_unit);
		sim.m_ground.inventory_max = saved_bag_limit;
		mark = mark_of(wearer);
		sim.settle_special_items(wearer, at + 3.0);
		const std::vector<net::action_notice> shed_notices = notices_since(wearer, mark);
		check(shed == 1 && held(wearer, strike_row_id).location == location_inventory &&
		          held(wearer, plate_row_id).location == location_equipped && shed_unit.ops.size() == 1 &&
		          shed_notices.size() == 1 &&
		          shed_notices[0].code == static_cast<std::uint16_t>(net::notice_code::unique_unequipped) &&
		          shed_notices[0].subject_item_id == strike_item_id && shed_notices[0].required_value == ability_group_id &&
		          wearer.ability_effect_id == break_effect_id,
		      "special items E.2: two worn at load keep the first in slot order (the plate); the other goes to the bag, "
		      "even over its limit, with notice 91 naming the group");

		// W.5: the worn glow follows build_worn's pieces
		const std::vector<std::uint8_t> glow = sim.build_worn_glow(wearer);
		check(glow.size() == sim.build_worn(wearer).size() && glow.size() == 1 && glow[0] == green,
		      "special items W.5: build_worn_glow names each worn piece's glow in build_worn's order");

		// --- E.3: the half-health strike ---
		foe.max_hp = sturdy_hp;
		foe.current_hp = struck_hp;
		at += between_swings;
		switch_on(wearer, strike_effect_id, game::item_effect::ability_half_health_strike, at);
		const int raised = half_health_strike_damage(wearer, foe, small_blow, at);
		const int big_kept = half_health_strike_damage(wearer, foe, struck_hp, at);
		switch_off(wearer);
		const int plain = half_health_strike_damage(wearer, foe, small_blow, at);
		check(raised == struck_hp / 2 && big_kept == struck_hp && plain == small_blow,
		      "special items E.3: while on, a blow on a 300 HP player deals at least 150; off, the blow is unchanged");
		switch_on(wearer, strike_effect_id, game::item_effect::ability_half_health_strike, at);
		pending_arrow shot;
		shot.attacker_id = wearer_id;
		shot.target_id = foe_id;
		shot.map_id = map_id;
		shot.raw_damage = small_blow;
		const int before_shot = foe.current_hp;
		sim.land_arrow(shot, at);
		const int shot_taken = before_shot - foe.current_hp;
		foe.current_hp = struck_hp;
		foe.gm_god = true;
		sim.land_arrow(shot, at);
		const int god_taken = struck_hp - foe.current_hp;
		foe.gm_god = false;
		switch_off(wearer);
		check(shot_taken >= struck_hp / 2 && god_taken == 0,
		      std::format("special items E.3: a landed shot takes at least half (took {}); god mode takes nothing ({})",
		                  shot_taken, god_taken));
		// A full arrow ward is a refusal: the floor does not raise its 0, and no chill rides it. The seeded Arrow
		// Protection stops 50%, so the rig installs a copy that stops all of it.
		const status_effect_definition* seeded_ward = sim.m_spells.status_of_name("arrow_protection");
		const status_effect_definition* arrow_ward = nullptr;
		if (seeded_ward != nullptr)
		{
			status_effect_definition full = *seeded_ward;
			full.id = full_ward_status_id;
			full.internal_name = "self_test_full_arrow_ward";
			for (status_effect_definition::damage_modifier& modifier : full.damage_modifiers)
			{
				modifier.protection_pct = game::magic_protection_pct_immune;
			}
			rig.spells.self_test_install_status(std::move(full));
			arrow_ward = rig.spells.status_of(full_ward_status_id);
		}
		active_status ward;
		ward.status_effect_id = arrow_ward != nullptr ? arrow_ward->id : 0;
		foe.current_hp = struck_hp;
		foe.statuses = {ward};
		const bool full_ward = arrow_ward != nullptr &&
		                       catalog_protection_scale(sim.m_spells, foe.statuses, game::ranged_pass_aspects()) <= 0.0;
		switch_on(wearer, strike_effect_id, game::item_effect::ability_half_health_strike, at);
		sim.land_arrow(shot, at);
		const int warded_taken = struck_hp - foe.current_hp;
		switch_on(wearer, chill_effect_id, game::item_effect::ability_status_on_hit, at);
		sim.land_arrow(shot, at);
		const bool warded_chill = std::ranges::any_of(foe.statuses, [&](const active_status& live)
		{ return live.status_effect_id == chilled->id; });
		switch_off(wearer);
		foe.statuses.clear();
		foe.current_hp = struck_hp;
		check(full_ward && warded_taken == 0 && !warded_chill,
		      std::format("special items E.3 / E.4: a shot a full arrow ward stops takes nothing ({}) and "
		                  "carries no chill",
		                  warded_taken));

		// --- E.4 / E.6: the chill lands once, and through the untouchable refusal at 0 damage ---
		foe.current_hp = sturdy_hp;
		foe.statuses.clear();
		switch_on(wearer, chill_effect_id, game::item_effect::ability_status_on_hit, at);
		wearer.ability_effect_id = chill_effect_id;
		sim.apply_ability_status(wearer, foe, at);
		const auto chill_of = [&](const client_session& session)
		{ return std::ranges::find(session.statuses, chilled->id, &active_status::status_effect_id); };
		const bool chilled_once = chill_of(foe) != foe.statuses.end();
		const double first_expiry = chilled_once ? chill_of(foe)->expires_at : 0.0;
		sim.apply_ability_status(wearer, foe, at + 1.0);
		const bool not_refreshed = chilled_once && chill_of(foe)->expires_at == first_expiry;
		check(chilled_once && not_refreshed &&
		          std::abs(first_expiry - (at + chill_seconds)) < tolerance,
		      "special items E.4: the chill lands for 30 s and is not reapplied while held");
		foe.statuses.clear();
		switch_on(foe, untouchable_effect_id, game::item_effect::ability_untouchable, at);
		const int hp_before_untouchable = foe.current_hp;
		sim.land_arrow(shot, at);
		check(foe.current_hp == hp_before_untouchable && chill_of(foe) != foe.statuses.end(),
		      "special items E.4 / M6: a shot refused by the untouchable ability does 0 damage and the chill still lands");
		switch_off(wearer);
		foe.statuses.clear();

		// --- E.6: what the untouchable ability refuses ---
		const health_source from_player{&wearer, wearer_id};
		const health_source from_creature{nullptr, creature_ucid};
		const auto taken = [&](const health_source& source, damage_delivery delivery)
		{
			const int before = foe.current_hp;
			static_cast<void>(sim.apply_health_delta(foe, -small_blow, source, nullptr, at, delivery));
			return before - foe.current_hp;
		};
		check(player_shields_blow(foe, &wearer, at) && !player_shields_blow(foe, nullptr, at) &&
		          !player_shields_blow(foe, &foe, at) && taken(from_player, damage_delivery::melee) == 0 &&
		          taken(from_player, damage_delivery::arrow) == 0 && taken(from_player, damage_delivery::spell) == 0 &&
		          taken(from_player, damage_delivery::field) == 0 &&
		          taken(from_player, damage_delivery::status_tick) == small_blow &&
		          taken(from_creature, damage_delivery::melee) == small_blow,
		      "special items E.6: a player's melee, shot, spell and field are refused; a status tick and a creature land");
		switch_off(foe);

		// --- E.5: the break ability breaks the striker's weapon; an indestructible one is untouched ---
		give(foe, sword_row_id, sword, location_equipped);
		switch_on(wearer, break_effect_id, game::item_effect::ability_break_attacker_weapon, at);
		sim.apply_ability_weapon_break(foe, wearer, at);
		const net::inventory_item& broken = held(foe, sword_row_id);
		const bool sword_broke = broken.current_durability == 0 && broken.location == location_inventory;
		give(foe, durable_row_id, durable, location_equipped);
		sim.apply_ability_weapon_break(foe, wearer, at);
		const bool durable_kept = held(foe, durable_row_id).location == location_equipped;
		// HB-0869: the aura follows the live window - protect (2) on a protect ability, attack (1) on a strike, 0 off
		constexpr auto aura_attack = static_cast<std::uint8_t>(net::special_ability_aura::attack);
		constexpr auto aura_protect = static_cast<std::uint8_t>(net::special_ability_aura::protect);
		const std::uint8_t protect_aura = world_runtime::ability_aura_of(wearer, at);
		switch_off(wearer);
		const std::uint8_t off_aura = world_runtime::ability_aura_of(wearer, at);
		switch_on(wearer, strike_effect_id, game::item_effect::ability_half_health_strike, at);
		const std::uint8_t attack_aura = world_runtime::ability_aura_of(wearer, at);
		switch_off(wearer);
		check(protect_aura == aura_protect && off_aura == 0 && attack_aura == aura_attack,
		      std::format("special items HB-0869: the aura is protect (2) while a protect window is active, 0 after it ends, "
		                  "attack (1) for a strike ({} / {} / {})",
		                  protect_aura, off_aura, attack_aura));
		// HB-0869: entering with a live window tells the wearer its aura, and the expiry then tells it 0
		const auto auras_since = [](const client_session& session, std::size_t since)
		{
			std::vector<std::uint8_t> auras;
			for (const net::message& sent : self_test_queued_messages(session, since))
			{
				if (const auto updated_message = net::entity_equipment_updated::deserialize(sent))
				{
					auras.push_back(updated_message->ability_aura);
				}
			}
			return auras;
		};
		switch_on(wearer, strike_effect_id, game::item_effect::ability_half_health_strike, at);
		wearer.ability_aura_sent = 0;
		mark = mark_of(wearer);
		sim.resend_own_ability_aura(wearer, at);
		const std::vector<std::uint8_t> entry_auras = auras_since(wearer, mark);
		mark = mark_of(wearer);
		sim.sweep_special_ability(wearer, at + lifetime_seconds + 1.0);
		const std::vector<std::uint8_t> expiry_auras = auras_since(wearer, mark);
		switch_off(wearer);
		wearer.ability_aura_sent = 0;
		check(entry_auras == std::vector<std::uint8_t>{aura_attack} && expiry_auras == std::vector<std::uint8_t>{0},
		      std::format("special items HB-0869: the wearer's entry copy carries the live aura (1) and the expiry sends "
		                  "aura 0 ({} / {} messages)",
		                  entry_auras.size(), expiry_auras.size()));
		check(sword_broke && durable_kept,
		      "special items E.5: the struck wearer's ability breaks the weapon and unequips it; max durability 0 is kept");

		// --- E.7: the Blood cut ---
		client_session& bleeder = foe;
		held(bleeder, durable_row_id).location = location_inventory;
		sim.recompute_max_pools(bleeder);
		const int base_max = bleeder.max_hp;
		bleeder.current_hp = base_max;
		give(bleeder, blood_row_id, blood, location_equipped);
		bleeder.special_items_stale = true;
		sim.settle_special_items(bleeder, at);
		const int cut_max = bleeder.max_hp;
		const int cut_current = bleeder.current_hp;
		sim.unequip_item(bleeder, held(bleeder, blood_row_id), unequip_cause::requested);
		sim.settle_special_items(bleeder, at);
		const double base_tick = regen_tick_points(base_max, regen_share, 0.0);
		const double cut_tick = regen_tick_points(cut_max, regen_share, 0.0);
		check(cut_max == base_max - base_max * blood_pct / game::percent_whole && cut_current == cut_max &&
		          bleeder.max_hp == base_max && bleeder.current_hp == cut_current &&
		          std::abs(cut_tick * base_max - base_tick * cut_max) < base_max,
		      std::format("special items E.7: a Blood weapon cuts max HP {} -> {} and clamps HP; off, the max returns and "
		                  "HP stays; the share-of-max tick follows ({:.2f} -> {:.2f})",
		                  base_max, cut_max, base_tick, cut_tick));

		// --- E.8 / E.9 / E.10: the weapon's own bonuses ---
		held(wearer, plate_row_id).location = location_inventory;
		give(wearer, storm_row_id, storm, location_equipped);
		const session_combat_profile storm_profile = sim.combat_profile_of(wearer);
		rig.sky.set_time01(noon);
		const int by_day = sim.day_night_damage_bonus(storm_profile);
		rig.sky.set_time01(midnight);
		const int at_night = sim.day_night_damage_bonus(storm_profile);
		session_combat_profile day_only = storm_profile;
		day_only.night_damage_bonus = 0;
		check(by_day == flat_bonus && at_night == flat_bonus && sim.day_night_damage_bonus(day_only) == 0,
		      "special items E.8: a day weapon adds +4 only by day, a night weapon only at night");
		npc demon = self_test_creature(creature_ucid, map_id, centre.x, centre.y + 1);
		demon.creature_id = demon_creature;
		npc other = demon;
		other.creature_id = other_creature;
		check(sim.category_scaled_damage(storm_profile, &demon, raw_hundred) == raw_hundred + category_pct &&
		          sim.category_scaled_damage(storm_profile, &other, raw_hundred) == raw_hundred &&
		          sim.category_scaled_damage(storm_profile, nullptr, raw_hundred) == raw_hundred,
		      "special items E.9: +20% against a creature in the category; none against another creature or a player");

		npc target_row = self_test_creature(creature_ucid, map_id, centre.x + reach_tiles, centre.y);
		target_row.entity.set_faction(game::faction::enemy);
		target_row.max_hp = sturdy_hp;
		target_row.current_hp = sturdy_hp;
		sim.add_npc(std::move(target_row), at);
		npc& target = *sim.find_npc(creature_ucid);
		const auto swings_at = [&](int tiles)
		{
			sim.self_test_place(target, centre.x + tiles, centre.y);
			at += between_swings;
			wearer.last_attack_seconds = 0.0;
			sim.handle_attack(wearer,
			                  net::attack_request{.target_id = creature_ucid,
			                                      .attack_type = attack_type_basic,
			                                      .stance = combat_stance,
			                                      .attack_modes = no_modes},
			                  at);
			const bool accepted = sim.m_pending_swings.contains(wearer_id);
			sim.m_pending_swings.erase(wearer_id);
			return accepted;
		};
		const bool storm_at_reach = swings_at(reach_tiles);
		const bool storm_past_reach = swings_at(reach_tiles + 1);
		held(wearer, storm_row_id).location = location_inventory;
		give(wearer, sword_row_id + 1, sword, location_equipped);
		const bool sword_at_two = swings_at(2);
		check(storm_profile.melee_reach_tiles == reach_tiles && storm_at_reach && !storm_past_reach && !sword_at_two,
		      "special items E.10: a 4-tile weapon swings at 4, not 5; a plain sword not at 2");

		// --- row 226: kind 33 on a type's own body slot; the load accepts the seeded special items ---
		const auto seeded = std::ranges::find_if(rig.items.definitions(), [](const auto& entry)
		                                         { return entry.second.item_name == "merien_plate_mail"; });
		bool plate_absorbs = false;
		if (seeded != rig.items.definitions().end())
		{
			client_session& armoured = foe;
			armoured.inventory.clear();
			give(armoured, plate_row_id + 1, seeded->second, location_equipped);
			const session_combat_profile armoured_profile = sim.combat_profile_of(armoured);
			constexpr int merien_body_absorb = 45;
			plate_absorbs =
				armoured_profile.defender.absorb_location[static_cast<std::size_t>(game::hit_location::body)] ==
					merien_body_absorb &&
				armoured_profile.defender.absorb_location[static_cast<std::size_t>(game::hit_location::legs)] == 0;
		}
		std::string seeded_fault;
		check(plate_absorbs && special_items_resolve(rig.items, rig.spells, rig.creatures, seeded_fault),
		      std::format("special items S.5b row 226: Merien plate absorbs 45 at the body only, and the seeded rows pass "
		                  "the boot checks ({})",
		                  seeded_fault));

		// --- S.6: the boot faults ---
		const auto faults_with = [&](std::array<int, game::item_effect_slot_count> effects, game::item_type type,
		                             int ammo_sub_type)
		{
			item_definition bad;
			bad.id = fault_item_id;
			bad.item_name = "self_test_special_fault";
			bad.equip_position = static_cast<int>(game::equip_position::two_hand);
			bad.item_type = static_cast<int>(type);
			bad.ammo_sub_type = ammo_sub_type;
			bad.is_equippable = true;
			bad.effect_ids = effects;
			rig.items.self_test_define(bad);
			std::string fault;
			const bool passed = special_items_resolve(rig.items, rig.spells, rig.creatures, fault);
			bad.effect_ids = {none, none, none, none};
			rig.items.self_test_define(bad);
			return !passed && !fault.empty();
		};
		constexpr int arrow_sub_type = 1;
		check(faults_with({strike_effect_id, chill_effect_id, none, none}, weapon, 0) &&
		          faults_with({day_effect_id, none, none, none}, armor, 0) &&
		          faults_with({reach_effect_id, none, none, none}, weapon, arrow_sub_type),
		      "special items S.6: two abilities on one item, a day bonus off a weapon and a reach on a bow are refused");
		// HB-0867: a 0 s status or a 0 percent category row is refused at resolve
		const auto faults_at_zero = [&](int effect_id)
		{
			const effect_definition kept = *rig.items.effect_of(effect_id);
			effect_definition zero = kept;
			zero.value_min = 0;
			zero.value_max = 0;
			rig.items.self_test_define_effect(zero);
			const bool refused = faults_with({effect_id, none, none, none}, weapon, 0);
			rig.items.self_test_define_effect(kept);
			return refused;
		};
		check(faults_at_zero(chill_effect_id) && faults_at_zero(category_effect_id),
		      "special items HB-0867: a kind 35 or 41 row with value 0 is refused at resolve");
		return check.ok();
	}

} // namespace hb::server

#endif
