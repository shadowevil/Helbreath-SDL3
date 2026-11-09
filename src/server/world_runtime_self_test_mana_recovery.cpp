#include "world_runtime.h"
#include "world_runtime_self_test_ids.h"

#include "shared/util/self_test.h"
#include "shared/util/units.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>

// HB-0846 / HB-0850: Mana Converting (kind 43) and the HP / MP / SP recovery kinds (44-46) - the profile sums, the
// converting funnel with its live cap, and the recovery percent the regen tick reads (item_affixes_contracts_h.md
// H.4, H.10). Debug builds only. Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	bool world_runtime::self_test_mana_recovery(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 6;
		constexpr std::uint32_t wearer_id = 0x7F000191;
		constexpr std::int64_t wearer_character = 9191;
		constexpr std::uint32_t creature_guid = creature_guid_base + 191;
		// effect and item ids fit a u16, clear of authored rows
		constexpr int converting_effect_id = 64191;
		constexpr int health_effect_id = 64192;
		constexpr int mana_effect_id = 64193;
		constexpr int stamina_effect_id = 64194;
		constexpr int body_item_id = 64291;
		constexpr int helm_item_id = 64292;
		constexpr int boots_item_id = 64293;
		constexpr int shield_item_id = 64294;
		constexpr std::uint64_t body_row_id = self_test_ids::mana_recovery_body_row_id;
		constexpr std::uint64_t helm_row_id = self_test_ids::mana_recovery_helm_row_id;
		constexpr std::uint64_t boots_row_id = self_test_ids::mana_recovery_boots_row_id;
		constexpr std::uint64_t shield_row_id = self_test_ids::mana_recovery_shield_row_id;
		constexpr int converting_value = 7;  // a v7 Mana Converting piece
		constexpr int recovery_step = 7;     // one recovery step is 7%
		constexpr int top_recovery = 21;     // v3
		constexpr int piece_durability = 100;
		constexpr int big_pool = 100000;
		constexpr int blow = 100;
		constexpr int small_blow = 5;
		constexpr int default_cap = 13;
		constexpr int low_cap = 5;
		constexpr double between_blows = 10.0;
		constexpr double full_set_pct = 112.0;
		constexpr double full_set_ratio = 2.12;
		constexpr double regen_share = 0.05;
		constexpr double tolerance = 1e-9;
		constexpr double first_blow_seconds = 1000.0; // a scripted clock, well past the arrival grace
		constexpr int regen_ticks = 4;
		constexpr int regen_pool_max = 1234;
		constexpr double regen_slack = 1.0 + 1e-6; // the carry holds under one point
		// seeded catalog rows the migrations 0205 / 0206 add (item_affixes_contracts_h.md H.2.3, H.7)
		constexpr int agile_affix_id = 5;
		constexpr int agile_price_pct = 371;
		constexpr int converting_v1_price_pct = 173;
		constexpr int mana_recovery_v1_price_pct = 393;
		constexpr int health_recovery_v3_price_pct = 447;

		const auto near = [](double a, double b) { return std::abs(a - b) <= tolerance; };

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const bool ready = rig.loaded && field.has_value() && maps.damage_allowed(field->identity.id);
		check(ready, "mana recovery: the catalogs load and the test ground allows damage");
		if (!ready)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const game::tile_coord centre = field->centre;

		const game::effect_trigger equip = game::effect_trigger::on_equip;
		const auto define_effect = [&rig, equip](int id, game::item_effect kind, int value)
		{
			effect_definition row;
			row.id = id;
			row.effect_name = std::format("self_test_mana_recovery_effect_{}", id);
			row.kind = static_cast<int>(kind);
			row.trigger = static_cast<int>(equip);
			row.value_min = value;
			row.value_max = value;
			rig.items.self_test_define_effect(row);
		};
		define_effect(converting_effect_id, game::item_effect::damage_to_mana, converting_value);
		define_effect(health_effect_id, game::item_effect::health_recovery_percent, top_recovery);
		define_effect(mana_effect_id, game::item_effect::mana_recovery_percent, recovery_step);
		define_effect(stamina_effect_id, game::item_effect::stamina_recovery_percent, recovery_step);

		constexpr int none = game::no_item_effect;
		const auto define_item = [&rig](int id, game::equip_position slot, game::item_type type, int effect_id)
		{
			item_definition def;
			def.id = id;
			def.item_name = std::format("self_test_mana_recovery_item_{}", id);
			def.equip_position = static_cast<int>(slot);
			def.item_type = static_cast<int>(type);
			def.is_equippable = true;
			def.max_durability = piece_durability;
			def.effect_ids = {effect_id, none, none, none};
			rig.items.self_test_define(def);
			return *rig.items.definition_of(id);
		};
		const item_definition body =
			define_item(body_item_id, game::equip_position::body, game::item_type::armor, converting_effect_id);
		const item_definition helm =
			define_item(helm_item_id, game::equip_position::head, game::item_type::armor, converting_effect_id);
		const item_definition boots =
			define_item(boots_item_id, game::equip_position::feet, game::item_type::clothing, health_effect_id);
		const item_definition shield =
			define_item(shield_item_id, game::equip_position::left_hand, game::item_type::armor, mana_effect_id);

		sim.m_clients.reserve(1); // the session is held by reference below
		client_session& wearer =
			sim.self_test_enter_player(wearer_id, wearer_character, field->identity, centre.x, centre.y);
		wearer.arrival_grace_until = 0.0;
		wearer.dead = false;
		wearer.max_hp = big_pool;
		wearer.max_mp = big_pool;
		wearer.max_sp = big_pool;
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
		const auto held = [&wearer](std::uint64_t row_id) -> hb::shared::net::inventory_item&
		{ return *std::ranges::find(wearer.inventory, row_id, &hb::shared::net::inventory_item::id); };

		// --- H.4.1: the profile sums over every worn, unbroken piece, shield and boots included ---
		give(body_row_id, body);
		check(sim.combat_profile_of(wearer).damage_to_mana_pct == converting_value,
		      "mana recovery H.4.1: one v7 Mana Converting piece sums 7");
		give(helm_row_id, helm);
		give(boots_row_id, boots);
		give(shield_row_id, shield);
		const session_combat_profile& profile = sim.combat_profile_of(wearer);
		check(profile.damage_to_mana_pct == 2 * converting_value &&
		          profile.recovery_pct[recovery_hp_index] == top_recovery &&
		          profile.recovery_pct[recovery_mp_index] == recovery_step &&
		          profile.recovery_pct[recovery_sp_index] == 0,
		      std::format("mana recovery H.4.1: two converting pieces sum 14; boots (HP) and a shield (MP) count, each "
		                  "pool alone (got {} / {} {} {})",
		                  profile.damage_to_mana_pct, profile.recovery_pct[recovery_hp_index],
		                  profile.recovery_pct[recovery_mp_index], profile.recovery_pct[recovery_sp_index]));
		held(helm_row_id).current_durability = 0;
		invalidate_combat_profile(wearer);
		check(sim.combat_profile_of(wearer).damage_to_mana_pct == converting_value,
		      "mana recovery H.4.1: a broken piece adds nothing");
		held(helm_row_id).current_durability = static_cast<std::uint16_t>(piece_durability);
		invalidate_combat_profile(wearer);

		// --- H.4.4: the recovery percent of each pool, and what it does to a tick ---
		check(near(sim.recovery_percent_of(wearer, game::stat_pool::hp), top_recovery) &&
		          near(sim.recovery_percent_of(wearer, game::stat_pool::mp), recovery_step) &&
		          near(sim.recovery_percent_of(wearer, game::stat_pool::sp), 0.0) &&
		          near(sim.recovery_percent_of(wearer, game::stat_pool::none), 0.0),
		      "mana recovery H.4.4: recovery_percent_of reads the pool's own sum, 0 for the others");
		const double plain = regen_tick_points(big_pool, regen_share, 0.0);
		const double geared = regen_tick_points(big_pool, regen_share, full_set_pct);
		check(std::abs(geared - plain * full_set_ratio) < tolerance,
		      "mana recovery H.4.4: +112% recovery gives exactly 2.12 times the tick's points");

		// --- H.4.2: the converting funnel ---
		const health_source from_creature{nullptr, creature_guid};
		double at = first_blow_seconds;
		const auto mp_gained = [&](int damage, damage_delivery delivery)
		{
			at += between_blows;
			wearer.current_hp = big_pool;
			wearer.current_mp = 0;
			static_cast<void>(sim.apply_health_delta(wearer, -damage, from_creature, nullptr, at, delivery));
			return wearer.current_mp;
		};
		// 14 summed: the config cap 13 applies where it is read
		check(mp_gained(blow, damage_delivery::melee) == default_cap && mp_gained(blow, damage_delivery::arrow) == default_cap &&
		          mp_gained(blow, damage_delivery::spell) == default_cap + 1,
		      "mana recovery H.4.2: pieces summing 14 convert at the cap of 13; a surviving spell hit adds 1");
		check(mp_gained(small_blow, damage_delivery::melee) == 0 && mp_gained(small_blow, damage_delivery::spell) == 1,
		      "mana recovery H.4.2: 5 damage at 13% is a truncated 0 for melee, the spell's +1 only for a spell");
		check(mp_gained(blow, damage_delivery::field) == 0 && mp_gained(blow, damage_delivery::status_tick) == 0 &&
		          mp_gained(blow, damage_delivery::other) == 0,
		      "mana recovery H.4.2: a field, a status tick and an untyped change convert nothing");
		sim.m_combat.damage_to_mana_cap_pct = low_cap;
		check(mp_gained(blow, damage_delivery::melee) == low_cap,
		      "mana recovery H.4.3: the cap read live (5) converts at 5 with no re-equip");
		sim.m_combat.damage_to_mana_cap_pct = default_cap;
		held(helm_row_id).current_durability = 0;
		invalidate_combat_profile(wearer);
		check(mp_gained(blow, damage_delivery::melee) == blow * converting_value / game::percent_whole,
		      "mana recovery H.4.2: the profile under the cap converts at its own sum (one piece, 7%)");
		held(helm_row_id).current_durability = static_cast<std::uint16_t>(piece_durability);
		invalidate_combat_profile(wearer);

		at += between_blows;
		wearer.current_hp = blow;
		wearer.current_mp = 0;
		static_cast<void>(sim.apply_health_delta(wearer, -blow, from_creature, nullptr, at, damage_delivery::melee));
		check(wearer.current_mp == 0, "mana recovery H.4.2: a lethal blow converts nothing");
		wearer.dead = false;
		wearer.current_hp = big_pool;
		check(mp_gained(0, damage_delivery::melee) == 0, "mana recovery H.4.2: a zero blow converts nothing");
		wearer.bot_god = true;
		check(mp_gained(blow, damage_delivery::melee) == 0,
		      "mana recovery H.4.2: a blow god mode lands as zero converts nothing");
		wearer.bot_god = false;

		// 1999 had no self exclusion in Effect_Damage_Spot (HGS:28147): a caster's own spell harm converts too
		const health_source from_self{&wearer, wearer_id};
		at += between_blows;
		wearer.current_hp = big_pool;
		wearer.current_mp = 0;
		static_cast<void>(sim.apply_health_delta(wearer, -blow, from_self, nullptr, at, damage_delivery::spell));
		check(wearer.current_mp == default_cap + 1,
		      "mana recovery H.4.2: a caster's own spell harm converts, as 1999's spot damage did");

		at += between_blows;
		wearer.current_hp = big_pool;
		wearer.current_mp = big_pool - 1;
		static_cast<void>(sim.apply_health_delta(wearer, -blow, from_creature, nullptr, at, damage_delivery::melee));
		check(wearer.current_mp == big_pool, "mana recovery H.4.2: converted mana clamps at max MP");

		// --- H.4.4: the multi-tick carry through regen_pool, with the shield's +7% on MP ---
		const double variety_before = sim.m_combat.regen_mp.tick_variety_percent;
		sim.m_combat.regen_mp.tick_variety_percent = 0.0; // every tick is the average share
		const regen_config& mp_config = sim.m_combat.regen_mp;
		if (mp_config.interval_ms > 0)
		{
			const double wait_seconds = mp_config.interval_ms / hb::shared::units::milliseconds_per_second;
			const double share = regen_average_share(mp_config, sim.stat_ramp(wearer.stats.spirit));
			const double points = regen_tick_points(regen_pool_max, share, recovery_step);
			wearer.max_mp = regen_pool_max;
			wearer.current_mp = 0;
			wearer.mp_regen = {};
			double clock = first_blow_seconds * 2.0;
			static_cast<void>(sim.regen_pool(wearer, game::stat_pool::mp, clock)); // seeds the clock
			for (int tick = 0; tick < regen_ticks; ++tick)
			{
				clock += wait_seconds + 1.0;
				static_cast<void>(sim.regen_pool(wearer, game::stat_pool::mp, clock));
			}
			const double exact = points * regen_ticks;
			check(std::abs(wearer.current_mp - exact) < regen_slack,
			      std::format("mana recovery H.4.4: {} ticks at +7% gain {} MP of {:.3f}; the fraction carries", regen_ticks,
			                  wearer.current_mp, exact));
		}
		sim.m_combat.regen_mp.tick_variety_percent = variety_before;

		// --- H.7, H.2.3: the seeded rows (an unseeded catalog fails these by name) ---
		const affix_definition* agile = rig.items.affix_by_ref("agile");
		const affix_definition* agile_by_id = rig.items.affix_by_ref(std::to_string(agile_affix_id));
		const affix_definition* agile_v1 = rig.items.affix_by_ref("agile_v1");
		check(agile != nullptr && agile->id == agile_affix_id && agile_by_id != nullptr &&
		          agile_by_id->id == agile_affix_id && agile_v1 != nullptr && agile_v1->id == agile_affix_id &&
		          rig.items.affix_by_ref("agile_v5") == nullptr,
		      "mana recovery H.7: --affix agile and --affix 5 resolve to affix 5, and agile_v5 is unknown");
		const auto price_of = [&rig](std::string_view name)
		{
			const affix_definition* affix = rig.items.affix_by_ref(name);
			return affix != nullptr ? affix->price_multiplier_pct : -1;
		};
		check(price_of("agile_v1") == agile_price_pct && price_of("mana_converting_v1") == converting_v1_price_pct &&
		          price_of("mana_recovery_v1") == mana_recovery_v1_price_pct &&
		          price_of("health_recovery_v3") == health_recovery_v3_price_pct,
		      std::format("mana recovery H.2.3: prices agile_v1 {}, mana_converting_v1 {}, mana_recovery_v1 {}, "
		                  "health_recovery_v3 {}",
		                  price_of("agile_v1"), price_of("mana_converting_v1"), price_of("mana_recovery_v1"),
		                  price_of("health_recovery_v3")));

		return check.ok();
	}

} // namespace hb::server

#endif // DEF_CLAUDE_TESTING
