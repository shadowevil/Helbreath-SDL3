#include "world_runtime.h"

#include "chat_commands/chat_command_manager.h"
#include "chat_commands/cmd_teleport.h"
#include "scripts/entity_modifiers.h"
#include "shared/db/connection.h"
#include "shared/game/appearance.h"
#include "shared/game/dialogue.h"
#include "shared/game/item.h"
#include "shared/game/ranged_attack.h"
#include "shared/game/shop.h"
#include "shared/game/spawn.h"
#include "shared/game/spell.h"
#include "shared/game/spell_magnitude.h"
#include "shared/net/protocol.h"
#include "shared/util/log.h"
#include "shared/util/password.h"
#include "shared/util/self_test.h"
#include "shared/util/units.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <functional>
#include <initializer_list>
#include <limits>
#include <memory>
#include <numeric>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

// The world runtime's self-tests: static members declared in world_runtime.h, called only from app.cpp's
// run_self_test. A test that stops being registered fails silently, so check run_self_test, not a count.

namespace hb::server
{

#ifdef DEF_CLAUDE_TESTING
	bool world_runtime::self_test_roll_group_pick()
	{
		hb::shared::util::self_test_checks check;

		// CREATE FOOD'S SHAPE: two create_item outcomes sharing one group at equal weight, plus an ungrouped
		// outcome that must be invisible to the pick.
		constexpr int food_group = 1;
		constexpr int meat_id = 10;
		constexpr int bread_id = 11;
		constexpr int ungrouped_id = 12;
		std::vector<spell_outcome_def> outcomes(3);
		outcomes[0].id = meat_id;
		outcomes[0].roll_group = food_group;
		outcomes[0].roll_weight = 1;
		outcomes[1].id = bread_id;
		outcomes[1].roll_group = food_group;
		outcomes[1].roll_weight = 1;
		outcomes[2].id = ungrouped_id;
		outcomes[2].roll_group = 0;
		outcomes[2].roll_weight = 1;

		// 50/50 is checked as boundaries: the ticket range is two values, each naming a different member.
		check(pick_roll_group_winner(outcomes, food_group, 1) == meat_id,
		      "roll_group: ticket 1 of 2 picks the first member");
		check(pick_roll_group_winner(outcomes, food_group, 2) == bread_id,
		      "roll_group: ticket 2 of 2 picks the second member");

		// AN UNGROUPED OUTCOME IS NEVER A CANDIDATE, whatever the ticket - it always applies, so it must not
		// be able to win (or lose) somebody else's pick.
		check(pick_roll_group_winner(outcomes, food_group, 1) != ungrouped_id &&
		          pick_roll_group_winner(outcomes, food_group, 2) != ungrouped_id,
		      "roll_group: an ungrouped outcome never wins a group");
		check(pick_roll_group_winner(outcomes, 99, 1) == 0, "roll_group: a group with no members picks nothing");

		// UNEQUAL WEIGHTS take a proportional slice of the range, and the boundary between them is exact.
		outcomes[0].roll_weight = 3;
		outcomes[1].roll_weight = 1;
		check(pick_roll_group_winner(outcomes, food_group, 1) == meat_id &&
		          pick_roll_group_winner(outcomes, food_group, 3) == meat_id,
		      "roll_group: weight 3 of 4 owns tickets 1-3");
		check(pick_roll_group_winner(outcomes, food_group, 4) == bread_id,
		      "roll_group: weight 1 of 4 owns ticket 4 alone");

		// WEIGHT 0 CAN NEVER WIN. Legal in the schema (the CHECK allows it) and it means "authored but
		// disabled", so it must occupy no part of the range at all rather than winning on ticket 1.
		outcomes[0].roll_weight = 0;
		outcomes[1].roll_weight = 2;
		check(pick_roll_group_winner(outcomes, food_group, 1) == bread_id &&
		          pick_roll_group_winner(outcomes, food_group, 2) == bread_id,
		      "roll_group: a weight-0 member never wins");

		// A GROUP WITH NO POSITIVE WEIGHT picks nothing rather than defaulting to its first member. The caller
		// skips the whole group in that case, and spell_service names the fault at boot.
		outcomes[1].roll_weight = 0;
		check(pick_roll_group_winner(outcomes, food_group, 1) == 0,
		      "roll_group: an all-zero-weight group picks nothing");

		return check.ok();
	}

	bool world_runtime::self_test_regen_share_model()
	{
		hb::shared::util::self_test_checks check;

		// The seeded numbers come from the parser, so this describes what a fresh server runs.
		const combat_config seeded = parse_combat_config(nlohmann::json::object());
		constexpr int stat_floor = hb::shared::net::character_stat_base;
		const int stat_cap = seeded.stat_cap_per;
		constexpr double tolerance = 1e-9;
		const auto near_equal = [](double a, double b) { return std::abs(a - b) <= tolerance; };

		// The ramp's three points: Spirit 10 is 0, the cap is 1, clamped beyond.
		check(near_equal(ramp_fraction(stat_floor, stat_floor, stat_cap), 0.0) &&
		          near_equal(ramp_fraction(stat_cap, stat_floor, stat_cap), 1.0) &&
		          near_equal(ramp_fraction(stat_floor - 5, stat_floor, stat_cap), 0.0) &&
		          near_equal(ramp_fraction(stat_cap + 5, stat_floor, stat_cap), 1.0),
		      "regen ramp: Spirit 10 is 0, the cap is 1, clamped at both ends");
		constexpr int authored_spirit_base = 10; // the refill-time table is authored "at Spirit 10"
		check(stat_floor == authored_spirit_base, "regen: the base stat the Spirit-10 refill time is authored at is 10");

		// THE MAX POOL WEIGHTS (HB-0853), pinned as authored.
		using weight_map = std::unordered_map<std::string, double>;
		check(seeded.max_hp.terms == weight_map{{"level", 3.0}, {"str", 2.0}, {"vit", 4.0}} &&
		          seeded.max_mp.terms == weight_map{{"int", 0.75}, {"level", 3.0}, {"mag", 4.0}, {"spi", 1.0}} &&
		          seeded.max_sp.terms ==
		              weight_map{{"agi", 0.5}, {"base", 9.0}, {"dex", 0.15}, {"level", 1.5}, {"str", 0.5}, {"vit", 0.025}},
		      "regen: the seeded max HP / MP / SP weights are the authored ones (max SP base 9, HB-0865)");

		// HB-0865: level 1 with every stat at 10 is 22 max SP (13.25 + 9 = 22.25, floored); no base leaves 13.
		constexpr int fresh_character_stat = hb::shared::net::character_stat_base; // a new character starts every stat here
		stat_block level_one_stats{};
		level_one_stats.strength = fresh_character_stat;
		level_one_stats.vitality = fresh_character_stat;
		level_one_stats.dexterity = fresh_character_stat;
		level_one_stats.intelligence = fresh_character_stat;
		level_one_stats.magic = fresh_character_stat;
		level_one_stats.spirit = fresh_character_stat;
		level_one_stats.agility = fresh_character_stat;
		level_one_stats.level = 1;
		pool_formula without_base = seeded.max_sp;
		without_base.terms.erase("base");
		constexpr int level_one_max_sp = 22;
		constexpr int level_one_max_sp_no_base = 13;
		check(seeded.max_sp.evaluate(level_one_stats) == level_one_max_sp &&
		          without_base.evaluate(level_one_stats) == level_one_max_sp_no_base,
		      "max pools: level 1, all stats 10 is 22 max SP with base 9, 13 without a base");

		// THE AUTHORED NUMBERS (HB-0853), pinned: a change to any is a design decision.
		constexpr int hp_interval_ms = 15000;
		constexpr int mp_interval_ms = 20000;
		constexpr int sp_interval_ms = 8000;
		check(seeded.regen_hp.interval_ms == hp_interval_ms && seeded.regen_mp.interval_ms == mp_interval_ms &&
		          seeded.regen_sp.interval_ms == sp_interval_ms &&
		          near_equal(seeded.regen_hp.empty_to_full_seconds, 220.0) &&
		          near_equal(seeded.regen_hp.empty_to_full_seconds_max_spirit, 180.0) &&
		          near_equal(seeded.regen_mp.empty_to_full_seconds, 200.0) &&
		          near_equal(seeded.regen_mp.empty_to_full_seconds_max_spirit, 180.0) &&
		          near_equal(seeded.regen_sp.empty_to_full_seconds, 120.0) &&
		          near_equal(seeded.regen_sp.empty_to_full_seconds_max_spirit, 120.0) &&
		          near_equal(seeded.regen_hp.tick_variety_percent, 15.0) &&
		          near_equal(seeded.regen_mp.tick_variety_percent, 50.0) &&
		          near_equal(seeded.regen_sp.tick_variety_percent, 50.0) &&
		          near_equal(seeded.hp_combat_pause_seconds, 3.0),
		      "regen: the seeded waits, refill times, variety and HP combat pause are the authored ones");

		const std::array<const regen_config*, 3> pools{&seeded.regen_hp, &seeded.regen_mp, &seeded.regen_sp};
		const double ramp_base = ramp_fraction(stat_floor, stat_floor, stat_cap);
		const double ramp_mid = ramp_fraction(stat_floor + (stat_cap - stat_floor) / 2, stat_floor, stat_cap);
		const double ramp_cap = ramp_fraction(stat_cap, stat_floor, stat_cap);
		bool spirit_ok = true;
		bool average_ok = true;
		bool variety_ok = true;
		for (const regen_config* pool : pools)
		{
			const double interval_seconds = pool->interval_ms / hb::shared::units::milliseconds_per_second;
			const double low_end = pool->empty_to_full_seconds;
			const double high_end = pool->empty_to_full_seconds_max_spirit;
			// Spirit 10 is the first time, the cap the second, half way is their mean.
			spirit_ok = spirit_ok && near_equal(regen_full_seconds(*pool, ramp_base), low_end) &&
			            near_equal(regen_full_seconds(*pool, ramp_cap), high_end) &&
			            near_equal(regen_full_seconds(*pool, ramp_mid), (low_end + high_end) / 2.0);
			// The average share is the wait over the refill, at Spirit 10 and at the cap.
			average_ok = average_ok && near_equal(regen_average_share(*pool, ramp_base), interval_seconds / low_end) &&
			             near_equal(regen_average_share(*pool, ramp_cap), interval_seconds / high_end);
			// The rolled share spans average x (1 -/+ variety), its middle is the average.
			const double average = regen_average_share(*pool, ramp_mid);
			const double variety = pool->tick_variety_percent / regen_percent_divisor;
			variety_ok = variety_ok && near_equal(regen_rolled_share(*pool, ramp_mid, 0.0), average * (1.0 - variety)) &&
			             near_equal(regen_rolled_share(*pool, ramp_mid, 1.0), average * (1.0 + variety)) &&
			             near_equal(regen_rolled_share(*pool, ramp_mid, 0.5), average) &&
			             regen_rolled_share(*pool, ramp_mid, 0.25) < regen_rolled_share(*pool, ramp_mid, 0.75);
		}
		check(spirit_ok, "regen: the refill time is the Spirit-10 value at Spirit 10, the cap value at the cap, the mean between");
		check(average_ok, "regen: a tick's average share is the wait over the refill time, at both Spirit ends");
		check(variety_ok, "regen: a tick's share spans average x (1 -/+ variety) and its middle is the average");

		// Zero variety is the average every time; a refill shorter than the wait is one whole pool per tick at most.
		regen_config flat = seeded.regen_hp;
		flat.tick_variety_percent = 0.0;
		regen_config instant = seeded.regen_hp;
		instant.empty_to_full_seconds = 1.0;
		instant.empty_to_full_seconds_max_spirit = 1.0;
		check(near_equal(regen_rolled_share(flat, ramp_base, 0.0), regen_rolled_share(flat, ramp_base, 1.0)) &&
		          near_equal(regen_average_share(instant, ramp_base), 1.0),
		      "regen: zero variety rolls the average, and a refill shorter than the wait caps at the whole pool");

		// The recovery multiplier scales a tick's points; 0 changes nothing.
		constexpr int pool_max = 1000;
		constexpr double share = 0.1;
		constexpr double recovery = 50.0;
		check(near_equal(regen_tick_points(pool_max, share, 0.0), pool_max * share) &&
		          near_equal(regen_tick_points(pool_max, share, recovery), pool_max * share * 1.5),
		      "regen: worn recovery of 50 percent makes a tick restore half as much again");

		// THE CARRY: a fraction below one waits for the next tick, so a small pool still fills.
		constexpr double quarter = 0.25; // exact in binary, so the sums are exact
		constexpr int quarter_ticks = 8;
		double carry = 0.0;
		int whole_total = 0;
		for (int tick = 0; tick < quarter_ticks; ++tick)
		{
			whole_total += regen_take_whole_points(carry, quarter);
		}
		double mixed_carry = 0.0;
		const int first_whole = regen_take_whole_points(mixed_carry, 0.75);
		const int second_whole = regen_take_whole_points(mixed_carry, 0.5);
		check(whole_total == 2 && near_equal(carry, 0.0) && first_whole == 0 && second_whole == 1 &&
		          near_equal(mixed_carry, 0.25),
		      "regen carry: 8 ticks of a quarter point pay 2 whole points, and 0.75 + 0.5 pays 1 and keeps 0.25");

		return check.ok();
	}

	bool world_runtime::self_test_regen_combat_pause(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 3;
		constexpr std::uint32_t player_id = 78;
		constexpr std::int64_t player_character = 178;
		constexpr std::uint32_t target_guid = creature_guid_base + 78;
		constexpr int creature_hp = 100'000;
		constexpr int pool_max = 1000;
		constexpr int pool_low = 100;
		constexpr int hp_start = 500;
		constexpr int blow = 5;
		constexpr double tolerance = 1e-6;
		const auto near_equal = [](double a, double b) { return std::abs(a - b) <= tolerance; };

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		const game::map_data* field_map = found_field.has_value() ? maps.map_of(found_field->identity.id) : nullptr;
		const bool ready = rig.loaded && found_field.has_value() && field_map != nullptr &&
		                   maps.damage_allowed(found_field->identity.id) &&
		                   !game::is_no_damage_tile(*field_map, found_field->centre.x, found_field->centre.y);
		check(ready, "regen combat pause: the catalogs load and the test ground allows damage");
		if (!ready)
		{
			return check.ok();
		}

		world_runtime& sim = *rig.sim;
		sim.m_clients.reserve(1); // the session is held by reference below
		const game::tile_coord centre = found_field->centre;
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, found_field->identity, centre.x, centre.y);
		npc placed = self_test_creature(target_guid, found_field->identity.id, centre.x + 1, centre.y);
		placed.max_hp = creature_hp;
		placed.current_hp = creature_hp;
		npc& target = sim.add_npc(std::move(placed), 0.0);
		player.arrival_grace_until = 0.0;
		player.dead = false;
		player.max_hp = pool_max;
		player.current_hp = hp_start;
		player.max_mp = pool_max;
		player.current_mp = pool_low;
		player.max_sp = pool_max;
		player.current_sp = pool_low;
		player.last_run_seconds = 0.0;
		check(player.entered, "regen combat pause: the test player is entered");

		constexpr double t_seed = 1000.0;
		constexpr double t_struck = 1006.0;
		constexpr double t_sp_tick = 1008.0;
		constexpr double t_combat_over = 1009.0;
		constexpr double t_still_waiting = 1016.0;
		constexpr double t_hp_tick = 1018.0;
		constexpr double t_mp_tick = 1020.0;
		const double hp_wait = sim.m_combat.regen_hp.interval_ms / hb::shared::units::milliseconds_per_second;
		const double mp_wait = sim.m_combat.regen_mp.interval_ms / hb::shared::units::milliseconds_per_second;
		const double sp_wait = sim.m_combat.regen_sp.interval_ms / hb::shared::units::milliseconds_per_second;
		const double pause = sim.m_combat.hp_combat_pause_seconds;

		// 1. THE SEED: the first visit sets each pool's due time one fixed wait ahead.
		sim.regen_players(t_seed);
		check(near_equal(player.hp_regen.due_seconds, t_seed + hp_wait) &&
		          near_equal(player.mp_regen.due_seconds, t_seed + mp_wait) &&
		          near_equal(player.sp_regen.due_seconds, t_seed + sp_wait),
		      "regen: the first visit seeds each pool one fixed wait ahead (HP 15 s, MP 20 s, SP 8 s)");

		// 2. A HEAL IS NOT COMBAT: a restorative change puts nobody in combat.
		static_cast<void>(sim.apply_health_delta(player, blow, health_source{}, nullptr, t_seed + 1.0,
		                                         damage_delivery::other));
		check(!world_runtime::in_combat(player, t_seed + 1.5) && player.combat_until_seconds == 0.0,
		      "regen pause: a heal does not put the player in combat");
		player.current_hp = hp_start;

		// 3. TAKING A BLOW opens the pause; HP's countdown (6 s into its 15 s wait) freezes, MP and SP run on.
		static_cast<void>(sim.apply_health_delta(player, -blow, sim.struck_by(target), nullptr, t_struck,
		                                         damage_delivery::melee));
		check(world_runtime::in_combat(player, t_struck + 0.5) && near_equal(player.combat_until_seconds, t_struck + pause),
		      "regen pause: taking a blow puts the player in combat for the authored seconds");
		const int hp_after_blow = player.current_hp;
		sim.regen_players(t_struck);
		check(near_equal(player.hp_regen.due_seconds, t_seed + hp_wait),
		      "regen pause: the visit the blow lands on has not eaten any of the countdown");
		const int sp_before = player.current_sp;
		const int mp_before = player.current_mp;
		sim.regen_players(t_sp_tick);
		check(player.current_sp > sp_before && player.current_mp == mp_before && player.current_hp == hp_after_blow &&
		          near_equal(player.hp_regen.due_seconds, t_seed + hp_wait + (t_sp_tick - t_struck)),
		      "regen pause: SP ticks inside combat, and HP's due time slides by the seconds spent in combat");
		sim.regen_players(t_combat_over);
		const double resumed_due = t_seed + hp_wait + pause;
		check(near_equal(player.hp_regen.due_seconds, resumed_due) && player.current_hp == hp_after_blow,
		      "regen pause: when combat ends HP resumes where it stopped (9 s of 15 s left), not from a fresh wait");
		sim.regen_players(t_still_waiting);
		check(player.current_hp == hp_after_blow && player.current_mp == mp_before,
		      "regen pause: past the unpaused due time HP still waits, MP not yet due");

		// 4. THE HP TICK: a share of max HP, then a fixed wait again.
		sim.regen_players(t_hp_tick);
		const regen_config& hp_config = sim.m_combat.regen_hp;
		const double ramp = sim.stat_ramp(player.stats.spirit);
		const int least = static_cast<int>(
			std::floor(regen_tick_points(pool_max, regen_rolled_share(hp_config, ramp, 0.0), 0.0)));
		const int most = static_cast<int>(
			std::floor(regen_tick_points(pool_max, regen_rolled_share(hp_config, ramp, 1.0), 0.0)));
		const int hp_gain = player.current_hp - hp_after_blow;
		check(hp_gain >= least && hp_gain <= most && near_equal(player.hp_regen.due_seconds, t_hp_tick + hp_wait),
		      std::format("regen: an HP tick restores {} (between {} and {}) and waits a fixed {} s again", hp_gain, least,
		                  most, hp_wait));
		sim.regen_players(t_mp_tick);
		check(player.current_mp > mp_before && near_equal(player.mp_regen.due_seconds, t_mp_tick + mp_wait),
		      "regen: MP ticked on its own 20 s wait, unmoved by the HP combat pause");

		// 5. DEALING DAMAGE, a damage-over-time tick on the player, and a debug harm.
		player.combat_until_seconds = 0.0;
		static_cast<void>(sim.apply_health_delta(target, -blow, sim.struck_by(player), nullptr, t_mp_tick + 10.0,
		                                         damage_delivery::melee));
		check(world_runtime::in_combat(player, t_mp_tick + 10.5), "regen pause: dealing damage puts the player in combat");
		player.combat_until_seconds = 0.0;
		static_cast<void>(sim.apply_health_delta(player, -blow, sim.struck_by(target), nullptr, t_mp_tick + 20.0,
		                                         damage_delivery::status_tick));
		check(world_runtime::in_combat(player, t_mp_tick + 20.5),
		      "regen pause: a damage-over-time tick on the player puts them in combat");
		player.combat_until_seconds = 0.0;
		static_cast<void>(sim.apply_health_delta(player, -blow, health_source{}, nullptr, t_mp_tick + 30.0,
		                                         damage_delivery::other));
		check(!world_runtime::in_combat(player, t_mp_tick + 30.5), "regen pause: a harm that struck nothing is not combat");
		sim.m_combat.hp_combat_pause_seconds = 0.0;
		static_cast<void>(sim.apply_health_delta(player, -blow, sim.struck_by(target), nullptr, t_mp_tick + 40.0,
		                                         damage_delivery::melee));
		check(!world_runtime::in_combat(player, t_mp_tick + 40.5), "regen pause: a pause of 0 seconds is no pause");
		sim.m_combat.hp_combat_pause_seconds = pause;

		// 6. THE CARRY AND THE CAP: a 10-point pool still fills, tick by tick, and never passes its max.
		constexpr int tiny_pool = 10;
		constexpr int tiny_ticks = 40;
		constexpr double tiny_start = 5000.0;
		player.max_mp = tiny_pool;
		player.current_mp = 0;
		player.mp_regen = {};
		player.combat_until_seconds = 0.0;
		sim.regen_players(tiny_start);
		bool never_over = true;
		for (int tick = 1; tick <= tiny_ticks; ++tick)
		{
			sim.regen_players(tiny_start + tick * mp_wait);
			never_over = never_over && player.current_mp <= tiny_pool;
		}
		check(never_over && player.current_mp == tiny_pool && near_equal(player.mp_regen.carry, 0.0),
		      "regen carry: a 10-point pool fills from empty through fractions and stops at its max");

		// 7. A FIGHT AFTER A LONG GAP between visits: the freeze starts at the first blow, never reaching back to the
		// last visit. HP is seeded at 9000 (due 9015), visited at 9005, struck at 9012, visited at 9013.
		constexpr double t_long_seed = 9000.0;
		constexpr double t_long_visit = 9005.0;
		constexpr double t_first_blow = 9012.0;
		constexpr double t_after_blow = 9013.0;
		constexpr double t_second_blow = 9014.0;
		constexpr double t_fight_over = 9018.0;
		constexpr double gap_into_combat = 1.0; // 9012 -> 9013: all the freeze the first visit may take
		player.max_hp = pool_max;
		player.current_hp = hp_start;
		player.hp_regen = {};
		player.combat_until_seconds = 0.0;
		player.combat_from_seconds = 0.0;
		sim.regen_players(t_long_seed);
		sim.regen_players(t_long_visit);
		static_cast<void>(sim.apply_health_delta(player, -blow, sim.struck_by(target), nullptr, t_first_blow,
		                                         damage_delivery::melee));
		sim.regen_players(t_after_blow);
		check(near_equal(player.hp_regen.due_seconds, t_long_seed + hp_wait + gap_into_combat) &&
		          near_equal(player.combat_from_seconds, t_first_blow),
		      "regen pause: a fight starting between two visits freezes only from the first blow, not the 7 s gap before it");

		// 8. REPEATED BLOWS extend the pause: the fight's start stays, its end moves; the whole fight is frozen once.
		static_cast<void>(sim.apply_health_delta(player, -blow, sim.struck_by(target), nullptr, t_second_blow,
		                                         damage_delivery::melee));
		check(near_equal(player.combat_from_seconds, t_first_blow) &&
		          near_equal(player.combat_until_seconds, t_second_blow + pause),
		      "regen pause: a second blow inside the pause keeps the fight's start and moves its end");
		const int hp_before_fight_end = player.current_hp;
		sim.regen_players(t_fight_over);
		check(near_equal(player.hp_regen.due_seconds, t_long_seed + hp_wait + (t_second_blow + pause - t_first_blow)) &&
		          player.current_hp == hp_before_fight_end,
		      "regen pause: a fight of 5 s (9012 to 9017) freezes the HP countdown for exactly 5 s in total");

		// 9. A DEAD PLAYER: HP neither ticks nor builds a carry (its clock stands still); MP and SP keep regenerating
		// and carrying while dead, as before (regen_players skips only HP for the dead).
		constexpr double t_dead_visit = 9100.0;
		constexpr double carry_marker = 0.3;
		player.dead = true;
		player.hp_regen.carry = carry_marker;
		const double hp_due_dead = player.hp_regen.due_seconds;
		player.max_mp = pool_max;
		player.current_mp = 0;
		player.mp_regen = {};
		sim.regen_players(t_dead_visit - hp_wait); // seeds MP's clock
		sim.regen_players(t_dead_visit + mp_wait);
		check(player.current_hp == hp_before_fight_end && near_equal(player.hp_regen.carry, carry_marker) &&
		          near_equal(player.hp_regen.due_seconds, hp_due_dead) && player.current_mp > 0,
		      "regen: a dead player's HP does not tick or carry, while MP still regenerates");
		player.dead = false;

		return check.ok();
	}

	bool world_runtime::self_test_multi_strike_footprint()
	{
		namespace game = hb::shared::game;

		hb::shared::util::self_test_checks check;

		// The predicate is the acceptance test: strike_count 1 with
		// scatter_radius 0 must stay non-multi-strike (unchanged rows).
		spell_outcome_def single;
		check(!is_multi_strike(single), "multi-strike: the default 1 strike / 0 scatter is NOT multi-strike");
		spell_outcome_def volley;
		volley.strike_count = 3;
		check(is_multi_strike(volley), "multi-strike: a strike_count above 1 is multi-strike");
		spell_outcome_def scattered;
		scattered.scatter_radius = 2;
		check(is_multi_strike(scattered), "multi-strike: a scatter_radius above 0 is multi-strike on its own");

		// The clip: the damaged area is max(scatter, splash) (PM, 2026-09-07).
		// Energy Strike (scatter 1, splash 1) must stay 3x3, driven from the corner.
		constexpr int anchor_x = 50;
		constexpr int anchor_y = 40;
		constexpr int scatter = 1;
		constexpr int splash = 1;
		const game::tile_coord anchor{anchor_x, anchor_y};
		std::vector<strike_point> strikes{{{anchor_x - scatter, anchor_y - scatter}, 0}};
		std::vector<game::tile_coord> tiles;
		std::vector<tile_source> tile_sources;
		collect_strike_footprint(strikes, splash, anchor, scatter, tiles, tile_sources);
		check(tiles.size() == 4, "multi-strike: a corner strike's 3x3 splash clips to 4 tiles inside a 3x3 box");
		// THE PARALLEL VECTOR IS A CONTRACT, not a convenience: the sweep indexes both with one subscript, so
		// a length that drifts is an out-of-range read on the very next tile rather than a wrong number.
		check(tile_sources.size() == tiles.size(),
		      "multi-strike: every footprint tile carries exactly one roll index");
		// The box is passed in, not closed over, so the helper cannot
		// agree with the old scatter-only rule by construction.
		const auto inside_box = [&](const std::vector<game::tile_coord>& list, int box_radius)
		{
			for (const game::tile_coord& tile : list)
			{
				if (tile.x < anchor_x - box_radius || tile.x > anchor_x + box_radius ||
				    tile.y < anchor_y - box_radius || tile.y > anchor_y + box_radius)
				{
					return false;
				}
			}
			return true;
		};
		check(inside_box(tiles, strike_box_radius(scatter, splash)),
		      "multi-strike: no clipped tile escapes the damage box");

		// Every strike of a full volley is checked together: three
		// corners plus the centre damage nine tiles and no more.
		tiles.clear();
		tile_sources.clear();
		strikes = {{{anchor_x - scatter, anchor_y - scatter}, 0},
		           {{anchor_x + scatter, anchor_y + scatter}, 1},
		           {{anchor_x + scatter, anchor_y - scatter}, 2},
		           {{anchor_x, anchor_y}, 3}};
		collect_strike_footprint(strikes, splash, anchor, scatter, tiles, tile_sources);
		check(inside_box(tiles, strike_box_radius(scatter, splash)),
		      "multi-strike: a whole volley's splash stays inside the damage box");
		// Every strike is represented in the roll indices, so the per-strike stagger and hit cap stay addressable.
		const auto threw_strike = [&tile_sources](int roll_index)
		{
			return std::any_of(tile_sources.begin(), tile_sources.end(),
			                   [roll_index](const tile_source& source)
			                   { return source.strike_index == roll_index; });
		};
		check(threw_strike(0) && threw_strike(3),
		      "multi-strike: the footprint names the first and last strike that produced it");
		// Exactly one direct tile per strike (user, 2026-09-07): four
		// strikes mark four direct entries, asserted as a count.
		const auto direct_count = [&tile_sources]
		{
			return std::count_if(tile_sources.begin(), tile_sources.end(),
			                     [](const tile_source& source) { return source.direct; });
		};
		check(direct_count() == static_cast<std::ptrdiff_t>(strikes.size()),
		      "multi-strike: every strike marks exactly one impact tile and the rest of its square is splash");

		// Overlaps are not deduplicated: two strikes on one tile apply twice, so a tight volley is not worth less.
		tiles.clear();
		tile_sources.clear();
		strikes = {{{anchor_x, anchor_y}, 0}, {{anchor_x, anchor_y}, 1}};
		collect_strike_footprint(strikes, 0, anchor, scatter, tiles, tile_sources);
		check(tiles.size() == 2, "multi-strike: two strikes on one tile stay two applications, not one");
		// AND THEY ARE TOLD APART, which since 2026-09-07 is the difference between two sprites and one: the
		// beat path draws per strike precisely because these two entries are no longer interchangeable.
		check(tile_sources.size() == 2 && tile_sources[0].strike_index != tile_sources[1].strike_index,
		      "multi-strike: two strikes on one tile keep their separate roll indices");
		// Both overlapping strikes are direct: distance 0 from each, so the tile takes full strength twice.
		check(tile_sources.size() == 2 && tile_sources[0].direct && tile_sources[1].direct,
		      "multi-strike: two strikes on one tile are two IMPACTS, not one impact and one splash");

		// The amendment itself (PM/user, 2026-09-07): Mass Lightning Arrow,
		// scatter 0 splash 1, spreads over the 3x3 (box is max(scatter, splash)).
		constexpr int scatter_none = 0;
		constexpr int splash_none = 0;
		constexpr int stacked_count = 3;
		constexpr int tiles_in_3x3 = 9;
		tiles.clear();
		tile_sources.clear();
		strikes = {{{anchor_x, anchor_y}, 0}, {{anchor_x, anchor_y}, 1}, {{anchor_x, anchor_y}, 2}};
		collect_strike_footprint(strikes, splash, anchor, scatter_none, tiles, tile_sources);
		check(tiles.size() == stacked_count * tiles_in_3x3,
		      "multi-strike: scatter 0 with splash 1 spreads every strike over the full 3x3");
		check(inside_box(tiles, strike_box_radius(scatter_none, splash)),
		      "multi-strike: a scatter-0 volley's damage box is its splash, not the one anchor tile");
		// AND THE STACK IS STILL A STACK. The spread is the half that was missing; it must be ADDED to
		// "multiple hits on a single tile", never traded for it, so the anchor still takes all N.
		check(std::count(tiles.begin(), tiles.end(), anchor) == stacked_count,
		      "multi-strike: scatter 0 still lands every strike on the anchor tile");

		// Splash 0 is the degenerate end: the box is max(0, 0), so N strikes damage the anchor N times only.
		tiles.clear();
		tile_sources.clear();
		collect_strike_footprint(strikes, splash_none, anchor, scatter_none, tiles, tile_sources);
		check(tiles.size() == stacked_count,
		      "multi-strike: scatter 0 with no splash damages the anchor tile alone");

		// The clip still bites at the widened box: a corner strike splashing 2 reaches 2 tiles, not 3.
		constexpr int wide_splash = 2;
		// x and y each run [anchor - scatter, anchor + wide_splash] - the far side is what the box clips.
		constexpr int clipped_span = 4;
		tiles.clear();
		tile_sources.clear();
		strikes = {{{anchor_x + scatter, anchor_y + scatter}, 0}};
		collect_strike_footprint(strikes, wide_splash, anchor, scatter, tiles, tile_sources);
		check(inside_box(tiles, strike_box_radius(scatter, wide_splash)),
		      "multi-strike: a splash wider than the scatter is still clipped, to the wider box");
		check(tiles.size() == clipped_span * clipped_span,
		      "multi-strike: a corner strike splashing 2 inside a 5x5 box covers 16 tiles, not 25");

		// No strikes (every one of them rolled off the map) damages nothing at all rather than falling back to
		// the anchor - the volley missed, and a footprint invented here would be damage nobody aimed.
		tiles.clear();
		tile_sources.clear();
		strikes.clear();
		collect_strike_footprint(strikes, splash, anchor, scatter, tiles, tile_sources);
		check(tiles.empty(), "multi-strike: a volley with no surviving strike damages nothing");

		// The authored stagger (strike_step_ms; reversed 2026-09-07):
		// the step separates strikes and the ramp rides under it.
		constexpr int ramp_ms = 200;
		constexpr int step_ms = 120;
		bool clamped = false;
		check(strike_beat_offset_ms(ramp_ms, 0, step_ms, clamped) == ramp_ms,
		      "stagger: the first strike is due at its tile's ramp and nothing more");
		check(strike_beat_offset_ms(ramp_ms, 3, step_ms, clamped) == ramp_ms + 3 * step_ms,
		      "stagger: strike i adds i x strike_step_ms on top of the ramp");
		check(!clamped, "stagger: an ordinary volley does not touch the wire ceiling");
		// A STEP OF 0 IS THE OLD BEHAVIOUR EXACTLY, which is the acceptance test for the reversal: every row
		// that does not author the column resolves byte-identically to what it did before.
		check(strike_beat_offset_ms(ramp_ms, 7, strike_step_none_ms, clamped) == ramp_ms,
		      "stagger: strike_step_ms 0 reproduces the derived-era offset for every strike");
		// THE CEILING, which is the half that cannot be seen in play: past it two strikes collapse onto one
		// offset, so the flag has to be raised rather than the schedule quietly flattening.
		clamped = false;
		check(strike_beat_offset_ms(ramp_ms, max_strike_count - 1, max_beat_offset_ms, clamped) ==
		          max_beat_offset_ms,
		      "stagger: a volley past the u16 ceiling clamps to it rather than wrapping");
		check(clamped, "stagger: hitting the ceiling is reported, not silent");

		return check.ok();
	}

	bool world_runtime::self_test_splash_damage_share()
	{
		hb::shared::util::self_test_checks check;

		// 100 is the identity: driven over a range, so a rounding change breaks it mid-band, not only at 0.
		bool identity = true;
		constexpr int identity_span = 200;
		for (int rolled = 0; rolled <= identity_span; ++rolled)
		{
			identity = identity && splash_scaled_magnitude(rolled, splash_damage_pct_full) == rolled;
		}
		check(identity, "splash: 100% returns every roll untouched");

		// 0 means no splash damage and the floor must not lift it;
		// the pair of assertions catches a wrong implementation.
		check(splash_scaled_magnitude(100, splash_damage_pct_none) == 0,
		      "splash: 0% pays nothing at all, whatever the roll");
		check(splash_scaled_magnitude(1, splash_damage_pct_none) == 0,
		      "splash: 0% is not lifted to the floor by a roll of 1");
		// A RESISTED HIT ROLLED 0 AND STAYS 0. It reaches this function like any other application, and the
		// floor would otherwise invent a point of damage out of a hit that was resisted outright.
		check(splash_scaled_magnitude(0, 50) == 0, "splash: a roll of 0 stays 0 and is never floored up");

		// The floor keeps a non-zero percentage of a non-zero roll paying at least one point (a 1-damage roll halved).
		check(splash_scaled_magnitude(1, 50) == splash_damage_floor,
		      "splash: a 1-damage roll at 50% pays 1, never 0");
		check(splash_scaled_magnitude(3, 1) == splash_damage_floor,
		      "splash: the smallest non-zero percentage still pays the floor");

		// Rounding is half away from zero, matching std::lround
		// elsewhere on the damage path (5 at 50% pays 3, 7 pays 4).
		check(splash_scaled_magnitude(5, 50) == 3, "splash: an exact half rounds away from zero (2.5 -> 3)");
		check(splash_scaled_magnitude(7, 50) == 4, "splash: an exact half rounds away from zero (3.5 -> 4)");
		check(splash_scaled_magnitude(8, 50) == 4, "splash: 50% of 8 is 4");
		check(splash_scaled_magnitude(10, 25) == 3, "splash: 25% of 10 rounds 2.5 up to 3");
		// A PERCENTAGE ABOVE 100 CANNOT REACH HERE - the loader clamps it - but if one ever did it must not
		// turn a splash into a harder hit than the impact it splashed from, which would invert the rule.
		check(splash_scaled_magnitude(10, 150) == 10, "splash: a percentage above 100 cannot exceed the roll");

		return check.ok();
	}

	bool world_runtime::self_test_status_tick_readout()
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr std::uint32_t victim_id = 8801;
		constexpr std::uint32_t source_id = 8802;
		constexpr int applied = 11;
		const hb::shared::net::spell_hit tick = make_status_tick_hit(victim_id, source_id, applied, false);

		check(tick.target_id == victim_id && tick.caster_id == source_id && tick.amount == applied &&
		          tick.killed == 0,
		      "status tick: the readout names the victim, the applier and the health ACTUALLY taken");
		// THE THREE DELIBERATE ZEROES. Each is an honest "no answer" and each would read as an oversight to a
		// later reader; a test is the only place that distinction survives.
		check(tick.cast_id == 0, "status tick: cast_id is 0 - a tick belongs to NO cast, and 0 already means "
		                         "that (m_next_cast_id starts at 1 for this reason)");
		check(tick.spell_id == 0, "status tick: spell_id is 0 - a status is not a spell, and the status "
		                          "catalogue is shared with items and potions");
		check(tick.element == static_cast<std::uint8_t>(game::damage_element::magic),
		      "status tick: element is 0, now named Magic - the status catalogue carries no element column, the "
		      "wards judge a tick as the Magic element, and the field is unread because spell_id is 0");
		// LANDED, NEVER RESISTED OR IMMUNE: the resist roll happened once, when the status was applied. A
		// `resisted` here would print the word instead of the number and lose the damage entirely.
		check(tick.result == static_cast<std::uint8_t>(game::spell_hit_result::landed) && tick.splash == 0,
		      "status tick: a tick always LANDED and is never splash - it has no footprint to be the edge of");
		check(make_status_tick_hit(victim_id, source_id, applied, true).killed == 1,
		      "status tick: a killing tick carries the killed flag, so the corpse retires the same way a "
		      "killing blow's does");
		const std::optional<hb::shared::net::spell_hit> trip =
			hb::shared::net::spell_hit::deserialize(tick.serialize());
		check(trip.has_value() && trip->target_id == victim_id && trip->caster_id == source_id &&
		          trip->amount == applied && trip->cast_id == 0,
		      "status tick: the message round-trips - the readout is a real spell_hit, not a shape that only "
		      "compiles");

		return check.ok();
	}

	bool world_runtime::self_test_step_occupancy()
	{
		hb::shared::util::self_test_checks check;
		// the occupancies are exact halves and quarters of a step window, so they compare exactly under a
		// tolerance far tighter than any rounding the caller then applies
		constexpr double tolerance = 1e-9;
		const auto near = [](double value, double expected) { return std::abs(value - expected) < tolerance; };

		// The step under test: (4,4) -> (5,4), running from t = 10 to t = 11.
		constexpr int from_x = 4;
		constexpr int from_y = 4;
		constexpr int dest_x = 5;
		constexpr int dest_y = 4;
		constexpr double started = 10.0;
		constexpr double ends = 11.0;
		const auto at = [&](int x, int y, double now)
		{ return step_occupancy(dest_x, dest_y, from_x, from_y, started, ends, x, y, now); };

		// Settled: a zero-length window (never moved, warped, spawned) reads as wholly on the destination, paying 1.
		check(near(step_occupancy(dest_x, dest_y, from_x, from_y, 0.0, 0.0, dest_x, dest_y, 500.0), 1.0),
		      "occupancy: a settled entity is wholly on its tile");
		check(near(step_occupancy(dest_x, dest_y, from_x, from_y, 0.0, 0.0, from_x, from_y, 500.0), 0.0),
		      "occupancy: a settled entity has left its origin entirely");

		// THE FOUR CASES OF 4.4b, as one rule.
		check(near(at(from_x, from_y, 10.0), 1.0), "occupancy: just leaving - the origin still holds all of it");
		check(near(at(dest_x, dest_y, 10.0), 0.0), "occupancy: just leaving - none of it has arrived yet");
		check(near(at(from_x, from_y, 10.25), 0.75) && near(at(dest_x, dest_y, 10.25), 0.25),
		      "occupancy: a quarter through - 0.75 behind, 0.25 ahead");
		check(near(at(from_x, from_y, 10.75), 0.25) && near(at(dest_x, dest_y, 10.75), 0.75),
		      "occupancy: three quarters through - 0.25 behind, 0.75 ahead");
		check(near(at(from_x, from_y, 11.0), 0.0) && near(at(dest_x, dest_y, 11.0), 1.0),
		      "occupancy: arrived - the origin pays nothing and the destination pays in full");
		check(near(at(from_x, from_y, 99.0), 0.0) && near(at(dest_x, dest_y, 99.0), 1.0),
		      "occupancy: long past the step, still wholly on the destination");

		// THE PROPERTY THAT MAKES IT SAFE: whatever the instant, an entity is worth exactly one full hit
		// spread over its two tiles. Nobody dodges a corridor by standing on a boundary and nobody pays twice.
		bool sums_to_one = true;
		for (int step = 0; step <= 100; ++step)
		{
			const double now = started + (ends - started) * (static_cast<double>(step) / 100.0);
			sums_to_one = sums_to_one && near(at(from_x, from_y, now) + at(dest_x, dest_y, now), 1.0);
		}
		check(sums_to_one, "occupancy: origin + destination == 1 at every point of the step");

		// A TILE THAT IS NEITHER END pays nothing, however far through the step the entity is.
		check(near(at(9, 9, 10.5), 0.0), "occupancy: an unrelated tile pays nothing");

		// Stale-origin guard: a snap that left an origin no longer one tile away contributes nothing.
		check(near(step_occupancy(dest_x, dest_y, 40, 40, started, ends, 40, 40, 10.5), 0.0),
		      "occupancy: a stale origin two tiles away is refused");

		return check.ok();
	}

	bool world_runtime::self_test_speed_composition()
	{
		namespace game = hb::shared::game;

		hb::shared::util::self_test_checks check;
		// Deliberately loose tolerance: this pins a rule and must not fail over a last-bit rounding difference.
		constexpr double tolerance = 1e-9;
		const auto near = [](double value, double expected) { return std::abs(value - expected) < tolerance; };

		// Compose a list exactly as gates_of does: start at normal, fold each status in, invert once.
		const auto scale_of = [](std::initializer_list<double> factors)
		{
			double composed = game::speed_modifier_factor_normal;
			for (const double factor : factors)
			{
				composed = fold_speed_factor(composed, factor);
			}
			return speed_scale_of(composed);
		};

		// The two numbers the live catalogue actually authors, and the ones a chilled player feels.
		constexpr double chill = 0.667;   // status_effects.speed_modifier_factor on Chill - the 1999 Frozen
		constexpr double haste = 1.5;     // what Haste (spells.md 4.50 item 17) would author, when it exists

		// NOTHING ON THE ENTITY is the case every un-statused entity in the world takes, and the one that must
		// cost nothing: an empty fold is exactly normal, so no cadence anywhere is multiplied by 1.0000001.
		check(near(scale_of({}), 1.0), "speed: no statuses composes to exactly normal");
		// A status that does not touch the column carries the 1.0 default and must be invisible here - a
		// poison tick has no opinion about speed and folding it in must not create one.
		check(near(scale_of({game::speed_modifier_factor_normal, game::speed_modifier_factor_normal}), 1.0),
		      "speed: statuses at the 1.0 default leave the pace alone");

		// ONE REDUCTION - the only case reachable in a running game today. 0.667 speed is 1.5x action time.
		check(near(scale_of({chill}), 1.0 / chill), "speed: one chill stretches actions to 1.5x");

		// ONE INCREASE ALONE, unreachable until Haste exists: it must actually take effect rather than being
		// clipped back to normal, which is what the pre-0078 integer column would have done to it.
		check(near(scale_of({haste}), 1.0 / haste), "speed: one haste alone shortens actions to two thirds");

		// AN INCREASE AND A REDUCTION - the user's ruling, and the case the whole change exists for. 1.5 *
		// 0.667 is 1.0005, so a hasted chill is a hair off normal rather than the slow winning outright.
		check(near(scale_of({haste, chill}), 1.0 / (haste * chill)),
		      "speed: a haste against a chill composes to ~normal");
		// AND IN THE OTHER ORDER, which is what makes "increase first, then reduction" a non-statement: a
		// product is commutative, so the rule needs no ordering pass and cannot acquire an order bug.
		check(near(scale_of({haste, chill}), scale_of({chill, haste})),
		      "speed: composition does not depend on the order statuses were applied");

		// Two reductions compound (user ruling): two 50% reductions are 0.25 speed, not 0.5.
		check(near(scale_of({0.5, 0.5}), 1.0 / 0.25), "speed: two 50% reductions compound to 0.25");
		check(near(scale_of({chill, chill}), 1.0 / (chill * chill)), "speed: two chills compound, and do not tie");

		// TWO INCREASES COMPOUND SYMMETRICALLY. Stated because an earlier rule made them select instead, so
		// this is the half of the reversal that is easy to forget to change. Nothing caps this direction.
		check(near(scale_of({haste, haste}), 1.0 / (haste * haste)), "speed: two hastes compound, and do not tie");

		// THE FLOOR, and it is the GAME RULE: two 50% slows land exactly on it, and a third must change
		// nothing at all rather than pushing on toward a standstill.
		check(near(scale_of({0.5, 0.5, 0.5}), 1.0 / game::speed_modifier_factor_composed_minimum),
		      "speed: a third 50% reduction cannot slow past the 0.25 floor");
		check(near(scale_of({0.5, 0.5, 0.5}), scale_of({0.5, 0.5})),
		      "speed: piling on more slows past the floor changes nothing");
		check(near(scale_of({0.5, 0.5, 0.5, 0.5, 0.5, 0.5}), 1.0 / game::speed_modifier_factor_composed_minimum),
		      "speed: six reductions still bottom out at the floor and no further");
		// THE FLOOR IS THE WHOLE SAFETY STORY, so the worst action time this can ever hand a cadence is a
		// finite 4x - there is no separate divisor guard to check because there is no divisor left to protect.
		check(near(scale_of({0.5, 0.5, 0.5}), 4.0), "speed: the slowest possible pace is 4x action time");
		// AND IT DOES NOT BITE ABOVE ITSELF: two chills compose to ~0.445, comfortably clear of 0.25, so the
		// floor must not be quietly rounding ordinary stacking up to it.
		check(scale_of({chill, chill}) < 1.0 / game::speed_modifier_factor_composed_minimum,
		      "speed: ordinary stacking above the floor is left alone");

		// A degenerate row cannot invert or stop the pace: the composed floor guards a bad row on an older database.
		const double zeroed = speed_scale_of(0.0);
		check(std::isfinite(zeroed) && near(zeroed, 4.0), "speed: a zero product floors rather than dividing by zero");
		const double negated = speed_scale_of(-1.0);
		check(std::isfinite(negated) && near(negated, 4.0), "speed: a negative product cannot invert the pace");

		return check.ok();
	}

	bool world_runtime::self_test_status_gate_composition()
	{
		hb::shared::util::self_test_checks check;

		// Rows 4.50 items 15, 16, 19 as data: Hold Person and Paralyze set blocks_move only, Inhibition Casting
		// blocks_cast. Names are the shipped ones (legacy world 0097); nothing reads them.
		status_effect_definition hold_person;
		hold_person.internal_name = "immobile";
		hold_person.blocks_move = true;
		hold_person.breaks_on_damage = true;

		status_effect_definition paralyze;
		paralyze.internal_name = "paralyzed";
		paralyze.blocks_move = true;
		// blocks_attack is deliberately 0 (SQL agent, 2026-09-08): the hold pair is gate-identical and differs only in
		// duration and breaks_on_damage (legacy world 0096).

		status_effect_definition inhibition;
		inhibition.internal_name = "inhibited";
		inhibition.blocks_cast = true;

		status_effect_definition berserk; // a boon: it gates nothing at all
		berserk.internal_name = "berserk";
		berserk.positive = true;

		const auto fold = [](std::initializer_list<const status_effect_definition*> statuses)
		{
			status_gates gates;
			for (const status_effect_definition* status : statuses)
			{
				gates = fold_action_gates(gates, *status);
			}
			return gates;
		};

		// NOTHING ON THE ENTITY gates nothing. The case every un-statused entity in the world takes.
		const status_gates none = fold({});
		check(!none.blocks_move && !none.blocks_attack && !none.blocks_cast && !none.blocks_pickup,
		      "gates: no statuses gates no action");

		// A boon gates nothing: a fold that let an all-default status
		// impose a gate would read as "sometimes you cannot move".
		const status_gates boon = fold({&berserk});
		check(!boon.blocks_move && !boon.blocks_attack && !boon.blocks_cast && !boon.blocks_pickup,
		      "gates: a status authoring no gate imposes none");

		// Hold Person gates movement only: a held player may still swing and
		// cast; widening it would turn the breakable hold into the absolute one.
		const status_gates held = fold({&hold_person});
		check(held.blocks_move && !held.blocks_attack && !held.blocks_cast && !held.blocks_pickup,
		      "gates: hold person stops movement and nothing else");

		// The pair is gate-identical, asserted as an equality; everything that separates them (30 s vs 15 s, breakable
		// vs absolute) is in duration and breaks_on_damage.
		const status_gates paralyzed = fold({&paralyze});
		check(paralyzed.blocks_move && !paralyzed.blocks_attack && !paralyzed.blocks_cast &&
		          !paralyzed.blocks_pickup,
		      "gates: paralyze stops movement and nothing else");
		check(paralyzed.blocks_move == held.blocks_move && paralyzed.blocks_attack == held.blocks_attack &&
		          paralyzed.blocks_cast == held.blocks_cast && paralyzed.blocks_pickup == held.blocks_pickup,
		      "gates: hold person and paralyze impose the SAME gates - they differ on breaks_on_damage");

		// INHIBITION CASTING TOUCHES ONLY THE CAST. A silence that also rooted its victim would be a hold
		// nobody authored, and the two spells are priced 26 INT apart precisely because they are not the same.
		const status_gates silenced = fold({&inhibition});
		check(!silenced.blocks_move && !silenced.blocks_attack && silenced.blocks_cast && !silenced.blocks_pickup,
		      "gates: inhibition casting stops casting and nothing else");

		// The fold ORs, not last-wins: two statuses each gating one thing must gate both.
		const status_gates both = fold({&hold_person, &inhibition});
		check(both.blocks_move && both.blocks_cast, "gates: two statuses compose by OR, not by last-wins");
		// AND A BOON CANNOT UNSET AN AFFLICTION'S GATE, in either order. A held, berserk player is still held.
		check(fold({&hold_person, &berserk}).blocks_move && fold({&berserk, &hold_person}).blocks_move,
		      "gates: a boon folded over a hold cannot release it, in either order");

		// The legacy world 0101 columns. cast_success_modifier_pct (folded with +=) is gone since 0106 moved Confusion to
		// disguises_factions; the fold is now uniformly OR, argued on fold_action_gates.
		status_effect_definition invisibility;
		invisibility.internal_name = "invisibility";
		invisibility.positive = true;
		invisibility.hides_from_enemies = true;

		status_effect_definition illusion_movement;
		illusion_movement.internal_name = "illusion_movement";
		illusion_movement.inverts_movement = true;

		// NOTHING ON THE ENTITY LEAVES BOTH AT NEUTRAL.
		check(!none.concealed && !none.inverts_movement,
		      "gates: no statuses conceals nobody and reverses nothing");

		// Each column reaches its own field and no other; each fold
		// asserts the fields it must not touch, catching a copy-paste.
		const status_gates hidden = fold({&invisibility});
		check(hidden.concealed && !hidden.inverts_movement && !hidden.blocks_move,
		      "gates: invisibility conceals and does nothing else");
		const status_gates reversed = fold({&illusion_movement});
		check(reversed.inverts_movement && !reversed.blocks_move && !reversed.concealed,
		      "gates: illusion movement reverses controls and does NOT immobilise");

		// A concealing boon carries nothing else, in a mixed fold (invisible, held, reversed controls).
		const status_gates mixed = fold({&invisibility, &illusion_movement, &hold_person});
		check(mixed.concealed && mixed.inverts_movement && mixed.blocks_move && !mixed.blocks_cast,
		      "gates: a mixed set composes each column independently");

		return check.ok();
	}

	bool world_runtime::self_test_chat_jumble()
	{
		hb::shared::util::self_test_checks check;

		// Confuse Language (#42): the properties pinned are the transport's
		// (byte cap, printable ASCII, non-empty), never what the letters are.
		const std::string spoken = "meet me at the north gate";

		const std::string jumbled = jumble_chat_text(spoken, 12345);
		check(jumbled.size() == spoken.size(), "chat jumble: the scrambled line is the same LENGTH");

		// Word boundaries survive and nothing else does, so the result
		// reads as somebody talking (the 1999 handler kept them too).
		bool spaces_match = true;
		bool nothing_else_survived = true;
		for (std::size_t i = 0; i < spoken.size(); ++i)
		{
			if ((spoken[i] == ' ') != (jumbled[i] == ' '))
			{
				spaces_match = false;
			}
			else if (spoken[i] != ' ' && (jumbled[i] < 'a' || jumbled[i] > 'z'))
			{
				nothing_else_survived = false;
			}
		}
		check(spaces_match, "chat jumble: spaces are preserved exactly, in place");
		check(nothing_else_survived, "chat jumble: every non-space byte becomes a lowercase ASCII letter");

		// The line is actually unreadable: a jumble that returned
		// its input would pass every property above and do nothing.
		check(jumbled != spoken, "chat jumble: the scrambled line is not the line that was spoken");

		// Seeded: the same seed gives the same bytes (one scramble reused
		// for every confused listener), a different seed different ones.
		check(jumble_chat_text(spoken, 12345) == jumbled, "chat jumble: the same seed gives the same result");
		check(jumble_chat_text(spoken, 999) != jumbled, "chat jumble: a different seed gives a different result");

		// Degenerate inputs (empty, all spaces) are safe by the loop's shape, not by a guard, so pin them.
		check(jumble_chat_text("", 1).empty(), "chat jumble: an empty line stays empty");
		check(jumble_chat_text("   ", 1) == "   ", "chat jumble: a line of only spaces is unchanged");

		return check.ok();
	}

	bool world_runtime::self_test_self_harm_rule()
	{
		namespace game = hb::shared::game;

		hb::shared::util::self_test_checks check;

		constexpr bool affliction = true;
		constexpr bool boon = false;
		const auto harms = [](game::outcome_kind kind, bool status_is_affliction)
		{
			return outcome_harms_subject(static_cast<int>(kind), status_is_affliction);
		};

		// The reported bug: "Cancellation still does not allow me to remove my own statuses" - the old self-skip tested
		// category, dropping every self-cast; stated as a rule.
		check(!harms(game::outcome_kind::remove_status, affliction),
		      "self-harm: remove_status is NEVER harm - this is the Cancellation self-cast fix");

		// THE TWO THAT ARE HARM BY CONSTRUCTION. Safe attack mode exists to stop these two landing on you and
		// your allies, and losing either would mean standing in your own Blizzard with safe mode on.
		check(harms(game::outcome_kind::damage, boon) && harms(game::outcome_kind::drain_pool, boon),
		      "self-harm: damage and drain_pool are harm whatever else is true");

		// apply_status is the one kind whose answer is in the row it names: a
		// self-ward lands with safe mode on, your own Blizzard's chill does not.
		check(!harms(game::outcome_kind::apply_status, boon),
		      "self-harm: applying a POSITIVE status to yourself is not harm - self-wards still work");
		check(harms(game::outcome_kind::apply_status, affliction),
		      "self-harm: applying an AFFLICTION to yourself is harm - safe mode still protects you");

		// Restoratives and grants are pinned as a group: a self-heal that never lands looks like a heal for zero.
		check(!harms(game::outcome_kind::heal, affliction) &&
		          !harms(game::outcome_kind::restore_pool, affliction) &&
		          !harms(game::outcome_kind::create_item, affliction) &&
		          !harms(game::outcome_kind::teleport, affliction) &&
		          !harms(game::outcome_kind::resurrect, affliction) &&
		          !harms(game::outcome_kind::scan_vitals, affliction) &&
		          !harms(game::outcome_kind::summon, affliction) && !harms(game::outcome_kind::none, affliction),
		      "self-harm: no restorative, grant, teleport, raise, scan, summon or cosmetic outcome is harm");

		// The status argument is read for apply_status and nothing else; asserted as an equality across both values.
		check(harms(game::outcome_kind::damage, affliction) == harms(game::outcome_kind::damage, boon) &&
		          harms(game::outcome_kind::heal, affliction) == harms(game::outcome_kind::heal, boon),
		      "self-harm: the status polarity is consulted ONLY for apply_status");

		// damage_durability is not harm on its own (a decision): the damage row beside it is what safe mode guards;
		// classifying both would decide twice.
		check(!harms(game::outcome_kind::damage_durability, affliction),
		      "self-harm: damage_durability leans on its companion damage row and is not classified as harm");

		// An unclassified kind is not harm, the direction that fails
		// loudly; defaulting to harm would silently skip every self-cast.
		constexpr int not_a_kind = 999;
		check(!outcome_harms_subject(not_a_kind, affliction),
		      "self-harm: an unclassified kind is not harm, so a new outcome fails VISIBLY and not silently");

		return check.ok();
	}

	bool world_runtime::self_test_damage_break_rule()
	{
		hb::shared::util::self_test_checks check;

		// The pair is the design (4.50 items 15-16): Hold Person longer (30 s) and breakable, Paralyze shorter (15 s)
		// and absolute; one column separates them.
		constexpr bool hold_person = true;   // status_effects.breaks_on_damage = 1
		constexpr bool paralyze = false;     // status_effects.breaks_on_damage = 0

		// A HARMFUL BLOW RELEASES THE BREAKABLE HOLD. The user's words: "Hold person released by damage".
		check(damage_breaks_status(-1, hold_person), "breaks_on_damage: a 1 hp blow releases hold person");
		check(damage_breaks_status(-999, hold_person), "breaks_on_damage: a lethal blow releases hold person");

		// AND NEVER THE ABSOLUTE ONE. "This is the one that does not release on damage" - the same blow, the
		// other row, the opposite answer.
		check(!damage_breaks_status(-1, paralyze), "breaks_on_damage: a blow does not release paralyze");
		check(!damage_breaks_status(-999, paralyze), "breaks_on_damage: a lethal blow does not release paralyze");

		// A HEAL IS NOT DAMAGE. Reachable in ordinary play the moment a healer stands next to a held ally, and
		// a positive delta that broke a hold would make Heal an accidental Cancellation.
		check(!damage_breaks_status(1, hold_person), "breaks_on_damage: a heal leaves hold person standing");
		check(!damage_breaks_status(999, hold_person), "breaks_on_damage: a large heal leaves hold person standing");

		// A zero delta is not damage: peace-stance and no-damage-zone
		// swings call apply_health_delta with 0, and must not break a hold.
		check(!damage_breaks_status(0, hold_person),
		      "breaks_on_damage: a zero blow (peace stance / no-damage zone) does not release a hold");
		check(!damage_breaks_status(0, paralyze), "breaks_on_damage: a zero blow does not release paralyze");

		// Same three-way reading as the cast cancel: both rules live in
		// apply_health_delta's harmful branch and must agree on "harmful".
		for (const int delta : {-5, 0, 5})
		{
			check(damage_breaks_status(delta, true) == (delta < 0),
			      "breaks_on_damage: the break agrees with the cast-cancel reading of the delta");
		}

		return check.ok();
	}

	bool world_runtime::self_test_action_break_rules()
	{
		hb::shared::util::self_test_checks check;

		// Three causes against three columns (legacy world 0104): pins a copy-paste that would read as "invisibility is
		// flaky". status_breaks_on maps cause to column, not WHEN it fires (the cast break moved to handle_spell_arm).
		status_effect_definition on_damage;
		on_damage.breaks_on_damage = true;
		status_effect_definition on_cast;
		on_cast.breaks_on_cast = true;
		status_effect_definition on_attack;
		on_attack.breaks_on_attack = true;

		check(status_breaks_on(on_damage, status_break_cause::damage) &&
		          !status_breaks_on(on_damage, status_break_cause::cast) &&
		          !status_breaks_on(on_damage, status_break_cause::attack),
		      "action breaks: breaks_on_damage answers the damage cause (a harmful blow landed) and ONLY it");
		check(!status_breaks_on(on_cast, status_break_cause::damage) &&
		          status_breaks_on(on_cast, status_break_cause::cast) &&
		          !status_breaks_on(on_cast, status_break_cause::attack),
		      "action breaks: breaks_on_cast answers the cast cause (the wind-up STARTED, not the cast spent) "
		      "and ONLY it");
		check(!status_breaks_on(on_attack, status_break_cause::damage) &&
		          !status_breaks_on(on_attack, status_break_cause::cast) &&
		          status_breaks_on(on_attack, status_break_cause::attack),
		      "action breaks: breaks_on_attack answers the attack cause (the swing committed) and ONLY it");

		// The default row breaks on nothing, as an unmigrated hb_world and every pre-0104 status do.
		const status_effect_definition unbreakable;
		check(!status_breaks_on(unbreakable, status_break_cause::damage) &&
		          !status_breaks_on(unbreakable, status_break_cause::cast) &&
		          !status_breaks_on(unbreakable, status_break_cause::attack),
		      "action breaks: a row authoring none of the three columns is ended by no action at all");

		// Invisibility (user, 2026-09-08): breaks on spell cast, attacking, damage or Detect Invisibility (a
		// remove_status outcome, no column); the cast half means the wind-up.
		status_effect_definition invisible;
		invisible.breaks_on_damage = true;
		invisible.breaks_on_cast = true;
		invisible.breaks_on_attack = true;
		check(status_breaks_on(invisible, status_break_cause::damage) &&
		          status_breaks_on(invisible, status_break_cause::cast) &&
		          status_breaks_on(invisible, status_break_cause::attack),
		      "action breaks: a row authoring all three columns is ended by every one of the three causes");

		// The columns are independent: attack fires at the swing commit and cast
		// a whole wind-up earlier, so one row must be able to want only one.
		status_effect_definition blade_only;
		blade_only.breaks_on_attack = true;
		check(!status_breaks_on(blade_only, status_break_cause::cast) &&
		          status_breaks_on(blade_only, status_break_cause::attack),
		      "action breaks: cast and attack are independently authorable, not one collapsed flag");

		// An out-of-range cause breaks nothing: a carelessly added fourth cause must leave statuses standing.
		constexpr int not_a_cause = 99;
		check(!status_breaks_on(invisible, static_cast<status_break_cause>(not_a_cause)),
		      "action breaks: an unrecognised cause ends nothing, even on a row that breaks on all three");

		return check.ok();
	}

	bool world_runtime::self_test_indefinite_status_lifetime()
	{
		hb::shared::util::self_test_checks check;

		// A status that holds until something ends it (user, 2026-09-08): the sweep compared expires_at <= now and
		// swept an indefinite status (sentinel 0.0) within one 2 ms poll, so the spell did nothing.
		constexpr double now = 1234.5;
		constexpr double indefinite = status_indefinite_expiry;

		check(!status_expired(indefinite, now), "indefinite status: the sentinel has NOT expired at any time");
		check(!status_expired(indefinite, 0.0), "indefinite status: nor at time zero, before the loop moves");
		check(!status_expired(indefinite, 1.0e9),
		      "indefinite status: nor after a world has been up for thirty years");

		// A timed status is unchanged on both sides of its deadline:
		// the sentinel test must not make every status immortal.
		check(!status_expired(now + 1.0, now), "timed status: one still running has not expired");
		check(status_expired(now - 0.001, now), "timed status: one a millisecond past its deadline has");
		check(status_expired(now, now), "timed status: expiry is inclusive at the deadline, as it always was");

		// A negative expires_at is treated as the sentinel (<= 0,
		// not == 0), so no small negative float can delete a status.
		check(!status_expired(-1.0, now), "indefinite status: a negative expiry reads as the sentinel, not as long past");

		// expiry_outlasts: the sentinel sorts below every real deadline but means later than all; a 60 s reapply must
		// not put a clock on indefinite Invisibility.
		check(!expiry_outlasts(now + 60.0, indefinite),
		      "indefinite status: a TIMED reapply never shortens an indefinite one to its own deadline");
		check(!expiry_outlasts(indefinite, indefinite),
		      "indefinite status: an indefinite reapply over an indefinite status changes nothing");
		check(expiry_outlasts(indefinite, now + 60.0),
		      "indefinite status: an INDEFINITE reapply lifts the clock off a timed status");

		// AND THE ORDINARY TIMED CASE IS UNTOUCHED - the never-shorten rule refresh and stack have always had.
		check(expiry_outlasts(now + 60.0, now + 30.0), "timed status: a longer reapply extends a shorter one");
		check(!expiry_outlasts(now + 30.0, now + 60.0), "timed status: a shorter reapply never cuts a longer one");
		check(!expiry_outlasts(now + 30.0, now + 30.0), "timed status: an identical reapply is not a change");

		return check.ok();
	}

	bool world_runtime::self_test_summon_placement_search()
	{
		hb::shared::util::self_test_checks check;

		// Where a conjured body goes (user, 2026-09-08): driven with synthetic predicates because walling a player in,
		// or the last-free-tile race, cannot be built in play.
		constexpr int origin_x = 50;
		constexpr int origin_y = 50;
		constexpr int radius = 3;
		int x = 0;
		int y = 0;

		// OPEN GROUND: something adjacent, never the origin. THE ORIGIN IS THE WHOLE BUG - the summoner is
		// standing on it - so "not the origin" is the single assertion this function was written for.
		const auto anything = [](int, int) { return true; };
		check(find_free_tile_near(origin_x, origin_y, radius, anything, x, y),
		      "summon placement: open ground finds a tile");
		check(!(x == origin_x && y == origin_y),
		      "summon placement: the summoner's OWN tile is never chosen - the bug this search exists to fix");
		check(std::max(std::abs(x - origin_x), std::abs(y - origin_y)) == 1,
		      "summon placement: on open ground the tile is ADJACENT - nearest ring first, not merely inside "
		      "the radius");

		// NEAREST FIRST, PROVEN AGAINST A REAL OBSTACLE rather than against an empty map. The whole ring at
		// distance 1 is refused, so the answer must come from ring 2 and must not skip past it to ring 3.
		const auto ring_one_blocked = [](int tile_x, int tile_y)
		{
			return std::max(std::abs(tile_x - origin_x), std::abs(tile_y - origin_y)) > 1;
		};
		check(find_free_tile_near(origin_x, origin_y, radius, ring_one_blocked, x, y),
		      "summon placement: a blocked adjacent ring does not refuse the summon");
		check(std::max(std::abs(x - origin_x), std::abs(y - origin_y)) == 2,
		      "summon placement: it steps out exactly one ring, not to the edge of the radius");

		// Boxed in: every tile refused, so the search says no rather than placing a creature in a wall or on its
		// summoner (refused before mana is spent).
		const auto nothing = [](int, int) { return false; };
		check(!find_free_tile_near(origin_x, origin_y, radius, nothing, x, y),
		      "summon placement: a boxed-in summoner is refused rather than placed anywhere");

		// The answer is always inside the radius: a ring walk one past its bound would conjure through walls.
		const auto far_away_only = [](int tile_x, int tile_y)
		{
			return std::max(std::abs(tile_x - origin_x), std::abs(tile_y - origin_y)) == radius;
		};
		check(find_free_tile_near(origin_x, origin_y, radius, far_away_only, x, y) &&
		          std::max(std::abs(x - origin_x), std::abs(y - origin_y)) == radius,
		      "summon placement: the search reaches the last ring and stops there");
		check(!find_free_tile_near(origin_x, origin_y, radius - 1, far_away_only, x, y),
		      "summon placement: a smaller radius never reaches a tile outside it");

		// A non-positive radius searches nothing: starting the ring walk at 0 would place the creature on the summoner.
		check(!find_free_tile_near(origin_x, origin_y, 0, anything, x, y),
		      "summon placement: radius 0 searches nothing at all and never falls back to the origin tile");
		check(!find_free_tile_near(origin_x, origin_y, -1, anything, x, y),
		      "summon placement: a negative radius searches nothing either");

		// Deterministic: the same map gives the same tile, which makes the boxed-in case reproducible; one body per
		// tile already stops a second summon taking a place.
		int repeat_x = 0;
		int repeat_y = 0;
		check(find_free_tile_near(origin_x, origin_y, radius, ring_one_blocked, x, y) &&
		          find_free_tile_near(origin_x, origin_y, radius, ring_one_blocked, repeat_x, repeat_y) &&
		          x == repeat_x && y == repeat_y,
		      "summon placement: the search is deterministic - the same ground answers the same tile");

		return check.ok();
	}

	bool world_runtime::self_test_landing_tile_search()
	{
		hb::shared::util::self_test_checks check;

		// Two players must never occupy the same tile (user, 2026-09-15): synthetic predicates; resolve_landing_tile is
		// shared by world entry, warp, revive, recall and stand-up.
		constexpr int spawn_x = 130;
		constexpr int spawn_y = 37;
		constexpr int radius = 30; // tile_recovery_radius_tiles - pinned to the real ceiling, not a stand-in
		int x = 0;
		int y = 0;

		// THE COMMON CASE PAYS NO SEARCH AT ALL: an unoccupied tile is handed back exactly as given, not the
		// first ring around it - resolve_landing_tile must not go looking when there is nothing to find.
		const auto always_free = [](int, int) { return true; };
		check(resolve_landing_tile(spawn_x, spawn_y, radius, always_free, x, y) && x == spawn_x && y == spawn_y,
		      "landing tile: an unoccupied tile is used as-is, no search needed");

		// OCCUPIED: only the spawn tile itself is taken. The search must step off it onto the nearest ring
		// rather than refuse or, worse, hand the tile out anyway.
		const auto only_spawn_taken = [](int cx, int cy) { return !(cx == spawn_x && cy == spawn_y); };
		check(resolve_landing_tile(spawn_x, spawn_y, radius, only_spawn_taken, x, y) &&
		          !(x == spawn_x && y == spawn_y),
		      "landing tile: a taken tile is never handed out - the search steps off it");
		check(std::max(std::abs(x - spawn_x), std::abs(y - spawn_y)) == 1,
		      "landing tile: the nearest free ring is used, not a further one");

		// BOXED IN: nothing anywhere is free - refuse, the same way an unresolvable spawn already does, rather
		// than placing a second body on the one tile that IS free (there is none here).
		const auto nothing_free = [](int, int) { return false; };
		check(!resolve_landing_tile(spawn_x, spawn_y, radius, nothing_free, x, y),
		      "landing tile: a fully boxed-in tile is refused rather than handed out anyway");

		// Refusal is bounded at exactly the configured radius (user, 2026-09-15: refuse only when nothing within 30
		// tiles is free): free ground one ring past must still be refused.
		const auto free_just_past_radius = [](int cx, int cy)
		{ return std::max(std::abs(cx - spawn_x), std::abs(cy - spawn_y)) > radius; };
		check(!resolve_landing_tile(spawn_x, spawn_y, radius, free_just_past_radius, x, y),
		      "landing tile: free ground one ring past the radius is never found - the search does not reach "
		      "past its own limit");

		// THE OTHER HALF OF THE SAME BOUNDARY: free ground exists ONLY at the last ring (30), so finding it
		// proves the search is not quietly capped SHORT of the configured radius either.
		const auto free_only_at_last_ring = [](int cx, int cy)
		{ return std::max(std::abs(cx - spawn_x), std::abs(cy - spawn_y)) == radius; };
		check(resolve_landing_tile(spawn_x, spawn_y, radius, free_only_at_last_ring, x, y) &&
		          std::max(std::abs(x - spawn_x), std::abs(y - spawn_y)) == radius,
		      "landing tile: the search reaches the full 30-tile radius rather than giving up short of it");

		// The measured bug shape (2026-09-15: 1000 fresh characters landed on 26 tiles of one row, ~38 per tile): a
		// packed multi-row band must be stepped clear of, not just the one tile.
		constexpr int band_half_height = 3; // rows spawn_y-3..spawn_y+3 are all taken, mirroring the cluster
		constexpr int band_x_min = 119;
		constexpr int band_x_max = 144; // the reported column span (26 tiles)
		const auto packed_band = [](int cx, int cy)
		{
			const bool in_row_band = cy >= spawn_y - band_half_height && cy <= spawn_y + band_half_height;
			const bool in_column_span = cx >= band_x_min && cx <= band_x_max;
			return !(in_row_band && in_column_span);
		};
		check(resolve_landing_tile(spawn_x, spawn_y, radius, packed_band, x, y) &&
		          std::max(std::abs(x - spawn_x), std::abs(y - spawn_y)) == band_half_height + 1,
		      "landing tile: a several-row packed cluster (2026-09-15's measured shape) is stepped clear of "
		      "entirely, not just off by one tile");

		// A cluster wider than the old radius (12, ~625 tiles) still lands everyone now the ceiling is 30 (user,
		// 2026-09-15): blocked to 20 rings proves the widening was needed.
		constexpr int wide_block_radius = 20;
		constexpr int old_radius = 12; // tile_recovery_radius_tiles before the user widened it
		const auto wide_block = [](int cx, int cy)
		{ return std::max(std::abs(cx - spawn_x), std::abs(cy - spawn_y)) > wide_block_radius; };
		check(!resolve_landing_tile(spawn_x, spawn_y, old_radius, wide_block, x, y),
		      "landing tile: the OLD 12-tile radius could not have escaped a 20-ring-wide cluster - the "
		      "incident this widening exists for");
		check(resolve_landing_tile(spawn_x, spawn_y, radius, wide_block, x, y) &&
		          std::max(std::abs(x - spawn_x), std::abs(y - spawn_y)) == wide_block_radius + 1,
		      "landing tile: the NEW 30-tile radius clears a cluster wider than the old one could ever escape");

		return check.ok();
	}

	bool world_runtime::self_test_pre_entry_timeout()
	{
		hb::shared::util::self_test_checks check;

		// Fixed pre-entry deadline (user, 2026-09-15; reworked from an idle reset, which let trickle traffic hold a
		// socket open forever): pure predicate, driven with doubles.
		constexpr double accepted = 100.0;
		constexpr double timeout = 20.0;

		check(!pre_entry_timed_out(false, accepted, accepted, timeout),
		      "pre-entry timeout: the instant of accept is never timed out");
		check(!pre_entry_timed_out(false, accepted, accepted + timeout, timeout),
		      "pre-entry timeout: exactly at the deadline is not yet past it (strictly greater, not equal)");
		check(pre_entry_timed_out(false, accepted, accepted + timeout + 0.001, timeout),
		      "pre-entry timeout: one moment past the deadline is timed out");

		// A session whose world_enter_request has landed has no
		// deadline of this kind, however stale accepted_at_seconds is.
		check(!pre_entry_timed_out(true, accepted, accepted + 10'000.0, timeout),
		      "pre-entry timeout: a session whose enter request has landed is never timed out, no matter how "
		      "stale the accept stamp is left");

		// Traffic before the enter request does not extend the deadline (the old idle-reset test's numbers now prove
		// the opposite): the deadline stays 20 s wide from the accept.
		constexpr double late_activity = accepted + 50.0;
		check(pre_entry_timed_out(false, accepted, late_activity + timeout - 1.0, timeout),
		      "pre-entry timeout: traffic before the enter request does not push the deadline out - fixed from "
		      "accept, not idle time");

		return check.ok();
	}

	bool world_runtime::self_test_arrival_grace()
	{
		hb::shared::util::self_test_checks check;
		using hb::shared::net::message_id;

		// THE WINDOW: open from the arrival up to, not including, the deadline.
		constexpr double arrived = 500.0;
		constexpr double deadline = arrived + player_tuning{}.arrival_grace_seconds;
		constexpr double moment = 0.001;
		check(arrival_grace_active(deadline, false, arrived), "arrival grace: protected at the instant of arrival");
		check(arrival_grace_active(deadline, false, deadline - moment), "arrival grace: protected just before the limit");
		check(!arrival_grace_active(deadline, false, deadline), "arrival grace: the limit itself is unprotected");
		check(!arrival_grace_active(deadline, false, deadline + moment), "arrival grace: unprotected past the limit");
		// NO GRACE SET (a session that never arrived, or whose input cleared it) and a CORPSE are never protected.
		constexpr double no_grace = 0.0;
		check(!arrival_grace_active(no_grace, false, arrived), "arrival grace: a cleared deadline protects nothing");
		check(!arrival_grace_active(deadline, true, arrived), "arrival grace: a corpse has no grace");

		// THE SESSION: armed by begin, read by arrival_protected, ended by end - and end is final, so acting can
		// never be undone into a second window without a new arrival.
		client_session session{hb::shared::net::connection(hb::shared::net::tcp_socket{})};
		check(!arrival_protected(session, arrived), "arrival grace: a fresh session is unprotected until it arrives");
		session.arrival_grace_until = deadline;
		check(arrival_protected(session, arrived + 1.0), "arrival grace: an arrived session is protected");
		session.dead = true;
		check(!arrival_protected(session, arrived + 1.0), "arrival grace: dying inside the window ends the protection");
		session.dead = false;
		session.arrival_grace_until = no_grace;
		check(!arrival_protected(session, arrived + 1.0), "arrival grace: once ended it stays ended inside the old window");

		// WHAT ENDS IT: the player acting. The client's own clock probe does not (it is sent while loading), and
		// a move does not on arrival - only handle_move's accept ends it, so a stale old-map step is harmless.
		check(!input_ends_arrival_grace(message_id::server_time_request),
		      "arrival grace: the automatic clock probe does not end it");
		check(!input_ends_arrival_grace(message_id::move_request),
		      "arrival grace: a move request ends it only once the step is accepted");
		constexpr std::array acting_messages = {
			message_id::attack_request,     message_id::spell_arm_request, message_id::spell_release_request,
			message_id::use_item_request,   message_id::pickup_request,    message_id::drop_item_request,
			message_id::equip_request,      message_id::unequip_request,   message_id::stance_change_request,
			message_id::facing_change_request, message_id::npc_interact_request, message_id::shop_buy_request,
			message_id::chat_send_request,  message_id::inventory_move_request, message_id::object_interact_request};
		bool every_action_ends_it = true;
		for (const message_id id : acting_messages)
		{
			every_action_ends_it = every_action_ends_it && input_ends_arrival_grace(id);
		}
		check(every_action_ends_it, "arrival grace: attacking, casting, looting, using, trading or talking ends it");
		// a creature re-reads the grace every decision, so the limit must span more than one
		check(player_tuning{}.arrival_grace_seconds > npc_decision_interval_seconds,
		      "arrival grace: the limit outlasts a creature's decision interval");
		return check.ok();
	}

	bool world_runtime::self_test_damage_output_composition(const spell_service& spells)
	{
		namespace game = hb::shared::game;

		hb::shared::util::self_test_checks check;
		constexpr double tolerance = 1e-9;
		const auto near = [](double value, double expected) { return std::abs(value - expected) < tolerance; };

		const auto factor_of = [](std::initializer_list<double> factors)
		{
			double composed = game::damage_modifier_factor_normal;
			for (const double factor : factors)
			{
				composed = fold_damage_output_factor(composed, factor);
			}
			return composed;
		};

		// The fixture names nothing: it was `berserk = 1.5` while legacy world 0099 moved that row to 2.0 (1999 iAP_SM *=
		// 2) and the test kept passing; this is just "a boon above 1.0", the shipped row is read from the catalog.
		constexpr double boost = 1.5;

		// The identity is the acceptance test: every seeded status leaves damage_modifier_factor at 1.0, so the scale
		// must be exactly normal or every damage number moved.
		check(near(factor_of({}), game::damage_modifier_factor_normal),
		      "damage output: no statuses composes to exactly normal");
		check(near(factor_of({game::damage_modifier_factor_normal, game::damage_modifier_factor_normal}),
		           game::damage_modifier_factor_normal),
		      "damage output: statuses at the 1.0 default leave the number alone");
		for (const int raw : {0, 1, 7, 40, 999})
		{
			check(scale_damage_output(raw, game::damage_modifier_factor_normal) == raw,
			      "damage output: a factor of exactly 1.0 returns the roll untouched");
		}

		// A product, not a selection or sum: two boons compound;
		// unreachable today (Berserk does not stack), so pinned here.
		check(near(factor_of({boost, boost}), boost * boost),
		      "damage output: two boons compound rather than one winning");
		check(near(factor_of({boost, 0.5}), boost * 0.5),
		      "damage output: a boon and a penalty compose by multiplication");
		check(near(factor_of({boost, 0.5}), factor_of({0.5, boost})),
		      "damage output: composition does not depend on the order statuses were applied");

		// No floor at 1: a row authoring 0.0 means "deals nothing"; the defender's floor lives in the physical resolve.
		check(scale_damage_output(40, game::damage_modifier_factor_floor) == 0,
		      "damage output: a factor of 0.0 deals nothing, and is not floored at 1");
		// A non-positive roll stays nothing whatever the factor says - a resisted outcome rolls 0 and must not
		// be turned into damage by a boon.
		check(scale_damage_output(0, boost) == 0, "damage output: a zero roll stays zero under a boon");

		// NO CEILING EITHER: nobody asked for one, and unlike speed there is no division downstream that a
		// large factor could make meaningless.
		check(near(factor_of({boost, boost, boost, boost}), boost * boost * boost * boost),
		      "damage output: the increase direction is deliberately unbounded");

		// The shipped Berserk row is read from the catalog, so a retune follows and a deleted effect is caught. A
		// missing row is a behind database; a row authoring 1.0 fails (Magic.cfg Value4 is an ON flag, SQL 2026-09-08).
		constexpr std::string_view berserk_status_name = "berserk";
		const status_effect_definition* berserk = spells.status_of_name(berserk_status_name);
		const status_effect_definition::damage_modifier* physical = nullptr;
		if (berserk != nullptr)
		{
			for (const status_effect_definition::damage_modifier& modifier : berserk->damage_modifiers)
			{
				if (modifier.aspect == game::damage_type::physical)
				{
					physical = &modifier;
					break;
				}
			}
		}
		if (physical == nullptr)
		{
			log::warning("self-test skipped: status '{}' authors no physical damage modifier in this hb_world - "
			             "the shipped-row assertions need that seed",
			             berserk_status_name);
		}
		else
		{
			const double authored = physical->damage_modifier_factor;
			log::info("self-test: status '{}' authors damage_modifier_factor {} on physical", berserk_status_name,
			          authored);
			check(authored > game::damage_modifier_factor_normal,
			      "damage output: the shipped Berserk row authors a BOOST, not the 1.0 that would do nothing");
			// The arithmetic, over the shipped number rather than over a copy of it. lround, not floor - the
			// rounding rule is scale_damage_output's own and is what a fixture must not quietly disagree with.
			for (const int raw : {1, 7, 40, 999})
			{
				check(scale_damage_output(raw, authored) ==
				          static_cast<int>(std::lround(static_cast<double>(raw) * authored)),
				      "damage output: the shipped Berserk factor scales a roll by rounding to nearest");
			}
			check(near(factor_of({authored}), authored),
			      "damage output: one shipped Berserk composes to exactly what it authors");
		}

		return check.ok();
	}

	bool world_runtime::self_test_damage_type_model(const spell_service& spells)
	{
		namespace game = hb::shared::game;

		hb::shared::util::self_test_checks check;
		constexpr double tolerance = 1e-9;
		const auto near = [](double value, double expected) { return std::abs(value - expected) < tolerance; };

		// The shipped statuses the identity is about, by name (never id or a
		// restated number): a fixture copying authored data is a second copy.
		const status_effect_definition* magic_protection = spells.status_of_name("magic_protection");
		const status_effect_definition* absolute = spells.status_of_name("absolute_magic_protection");
		const status_effect_definition* berserk = spells.status_of_name("berserk");
		const status_effect_definition* arrow_protection = spells.status_of_name("arrow_protection");
		if (magic_protection == nullptr || absolute == nullptr || berserk == nullptr || arrow_protection == nullptr)
		{
			log::warning("self-test skipped: hb_world does not ship all four of magic_protection, "
			             "absolute_magic_protection, berserk and arrow_protection - the damage-type identity is "
			             "asserted over the shipped rows or not at all");
			return check.ok();
		}
		if (spells.definitions().empty())
		{
			log::warning("self-test skipped: the spell catalog is empty, so 'every spell' would be vacuously true");
			return check.ok();
		}

		const auto wearing = [](const status_effect_definition& status)
		{
			active_status live;
			live.status_effect_id = status.id;
			return std::vector<active_status>{live};
		};
		// The one row a status authors on the named column, nullptr unless exactly one: for a ward it is the double-dip
		// guard (Magic Protection as five element rows would let a two-element hit keep 25%).
		const auto only_row = [&near](const status_effect_definition& status, bool protection)
			-> const status_effect_definition::damage_modifier*
		{
			const status_effect_definition::damage_modifier* found = nullptr;
			std::size_t rows = 0;
			for (const status_effect_definition::damage_modifier& modifier : status.damage_modifiers)
			{
				const bool authored =
					protection ? modifier.protection_pct != game::magic_protection_pct_none
					           : !near(modifier.damage_modifier_factor, game::damage_modifier_factor_normal);
				if (authored)
				{
					found = &modifier;
					++rows;
				}
			}
			return rows == 1 ? found : nullptr;
		};
		// EVERY SPELL, NOT A SAMPLE - and the first spell that breaks a claim is named, so a failure says where.
		const auto every_spell = [&spells](const auto& holds)
		{
			for (const auto& [spell_id, spell] : spells.definitions())
			{
				if (!holds(spell))
				{
					log::warning("self-test: spell '{}' breaks the damage-type identity asserted next", spell.spell_name);
					return false;
				}
			}
			return true;
		};

		const std::vector<active_status> warded = wearing(*magic_protection);
		const std::vector<active_status> nullifying = wearing(*absolute);
		const std::vector<active_status> enraged = wearing(*berserk);
		const std::vector<active_status> arrow_warded = wearing(*arrow_protection);
		const game::aspect_set swing = game::melee_pass_aspects();
		const game::aspect_set tick = game::magic_pass_aspects();
		const game::aspect_set shot = game::ranged_pass_aspects();

		// --- MAGIC PROTECTION: EVERY SPELL, BY EXACTLY ITS AUTHORED SHARE, ONCE ---
		const status_effect_definition::damage_modifier* ward_row = only_row(*magic_protection, true);
		check(ward_row != nullptr,
		      "damage-type identity: Magic Protection authors exactly ONE protection row - a group, not five elements");
		if (ward_row != nullptr)
		{
			// THE REMAINDER ONE FOLD OF THE AUTHORED ROW LEAVES. Every spell must land on exactly this: a spell the
			// row missed would read 1.0, unprotected, and one it matched twice would read the square.
			const double share = fold_protection_scale(1.0, ward_row->protection_pct);
			check(share < 1.0, "damage-type identity: Magic Protection's shipped row actually protects");
			if (spells.damage_model_seeded())
			{
				check(ward_row->aspect == game::damage_type::elemental,
				      "damage-type identity: Magic Protection is keyed on `elemental` (19), not `magic` (6)");
			}
			else
			{
				log::info("self-test skip: hb_world is below schema {}, so Magic Protection is still keyed on type {} - "
				          "the re-key needs the migration; the reductions below are asserted on the fallback anyway",
				          game::damage_model_world_schema, static_cast<int>(ward_row->aspect));
			}
			const auto reduced_once = [&](const spell_definition& spell)
			{
				return near(catalog_protection_scale(spells, warded, spell.aspects), share);
			};
			check(every_spell(reduced_once),
			      "damage-type identity: Magic Protection reduces EVERY spell by exactly its authored share, once - no "
			      "spell unprotected, none double-dipped");
			check(near(catalog_protection_scale(spells, warded, tick), share),
			      "damage-type identity: Magic Protection still reduces a periodic status tick by exactly its share");
			check(near(catalog_protection_scale(spells, warded, swing), 1.0),
			      "damage-type identity: Magic Protection does not touch a melee swing - it stops elements, never "
			      "Physical");
		}

		// --- ABSOLUTE MAGIC PROTECTION: NOTHING OF ANY SPELL, AND NOTHING OF A TICK ---
		const status_effect_definition::damage_modifier* absolute_row = only_row(*absolute, true);
		check(absolute_row != nullptr && absolute_row->protection_pct == game::magic_protection_pct_immune,
		      "damage-type identity: Absolute Magic Protection authors exactly one row, at total immunity");
		const auto nullified = [&](const spell_definition& spell)
		{
			return near(catalog_protection_scale(spells, nullifying, spell.aspects), 0.0);
		};
		check(every_spell(nullified), "damage-type identity: Absolute Magic Protection leaves NOTHING of any spell");
		check(near(catalog_protection_scale(spells, nullifying, tick), 0.0),
		      "damage-type identity: Absolute Magic Protection still nullifies a periodic status tick (4.68)");
		check(near(catalog_protection_scale(spells, nullifying, swing), 1.0),
		      "damage-type identity: Absolute Magic Protection does not touch a melee swing");

		// --- BERSERK: EVERY SWING, THROUGH melee -> physical, AND NO SPELL ---
		const status_effect_definition::damage_modifier* boon_row = only_row(*berserk, false);
		check(boon_row != nullptr && boon_row->aspect == game::damage_type::physical &&
		          boon_row->damage_modifier_factor > game::damage_modifier_factor_normal,
		      "damage-type identity: Berserk authors exactly one boost, on `physical`");
		if (boon_row != nullptr)
		{
			check(near(catalog_damage_output_scale(spells, enraged, swing), boon_row->damage_modifier_factor),
			      "damage-type identity: Berserk multiplies a melee swing by exactly its authored factor, reached "
			      "through `melee` -> `physical`");
		}
		// THE CALL THE REMOVED ONE-TYPE FORM WOULD HAVE ALLOWED, and the reason it is gone: a bare `melee` has no
		// closure, matches no Berserk row, and a swing handed it would silently stop doubling.
		game::aspect_set bare_melee;
		bare_melee.add(game::damage_type::melee);
		check(near(catalog_damage_output_scale(spells, enraged, bare_melee), game::damage_modifier_factor_normal),
		      "damage-type identity: a BARE `melee` reaches no Berserk row - a swing must carry its closure");
		const auto unboosted = [&](const spell_definition& spell)
		{
			return near(catalog_damage_output_scale(spells, enraged, spell.aspects),
			            game::damage_modifier_factor_normal);
		};
		check(every_spell(unboosted), "damage-type identity: Berserk reaches NO spell");

		// --- ARROW PROTECTION: EVERY BOW SHOT BY ITS AUTHORED SHARE, AND NOTHING ELSE (HB-0375) ---
		const status_effect_definition::damage_modifier* arrow_row = only_row(*arrow_protection, true);
		check(arrow_row != nullptr && arrow_row->aspect == game::damage_type::arrow,
		      "damage-type identity: Arrow Protection authors its one row on `arrow`, so the negatives below mean "
		      "something");
		const auto untouched_by_arrow_ward = [&](const spell_definition& spell)
		{
			return near(catalog_protection_scale(spells, arrow_warded, spell.aspects), 1.0);
		};
		check(every_spell(untouched_by_arrow_ward), "damage-type identity: Arrow Protection reaches NO spell");
		check(near(catalog_protection_scale(spells, arrow_warded, swing), 1.0) &&
		          near(catalog_protection_scale(spells, arrow_warded, tick), 1.0),
		      "damage-type identity: Arrow Protection reaches neither a swing nor a tick - only a shot carries "
		      "`arrow`");
		if (arrow_row != nullptr)
		{
			check(near(catalog_protection_scale(spells, arrow_warded, shot),
			           fold_protection_scale(1.0, arrow_row->protection_pct)),
			      "damage-type identity: Arrow Protection reduces a bow shot by exactly its authored share, once");
		}
		check(near(catalog_protection_scale(spells, warded, shot), 1.0) &&
		          near(catalog_damage_output_scale(spells, enraged, shot), boon_row != nullptr
		                                                                   ? boon_row->damage_modifier_factor
		                                                                   : game::damage_modifier_factor_normal),
		      "damage-type identity: a bow shot is Physical - Magic Protection leaves it whole, Berserk boosts it");

		return check.ok();
	}

	bool world_runtime::self_test_no_damage_zone_gate()
	{
		namespace game = hb::shared::game;

		hb::shared::util::self_test_checks check;

		const int offensive = static_cast<int>(game::spell_category::offensive);
		const int support = static_cast<int>(game::spell_category::support);

		// Outside a no-damage zone nothing is ever refused: every tile
		// today (all 79 maps allow damage), so this must stay a no-op.
		check(!zone_refuses_spell(offensive, false, false), "zone: an offensive spell outside a zone is allowed");
		check(!zone_refuses_spell(offensive, false, true), "zone: the exemption changes nothing outside a zone");
		check(!zone_refuses_spell(support, false, false), "zone: a support spell outside a zone is allowed");

		// INSIDE ONE, THE ORIGINAL RULE STILL HOLDS: an offensive spell with no exemption is refused, and a
		// support spell was never the zone's business in the first place.
		check(zone_refuses_spell(offensive, true, false), "zone: an unexempt offensive spell is refused inside");
		check(!zone_refuses_spell(support, true, false), "zone: a support spell is allowed inside a zone");
		check(!zone_refuses_spell(support, true, true), "zone: an exempt support spell is allowed inside");

		// The row that did not work: castable_in_no_damage_zone was migrated (legacy world 0081) and seeded on eleven rows
		// yet read nowhere, so Cancellation could not be cast in a town; only this self-test reaches the rule.
		check(!zone_refuses_spell(offensive, true, true),
		      "zone: an EXEMPT offensive spell is allowed inside a no-damage zone");

		// The exemption is the only term that moves the answer, stated as
		// an implication so a fourth term cannot be added without failing.
		check(zone_refuses_spell(offensive, true, false) != zone_refuses_spell(offensive, true, true),
		      "zone: the authored flag is what decides an offensive spell inside a zone");

		return check.ok();
	}

	bool world_runtime::self_test_status_immunity_gate()
	{
		namespace game = hb::shared::game;

		hb::shared::util::self_test_checks check;
		constexpr double tolerance = 1e-9;
		const auto near = [](double value, double expected) { return std::abs(value - expected) < tolerance; };

		// The real fold, not a fixture's copy: a restated (100 - pct) / 100
		// would be a second copy of the inversion (the legacy world 0078 trap).
		const auto scale_of = [](std::initializer_list<int> protections)
		{
			double composed = 1.0;
			for (const int protection : protections)
			{
				composed = fold_protection_scale(composed, protection);
			}
			return composed;
		};

		// No protection leaves the pass whole: an absent row reads as the same number as the safe default.
		check(near(scale_of({}), 1.0), "immunity: no protection leaves the whole pass through");
		check(near(scale_of({game::magic_protection_pct_none}), 1.0),
		      "immunity: a row authoring 0 protects against nothing");
		check(near(scale_of({game::magic_protection_pct_immune}), 0.0),
		      "immunity: a row authoring 100 leaves exactly nothing through");

		// An out-of-range row cannot flip the sign of a hit: a negative remainder
		// would heal, one above 1 would amplify; the clamp needs holding.
		check(near(scale_of({game::magic_protection_pct_immune + 40}), 0.0),
		      "immunity: a protection over 100 clamps to immune rather than inverting the hit");
		check(near(scale_of({game::magic_protection_pct_none - 40}), 1.0),
		      "immunity: a negative protection clamps to none rather than amplifying the hit");

		// Immunity is a decision, never arithmetic: protections multiply what each
		// leaves through, so two 60s leave 16%, not an additive 120% "immune".
		constexpr int strong = 60;
		check(near(scale_of({strong, strong}), 0.16),
		      "immunity: two protections compose by multiplied remainders, not by addition");
		check(near(scale_of({strong, 30}), scale_of({30, strong})),
		      "immunity: composition does not depend on the order the wards were applied");
		check(scale_of({strong, strong, strong, strong, strong}) > 0.0,
		      "immunity: no stack of partial wards reaches total immunity");

		// The status gate is true at zero only (the poison-cloud bug): a 99% ward still takes the full rider (no 1%
		// poisoned); 102 hp of poison once ticked off a player whose damage lines read IMMUNE.
		check(protection_blocks_status(scale_of({game::magic_protection_pct_immune})),
		      "immunity: a rider is STOPPED where the ward leaves nothing through");
		check(!protection_blocks_status(scale_of({})),
		      "immunity: an unwarded target takes the rider in full");
		for (const int partial : {1, 25, 50, 75, 99})
		{
			check(!protection_blocks_status(scale_of({partial})),
			      "immunity: a PARTIAL ward does not touch whether a rider lands");
		}
		check(!protection_blocks_status(scale_of({strong, strong})),
		      "immunity: two stacked partial wards still do not stop a rider");

		// A remainder below zero is stopped too: unreachable through the
		// fold, this asserts the failure direction (refuse the rider).
		check(protection_blocks_status(-0.5),
		      "immunity: a negative remainder stops a rider rather than passing it");

		// A ward stops afflictions only: absolute_magic_protection is itself a positive apply_status rider and the only
		// seeded 100 on magic, so a remainder-only gate would block its re-cast and every friendly buff.
		const auto rider_stopped = [](double protection_scale, bool status_positive)
		{
			const int kind = static_cast<int>(game::outcome_kind::apply_status);
			return outcome_harms_subject(kind, !status_positive) && protection_blocks_status(protection_scale);
		};
		constexpr bool boon = true;
		constexpr bool affliction = false;
		const double immune = scale_of({game::magic_protection_pct_immune});
		const double unwarded = scale_of({});
		const double partial = scale_of({50});

		check(rider_stopped(immune, affliction), "immunity: a total ward stops an AFFLICTION rider");
		check(!rider_stopped(immune, boon),
		      "immunity: a total ward does NOT stop a boon - it would refuse its own renewal");
		check(!rider_stopped(partial, affliction), "immunity: a partial ward stops no rider of either kind");
		check(!rider_stopped(partial, boon), "immunity: a partial ward leaves a boon alone");
		check(!rider_stopped(unwarded, affliction) && !rider_stopped(unwarded, boon),
		      "immunity: an unwarded target takes both kinds of rider");
		// The truth table has exactly one true cell (total ward plus
		// affliction), so a third term cannot be added without failing.
		check(rider_stopped(immune, affliction) && !rider_stopped(immune, boon) &&
		          !rider_stopped(partial, affliction) && !rider_stopped(partial, boon),
		      "immunity: exactly one of the four ward/rider combinations refuses a rider");

		// A quantity is scaled, not gated (4.68, user 2026-09-08: "Absolute magic protection means absolute"): a tick
		// multiplies by the same remainder. Kept beside the gate: one rule per kind of thing.
		check(protection_scaled_damage(9, unwarded) == 9,
		      "tick scale: an unwarded victim takes a periodic tick in full");
		check(protection_scaled_damage(9, immune) == 0,
		      "tick scale: an ABSOLUTE ward scales a periodic tick to nothing - absoluteness falls out of the "
		      "same multiplication, with no immunity special case");
		// No floor: melee's floor of 1 would leak 1 hp a second through a ward promising total immunity.
		check(protection_scaled_damage(1, immune) == 0,
		      "tick scale: the smallest possible tick still reaches zero - no floor leaks through an absolute "
		      "ward");
		check(protection_scaled_damage(8, partial) == 4,
		      "tick scale: Magic Protection's 50% HALVES a poison tick, which is what it already does to every "
		      "other magic number");
		// Same rounding as the splash and the graze (it is the same
		// function): nearest, halves away from zero, per 4.68.
		check(protection_scaled_damage(7, partial) == 4,
		      "tick scale: an exact half rounds away from zero (3.5 -> 4), the same rule the splash and the "
		      "graze use");
		check(protection_scaled_damage(9, scale_of({strong, strong})) == 1,
		      "tick scale: stacked partial wards compose on a tick exactly as they do on a spell (0.16 of 9)");
		// The contrast as one assertion so neither half is tidied toward the other: at the same partial ward the rider
		// is untouched and the quantity moves.
		check(!protection_blocks_status(partial) && protection_scaled_damage(10, partial) < 10,
		      "tick scale: at one partial ward the rider is untouched and the tick is reduced - a state is "
		      "gated, a quantity is scaled");

		return check.ok();
	}

	bool world_runtime::self_test_resurrect_eligibility()
	{
		hb::shared::util::self_test_checks check;

		constexpr std::uint32_t healer = 41;
		constexpr std::uint32_t body = 42;
		// A second caster that is not the body: `healer + 1` is 42 and IS
		// the body, which would test the not-self term instead of factions.
		constexpr std::uint32_t other_healer = 77;
		constexpr std::int64_t here = 1;      // any two distinct map ids: the rule compares, it never looks up
		constexpr std::int64_t elsewhere = 2;

		// The one row that must be true: a rule of only refusals passes a one-sided test while the spell does nothing.
		check(may_resurrect(healer, here, body, here, true, true),
		      "resurrect: a dead player on the caster's own map may be offered a raise");

		// A living target is not a target (the 1999 handler checks it, Game.cpp:19977):
		// without it Resurrection is a consent-dialog harassment tool.
		check(!may_resurrect(healer, here, body, here, false, true),
		      "resurrect: a LIVING player is never offered a raise");

		// Not yourself: unreachable today (a corpse cannot cast) but
		// refused anyway, so no future path raises a player for free.
		check(!may_resurrect(healer, here, healer, here, true, true),
		      "resurrect: a caster can never raise themselves");

		// Not across maps: the beat resolves on the cast's own map, and this
		// term makes that a rule rather than a coincidence of the caller.
		check(!may_resurrect(healer, here, body, elsewhere, true, true),
		      "resurrect: a body on another map is never raised");

		// A SESSION THAT HAS NOT ENTERED has no position and no client to put the question to. It is a
		// half-connected socket, not a corpse.
		check(!may_resurrect(healer, here, body, here, true, false),
		      "resurrect: a session that has not entered the world is never raised");

		// THE TWO ZERO IDS. 0 is "no entity" everywhere on this wire, so an id that failed to resolve must not
		// coincidentally satisfy the not-self term by matching another zero.
		check(!may_resurrect(0, here, body, here, true, true) && !may_resurrect(healer, here, 0, here, true, true),
		      "resurrect: an unresolved (0) caster or target is never accepted");

		// Deliberately no faction term, pinned as an equality: the answer belongs
		// to the person asked, and a gate would break mixed parties and travelers.
		check(may_resurrect(healer, here, body, here, true, true) ==
		          may_resurrect(other_healer, here, body, here, true, true),
		      "resurrect: eligibility does not depend on WHO is asking, only on the body and the map");

		return check.ok();
	}

	bool world_runtime::self_test_death_action_lock()
	{
		hb::shared::util::self_test_checks check;
		namespace game = hb::shared::game;

		// The pure rule driven with no world: nothing in the server could see a permanently shut death lock (the only
		// symptom was one wire byte on someone else's screen).
		const double dying_seconds = game::action_duration_seconds(game::entity_action::dying);
		constexpr double tick = 0.05;         // the world's sim step
		constexpr double part_way = 0.2;      // comfortably inside the 640 ms fall
		constexpr int steps_taken = 3;        // enough steps that "it recovers on its own" would have shown

		// Baseline: the rule is not "refuse everything"; an unconditional
		// refusal would pass every other check with an inert state machine.
		game::player alive;
		check(alive.start_action(game::entity_action::run), "death lock: a living player may change action");
		alive.slide_to(1, 0, game::direction::east, true);
		check(alive.is_running(), "death lock: a living player's run step reads as running on the wire");

		// --- THE LOCK CLOSES ON DEATH, AND IT IS SUPPOSED TO ---
		game::player corpse;
		check(corpse.start_action(game::entity_action::dying), "death lock: dying is startable");
		check(!corpse.action_finished(), "death lock: dying does not begin finished");
		check(!corpse.start_rest(), "death lock: a body mid-fall refuses to stand up");

		// Without a clock it never opens - the whole bug (server-side, before 2026-09-09): steps landed but went out
		// with running = 0, so observers played a walk.
		for (int i = 0; i < steps_taken; ++i)
		{
			corpse.slide_to(static_cast<std::int16_t>(i + 1), 0, game::direction::east, true);
		}
		check(corpse.tile_x() == steps_taken, "death lock: an un-ticked body still MOVES (the tile is not gated)");
		check(corpse.action() == static_cast<std::uint8_t>(game::entity_action::dying) && !corpse.is_running(),
		      "death lock: an un-ticked body's run steps report running = 0 - the reported bug, exactly");

		// --- A PARTIAL TICK DOES NOT OPEN IT EITHER: the release is the FULL duration, not any advance() at all
		corpse.advance(part_way);
		check(!corpse.action_finished() && !corpse.start_rest(),
		      "death lock: part way through the fall the body still refuses to stand");

		// --- AND THE CLOCK IS WHAT OPENS IT. Ticked in the world's own 50 ms steps rather than one big jump,
		// so this fails if advance() only ever finishes an action when handed the whole duration at once.
		for (double elapsed = part_way; elapsed < dying_seconds + tick; elapsed += tick)
		{
			corpse.advance(tick);
		}
		check(corpse.action_finished(), "death lock: the dying animation finishes once its duration is ticked");
		// the two states advance_entities() keys its revive repair on, pinned as a pair
		check(corpse.action() == static_cast<std::uint8_t>(game::entity_action::dying) && corpse.action_finished(),
		      "death lock: a finished fall still READS as dying - which is what the revive repair looks for");
		check(corpse.start_rest(), "death lock: a finished fall stands up");
		corpse.slide_to(static_cast<std::int16_t>(steps_taken + 1), 0, game::direction::east, true);
		check(corpse.is_running(), "death lock: a revived player's run step reports running = 1");

		// The release is specific to one-shots: a looping gait must never
		// self-finish, or the corpse fix would report a walker as done.
		game::player runner;
		check(runner.start_action(game::entity_action::run), "death lock: run is startable");
		for (int i = 0; i < 200; ++i)
		{
			runner.advance(tick); // ten seconds, many run cycles
		}
		check(!runner.action_finished(), "death lock: a LOOPING gait never reports finished, however long it runs");
		check(runner.is_running(), "death lock: ten seconds of clock leaves a runner running");

		// HB-0728: chained steps keep the clock's overshoot, so two run steps total the nominal 2 x step, not 2 x the
		// tick-rounded step; a step from rest starts at 0.
		constexpr double slide_tick = 1.0 / 60.0; // the client's fixed slide tick
		constexpr double epsilon = 1e-9;
		constexpr int chained_steps_wanted = 2;
		game::player walker;
		walker.start_move(game::direction::east, true);
		check(walker.move_progress() == 0.0, "chained slide: a step from rest starts at zero");
		const double run_step = walker.action_duration(walker.action());
		double elapsed_total = 0.0;
		int chained_steps_done = 0;
		while (chained_steps_done < chained_steps_wanted)
		{
			walker.advance(slide_tick);
			elapsed_total += slide_tick;
			if (walker.move_progress() >= 1.0)
			{
				++chained_steps_done;
				if (chained_steps_done < chained_steps_wanted)
				{
					walker.start_move(game::direction::east, true);
				}
			}
		}
		check(elapsed_total < chained_steps_wanted * run_step + slide_tick + epsilon,
		      "chained slide: two chained run steps take the nominal time, not two tick-rounded steps");
		// a rest longer than one tick carries nothing
		walker.advance(slide_tick);
		walker.advance(slide_tick);
		walker.start_move(game::direction::east, true);
		check(walker.move_progress() == 0.0, "chained slide: a step after a rest starts at zero");

		return check.ok();
	}

	bool world_runtime::self_test_stat_gate_notice()
	{
		hb::shared::util::self_test_checks check;

		using hb::shared::net::notice_code;

		// Resurrection's real numbers (legacy world 0102) and Botfighter's stats, because the bug is here: three
		// requirements answered with one code, so a 200 INT caster was told INT was insufficient when SPIRIT was short.
		constexpr int resurrection_int = 100;
		constexpr int resurrection_level = 0;
		constexpr int resurrection_spirit = 200;
		constexpr int caster_int = 200;
		constexpr int caster_level = 30;
		constexpr int caster_spirit = 10;

		check(stat_gate_notice(caster_int, caster_level, caster_spirit, resurrection_int, resurrection_level,
		                       resurrection_spirit) == notice_code::spirit_too_low,
		      "stat gate: INT 200 / SPI 10 against Resurrection (INT 100 / SPI 200) says spirit_too_low");

		// Nothing unmet is no notice at all: an empty verdict must differ
		// from int_too_low, or every cast is refused while logs read "ok".
		check(!stat_gate_notice(caster_int, caster_level, 200, resurrection_int, resurrection_level,
		                        resurrection_spirit)
		           .has_value(),
		      "stat gate: every requirement met returns no notice");
		check(!stat_gate_notice(0, 0, 0, 0, 0, 0).has_value(),
		      "stat gate: an unrequired spell (0/0/0) is never refused, whatever the character");

		// EACH TERM ALONE, so no requirement can be silently dropped from the chain. A dropped term fails in
		// the direction of a PASS - the cast simply goes through - which no play session reports.
		check(stat_gate_notice(9, 50, 50, 10, 0, 0) == notice_code::int_too_low,
		      "stat gate: INT alone unmet says int_too_low");
		check(stat_gate_notice(50, 9, 50, 0, 10, 0) == notice_code::level_too_low,
		      "stat gate: level alone unmet says level_too_low");
		check(stat_gate_notice(50, 50, 9, 0, 0, 10) == notice_code::spirit_too_low,
		      "stat gate: spirit alone unmet says spirit_too_low");

		// Exactly meeting a requirement passes it: the gate is `<`, not `<=`;
		// an off-by-one locks the last point behind an unreachable stat.
		check(!stat_gate_notice(10, 10, 10, 10, 10, 10).has_value(),
		      "stat gate: meeting a requirement exactly is meeting it");

		// --- THE ORDER, which is the half a later edit is most likely to reshuffle. One code fits on the
		//     wire, so when a character fails more than one requirement the order IS the message. ---
		check(stat_gate_notice(9, 9, 9, 10, 10, 10) == notice_code::int_too_low,
		      "stat gate order: all three unmet reports INT first");
		check(stat_gate_notice(9, 9, 50, 10, 10, 0) == notice_code::int_too_low,
		      "stat gate order: INT beats level");
		check(stat_gate_notice(9, 50, 9, 10, 0, 10) == notice_code::int_too_low,
		      "stat gate order: INT beats spirit (matches the spell book's own lock reason)");
		check(stat_gate_notice(50, 9, 9, 0, 10, 10) == notice_code::level_too_low,
		      "stat gate order: level beats spirit - a respec cannot reach level");

		// The three codes are distinct, pinned against the frozen wire numbers: int_too_low keeps 18, so an older
		// client that never heard of 22/23 still renders 18 truthfully.
		check(static_cast<int>(notice_code::int_too_low) == 18 &&
		          static_cast<int>(notice_code::level_too_low) == 22 &&
		          static_cast<int>(notice_code::spirit_too_low) == 23,
		      "stat gate: the three notice codes hold their frozen wire values 18 / 22 / 23");

		return check.ok();
	}

	bool world_runtime::self_test_spell_success_chance()
	{
		hb::shared::util::self_test_checks check;

		// HB-0261: magic failure is unbuilt, so no release fizzles at any INT. 12 is the lowest INT any spell asks
		// for (the arm gate refuses below it), 26 the dev kit's INT (it once read 88%), 50 the INT term's floor.
		constexpr std::array<int, 3> casters_int = {12, 26, 50};
		constexpr int rolls_per_int = 10'000;
		constexpr std::uint64_t roll_seed = 20261006;

		hb::shared::util::rng dice(roll_seed);
		for (const int intelligence : casters_int)
		{
			const int chance = spell_success_chance(intelligence);
			check(chance == spell_success_max_pct, std::format("spell success: INT {} has a certain chance (got {})",
			                                                     intelligence, chance));
			// The release's own test, over many rolls, so a roll that can exceed 100 is caught too.
			int fizzles = 0;
			for (int roll = 0; roll < rolls_per_int; ++roll)
			{
				if (dice.range(1, spell_success_max_pct) > chance)
				{
					++fizzles;
				}
			}
			check(fizzles == 0, std::format("spell success: INT {} never fizzles over {} rolls (got {})", intelligence,
			                                  rolls_per_int, fizzles));
		}
		return check.ok();
	}

	bool world_runtime::self_test_ranged_falloff_and_reach()
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		// THE CURVE at the shipped dials (plans/completed/bows_and_arrows.md sect. 2 table): whole percents, as the plan rounds.
		const ranged_config dials;
		const auto percent_at = [&dials](double distance)
		{
			return std::lround(game::ranged_falloff(distance, dials.max_range_tiles, dials.min_damage_pct,
			                                        dials.falloff_exponent) *
			                   game::ranged_percent_whole);
		};
		constexpr double one_tile = 1.0;
		constexpr double half_range = 7.5;
		constexpr double full_range = 15.0;
		constexpr long full_pct = 100;
		constexpr long one_tile_pct = 99;
		constexpr long half_range_pct = 82;
		constexpr long full_range_pct = 50;
		check(dials.min_damage_pct == 50 && dials.max_range_tiles == 15 && dials.falloff_exponent == 1.5,
		      "ranged: the seeded dials are min 50%, 15 tiles, exponent 1.5");
		check(percent_at(0.0) == full_pct && percent_at(one_tile) == one_tile_pct &&
		          percent_at(half_range) == half_range_pct && percent_at(full_range) == full_range_pct,
		      std::format("ranged: the falloff is 100/99/82/50% at 0/1/7.5/15 tiles (got {}/{}/{}/{})", percent_at(0.0),
		                  percent_at(one_tile), percent_at(half_range), percent_at(full_range)));
		bool falling = true;
		constexpr double curve_step = 0.5;
		for (double distance = curve_step; distance <= full_range; distance += curve_step)
		{
			const auto share = [&dials](double at)
			{ return game::ranged_falloff(at, dials.max_range_tiles, dials.min_damage_pct, dials.falloff_exponent); };
			falling = falling && share(distance) <= share(distance - curve_step);
		}
		check(falling, "ranged: the falloff never rises with distance");

		// THE CLAMP: past the range and before the bow it holds its ends; a bad min is held to [0, 100].
		constexpr double far_past = 30.0;
		constexpr double behind = -1.0;
		constexpr int above_whole_pct = 150;
		constexpr int below_zero_pct = -10;
		constexpr double tolerance = 1e-9;
		const auto near = [](double value, double expected) { return std::abs(value - expected) < tolerance; };
		const auto share_at = [&dials](double distance)
		{ return game::ranged_falloff(distance, dials.max_range_tiles, dials.min_damage_pct, dials.falloff_exponent); };
		check(near(share_at(far_past), 0.5) && near(share_at(behind), 1.0),
		      "ranged: the falloff clamps to the min past max range and to 1.0 at or behind the bow");
		check(near(game::ranged_falloff(full_range, dials.max_range_tiles, above_whole_pct, dials.falloff_exponent),
		           1.0) &&
		          near(game::ranged_falloff(full_range, dials.max_range_tiles, below_zero_pct, dials.falloff_exponent),
		               0.0) &&
		          near(game::ranged_falloff(full_range, 0, dials.min_damage_pct, dials.falloff_exponent), 1.0),
		      "ranged: a min above 100 keeps everything, below 0 keeps nothing at range, and no range has no curve");

		// THE ROUNDING RULE: the bow's share rounds to nearest, half away from zero; the arrow's roll is added whole.
		check(ranged_raw_damage(7, 4, 0.5) == 8 && ranged_raw_damage(5, 0, 0.9) == 5 &&
		          ranged_raw_damage(1, 1, 0.5) == 2 && ranged_raw_damage(6, 2, 0.82) == 7 &&
		          ranged_raw_damage(0, 3, 1.0) == 3,
		      "ranged: damage is round(bow x falloff) + arrow");

		// THE RANGE GATE: the shared 15-tile attack circle (HB-0415), compared squared, and the straight-line range.
		check(game::attack_reach_tiles == 15, "ranged: the attack circle's radius is 15 tiles");
		const int reach = dials.max_range_tiles;
		check(!game::in_ranged_reach(0, 0, reach), "ranged: the shooter's own tile is not a target");
		check(game::in_ranged_reach(1, 0, reach) && game::in_ranged_reach(-1, -1, reach) &&
		          game::in_ranged_reach(12, 9, reach) && game::in_ranged_reach(-12, -9, reach) &&
		          game::in_ranged_reach(15, 0, reach) && game::in_ranged_reach(0, -15, reach) &&
		          game::in_ranged_reach(10, 11, reach),
		      "ranged: (12,9) is in at exactly 225, (15,0) on the edge, (10,11) in at 221");
		check(!game::in_ranged_reach(11, 11, reach) && !game::in_ranged_reach(16, 0, reach) &&
		          !game::in_ranged_reach(-12, 10, reach),
		      "ranged: (11,11) is out at 242 > 225, and nothing past the circle is in");
		check(game::within_attack_reach(15, 0) && game::within_attack_reach(10, 11) &&
		          game::within_attack_reach(12, 9) && !game::within_attack_reach(11, 11),
		      "attack reach: the circle's edge cases hold (15,0 / 10,11 / 12,9 in; 11,11 out)");
		constexpr int short_reach = 10;
		check(game::in_ranged_reach(10, 0, short_reach) && game::in_ranged_reach(6, 8, short_reach) &&
		          !game::in_ranged_reach(7, 8, short_reach) && !game::in_ranged_reach(12, 0, short_reach),
		      "ranged: at 10 tiles the straight line decides inside the circle (6,8 in; 7,8 and 12,0 out)");

		// WHAT A RANGED WEAPON AND ITS AMMUNITION ARE.
		const int weapon = static_cast<int>(game::item_type::weapon);
		const int ammunition = static_cast<int>(game::item_type::ammunition);
		const int arrows = static_cast<int>(game::item_sub_type::arrow);
		const int potions = static_cast<int>(game::item_sub_type::potion);
		const int no_ammo = game::no_ammo_sub_type;
		check(game::is_ranged_weapon(weapon, arrows) && !game::is_ranged_weapon(weapon, no_ammo) &&
		          !game::is_ranged_weapon(ammunition, arrows),
		      "ranged: a ranged weapon is a weapon naming an ammo sub-type; a plain weapon or the ammo itself is not");
		check(game::is_ammunition_for(ammunition, arrows, arrows) &&
		          !game::is_ammunition_for(ammunition, potions, arrows) &&
		          !game::is_ammunition_for(ammunition, no_ammo, no_ammo) &&
		          !game::is_ammunition_for(weapon, arrows, arrows),
		      "ranged: ammunition matches a weapon by item_sub_type, never another sub-type, nothing, or a weapon");

		// THE WIRE (HB-0375): attack_event appends delivery, no_ammo, then (HB-0465) set_bonus and (HB-0775)
		// swing_slow_pct. id, attacker and target u32, attack_type / hit / killed / stance u8, damage i32, then four u8
		constexpr std::size_t attack_event_payload_bytes = net::message_id_size + 2 * sizeof(std::uint32_t) +
		                                                   4 * sizeof(std::uint8_t) + sizeof(std::int32_t) +
		                                                   5 * sizeof(std::uint8_t); // + HB-0840 swing_haste_pct
		constexpr std::size_t delivery_offset = attack_event_payload_bytes - 5 * sizeof(std::uint8_t);
		constexpr std::size_t no_ammo_offset = attack_event_payload_bytes - 4 * sizeof(std::uint8_t);
		constexpr std::size_t set_bonus_offset = attack_event_payload_bytes - 3 * sizeof(std::uint8_t);
		constexpr std::size_t swing_slow_offset = attack_event_payload_bytes - 2 * sizeof(std::uint8_t);
		constexpr std::size_t swing_haste_offset = attack_event_payload_bytes - sizeof(std::uint8_t);
		constexpr std::uint8_t wire_slow_pct = 37; // any in-range percent, so the byte is exercised
		constexpr std::uint8_t wire_haste_pct = 19;
		constexpr std::uint8_t wire_flameburst = static_cast<std::uint8_t>(game::item_set_bonus::hero_item_flameburst);
		constexpr std::uint32_t wire_attacker_id = 1;
		constexpr std::uint32_t wire_target_id = 2;
		constexpr std::uint8_t wire_arrow = static_cast<std::uint8_t>(net::attack_delivery::arrow);
		constexpr std::uint8_t wire_true = 1; // a bool as its u8
		net::attack_event shot;
		shot.attacker_id = wire_attacker_id;
		shot.target_id = wire_target_id;
		shot.delivery = wire_arrow;
		shot.no_ammo = true;
		shot.set_bonus = wire_flameburst;
		shot.swing_slow_pct = wire_slow_pct;
		shot.swing_haste_pct = wire_haste_pct;
		const net::message packed = shot.serialize();
		const std::optional<net::attack_event> read_back = net::attack_event::deserialize(packed);
		check(packed.payload.size() == attack_event_payload_bytes && packed.payload[delivery_offset] == wire_arrow &&
		          packed.payload[no_ammo_offset] == wire_true && packed.payload[set_bonus_offset] == wire_flameburst &&
		          packed.payload[swing_slow_offset] == wire_slow_pct &&
		          packed.payload[swing_haste_offset] == wire_haste_pct && read_back.has_value() &&
		          read_back->delivery == shot.delivery && read_back->no_ammo && read_back->set_bonus == wire_flameburst &&
		          read_back->swing_slow_pct == wire_slow_pct && read_back->swing_haste_pct == wire_haste_pct,
		      "ranged wire: attack_event is 23 bytes with delivery, no_ammo, set_bonus, swing_slow_pct and (HB-0840) "
		      "swing_haste_pct appended, and round-trips");
		net::spell_cast_resolved cast;
		cast.set_bonus = wire_flameburst;
		const std::optional<net::spell_cast_resolved> cast_back = net::spell_cast_resolved::deserialize(cast.serialize());
		check(cast_back.has_value() && cast_back->set_bonus == wire_flameburst && net::spell_cast_resolved{}.set_bonus == 0,
		      "set wire: spell_cast_resolved carries set_bonus after its beats, default none");
		check(net::attack_event{}.delivery == static_cast<std::uint8_t>(net::attack_delivery::melee) &&
		          !net::attack_event{}.no_ammo,
		      "ranged wire: an attack_event defaults to melee with ammo");

		// ranged_impact: id, attacker and target u32, attack_type / hit / killed u8, damage i32.
		constexpr std::size_t impact_payload_bytes =
			net::message_id_size + 2 * sizeof(std::uint32_t) + 3 * sizeof(std::uint8_t) + sizeof(std::int32_t);
		constexpr std::int32_t impact_damage = 37;
		net::ranged_impact impact;
		impact.attacker_id = wire_attacker_id;
		impact.target_id = wire_target_id;
		impact.attack_type = attack_type_critical;
		impact.hit = net::attack_hit_landed;
		impact.killed = wire_true;
		impact.damage = impact_damage;
		const net::message impact_packed = impact.serialize();
		const std::optional<net::ranged_impact> impact_back = net::ranged_impact::deserialize(impact_packed);
		// The id leads the payload, low byte first: 0x00FD.
		constexpr std::size_t id_low_offset = 0;
		constexpr std::size_t id_high_offset = 1;
		constexpr std::uint8_t impact_id_low = 0xFD;
		constexpr std::uint8_t impact_id_high = 0x00;
		check(impact_packed.payload.size() == impact_payload_bytes &&
		          impact_packed.payload[id_low_offset] == impact_id_low &&
		          impact_packed.payload[id_high_offset] == impact_id_high && impact_back.has_value() &&
		          impact_back->attack_type == attack_type_critical && impact_back->hit == net::attack_hit_landed &&
		          impact_back->killed == wire_true && impact_back->damage == impact_damage,
		      "ranged wire: ranged_impact is id 0x00FD and 17 bytes, and round-trips");

		// THE DELAY: half the shot animation (rounded to the ms), then the flight at 7 px per ms, tile centre to tile
		// centre, floored at 50 ms.
		constexpr int swing_ms = 600;
		constexpr int odd_swing_ms = 601;
		constexpr double half_swing_ms = 300.0;
		constexpr double half_odd_swing_ms = 301.0; // 300.5 rounds half away from zero
		constexpr double far_flight_ms = 480.0 / 7.0; // the circle edge: 15 tiles x 32 px
		check(game::arrow_release_fraction == 0.5 && near(game::arrow_release_ms(swing_ms), half_swing_ms) &&
		          near(game::arrow_release_ms(odd_swing_ms), half_odd_swing_ms),
		      "ranged: the arrow is released halfway through the shot animation, rounded to the ms");
		check(near(game::arrow_flight_ms(1, 0), game::arrow_flight_min_ms) &&
		          near(game::arrow_flight_ms(3, 0), game::arrow_flight_min_ms) &&
		          near(game::arrow_flight_ms(12, 9), far_flight_ms) &&
		          near(game::arrow_impact_delay_ms(swing_ms, 12, 9), half_swing_ms + far_flight_ms) &&
		          near(game::arrow_impact_delay_ms(swing_ms, 1, 1), half_swing_ms + game::arrow_flight_min_ms),
		      "ranged: an arrow lands at the release plus its flight after the click (50 ms floor, 7 px per ms)");

		constexpr int seeded_arrow_id = 7;
		net::item_cache_row arrow_row;
		arrow_row.id = seeded_arrow_id;
		arrow_row.item_name = "arrow";
		arrow_row.ammo_sub_type = static_cast<std::uint8_t>(game::item_sub_type::arrow);
		arrow_row.faction_restriction = static_cast<std::uint8_t>(game::faction::elvine);
		constexpr std::uint8_t probe_wear_limit = 2; // any non-zero limit, distinct from is_unique's 1
		arrow_row.unique_equipped_limit = probe_wear_limit;
		arrow_row.is_unique = 1;
		arrow_row.bind_type = static_cast<std::uint8_t>(game::item_bind::account_bound);
		constexpr std::uint16_t probe_profession = 0x0304; // two distinct bytes, so the u16's byte order shows
		arrow_row.profession_id = probe_profession;
		constexpr std::uint8_t probe_block_chance = 17; // HB-0770: a non-zero byte, so its place shows
		arrow_row.block_chance = probe_block_chance;
		// HB-0775: five distinct non-zero requirement bytes, so each one's place shows
		constexpr std::uint8_t probe_level = 21;
		constexpr std::uint8_t probe_str = 22;
		constexpr std::uint8_t probe_dex = 23;
		constexpr std::uint8_t probe_spi = 24;
		constexpr std::uint8_t probe_agi = 25;
		arrow_row.required_level = probe_level;
		arrow_row.required_str = probe_str;
		arrow_row.required_dex = probe_dex;
		arrow_row.required_spi = probe_spi;
		arrow_row.required_agi = probe_agi;
		constexpr std::uint8_t probe_vit = 26;
		constexpr std::uint8_t probe_int = 27;
		constexpr std::uint8_t probe_mag = 28;
		constexpr std::uint8_t probe_dice = 3; // HB-0840 G.6
		arrow_row.required_vit = probe_vit;
		arrow_row.required_int = probe_int;
		arrow_row.required_mag = probe_mag;
		arrow_row.damage_dice = probe_dice;
		constexpr std::uint8_t probe_glow = static_cast<std::uint8_t>(game::item_glow::green); // HB-0858
		arrow_row.glow = probe_glow;
		net::item_catalog_cache arrow_catalog;
		arrow_catalog.items.push_back(arrow_row);
		const std::vector<std::uint8_t> blob = net::serialize_items_blob(arrow_catalog);
		const std::vector<net::item_cache_row> parsed = net::parse_items_blob(blob).items;
		// an empty effect list's u16 count and the item count, then the row: fixed 45 bytes (HB-0388: four u16 effect
		// slots; HB-0450 appended the u16 color_id after ammo_sub_type; HB-0463 the u8 faction_restriction; HB-0493 the i8 mastery_id; HB-0502 three u8 binding fields;
		// HB-0521 the i32 buy_price became a u8 is_sellable) plus its name, then the empty set list's u16 count (HB-0465).
		// HB-0597 appended the u8 is_dyable, HB-0750 the u16 profession_id, HB-0770 the u8 block_chance, HB-0775 the
		// five u8 requirements (level, str, dex, spi, agi)
		// HB-0775 round 2 appended u8 vit, int, mag after agi (fixed row 55 -> 58 bytes): eight requirement bytes in all
		constexpr std::size_t requirement_bytes = 8 * sizeof(std::uint8_t);
		// HB-0840 G.6 appended the u8 damage_dice after mag; HB-0858 the u8 glow after it, the row's last byte
		constexpr std::size_t damage_dice_bytes = sizeof(std::uint8_t);
		constexpr std::size_t glow_bytes = sizeof(std::uint8_t);
		constexpr std::size_t item_row_fixed_bytes = 50 + requirement_bytes + damage_dice_bytes + glow_bytes;
		const std::size_t expected_blob_bytes =
			3 * sizeof(std::uint16_t) + item_row_fixed_bytes + arrow_row.item_name.size();
		// from the end: the set count, glow, damage_dice, the eight requirements, block_chance, profession_id,
		// is_dyable, bind_type, is_unique, unique_equipped_limit, mastery_id, faction_restriction, color_id, then
		// ammo_sub_type
		constexpr std::size_t glow_from_end = sizeof(std::uint16_t) + sizeof(std::uint8_t);
		constexpr std::size_t damage_dice_from_end = glow_from_end + glow_bytes;
		constexpr std::size_t required_mag_from_end = damage_dice_from_end + damage_dice_bytes;
		constexpr std::size_t required_agi_from_end = required_mag_from_end + 3 * sizeof(std::uint8_t); // vit, int, mag follow
		constexpr std::size_t required_level_from_end = required_mag_from_end + requirement_bytes - sizeof(std::uint8_t);
		constexpr std::size_t block_chance_from_end = required_mag_from_end + requirement_bytes;
		constexpr std::size_t profession_low_from_end = block_chance_from_end + sizeof(std::uint16_t); // low byte first
		constexpr std::size_t profession_high_from_end = profession_low_from_end - 1;
		constexpr std::size_t bind_from_end = profession_low_from_end + 2; // past is_dyable (HB-0597)
		constexpr std::size_t wear_limit_from_end = bind_from_end + 2;
		constexpr std::size_t mastery_from_end = wear_limit_from_end + 1;
		constexpr std::size_t faction_from_end = mastery_from_end + 1;
		constexpr std::size_t ammo_from_end = faction_from_end + sizeof(std::uint16_t) + 1;
		check(blob.size() == expected_blob_bytes && blob[blob.size() - ammo_from_end] == arrow_row.ammo_sub_type &&
		          blob[blob.size() - faction_from_end] == arrow_row.faction_restriction &&
		          blob[blob.size() - mastery_from_end] == static_cast<std::uint8_t>(arrow_row.mastery_id) &&
		          blob[blob.size() - bind_from_end] == arrow_row.bind_type &&
		          blob[blob.size() - wear_limit_from_end] == arrow_row.unique_equipped_limit && parsed.size() == 1 &&
		          parsed.front().is_unique == 1 && parsed.front().bind_type == arrow_row.bind_type &&
		          parsed.front().ammo_sub_type == arrow_row.ammo_sub_type &&
		          parsed.front().faction_restriction == arrow_row.faction_restriction &&
		          blob[blob.size() - profession_low_from_end] == static_cast<std::uint8_t>(probe_profession) &&
		          blob[blob.size() - profession_high_from_end] ==
		              static_cast<std::uint8_t>(probe_profession >> std::numeric_limits<std::uint8_t>::digits) &&
		          parsed.front().profession_id == probe_profession &&
		          blob[blob.size() - block_chance_from_end] == probe_block_chance &&
		          parsed.front().block_chance == probe_block_chance &&
		          blob[blob.size() - required_level_from_end] == probe_level &&
		          blob[blob.size() - required_agi_from_end] == probe_agi && parsed.front().required_level == probe_level &&
		          parsed.front().required_str == probe_str && parsed.front().required_dex == probe_dex &&
		          parsed.front().required_spi == probe_spi && parsed.front().required_agi == probe_agi &&
		          blob[blob.size() - required_mag_from_end] == probe_mag &&
		          parsed.front().required_vit == probe_vit && parsed.front().required_int == probe_int &&
		          parsed.front().required_mag == probe_mag && blob[blob.size() - damage_dice_from_end] == probe_dice &&
		          parsed.front().damage_dice == probe_dice && blob[blob.size() - glow_from_end] == probe_glow &&
		          parsed.front().glow == probe_glow,
		      std::format("ranged wire: the item row ends in ammo_sub_type, color_id, faction_restriction, mastery_id, the binding fields, "
		                  "is_dyable, the u16 profession_id (HB-0750), the u8 block_chance (HB-0770) and the eight u8 "
		                  "requirements level / str / dex / spi / agi / vit / int / mag (HB-0775), then the u8 "
		                  "damage_dice (HB-0840 G.6) and the u8 glow (HB-0858), {} bytes for one arrow row and no sets "
		                  "(got {})",
		                  expected_blob_bytes, blob.size()));
		// the set section round-trips: a set naming two pieces, one shared with another set
		constexpr std::uint16_t first_set_id = 1;
		constexpr std::uint16_t second_set_id = 2;
		constexpr std::uint16_t shared_piece = 29;
		constexpr std::uint8_t set_pieces = 4;
		constexpr std::uint8_t wire_physical_pct = 10;
		constexpr std::uint8_t wire_magic_pct = 15;
		net::item_catalog_cache set_catalog;
		set_catalog.sets.push_back(net::item_set_cache_row{.id = first_set_id, .set_name = "aresden_warrior",
		                                                    .pieces_required = set_pieces, .bonus_kind = wire_flameburst,
		                                                    .item_ids = {shared_piece}});
		set_catalog.sets.push_back(net::item_set_cache_row{.id = second_set_id, .set_name = "aresden_mage",
		                                                    .pieces_required = set_pieces,
		                                                    .physical_damage_bonus_pct = wire_physical_pct,
		                                                    .magic_damage_bonus_pct = wire_magic_pct,
		                                                    .bonus_kind = wire_flameburst, .item_ids = {shared_piece}});
		const net::item_catalog_cache sets_back = net::parse_items_blob(net::serialize_items_blob(set_catalog));
		check(sets_back.sets.size() == 2 && sets_back.sets[1].id == second_set_id &&
		          sets_back.sets[1].set_name == "aresden_mage" && sets_back.sets[1].pieces_required == set_pieces &&
		          sets_back.sets[1].bonus_kind == wire_flameburst && sets_back.sets[0].item_ids == sets_back.sets[1].item_ids &&
		          sets_back.sets[1].physical_damage_bonus_pct == wire_physical_pct &&
		          sets_back.sets[1].magic_damage_bonus_pct == wire_magic_pct && sets_back.sets[0].magic_damage_bonus_pct == 0,
		      "set wire: the items blob's set section round-trips, a piece shared by two sets in both");
		constexpr std::uint8_t wire_shadow = static_cast<std::uint8_t>(game::item_set_bonus::dark_knight_shadow);
		net::entity_equipment_updated equipment;
		equipment.worn_set_visual = wire_shadow;
		const std::optional<net::entity_equipment_updated> equipment_back =
			net::entity_equipment_updated::deserialize(equipment.serialize());
		net::entity_appeared appeared;
		appeared.worn_set_visual = wire_shadow;
		const std::optional<net::entity_appeared> appeared_back = net::entity_appeared::deserialize(appeared.serialize());
		check(equipment_back.has_value() && equipment_back->worn_set_visual == wire_shadow && appeared_back.has_value() &&
		          appeared_back->worn_set_visual == wire_shadow,
		      "set wire: worn_set_visual rides entity_equipment_updated and entity_appeared");
		// HB-0475: each worn piece carries its tint, on both messages
		constexpr std::uint16_t tinted_display = 149;
		constexpr std::uint8_t tinted_slot = 2;
		constexpr std::uint16_t tint = 300; // past a u8, so a narrowed field would fail
		equipment.worn = {net::worn_item{.display_id = tinted_display, .equip_position = tinted_slot, .color_id = tint},
		                  net::worn_item{.display_id = tinted_display, .equip_position = tinted_slot}};
		appeared.worn = equipment.worn;
		const std::optional<net::entity_equipment_updated> tinted_back =
			net::entity_equipment_updated::deserialize(equipment.serialize());
		const std::optional<net::entity_appeared> tinted_appeared = net::entity_appeared::deserialize(appeared.serialize());
		check(tinted_back.has_value() && tinted_back->worn.size() == 2 && tinted_back->worn[0].color_id == tint &&
		          tinted_back->worn[0].display_id == tinted_display && tinted_back->worn[1].color_id == 0 &&
		          tinted_back->worn_set_visual == wire_shadow && tinted_appeared.has_value() &&
		          tinted_appeared->worn.size() == 2 && tinted_appeared->worn[0].color_id == tint &&
		          tinted_appeared->worn_set_visual == wire_shadow,
		      "worn wire: each worn piece's color_id round-trips, untinted stays 0, the trailing set visual intact");
		check(!game::is_per_attack_set_bonus(game::item_set_bonus::dark_knight_shadow) &&
		          game::is_per_attack_set_bonus(game::item_set_bonus::hero_item_flameburst),
		      "set wire: the shadow is persistent, the flameburst per attack");
		return check.ok();
	}

	bool world_runtime::self_test_ranged_shot(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		// The seeded Long Bow and Arrow (world data 0014), by id and checked by name.
		constexpr int long_bow_id = 6;
		constexpr int arrow_id = 7;
		constexpr int field_half = 7;
		constexpr int shot_tiles = 3;
		constexpr int long_shot_tiles = 7; // past crit_attack_range: a critical shot reaches the bow's full range
		constexpr int test_critical_bonus = 10;
		constexpr std::uint32_t player_id = 75;
		constexpr std::int64_t player_character = 175;
		constexpr std::uint32_t target_guid = creature_guid_base + 75;
		constexpr int target_hp = 1000; // survives every shot until the last scene kills it on purpose
		constexpr std::uint64_t bow_row_id = 1001;
		constexpr std::uint64_t first_stack_row_id = 1002;
		constexpr std::uint64_t second_stack_row_id = 1003;
		constexpr std::uint32_t first_stack_quantity = 2;
		constexpr std::uint32_t second_stack_quantity = 20; // enough for every scene below that shoots
		constexpr int wooden_shield_id = 8;
		constexpr std::uint32_t victim_id = 85;
		constexpr std::int64_t victim_character = 185;
		constexpr int victim_hp = 1000;
		constexpr std::uint64_t victim_shield_row_id = 1004;
		constexpr std::int64_t elsewhere_map_offset = 1'000'000; // no loaded map has this id
		constexpr std::uint8_t stance_combat = 1;
		constexpr std::uint8_t safe_on = net::attack_mode_safe; // a hostile target is shot in any mode
		constexpr int peace_far_tiles = 5;   // past melee reach, well inside the bow's
		constexpr std::uint8_t location_storage = static_cast<std::uint8_t>(game::item_location::storage);
		constexpr double between_shots = 2.0; // past the swing floor and every flight
		constexpr double just_before = 0.001;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		check(rig.loaded && found_field.has_value(), "ranged shot: the catalogs load and a map has clear ground");
		if (!rig.loaded || !found_field.has_value())
		{
			return check.ok();
		}
		const item_definition* bow = rig.items.definition_of(long_bow_id);
		const item_definition* arrow = rig.items.definition_of(arrow_id);
		const item_definition* shield = rig.items.definition_of(wooden_shield_id);
		const status_effect_definition* arrow_ward = rig.spells.status_of_name("arrow_protection");
		const bool seeded = bow != nullptr && arrow != nullptr && bow->item_name == "short_bow" &&
		                    arrow->item_name == "arrows" && game::is_ranged_weapon(bow->item_type, bow->ammo_sub_type) &&
		                    game::is_ammunition_for(arrow->item_type, arrow->item_sub_type, bow->ammo_sub_type) &&
		                    shield != nullptr && shield->item_name == "wooden_shield" &&
		                    shield->item_type == static_cast<int>(game::item_type::armor) && arrow_ward != nullptr;
		check(seeded, std::format("ranged shot: hb_world holds short_bow ({}) firing arrows ({}), the wooden_shield ({}) "
		                          "and arrow_protection, as seeded",
		                          long_bow_id, arrow_id, wooden_shield_id));
		if (!seeded)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const game::tile_coord centre = found_field->centre;
		const game::map_data* field_map = maps.map_of(found_field->identity.id);
		const bool zone_allows = maps.damage_allowed(found_field->identity.id) && field_map != nullptr &&
		                         !hb::shared::game::is_no_damage_tile(*field_map, centre.x, centre.y) &&
		                         !hb::shared::game::is_no_damage_tile(*field_map, centre.x + shot_tiles, centre.y) &&
		                         !hb::shared::game::is_no_damage_tile(*field_map, centre.x + long_shot_tiles, centre.y);
		check(zone_allows, "ranged shot: the test ground allows damage");
		if (!zone_allows)
		{
			return check.ok();
		}

		sim.m_clients.reserve(2); // the shooter and, later, a player target are held by reference
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, found_field->identity, centre.x, centre.y);
		const auto hold = [&player](std::uint64_t row_id, const item_definition& def, std::uint32_t quantity,
		                            std::uint8_t location)
		{
			net::inventory_item row;
			row.id = row_id;
			row.item_id = static_cast<std::uint32_t>(def.id);
			row.quantity = quantity;
			row.location = location;
			row.max_durability = static_cast<std::uint16_t>(def.max_durability);
			row.current_durability = row.max_durability;
			player.inventory.push_back(row);
		};
		hold(bow_row_id, *bow, 1, location_equipped);
		hold(first_stack_row_id, *arrow, first_stack_quantity, location_inventory);
		hold(second_stack_row_id, *arrow, second_stack_quantity, location_inventory);
		npc placed = self_test_creature(target_guid, found_field->identity.id, centre.x + shot_tiles, centre.y);
		placed.entity.set_faction(game::faction::enemy);
		placed.max_hp = target_hp;
		placed.current_hp = target_hp;
		npc& target = sim.add_npc(std::move(placed), 0.0);

		const auto held = [&player](std::uint64_t row_id) -> net::inventory_item*
		{
			for (net::inventory_item& row : player.inventory)
			{
				if (row.id == row_id)
				{
					return &row;
				}
			}
			return nullptr;
		};
		const auto quantity_of = [&held](std::uint64_t row_id)
		{
			const net::inventory_item* row = held(row_id);
			return row != nullptr ? static_cast<int>(row->quantity) : 0;
		};
		const auto bow_durability = [&held]()
		{
			const net::inventory_item* row = held(bow_row_id);
			return row != nullptr ? static_cast<int>(row->current_durability) : -1;
		};
		struct shot_result
		{
			std::optional<net::attack_event> event;
			bool inventory_sent = false;
		};
		const auto attack = [&sim, &player, &target](double at, std::uint8_t attack_type, std::uint8_t stance,
		                                             std::uint8_t attack_modes)
		{
			net::attack_request request;
			request.target_id = target.entity.id();
			request.attack_type = attack_type;
			request.stance = stance;
			request.attack_modes = attack_modes;
			const std::size_t mark = player.conn.queued_bytes().size();
			sim.handle_attack(player, request, at);
			shot_result result;
			for (const net::message& sent : self_test_queued_messages(player, mark))
			{
				if (const std::optional<net::attack_event> event = net::attack_event::deserialize(sent))
				{
					result.event = event;
				}
				result.inventory_sent = result.inventory_sent ||
				                        net::peek_message_id(sent) == net::message_id::inventory_update;
			}
			return result;
		};
		const auto shoot = [&attack](double at, std::uint8_t attack_type)
		{ return attack(at, attack_type, stance_combat, safe_on); };
		// Runs the resolver poll at `at`: the ranged_impact the shooter was sent, if any.
		const auto land = [&sim, &player](double at)
		{
			const std::size_t mark = player.conn.queued_bytes().size();
			sim.resolve_pending_arrows(at);
			std::optional<net::ranged_impact> impact;
			for (const net::message& sent : self_test_queued_messages(player, mark))
			{
				if (const std::optional<net::ranged_impact> landed = net::ranged_impact::deserialize(sent))
				{
					impact = landed;
				}
			}
			return impact;
		};
		const auto delay_seconds = [&sim](int tiles)
		{
			return game::arrow_impact_delay_ms(sim.m_combat.attack_swing_ms, tiles, 0) /
			       hb::shared::units::milliseconds_per_second;
		};
		const auto band = [&sim, bow, arrow](int tiles, int bonus)
		{
			const double falloff =
				game::ranged_falloff(static_cast<double>(tiles), sim.m_combat.ranged.max_range_tiles,
				                     sim.m_combat.ranged.min_damage_pct, sim.m_combat.ranged.falloff_exponent);
			return std::pair{std::max(1, ranged_raw_damage(bow->damage_min, arrow->damage_min, falloff) + bonus),
			                 ranged_raw_damage(bow->damage_max, arrow->damage_max, falloff) + bonus};
		};
		// A critical stands in for the arrow (HB-0461): the bow's roll and the bonus, no arrowhead.
		const auto critical_band = [&sim, bow](int tiles, int bonus)
		{
			constexpr int no_arrowhead = 0;
			const double falloff =
				game::ranged_falloff(static_cast<double>(tiles), sim.m_combat.ranged.max_range_tiles,
				                     sim.m_combat.ranged.min_damage_pct, sim.m_combat.ranged.falloff_exponent);
			return std::pair{std::max(1, ranged_raw_damage(bow->damage_min, no_arrowhead, falloff) + bonus),
			                 ranged_raw_damage(bow->damage_max, no_arrowhead, falloff) + bonus};
		};
		const auto is_arrow = [](const std::optional<net::attack_event>& event)
		{ return event.has_value() && event->delivery == static_cast<std::uint8_t>(net::attack_delivery::arrow); };

		// 1. THE CLICK: an arrow shot with no number, one arrow spent from the FIRST stack, the bow worn, nothing
		// dealt yet; then the damage lands at the delay, not a moment before.
		const int fresh_bow = bow_durability();
		double at = 1000.0;
		const shot_result first = shoot(at, attack_type_basic);
		check(is_arrow(first.event) && !first.event->no_ammo && first.event->attack_type == attack_type_basic &&
		          first.event->hit == net::attack_hit_missed && first.event->damage == 0 && first.event->killed == 0,
		      "ranged shot: the click sends an arrow attack_event with ammo, hit 0, damage 0, killed 0");
		check(quantity_of(first_stack_row_id) == static_cast<int>(first_stack_quantity) - 1 &&
		          quantity_of(second_stack_row_id) == static_cast<int>(second_stack_quantity) && first.inventory_sent,
		      "ranged shot: exactly one arrow is spent at the click, from the first stack, and the inventory re-sent");
		// HB-0779: the first of combat.durability.bow_shots_per_wear shots does not wear (every shot wears when the setting is 1).
		const int first_shot_wear = sim.m_combat.bow_shots_per_wear <= 1 ? sim.m_combat.weapon_wear_per_hit : 0;
		check(bow->max_durability == 0 || bow_durability() == fresh_bow - first_shot_wear,
		      "ranged shot: the bow wears once per combat.durability.bow_shots_per_wear shots, not on the first");
		check(target.current_hp == target_hp && sim.m_pending_arrows.size() == 1,
		      "ranged shot: nothing is dealt at the click; one arrow is in flight");
		const double impact = at + delay_seconds(shot_tiles);
		const std::optional<net::ranged_impact> early = land(impact - just_before);
		check(!early.has_value() && target.current_hp == target_hp,
		      "ranged shot: no HP changes before the release plus the flight");
		const std::optional<net::ranged_impact> landed = land(impact);
		const auto [least, most] = band(shot_tiles, 0);
		check(landed.has_value() && landed->hit == net::attack_hit_landed && landed->attack_type == attack_type_basic &&
		          landed->damage >= least && landed->damage <= most && landed->killed == 0 &&
		          target.current_hp == target_hp - landed->damage && sim.m_pending_arrows.empty(),
		      std::format("ranged shot: at the delay ranged_impact lands {}..{} on the target (got {})", least, most,
		                  landed.has_value() ? landed->damage : -1));

		// 2. A DASH with a bow is a basic shot; the first stack's last arrow removes its row.
		at += between_shots;
		const shot_result dashed = shoot(at, attack_type_dash);
		check(is_arrow(dashed.event) && dashed.event->attack_type == attack_type_basic &&
		          held(first_stack_row_id) == nullptr &&
		          quantity_of(second_stack_row_id) == static_cast<int>(second_stack_quantity),
		      "ranged shot: a dash request fires a basic shot; the first stack's last arrow removes its row");
		static_cast<void>(land(at + delay_seconds(shot_tiles)));

		// 3. OUT OF REACH: a shorter max range drops the shot - no event, no arrow, no cooldown spent.
		const int seeded_reach = sim.m_combat.ranged.max_range_tiles;
		sim.m_combat.ranged.max_range_tiles = shot_tiles - 1;
		at += between_shots;
		const double last_swing = player.last_attack_seconds;
		const shot_result beyond = shoot(at, attack_type_basic);
		check(!beyond.event.has_value() && player.last_attack_seconds == last_swing &&
		          quantity_of(second_stack_row_id) == static_cast<int>(second_stack_quantity),
		      "ranged shot: a target past max_range_tiles is not shot at");
		sim.m_combat.ranged.max_range_tiles = seeded_reach;

		// 4. A CRITICAL SHOT AT LONG RANGE, past crit_attack_range: the critical IS the ammunition (HB-0461), so no
		// arrow is spent; attack_type 2 is echoed both times, and the flat bonus is added unscaled by the falloff.
		const int seeded_bonus = sim.m_combat.physical.critical_flat_min;
		sim.m_combat.physical.critical_flat_min = test_critical_bonus; // at level 1 the flat is the floor
		sim.self_test_place(target, centre.x + long_shot_tiles, centre.y);
		at += between_shots;
		const int hp_before_critical = target.current_hp;
		// A critical needs full mastery in the bow's skill (HB-0774).
		check(sim.set_mastery(player, bow->mastery_id, net::mastery_max, 0), "critical strikes: the bow's mastery is full");
		player.critical_strikes = 1; // one held (HB-0424), spent by this shot
		const shot_result critical = shoot(at, attack_type_critical);
		check(player.critical_strikes == 0, "critical strikes: an accepted critical spends the one held");
		check(long_shot_tiles > sim.m_combat.crit_attack_range && is_arrow(critical.event) &&
		          critical.event->attack_type == attack_type_critical &&
		          quantity_of(second_stack_row_id) == static_cast<int>(second_stack_quantity),
		      "ranged shot: a critical reaches the bow's range past crit_attack_range and spends no arrow");
		const std::optional<net::ranged_impact> critical_hit = land(at + delay_seconds(long_shot_tiles));
		const auto [critical_least, critical_most] = critical_band(long_shot_tiles, test_critical_bonus);
		check(critical_hit.has_value() && critical_hit->attack_type == attack_type_critical &&
		          critical_hit->damage >= critical_least && critical_hit->damage <= critical_most &&
		          target.current_hp == hp_before_critical - critical_hit->damage,
		      std::format("ranged shot: the critical at {} tiles lands {}..{} with its bonus (got {})", long_shot_tiles,
		                  critical_least, critical_most, critical_hit.has_value() ? critical_hit->damage : -1));
		// With none held a critical goes out as a basic shot (HB-0424), seamlessly: shot, never refused.
		at += between_shots;
		const shot_result downgraded = shoot(at, attack_type_critical);
		static_cast<void>(land(at + delay_seconds(long_shot_tiles)));
		check(is_arrow(downgraded.event) && downgraded.event->attack_type == attack_type_basic &&
		          player.critical_strikes == 0,
		      "critical strikes: a critical with none held is shot as a basic, nothing spent");
		// HB-0774: with one held but the bow's mastery short of full, the critical is shot as a basic and keeps the charge.
		check(sim.set_mastery(player, bow->mastery_id, net::mastery_max - 1, 0), "critical strikes: the bow's mastery is lowered");
		player.critical_strikes = 1;
		at += between_shots;
		const shot_result partial_critical = shoot(at, attack_type_critical);
		static_cast<void>(land(at + delay_seconds(long_shot_tiles)));
		check(is_arrow(partial_critical.event) && partial_critical.event->attack_type == attack_type_basic &&
		          player.critical_strikes == 1,
		      "critical strikes: a critical below full mastery is shot as a basic and keeps the held charge");
		check(sim.set_mastery(player, bow->mastery_id, net::mastery_max, 0), "critical strikes: the bow's mastery is full again");
		player.critical_strikes = 0;
		sim.m_combat.physical.critical_flat_min = seeded_bonus;
		sim.self_test_place(target, centre.x + shot_tiles, centre.y);

		constexpr int shots_from_second_stack = 2; // the two downgraded criticals; the critical itself spent none
		// 5. NO AMMO (the arrows moved to storage): the draw is announced, nothing spent, worn, dealt or scheduled.
		held(second_stack_row_id)->location = location_storage;
		const int hp_before_dry = target.current_hp;
		const int bow_before = bow_durability();
		at += between_shots;
		const shot_result dry = shoot(at, attack_type_basic);
		check(is_arrow(dry.event) && dry.event->no_ammo && dry.event->hit == net::attack_hit_missed &&
		          dry.event->damage == 0 && dry.event->killed == 0,
		      "ranged shot: with no bag arrow the event is an arrow shot, no_ammo, missed, 0 damage, not killed");
		check(!land(at + delay_seconds(shot_tiles)).has_value() && target.current_hp == hp_before_dry &&
		          bow_durability() == bow_before && !dry.inventory_sent && player.last_attack_seconds == at &&
		          quantity_of(second_stack_row_id) == static_cast<int>(second_stack_quantity) - shots_from_second_stack,
		      "ranged shot: with no arrow nothing is dealt, worn, spent or landed, but the cooldown is");
		// A CRITICAL WITH NO ARROW still fires (HB-0461): the held critical is the ammunition, so it is spent and
		// the shot lands, and the stored arrows are untouched.
		player.critical_strikes = 1;
		at += between_shots;
		const shot_result dry_critical = shoot(at, attack_type_critical);
		const std::optional<net::ranged_impact> dry_critical_hit = land(at + delay_seconds(shot_tiles));
		check(is_arrow(dry_critical.event) && !dry_critical.event->no_ammo && player.critical_strikes == 0 &&
		          dry_critical.event->attack_type == attack_type_critical && dry_critical_hit.has_value() &&
		          target.current_hp == hp_before_dry - dry_critical_hit->damage &&
		          quantity_of(second_stack_row_id) == static_cast<int>(second_stack_quantity) - shots_from_second_stack,
		      "critical strikes: a critical with no arrow fires and lands, spending the critical and no arrow");
		held(second_stack_row_id)->location = location_inventory;

		// 6. THE CTRL GATE (HB-0378) applies to a shot as to a swing, every cell: a shot that may strike flies and
		// spends one arrow; one that may not is dropped - no event, no arrow, no cooldown.
		for (const self_test_gate_cell& cell : self_test_gate_cells)
		{
			target.entity.set_faction(cell.hostile ? game::faction::enemy : game::faction::neutral);
			at += between_shots;
			const double before_gate = player.last_attack_seconds;
			const int arrows_before_gate = quantity_of(second_stack_row_id);
			const shot_result gated = attack(at, attack_type_basic, stance_combat, cell.attack_modes);
			const bool shot = is_arrow(gated.event) && player.last_attack_seconds == at &&
			                  quantity_of(second_stack_row_id) == arrows_before_gate - 1 &&
			                  sim.m_pending_arrows.size() == 1;
			const bool held_back = !gated.event.has_value() && player.last_attack_seconds == before_gate &&
			                       quantity_of(second_stack_row_id) == arrows_before_gate &&
			                       sim.m_pending_arrows.empty();
			check(cell.strikes ? shot : held_back,
			      std::format("ranged shot: gate cell '{}' {}", cell.label, cell.strikes ? "is shot" : "is not shot"));
			static_cast<void>(land(at + delay_seconds(shot_tiles)));
		}
		target.entity.set_faction(game::faction::enemy);

		// 7. PEACE with a bow is the melee peace swing (user, 2026-10-06): basic, dash and critical alike swing at
		// melee reach as a delivery-0 basic with no damage; no arrow, wear, ammo check or impact. At 5 tiles it is
		// refused as out of reach.
		const auto peace_swing_harmless = [&quantity_of, &bow_durability, &target, &sim](const shot_result& swung,
		                                                                                 int arrows, int bow_was,
		                                                                                 int hp_was)
		{
			return swung.event.has_value() &&
			       swung.event->delivery == static_cast<std::uint8_t>(net::attack_delivery::melee) &&
			       swung.event->attack_type == attack_type_basic && swung.event->damage == 0 &&
			       swung.event->hit == net::attack_hit_pending && !swung.event->no_ammo &&
			       quantity_of(second_stack_row_id) == arrows && bow_durability() == bow_was &&
			       target.current_hp == hp_was && sim.m_pending_arrows.empty() && !swung.inventory_sent;
		};
		sim.self_test_place(target, centre.x + hand_melee_reach_tiles, centre.y);
		const int arrows_before_peace = quantity_of(second_stack_row_id);
		const int bow_before_peace = bow_durability();
		const int hp_before_peace = target.current_hp;
		bool peace_all_swing = true;
		for (const std::uint8_t requested : {attack_type_basic, attack_type_dash, attack_type_critical})
		{
			at += between_shots;
			const shot_result swung = attack(at, requested, stance_peace, safe_on);
			peace_all_swing = peace_all_swing && player.last_attack_seconds == at &&
			                  peace_swing_harmless(swung, arrows_before_peace, bow_before_peace, hp_before_peace);
		}
		check(peace_all_swing, "ranged shot: in peace a bow's basic, dash or critical at 1 tile is a delivery-0 basic "
		                       "swing, 0 damage, no arrow spent, no wear, nothing in flight");
		sim.self_test_place(target, centre.x + peace_far_tiles, centre.y);
		bool peace_far_refused = true;
		for (const std::uint8_t requested : {attack_type_basic, attack_type_critical})
		{
			at += between_shots;
			const double before_far = player.last_attack_seconds;
			const shot_result distant = attack(at, requested, stance_peace, safe_on);
			peace_far_refused = peace_far_refused && !distant.event.has_value() &&
			                    player.last_attack_seconds == before_far && sim.m_pending_arrows.empty() &&
			                    quantity_of(second_stack_row_id) == arrows_before_peace;
		}
		check(peace_far_refused, "ranged shot: in peace a bow's attack at 5 tiles is refused as out of melee reach");
		sim.self_test_place(target, centre.x + shot_tiles, centre.y);

		// 8. THE SHOOTER LEAVES MID-FLIGHT: the arrow is wasted - no impact, nothing dealt - so logging out cannot
		// land an unbranded kill.
		at += between_shots;
		static_cast<void>(shoot(at, attack_type_basic));
		const int hp_before_logout = target.current_hp;
		player.entered = false;
		const std::optional<net::ranged_impact> orphaned = land(at + delay_seconds(shot_tiles));
		player.entered = true;
		check(!orphaned.has_value() && target.current_hp == hp_before_logout && sim.m_pending_arrows.empty(),
		      "ranged shot: an arrow whose shooter left meanwhile is wasted, with no impact sent");

		// 9. THE TARGET CHANGES MAP MID-FLIGHT: wasted, as if gone.
		at += between_shots;
		static_cast<void>(shoot(at, attack_type_basic));
		const std::int64_t shot_map = target.map_id;
		target.map_id = shot_map + elsewhere_map_offset;
		const std::optional<net::ranged_impact> left_map = land(at + delay_seconds(shot_tiles));
		target.map_id = shot_map;
		check(!left_map.has_value() && target.current_hp == hp_before_logout && sim.m_pending_arrows.empty(),
		      "ranged shot: an arrow whose target left the shot's map meanwhile is wasted, with no impact sent");

		// 10. A NO-DAMAGE ZONE AT IMPACT (the click's gate again): a pad under the target, then a safe-zone map,
		// each flipped on only for the landing and restored before the check.
		const std::int64_t zone_map = found_field->identity.id;
		at += between_shots;
		static_cast<void>(shoot(at, attack_type_basic));
		const bool pad_set =
			maps.self_test_set_nodamage(zone_map, target.entity.tile_x(), target.entity.tile_y(), true);
		const std::optional<net::ranged_impact> on_pad = land(at + delay_seconds(shot_tiles));
		const bool pad_cleared =
			maps.self_test_set_nodamage(zone_map, target.entity.tile_x(), target.entity.tile_y(), false);
		check(pad_set && pad_cleared && !on_pad.has_value() && target.current_hp == hp_before_logout &&
		          sim.m_pending_arrows.empty(),
		      "ranged shot: a target standing on a no-damage pad when the arrow lands is spared, no impact sent");
		at += between_shots;
		static_cast<void>(shoot(at, attack_type_basic));
		const bool zone_set = maps.self_test_set_damage_allowed(zone_map, false);
		const std::optional<net::ranged_impact> in_safe_zone = land(at + delay_seconds(shot_tiles));
		const bool zone_cleared = maps.self_test_set_damage_allowed(zone_map, true);
		check(zone_set && zone_cleared && !in_safe_zone.has_value() && target.current_hp == hp_before_logout &&
		          sim.m_pending_arrows.empty(),
		      "ranged shot: an arrow landing on a map that allows no damage is wasted, no impact sent");

		// 11. ARROW PROTECTION AT IMPACT: the ward the target wears when the arrow lands cuts it by its share, after
		// the physical resolve (HB-0770).
		active_status ward;
		ward.status_effect_id = arrow_ward != nullptr ? arrow_ward->id : 0;
		target.statuses = {ward};
		at += between_shots;
		static_cast<void>(shoot(at, attack_type_basic));
		const int warded_raw = sim.m_pending_arrows.empty() ? 0 : sim.m_pending_arrows.front().raw_damage;
		const int warded_absorb =
			std::min(sim.m_combat.physical.absorb_cap_pct, sim.status_physical_absorb_pct(target.statuses));
		const double ward_scale =
			catalog_protection_scale(sim.m_spells, target.statuses, game::ranged_pass_aspects());
		const int hp_before_ward = target.current_hp;
		const std::optional<net::ranged_impact> warded = land(at + delay_seconds(shot_tiles));
		// the flat cut is rolled and capped, so the shot lands anywhere in a range; the ward scales both ends
		const landed_damage_range warded_range = landed_damage_range_of(
			sim.m_combat.physical, absorbed_damage(warded_raw, warded_absorb), target.flat_defense);
		const int warded_least = protection_scaled_damage(warded_range.least, ward_scale);
		const int warded_most = protection_scaled_damage(warded_range.most, ward_scale);
		const int expected_warded = warded.has_value() ? warded->damage : -1;
		check(arrow_ward != nullptr && ward_scale < 1.0 && warded.has_value() && expected_warded >= warded_least &&
		          expected_warded <= warded_most && target.current_hp == hp_before_ward - expected_warded,
		      std::format("ranged shot: Arrow Protection at impact scales the shot by {:.2f} ({} -> {})", ward_scale,
		                  warded_raw, warded.has_value() ? warded->damage : -1));
		target.statuses.clear();

		// 12. A PLAYER TARGET: their defense and wards at impact, a worn piece of their armour, and a kill judged
		// as PvP - a same-nation victim shot with Ctrl brands the shooter.
		player.entity.set_faction(game::faction::aresden);
		client_session& victim = sim.self_test_enter_player(victim_id, victim_character, found_field->identity,
		                                                    centre.x + shot_tiles, centre.y + 1);
		victim.entity.set_faction(game::faction::aresden);
		victim.max_hp = victim_hp;
		victim.current_hp = victim_hp;
		net::inventory_item shield_row;
		shield_row.id = victim_shield_row_id;
		shield_row.item_id = static_cast<std::uint32_t>(shield->id);
		shield_row.quantity = 1;
		shield_row.location = location_equipped;
		shield_row.max_durability = static_cast<std::uint16_t>(shield->max_durability);
		shield_row.current_durability = shield_row.max_durability;
		victim.inventory.push_back(shield_row);
		const auto shoot_victim = [&sim, &player, &victim](double when)
		{
			net::attack_request request;
			request.target_id = victim.entity.id();
			request.attack_type = attack_type_basic;
			request.stance = stance_combat;
			request.attack_modes = net::pack_attack_modes(false, true); // a same-nation target needs Ctrl
			sim.handle_attack(player, request, when);
			return sim.m_pending_arrows.empty() ? 0 : sim.m_pending_arrows.front().raw_damage;
		};
		const int victim_tiles_x = shot_tiles;
		const int victim_tiles_y = 1;
		const double victim_delay = game::arrow_impact_delay_ms(sim.m_combat.attack_swing_ms, victim_tiles_x,
		                                                        victim_tiles_y) /
		                            hb::shared::units::milliseconds_per_second;
		at += between_shots;
		const int victim_raw = shoot_victim(at);
		// HB-0770: the location is rolled, so the shot lands as one of the five cuts (the shield at full, half of it
		// elsewhere); the victim wears no ward.
		const defender_profile victim_profile = sim.combat_profile_of(victim).defender;
		const int victim_shield_cut = flat_cut_at(sim.m_combat.physical, victim_profile, game::hit_location::shield);
		const std::optional<net::ranged_impact> on_victim = land(at + victim_delay);
		bool victim_cut_known = false;
		for (std::size_t index = 0; index < game::hit_location_count; ++index)
		{
			const int cut = flat_cut_at(sim.m_combat.physical, victim_profile, static_cast<game::hit_location>(index));
			const landed_damage_range expected = landed_damage_range_of(
				sim.m_combat.physical, absorbed_damage(victim_raw, victim_profile.absorb_pct), cut);
			victim_cut_known = victim_cut_known || (on_victim.has_value() && on_victim->damage >= expected.least &&
			                                        on_victim->damage <= expected.most);
		}
		check(victim_profile.shield_worn && victim_shield_cut == shield->defense && victim_cut_known &&
		          victim.current_hp == victim_hp - on_victim->damage && on_victim->killed == 0,
		      std::format("ranged shot: a player target takes the shot through a location cut at impact (shield {}, "
		                  "{} -> {})",
		                  victim_shield_cut, victim_raw, on_victim.has_value() ? on_victim->damage : -1));
		check(shield->max_durability == 0 ||
		          victim.inventory.back().current_durability ==
		              shield_row.max_durability - sim.m_combat.armor_wear_per_hit,
		      "ranged shot: the arrow wears the player target's armour as a swing does");
		const int brands_before = player.entity.get_criminal_count();
		victim.current_hp = 1;
		at += between_shots;
		static_cast<void>(shoot_victim(at));
		const std::optional<net::ranged_impact> fatal = land(at + victim_delay);
		check(fatal.has_value() && fatal->killed == 1 && victim.dead &&
		          player.entity.get_criminal_count() == brands_before + sim.m_combat.criminal.brand_per_kill,
		      "ranged shot: a same-nation player killed by an arrow is a PvP kill, and the shooter is branded");

		// 13. THE TARGET DIES IN FLIGHT: the arrow is wasted - no impact sent, nothing more dealt.
		at += between_shots;
		static_cast<void>(shoot(at, attack_type_basic));
		static_cast<void>(sim.apply_health_delta(target, -target.current_hp, health_source{}, nullptr, at));
		check(target.dead && sim.m_pending_arrows.size() == 1, "ranged shot: the target dies with an arrow in flight");
		check(!land(at + delay_seconds(shot_tiles)).has_value() && target.current_hp == 0 &&
		          sim.m_pending_arrows.empty(),
		      "ranged shot: an arrow whose target died meanwhile is wasted, with no impact sent");
		return check.ok();
	}

	bool world_runtime::self_test_item_faction_ammo_sets(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 3;
		constexpr std::size_t sessions_reserved = 1;
		constexpr std::uint32_t player_id = 463;
		constexpr std::int64_t player_character = 4631;
		constexpr std::uint32_t keeper_guid = creature_guid_base + 4631;
		constexpr std::uint32_t dummy_guid = creature_guid_base + 4632;
		constexpr int dummy_hp = 1000;
		constexpr std::int64_t minted_row_id_floor = 463'000;
		// the test's own items, far above any seeded id
		constexpr int elvine_cape_id = 990'301;
		constexpr int aresden_cape_id = 990'302;
		constexpr int old_arrows_id = 990'303;
		constexpr int new_arrows_id = 990'304;
		constexpr int odd_ammo_id = 990'305;
		constexpr int test_bow_id = 990'306;
		constexpr int odd_ammo_sub_type = static_cast<int>(game::item_sub_type::potion); // ammunition, not arrows
		constexpr std::uint64_t elvine_cape_row_id = 462'001;
		constexpr std::uint64_t aresden_cape_row_id = 462'002;
		constexpr std::uint64_t odd_ammo_row_id = 462'003;  // the LOWEST row id, but the wrong sub-type
		constexpr std::uint64_t older_arrows_row_id = 462'004;
		constexpr std::uint64_t newer_arrows_row_id = 462'009;
		constexpr std::uint32_t arrow_quantity = 5;
		constexpr std::uint32_t whole_stack = 0; // a drop of quantity 0 takes the whole stack
		constexpr int not_held = -1;
		// the seeded hero sets (world data 0041)
		constexpr std::size_t seeded_sets = 5; // four hero sets + dark_knights (world data 0042)
		constexpr int dark_knights_set = 5;
		const std::vector<int> dark_knights_pieces = {55, 56, 57, 58};
		constexpr int set_damage_bonus_pct = 10;
		constexpr int dark_knights_bonus_pct = 5; // user ruling 2026-10-12
		constexpr int aresden_warrior_set = 1;
		const std::vector<int> aresden_warrior_pieces = {21, 25, 29, 31};
		const std::vector<int> aresden_mage_pieces = {23, 27, 29}; // no leggings: a robe never goes with pants
		constexpr int hero_set_pieces = 4;
		constexpr int aresden_hero_cape = 18;
		constexpr std::uint64_t first_piece_row_id = 462'101;
		constexpr std::uint8_t stance_combat = 1;
		constexpr double at = 1000.0;
		constexpr double between_swings = 5.0;
		const std::string_view shops_table = "shops";

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "item rules: the catalogs load and a map has clear ground");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const game::tile_coord centre = field->centre;

		const auto define = [&rig](int id, game::item_type type, game::item_sub_type sub_type, int faction)
		{
			item_definition def;
			def.id = id;
			def.item_name = std::format("self_test_item_{}", id);
			def.item_type = static_cast<int>(type);
			def.item_sub_type = static_cast<int>(sub_type);
			def.faction_restriction = faction;
			def.max_stack = -1;
			if (type == game::item_type::armor)
			{
				def.equip_position = static_cast<int>(game::equip_position::back);
				def.is_equippable = true;
				def.max_stack = 1;
			}
			rig.items.self_test_define(def);
		};
		const int aresden = static_cast<int>(game::faction::aresden);
		const int elvine = static_cast<int>(game::faction::elvine);
		define(elvine_cape_id, game::item_type::armor, game::item_sub_type::cape, elvine);
		define(aresden_cape_id, game::item_type::armor, game::item_sub_type::cape, aresden);
		define(old_arrows_id, game::item_type::ammunition, game::item_sub_type::arrow, game::any_faction_restriction);
		define(new_arrows_id, game::item_type::ammunition, game::item_sub_type::arrow, game::any_faction_restriction);
		define(odd_ammo_id, game::item_type::ammunition, static_cast<game::item_sub_type>(odd_ammo_sub_type),
		       game::any_faction_restriction);
		item_definition bow;
		bow.id = test_bow_id;
		bow.item_name = "self_test_bow";
		bow.item_type = static_cast<int>(game::item_type::weapon);
		bow.item_sub_type = static_cast<int>(game::item_sub_type::bow);
		bow.ammo_sub_type = static_cast<int>(game::item_sub_type::arrow);
		rig.items.self_test_define(bow);

		sim.m_clients.reserve(sessions_reserved);
		static_cast<void>(sim.m_item_ids.self_test_seed(minted_row_id_floor));
		client_session& player = sim.self_test_enter_player(player_id, player_character, field->identity, centre.x,
		                                                    centre.y);
		player.entity.set_faction(game::faction::aresden);
		const auto hold = [&sim, &player](std::uint64_t row_id, int item_id, std::uint32_t quantity, std::uint8_t location)
		{
			net::inventory_item row;
			row.id = row_id;
			row.item_id = static_cast<std::uint32_t>(item_id);
			row.quantity = quantity;
			row.location = location;
			player.inventory.push_back(row);
			sim.self_test_link_whole(player);
		};
		const auto location_of = [&sim, &player, not_held](std::uint64_t row_id) -> int
		{
			const auto found = sim.find_inventory_item(player, row_id);
			return found != player.inventory.end() ? static_cast<int>(found->location) : not_held;
		};
		// The notices and bag snapshots a call sent the player.
		struct sent_to_player
		{
			bool wrong_faction = false;
			bool inventory_sent = false;
		};
		const auto watch = [&player](const auto& call)
		{
			const std::size_t mark = player.conn.queued_bytes().size();
			call();
			sent_to_player seen;
			for (const net::message& sent : self_test_queued_messages(player, mark))
			{
				if (const std::optional<net::action_notice> notice = net::action_notice::deserialize(sent))
				{
					seen.wrong_faction = seen.wrong_faction ||
					                     notice->code == static_cast<std::uint16_t>(net::notice_code::item_wrong_faction);
				}
				seen.inventory_sent = seen.inventory_sent ||
				                      net::peek_message_id(sent) == net::message_id::inventory_update;
			}
			return seen;
		};

		// 1. EQUIP (HB-0463): another faction's cape is refused with the notice and the bag re-sent; its own is worn.
		hold(elvine_cape_row_id, elvine_cape_id, 1, location_inventory);
		hold(aresden_cape_row_id, aresden_cape_id, 1, location_inventory);
		const sent_to_player refused_equip =
			watch([&] { sim.handle_equip(player, net::equip_request{.row_id = elvine_cape_row_id}); });
		check(location_of(elvine_cape_row_id) == location_inventory && refused_equip.wrong_faction &&
		          refused_equip.inventory_sent,
		      "item rules: an Aresden player equipping an Elvine cape is refused with item_wrong_faction, bag re-sent");
		const sent_to_player own_equip =
			watch([&] { sim.handle_equip(player, net::equip_request{.row_id = aresden_cape_row_id}); });
		check(location_of(aresden_cape_row_id) == location_equipped && !own_equip.wrong_faction,
		      "item rules: the player's own faction cape is worn");

		// 1b. GM MODE (HB-0492): the faction gate is skipped while it is on; switched off, the worn piece stays on,
		// and once removed it cannot be worn again.
		player.gm_mode = true;
		const sent_to_player gm_equip =
			watch([&] { sim.handle_equip(player, net::equip_request{.row_id = elvine_cape_row_id}); });
		const bool gm_worn = location_of(elvine_cape_row_id) == location_equipped && !gm_equip.wrong_faction;
		player.gm_mode = false;
		const bool kept_after_gm = location_of(elvine_cape_row_id) == location_equipped;
		sim.handle_unequip(player, net::unequip_request{.row_id = elvine_cape_row_id});
		const sent_to_player after_gm_equip =
			watch([&] { sim.handle_equip(player, net::equip_request{.row_id = elvine_cape_row_id}); });
		check(gm_worn && kept_after_gm && location_of(elvine_cape_row_id) == location_inventory &&
		          after_gm_equip.wrong_faction,
		      "item rules: GM mode wears another faction's cape; off, it stays worn, and once removed is refused again");
		sim.handle_equip(player, net::equip_request{.row_id = aresden_cape_row_id}); // back to step 1's state

		// 1c. BINDING (HB-0502): bound items stay, a unique one is held once, a wear limit caps the worn count; GM
		// mode passes all three. The Aresden cape is worn here.
		constexpr int bound_item_id = 990'307;
		constexpr std::uint64_t bound_item_row_id = 462'010;
		constexpr int wear_limit_reached = 1; // the one worn cape fills it
		constexpr int wear_limit_open = 2;
		item_definition bound;
		bound.id = bound_item_id;
		bound.item_name = "self_test_bound";
		bound.bind_type = static_cast<int>(game::item_bind::soulbound_on_pickup);
		rig.items.self_test_define(bound);
		item_definition cape_rules = *rig.items.definition_of(aresden_cape_id);
		cape_rules.is_unique = true;
		cape_rules.unique_equipped_limit = wear_limit_reached;
		item_definition cape_open = cape_rules;
		cape_open.is_unique = false;
		cape_open.unique_equipped_limit = wear_limit_open;
		const net::inventory_item free_instance;
		net::inventory_item worn_once_instance;
		worn_once_instance.is_soulbound = 1;
		item_definition on_equip = bound;
		on_equip.bind_type = static_cast<int>(game::item_bind::soulbound_on_equip);
		const bool player_rules = !item_may_leave(bound, free_instance) &&
		                          item_may_leave(on_equip, free_instance) &&
		                          !item_may_leave(on_equip, worn_once_instance) && !item_may_obtain(player, cape_rules) &&
		                          !item_may_wear_another(player, cape_rules) && item_may_obtain(player, cape_open) &&
		                          item_may_wear_another(player, cape_open);
		player.gm_mode = true;
		const bool gm_rules = !item_may_leave(bound, free_instance) && item_may_obtain(player, cape_rules) &&
		                      item_may_wear_another(player, cape_rules);
		// HB-0511: the drop is tried IN GM mode; the refusal sends the notice and the bag, never a ground spawn.
		hold(bound_item_row_id, bound_item_id, 1, location_inventory);
		bool bound_notice = false;
		int other_sent = 0;
		bool bag_resent = false;
		const std::size_t ground_before = sim.m_ground_items.size();
		const std::size_t bound_mark = player.conn.queued_bytes().size();
		sim.handle_drop(player, net::drop_item_request{.row_id = bound_item_row_id, .quantity = whole_stack});
		player.gm_mode = false;
		for (const net::message& sent : self_test_queued_messages(player, bound_mark))
		{
			const std::optional<net::action_notice> notice = net::action_notice::deserialize(sent);
			const bool is_bag = net::peek_message_id(sent) == net::message_id::inventory_update;
			bag_resent = bag_resent || is_bag;
			other_sent += notice.has_value() || is_bag ? 0 : 1;
			if (notice.has_value())
			{
				bound_notice = bound_notice || notice->code == static_cast<std::uint16_t>(net::notice_code::item_bound);
			}
		}
		const bool bound_kept = location_of(bound_item_row_id) == location_inventory;
		std::erase_if(player.inventory, [](const net::inventory_item& row) { return row.id == bound_item_row_id; });
		// Soulbound on equip: free in the bag, bound by the first wear.
		constexpr int on_equip_cape_id = 990'308;
		constexpr std::uint64_t on_equip_cape_row_id = 462'011;
		item_definition on_equip_cape = *rig.items.definition_of(aresden_cape_id);
		on_equip_cape.id = on_equip_cape_id;
		on_equip_cape.item_name = "self_test_on_equip_cape";
		on_equip_cape.bind_type = static_cast<int>(game::item_bind::soulbound_on_equip);
		rig.items.self_test_define(on_equip_cape);
		hold(on_equip_cape_row_id, on_equip_cape_id, 1, location_inventory);
		const bool free_before = sim.find_inventory_item(player, on_equip_cape_row_id)->is_soulbound == 0;
		sim.handle_equip(player, net::equip_request{.row_id = on_equip_cape_row_id});
		const auto worn_cape = sim.find_inventory_item(player, on_equip_cape_row_id);
		const bool bound_by_wear = worn_cape->location == location_equipped && worn_cape->is_soulbound == 1 &&
		                           !item_may_leave(on_equip_cape, *worn_cape);
		sim.handle_equip(player, net::equip_request{.row_id = aresden_cape_row_id});
		std::erase_if(player.inventory, [](const net::inventory_item& row) { return row.id == on_equip_cape_row_id; });
		check(free_before && bound_by_wear,
		      "item rules: a soulbound_on_equip item is free in the bag and bound (is_soulbound) by its first wear");
		check(player_rules && gm_rules && bound_kept && bound_notice && bag_resent && other_sent == 0 &&
		          sim.m_ground_items.size() == ground_before,
		      "item rules: a bound item is not dropped (item_bound), a held unique is not obtained again, the wear limit "
		      "caps the worn count; GM mode passes the last two but never drops a bound item, and the refusal sends "
		      "only the notice and the bag");

		// 2. PICKUP: the Elvine cape, dropped, cannot be picked up by an Aresden player; an Elvine one takes it.
		sim.handle_drop(player, net::drop_item_request{.row_id = elvine_cape_row_id, .quantity = whole_stack});
		const std::size_t rows_after_drop = player.inventory.size();
		const sent_to_player refused_pickup = watch([&] { sim.handle_pickup(player, net::pickup_request{}); });
		check(location_of(elvine_cape_row_id) == not_held && player.inventory.size() == rows_after_drop &&
		          refused_pickup.wrong_faction,
		      "item rules: an Aresden player cannot pick up an Elvine cape (item_wrong_faction), it stays on the ground");
		// HB-0496: in GM mode the same pick-up succeeds; dropped again, so the Elvine check below still finds it.
		player.gm_mode = true;
		const sent_to_player gm_pickup = watch([&] { sim.handle_pickup(player, net::pickup_request{}); });
		const bool gm_took = player.inventory.size() == rows_after_drop + 1 && !gm_pickup.wrong_faction &&
		                     static_cast<int>(player.inventory.back().item_id) == elvine_cape_id;
		player.gm_mode = false;
		if (gm_took)
		{
			sim.handle_drop(player, net::drop_item_request{.row_id = player.inventory.back().id, .quantity = whole_stack});
		}
		check(gm_took && player.inventory.size() == rows_after_drop,
		      "item rules: in GM mode an Aresden player picks up the Elvine cape (no item_wrong_faction)");
		player.entity.set_faction(game::faction::elvine);
		const sent_to_player own_pickup = watch([&] { sim.handle_pickup(player, net::pickup_request{}); });
		check(player.inventory.size() == rows_after_drop + 1 && !own_pickup.wrong_faction &&
		          static_cast<int>(player.inventory.back().item_id) == elvine_cape_id,
		      "item rules: an Elvine player picks the same cape up");
		player.entity.set_faction(game::faction::aresden);

		// 3. SHOP BUY: a seeded ware locked to the other faction is refused; unlocked again it sells.
		const shop_definition* shop = nullptr;
		const item_definition* ware = nullptr;
		for (const hb::shared::db::row_set::row_view row : world.select_rows(std::string(shops_table), {"id"}, {}))
		{
			const shop_definition* candidate = rig.shops.shop_of(static_cast<int>(row.int64(0)));
			if (shop != nullptr || candidate == nullptr || !candidate->can_buy)
			{
				continue;
			}
			for (const shop_item& listing : rig.shops.items_of(candidate->id))
			{
				const item_definition* listed = rig.items.definition_of(listing.item_id);
				if (listed != nullptr && listed->id != rig.items.gold_item_id())
				{
					shop = candidate;
					ware = listed;
					break;
				}
			}
		}
		check(shop != nullptr && ware != nullptr && rig.items.definition_of(rig.items.gold_item_id()) != nullptr,
		      "item rules: the world has gold and a shop with a buyable ware");
		if (shop == nullptr || ware == nullptr || rig.items.definition_of(rig.items.gold_item_id()) == nullptr)
		{
			return check.ok();
		}
		write_unit gold_unit = atomic_unit(unit_shop_sell);
		constexpr std::int64_t purse = 1'000'000;
		static_cast<void>(sim.grant_gold(player, purse, gold_source::sale, gold_unit));
		npc keeper = self_test_creature(keeper_guid, field->identity.id, centre.x + 1, centre.y);
		static_cast<void>(sim.add_npc(std::move(keeper), at));
		player.talk_npc_guid = keeper_guid;
		player.shop_id = static_cast<std::uint32_t>(shop->id);
		item_definition locked_ware = *ware;
		const item_definition open_ware = *ware;
		locked_ware.faction_restriction = elvine;
		rig.items.self_test_define(locked_ware);
		const auto ware_held = [&player, &open_ware]()
		{
			std::int64_t held = 0;
			for (const net::inventory_item& item : player.inventory)
			{
				held += static_cast<int>(item.item_id) == open_ware.id ? static_cast<std::int64_t>(item.quantity) : 0;
			}
			return held;
		};
		const auto buy = [&]()
		{
			sim.handle_shop_buy(player, net::shop_buy_request{.npc_guid = keeper_guid,
			                                                  .item_id = static_cast<std::uint32_t>(open_ware.id),
			                                                  .quantity = 1});
		};
		const auto held_before_buy = ware_held();
		const sent_to_player refused_buy = watch(buy);
		check(ware_held() == held_before_buy && refused_buy.wrong_faction,
		      "item rules: buying a ware locked to the other faction is refused with item_wrong_faction");
		rig.items.self_test_define(open_ware);
		const sent_to_player own_buy = watch(buy);
		check(ware_held() > held_before_buy && !own_buy.wrong_faction,
		      "item rules: the same ware with no faction lock is bought");

		// 4. AMMO BY SUB-TYPE (HB-0464): any arrow-sub-type ammunition serves; of two stacks the lower row id goes first,
		// whatever the bag order, and ammunition of another sub-type is never picked even with the lowest row id.
		hold(newer_arrows_row_id, new_arrows_id, arrow_quantity, location_inventory);
		hold(older_arrows_row_id, old_arrows_id, arrow_quantity, location_inventory);
		hold(odd_ammo_row_id, odd_ammo_id, arrow_quantity, location_inventory);
		const net::inventory_item* picked = sim.find_ammo_stack(player, bow.ammo_sub_type);
		check(picked != nullptr && picked->id == older_arrows_row_id,
		      "item rules: a bow firing arrows uses the arrow stack with the lowest row, skipping other ammunition");
		sim.find_inventory_item(player, older_arrows_row_id)->location = location_equipped; // no longer in the bag
		picked = sim.find_ammo_stack(player, bow.ammo_sub_type);
		check(picked != nullptr && picked->id == newer_arrows_row_id,
		      "item rules: another arrow item of the same sub-type serves once the first stack is gone");
		check(sim.find_ammo_stack(player, game::no_ammo_sub_type) == nullptr &&
		          game::is_ranged_weapon(bow.item_type, bow.ammo_sub_type) &&
		          !game::is_ranged_weapon(bow.item_type, game::no_ammo_sub_type),
		      "item rules: a weapon naming no ammo sub-type is melee and fires nothing");
		player.inventory.erase(sim.find_inventory_item(player, older_arrows_row_id));

		// 5. SETS (HB-0465): the seeded hero sets; a complete one stamps the flameburst on the attack_event.
		const std::vector<item_set_definition>& sets = rig.items.sets();
		const bool sets_seeded = sets.size() == seeded_sets && sets.front().id == aresden_warrior_set &&
		                         sets.front().item_ids == aresden_warrior_pieces && sets.front().pieces_required == hero_set_pieces &&
		                         sets.front().bonus_kind ==
		                             static_cast<int>(game::item_set_bonus::hero_item_flameburst);
		check(sets_seeded, "item rules: hb_world seeds five sets, aresden_warrior = {21,25,29,31}, 4 pieces");
		const bool bonuses_seeded = sets_seeded && sets[0].physical_damage_bonus_pct == set_damage_bonus_pct &&
		                            sets[0].magic_damage_bonus_pct == 0 && sets.back().id == dark_knights_set &&
		                            sets.back().item_ids == dark_knights_pieces &&
		                            sets.back().physical_damage_bonus_pct == dark_knights_bonus_pct &&
		                            sets.back().bonus_kind == static_cast<int>(game::item_set_bonus::dark_knight_shadow);
		check(bonuses_seeded, "item rules: warrior sets grant +10% physical, dark_knights +5% and the shadow");
		npc placed = self_test_creature(dummy_guid, field->identity.id, centre.x, centre.y + 1);
		placed.entity.set_faction(game::faction::enemy);
		placed.max_hp = dummy_hp;
		placed.current_hp = dummy_hp;
		npc& dummy = sim.add_npc(std::move(placed), at);
		const auto swing_bonus = [&](double when)
		{
			net::attack_request request;
			request.target_id = dummy.entity.id();
			request.attack_type = attack_type_basic;
			request.stance = stance_combat;
			request.attack_modes = net::attack_mode_safe;
			const std::size_t mark = player.conn.queued_bytes().size();
			sim.handle_attack(player, request, when);
			std::optional<std::uint8_t> bonus;
			for (const net::message& sent : self_test_queued_messages(player, mark))
			{
				if (const std::optional<net::attack_event> event = net::attack_event::deserialize(sent))
				{
					bonus = event->set_bonus;
				}
			}
			return bonus;
		};
		const auto wear = [&](const std::vector<int>& pieces)
		{
			std::erase_if(player.inventory, [](const net::inventory_item& item)
			              { return item.location == location_equipped; });
			std::uint64_t row_id = first_piece_row_id;
			for (const int piece : pieces)
			{
				hold(row_id++, piece, 1, location_equipped);
			}
		};
		constexpr std::uint8_t flameburst = static_cast<std::uint8_t>(game::item_set_bonus::hero_item_flameburst);
		constexpr std::uint8_t no_bonus = static_cast<std::uint8_t>(game::item_set_bonus::none);
		double when = at;
		wear(aresden_warrior_pieces);
		const std::optional<std::uint8_t> full = swing_bonus(when);
		check(full == flameburst, "item rules: a full warrior set stamps hero_item_flameburst on the melee attack_event");
		when += between_swings;
		wear(aresden_mage_pieces);
		check(sim.worn_set_bonus(player).visual == game::item_set_bonus::hero_item_flameburst,
		      "item rules: the shared hauberk completes the three-piece mage set too");
		wear({aresden_warrior_pieces[0], aresden_warrior_pieces[1], aresden_warrior_pieces[2], aresden_hero_cape});
		const std::optional<std::uint8_t> partial = swing_bonus(when);
		check(partial == no_bonus && sim.worn_set_bonus(player).visual == game::item_set_bonus::none,
		      "item rules: three pieces and the hero cape stamp no bonus - the cape is no set piece");
		wear({aresden_hero_cape});
		check(sim.worn_set_bonus(player).visual == game::item_set_bonus::none, "item rules: the cape alone grants nothing");
		// the seeded damage bonuses reach the live combat paths (self_test_item_sets proves the fold itself)
		constexpr double bonus_tolerance = 1e-9;
		const double bonus_factor = game::magic_damage_bonus_factor(set_damage_bonus_pct);
		wear(aresden_warrior_pieces);
		check(std::abs(sim.worn_set_bonus(player).physical_damage_factor - bonus_factor) < bonus_tolerance,
		      "item rules: a full warrior set gives the wearer x1.10 physical damage");
		wear(aresden_mage_pieces);
		check(std::abs(sim.worn_set_bonus(player).magic_damage_factor - bonus_factor) < bonus_tolerance,
		      "item rules: a full mage set gives the wearer x1.10 spell damage");
		wear(dark_knights_pieces);
		check(std::abs(sim.worn_set_bonus(player).physical_damage_factor -
		               game::magic_damage_bonus_factor(dark_knights_bonus_pct)) < bonus_tolerance &&
		          sim.worn_set_bonus(player).persistent_visual == game::item_set_bonus::dark_knight_shadow,
		      "item rules: dark_knights gives x1.05 physical and the persistent shadow");
		when += between_swings;
		check(swing_bonus(when) == no_bonus,
		      "item rules: a full dark_knights set never flags the attack_event (the shadow is not per-attack)");
		wear({dark_knights_pieces[0], dark_knights_pieces[1], dark_knights_pieces[2]});
		check(sim.worn_set_bonus(player).physical_damage_factor == game::magic_damage_factor_normal,
		      "item rules: three dark_knights pieces give no damage bonus");
		wear({});

		// 6. ROBE AND PANTS (user rule, 2026-10-12): equipping either takes the other off, both ways.
		constexpr int robe_id = 990'307;
		constexpr int pants_id = 990'308;
		constexpr std::uint64_t robe_row_id = 462'201;
		constexpr std::uint64_t pants_row_id = 462'202;
		item_definition robe;
		robe.id = robe_id;
		robe.item_name = "self_test_robe";
		robe.item_type = static_cast<int>(game::item_type::clothing);
		robe.item_sub_type = static_cast<int>(game::item_sub_type::robe);
		robe.equip_position = static_cast<int>(game::equip_position::body);
		robe.is_equippable = true;
		rig.items.self_test_define(robe);
		item_definition pants;
		pants.id = pants_id;
		pants.item_name = "self_test_pants";
		pants.item_type = static_cast<int>(game::item_type::clothing);
		pants.item_sub_type = static_cast<int>(game::item_sub_type::leggings);
		pants.equip_position = static_cast<int>(game::equip_position::pants);
		pants.is_equippable = true;
		rig.items.self_test_define(pants);
		wear({});
		hold(robe_row_id, robe_id, 1, location_inventory);
		hold(pants_row_id, pants_id, 1, location_inventory);
		sim.handle_equip(player, net::equip_request{.row_id = pants_row_id});
		sim.handle_equip(player, net::equip_request{.row_id = robe_row_id});
		check(location_of(robe_row_id) == location_equipped && location_of(pants_row_id) == location_inventory,
		      "item rules: equipping a robe over pants takes the pants off");
		sim.handle_equip(player, net::equip_request{.row_id = pants_row_id});
		check(location_of(pants_row_id) == location_equipped && location_of(robe_row_id) == location_inventory,
		      "item rules: equipping pants under a robe takes the robe off");
		check(game::worn_pieces_clash(game::equip_position::body, robe.item_sub_type, game::equip_position::pants,
		                              pants.item_sub_type) &&
		          !game::worn_pieces_clash(game::equip_position::body,
		                                   static_cast<int>(game::item_sub_type::chestplate),
		                                   game::equip_position::pants, pants.item_sub_type),
		      "item rules: a robe clashes with pants, a chestplate does not");
		return check.ok();
	}

	bool world_runtime::self_test_attack_modes(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr std::size_t attack_request_payload_bytes =
			net::message_id_size + sizeof(std::uint32_t) + 3 * sizeof(std::uint8_t);
		constexpr std::size_t release_request_payload_bytes = net::message_id_size + 3 * sizeof(std::uint16_t) +
		                                                      sizeof(std::uint32_t) + 2 * sizeof(std::uint8_t);
		constexpr std::uint8_t both_modes = net::attack_mode_safe | net::attack_mode_force;
		constexpr int field_half = 3;
		constexpr std::uint32_t player_id = 77;
		constexpr std::int64_t player_character = 177;
		constexpr std::uint32_t target_guid = creature_guid_base + 77;
		constexpr int target_hp = 100'000; // outlives every swing the table lands
		constexpr int caster_hp = 100'000; // outlives a Blizzard beat on their own tile
		constexpr std::uint8_t stance_combat = 1;
		constexpr double between_swings = 2.0; // past the swing floor
		constexpr std::uint32_t safe_cast_id = 9378;
		constexpr std::uint32_t open_cast_id = 9379;
		constexpr std::string_view skip_self_note = "skip self";

		// 1. THE WIRE: two bits in the old byte's place, the rest reserved; both requests keep their size.
		check(net::pack_attack_modes(true, true) == both_modes && net::pack_attack_modes(false, false) == 0 &&
		          net::attack_modes_safe(net::attack_mode_safe) && !net::attack_modes_force(net::attack_mode_safe) &&
		          net::attack_modes_force(net::attack_mode_force) && !net::attack_modes_safe(net::attack_mode_force),
		      "attack modes: bit0 is safe mode and bit1 the held Ctrl, each read alone");
		net::attack_request swing_wire;
		swing_wire.target_id = target_guid;
		swing_wire.attack_modes = both_modes;
		const net::message swing_packed = swing_wire.serialize();
		const std::optional<net::attack_request> swing_back = net::attack_request::deserialize(swing_packed);
		net::spell_release_request release_wire;
		release_wire.attack_modes = net::attack_mode_force;
		const net::message release_packed = release_wire.serialize();
		const std::optional<net::spell_release_request> release_back =
			net::spell_release_request::deserialize(release_packed);
		check(swing_packed.payload.size() == attack_request_payload_bytes &&
		          swing_packed.payload.back() == both_modes && swing_back.has_value() &&
		          swing_back->attack_modes == both_modes &&
		          release_packed.payload.size() == release_request_payload_bytes &&
		          release_packed.payload.back() == net::attack_mode_force && release_back.has_value() &&
		          release_back->attack_modes == net::attack_mode_force,
		      "attack modes: attack_request and spell_release_request carry the bits last, same size, round trip");
		check(net::attack_request{}.attack_modes == net::attack_mode_safe &&
		          net::spell_release_request{}.attack_modes == net::attack_mode_safe,
		      "attack modes: an unset request defaults to safe mode, Ctrl not held");

		// 2. MAY_STRIKE, whole: hostile always, forbidden never, non-hostile only with safe off and Ctrl held.
		bool table_holds = true;
		for (const bool safe_mode : {false, true})
		{
			for (const bool force_held : {false, true})
			{
				table_holds = table_holds &&
				              game::may_strike(game::attack_permission::allowed, safe_mode, force_held) &&
				              !game::may_strike(game::attack_permission::forbidden, safe_mode, force_held) &&
				              game::may_strike(game::attack_permission::needs_force_friendly, safe_mode,
				                               force_held) == (!safe_mode && force_held) &&
				              game::may_strike(game::attack_permission::needs_force_neutral, safe_mode,
				                               force_held) == force_held;
			}
		}
		check(table_holds, "attack modes: may_strike answers every permission and mode as the 2026-10-06 ruling, "
		                   "a neutral creature to Ctrl even in safe mode (HB-0427)");
		// HB-0427: a player against wildlife is needs_force_neutral; against a same-faction creature, friendly.
		game::combatant_identity hunter;
		hunter.is_player = true;
		hunter.team = game::faction::aresden;
		game::combatant_identity wildlife;
		wildlife.team = game::faction::neutral;
		game::combatant_identity townsfolk;
		townsfolk.team = game::faction::aresden;
		check(game::attack_permission_of(hunter, wildlife) == game::attack_permission::needs_force_neutral &&
		          game::attack_permission_of(hunter, townsfolk) == game::attack_permission::needs_force_friendly,
		      "attack modes: wildlife reads needs_force_neutral, a same-faction creature needs_force_friendly");

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		check(rig.loaded && found_field.has_value(), "attack modes: the catalogs load and a map has clear ground");
		if (!rig.loaded || !found_field.has_value())
		{
			return check.ok();
		}
		const spell_definition* blizzard = rig.spells.definition_of_name("blizzard");
		const game::tile_coord centre = found_field->centre;
		const game::map_data* field_map = maps.map_of(found_field->identity.id);
		const bool ready = blizzard != nullptr && blizzard->can_target_self && !blizzard->outcomes.empty() &&
		                   maps.damage_allowed(found_field->identity.id) && field_map != nullptr &&
		                   !hb::shared::game::is_no_damage_tile(*field_map, centre.x, centre.y) &&
		                   !hb::shared::game::is_no_damage_tile(*field_map, centre.x + hand_melee_reach_tiles, centre.y);
		check(ready, "attack modes: hb_world holds blizzard (can target self) and the test ground allows damage");
		if (!ready)
		{
			return check.ok();
		}

		world_runtime& sim = *rig.sim;
		sim.m_clients.reserve(1); // the session is held by reference below
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, found_field->identity, centre.x, centre.y);
		npc placed = self_test_creature(target_guid, found_field->identity.id, centre.x + hand_melee_reach_tiles,
		                                centre.y);
		placed.max_hp = target_hp;
		placed.current_hp = target_hp;
		npc& target = sim.add_npc(std::move(placed), 0.0);

		// 3. EVERY GATE CELL FOR A SWING: one that may strike lands (event, cooldown); one that may not is dropped.
		double at = 1000.0;
		for (const self_test_gate_cell& cell : self_test_gate_cells)
		{
			target.entity.set_faction(cell.hostile ? game::faction::enemy : game::faction::neutral);
			at += between_swings;
			const double before_gate = player.last_attack_seconds;
			net::attack_request request;
			request.target_id = target.entity.id();
			request.attack_type = attack_type_basic;
			request.stance = stance_combat;
			request.attack_modes = cell.attack_modes;
			const std::size_t mark = player.conn.queued_bytes().size();
			sim.handle_attack(player, request, at);
			bool swung = false;
			for (const net::message& sent : self_test_queued_messages(player, mark))
			{
				swung = swung || net::attack_event::deserialize(sent).has_value();
			}
			const bool landed = swung && player.last_attack_seconds == at;
			const bool held_back = !swung && player.last_attack_seconds == before_gate;
			check(cell.strikes ? landed : held_back,
			      std::format("attack modes: gate cell '{}' {}", cell.label,
			                  cell.strikes ? "is struck" : "is not struck"));
		}

		// 3b. CRITICAL STRIKES (HB-0424): the cap is floor(level / 10); the minute clock grants one up to it and pushes
		// the count and cap in a vitals_update; a lower level clamps the held count to its cap.
		constexpr int crit_level = 35;
		constexpr int crit_cap = 3;
		constexpr int low_level = 9;
		const int entered_level = player.stats.level;
		player.stats.level = crit_level;
		player.critical_strikes = crit_cap - 1;
		player.next_critical_strike_seconds = at;
		std::size_t vitals_mark = player.conn.queued_bytes().size();
		sim.regen_critical_strikes(player, at);
		std::optional<net::vitals_update> pushed;
		for (const net::message& sent : self_test_queued_messages(player, vitals_mark))
		{
			if (const std::optional<net::vitals_update> vitals = net::vitals_update::deserialize(sent))
			{
				pushed = vitals;
			}
		}
		const bool granted = sim.critical_strike_cap(crit_level) == crit_cap && player.critical_strikes == crit_cap &&
		                     pushed.has_value() && pushed->critical_strikes == crit_cap &&
		                     pushed->max_critical_strikes == crit_cap;
		player.next_critical_strike_seconds = at;
		sim.regen_critical_strikes(player, at);
		const bool capped = player.critical_strikes == crit_cap;
		const bool clock_waits = player.next_critical_strike_seconds == at + critical_strike_regen_seconds;
		vitals_mark = player.conn.queued_bytes().size();
		sim.regen_critical_strikes(player, at); // nothing due, nothing changed: nothing sent
		const bool quiet = self_test_queued_messages(player, vitals_mark).empty();
		player.stats.level = low_level;
		sim.regen_critical_strikes(player, at);
		check(granted && capped && clock_waits && quiet && player.critical_strikes == 0,
		      "critical strikes: level 35 holds 3, the minute grants one up to the cap and pushes count + cap, "
		      "nothing is sent when nothing changed, and level 9 clamps to 0");
		net::vitals_update wire;
		wire.critical_strikes = crit_cap;
		wire.max_critical_strikes = crit_cap;
		const std::optional<net::vitals_update> wire_back = net::vitals_update::deserialize(wire.serialize());
		net::world_enter_response enter_wire;
		enter_wire.critical_strikes = crit_cap - 1;
		enter_wire.max_critical_strikes = crit_cap;
		const std::optional<net::world_enter_response> enter_back =
			net::world_enter_response::deserialize(enter_wire.serialize());
		check(wire_back.has_value() && wire_back->critical_strikes == crit_cap &&
		          wire_back->max_critical_strikes == crit_cap && enter_back.has_value() &&
		          enter_back->critical_strikes == crit_cap - 1 && enter_back->max_critical_strikes == crit_cap,
		      "critical strikes: vitals_update and world_enter_response carry the count and cap");
		player.stats.level = entered_level;

		// 4. SAFE MODE SPARES ITS CASTER (user, 2026-10-06): the seeded Blizzard's beats on the caster's own tile
		// leave their HP whole with safe mode on, and strike them with it off.
		player.max_hp = caster_hp;
		player.current_hp = caster_hp;
		const auto storm_on_caster = [&sim, &player, blizzard, &found_field](std::uint32_t cast_id,
		                                                                       std::uint8_t attack_modes, double now)
		{
			pending_cast cast;
			cast.cast_id = cast_id;
			cast.caster_id = player.entity.id();
			cast.map_id = found_field->identity.id;
			cast.caster_identity = game::identity_of_player(player.entity);
			cast.safe_attack = net::attack_modes_safe(attack_modes); // as handle_spell_release decodes it
			cast.spell = *blizzard;
			for (std::size_t index = 0; index < cast.spell.outcomes.size(); ++index)
			{
				scheduled_application application;
				application.outcome_index = index;
				application.tile_x = player.entity.tile_x();
				application.tile_y = player.entity.tile_y();
				sim.apply_spell_beat(cast, application, &player, now);
			}
			return cast.victim_notes;
		};
		at += between_swings;
		const std::string safe_record = storm_on_caster(safe_cast_id, net::attack_mode_safe, at);
		check(player.current_hp == caster_hp && safe_record.find(skip_self_note) != std::string::npos,
		      "attack modes: with safe mode on the caster's own Blizzard skips them, HP whole");
		at += between_swings;
		const std::string open_record = storm_on_caster(open_cast_id, net::attack_mode_force, at);
		check(player.current_hp < caster_hp && open_record.find(skip_self_note) == std::string::npos,
		      std::format("attack modes: with safe mode off the caster's own Blizzard strikes them (HP {} of {})",
		                  player.current_hp, caster_hp));

		// 5. EVERY HIT PAYS (HB-0881, user 2026-11-05): with the seeded Blizzard's rows authored to pay, each damage
		// outcome - an impact and its 50% ring (HB-0883) - kills its own frail
		// victim and raises a sub-cap caster's experience, direct or splashed alike. A field tick reads the same
		// switch, authored off for field spells.
		constexpr int frail_hp = 1;
		constexpr std::uint32_t frail_guid_base = target_guid + 100;
		constexpr std::uint32_t paying_cast_id = 9380;
		spell_definition paying = *blizzard;
		for (spell_outcome_def& outcome : paying.outcomes)
		{
			outcome.grants_experience = true;
		}
		int hits_paid = 0;
		int hits_tried = 0;
		int next_victim = 0;
		std::string unpaid;
		for (std::size_t index = 0; index < paying.outcomes.size(); ++index)
		{
			if (static_cast<game::outcome_kind>(paying.outcomes[index].kind) != game::outcome_kind::damage)
			{
				continue;
			}
			for (const bool direct : {true, false})
			{
				// each victim on its own tile along the row, past the target
				const int victim_x = centre.x + hand_melee_reach_tiles + ++next_victim;
				npc frail = self_test_creature(frail_guid_base + static_cast<std::uint32_t>(next_victim),
				                               found_field->identity.id, victim_x, centre.y);
				frail.entity.set_faction(game::faction::enemy);
				frail.max_hp = frail_hp;
				frail.current_hp = frail_hp;
				const std::uint32_t victim_id = sim.add_npc(std::move(frail), at).entity.id();
				pending_cast cast;
				cast.cast_id = paying_cast_id + static_cast<std::uint32_t>(next_victim);
				cast.caster_id = player.entity.id();
				cast.map_id = found_field->identity.id;
				cast.caster_identity = game::identity_of_player(player.entity);
				cast.safe_attack = false;
				cast.spell = paying;
				scheduled_application application;
				application.outcome_index = index;
				application.tile_x = victim_x;
				application.tile_y = centre.y;
				application.direct = direct;
				const std::uint64_t before = player.experience;
				const int level_before = player.stats.level;
				at += between_swings;
				sim.apply_spell_beat(cast, application, &player, at);
				const npc* struck = sim.find_npc(victim_id);
				++hits_tried;
				if (struck != nullptr && struck->dead &&
				    (player.experience > before || player.stats.level > level_before)) // a level-up resets the bar
				{
					++hits_paid;
				}
				else
				{
					unpaid += std::format(" [o{} direct={} dead={} {}]", index, direct, struck != nullptr && struck->dead,
					                      cast.victim_notes);
				}
			}
		}
		check(hits_tried > 0 && hits_paid == hits_tried,
		      std::format("spell experience: every Blizzard damage outcome pays, direct or splashed ({} of {} hits){}",
		                  hits_paid, hits_tried, unpaid));
		return check.ok();
	}


	bool world_runtime::self_test_currency_prices(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		// THE WIRE: costs ride each stock row, capped at max_shop_costs; the notice carries its subject.
		net::shop_open sent;
		net::shop_stock_row wide;
		wide.item_id = 1;
		for (std::uint32_t c = 0; c < net::max_shop_costs + 1; ++c)
		{
			wide.costs.push_back(net::shop_cost_row{.currency_item_id = 100 + c, .amount = c + 1});
		}
		sent.stock.push_back(wide);
		net::shop_stock_row after;
		after.item_id = 2;
		after.buy_price = 7;
		sent.stock.push_back(after);
		const std::optional<net::shop_open> read = net::shop_open::deserialize(sent.serialize());
		net::action_notice named;
		named.code = static_cast<std::uint16_t>(net::notice_code::not_enough_currency);
		named.subject_item_id = 68;
		const std::optional<net::action_notice> named_back = net::action_notice::deserialize(named.serialize());
		check(read.has_value() && read->stock.size() == 2 && read->stock[0].costs.size() == net::max_shop_costs &&
		          read->stock[0].costs[0].currency_item_id == 100 && read->stock[1].item_id == 2 &&
		          read->stock[1].buy_price == 7 && read->stock[1].costs.empty() && named_back.has_value() &&
		          named_back->subject_item_id == 68,
		      "currency prices: a stock row carries at most max_shop_costs costs and the next row reads intact; a "
		      "notice carries its subject item");

		constexpr int potion_id = 41;
		constexpr int token_id = 68;
		constexpr int vendor_shop_id = 9506;
		constexpr int listing_gold = 25'000;
		constexpr int listing_tokens = 25;
		constexpr int rate = 3;
		constexpr int field_half = 2;
		constexpr std::uint32_t player_id = 506;
		constexpr std::int64_t player_character = 5061;
		constexpr std::uint32_t keeper_guid = creature_guid_base + 5061;
		constexpr std::uint64_t gold_row_id = 50601;
		constexpr std::uint64_t token_stack_a = 50602;
		constexpr std::uint64_t token_stack_b = 50603;
		constexpr std::int64_t minted_row_id_floor = 6200;
		constexpr std::uint32_t tokens_in_a = 20;
		constexpr std::uint32_t tokens_in_b = 10;
		constexpr std::int64_t gold_carried = 30'000;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		const item_definition* potion = rig.loaded ? rig.items.definition_of(potion_id) : nullptr;
		const item_definition* token = rig.loaded ? rig.items.definition_of(token_id) : nullptr;
		const bool ready = found_field.has_value() && potion != nullptr && token != nullptr &&
		                   token->item_type == static_cast<int>(game::item_type::currency);
		check(ready, "currency prices: the catalogs load, a clear field, the potion and the Enemy Kill Token (currency)");
		if (!ready)
		{
			return check.ok();
		}
		// A buy-only vendor: one potion for 25000 gold + 25 tokens.
		shop_definition vendor;
		vendor.id = vendor_shop_id;
		vendor.internal_name = "self_test_vendor";
		vendor.can_buy = true;
		vendor.can_sell = false;
		vendor.can_repair = false;
		shop_item ware;
		ware.id = vendor_shop_id;
		ware.shop_id = vendor_shop_id;
		ware.item_id = potion_id;
		ware.gold_price = listing_gold;
		ware.costs.push_back(listing_cost{.currency_item_id = token_id, .amount = listing_tokens});
		rig.shops.self_test_add_listing(vendor, {ware});

		world_runtime& sim = *rig.sim;
		sim.m_city_tax_percent = rate;
		sim.m_aresden_home_map_id = found_field->identity.id;
		const game::tile_coord centre = found_field->centre;
		sim.m_clients.reserve(1);
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, found_field->identity, centre.x, centre.y);
		static_cast<void>(sim.m_item_ids.self_test_seed(minted_row_id_floor));
		const auto carry = [&player](std::uint64_t row_id, int item_id, std::uint32_t quantity)
		{
			net::inventory_item row;
			row.id = row_id;
			row.item_id = static_cast<std::uint32_t>(item_id);
			row.quantity = quantity;
			row.location = location_inventory;
			player.inventory.push_back(row);
		};
		carry(gold_row_id, rig.items.gold_item_id(), static_cast<std::uint32_t>(gold_carried));
		carry(token_stack_a, token_id, tokens_in_a);
		static_cast<void>(
			sim.add_npc(self_test_creature(keeper_guid, found_field->identity.id, centre.x + 1, centre.y), 0.0));
		player.talk_npc_guid = keeper_guid;
		player.shop_id = static_cast<std::uint32_t>(vendor_shop_id);

		// THE GOLD FIX: tokens are currency, but never gold.
		check(sim.player_gold(player) == gold_carried && sim.player_currency(player, token_id) == tokens_in_a,
		      "currency prices: gold counts the gold item only - Enemy Kill Tokens are never counted as gold");

		const auto potions = [&]() { return sim.player_currency(player, potion_id); };
		const auto last_notice = [&](std::size_t mark)
		{
			std::optional<net::action_notice> last;
			for (const net::message& message : self_test_queued_messages(player, mark))
			{
				if (const std::optional<net::action_notice> notice = net::action_notice::deserialize(message))
				{
					last = notice;
				}
			}
			return last;
		};
		net::shop_buy_request buy;
		buy.npc_guid = keeper_guid;
		buy.item_id = static_cast<std::uint32_t>(potion_id);
		buy.quantity = 1;

		// A SHORTFALL: 20 tokens of 25 refuse with not_enough_currency naming the token, and nothing changes.
		std::size_t mark = player.conn.queued_bytes().size();
		sim.handle_shop_buy(player, buy);
		const std::optional<net::action_notice> short_notice = last_notice(mark);
		check(short_notice.has_value() &&
		          short_notice->code == static_cast<std::uint16_t>(net::notice_code::not_enough_currency) &&
		          short_notice->subject_item_id == static_cast<std::uint32_t>(token_id) &&
		          sim.player_gold(player) == gold_carried && sim.player_currency(player, token_id) == tokens_in_a &&
		          potions() == 0,
		      "currency prices: 20 of 25 tokens refuse with not_enough_currency naming the token, nothing spent");

		// MULTI-STACK, MIXED: 20 + 10 tokens pay 25 across both stacks, 25000 gold is paid, and the town gets 3%
		// of the gold part only.
		carry(token_stack_b, token_id, tokens_in_b);
		const std::int64_t treasury_before = sim.m_town_treasuries[game::faction::aresden].gold;
		const std::int64_t remainder_before = sim.m_town_treasuries[game::faction::aresden].tax_remainder;
		sim.handle_shop_buy(player, buy);
		check(potions() == 1 && sim.player_gold(player) == gold_carried - listing_gold &&
		          sim.player_currency(player, token_id) == tokens_in_a + tokens_in_b - listing_tokens &&
		          sim.m_town_treasuries[game::faction::aresden].gold ==
		              treasury_before + game::city_tax_of(listing_gold, rate),
		      "currency prices: 25000 gold + 25 tokens are taken across two token stacks, and only the gold part is "
		      "taxed");
		{
			// HB-0845: the database refuses that buy - the goods leave, the price and the town's cut come back
			std::optional<write_unit> refused_buy;
			for (write_unit& unit : rig.writer.self_test_outgoing_units())
			{
				if (unit.label == unit_shop_buy)
				{
					refused_buy = std::move(unit);
				}
			}
			const bool watched = refused_buy.has_value() && static_cast<bool>(refused_buy->on_refused);
			if (watched)
			{
				sim.undo_ledger_postings(refused_buy->ledger);
				refused_buy->on_refused();
			}
			check(watched && potions() == 0 && sim.player_gold(player) == gold_carried &&
			          sim.player_currency(player, token_id) == tokens_in_a + tokens_in_b &&
			          sim.m_town_treasuries[game::faction::aresden].gold == treasury_before &&
			          sim.m_town_treasuries[game::faction::aresden].tax_remainder == remainder_before,
			      "currency prices (HB-0845): a refused buy takes the potion back and returns the gold, both token "
			      "stacks and the town's cut, its carried remainder too");
			sim.handle_shop_buy(player, buy); // bought again, landing this time: the tests below start from it
			check(potions() == 1 && sim.player_gold(player) == gold_carried - listing_gold,
			      "currency prices (HB-0845): the same buy lands afterwards");
		}

		// HB-0531: TWO ROWS OF ONE CURRENCY are charged as their sum. 4 + 4 tokens each fit the 5 held, together
		// they do not: refused before anything moves, gold included.
		constexpr int split_token_part = 4;
		constexpr int split_gold = 1;
		constexpr int split_rows = 2; // the listing's two token rows
		shop_item split = ware;
		split.gold_price = split_gold;
		split.costs = {listing_cost{.currency_item_id = token_id, .amount = split_token_part},
		               listing_cost{.currency_item_id = token_id, .amount = split_token_part}};
		rig.shops.self_test_add_listing(vendor, {split});
		const std::int64_t gold_held = sim.player_gold(player);
		const std::int64_t tokens_held = sim.player_currency(player, token_id);
		const std::size_t rows_held = player.inventory.size();
		const std::int64_t potions_held = potions();
		mark = player.conn.queued_bytes().size();
		sim.handle_shop_buy(player, buy);
		const std::optional<net::action_notice> split_notice = last_notice(mark);
		check(tokens_held >= split_token_part && tokens_held < split_rows * split_token_part && split_notice.has_value() &&
		          split_notice->code == static_cast<std::uint16_t>(net::notice_code::not_enough_currency) &&
		          split_notice->subject_item_id == static_cast<std::uint32_t>(token_id) &&
		          sim.player_gold(player) == gold_held && sim.player_currency(player, token_id) == tokens_held &&
		          player.inventory.size() == rows_held && potions() == potions_held,
		      "currency prices: two token rows that each fit but together do not are refused; gold, tokens and bag "
		      "unchanged");
		const currency_charge summed = sim.listing_charge(split, 1);
		check(summed.size() == 2 && summed.at(token_id) == split_rows * split_token_part && summed.at(rig.items.gold_item_id()) == split_gold,
		      "currency prices: a listing's charge sums its rows per currency, gold included");

		// A MID-CHARGE SHORTFALL: gold that is held, then a currency that is not - all or nothing.
		write_unit charge_unit = atomic_unit(unit_shop_buy);
		const bool charged = sim.spend_charge(
			player, currency_charge{{rig.items.gold_item_id(), split_gold}, {token_id, tokens_held + 1}}, charge_unit);
		check(!charged && charge_unit.ops.empty() && sim.player_gold(player) == gold_held &&
		          sim.player_currency(player, token_id) == tokens_held && player.inventory.size() == rows_held,
		      "currency prices: a charge short in its second currency spends nothing, its first (gold) included");

		// AT LOAD: a listing naming one currency twice is dropped whole, never charged as a guess.
		const std::size_t repeated_dropped =
			rig.shops.self_test_prune(vendor_shop_id, {split.id}, std::unordered_set<int>{split.id});
		check(repeated_dropped == 1 && rig.shops.listing_of(vendor_shop_id, potion_id) == nullptr,
		      "currency prices: a listing with a repeated currency row is dropped at load");

		// BUY-ONLY: no sell, no repair and no buy-back at this vendor.
		buyback_pool_row pooled;
		pooled.id = 950601;
		pooled.item_id = potion_id;
		pooled.quantity = 1;
		pooled.sale_value = 1;
		player.buyback_pool.push_back(pooled);
		const net::inventory_item* bought = nullptr;
		for (const net::inventory_item& row : player.inventory)
		{
			if (row.item_id == static_cast<std::uint32_t>(potion_id))
			{
				bought = &row;
			}
		}
		const std::int64_t gold_before = sim.player_gold(player);
		net::shop_sell_request sell;
		sell.npc_guid = keeper_guid;
		sell.row_id = bought != nullptr ? bought->id : 0;
		sell.quantity = 1;
		mark = player.conn.queued_bytes().size();
		sim.handle_shop_sell(player, sell);
		const std::optional<net::action_notice> sell_notice = last_notice(mark);
		net::shop_buyback_request back;
		back.npc_guid = keeper_guid;
		back.buyback_id = static_cast<std::uint64_t>(pooled.id);
		sim.handle_shop_buyback(player, back);
		net::shop_repair_request repair;
		repair.npc_guid = keeper_guid;
		repair.repair_all = 1;
		sim.handle_shop_repair(player, repair);
		check(sell_notice.has_value() && sell_notice->code == static_cast<std::uint16_t>(net::notice_code::not_sellable) &&
		          potions() == 1 && player.buyback_pool.size() == 1 && sim.player_gold(player) == gold_before,
		      "currency prices: a buy-only vendor refuses a sale, a buy-back and a repair, nothing moved");

		// HB-0537: THE BUY-BACK CAP evicts the oldest (lowest sold_at, then lowest id), each removal in the unit.
		constexpr std::int64_t first_sale_at = 1000;
		constexpr std::int64_t later_sale_at = 2000;
		constexpr std::int64_t tie_low_id = 950700;
		constexpr std::int64_t tie_high_id = 950701;
		constexpr std::int64_t newest_id = 950702;
		const auto pooled_at = [](std::int64_t id, std::int64_t sold_at)
		{
			buyback_pool_row row;
			row.id = id;
			row.shop_id = vendor_shop_id;
			row.item_id = potion_id;
			row.quantity = 1;
			row.sale_value = 1;
			row.sold_at = sold_at;
			return row;
		};
		player.buyback_pool = {pooled_at(newest_id, later_sale_at), pooled_at(tie_high_id, first_sale_at),
		                       pooled_at(tie_low_id, first_sale_at)};
		write_unit evict_unit = atomic_unit(unit_shop_sell);
		constexpr std::size_t evict_cap = 2;
		const std::size_t evicted = sim.trim_buyback_pool(player, vendor_shop_id, evict_cap, evict_unit);
		check(evicted == 1 && player.buyback_pool.size() == 2 && evict_unit.ops.size() == 1 &&
		          std::ranges::none_of(player.buyback_pool, [](const buyback_pool_row& row) { return row.id == tie_low_id; }),
		      "buy-back cap: past the cap the oldest sale goes, the lower id first on a tie, its row removed in the unit");
		// A cap lowered live: the shop shows the newest within it, and the next trim keeps exactly those.
		sim.m_buyback_pool_max = 1;
		const std::vector<net::shop_sold_row> shown = sim.load_buyback_rows(player);
		write_unit lowered_unit = atomic_unit(unit_shop_buyback);
		const std::size_t lowered = sim.trim_buyback_pool(player, vendor_shop_id, 1, lowered_unit);
		check(shown.size() == 1 && lowered == 1 && player.buyback_pool.size() == 1 &&
		          player.buyback_pool[0].id == newest_id,
		      "buy-back cap: a lowered cap keeps the newest sale, shown and kept alike");

		// HB-0538: EVERY SHOP ITS OWN POOL - another shop's sale is neither shown, trimmed nor bought back here.
		constexpr int other_shop_id = vendor_shop_id + 1;
		constexpr std::int64_t other_sale_id = 950703;
		buyback_pool_row elsewhere = pooled_at(other_sale_id, first_sale_at);
		elsewhere.shop_id = other_shop_id;
		player.buyback_pool.push_back(elsewhere);
		const std::vector<net::shop_sold_row> here = sim.load_buyback_rows(player);
		write_unit shop_unit = atomic_unit(unit_shop_buyback);
		const std::size_t trimmed_here = sim.trim_buyback_pool(player, vendor_shop_id, 0, shop_unit);
		check(here.size() == 1 && here[0].buyback_id == static_cast<std::uint64_t>(newest_id) && trimmed_here == 1 &&
		          player.buyback_pool.size() == 1 && player.buyback_pool[0].id == other_sale_id,
		      "buy-back per shop: the open shop shows and trims only its own sales; another shop's stay");
		player.buyback_pool.clear();
		check(world_config{}.buyback_pool_max == world_config::default_buyback_pool_max &&
		          world_config::default_buyback_pool_max <= static_cast<int>(net::max_shop_sold),
		      "buy-back cap: the default is 12 and fits the wire's sold-row bound");
		return check.ok();
	}

	bool world_runtime::self_test_shop_purchase_quantity(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		// The seeded Long Bow and Arrow on Tom's smithy (world data 0014, 0015) and the potion at Marta's, by id and
		// checked by name.
		constexpr int long_bow_id = 6;
		constexpr int arrow_id = 7;
		constexpr int potion_id = 41;
		constexpr int smithy_shop_id = 2;
		constexpr int general_shop_id = 1;
		constexpr int field_half = 2;
		constexpr int arrow_stack = 1000;
		constexpr int potion_stack = 50;
		constexpr std::uint32_t over_one_stack = 1500;
		constexpr std::uint32_t many_bows = 5;
		constexpr int arrow_room = 10;           // 990 held
		constexpr int potion_room = 5;           // 45 held
		constexpr int potion_buyback_room = 10;  // 40 held
		constexpr int pooled_potions = 30;
		constexpr std::int64_t pooled_buyback_id = 9001;
		constexpr int arrow_half = 500;
		constexpr int arrow_pile = 800;
		constexpr std::uint32_t player_id = 76;
		constexpr std::int64_t player_character = 176;
		constexpr std::uint32_t keeper_guid = creature_guid_base + 76;
		constexpr std::uint64_t gold_row_id = 1101;
		constexpr std::int64_t gold_carried = 100'000;
		constexpr std::int64_t minted_row_id_floor = 6000;

		// THE RULE, pure: a stack's worth for a stacking item, one for anything else (unlimited counts as one).
		check(game::shop_purchase_max(arrow_stack) == arrow_stack && game::shop_purchase_max(1) == 1 &&
		          game::shop_purchase_max(0) == 1 && game::shop_purchase_max(-1) == 1,
		      "shop quantity: one purchase is at most one stack; a non-stacking or unlimited item buys one");

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		check(rig.loaded && found_field.has_value(), "shop quantity: the catalogs load and a map has clear ground");
		if (!rig.loaded || !found_field.has_value())
		{
			return check.ok();
		}
		const item_definition* bow = rig.items.definition_of(long_bow_id);
		const item_definition* arrow = rig.items.definition_of(arrow_id);
		const item_definition* potion = rig.items.definition_of(potion_id);
		const shop_definition* smithy = rig.shops.shop_of(smithy_shop_id);
		const shop_definition* general = rig.shops.shop_of(general_shop_id);
		const auto sells = [&rig](int shop_id, int item_id)
		{
			const std::vector<shop_item>& listing = rig.shops.items_of(shop_id);
			return std::any_of(listing.begin(), listing.end(),
			                   [item_id](const shop_item& ware) { return ware.item_id == item_id; });
		};
		const bool seeded = bow != nullptr && arrow != nullptr && potion != nullptr && bow->item_name == "short_bow" &&
		                    arrow->item_name == "arrows" && arrow->max_stack == arrow_stack && bow->max_stack == 1 &&
		                    potion->max_stack == potion_stack && smithy != nullptr && smithy->can_buy &&
		                    general != nullptr && general->can_buy && sells(smithy_shop_id, long_bow_id) &&
		                    sells(smithy_shop_id, arrow_id) && sells(general_shop_id, potion_id);
		check(seeded, "shop quantity: shop 2 sells short_bow (no stack) and arrows (stack 1000), shop 1 the potion "
		              "(stack 50), as seeded");
		if (!seeded)
		{
			return check.ok();
		}

		world_runtime& sim = *rig.sim;
		// HB-0521: a listing's gold is its currency-1 cost row
		const auto gold_of = [&rig](int shop_id, int item_id)
		{
			const shop_item* listing = rig.shops.listing_of(shop_id, item_id);
			return listing != nullptr ? listing->gold_price : 0;
		};
		const game::tile_coord centre = found_field->centre;
		sim.m_clients.reserve(1); // the session is held by reference below
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, found_field->identity, centre.x, centre.y);
		static_cast<void>(sim.m_item_ids.self_test_seed(minted_row_id_floor));
		net::inventory_item purse;
		purse.id = gold_row_id;
		purse.item_id = static_cast<std::uint32_t>(rig.items.gold_item_id());
		purse.quantity = static_cast<std::uint32_t>(gold_carried);
		purse.location = location_inventory;
		player.inventory.push_back(purse);
		npc keeper = self_test_creature(keeper_guid, found_field->identity.id, centre.x + 1, centre.y);
		static_cast<void>(sim.add_npc(std::move(keeper), 0.0));
		// The shop as handle_shop_open leaves it: talking to the keeper, shop 2 open.
		player.talk_npc_guid = keeper_guid;
		player.shop_id = static_cast<std::uint32_t>(smithy_shop_id);

		const auto held = [&player](int item_id)
		{
			std::int64_t total = 0;
			for (const net::inventory_item& row : player.inventory)
			{
				if (row.item_id == static_cast<std::uint32_t>(item_id) && row.location == location_inventory)
				{
					total += row.quantity;
				}
			}
			return total;
		};
		const auto buy = [&sim, &player](int item_id, std::uint32_t quantity)
		{
			net::shop_buy_request request;
			request.npc_guid = keeper_guid;
			request.item_id = static_cast<std::uint32_t>(item_id);
			request.quantity = quantity;
			sim.handle_shop_buy(player, request);
		};

		const auto rows_of = [&player](int item_id)
		{
			return std::ranges::count_if(player.inventory, [item_id](const net::inventory_item& row)
			{
				return row.item_id == static_cast<std::uint32_t>(item_id) && row.location == location_inventory;
			});
		};
		const auto stack_of = [&player](int item_id) -> net::inventory_item*
		{
			for (net::inventory_item& row : player.inventory)
			{
				if (row.item_id == static_cast<std::uint32_t>(item_id) && row.location == location_inventory)
				{
					return &row;
				}
			}
			return nullptr;
		};
		const auto drop_all = [&player](int item_id)
		{
			std::erase_if(player.inventory, [item_id](const net::inventory_item& row)
			              { return row.item_id == static_cast<std::uint32_t>(item_id); });
		};
		// Was an inventory_full notice queued from byte `mark` on?
		const auto told_full = [&player](std::size_t mark)
		{
			for (const net::message& sent : self_test_queued_messages(player, mark))
			{
				const std::optional<net::action_notice> notice = net::action_notice::deserialize(sent);
				if (notice.has_value() && notice->code == static_cast<std::uint16_t>(net::notice_code::inventory_full))
				{
					return true;
				}
			}
			return false;
		};
		const auto gold = [&held, &rig]() { return held(rig.items.gold_item_id()); };

		// 1. PAST A STACK is clamped, not refused: 1500 arrows into an empty bag buy one stack of 1000, charged 1000.
		buy(arrow_id, over_one_stack);
		check(held(arrow_id) == arrow_stack && rows_of(arrow_id) == 1 &&
		          gold() == gold_carried - arrow_stack * gold_of(smithy_shop_id, arrow_id),
		      "shop quantity: 1500 arrows are clamped to one stack of 1000, charged for 1000");
		// 2. A FULL STACK takes no more (HB-0376): refused with inventory_full, nothing charged.
		std::int64_t gold_before = gold();
		std::size_t mark = player.conn.queued_bytes().size();
		buy(arrow_id, 1);
		check(held(arrow_id) == arrow_stack && rows_of(arrow_id) == 1 && gold() == gold_before && told_full(mark),
		      "shop quantity: with 1000 arrows held a buy is refused with inventory_full and charges nothing");
		// 3. THE ROOM LEFT: 990 held, 1000 asked, 10 bought into the same stack and charged for 10.
		stack_of(arrow_id)->quantity = arrow_stack - arrow_room;
		gold_before = gold();
		buy(arrow_id, arrow_stack);
		check(held(arrow_id) == arrow_stack && rows_of(arrow_id) == 1 &&
		          gold() == gold_before - arrow_room * gold_of(smithy_shop_id, arrow_id),
		      "shop quantity: with 990 arrows held, 1000 asked buys only 10, into the one stack");
		// 4. NOTHING asked for buys one.
		drop_all(arrow_id);
		buy(arrow_id, 0);
		check(held(arrow_id) == 1 && rows_of(arrow_id) == 1, "shop quantity: a request for 0 arrows buys 1");
		// 5. A NON-STACKING ITEM buys one at a time, however many are asked for, and several may be carried.
		gold_before = gold();
		buy(long_bow_id, many_bows);
		check(held(long_bow_id) == 1 && gold() == gold_before - gold_of(smithy_shop_id, long_bow_id),
		      "shop quantity: 5 Long Bows asked for buy exactly 1, charged for 1");
		buy(long_bow_id, 1);
		check(rows_of(long_bow_id) == 2,
		      "shop quantity: a second Long Bow is a second row - only stacks are one per id");

		// 6. NOT ONLY ARROWS: 45 potions held at Marta's, 50 asked, 5 bought into the one stack.
		player.shop_id = static_cast<std::uint32_t>(general_shop_id);
		buy(potion_id, potion_room);
		stack_of(potion_id)->quantity = potion_stack - potion_room;
		gold_before = gold();
		buy(potion_id, potion_stack);
		check(held(potion_id) == potion_stack && rows_of(potion_id) == 1 &&
		          gold() == gold_before - potion_room * gold_of(general_shop_id, potion_id),
		      "shop quantity: with 45 potions held, 50 asked buys only 5, into the one stack");

		// 7. BUY-BACK IS A PURCHASE: a pooled 30 potions beside a 40 stack take 10, charged for that share; the
		// row keeps 20 and the rest of the sale; a full stack refuses; with the stack gone the rest comes back.
		const int pooled_sale_value = pooled_potions * potion->value;
		buyback_pool_row pooled;
		pooled.id = pooled_buyback_id;
		pooled.shop_id = general_shop_id; // sold here, so bought back here (HB-0538)
		pooled.item_id = potion_id;
		pooled.quantity = pooled_potions;
		pooled.sale_value = pooled_sale_value;
		player.buyback_pool.push_back(pooled);
		const auto buy_back = [&sim, &player]()
		{
			net::shop_buyback_request request;
			request.npc_guid = keeper_guid;
			request.buyback_id = static_cast<std::uint64_t>(pooled_buyback_id);
			sim.handle_shop_buyback(player, request);
		};
		stack_of(potion_id)->quantity = potion_stack - potion_buyback_room;
		const int share = pooled_sale_value * potion_buyback_room / pooled_potions;
		gold_before = gold();
		buy_back();
		check(held(potion_id) == potion_stack && rows_of(potion_id) == 1 && player.buyback_pool.size() == 1 &&
		          player.buyback_pool.front().quantity == pooled_potions - potion_buyback_room &&
		          player.buyback_pool.front().sale_value == pooled_sale_value - share &&
		          gold() == gold_before - share,
		      "shop quantity: a buy-back of 30 beside a 40 stack takes 10, charges exactly their share of the sale, "
		      "and the pool keeps 20");
		gold_before = gold();
		mark = player.conn.queued_bytes().size();
		buy_back();
		check(held(potion_id) == potion_stack && player.buyback_pool.size() == 1 && gold() == gold_before &&
		          told_full(mark),
		      "shop quantity: a buy-back beside a full stack is refused with inventory_full and charges nothing");
		drop_all(potion_id);
		buy_back();
		check(held(potion_id) == pooled_potions - potion_buyback_room && rows_of(potion_id) == 1 &&
		          player.buyback_pool.empty(),
		      "shop quantity: with no stack held the rest of the buy-back comes in and the pool row goes");

		// 8. PICKUP FOLLOWS THE SAME RULE: 500 held and 800 on the ground take 500 and leave 300; 1000 held take
		// nothing, with inventory_full, and the pile stays whole.
		drop_all(arrow_id);
		player.shop_id = static_cast<std::uint32_t>(smithy_shop_id);
		buy(arrow_id, arrow_half);
		write_unit placed = atomic_unit(unit_drop);
		const std::uint32_t pile = sim.spawn_ground_item(player.map_id, centre.x, centre.y, *arrow, arrow_pile,
		                                                 std::nullopt, std::nullopt, placed);
		const auto on_ground = [&sim, pile]()
		{
			for (const ground_item& item : sim.m_ground_items)
			{
				if (item.instance_id == pile)
				{
					return item.quantity;
				}
			}
			return 0;
		};
		std::string detail;
		const bool picked = sim.take_top_ground_item(player, player.map_id, centre.x, centre.y, true, detail);
		check(pile != 0 && picked && held(arrow_id) == arrow_stack && rows_of(arrow_id) == 1 &&
		          on_ground() == arrow_pile - arrow_half,
		      "shop quantity: 500 arrows held and 800 on the ground pick up 500 and leave 300");
		mark = player.conn.queued_bytes().size();
		const bool refused = !sim.take_top_ground_item(player, player.map_id, centre.x, centre.y, true, detail);
		check(refused && held(arrow_id) == arrow_stack && rows_of(arrow_id) == 1 &&
		          on_ground() == arrow_pile - arrow_half && told_full(mark),
		      "shop quantity: with 1000 arrows held a pickup is refused with inventory_full and the pile stays whole");

		// 9. A SALE NEAR THE PURSE CAP: a credit that would not fit the one gold stack is refused before anything
		// changes, with inventory_full; one that fits exactly is paid in full.
		net::inventory_item* purse_stack = stack_of(rig.items.gold_item_id());
		const net::inventory_item* bow_row = stack_of(long_bow_id);
		const std::uint64_t bow_row_id = bow_row != nullptr ? bow_row->id : 0;
		const std::size_t pool_before = player.buyback_pool.size();
		const auto sell_bow = [&sim, &player, bow_row_id]()
		{
			net::shop_sell_request request;
			request.npc_guid = keeper_guid;
			request.row_id = bow_row_id;
			request.quantity = 1;
			sim.handle_shop_sell(player, request);
		};
		// HB-0596: the paid unit comes from the live offer (the shop's buy_rate, wear, traveler, tax), never the raw value
		const shop_definition* bow_shop = rig.shops.shop_of(smithy_shop_id);
		const int bow_paid = bow_row != nullptr && bow_shop != nullptr
			? static_cast<int>(sim.sale_offer(player, *bow_row, *bow, *bow_shop).unit)
			: 0;
		const int purse_room_short = bow_paid - 1; // one gold short of one Long Bow's sale
		const bool sale_ready = purse_stack != nullptr && bow_row != nullptr && bow_paid > 0;
		check(sale_ready, "shop quantity: a gold stack and a sellable Long Bow are held for the sale");
		if (!sale_ready)
		{
			return check.ok();
		}
		purse_stack->quantity = static_cast<std::uint32_t>(unlimited_stack_cap - purse_room_short);
		const std::int64_t bows_before = rows_of(long_bow_id);
		mark = player.conn.queued_bytes().size();
		sell_bow();
		check(rows_of(long_bow_id) == bows_before && gold() == unlimited_stack_cap - purse_room_short &&
		          player.buyback_pool.size() == pool_before && told_full(mark),
		      "shop quantity: a sale whose gold would pass the purse cap is refused with inventory_full, nothing "
		      "moved");
		stack_of(rig.items.gold_item_id())->quantity =
			static_cast<std::uint32_t>(unlimited_stack_cap - bow_paid); // HB-0516: paid after tax
		sell_bow();
		check(rows_of(long_bow_id) == bows_before - 1 && gold() == unlimited_stack_cap,
		      "shop quantity: a sale that fills the purse exactly is paid in full");

		// 10. A BIND SURVIVES A SALE (HB-0502): a bound bow sold and bought back comes back bound.
		constexpr std::uint32_t purse_half = static_cast<std::uint32_t>(unlimited_stack_cap / 2);
		stack_of(rig.items.gold_item_id())->quantity = purse_half;
		net::inventory_item* bound_bow = stack_of(long_bow_id);
		check(bound_bow != nullptr, "shop quantity: a second Long Bow is held for the bound sale");
		if (bound_bow == nullptr)
		{
			return check.ok();
		}
		bound_bow->is_soulbound = 1;
		net::shop_sell_request bound_sale;
		bound_sale.npc_guid = keeper_guid;
		bound_sale.row_id = bound_bow->id;
		bound_sale.quantity = 1;
		sim.handle_shop_sell(player, bound_sale);
		const auto bound_row = std::ranges::find_if(player.buyback_pool, [](const buyback_pool_row& row)
		                                            { return row.item_id == long_bow_id && row.is_soulbound; });
		const bool pooled_bound = bound_row != player.buyback_pool.end();
		if (pooled_bound)
		{
			net::shop_buyback_request bound_back;
			bound_back.npc_guid = keeper_guid;
			bound_back.buyback_id = static_cast<std::uint64_t>(bound_row->id);
			sim.handle_shop_buyback(player, bound_back);
		}
		const net::inventory_item* returned_bow = stack_of(long_bow_id);
		check(pooled_bound && returned_bow != nullptr && returned_bow->is_soulbound == 1 &&
		          !item_may_leave(*bow, *returned_bow),
		      "shop quantity: a bound item sold keeps is_soulbound in the pool and comes back bound on buy-back");
		// Never unset: an unbound share topping up a bound stack leaves the stack bound.
		player.shop_id = static_cast<std::uint32_t>(general_shop_id);
		buy(potion_id, 1);
		net::inventory_item* bound_stack = stack_of(potion_id);
		if (bound_stack != nullptr)
		{
			bound_stack->is_soulbound = 1;
			bound_stack->quantity = 1;
		}
		buy(potion_id, 1);
		const net::inventory_item* topped = stack_of(potion_id);
		check(bound_stack != nullptr && topped != nullptr && topped->quantity > 1 && topped->is_soulbound == 1,
		      "shop quantity: an unbound share merged into a bound stack never clears is_soulbound");
		return check.ok();
	}

	bool world_runtime::self_test_sale_rules(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;
		constexpr int field_half = 2;
		constexpr int item_value = 1000;
		constexpr int half_rate = 500;
		constexpr int rate = 3;
		constexpr int sell_shop_id = 9521;
		constexpr int priced_listing = 95211;
		constexpr int unpriced_listing = 95212;
		constexpr int keepsake_id = 9521;
		constexpr int trinket_id = 9522;
		constexpr int keepsake_durability = 10;
		constexpr std::uint32_t player_id = 521;
		constexpr std::int64_t player_character = 5211;
		constexpr std::uint32_t keeper_guid = creature_guid_base + 5211;
		constexpr std::uint64_t gold_row_id = 52101;
		constexpr std::uint64_t keepsake_row_id = 52102;
		constexpr std::uint64_t trinket_row_id = 52103;
		constexpr std::int64_t gold_carried = 10'000;
		constexpr std::int64_t minted_row_id_floor = 6300;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		check(rig.loaded && found_field.has_value(), "sale rules: the catalogs load and a map has clear ground");
		if (!rig.loaded || !found_field.has_value())
		{
			return check.ok();
		}
		// A keepsake no shop buys but a smith repairs, and a trinket worth 1000.
		item_definition keepsake;
		keepsake.id = keepsake_id;
		keepsake.item_name = "self_test_keepsake";
		keepsake.item_type = static_cast<int>(game::item_type::armor);
		keepsake.equip_position = static_cast<int>(game::equip_position::body);
		keepsake.is_equippable = true;
		keepsake.value = item_value;
		keepsake.is_sellable = false;
		keepsake.max_durability = keepsake_durability;
		rig.items.self_test_define(keepsake);
		item_definition trinket;
		trinket.id = trinket_id;
		trinket.item_name = "self_test_trinket";
		trinket.item_type = static_cast<int>(game::item_type::consumable);
		trinket.value = item_value;
		rig.items.self_test_define(trinket);

		// A half-rate shop that buys and repairs, with one priced and one unpriced listing.
		shop_definition shop;
		shop.id = sell_shop_id;
		shop.internal_name = "self_test_half_rate";
		shop.can_sell = true;
		shop.can_repair = true;
		shop.buy_rate_per_mille = half_rate;
		shop_item priced;
		priced.id = priced_listing;
		priced.shop_id = sell_shop_id;
		priced.item_id = trinket_id;
		priced.gold_price = item_value;
		shop_item unpriced = priced;
		unpriced.id = unpriced_listing;
		unpriced.gold_price = 0;
		rig.shops.self_test_add_listing(shop, {priced, unpriced});
		const std::size_t dropped = rig.shops.self_test_prune(sell_shop_id, {priced_listing});
		check(dropped == 1 && rig.shops.items_of(sell_shop_id).size() == 1 &&
		          rig.shops.listing_of(sell_shop_id, trinket_id) != nullptr &&
		          rig.shops.listing_of(sell_shop_id, trinket_id)->id == priced_listing,
		      "sale rules: a listing with no cost row is dropped, never sold free; the priced one stays");

		world_runtime& sim = *rig.sim;
		sim.m_city_tax_percent = rate;
		const shop_definition* held_shop = rig.shops.shop_of(sell_shop_id);
		const auto pre_tax = [&sim](const item_definition& def, const shop_definition& at)
		{
			return static_cast<int>(game::shop_sale_unit_offer(def.value, at.buy_rate_per_mille, 0, 0, false,
			                                                   sim.m_city_tax_percent).pre_tax);
		};
		const int half_value = pre_tax(trinket, *held_shop);
		shop_definition full_rate = *held_shop;
		full_rate.buy_rate_per_mille = static_cast<std::int32_t>(game::shop_per_mille_unit);
		const int full_value = pre_tax(trinket, full_rate);
		const std::int64_t half_paid = half_value - game::city_tax_of(half_value, rate);
		check(half_value == item_value * half_rate / game::shop_per_mille_unit && full_value == item_value &&
		          full_value - game::city_tax_of(full_value, rate) == sim.taxed_copy_value(trinket, game::no_affix),
		      "sale rules: a 500 buy rate values a unit at half; 1000 pays the cached after-tax value");

		const game::tile_coord centre = found_field->centre;
		sim.m_clients.reserve(1);
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, found_field->identity, centre.x, centre.y);
		static_cast<void>(sim.m_item_ids.self_test_seed(minted_row_id_floor));
		const auto carry = [&sim, &player](std::uint64_t row_id, int item_id, std::uint32_t quantity, std::uint16_t wear)
		{
			net::inventory_item row;
			row.id = row_id;
			row.item_id = static_cast<std::uint32_t>(item_id);
			row.quantity = quantity;
			row.current_durability = wear;
			row.max_durability = static_cast<std::uint16_t>(keepsake_durability);
			row.location = location_inventory;
			player.inventory.push_back(row);
			sim.self_test_link_whole(player);
		};
		carry(gold_row_id, rig.items.gold_item_id(), static_cast<std::uint32_t>(gold_carried), 0);
		carry(keepsake_row_id, keepsake_id, 1, 0);
		carry(trinket_row_id, trinket_id, 1, 0);
		static_cast<void>(
			sim.add_npc(self_test_creature(keeper_guid, found_field->identity.id, centre.x + 1, centre.y), 0.0));
		player.talk_npc_guid = keeper_guid;
		player.shop_id = static_cast<std::uint32_t>(sell_shop_id);
		player.entity.set_faction(game::faction::aresden); // a citizen: no traveler halving (HB-0588)

		// The half-rate sale pays half the value, less the tax on the trade.
		std::int64_t gold_before = sim.player_gold(player);
		net::shop_sell_request sell;
		sell.npc_guid = keeper_guid;
		sell.row_id = trinket_row_id;
		sell.quantity = 1;
		sim.handle_shop_sell(player, sell);
		check(sim.player_gold(player) == gold_before + half_paid,
		      "sale rules: a sale at the half-rate shop pays floor(value x 500 / 1000) less the city tax");

		// The keepsake: refused at sale, yet repaired, priced on its value.
		gold_before = sim.player_gold(player);
		sell.row_id = keepsake_row_id;
		const std::size_t mark = player.conn.queued_bytes().size();
		sim.handle_shop_sell(player, sell);
		bool refused = false;
		for (const net::message& message : self_test_queued_messages(player, mark))
		{
			const std::optional<net::action_notice> notice = net::action_notice::deserialize(message);
			refused = refused || (notice.has_value() &&
			                      notice->code == static_cast<std::uint16_t>(net::notice_code::not_sellable));
		}
		const auto keepsake_row = sim.find_inventory_item(player, keepsake_row_id);
		const bool still_held = keepsake_row != player.inventory.end();
		const int quote = game::shop_repair_cost(0, keepsake_durability, sim.taxed_copy_value(keepsake, game::no_affix),
		                                         sim.m_shop_rates);
		net::shop_repair_request repair;
		repair.npc_guid = keeper_guid;
		repair.row_id = keepsake_row_id;
		sim.handle_shop_repair(player, repair);
		const auto repaired = sim.find_inventory_item(player, keepsake_row_id);
		check(refused && still_held && quote > 0 && repaired != player.inventory.end() &&
		          repaired->current_durability == keepsake_durability && sim.player_gold(player) == gold_before - quote,
		      "sale rules: an unsellable item is refused with not_sellable, yet repairs at the quote priced on its value");

		// HB-0564: A STACK SALE pays exactly the shown after-tax unit price x quantity; the town takes the rest of
		// the trade total, its carry untouched. 50 beads at 34: 33 shown each, 1650 paid, the town takes 50 of the 1700
		// (taxing the total once would have paid 1649, one gold off what the client showed).
		constexpr int bead_id = 9523;
		constexpr int bead_value = 34;
		constexpr int bead_stack = 100;
		constexpr std::uint32_t beads_sold = 50;
		constexpr std::uint64_t bead_row_id = 52104;
		item_definition bead;
		bead.id = bead_id;
		bead.item_name = "self_test_bead";
		bead.item_type = static_cast<int>(game::item_type::consumable);
		bead.value = bead_value;
		bead.max_stack = bead_stack;
		rig.items.self_test_define(bead);
		rig.shops.self_test_add_listing(full_rate, {});
		player.shop_id = static_cast<std::uint32_t>(full_rate.id);
		sim.m_aresden_home_map_id = found_field->identity.id;
		carry(bead_row_id, bead_id, beads_sold, 0);
		town_treasury& treasury = sim.m_town_treasuries[game::faction::aresden];
		const std::int64_t treasury_before = treasury.gold;
		const std::int64_t carry_before = treasury.tax_remainder;
		gold_before = sim.player_gold(player);
		sell.row_id = bead_row_id;
		sell.quantity = beads_sold;
		sim.handle_shop_sell(player, sell);
		const std::int64_t shown_each = game::after_city_tax(bead_value, rate);
		const std::int64_t stack_paid = shown_each * beads_sold;
		const std::int64_t stack_total = static_cast<std::int64_t>(bead_value) * beads_sold;
		check(sim.player_gold(player) == gold_before + stack_paid &&
		          treasury.gold == treasury_before + (stack_total - stack_paid) && treasury.tax_remainder == carry_before &&
		          !player.buyback_pool.empty() && player.buyback_pool.back().sale_value == stack_paid,
		      "sale rules: a stack sale pays the shown unit price x quantity, the town takes the rest, the carry stays");

		// THE BUY-BACK costs exactly what the seller received, and sends the town nothing.
		const std::int64_t treasury_at_sale = treasury.gold;
		gold_before = sim.player_gold(player);
		net::shop_buyback_request back;
		back.npc_guid = keeper_guid;
		back.buyback_id = static_cast<std::uint64_t>(player.buyback_pool.back().id);
		sim.handle_shop_buyback(player, back);
		check(sim.player_gold(player) == gold_before - stack_paid && treasury.gold == treasury_at_sale &&
		          treasury.tax_remainder == carry_before && sim.player_currency(player, bead_id) == static_cast<std::int64_t>(beads_sold),
		      "sale rules: a buy-back charges exactly the sale value, no markup, and credits no treasury");

		// HB-0588 WEAR: gear sells at value x rate x remaining/max (1999 Game.cpp:31262-31283); a broken piece has no sale.
		constexpr int blade_id = 9529;
		constexpr int blade_value = 400;
		constexpr int blade_durability = 100;
		constexpr int blade_worn = 25;
		constexpr std::uint64_t worn_blade_row_id = 52107;
		constexpr std::uint64_t broken_blade_row_id = 52108;
		item_definition blade;
		blade.id = blade_id;
		blade.item_name = "self_test_blade";
		blade.item_type = static_cast<int>(game::item_type::weapon);
		blade.value = blade_value;
		blade.max_durability = blade_durability;
		rig.items.self_test_define(blade);
		const auto carry_blade = [&sim, &player](std::uint64_t row_id, int wear)
		{
			net::inventory_item row;
			row.id = row_id;
			row.item_id = static_cast<std::uint32_t>(blade_id);
			row.quantity = 1;
			row.current_durability = static_cast<std::uint16_t>(wear);
			row.max_durability = static_cast<std::uint16_t>(blade_durability);
			row.location = location_inventory;
			player.inventory.push_back(row);
			sim.self_test_link_whole(player);
		};
		carry_blade(worn_blade_row_id, blade_worn);
		carry_blade(broken_blade_row_id, 0);
		const int worn_paid = game::after_city_tax(blade_value * blade_worn / blade_durability, rate);

		// The push: every bag item gets a row; the worn blade's offer is the wear price, the broken one is unsellable.
		const std::size_t offers_mark = player.conn.queued_bytes().size();
		sim.send_shop_sell_offers(player);
		std::optional<net::shop_sell_offers> pushed;
		for (const net::message& message : self_test_queued_messages(player, offers_mark))
		{
			if (std::optional<net::shop_sell_offers> read = net::shop_sell_offers::deserialize(message); read.has_value())
			{
				pushed = std::move(read);
			}
		}
		const auto offer_of = [&pushed](std::uint64_t row_id) -> const net::shop_sell_offer_row*
		{
			if (!pushed.has_value())
			{
				return nullptr;
			}
			const auto row = std::ranges::find(pushed->offers, row_id, &net::shop_sell_offer_row::row_id);
			return row == pushed->offers.end() ? nullptr : &*row;
		};
		const net::shop_sell_offer_row* worn_row = offer_of(worn_blade_row_id);
		const net::shop_sell_offer_row* broken_row = offer_of(broken_blade_row_id);
		const net::shop_sell_offer_row* gold_row = offer_of(gold_row_id);
		check(pushed.has_value() && pushed->npc_guid == keeper_guid && worn_row != nullptr && worn_row->sellable == 1 &&
		          worn_row->unit_offer == worn_paid && broken_row != nullptr && broken_row->sellable == 0 &&
		          broken_row->unit_offer == 0 && gold_row != nullptr && gold_row->sellable == 0,
		      "sale rules: shop_sell_offers lists every bag item; gear is priced by wear, broken gear and gold never sell");

		// The sale pays exactly the pushed offer.
		gold_before = sim.player_gold(player);
		sell.row_id = worn_blade_row_id;
		sell.quantity = 1;
		sim.handle_shop_sell(player, sell);
		check(worn_row != nullptr && sim.player_gold(player) == gold_before + worn_row->unit_offer &&
		          sim.find_inventory_item(player, worn_blade_row_id) == player.inventory.end(),
		      "sale rules: a worn blade sells for value x remaining/max less the tax - the offer that was pushed");

		// A 0-durability piece is refused with not_sellable and stays in the bag (1999: broken gear cannot be sold).
		gold_before = sim.player_gold(player);
		sell.row_id = broken_blade_row_id;
		const std::size_t broken_mark = player.conn.queued_bytes().size();
		sim.handle_shop_sell(player, sell);
		bool broken_refused = false;
		for (const net::message& message : self_test_queued_messages(player, broken_mark))
		{
			const std::optional<net::action_notice> notice = net::action_notice::deserialize(message);
			broken_refused = broken_refused || (notice.has_value() &&
			                                    notice->code == static_cast<std::uint16_t>(net::notice_code::not_sellable));
		}
		check(broken_refused && sim.player_gold(player) == gold_before &&
		          sim.find_inventory_item(player, broken_blade_row_id) != player.inventory.end(),
		      "sale rules: a 0-durability blade is refused with not_sellable and keeps its place in the bag");

		// TRAVELER: goods halve once more (1999 Game.cpp:31089), gear does not.
		const auto broken = sim.find_inventory_item(player, broken_blade_row_id);
		net::inventory_item fresh_blade = *broken;
		fresh_blade.current_durability = static_cast<std::uint16_t>(blade_durability);
		net::inventory_item one_bead;
		one_bead.item_id = static_cast<std::uint32_t>(bead_id);
		one_bead.quantity = 1;
		const int citizen_bead = sim.sale_offer(player, one_bead, bead, full_rate).unit;
		const int citizen_blade = sim.sale_offer(player, fresh_blade, blade, full_rate).unit;
		player.entity.set_faction(game::faction::traveler);
		const int traveler_bead = sim.sale_offer(player, one_bead, bead, full_rate).unit;
		const int traveler_blade = sim.sale_offer(player, fresh_blade, blade, full_rate).unit;
		check(citizen_bead == game::after_city_tax(bead_value, rate) &&
		          traveler_bead == game::after_city_tax(bead_value / 2, rate) &&
		          citizen_blade == game::after_city_tax(blade_value, rate) && traveler_blade == citizen_blade,
		      "sale rules: a traveler's goods sell at half again, its gear at the same wear price as a citizen's");

		// The 1999 encoding: buy_rate 500 is price/2 for goods and 0.5 x wear for gear.
		check(game::shop_sale_unit_offer(blade_value, half_rate, blade_worn, blade_durability, false, 0).unit ==
		              blade_value / 2 * blade_worn / blade_durability &&
		          game::shop_sale_unit_offer(bead_value, half_rate, 0, 0, false, 0).unit == bead_value / 2 &&
		          !game::shop_sale_unit_offer(blade_value, half_rate, 0, blade_durability, false, 0).sellable,
		      "sale rules: a 500 rate is 1999's half; gear at 0 durability is never sellable");

		// The agreed wire (HB-0588): id 0x0206, 8-byte header, 13 bytes a row, a count over the cap refused.
		net::shop_sell_offers wire;
		wire.npc_guid = keeper_guid;
		wire.offers.push_back({.row_id = worn_blade_row_id, .unit_offer = worn_paid, .sellable = 1});
		const net::message framed = wire.serialize();
		const std::optional<net::shop_sell_offers> back_again = net::shop_sell_offers::deserialize(framed);
		check(static_cast<std::uint16_t>(net::message_id::shop_sell_offers) == 0x0206 && back_again.has_value() &&
		          back_again->npc_guid == wire.npc_guid && back_again->offers == wire.offers &&
		          framed.payload.size() == net::shop_sell_offers_header_size + net::shop_sell_offer_wire_size,
		      "sale rules: shop_sell_offers is 0x0206, an 8-byte header and 13 bytes a row, and round-trips");
		return check.ok();
	}
	bool world_runtime::self_test_faction_shops(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;
		constexpr int field_half = 2;
		constexpr int knight_shop_id = 9527;
		constexpr int hero_item_id = 9527;
		constexpr int hero_gold = 100;
		constexpr std::uint32_t player_id = 527;
		constexpr std::int64_t player_character = 5271;
		constexpr std::uint32_t keeper_guid = creature_guid_base + 5271;
		constexpr std::uint64_t gold_row_id = 52701;
		constexpr std::int64_t gold_carried = 1'000;
		constexpr std::int64_t minted_row_id_floor = 6400;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "faction shops: the catalogs load and a map has clear ground");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		item_definition hero;
		hero.id = hero_item_id;
		hero.item_name = "self_test_hero_item";
		hero.item_type = static_cast<int>(game::item_type::consumable);
		hero.faction_restriction = static_cast<int>(game::faction::aresden);
		rig.items.self_test_define(hero);
		shop_definition knight;
		knight.id = knight_shop_id;
		knight.internal_name = "self_test_knight";
		knight.can_sell = false;
		knight.faction_restriction = static_cast<int>(game::faction::aresden);
		shop_item ware;
		ware.id = knight_shop_id;
		ware.shop_id = knight_shop_id;
		ware.item_id = hero_item_id;
		ware.gold_price = hero_gold;
		rig.shops.self_test_add_listing(knight, {ware});

		world_runtime& sim = *rig.sim;
		const game::tile_coord centre = field->centre;
		sim.m_clients.reserve(1);
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, field->identity, centre.x, centre.y);
		static_cast<void>(sim.m_item_ids.self_test_seed(minted_row_id_floor));
		const shop_definition* held = rig.shops.shop_of(knight_shop_id);
		const auto opens_as = [&](game::faction faction, bool gm)
		{
			player.entity.set_faction(faction);
			player.gm_mode = gm;
			return shop_serves(player, *held) && sim.shop_serves_item(player, hero);
		};
		const bool traveler = opens_as(game::faction::traveler, false);
		const bool elvine = opens_as(game::faction::elvine, false);
		const bool aresden = opens_as(game::faction::aresden, false);
		const bool gm_traveler = opens_as(game::faction::traveler, true);
		shop_definition open_shop = *held;
		open_shop.faction_restriction = 0;
		player.gm_mode = false;
		check(!traveler && !elvine && aresden && gm_traveler && shop_serves(player, open_shop),
		      "faction shops: the Aresden shop refuses a traveler and an Elvine citizen, opens for Aresden and for a GM "
		      "traveler; an unrestricted shop opens for anyone");

		// GM mode BUYS the Aresden ware as a traveler; without it the same buy is refused as the wrong faction.
		net::inventory_item purse;
		purse.id = gold_row_id;
		purse.item_id = static_cast<std::uint32_t>(rig.items.gold_item_id());
		purse.quantity = static_cast<std::uint32_t>(gold_carried);
		purse.location = location_inventory;
		player.inventory.push_back(purse);
		static_cast<void>(
			sim.add_npc(self_test_creature(keeper_guid, field->identity.id, centre.x + 1, centre.y), 0.0));
		player.talk_npc_guid = keeper_guid;
		player.shop_id = static_cast<std::uint32_t>(knight_shop_id);
		net::shop_buy_request buy;
		buy.npc_guid = keeper_guid;
		buy.item_id = static_cast<std::uint32_t>(hero_item_id);
		buy.quantity = 1;
		player.entity.set_faction(game::faction::traveler);
		sim.handle_shop_buy(player, buy);
		const std::int64_t refused_held = sim.player_currency(player, hero_item_id);
		player.gm_mode = true;
		sim.handle_shop_buy(player, buy);
		player.gm_mode = false;
		check(refused_held == 0 && sim.player_currency(player, hero_item_id) == 1 &&
		          sim.player_gold(player) == gold_carried - hero_gold,
		      "faction shops: a traveler cannot buy the Aresden ware, the same traveler in GM mode can");

		// A request after the open meets the same gate: buy-back and sell now refuse a traveler too (HB-0532).
		player.entity.set_faction(game::faction::traveler);
		const bool gate_refuses = sim.validate_shop_action(player, keeper_guid) == nullptr;
		player.entity.set_faction(game::faction::aresden);
		const bool gate_admits = sim.validate_shop_action(player, keeper_guid) != nullptr;
		check(gate_refuses && gate_admits,
		      "faction shops: a non-open shop request is refused for a traveler and admitted for an Aresden citizen");
		return check.ok();
	}

	bool world_runtime::self_test_city_tax_carry(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;
		constexpr int rate = 3;
		constexpr std::int64_t small_sale = 15;
		constexpr int small_sales = 100;
		constexpr std::int64_t small_sales_gold = 45; // 3% of 1500
		constexpr std::int64_t stack_total = 1000;    // 1000 x 1g in one trade
		constexpr std::int64_t stack_gold = 30;
		constexpr std::int64_t one_sale_carry = 45;   // 3% of 15 = 0.45 gold

		self_test_rig rig(world, maps);
		check(rig.loaded, "city tax carry: the catalogs load");
		if (!rig.loaded)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		sim.m_city_tax_percent = rate;
		const std::optional<game::faction> aresden = game::faction::aresden;
		const std::optional<game::faction> elvine = game::faction::elvine;
		write_unit unit;
		for (int sale = 0; sale < small_sales; ++sale)
		{
			sim.credit_city_tax(aresden, small_sale, unit);
		}
		sim.credit_city_tax(elvine, stack_total, unit);
		check(sim.m_town_treasuries[game::faction::aresden].gold == small_sales_gold &&
		          sim.m_town_treasuries[game::faction::aresden].tax_remainder == 0 &&
		          sim.m_town_treasuries[game::faction::elvine].gold == stack_gold &&
		          game::city_tax_of(small_sale, rate) == 0,
		      "city tax carry: 3% of 15 credited 100 times is 45 gold though each is charged 0; 1000 x 1g is 30");

		// A REMAINDER SURVIVES A RELOAD: one 15 sale leaves 45/100, the stored row reads back, and the next sale
		// completes a gold (0.45 + 0.45 + 0.45 = 1.35).
		sim.m_town_treasuries.clear();
		write_unit sale;
		sim.credit_city_tax(aresden, small_sale, sale);
		const bool written = !sale.ops.empty() && sale.ops.back().row.size() == town_treasury_shape().columns.size();
		hb::shared::db::row_set stored(town_treasury_shape().columns);
		if (written)
		{
			stored.append(sale.ops.back().row);
		}
		sim.m_town_treasuries.clear();
		sim.resume_town_treasuries(stored);
		const std::int64_t resumed_carry = sim.m_town_treasuries[game::faction::aresden].tax_remainder;
		write_unit next;
		sim.credit_city_tax(aresden, small_sale, next);
		sim.credit_city_tax(aresden, small_sale, next);
		check(written && resumed_carry == one_sale_carry && sim.m_town_treasuries[game::faction::aresden].gold == 1 &&
		          sim.m_town_treasuries[game::faction::aresden].tax_remainder == 35,
		      "city tax carry: the stored row carries tax_remainder, a reload resumes it, and the carry completes a gold");
		return check.ok();
	}

	bool world_runtime::self_test_city_tax(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr int rate = 3;
		constexpr std::int64_t large = 1000;
		constexpr std::int64_t small = 50;
		constexpr std::int64_t large_tax = 30;
		constexpr std::int64_t small_tax = 1;
		// THE MATH, pure: rounded down both ways, and nothing at 0%.
		check(game::city_tax_of(large, rate) == large_tax &&
		          game::after_city_tax(static_cast<int>(large), rate) == large - large_tax &&
		          game::city_tax_of(small, rate) == small_tax &&
		          game::after_city_tax(static_cast<int>(small), rate) == small - small_tax &&
		          game::city_tax_of(large, 0) == 0 && game::after_city_tax(1, rate) == 1,
		      "city tax: at 3% 1000 -> 30 tax / 970 paid and 50 -> 1 / 49, rounded down; 0% takes nothing");
		constexpr std::int64_t stack_units = 1000;
		constexpr std::int64_t one_gold = 1;
		const std::int64_t stack_total = stack_units * one_gold;
		check(game::city_tax_of(stack_total, rate) == 30 && stack_total - game::city_tax_of(stack_total, rate) == 970 &&
		          stack_units * game::city_tax_of(one_gold, rate) == 0,
		      "city tax: a 1000 x 1g stack is taxed 30 on its total and pays 970 - never 1 per unit");

		constexpr int long_bow_id = 6;
		constexpr int potion_id = 41;
		constexpr int smithy_shop_id = 2;
		constexpr int general_shop_id = 1;
		constexpr int field_half = 2;
		constexpr std::uint32_t potions_bought = 10;
		constexpr std::uint32_t player_id = 77;
		constexpr std::int64_t player_character = 177;
		constexpr std::uint32_t keeper_guid = creature_guid_base + 77;
		constexpr std::uint64_t gold_row_id = 1102;
		constexpr std::int64_t gold_carried = 100'000;
		constexpr std::int64_t minted_row_id_floor = 6100;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		const item_definition* bow = rig.loaded ? rig.items.definition_of(long_bow_id) : nullptr;
		const item_definition* potion = rig.loaded ? rig.items.definition_of(potion_id) : nullptr;
		const bool ready = found_field.has_value() && bow != nullptr && potion != nullptr && potion->value > 0 &&
		                   bow->value > 0 && bow->max_durability > 1;
		check(ready, "city tax: the catalogs load, a clear field, and the seeded bow and potion sell");
		if (!ready)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		sim.m_city_tax_percent = rate;
		// The field stands in for Aresden, so its shops are the town's.
		sim.m_aresden_home_map_id = found_field->identity.id;
		const game::tile_coord centre = found_field->centre;
		sim.m_clients.reserve(1);
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, found_field->identity, centre.x, centre.y);
		static_cast<void>(sim.m_item_ids.self_test_seed(minted_row_id_floor));
		net::inventory_item purse;
		purse.id = gold_row_id;
		purse.item_id = static_cast<std::uint32_t>(rig.items.gold_item_id());
		purse.quantity = static_cast<std::uint32_t>(gold_carried);
		purse.location = location_inventory;
		player.inventory.push_back(purse);
		static_cast<void>(
			sim.add_npc(self_test_creature(keeper_guid, found_field->identity.id, centre.x + 1, centre.y), 0.0));
		player.talk_npc_guid = keeper_guid;
		player.shop_id = static_cast<std::uint32_t>(general_shop_id);
		player.entity.set_faction(hb::shared::game::faction::aresden); // a citizen: no traveler halving (HB-0588)

		const auto gold = [&player, &rig]()
		{
			std::int64_t total = 0;
			for (const net::inventory_item& row : player.inventory)
			{
				if (row.item_id == static_cast<std::uint32_t>(rig.items.gold_item_id()))
				{
					total += row.quantity;
				}
			}
			return total;
		};
		const auto stack_of = [&player](int item_id) -> net::inventory_item*
		{
			for (net::inventory_item& row : player.inventory)
			{
				if (row.item_id == static_cast<std::uint32_t>(item_id) && row.location == location_inventory)
				{
					return &row;
				}
			}
			return nullptr;
		};
		const auto treasury = [&sim]() { return sim.m_town_treasuries[game::faction::aresden].gold; };
		// The treasury's own carry, modelled: each trade's exact hundredths plus the carried fraction (HB-0516).
		std::int64_t carry = 0;
		const auto carried_credit = [&carry](std::int64_t total)
		{
			const std::int64_t exact = total * rate + carry;
			carry = exact % game::city_tax_percent_whole;
			return exact / game::city_tax_percent_whole;
		};

		// BUY: the list price paid, floor(price x 3%) to the town.
		std::int64_t gold_before = gold();
		std::int64_t held_before = treasury();
		net::shop_buy_request buy_potions;
		buy_potions.npc_guid = keeper_guid;
		buy_potions.item_id = static_cast<std::uint32_t>(potion_id);
		buy_potions.quantity = potions_bought;
		sim.handle_shop_buy(player, buy_potions);
		const shop_item* potion_listing = rig.shops.listing_of(general_shop_id, potion_id);
		const std::int64_t cost =
			static_cast<std::int64_t>(potion_listing != nullptr ? potion_listing->gold_price : 0) * potions_bought;
		check(gold() == gold_before - cost && treasury() == held_before + carried_credit(cost),
		      "city tax: a buy pays the list price and credits floor(price x 3%) to the town");

		// SELL: the player gets qty x the after-tax unit value, the town qty x the unit tax.
		const net::inventory_item* potions = stack_of(potion_id);
		// HB-0596: priced through the live offer (the shop's buy_rate first), never the raw catalog value.
		const shop_definition* general = rig.shops.shop_of(general_shop_id);
		const game::shop_sale_offer potion_offer = potions != nullptr && general != nullptr
			? sim.sale_offer(player, *potions, *potion, *general)
			: game::shop_sale_offer{};
		gold_before = gold();
		held_before = treasury();
		net::shop_sell_request sell_potions;
		sell_potions.npc_guid = keeper_guid;
		sell_potions.row_id = potions != nullptr ? potions->id : 0;
		sell_potions.quantity = potions_bought;
		sim.handle_shop_sell(player, sell_potions);
		// HB-0564: paid the shown after-tax unit price x qty; the town takes the rest whole, its carry untouched.
		const std::int64_t sale_total = potion_offer.pre_tax * potions_bought;
		const std::int64_t paid = static_cast<std::int64_t>(potion_offer.unit) * potions_bought;
		check(potions != nullptr && potion_offer.sellable && gold() == gold_before + paid &&
		          treasury() == held_before + (sale_total - paid) &&
		          !player.buyback_pool.empty() && player.buyback_pool.back().sale_value == paid,
		      "city tax: a sale pays qty x the after-tax value, the town takes the rest, and the pool keeps what was "
		      "paid");
		if (player.buyback_pool.empty())
		{
			return check.ok();
		}

		// BUY-BACK (HB-0564): exactly the sale value paid, nothing to the town.
		const buyback_pool_row pooled = player.buyback_pool.back();
		const std::int64_t buyback_price = pooled.sale_value;
		gold_before = gold();
		held_before = treasury();
		net::shop_buyback_request buy_back;
		buy_back.npc_guid = keeper_guid;
		buy_back.buyback_id = static_cast<std::uint64_t>(pooled.id);
		sim.handle_shop_buyback(player, buy_back);
		check(gold() == gold_before - buyback_price &&
		          treasury() == held_before,
		      "city tax: a buy-back pays exactly the sale value and credits nothing to the town");

		// REPAIR prices from the after-tax value, the number the client's quote reads from its cache.
		player.shop_id = static_cast<std::uint32_t>(smithy_shop_id);
		net::shop_buy_request buy_bow;
		buy_bow.npc_guid = keeper_guid;
		buy_bow.item_id = static_cast<std::uint32_t>(long_bow_id);
		buy_bow.quantity = 1;
		sim.handle_shop_buy(player, buy_bow);
		net::inventory_item* owned_bow = stack_of(long_bow_id);
		const shop_definition* smithy = rig.shops.shop_of(smithy_shop_id);
		check(owned_bow != nullptr && smithy != nullptr && smithy->can_repair,
		      "city tax: a bow is bought at the smithy, which repairs");
		if (owned_bow == nullptr || smithy == nullptr || !smithy->can_repair)
		{
			return check.ok();
		}
		owned_bow->current_durability = 0;
		const int quote = game::shop_repair_cost(0, static_cast<int>(owned_bow->max_durability),
		                                         game::after_city_tax(bow->value, rate), sim.m_shop_rates);
		gold_before = gold();
		net::shop_repair_request repair;
		repair.npc_guid = keeper_guid;
		repair.row_id = owned_bow->id;
		sim.handle_shop_repair(player, repair);
		check(quote > 0 && gold() == gold_before - quote,
		      "city tax: a repair charges shop_repair_cost on the after-tax sell value, the client's quote");

		// NO TOWN: the player-side math is the same, and nothing is credited.
		sim.m_aresden_home_map_id = no_map_id;
		gold_before = gold();
		held_before = treasury();
		net::shop_sell_request sell_bow;
		sell_bow.npc_guid = keeper_guid;
		sell_bow.row_id = stack_of(long_bow_id)->id;
		sell_bow.quantity = 1;
		const int bow_paid = sim.sale_offer(player, *stack_of(long_bow_id), *bow, *smithy).unit; // HB-0596: live offer
		sim.handle_shop_sell(player, sell_bow);
		check(bow_paid > 0 && gold() == gold_before + bow_paid && treasury() == held_before,
		      "city tax: a shop with no town pays the same after-tax value and credits nothing");
		return check.ok();
	}

	bool world_runtime::self_test_spell_learn_gate()
	{
		hb::shared::util::self_test_checks check;

		using hb::shared::game::spell_learn_result;

		// The plan's own numbers (plans/completed/magic-shop.md sect. 5): INT 90, SPI 40, 10,000 gold, circle 6; Mass
		// Chill Wind is learnable, Armor Break short on INT and gold, Resurrection not for sale.
		constexpr int character_int = 90;
		constexpr int character_spirit = 40;
		constexpr std::int64_t character_gold = 10'000;
		constexpr int mass_chill_wind_int = 77;
		constexpr std::int64_t mass_chill_wind_price = 9'800;
		constexpr int armor_break_int = 97;
		constexpr std::int64_t armor_break_price = 20'000;
		constexpr int resurrection_int = 100;
		constexpr int resurrection_spirit = 200;

		const auto learnable = [&]()
		{
			spell_learn_gate_input input;
			input.shop_open = true;
			input.sold_here = true;
			input.known = false;
			input.for_sale = true;
			input.intelligence = character_int;
			input.required_int = mass_chill_wind_int;
			input.spirit = character_spirit;
			input.required_spirit = 0;
			input.gold = character_gold;
			input.price = mass_chill_wind_price;
			return input;
		};

		check(spell_learn_gate(learnable()) == spell_learn_result::learned,
		      "learn gate: INT 90 / 10,000 gold learns Mass Chill Wind (INT 77, 9,800)");

		// --- EVERY REFUSAL IN ORDER. Start with every gate failing at once, then fix exactly one gate per step:
		//     each step must report the NEXT gate, so a reshuffle anywhere in the chain fails here by name. ---
		spell_learn_gate_input walk;
		walk.shop_open = false;
		walk.sold_here = false;
		walk.known = true;
		walk.for_sale = false;
		walk.intelligence = 0;
		walk.required_int = resurrection_int;
		walk.spirit = 0;
		walk.required_spirit = resurrection_spirit;
		walk.gold = 0;
		walk.price = armor_break_price;
		check(spell_learn_gate(walk) == spell_learn_result::not_available,
		      "learn gate order: every gate failing reports not_available first");
		walk.shop_open = true;
		check(spell_learn_gate(walk) == spell_learn_result::not_available,
		      "learn gate order: an open shop that does not list the spell is still not_available");
		walk.sold_here = true;
		check(spell_learn_gate(walk) == spell_learn_result::already_known,
		      "learn gate order: available but known reports already_known");
		walk.known = false;
		check(spell_learn_gate(walk) == spell_learn_result::not_for_sale,
		      "learn gate order: not for sale comes before any stat");
		walk.for_sale = true;
		check(spell_learn_gate(walk) == spell_learn_result::int_too_low,
		      "learn gate order: INT comes before spirit and gold");
		walk.intelligence = walk.required_int;
		check(spell_learn_gate(walk) == spell_learn_result::spirit_too_low,
		      "learn gate order: spirit comes before gold");
		walk.spirit = walk.required_spirit;
		check(spell_learn_gate(walk) == spell_learn_result::not_enough_gold,
		      "learn gate order: gold is the last refusal");
		walk.gold = walk.price;
		check(spell_learn_gate(walk) == spell_learn_result::learned,
		      "learn gate: meeting INT, spirit and the price EXACTLY learns - the same `<` as the cast gate");

		// --- EACH AVAILABILITY HALF ALONE, so neither can be dropped from gate 1 without a failure. ---
		spell_learn_gate_input closed = learnable();
		closed.shop_open = false;
		check(spell_learn_gate(closed) == spell_learn_result::not_available,
		      "learn gate: no shop open (or out of range) alone is not_available");
		spell_learn_gate_input unlisted = learnable();
		unlisted.sold_here = false;
		check(spell_learn_gate(unlisted) == spell_learn_result::not_available,
		      "learn gate: a spell this shop does not list alone is not_available");

		// --- STATS BEFORE GOLD, by the plan's own case: short on both INT and gold hears int_too_low. ---
		spell_learn_gate_input armor_break = learnable();
		armor_break.required_int = armor_break_int;
		armor_break.price = armor_break_price;
		check(spell_learn_gate(armor_break) == spell_learn_result::int_too_low,
		      "learn gate: Armor Break (INT 97, 20,000) for INT 90 / 10,000 gold says int_too_low, not gold");
		spell_learn_gate_input spirit_and_gold = learnable();
		spirit_and_gold.required_spirit = resurrection_spirit;
		spirit_and_gold.price = armor_break_price;
		check(spell_learn_gate(spirit_and_gold) == spell_learn_result::spirit_too_low,
		      "learn gate: short on spirit and gold says spirit_too_low, not gold");
		spell_learn_gate_input gold_only = learnable();
		gold_only.price = armor_break_price;
		check(spell_learn_gate(gold_only) == spell_learn_result::not_enough_gold,
		      "learn gate: gold alone short says not_enough_gold");

		// --- RESURRECTION AS SEEDED: not for sale beats both of its stat requirements, which is why
		//     spirit_too_low is unreachable in play today and is covered only here. ---
		spell_learn_gate_input resurrection = learnable();
		resurrection.for_sale = false;
		resurrection.required_int = resurrection_int;
		resurrection.required_spirit = resurrection_spirit;
		check(spell_learn_gate(resurrection) == spell_learn_result::not_for_sale,
		      "learn gate: Resurrection (not for sale, INT 100 / SPI 200) says not_for_sale");

		// --- A FREE SPELL (learn_cost 0) IS LEARNABLE WITH NO GOLD, and never read as "not for sale". ---
		spell_learn_gate_input free_spell = learnable();
		free_spell.price = 0;
		free_spell.gold = 0;
		check(spell_learn_gate(free_spell) == spell_learn_result::learned,
		      "learn gate: a price of 0 learns with no gold at all");

		// --- THE WIRE VALUES the client codes against: learned and refused kept theirs, the rest are additive. ---
		check(static_cast<int>(spell_learn_result::learned) == 0 && static_cast<int>(spell_learn_result::refused) == 1 &&
		          static_cast<int>(spell_learn_result::not_enough_gold) == 2 &&
		          static_cast<int>(spell_learn_result::int_too_low) == 3 &&
		          static_cast<int>(spell_learn_result::spirit_too_low) == 4 &&
		          static_cast<int>(spell_learn_result::already_known) == 5 &&
		          static_cast<int>(spell_learn_result::not_for_sale) == 6 &&
		          static_cast<int>(spell_learn_result::not_available) == 7 &&
		          static_cast<int>(spell_learn_result::level_too_low) == 8,
		      "learn gate: spell_learn_result holds its frozen wire values 0 through 8");

		return check.ok();
	}

	bool world_runtime::self_test_spell_shop_wire()
	{
		hb::shared::util::self_test_checks check;

		namespace net = hb::shared::net;

		// the field widths the contract names, so each expected size reads as the sum of its fields
		constexpr std::size_t message_id_bytes = 2;
		constexpr std::size_t u16_bytes = 2;
		constexpr std::size_t u32_bytes = 4;
		constexpr std::size_t i32_bytes = 4;
		constexpr std::size_t open_request_bytes = message_id_bytes + u32_bytes + u32_bytes;          // 10
		constexpr std::size_t open_header_bytes = message_id_bytes + u32_bytes + u32_bytes + u16_bytes; // 12
		constexpr std::size_t row_bytes = u16_bytes + i32_bytes;                                       // 6
		constexpr std::size_t learn_request_bytes = message_id_bytes + u32_bytes + u16_bytes;          // 8

		// Gandalf's seeded offering and shop (legacy world 0118), a creature guid, and the catalogue's top price
		constexpr std::uint32_t npc_guid = 70'001;
		constexpr std::uint32_t offering_id = 3'980;
		constexpr std::uint32_t spell_shop_id = 1;
		constexpr std::uint16_t for_sale_spell = 44;
		constexpr std::uint16_t not_for_sale_spell = 47;
		constexpr std::uint16_t free_spell = 3;
		constexpr std::int32_t top_price = 45'000;
		constexpr std::size_t rows_past_cap = 2;

		const net::spell_shop_open_request request{.npc_guid = npc_guid, .offering_id = offering_id};
		const net::message request_message = request.serialize();
		check(request_message.payload.size() == open_request_bytes,
		      "spell shop wire: spell_shop_open_request is 10 bytes (id + u32 npc_guid + u32 offering_id)");
		const std::optional<net::spell_shop_open_request> request_back =
			net::spell_shop_open_request::deserialize(request_message);
		check(request_back.has_value() && request_back->npc_guid == npc_guid && request_back->offering_id == offering_id,
		      "spell shop wire: spell_shop_open_request round-trips");

		net::spell_shop_open open;
		open.npc_guid = npc_guid;
		open.spell_shop_id = spell_shop_id;
		open.spells = {net::spell_shop_row{.spell_id = for_sale_spell, .price = top_price},
		               net::spell_shop_row{.spell_id = not_for_sale_spell, .price = net::spell_shop_price_not_for_sale},
		               net::spell_shop_row{.spell_id = free_spell, .price = 0}};
		const net::message open_message = open.serialize();
		check(open_message.payload.size() == open_header_bytes + open.spells.size() * row_bytes,
		      "spell shop wire: spell_shop_open is 12 bytes + 6 per row (u16 spell_id + i32 price)");
		const std::optional<net::spell_shop_open> open_back = net::spell_shop_open::deserialize(open_message);
		check(open_back.has_value() && open_back->npc_guid == npc_guid && open_back->spell_shop_id == spell_shop_id &&
		          open_back->spells.size() == open.spells.size() && open_back->spells[0].spell_id == for_sale_spell &&
		          open_back->spells[0].price == top_price && open_back->spells[1].spell_id == not_for_sale_spell &&
		          open_back->spells[1].price == net::spell_shop_price_not_for_sale && open_back->spells[2].price == 0,
		      "spell shop wire: spell_shop_open round-trips in order, -1 (not for sale) and 0 (free) kept apart");

		net::spell_shop_open crowded;
		crowded.spells.resize(net::max_spell_shop_rows + rows_past_cap);
		const net::message crowded_message = crowded.serialize();
		const std::optional<net::spell_shop_open> crowded_back = net::spell_shop_open::deserialize(crowded_message);
		check(crowded_message.payload.size() == open_header_bytes + net::max_spell_shop_rows * row_bytes &&
		          crowded_back.has_value() && crowded_back->spells.size() == net::max_spell_shop_rows,
		      "spell shop wire: spell_shop_open carries at most max_spell_shop_rows (128) rows");

		const net::spell_learn_request learn{.npc_guid = npc_guid, .spell_id = for_sale_spell};
		net::message learn_message = learn.serialize();
		check(learn_message.payload.size() == learn_request_bytes,
		      "spell shop wire: spell_learn_request is 8 bytes (id + u32 npc_guid + u16 spell_id)");
		const std::optional<net::spell_learn_request> learn_back = net::spell_learn_request::deserialize(learn_message);
		check(learn_back.has_value() && learn_back->npc_guid == npc_guid && learn_back->spell_id == for_sale_spell,
		      "spell shop wire: spell_learn_request round-trips");
		learn_message.payload.pop_back();
		check(!net::spell_learn_request::deserialize(learn_message).has_value(),
		      "spell shop wire: a truncated spell_learn_request is refused, never read as a partial spell id");

		check(static_cast<int>(net::message_id::spell_shop_open_request) == 0x00F5 &&
		          static_cast<int>(net::message_id::spell_shop_open) == 0x00F6 &&
		          static_cast<int>(net::message_id::spell_learn_request) == 0x00F7 &&
		          static_cast<int>(hb::shared::game::offering_kind::spell_shop) == 5,
		      "spell shop wire: ids 0x00F5 / 0x00F6 / 0x00F7 and offering_kind::spell_shop = 5 hold their frozen values");

		return check.ok();
	}

	bool world_runtime::self_test_summon_follow_rule()
	{
		hb::shared::util::self_test_checks check;

		// The seeded heel and leash (combat.spells). Named rather than inlined so the assertions read as
		// statements about the RULE rather than about these two particular numbers - both are dials.
		constexpr int heel = 2;
		constexpr int leash = 12;

		// The heel distance at its boundary: exactly 2 tiles behind is where a summon wants to be ("at least 2 tiles in
		// toe"), so `<=`; an off-by-one reads as "follows a bit close".
		check(summon_follow_intent(true, 0, heel) == follow_intent::hold &&
		          summon_follow_intent(true, 1, heel) == follow_intent::hold &&
		          summon_follow_intent(true, heel, heel) == follow_intent::hold,
		      "summon follow: at or inside the heel distance it holds");
		check(summon_follow_intent(true, heel + 1, heel) == follow_intent::close &&
		          summon_follow_intent(true, 40, heel) == follow_intent::close,
		      "summon follow: one tile past the heel distance it closes");
		// A heel of 0 is legal ("as close as the world allows") and must still
		// hold: one body per tile makes standing on the owner impossible.
		check(summon_follow_intent(true, 0, 0) == follow_intent::hold &&
		          summon_follow_intent(true, 1, 0) == follow_intent::close,
		      "summon follow: a heel of 0 still holds on the owner's own tile");

		// The orphan answer (owner logged out or warped off inside the summon's 300 s life; it becomes an ordinary
		// creature of its owner's faction) is unreachable in play; answered first, ahead of any distance.
		check(summon_follow_intent(false, 0, heel) == follow_intent::orphaned &&
		          summon_follow_intent(false, 99, heel) == follow_intent::orphaned,
		      "summon follow: no owner present is 'orphaned' at every distance, near or far");

		// The path trim: the follow path ends on the owner's occupied tile, so walking all of it leaves the summon
		// refused and standing like a pet that lost interest.
		check(follow_path_keep(10, heel) == 8, "summon follow: a 10-step path is trimmed to 8 at a heel of 2");
		check(follow_path_keep(3, heel) == 1, "summon follow: a 3-step path keeps its first step only");
		// Shorter than the heel keeps nothing: not a negative, not the
		// whole path; an unsigned underflow would walk four billion steps.
		check(follow_path_keep(2, heel) == 0 && follow_path_keep(1, heel) == 0 && follow_path_keep(0, heel) == 0,
		      "summon follow: a path no longer than the heel distance keeps nothing (no underflow)");
		// A HEEL OF 0 KEEPS THE WHOLE PATH - it walks right up to the owner and is stopped by the tile rule,
		// which is what "as close as the world allows" means.
		check(follow_path_keep(5, 0) == 5, "summon follow: a heel of 0 keeps every planned step");
		// AND A NEGATIVE DISTANCE CANNOT EXTEND IT. The config parser refuses one; this is the second lock,
		// because "keep MORE steps than were planned" would walk the summon straight past its owner.
		check(follow_path_keep(5, -3) == 5, "summon follow: a negative heel distance never lengthens the path");

		// THE LEASH (HB-0265, HB-0272, HB-0273) is one test from one anchor - the point of contact for a creature,
		// the summoner for a pet - asked by the chase-drop and by acquisition alike, so the two can never disagree.
		constexpr leash_measure own_travel = leash_measure::creature;
		constexpr leash_measure pet_leash = leash_measure::creature_and_target;
		constexpr hb::shared::game::tile_coord anchor{50, 50};
		constexpr hb::shared::game::tile_coord at_leash{anchor.x + leash, anchor.y};
		constexpr hb::shared::game::tile_coord past_leash{anchor.x, anchor.y + leash + 1};
		check(judge_leash(anchor, leash, anchor, anchor, own_travel).holds() &&
		          judge_leash(anchor, leash, at_leash, at_leash, own_travel).holds() &&
		          judge_leash(anchor, leash, at_leash, at_leash, pet_leash).holds(),
		      "leash: at the anchor and exactly at the leash, creature and target both hold");
		// A CREATURE'S leash measures only its own travel (user, 2026-10-01): where the target stands is not asked.
		constexpr int far_tiles = 5000;
		constexpr hb::shared::game::tile_coord far_away{anchor.x + far_tiles, anchor.y - far_tiles};
		const leash_verdict target_far = judge_leash(anchor, leash, at_leash, far_away, own_travel);
		check(!target_far.target_beyond && !target_far.we_strayed && target_far.holds(),
		      "leash: a creature at its leash keeps a target any distance past it - only its own travel is measured");
		const leash_verdict creature_out = judge_leash(anchor, leash, past_leash, at_leash, own_travel);
		check(!creature_out.target_beyond && creature_out.we_strayed && !creature_out.holds(),
		      "leash: a creature one tile past the leash from its point of contact has strayed");
		// A PET'S leash to its present summoner measures the target too (unchanged by HB-0273).
		const leash_verdict pet_target_out = judge_leash(anchor, leash, at_leash, past_leash, pet_leash);
		check(pet_target_out.target_beyond && !pet_target_out.we_strayed && !pet_target_out.holds(),
		      "leash: a pet's target one tile past the leash from its summoner is beyond it");
		const leash_verdict pet_out = judge_leash(anchor, leash, past_leash, at_leash, pet_leash);
		check(!pet_out.target_beyond && pet_out.we_strayed, "leash: a pet one tile past the leash has strayed");
		// What does not hold is exactly what the chase-drop lets go of: nothing acquired is dropped a decision later.
		check(resolve_chase_drop(true, false, pet_target_out.target_beyond, pet_target_out.we_strayed, false) ==
		              chase_drop_reason::leashed &&
		          resolve_chase_drop(true, false, creature_out.target_beyond, creature_out.we_strayed, false) ==
		              chase_drop_reason::strayed &&
		          resolve_chase_drop(true, false, target_far.target_beyond, target_far.we_strayed, false) ==
		              chase_drop_reason::keep,
		      "leash: a verdict that does not hold is a chase-drop, and one that holds is kept");

		// NO LEASH (chase_distance -1, HB-0271): everything holds, however far the target and the creature stand
		// from the anchor, so neither chase-drop reason can fire and acquisition refuses nothing on distance.
		constexpr int no_leash = creature_template::chase_unlimited;
		check(judge_leash(anchor, no_leash, far_away, far_away, own_travel).holds() &&
		          judge_leash(anchor, no_leash, far_away, far_away, pet_leash).holds() &&
		          judge_leash(anchor, no_leash, far_away, anchor, own_travel).holds(),
		      "leash: a leash of -1 holds for a target and a creature of any distance");
		check(!judge_leash(anchor, 0, at_leash, anchor, own_travel).holds() &&
		          judge_leash(anchor, 0, anchor, at_leash, own_travel).holds(),
		      "leash: a leash of 0 is a distance, not the no-leash sentinel");

		// AT AN ACQUISITION the anchor is the tile the creature stands on (HB-0272), so a creature never strays
		// and any candidate in sight passes; a pet's anchor stays its summoner, and a candidate past that is refused.
		check(judge_leash(anchor, leash, anchor, at_leash, own_travel).holds() &&
		          judge_leash(anchor, leash, anchor, past_leash, own_travel).holds(),
		      "leash: acquiring from where it stands, a creature refuses no candidate on distance");
		check(judge_leash(anchor, leash, anchor, at_leash, pet_leash).holds() &&
		          !judge_leash(anchor, leash, anchor, past_leash, pet_leash).holds(),
		      "leash: a pet acquires a candidate inside its summoner's leash and refuses one past it");

		// take_target is the one way a target is taken: it stamps the contact point and ends a leash pull.
		constexpr std::uint32_t taken_id = 77;
		npc taker;
		taker.entity.set_tile(static_cast<std::int16_t>(at_leash.x), static_cast<std::int16_t>(at_leash.y));
		taker.leash_pulled = true;
		taker.evade_logged_ids.push_back(taken_id);
		taker.path.push_back(anchor);
		take_target(taker, taken_id);
		check(taker.target_id == taken_id && taker.state == npc::ai_state::chase && taker.chase_contact == at_leash &&
		          taker.path.empty() && !taker.chase_planned && !taker.leash_pulled && taker.evade_logged_ids.empty(),
		      "contact point: take_target stamps the creature's tile, starts the chase and ends a leash pull");

		// THE LEASH PULL (user, 2026-10-01): pulled, it may not acquire; back is its wander range, or its spawn
		// tile when it has none.
		constexpr int roam = 3;
		npc roamer;
		roamer.spawn_x = anchor.x;
		roamer.spawn_y = anchor.y;
		roamer.wander_radius = roam;
		roamer.leash_radius = leash;
		check(may_acquire(roamer), "leash pull: a creature whose leash has not pulled acquires as ever");
		roamer.leash_pulled = true;
		check(!may_acquire(roamer), "leash pull: a leash-pulled creature acquires nothing");
		roamer.entity.set_tile(static_cast<std::int16_t>(anchor.x + roam), static_cast<std::int16_t>(anchor.y - roam));
		const bool back_at_range = leash_return_done(roamer);
		roamer.entity.set_tile(static_cast<std::int16_t>(anchor.x + roam + 1), static_cast<std::int16_t>(anchor.y));
		check(back_at_range && !leash_return_done(roamer),
		      "leash pull: it is back at wander_radius from its spawn tile, and not one tile farther");
		roamer.wander_radius = 0;
		roamer.entity.set_tile(static_cast<std::int16_t>(anchor.x + 1), static_cast<std::int16_t>(anchor.y));
		const bool beside_free_post = leash_return_done(roamer);
		// Standing beside a post another body holds is back (user, 2026-10-01, HB-0274).
		roamer.post = npc::post_stand::approaching;
		const bool still_walking = leash_return_done(roamer);
		roamer.post = npc::post_stand::beside;
		const bool beside_held_post = leash_return_done(roamer);
		roamer.post = npc::post_stand::none;
		roamer.entity.set_tile(static_cast<std::int16_t>(anchor.x), static_cast<std::int16_t>(anchor.y));
		check(!beside_free_post && !still_walking && leash_return_done(roamer),
		      "leash pull: with no wander radius it is back only on its spawn tile");
		check(beside_held_post, "posted: settled beside a post another body holds counts as back");
		roamer.post = npc::post_stand::beside;
		take_target(roamer, taken_id);
		check(roamer.post == npc::post_stand::none, "posted: taking a target ends the stand beside its post");
		roamer.target_id = 0;
		roamer.state = npc::ai_state::wander;

		// THE SPAWN LEASH, the evade's own measurement: the striker's distance to the creature's spawn tile,
		// wherever the creature stands.
		roamer.entity.set_tile(static_cast<std::int16_t>(past_leash.x), static_cast<std::int16_t>(past_leash.y));
		check(within_spawn_leash(roamer, at_leash) && !within_spawn_leash(roamer, past_leash),
		      "spawn leash: a striker at chase_distance from the spawn tile is inside it, one tile farther is not");
		check(!within_spawn_leash(roamer, std::nullopt),
		      "spawn leash: a striker with no tile on the map is outside it");
		roamer.leash_radius = no_leash;
		check(within_spawn_leash(roamer, far_away), "spawn leash: no leash holds every striker that has a tile");

		// THE WIRE (HB-0272): the two evaded values the client draws the word from, frozen.
		check(hb::shared::net::attack_hit_missed == 0 && hb::shared::net::attack_hit_landed == 1 &&
		          hb::shared::net::attack_hit_evaded == 2 &&
		          static_cast<int>(hb::shared::game::spell_hit_result::evaded) == 3,
		      "evade wire: attack_event.hit 2 and spell_hit_result 3 are 'evaded', and the older values hold");
		constexpr std::uint32_t tick_victim = 91;
		constexpr std::uint32_t tick_source = 92;
		const hb::shared::net::spell_hit evaded_tick = status_tick_evaded_hit(tick_victim, tick_source);
		check(evaded_tick.result == static_cast<std::uint8_t>(hb::shared::game::spell_hit_result::evaded) &&
		          evaded_tick.amount == 0 && evaded_tick.killed == 0 && evaded_tick.target_id == tick_victim &&
		          evaded_tick.caster_id == tick_source && evaded_tick.cast_id == 0 && evaded_tick.spell_id == 0,
		      "evade wire: an evaded status tick is a tick's spell_hit with result evaded and nothing taken");

		return check.ok();
	}

	bool world_runtime::self_test_summon_target_inheritance()
	{
		hb::shared::util::self_test_checks check;

		constexpr std::int64_t owner_character = 501;
		constexpr std::int64_t stranger_character = 502;
		constexpr std::uint32_t owner_object = 9001;
		constexpr std::uint32_t foe = 9002;
		constexpr std::uint32_t sibling = 9003;
		constexpr double now = 100.0;
		constexpr double open = 0.0;        // the retarget floor has elapsed
		constexpr double closed = now + 1.0; // it has not
		constexpr bool offensive = false;
		constexpr bool defensive = true;
		constexpr bool defends_on = true;
		constexpr bool defends_off = false;

		// The row that must be true, for the reason the resurrection test
		// states: a rule of only refusals yields a pet that never helps.
		check(summon_inherit_verdict(owner_character, owner_character, foe, owner_object, 0, offensive,
		                             defends_on, now, open) == inherit_verdict::accept,
		      "summon inherit: a summon takes the target its own summoner just attacked");
		check(summon_inherit_verdict(owner_character, owner_character, foe, owner_object, 0, defensive,
		                             defends_on, now, open) == inherit_verdict::accept,
		      "summon inherit: a summon also takes whatever just attacked its summoner");

		// Somebody else's pet does not answer to you: keyed on the character id
		// so it survives a relog (an object id would be re-minted to a stranger).
		check(summon_inherit_verdict(stranger_character, owner_character, foe, owner_object, 0, offensive,
		                             defends_on, now, open) == inherit_verdict::not_my_summoner,
		      "summon inherit: another player's summon ignores this engagement");
		// An ordinary creature inherits nothing: 0 is npc::summoner_character_id's
		// "not a summon" sentinel, so two zeros must not match.
		check(summon_inherit_verdict(0, 0, foe, owner_object, 0, offensive, defends_on, now, open) ==
		          inherit_verdict::not_my_summoner,
		      "summon inherit: a creature with no summoner never inherits (0 matches nobody)");

		// Never turn on your own summoner: a player in their own
		// fire field is both source and victim in the damage funnel.
		check(summon_inherit_verdict(owner_character, owner_character, owner_object, owner_object, 0, defensive,
		                             defends_on, now, open) == inherit_verdict::owner_is_target,
		      "summon inherit: a summon never turns on its own summoner");

		// Never turn on a littermate: an owner's splash or field catches
		// their own other summons, ending with pets fighting each other.
		check(summon_inherit_verdict(owner_character, owner_character, sibling, owner_object, owner_character,
		                             offensive, defends_on, now, open) == inherit_verdict::sibling_is_target,
		      "summon inherit: a summon never turns on another summon of the same owner");
		// A STRANGER'S SUMMON IS A PERFECTLY GOOD TARGET, which is the assertion that stops the rule above
		// from being written as "never attack a summon".
		check(summon_inherit_verdict(owner_character, owner_character, sibling, owner_object,
		                             stranger_character, offensive, defends_on, now, open) ==
		          inherit_verdict::accept,
		      "summon inherit: another player's summon IS a valid inherited target");

		// The retarget floor: alternating swings would flip the pet's target
		// on every blow so it closes on neither ("the AI is a bit dumb").
		check(summon_inherit_verdict(owner_character, owner_character, foe, owner_object, 0, offensive,
		                             defends_on, now, closed) == inherit_verdict::too_soon,
		      "summon inherit: a second target inside the retarget floor is refused");
		check(summon_inherit_verdict(owner_character, owner_character, foe, owner_object, 0, offensive,
		                             defends_on, now, now) == inherit_verdict::accept,
		      "summon inherit: the retarget floor opens exactly when it elapses");

		// The dial combat.spells.summon_defends_summoner (the half the user never asked for) must answer differently
		// when off, the offensive half identically.
		check(summon_inherit_verdict(owner_character, owner_character, foe, owner_object, 0, defensive,
		                             defends_off, now, open) == inherit_verdict::defense_disabled,
		      "summon inherit: with defence off, an attack on the summoner is not inherited");
		check(summon_inherit_verdict(owner_character, owner_character, foe, owner_object, 0, offensive,
		                             defends_off, now, open) == inherit_verdict::accept,
		      "summon inherit: turning defence off leaves the OFFENSIVE half untouched");
		// AND THE DIAL DOES NOT OUTRANK THE SAFETY REFUSALS: with defence off, an attack on the owner by the
		// owner still reports the owner refusal rather than the dial, so the two locks stay independent.
		check(summon_inherit_verdict(owner_character, owner_character, owner_object, owner_object, 0, defensive,
		                             defends_off, now, open) == inherit_verdict::owner_is_target,
		      "summon inherit: the self-target refusal is checked ahead of the defence dial");

		return check.ok();
	}

	bool world_runtime::self_test_chase_drop_reasons()
	{
		hb::shared::util::self_test_checks check;

		constexpr bool here = true;  // the target is alive and on our map
		constexpr bool gone = false;
		constexpr bool yes = true;
		constexpr bool no = false;

		// Concealment ends a chase (4.67): the user reported twice that Invisibility did nothing, because losing sight
		// of the target was not a chase-drop reason; two slimes tracked a concealed player.
		check(resolve_chase_drop(here, yes, no, no, no) == chase_drop_reason::concealed,
		      "chase drop: a target that conceals itself is let go");
		check(resolve_chase_drop(here, no, no, no, no) == chase_drop_reason::keep,
		      "chase drop: a visible target inside both leashes is still chased");

		// --- THE OTHER FOUR VERDICTS, UNCHANGED ---
		check(resolve_chase_drop(gone, no, no, no, no) == chase_drop_reason::target_lost,
		      "chase drop: a target that is dead, gone or on another map is lost");
		check(resolve_chase_drop(here, no, yes, no, no) == chase_drop_reason::leashed,
		      "chase drop: a pet's target past the leash to its summoner is dropped");
		check(resolve_chase_drop(here, no, no, yes, no) == chase_drop_reason::strayed,
		      "chase drop: a creature that strayed from its anchor breaks off");

		// Precedence decides the reason: gone outranks concealed, so a death or logout while concealed is not taken
		// for the spell working.
		check(resolve_chase_drop(gone, yes, yes, yes, yes) == chase_drop_reason::target_lost,
		      "chase drop: a target that is GONE is reported as lost, never as concealed");
		// Concealed outranks both leashes because it is the one the target chose;
		// crediting the leash would hide the behaviour 4.67 makes visible.
		check(resolve_chase_drop(here, yes, yes, no, no) == chase_drop_reason::concealed &&
		          resolve_chase_drop(here, yes, no, yes, no) == chase_drop_reason::concealed,
		      "chase drop: concealment is reported ahead of either leash");

		// --- THE GIVE-UP (HB-0278): the last reason, so whatever else ended the chase first is the reason ---
		check(resolve_chase_drop(here, no, no, no, yes) == chase_drop_reason::gave_up &&
		          resolve_chase_drop(here, yes, no, no, yes) == chase_drop_reason::concealed &&
		          resolve_chase_drop(here, no, yes, no, yes) == chase_drop_reason::leashed &&
		          resolve_chase_drop(here, no, no, yes, yes) == chase_drop_reason::strayed,
		      "chase drop: a stalled chase is given up, and every other reason is reported ahead of it");

		// The clock: progress is standing nearer than this chase has stood before.
		constexpr std::uint32_t chaser_guid = creature_guid_base + 1;
		constexpr std::uint32_t quarry_id = 12;
		constexpr std::int64_t any_map = 1;
		constexpr int home = 50;
		constexpr int first_gap = 4;
		constexpr double window = 10.0;
		constexpr double taken_at = 1000.0;
		constexpr double later = 4.0;      // seconds into the chase: a decision that sees the same gap
		constexpr double nearer_at = 9.0;  // seconds into the chase: a decision that sees it one tile nearer
		constexpr double moment = 0.001;
		npc chaser = self_test_creature(chaser_guid, any_map, home, home);
		chaser.spawn_x = home;
		chaser.spawn_y = home;
		chaser.wander_radius = first_gap;
		take_target(chaser, quarry_id);
		// An unscripted creature's reach: its own swing (reach_of).
		const auto own_reach = [&chaser] { return std::max(1, chaser.attack_radius); };
		check(chaser.chase_best_gap == npc::chase_gap_unmeasured && !chase_stalled(chaser, taken_at + 2.0 * window, window),
		      "give-up: a chase is not stalled before its first decision has measured it");
		constexpr bool free_to_move = false;
		constexpr bool rooted = true;
		// The terrain offers a path (the state take_target leaves, and every search that reaches the target):
		// the clock does not run, however long the bodies in its way keep it where it is.
		constexpr hb::shared::game::tile_coord quarry_tile{home + first_gap, home};
		constexpr hb::shared::game::tile_coord short_of_it{home + first_gap - 2, home};
		check(terrain_offers_path(chaser) && path_reaches({short_of_it, quarry_tile}, quarry_tile) &&
		          !path_reaches({short_of_it}, quarry_tile) && !path_reaches({}, quarry_tile),
		      "give-up: the terrain offers a path when the chase search ends on the target's tile, and not when it "
		      "stops short or finds no step");
		judge_chase_progress(chaser, first_gap, own_reach(), free_to_move, taken_at);
		judge_chase_progress(chaser, first_gap, own_reach(), free_to_move, taken_at + 6.0 * window);
		check(!chase_stalled(chaser, taken_at + 6.0 * window, window),
		      "give-up: with a path the terrain offers, a chase that gets no nearer is never stalled");
		// No path: the clock runs from the last decision that still had one.
		take_target(chaser, quarry_id);
		chaser.chase_path_reaches = false;
		judge_chase_progress(chaser, first_gap, own_reach(), free_to_move, taken_at);
		check(!chase_stalled(chaser, taken_at + window - moment, window) && chase_stalled(chaser, taken_at + window, window),
		      "give-up: a chase stalls when the whole window passes with no progress");
		judge_chase_progress(chaser, first_gap, own_reach(), free_to_move, taken_at + later);
		judge_chase_progress(chaser, first_gap + 1, own_reach(), free_to_move, taken_at + later);
		check(chase_stalled(chaser, taken_at + window, window),
		      "give-up: standing as near as before, or farther, is not progress");
		judge_chase_progress(chaser, first_gap - 1, own_reach(), free_to_move, taken_at + nearer_at);
		check(!chase_stalled(chaser, taken_at + window, window) &&
		          !chase_stalled(chaser, taken_at + nearer_at + window - moment, window) &&
		          chase_stalled(chaser, taken_at + nearer_at + window, window),
		      "give-up: standing nearer than ever in this chase is progress, and the window starts over");
		// Rooted from nearer_at + 2 to nearer_at + 2 + window: that stretch is not counted.
		constexpr double root_starts = 2.0;
		judge_chase_progress(chaser, first_gap - 1, own_reach(), free_to_move, taken_at + nearer_at + root_starts);
		judge_chase_progress(chaser, first_gap - 1, own_reach(), rooted, taken_at + nearer_at + root_starts + window);
		check(!chase_stalled(chaser, taken_at + nearer_at + 2.0 * window - moment, window) &&
		          chase_stalled(chaser, taken_at + nearer_at + 2.0 * window, window),
		      "give-up: a rooted stretch pauses the clock - the window resumes where it stood, it does not start over");
		// A path reappears (the target moved into reach of the ground): the window starts over, it does not resume.
		constexpr double path_back_at = 25.0; // seconds into the chase, well after the clock above ran out
		chaser.chase_path_reaches = true;
		judge_chase_progress(chaser, first_gap, own_reach(), free_to_move, taken_at + path_back_at);
		chaser.chase_path_reaches = false;
		judge_chase_progress(chaser, first_gap, own_reach(), free_to_move, taken_at + path_back_at + later);
		check(!chase_stalled(chaser, taken_at + path_back_at + window - moment, window) &&
		          chase_stalled(chaser, taken_at + path_back_at + window, window),
		      "give-up: a path that reappears resets the clock - a whole window runs from the last decision with one");
		// In reach: waiting on its own swing is not being stuck.
		take_target(chaser, quarry_id);
		check(chaser.chase_best_gap == npc::chase_gap_unmeasured && terrain_offers_path(chaser),
		      "give-up: taking a target starts the clock over");
		chaser.chase_path_reaches = false;
		chaser.attack_radius = 1;
		judge_chase_progress(chaser, chaser.attack_radius, own_reach(), free_to_move, taken_at);
		judge_chase_progress(chaser, chaser.attack_radius, own_reach(), free_to_move, taken_at + 2.0 * window);
		check(!chase_stalled(chaser, taken_at + 2.0 * window, window),
		      "give-up: a creature standing in reach of its target is making progress at every decision");
		// The target it gave up on.
		chaser.ignored_target_id = quarry_id;
		chaser.ignored_target_until = taken_at + window;
		check(target_ignored(chaser, quarry_id, taken_at) && !target_ignored(chaser, quarry_id, taken_at + window) &&
		          !target_ignored(chaser, quarry_id + 1, taken_at) && !target_ignored(chaser, 0, taken_at),
		      "give-up: only the given-up target is ignored, and only until its time is out");

		// What a drop does to the leash pull, in one place.
		npc on_spawn = self_test_creature(chaser_guid, any_map, home, home);
		on_spawn.spawn_x = home;
		on_spawn.spawn_y = home;
		on_spawn.wander_radius = first_gap;
		npc off_patch = on_spawn;
		off_patch.entity.set_tile(static_cast<std::int16_t>(home + first_gap + 1), static_cast<std::int16_t>(home));
		check(!drop_pulls_leash(chase_drop_reason::strayed, on_spawn, false) &&
		          drop_pulls_leash(chase_drop_reason::strayed, off_patch, false) &&
		          !drop_pulls_leash(chase_drop_reason::target_lost, off_patch, false) &&
		          !drop_pulls_leash(chase_drop_reason::concealed, off_patch, false),
		      "leash pull: the leash pulls only outside the wander range, and a lost or concealed target never does");
		check(!drop_pulls_leash(chase_drop_reason::gave_up, on_spawn, false) &&
		          drop_pulls_leash(chase_drop_reason::gave_up, off_patch, false),
		      "leash pull: a give-up pulls only outside the wander range, as the leash does");
		// The ignore of a give-up outside the wander range ends at home; one given up at home runs its time.
		npc walking_home = off_patch;
		walking_home.ignored_target_id = quarry_id;
		walking_home.ignored_target_until = taken_at + window;
		walking_home.ignore_ends_at_home = true;
		end_ignore_at_home(walking_home);
		const bool kept_on_the_way = target_ignored(walking_home, quarry_id, taken_at);
		walking_home.entity.set_tile(static_cast<std::int16_t>(home + first_gap), static_cast<std::int16_t>(home));
		end_ignore_at_home(walking_home);
		npc stayed_home = on_spawn;
		stayed_home.ignored_target_id = quarry_id;
		stayed_home.ignored_target_until = taken_at + window;
		end_ignore_at_home(stayed_home);
		check(kept_on_the_way && !target_ignored(walking_home, quarry_id, taken_at) && !walking_home.ignore_ends_at_home &&
		          target_ignored(stayed_home, quarry_id, taken_at),
		      "give-up: arriving home ends the ignore of a give-up outside the wander range, and no other");
		check(!drop_pulls_leash(chase_drop_reason::gave_up, off_patch, true) &&
		          !drop_pulls_leash(chase_drop_reason::leashed, off_patch, true),
		      "leash pull: a pet leashed to its owner is never pulled");

		return check.ok();
	}

	bool world_runtime::self_test_outcome_magnitude_scaling()
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		// The roll and the tooltip are one formula (4.74): a mismatch is invisible in play, so every roll runs the
		// server's post-dice arithmetic and the client's parsed band must equal the lowest and highest roll.
		const auto band_matches_every_roll = [](const spell_outcome_def& outcome, const stat_block& caster)
		{
			int lowest = std::numeric_limits<int>::max();
			int highest = std::numeric_limits<int>::min();
			for (int rolled = outcome.magnitude_min; rolled <= outcome.magnitude_max; ++rolled)
			{
				const int paid = scaled_outcome_roll(outcome, caster, rolled);
				lowest = std::min(lowest, paid);
				highest = std::max(highest, paid);
			}
			hb::shared::net::spell_cache_row row;
			row.tooltip_magnitude = magnitude_band_of(outcome);
			const std::vector<hb::shared::net::spell_cache_row> parsed =
				hb::shared::net::parse_spells_blob(hb::shared::net::serialize_spells_blob({row}));
			if (parsed.size() != 1)
			{
				return false;
			}
			const std::array<int, game::primary_stat_count> wire_stats = primary_stats_of(caster);
			const game::magnitude_band& shipped = parsed.front().tooltip_magnitude;
			const game::magnitude_range quoted =
				game::scaled_band(shipped, game::primary_stat_of(shipped.scale_stat, wire_stats));
			return quoted.min == lowest && quoted.max == highest;
		};

		constexpr double spirit_heal_rate = 4.04545; // legacy world 0113, Heal and Great Heal
		constexpr double magic_rate_1999 = 0.33333;  // the 1999 MAG/3.3 every other scaled row carries
		constexpr int spirit_200 = 200;
		constexpr int great_heal_min = 12;
		constexpr int great_heal_max = 32;
		constexpr int great_heal_min_at_spirit_200 = 109;
		constexpr int great_heal_max_at_spirit_200 = 291;
		constexpr int heal_min = 4;
		constexpr int heal_max = 12;
		constexpr int heal_min_at_spirit_200 = 36;
		constexpr int heal_max_at_spirit_200 = 109;

		stat_block spirited;
		spirited.spirit = spirit_200;
		spell_outcome_def great_heal;
		great_heal.kind = static_cast<int>(game::outcome_kind::heal);
		great_heal.magnitude_min = great_heal_min;
		great_heal.magnitude_max = great_heal_max;
		great_heal.scale_stat = static_cast<int>(game::stat_code::spirit);
		great_heal.scale_percent_per = spirit_heal_rate;
		check(scaled_outcome_roll(great_heal, spirited, great_heal_min) == great_heal_min_at_spirit_200 &&
		          scaled_outcome_roll(great_heal, spirited, great_heal_max) == great_heal_max_at_spirit_200,
		      "magnitude: Great Heal at Spirit 200 pays 109 to 291, the figure legacy world 0113's own table gives");
		check(band_matches_every_roll(great_heal, spirited),
		      "magnitude: Great Heal's tooltip band at Spirit 200 is exactly its lowest and highest roll");
		spell_outcome_def heal = great_heal;
		heal.magnitude_min = heal_min;
		heal.magnitude_max = heal_max;
		check(scaled_outcome_roll(heal, spirited, heal_min) == heal_min_at_spirit_200 &&
		          scaled_outcome_roll(heal, spirited, heal_max) == heal_max_at_spirit_200,
		      "magnitude: Heal at Spirit 200 pays 36 to 109, the same table's other column");
		check(band_matches_every_roll(heal, spirited),
		      "magnitude: Heal's tooltip band at Spirit 200 is exactly its lowest and highest roll");

		// The order is the formula: the bonus is added after the scaling and never scaled (100% per point at one point
		// doubles a 5 with bonus 3 to 13; folded in before it would be 16, the old tooltip shape).
		constexpr double doubling_rate = 100.0;
		constexpr int one_point = 1;
		constexpr int roll_of_five = 5;
		constexpr int doubled_roll = 10;
		constexpr int bonus_of_three = 3;
		constexpr int doubled_then_bonus = 13;
		spell_outcome_def doubling;
		doubling.magnitude_min = roll_of_five;
		doubling.magnitude_max = roll_of_five;
		doubling.magnitude_bonus = bonus_of_three;
		doubling.scale_stat = static_cast<int>(game::stat_code::magic);
		doubling.scale_percent_per = doubling_rate;
		stat_block one_magic;
		one_magic.magic = one_point;
		check(scaled_outcome_roll(doubling, one_magic, roll_of_five) == doubled_then_bonus,
		      "magnitude: the bonus is added AFTER the scaling and is never scaled itself");

		// A FLOORED, BONUSED MAG ROW, at its floor and above it. At the floor nothing scales and the bonus still lands;
		// above it every roll the band holds sits between the tooltip's two ends, and both ends are rolls.
		constexpr int strike_min = 1;
		constexpr int strike_max = 6;
		constexpr int strike_bonus = 3;
		constexpr int strike_floor = 10;
		constexpr int magic_150 = 150;
		spell_outcome_def strike;
		strike.magnitude_min = strike_min;
		strike.magnitude_max = strike_max;
		strike.magnitude_bonus = strike_bonus;
		strike.scale_stat = static_cast<int>(game::stat_code::magic);
		strike.scale_floor = strike_floor;
		strike.scale_percent_per = magic_rate_1999;
		stat_block at_floor;
		at_floor.magic = strike_floor;
		check(scaled_outcome_roll(strike, at_floor, strike_max) == strike_max + strike_bonus,
		      "magnitude: a stat AT the floor scales nothing, and the bonus still lands");
		stat_block mage;
		mage.magic = magic_150;
		check(band_matches_every_roll(strike, mage),
		      "magnitude: a floored, bonused MAG band's tooltip is exactly its lowest and highest roll");

		// THE STAT THE ROW NAMES, AND NO OTHER. Spirit 200 does nothing for a MAG row; no stat and an unknown code
		// scale nothing at all - the answer the server's roll always gave both.
		check(scaled_outcome_roll(strike, spirited, strike_max) == strike_max + strike_bonus,
		      "magnitude: a MAG row ignores every stat but MAG");
		constexpr int unknown_stat_code = 99;
		spell_outcome_def unscaled = strike;
		unscaled.scale_stat = static_cast<int>(game::stat_code::none);
		stat_block everything;
		everything.strength = magic_150;
		everything.vitality = magic_150;
		everything.dexterity = magic_150;
		everything.intelligence = magic_150;
		everything.magic = magic_150;
		everything.spirit = magic_150;
		everything.agility = magic_150;
		check(scaled_outcome_roll(unscaled, everything, strike_max) == strike_max + strike_bonus,
		      "magnitude: a row naming no stat scales nothing");
		unscaled.scale_stat = unknown_stat_code;
		check(scaled_outcome_roll(unscaled, everything, strike_max) == strike_max + strike_bonus &&
		          band_matches_every_roll(unscaled, everything),
		      "magnitude: a stat code this build does not know scales nothing, on the roll and on the tooltip alike");

		// Each code reads its own stat, pinned for all seven: a swap in primary_stats_of would scale a Spirit row on
		// Magic while roll and tooltip still agreed, both wrong.
		const std::array<game::stat_code, game::primary_stat_count> codes = {
			game::stat_code::strength,     game::stat_code::vitality, game::stat_code::dexterity,
			game::stat_code::intelligence, game::stat_code::magic,    game::stat_code::spirit,
			game::stat_code::agility};
		bool every_code_reads_its_own_stat = true;
		for (std::size_t lit = 0; lit < codes.size(); ++lit)
		{
			stat_block single;
			const std::array<int*, game::primary_stat_count> slots = {
				&single.strength, &single.vitality, &single.dexterity, &single.intelligence,
				&single.magic,    &single.spirit,   &single.agility};
			*slots[lit] = one_point;
			spell_outcome_def probe = doubling;
			probe.magnitude_bonus = 0;
			for (std::size_t asked = 0; asked < codes.size(); ++asked)
			{
				probe.scale_stat = static_cast<int>(codes[asked]);
				const int expected = asked == lit ? doubled_roll : roll_of_five;
				if (scaled_outcome_roll(probe, single, roll_of_five) != expected)
				{
					every_code_reads_its_own_stat = false;
				}
			}
		}
		check(every_code_reads_its_own_stat, "magnitude: each of the seven stat codes scales on its own stat and no other");

		return check.ok();
	}

	bool world_runtime::self_test_status_chain_of_command()
	{
		hb::shared::util::self_test_checks check;

		// Field spell -> caster -> world -> status, and back (user, 2026-09-10; 4.74): the tick must name the FIELD'S
		// CASTER, since that id is how the caster's own client draws damage dealt through a field the world owns.
		constexpr std::uint32_t caster_id = 4401;
		constexpr std::int64_t caster_character_id = 77;
		constexpr std::uint32_t victim_id = 4402;
		constexpr int fire_wall_spell_id = 38;
		constexpr std::uint32_t placing_cast_id = 9150;
		constexpr std::uint32_t wall_field_id = 612;
		constexpr int burn_status_id = 7;
		constexpr int burn_magnitude = 10;
		constexpr int burn_paid = 7;
		constexpr double placed_at = 500.0;
		constexpr double burn_seconds = 8.0;
		constexpr double tick_seconds = 1.0;
		constexpr double half = 0.5;

		ground_field wall;
		wall.field_id = wall_field_id;
		wall.caster_id = caster_id;
		wall.caster_character_id = caster_character_id;
		wall.cast_id = placing_cast_id;
		wall.spell_id = fire_wall_spell_id;

		const status_source from_field = field_status_source(wall);
		check(from_field.caster_id == caster_id,
		      "chain of command: a status a field applies is sourced to the FIELD'S CASTER, not to the field");
		check(from_field.field_id == wall_field_id && from_field.cast_id == placing_cast_id &&
		          from_field.spell_id == fire_wall_spell_id,
		      "chain of command: it also names the field, the cast that placed it and the spell");

		active_status burning = fresh_active_status(burn_status_id, burn_magnitude, placed_at + burn_seconds,
		                                            tick_seconds, from_field, placed_at);
		check(burning.source.caster_id == caster_id && burning.source.field_id == wall_field_id &&
		          burning.source.cast_id == placing_cast_id && burning.source.spell_id == fire_wall_spell_id,
		      "chain of command: the whole provenance lands on the live status unchanged");
		check(!status_tick_comes_due(burning, placed_at + tick_seconds * half),
		      "chain of command: the burn is not due half a tick after it lands");
		check(status_tick_comes_due(burning, placed_at + tick_seconds),
		      "chain of command: the burn comes due one tick after it lands");
		const std::optional<hb::shared::net::spell_hit> tick =
			status_tick_announcement(victim_id, burning.source.caster_id, burn_paid, false);
		check(tick.has_value() && tick->caster_id == caster_id && tick->target_id == victim_id &&
		          tick->amount == burn_paid,
		      "chain of command: A FIELD-APPLIED STATUS'S TICK NAMES THE FIELD'S CASTER as caster_id - the id the "
		      "caster's client draws the damage they dealt through the field by");

		// A CAST APPLIES DIRECTLY, and its chain has no field in it.
		constexpr std::uint32_t strike_cast_id = 9151;
		constexpr int mass_fire_strike_spell_id = 16;
		pending_cast strike;
		strike.cast_id = strike_cast_id;
		strike.caster_id = caster_id;
		strike.spell.id = mass_fire_strike_spell_id;
		const status_source from_cast = cast_status_source(strike);
		check(from_cast.caster_id == caster_id && from_cast.spell_id == mass_fire_strike_spell_id &&
		          from_cast.cast_id == strike_cast_id && from_cast.field_id == 0,
		      "chain of command: a status a cast applies names the caster, the cast and the spell, and no field");

		// AND THE LOG SAYS ALL OF IT, in one fixed shape a single pattern finds on any apply or tick line.
		check(describe_status_source(from_field) == "caster 4401 spell 38 cast 9150 field 612",
		      "chain of command: the log line names every link, so one line walks the chain back");

		return check.ok();
	}

	bool world_runtime::self_test_status_tick_sweep_rules()
	{
		hb::shared::util::self_test_checks check;

		// A chasing or mid-step creature keeps taking status ticks (user report, 2026-09-10: "A chasing NPC's poison
		// stopped"): the ticks paid 0 at poison's 1-hp floor, which looked like a stop; pins no movement gate.
		constexpr std::uint32_t caster_id = 4401;
		constexpr int poison_spell_id = 31;
		constexpr std::uint32_t poison_cast_id = 9152;
		constexpr int poison_status_id = 6;
		constexpr int venom = 12;
		constexpr double start = 100.0;
		constexpr double poison_seconds = 30.0;
		constexpr double tick_seconds = 1.0;
		constexpr int seconds_chased = 8;
		constexpr std::int16_t start_tile = 10;

		npc chaser;
		chaser.state = npc::ai_state::chase;
		chaser.target_id = caster_id;
		chaser.entity.set_tile(start_tile, start_tile);
		chaser.statuses.push_back(fresh_active_status(poison_status_id, venom, start + poison_seconds, tick_seconds,
		                                              status_source{caster_id, poison_spell_id, poison_cast_id, 0},
		                                              start));
		npc still = chaser;
		still.state = npc::ai_state::wander;
		int chaser_ticks = 0;
		int still_ticks = 0;
		for (int second = 1; second <= seconds_chased; ++second)
		{
			const double now = start + second * tick_seconds;
			// a fresh step on every tick, so the creature is mid-slide at the very moment each tick is asked about
			chaser.entity.start_move(hb::shared::game::direction::east, true);
			if (creature_takes_status_ticks(chaser))
			{
				for (active_status& live : chaser.statuses)
				{
					chaser_ticks += status_tick_comes_due(live, now) ? 1 : 0;
				}
			}
			if (creature_takes_status_ticks(still))
			{
				for (active_status& live : still.statuses)
				{
					still_ticks += status_tick_comes_due(live, now) ? 1 : 0;
				}
			}
		}
		check(chaser.state == npc::ai_state::chase && chaser.entity.is_moving(),
		      "status sweep: the creature under test really is chasing, and mid-step");
		check(creature_takes_status_ticks(chaser),
		      "status sweep: A CHASING, MID-STEP CREATURE TAKES STATUS TICKS - the sweep has no movement gate");
		check(chaser_ticks == seconds_chased && chaser_ticks == still_ticks,
		      "status sweep: a poisoned creature chasing for eight seconds ticks eight times, as often as one standing "
		      "still");
		npc dropped = chaser;
		dropped.state = npc::ai_state::wander;
		dropped.target_id = 0;
		check(creature_takes_status_ticks(dropped),
		      "status sweep: a creature wandering on after a lost chase ticks too");
		npc corpse = chaser;
		corpse.dead = true;
		check(!creature_takes_status_ticks(corpse),
		      "status sweep: a corpse takes none - kill_creature shed its statuses, and a survivor takes no tick on the body");

		// A tick at the damage floor pays 0 and announces nothing, which made working poison look stopped (a 0 draws no
		// number); a ward-nullified tick is the same silent 0.
		constexpr std::uint32_t victim_id = 536876553;
		constexpr int poison_floor_hp = 1;
		constexpr int burn_floor_hp = 0;
		constexpr int rolled = 7;
		constexpr int at_floor_hp = 1;
		constexpr int near_floor_hp = 5;
		constexpr int healthy_hp = 20;
		constexpr int dying_hp = 3;
		const int floored = status_tick_payable(rolled, poison_floor_hp, at_floor_hp);
		check(floored == 0, "status sweep: a poison tick on a body already at its 1-hp floor pays 0");
		check(!status_tick_announcement(victim_id, caster_id, floored, false).has_value(),
		      "status sweep: A TICK AT THE DAMAGE FLOOR PAYS 0 AND ANNOUNCES NOTHING");
		check(status_tick_payable(rolled, poison_floor_hp, near_floor_hp) == near_floor_hp - poison_floor_hp,
		      "status sweep: poison takes a body down TO its floor and stops there");
		check(status_tick_payable(rolled, poison_floor_hp, healthy_hp) == rolled,
		      "status sweep: above its floor a poison tick pays in full");
		check(status_tick_payable(rolled, burn_floor_hp, dying_hp) == rolled,
		      "status sweep: burn has no floor - a tick bigger than what is left pays in full, which kills");
		check(status_tick_payable(0, poison_floor_hp, healthy_hp) == 0 &&
		          !status_tick_announcement(victim_id, caster_id, 0, false).has_value(),
		      "status sweep: a tick a ward nullified pays 0 and is just as silent");
		const std::optional<hb::shared::net::spell_hit> killing =
			status_tick_announcement(victim_id, caster_id, rolled, true);
		check(killing.has_value() && killing->amount == rolled && killing->killed == 1 &&
		          killing->caster_id == caster_id,
		      "status sweep: a tick that took health says how much, names its source, and says when it killed");

		return check.ok();
	}

	bool world_runtime::self_test_status_application_aggression()
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		// A harmful status is an attack (user, 2026-09-10; 4.77: "Yes, a harmful status is an attack"): poisoning or
		// paralyzing a same-faction player opens the fight-back window; driven through the resolvers' real calls.
		constexpr std::uint32_t caster_id = 4501;
		constexpr std::uint32_t victim_id = 4502;
		constexpr std::int64_t caster_character_id = 78;
		constexpr int poison_spell_id = 31;         // hb_world spells: poison
		constexpr int poison_cloud_spell_id = 37;   // hb_world spells: poison_cloud
		constexpr int poison_status_id = 6;         // hb_world status_effects: poison, an affliction
		constexpr int defense_shield_status_id = 2; // hb_world status_effects: defense_shield, a boon
		constexpr std::uint32_t poison_cast_id = 9160;
		constexpr std::uint32_t answer_cast_id = 9161;
		constexpr std::uint32_t placing_cast_id = 9162;
		constexpr std::uint32_t cloud_field_id = 614;
		constexpr double cast_at = 700.0;
		constexpr double answered_at = 705.0;
		constexpr bool landed = true;
		constexpr bool changed_nothing = false;
		const double window = criminal_config{}.mutual_combat_window_seconds;

		// a player of one faction, built the way accept_clients builds a session, with nothing connected
		const auto aresden_player = [](std::uint32_t id)
		{
			client_session session{hb::shared::net::connection(hb::shared::net::tcp_socket{})};
			session.entity.set_id(id);
			session.entity.set_faction(game::faction::aresden);
			return session;
		};
		// the resolvers' own classification, word for word
		const auto affliction_of = [](const status_effect_definition& status)
		{
			return outcome_harms_subject(static_cast<int>(game::outcome_kind::apply_status), !status.positive);
		};
		// one mark, naming this aggressor, until this deadline - the whole of what the record holds
		const auto holds_one_mark = [](const client_session& subject, std::uint32_t aggressor, double expires)
		{
			return subject.aggressors.size() == 1 && subject.aggressors.front().aggressor_id == aggressor &&
			       subject.aggressors.front().expires_at_seconds == expires;
		};
		status_effect_definition poison;
		poison.id = poison_status_id;
		poison.internal_name = "poison";
		poison.positive = false;
		status_effect_definition defense_shield;
		defense_shield.id = defense_shield_status_id;
		defense_shield.internal_name = "defense_shield";
		defense_shield.positive = true;

		// --- THE CAST PATH ---
		pending_cast poisoning;
		poisoning.cast_id = poison_cast_id;
		poisoning.caster_id = caster_id;
		poisoning.spell.id = poison_spell_id;
		const status_source from_cast = cast_status_source(poisoning);

		client_session caster = aresden_player(caster_id);
		client_session victim = aresden_player(victim_id);
		check(caster.entity.get_faction() == victim.entity.get_faction() && affliction_of(poison) &&
		          !affliction_of(defense_shield),
		      "status aggression: the pair under test share a faction, poison is an affliction and a shield is not");
		note_status_aggression(victim, &caster, from_cast, affliction_of(poison), landed, window, cast_at);
		check(is_retaliating_against(victim, caster_id, cast_at),
		      "status aggression: A HARMFUL STATUS APPLIED TO A SAME-FACTION PLAYER OPENS THE WINDOW - the victim may "
		      "answer the caster with no brand");
		check(!is_retaliating_against(caster, victim_id, cast_at),
		      "status aggression: the window is one-sided - the caster earns no right to answer their own victim");
		client_session struck = aresden_player(victim_id);
		note_harm_aggression(struck, health_source{&caster, caster_id}, landed, window, cast_at);
		check(holds_one_mark(victim, caster_id, cast_at + window) && holds_one_mark(struck, caster_id, cast_at + window),
		      "status aggression: the mark a harmful status leaves is exactly the mark a blow from the same caster "
		      "leaves");

		client_session shielded = aresden_player(victim_id);
		note_status_aggression(shielded, &caster, from_cast, affliction_of(defense_shield), landed, window, cast_at);
		check(shielded.aggressors.empty(),
		      "status aggression: A BENEFICIAL STATUS DOES NOT OPEN THE WINDOW - a ward on a same-faction player is no "
		      "attack");

		client_session self_poisoner = aresden_player(caster_id);
		note_status_aggression(self_poisoner, &self_poisoner, from_cast, affliction_of(poison), landed, window, cast_at);
		check(self_poisoner.aggressors.empty(),
		      "status aggression: A SELF-APPLICATION DOES NOT OPEN THE WINDOW - a player who poisons themselves is not "
		      "their own aggressor");

		client_session already_poisoned = aresden_player(victim_id);
		note_status_aggression(already_poisoned, &caster, from_cast, affliction_of(poison), changed_nothing, window,
		                       cast_at);
		check(already_poisoned.aggressors.empty(),
		      "status aggression: a harmful status that changed nothing on its victim opens nothing, as a blow paying 0 "
		      "does");

		// ANSWERED IN KIND. The victim poisons the caster back inside the window: that is retaliation, so the victim's
		// own exemption runs again from the answer and the caster, who threw the first punch, is given nothing.
		client_session first_striker = aresden_player(caster_id);
		client_session answerer = aresden_player(victim_id);
		note_status_aggression(answerer, &first_striker, from_cast, affliction_of(poison), landed, window, cast_at);
		pending_cast answering;
		answering.cast_id = answer_cast_id;
		answering.caster_id = victim_id;
		answering.spell.id = poison_spell_id;
		note_status_aggression(first_striker, &answerer, cast_status_source(answering), affliction_of(poison), landed,
		                       window, answered_at);
		check(first_striker.aggressors.empty() && holds_one_mark(answerer, caster_id, answered_at + window),
		      "status aggression: answering with a harmful status is retaliation - it refreshes the victim's window and "
		      "the first striker earns nothing");

		// --- THE FIELD PATH ---
		ground_field cloud;
		cloud.field_id = cloud_field_id;
		cloud.caster_id = caster_id;
		cloud.caster_character_id = caster_character_id;
		cloud.cast_id = placing_cast_id;
		cloud.spell_id = poison_cloud_spell_id;
		const status_source from_field = field_status_source(cloud);

		client_session in_cloud = aresden_player(victim_id);
		note_status_aggression(in_cloud, &caster, from_field, affliction_of(poison), landed, window, cast_at);
		check(holds_one_mark(in_cloud, caster_id, cast_at + window) && holds_one_mark(victim, caster_id, cast_at + window),
		      "status aggression: THE FIELD PATH BEHAVES LIKE THE CAST PATH - poison a field lays on a same-faction "
		      "player marks the field's caster exactly as the cast did");

		client_session shielded_in_cloud = aresden_player(victim_id);
		client_session caster_in_own_cloud = aresden_player(caster_id);
		note_status_aggression(shielded_in_cloud, &caster, from_field, affliction_of(defense_shield), landed, window,
		                       cast_at);
		note_status_aggression(caster_in_own_cloud, &caster_in_own_cloud, from_field, affliction_of(poison), landed,
		                       window, cast_at);
		check(shielded_in_cloud.aggressors.empty() && caster_in_own_cloud.aggressors.empty(),
		      "status aggression: on the field path too, a beneficial status and the caster standing in their own field "
		      "open nothing");

		client_session left_in_cloud = aresden_player(victim_id);
		note_status_aggression(left_in_cloud, nullptr, from_field, affliction_of(poison), landed, window, cast_at);
		check(left_in_cloud.aggressors.empty(),
		      "status aggression: an author with no live session - a field's logged-out caster, or a creature - marks "
		      "nobody");

		return check.ok();
	}

	bool world_runtime::self_test_status_effects_wire()
	{
		hb::shared::util::self_test_checks check;

		// A ticking status's tooltip states what it ticks for (user, 2026-09-10; 4.78): strength belongs to the
		// instance; entries go through build_status_effects and the real codec so an unmoved field fails here.
		constexpr std::uint32_t object_id = 536876601;
		constexpr double now = 400.0;
		constexpr int defense_shield_status_id = 2; // hb_world status_effects: defense_shield, a ward with no tick
		constexpr int poison_status_id = 6;         // hb_world status_effects: poison, default_tick_ms 1000
		constexpr int burn_status_id = 7;           // hb_world status_effects: burn, default_tick_ms 1000
		constexpr int wide_status_id = 9001;        // no hb_world row: an entry for the field widths alone
		constexpr int poison_magnitude = 12;        // Poison's own applied roll (legacy world 0115, section 1)
		constexpr int burn_magnitude = 10;          // Fire Wall's burn
		constexpr int wide_magnitude = 70000;       // wider than a u16, so a narrowed writer or reader shows
		constexpr int poison_tick_ms = 1000;
		constexpr int uneven_tick_ms = 1001;        // the first interval a truncating cast sends one millisecond short
		constexpr int wide_tick_ms = 90000;         // wider than a u16 as well
		constexpr int burn_stacks = 3;              // stacks ahead of the appended fields, so a misaligned read shows
		constexpr double seconds_left = 8.0;
		constexpr double shield_seconds_left = 60.0;
		constexpr std::uint64_t ms_left = 8000;
		constexpr std::size_t message_header_bytes = 8; // u16 message id, u32 object id, u16 count
		constexpr std::size_t entry_bytes = 19;         // u16 id, u64 remaining_ms, u8 stacks, i32 magnitude, u32 tick_ms
		constexpr int longest_swept_tick_ms = 60000;    // every authored interval up to a minute
		constexpr double negative_interval_seconds = -1.0;
		const status_source nobody{};
		const auto as_wire_ms = [](int milliseconds)
		{
			return static_cast<std::uint32_t>(milliseconds);
		};

		// The interval's two units are exact inverses on every authored value, swept not sampled: measured 2026-09-10,
		// a truncating cast sent 372 of the 1 ms-to-a-minute intervals one millisecond short, the first at 1001 ms.
		bool every_interval_recovers = true;
		for (int authored = 1; authored <= longest_swept_tick_ms && every_interval_recovers; ++authored)
		{
			every_interval_recovers = status_tick_wire_ms(status_tick_seconds_of(authored)) == as_wire_ms(authored);
		}
		check(every_interval_recovers,
		      "status wire: every authored tick interval from 1 ms to a minute reaches the wire as the milliseconds it "
		      "was authored in - rounded to nearest, never truncated one short");
		check(status_tick_seconds_of(0) == 0.0 && status_tick_wire_ms(0.0) == 0u &&
		          status_tick_wire_ms(negative_interval_seconds) == 0u,
		      "status wire: no interval is 0 in both units, and a negative interval reports not periodic rather than "
		      "wrapping");

		// --- BUILT FROM THE LIVE STATUS ---
		std::vector<active_status> live;
		live.push_back(fresh_active_status(poison_status_id, poison_magnitude, now + seconds_left,
		                                   status_tick_seconds_of(poison_tick_ms), nobody, now));
		live.push_back(fresh_active_status(burn_status_id, burn_magnitude, now + seconds_left,
		                                   status_tick_seconds_of(uneven_tick_ms), nobody, now));
		live.back().stacks = burn_stacks;
		live.push_back(fresh_active_status(defense_shield_status_id, 0, now + shield_seconds_left,
		                                   status_tick_seconds_of(0), nobody, now));
		live.push_back(fresh_active_status(wide_status_id, wide_magnitude, now + seconds_left,
		                                   status_tick_seconds_of(wide_tick_ms), nobody, now));
		const hb::shared::net::entity_status_effects built = build_status_effects(object_id, live, now);
		const bool complete = built.statuses.size() == live.size();
		check(complete, "status wire: every live status becomes one entry");
		check(complete && built.statuses[0].magnitude == poison_magnitude &&
		          built.statuses[0].tick_ms == as_wire_ms(poison_tick_ms),
		      "status wire: a POISON entry carries its applied magnitude and its 1000 ms tick");
		check(complete && built.statuses[1].magnitude == burn_magnitude &&
		          built.statuses[1].tick_ms == as_wire_ms(uneven_tick_ms) && built.statuses[1].stacks == burn_stacks &&
		          built.statuses[1].remaining_ms == ms_left,
		      "status wire: a 1001 ms tick reports 1001, not the 1000 a truncation would - and the countdown and stacks "
		      "ahead of the new fields are untouched");
		check(complete && built.statuses[2].magnitude == 0 && built.statuses[2].tick_ms == 0u,
		      "status wire: a NON-PERIODIC status reports 0 / 0 - no magnitude, not periodic - so no tick band binds");
		check(complete && built.statuses[3].magnitude == wide_magnitude &&
		          built.statuses[3].tick_ms == as_wire_ms(wide_tick_ms),
		      "status wire: a magnitude and a tick wider than a u16 are carried whole");

		// --- THROUGH THE REAL CODEC ---
		const hb::shared::net::message sent = built.serialize();
		check(sent.payload.size() == message_header_bytes + entry_bytes * built.statuses.size(),
		      "status wire: NINETEEN BYTES AN ENTRY - the id, the countdown, the stacks, then the magnitude and the "
		      "tick, and nothing else");
		const std::optional<hb::shared::net::entity_status_effects> parsed =
			hb::shared::net::entity_status_effects::deserialize(sent);
		bool round_trips = parsed.has_value() && parsed->object_id == object_id &&
		                   parsed->statuses.size() == built.statuses.size();
		for (std::size_t i = 0; round_trips && i < built.statuses.size(); ++i)
		{
			const hb::shared::net::active_status_entry& wrote = built.statuses[i];
			const hb::shared::net::active_status_entry& came_back = parsed->statuses[i];
			round_trips = wrote.status_effect_id == came_back.status_effect_id &&
			              wrote.remaining_ms == came_back.remaining_ms && wrote.stacks == came_back.stacks &&
			              wrote.magnitude == came_back.magnitude && wrote.tick_ms == came_back.tick_ms;
		}
		check(round_trips,
		      "status wire: ROUND TRIP - every field of every entry, the ticking ones and the 0 / 0 ward alike, parses "
		      "back exactly as it was built");
		const hb::shared::net::message nothing_on_them = build_status_effects(object_id, {}, now).serialize();
		const std::optional<hb::shared::net::entity_status_effects> parsed_empty =
			hb::shared::net::entity_status_effects::deserialize(nothing_on_them);
		check(nothing_on_them.payload.size() == message_header_bytes && parsed_empty.has_value() &&
		          parsed_empty->statuses.empty(),
		      "status wire: an empty set is still the header alone and still parses as nothing on them - how an expiry, "
		      "and a death that left nothing, are announced");

		return check.ok();
	}

	bool world_runtime::self_test_status_magnitude_floor()
	{
		hb::shared::util::self_test_checks check;

		// A magnitude-authoring status never lands below 1 (SQL agent, 2026-09-10; 4.78, legacy world 0115): the cast graze
		// has no floor, so a sliver of Burn landed at 0, never ticked, and on overwrite cured the first cast.
		constexpr std::uint32_t first_caster_id = 4701;
		constexpr std::uint32_t second_caster_id = 4702;
		constexpr int poison_status_id = 6;      // hb_world status_effects: poison; the overwrite step is driven directly
		constexpr int burn_magnitude = 10;       // every burn source's roll (legacy world 0115, section 1)
		constexpr int poison_magnitude = 12;     // Poison's roll
		constexpr int cloud_kill_magnitude = 18; // Cloud Kill's and Mass Poison's
		constexpr double sliver_share = 0.02;    // a body barely on the tile: 10 x 0.02 and 12 x 0.02 both round to 0
		constexpr double half_share = 0.5;
		constexpr int half_a_burn = 5;
		constexpr int tick_ms = 1000;
		constexpr double now = 1200.0;
		constexpr double poison_seconds = 8.0;
		const status_source first_caster{first_caster_id, 0, 0, 0};
		const status_source second_caster{second_caster_id, 0, 0, 0};

		check(graze_paid(burn_magnitude, sliver_share) == 0,
		      "status floor: the defect is real - a 2% share of a magnitude-10 roll grazes to 0, as the graze rightly does "
		      "to damage");
		check(landed_status_magnitude(burn_magnitude, graze_paid(burn_magnitude, sliver_share)) ==
		          hb::shared::game::status_tick_roll_min,
		      "status floor: A SLIVER-SHARE CAST OF A MAGNITUDE-10 BURN LANDS AT 1, NOT 0");
		check(landed_status_magnitude(burn_magnitude, graze_paid(burn_magnitude, half_share)) == half_a_burn,
		      "status floor: above the floor the graze stands - half a body on the tile lands half a Burn of 10");
		check(landed_status_magnitude(0, 0) == 0,
		      "status floor: a status whose row authors no magnitude still lands at 0 - the floor is for a row that "
		      "authors one");

		active_status poisoned = fresh_active_status(poison_status_id, cloud_kill_magnitude, now + poison_seconds,
		                                             status_tick_seconds_of(tick_ms), first_caster, now);
		overwrite_active_status(poisoned,
		                        landed_status_magnitude(poison_magnitude, graze_paid(poison_magnitude, sliver_share)),
		                        now + poison_seconds, status_tick_seconds_of(tick_ms), second_caster, now);
		check(graze_paid(poison_magnitude, sliver_share) == 0 &&
		          poisoned.magnitude == hb::shared::game::status_tick_roll_min && poisoned.tick_interval > 0.0,
		      "status floor: A SLIVER LANDING ON A LIVE MAGNITUDE-18 POISON DOES NOT ZERO IT - the overwrite leaves a "
		      "poison of 1 that still ticks, where it used to leave 0");

		return check.ok();
	}

	bool world_runtime::self_test_status_reapply_strongest()
	{
		hb::shared::util::self_test_checks check;
		namespace game = hb::shared::game;

		// A re-cast keeps the strongest and longest (user, 2026-09-10; 4.81): `overwrite` let a weak re-cast lighten
		// poison or burn (legacy world 0117 moves both to `strongest`). Rows are synthetic.
		constexpr int poison_status_id = 6;            // hb_world status_effects: poison (its policy is set below)
		constexpr int seeded_strongest_code = 4;       // the integer legacy world 0117 writes into reapply_policy
		constexpr int unnamed_policy_code = 5;         // one past the last named policy
		constexpr int negative_policy_code = -1;
		constexpr int wraps_onto_refuse_code = 256;    // a u8 cast lands it on refuse (0)
		constexpr int wraps_onto_strongest_code = 260; // a u8 cast lands it on strongest (4)
		constexpr std::uint32_t first_caster_id = 4811;
		constexpr std::uint32_t second_caster_id = 4812;
		constexpr std::uint32_t first_cast_id = 1;
		constexpr std::uint32_t second_cast_id = 2;
		constexpr std::uint32_t second_field_id = 3;   // the second application came from a field's tick
		constexpr int first_spell_id = 9811;
		constexpr int second_spell_id = 9812;
		constexpr int poison_magnitude = 12;           // Poison's roll
		constexpr int cloud_kill_magnitude = 18;       // Cloud Kill's and Mass Poison's
		constexpr int quick_tick_ms = 1000;
		constexpr int slow_tick_ms = 2000;
		constexpr double now = 1500.0;
		constexpr double long_seconds = 8.0;
		constexpr double short_seconds = 4.0;
		constexpr double tick_nearly_due_seconds = 0.25;
		constexpr double slow_tick_far_seconds = 1.75; // further off than a quick arrival's first tick
		constexpr double sliver_share = 0.02;          // 12 x 0.02 grazes to 0, which the landing floor lifts to 1
		constexpr int weathered_stacks = 2;            // not a count poison reaches; it shows stacks are left alone
		const status_source first_application{first_caster_id, first_spell_id, first_cast_id, 0};
		const status_source second_application{second_caster_id, second_spell_id, second_cast_id, second_field_id};
		const double quick_tick = status_tick_seconds_of(quick_tick_ms);
		const double slow_tick = status_tick_seconds_of(slow_tick_ms);
		const int strongest_code = static_cast<int>(game::reapply_policy::strongest);
		const int overwrite_code = static_cast<int>(game::reapply_policy::overwrite);

		const auto poison_row = [&](int policy, std::string_view internal_name)
		{
			status_effect_definition row;
			row.id = poison_status_id;
			row.internal_name = internal_name;
			row.reapply_policy = policy;
			row.default_tick_ms = quick_tick_ms;
			return row;
		};
		const status_effect_definition strongest_row = poison_row(strongest_code, "poison");
		const status_effect_definition overwrite_row = poison_row(overwrite_code, "poison");
		const auto same_source = [](const status_source& left, const status_source& right)
		{
			return left.caster_id == right.caster_id && left.spell_id == right.spell_id && left.cast_id == right.cast_id &&
			       left.field_id == right.field_id;
		};
		// a poison already on the carrier: how hard it rolls, how long is left, how fast it ticks, and whose it is
		const auto carried = [&](int magnitude, double seconds_left, double tick_seconds, const status_source& source)
		{
			return fresh_active_status(poison_status_id, magnitude, now + seconds_left, tick_seconds, source, now);
		};

		// --- THE CODE ---
		check(strongest_code == seeded_strongest_code && game::is_known_reapply_policy(seeded_strongest_code),
		      "strongest reapply: the policy is code 4 and the enum names it - the integer legacy world 0117 seeds on Poison "
		      "and Burn");
		check(game::is_known_reapply_policy(static_cast<int>(game::reapply_policy::refuse)) &&
		          game::is_known_reapply_policy(static_cast<int>(game::reapply_policy::refresh)) &&
		          game::is_known_reapply_policy(overwrite_code) &&
		          game::is_known_reapply_policy(static_cast<int>(game::reapply_policy::stack)),
		      "strongest reapply: the four policies before it are still named - adding a fifth disables no row already "
		      "seeded");
		check(!game::is_known_reapply_policy(unnamed_policy_code) && !game::is_known_reapply_policy(negative_policy_code) &&
		          !game::is_known_reapply_policy(wraps_onto_refuse_code) &&
		          !game::is_known_reapply_policy(wraps_onto_strongest_code),
		      "strongest reapply: 5, -1, 256 and 260 name no policy - the last two are what a u8 cast wraps onto refuse "
		      "and strongest, which is why the loader asks the integer");

		// --- A WEAKER RE-CAST LEAVES BOTH ---
		{
			active_status live = carried(cloud_kill_magnitude, long_seconds, quick_tick, first_application);
			const active_status before = live;
			const bool changed = reapply_active_status(live, strongest_row, poison_magnitude, now + short_seconds,
			                                           slow_tick, second_application, now);
			check(!changed && live.magnitude == cloud_kill_magnitude && live.expires_at == before.expires_at,
			      "strongest reapply: A WEAKER RE-CAST LEAVES BOTH MAGNITUDE AND EXPIRY - a 12 for 4 s lands on an 18 "
			      "with 8 s left and changes nothing, so nothing is broadcast");
			check(same_source(live.source, first_application) && live.tick_interval == before.tick_interval &&
			          live.next_tick_at == before.next_tick_at,
			      "strongest reapply: and it takes neither the source nor the cadence - the 18 is still the poison doing "
			      "the damage, on its own clock");
		}

		// --- A STRONGER BUT SHORTER RE-CAST ---
		{
			active_status live = carried(poison_magnitude, long_seconds, slow_tick, first_application);
			const active_status before = live;
			const bool changed = reapply_active_status(live, strongest_row, cloud_kill_magnitude, now + short_seconds,
			                                           quick_tick, second_application, now);
			check(changed && live.magnitude == cloud_kill_magnitude && live.expires_at == before.expires_at,
			      "strongest reapply: A STRONGER BUT SHORTER RE-CAST RAISES THE MAGNITUDE AND KEEPS THE LONGER EXPIRY - "
			      "an 18 for 4 s on a 12 with 8 s left leaves an 18 with 8 s left");
			check(same_source(live.source, second_application) && live.tick_interval == quick_tick,
			      "strongest reapply: THE SOURCE AND TICK INTERVAL FOLLOW THE KEPT MAGNITUDE - the stronger arrival's "
			      "caster, spell, cast and field are recorded and its 1 s cadence ticks, though the clock is the older "
			      "cast's");
		}

		// --- A WEAKER BUT LONGER RE-CAST ---
		{
			active_status live = carried(cloud_kill_magnitude, short_seconds, slow_tick, first_application);
			const active_status before = live;
			const bool changed = reapply_active_status(live, strongest_row, poison_magnitude, now + long_seconds,
			                                           quick_tick, second_application, now);
			check(changed && live.magnitude == cloud_kill_magnitude && live.expires_at == now + long_seconds,
			      "strongest reapply: A WEAKER BUT LONGER RE-CAST KEEPS THE MAGNITUDE AND TAKES THE LONGER EXPIRY - a 12 "
			      "for 8 s on an 18 with 4 s left leaves an 18 with 8 s left");
			check(same_source(live.source, first_application) && live.tick_interval == before.tick_interval &&
			          live.next_tick_at == before.next_tick_at,
			      "strongest reapply: and the source and tick interval stay with the kept magnitude's application - the "
			      "longer, weaker cast lends its clock and nothing else");
		}

		// --- A TIE GOES TO THE NEWER APPLICATION ---
		{
			active_status live = carried(poison_magnitude, long_seconds, slow_tick, first_application);
			const bool changed = reapply_active_status(live, strongest_row, poison_magnitude, now + short_seconds,
			                                           quick_tick, second_application, now);
			check(changed && live.magnitude == poison_magnitude && same_source(live.source, second_application) &&
			          live.tick_interval == quick_tick && live.expires_at == now + long_seconds,
			      "strongest reapply: ON A MAGNITUDE TIE THE NEWER APPLICATION SUPPLIES THE SOURCE AND TICK INTERVAL - "
			      "and the longer expiry is still the one kept");
		}

		// A re-cast never postpones a tick already due (the server's reading of 4.81): restarting the clock at arrival,
		// as overwrite does, lets faster re-casts push the tick back every time, so the arrival keeps the sooner.
		{
			active_status tied = carried(poison_magnitude, long_seconds, quick_tick, first_application);
			tied.next_tick_at = now + tick_nearly_due_seconds;
			const bool tied_changed = reapply_active_status(tied, strongest_row, poison_magnitude, now + long_seconds,
			                                                quick_tick, second_application, now);
			active_status overpowered = carried(poison_magnitude, long_seconds, quick_tick, first_application);
			overpowered.next_tick_at = now + tick_nearly_due_seconds;
			const bool overpowered_changed = reapply_active_status(overpowered, strongest_row, cloud_kill_magnitude,
			                                                       now + long_seconds, slow_tick, second_application, now);
			check(tied_changed && tied.next_tick_at == now + tick_nearly_due_seconds && overpowered_changed &&
			          overpowered.next_tick_at == now + tick_nearly_due_seconds,
			      "strongest reapply: A RE-CAST NEVER POSTPONES A TICK ALREADY DUE - an equal arrival, and a stronger "
			      "one with a slower cadence, landing 0.25 s before the live poison ticks both leave that tick where it "
			      "was");
			active_status slow = carried(poison_magnitude, long_seconds, slow_tick, first_application);
			slow.next_tick_at = now + slow_tick_far_seconds;
			const bool quickened = reapply_active_status(slow, strongest_row, cloud_kill_magnitude, now + long_seconds,
			                                             quick_tick, second_application, now);
			check(quickened && slow.next_tick_at == now + quick_tick && slow.tick_interval == quick_tick,
			      "strongest reapply: and a stronger arrival with a quicker cadence ticks on its own first interval "
			      "rather than waiting out the slower poison's - the sooner of the two");
		}

		// --- THE PSEUDO-CURE 4.78's FLOOR COULD NOT CLOSE ---
		{
			const int sliver = landed_status_magnitude(poison_magnitude, graze_paid(poison_magnitude, sliver_share));
			active_status live = carried(cloud_kill_magnitude, long_seconds, quick_tick, first_application);
			const bool changed = reapply_active_status(live, strongest_row, sliver, now + long_seconds, quick_tick,
			                                           second_application, now);
			check(sliver == game::status_tick_roll_min && !changed && live.magnitude == cloud_kill_magnitude &&
			          same_source(live.source, first_application),
			      "strongest reapply: A GRAZING RE-CAST NO LONGER WEAKENS A LIVE POISON - the sliver lands at the floor "
			      "of 1 and the 18 keeps ticking as an 18, where overwrite left a poison of 1");
		}

		// --- THE LONGER EXPIRY KNOWS THE INDEFINITE SENTINEL ---
		{
			active_status forever = fresh_active_status(poison_status_id, poison_magnitude, status_indefinite_expiry,
			                                            quick_tick, first_application, now);
			const bool raised = reapply_active_status(forever, strongest_row, cloud_kill_magnitude, now + long_seconds,
			                                          quick_tick, second_application, now);
			active_status timed = carried(cloud_kill_magnitude, short_seconds, quick_tick, first_application);
			const bool lifted = reapply_active_status(timed, strongest_row, poison_magnitude, status_indefinite_expiry,
			                                          quick_tick, second_application, now);
			check(raised && forever.magnitude == cloud_kill_magnitude && forever.expires_at == status_indefinite_expiry &&
			          lifted && timed.expires_at == status_indefinite_expiry && timed.magnitude == cloud_kill_magnitude,
			      "strongest reapply: THE LONGER EXPIRY KNOWS THE INDEFINITE SENTINEL - a timed stronger arrival puts no "
			      "clock on an indefinite status, and an indefinite weaker one lifts the clock off a timed one, where a "
			      "bare max would do both backwards");
		}

		// --- STACKS ARE LEFT ALONE ---
		{
			active_status live = carried(poison_magnitude, short_seconds, quick_tick, first_application);
			live.stacks = weathered_stacks;
			const bool stronger = reapply_active_status(live, strongest_row, cloud_kill_magnitude, now + long_seconds,
			                                            quick_tick, second_application, now);
			const bool weaker = reapply_active_status(live, strongest_row, poison_magnitude, now + short_seconds,
			                                          quick_tick, first_application, now);
			check(stronger && !weaker && live.stacks == weathered_stacks,
			      "strongest reapply: STACKS ARE UNTOUCHED - neither a stronger nor a weaker arrival adds one or resets "
			      "them");
		}

		// --- overwrite IS EXACTLY WHAT IT WAS ---
		{
			active_status routed = carried(cloud_kill_magnitude, long_seconds, slow_tick, first_application);
			routed.stacks = weathered_stacks;
			routed.next_tick_at = now + tick_nearly_due_seconds;
			active_status stepped = routed;
			const bool changed = reapply_active_status(routed, overwrite_row, poison_magnitude, now + short_seconds,
			                                           quick_tick, second_application, now);
			overwrite_active_status(stepped, poison_magnitude, now + short_seconds, quick_tick, second_application, now);
			check(changed && routed.magnitude == poison_magnitude && routed.expires_at == now + short_seconds &&
			          routed.tick_interval == quick_tick && routed.next_tick_at == now + quick_tick &&
			          same_source(routed.source, second_application) && routed.stacks == weathered_stacks,
			      "overwrite reapply: UNCHANGED - a weaker, shorter arrival still replaces magnitude, expiry, cadence "
			      "and source outright and restarts the tick clock at its own interval, keeping the stacks");
			check(routed.magnitude == stepped.magnitude && routed.expires_at == stepped.expires_at &&
			          routed.tick_interval == stepped.tick_interval && routed.next_tick_at == stepped.next_tick_at &&
			          same_source(routed.source, stepped.source) && routed.stacks == stepped.stacks,
			      "overwrite reapply: code 2 still routes to overwrite_active_status - the dispatch and the step leave "
			      "the same instance");
		}

		// No unnamed code runs as any policy (hard rule 9): each of the two
		// calls logs an expected error naming 'self_test_unnamed_policy'.
		{
			status_effect_definition unnamed = poison_row(wraps_onto_strongest_code, "self_test_unnamed_policy");
			active_status live = carried(poison_magnitude, short_seconds, quick_tick, first_application);
			const active_status before = live;
			const bool wrapped = reapply_active_status(live, unnamed, cloud_kill_magnitude, now + long_seconds, quick_tick,
			                                           second_application, now);
			unnamed.reapply_policy = unnamed_policy_code;
			const bool past_the_end = reapply_active_status(live, unnamed, cloud_kill_magnitude, now + long_seconds,
			                                                quick_tick, second_application, now);
			check(!wrapped && !past_the_end && live.magnitude == before.magnitude && live.expires_at == before.expires_at &&
			          same_source(live.source, first_application),
			      "strongest reapply: A CODE THE ENUM DOES NOT NAME ACTS AS NO POLICY - 260, which a u8 cast wraps onto "
			      "strongest, and 5 both leave the live poison untouched and are logged, rather than running as a policy");
		}

		return check.ok();
	}

	bool world_runtime::self_test_death_sheds_statuses()
	{
		hb::shared::util::self_test_checks check;

		// Death clears every status except one flagged persists_through_death (user, 2026-09-10; 4.79; legacy world 0116).
		// Driven: shed_statuses_at_death, which the kills call; flagged rows are synthetic.
		constexpr std::uint32_t player_id = 4601;
		constexpr std::uint32_t creature_id = 536876700;
		constexpr std::uint32_t caster_id = 4602;
		constexpr int defense_shield_status_id = 2;  // hb_world status_effects: defense_shield, a ward
		constexpr int poison_status_id = 6;          // hb_world status_effects: poison, periodic
		constexpr int lasting_mark_status_id = 9101; // no hb_world row: a PERIODIC status flagged to persist
		constexpr int lasting_ward_status_id = 9102; // no hb_world row: a ward flagged to persist
		constexpr int vanished_status_id = 9103;     // no row at all: a status whose catalog row went away
		constexpr int poison_magnitude = 12;
		constexpr int lasting_mark_magnitude = 5;
		constexpr int tick_ms = 1000;
		constexpr double now = 900.0;
		constexpr double poison_seconds = 8.0;
		constexpr double shield_seconds = 60.0;
		constexpr double lasting_seconds = 300.0;
		constexpr int revived_hp = 40;
		constexpr std::size_t flagged_in_the_list = 2;
		constexpr std::size_t one_survivor = 1;
		const status_source from_caster{caster_id, 0, 0, 0};

		status_effect_definition shield;
		shield.id = defense_shield_status_id;
		shield.internal_name = "defense_shield";
		shield.positive = true;
		status_effect_definition poison;
		poison.id = poison_status_id;
		poison.internal_name = "poison";
		poison.default_tick_ms = tick_ms;
		status_effect_definition lasting_mark;
		lasting_mark.id = lasting_mark_status_id;
		lasting_mark.internal_name = "lasting_mark";
		lasting_mark.default_tick_ms = tick_ms;
		lasting_mark.persists_through_death = true;
		status_effect_definition lasting_ward;
		lasting_ward.id = lasting_ward_status_id;
		lasting_ward.internal_name = "lasting_ward";
		lasting_ward.positive = true;
		lasting_ward.persists_through_death = true;
		const std::array catalog{&shield, &poison, &lasting_mark, &lasting_ward};
		const std::function<const status_effect_definition*(int)> status_of =
			[&catalog](int status_effect_id) -> const status_effect_definition*
		{
			for (const status_effect_definition* row : catalog)
			{
				if (row->id == status_effect_id)
				{
					return row;
				}
			}
			return nullptr; // the catalog holds no such row - the vanished status's case
		};

		// the list a victim carries at its death: two that die with it, one whose catalog row went away, and the two
		// flagged survivors - interleaved, so the shed has to keep the survivors in order rather than find them in front
		const auto afflict = [&](std::vector<active_status>& statuses)
		{
			statuses.clear();
			statuses.push_back(fresh_active_status(poison_status_id, poison_magnitude, now + poison_seconds,
			                                       status_tick_seconds_of(tick_ms), from_caster, now));
			statuses.push_back(fresh_active_status(lasting_mark_status_id, lasting_mark_magnitude,
			                                       now + lasting_seconds, status_tick_seconds_of(tick_ms), from_caster,
			                                       now));
			statuses.push_back(fresh_active_status(defense_shield_status_id, 0, now + shield_seconds,
			                                       status_tick_seconds_of(0), from_caster, now));
			statuses.push_back(fresh_active_status(vanished_status_id, 0, now + shield_seconds,
			                                       status_tick_seconds_of(0), from_caster, now));
			statuses.push_back(fresh_active_status(lasting_ward_status_id, 0, status_indefinite_expiry,
			                                       status_tick_seconds_of(0), from_caster, now));
		};
		const auto holds_only_the_flagged = [&](const std::vector<active_status>& statuses)
		{
			return statuses.size() == flagged_in_the_list && statuses[0].status_effect_id == lasting_mark_status_id &&
			       statuses[1].status_effect_id == lasting_ward_status_id;
		};

		// --- THE RULE ---
		check(!status_survives_death(&poison) && !status_survives_death(&shield),
		      "death: a status whose row leaves persists_through_death at 0 does not survive - every row seeded today");
		check(status_survives_death(&lasting_mark) && status_survives_death(&lasting_ward),
		      "death: A STATUS FLAGGED persists_through_death SURVIVES, periodic or not");
		check(!status_survives_death(status_of(vanished_status_id)),
		      "death: a status whose catalog row went away does not survive - death clears whatever it cannot prove "
		      "exempt");

		// Every death path, by name: each reaches kill_player or kill_creature through apply_health_delta, which sheds
		// the victim's own list; driven per victim kind (the debug kill is player-only).
		const std::array paths{
			death_path{false, "death: MELEE on a player (handle_attack, creature_attack -> apply_health_delta -> "
			                  "kill_player) sheds the unflagged statuses and keeps both flagged ones in order"},
			death_path{true, "death: MELEE on a creature (handle_attack, creature_attack_creature -> "
			                 "apply_health_delta -> kill_creature) sheds the unflagged statuses and keeps both flagged "
			                 "ones in order"},
			death_path{false, "death: a SPELL BEAT on a player (apply_spell_beat -> apply_health_delta -> kill_player) "
			                  "sheds the unflagged statuses and keeps both flagged ones in order"},
			death_path{true, "death: a SPELL BEAT on a creature (apply_spell_beat -> apply_health_delta -> "
			                 "kill_creature) sheds the unflagged statuses and keeps both flagged ones in order"},
			death_path{false, "death: a FIELD TICK on a player (apply_field_cell_tick -> apply_health_delta -> "
			                  "kill_player) sheds the unflagged statuses and keeps both flagged ones in order"},
			death_path{true, "death: a FIELD TICK on a creature (apply_field_cell_tick -> apply_health_delta -> "
			                 "kill_creature) sheds the unflagged statuses and keeps both flagged ones in order"},
			death_path{false, "death: a STATUS TICK on a player (tick_status_effects -> apply_health_delta -> "
			                  "kill_player) sheds the unflagged statuses and keeps both flagged ones in order"},
			death_path{true, "death: a STATUS TICK on a creature (tick_status_effects -> apply_health_delta -> "
			                 "kill_creature) sheds the unflagged statuses and keeps both flagged ones in order"},
			death_path{false, "death: the DEBUG KILL (handle_debug_kill -> apply_health_delta -> kill_player) sheds the "
			                  "unflagged statuses and keeps both flagged ones in order"},
		};
		for (const death_path& path : paths)
		{
			client_session victim_player{hb::shared::net::connection(hb::shared::net::tcp_socket{})};
			npc victim_creature;
			std::vector<active_status>& statuses = path.creature ? victim_creature.statuses : victim_player.statuses;
			afflict(statuses);
			const bool changed = shed_statuses_at_death(statuses, status_of);
			check(changed && holds_only_the_flagged(statuses), path.what);
		}

		// The broadcast after a death carries exactly the surviving set (kills announce through
		// broadcast_status_effects over the shed list).
		client_session fallen{hb::shared::net::connection(hb::shared::net::tcp_socket{})};
		fallen.entity.set_id(player_id);
		afflict(fallen.statuses);
		const bool fallen_changed = shed_statuses_at_death(fallen.statuses, status_of);
		const std::optional<hb::shared::net::entity_status_effects> announced =
			hb::shared::net::entity_status_effects::deserialize(
				build_status_effects(player_id, fallen.statuses, now).serialize());
		check(fallen_changed && holds_only_the_flagged(fallen.statuses) && announced.has_value() &&
		          announced->object_id == player_id && announced->statuses.size() == flagged_in_the_list &&
		          announced->statuses[0].status_effect_id == lasting_mark_status_id &&
		          announced->statuses[0].magnitude == lasting_mark_magnitude &&
		          announced->statuses[0].tick_ms == static_cast<std::uint32_t>(tick_ms) &&
		          announced->statuses[1].status_effect_id == lasting_ward_status_id &&
		          announced->statuses[1].remaining_ms == 0u,
		      "death: THE BROADCAST AFTER A DEATH CARRIES EXACTLY THE SURVIVING SET - parsed back, the two flagged "
		      "statuses and nothing else, the periodic one still stating its magnitude and tick and the indefinite one "
		      "no clock");

		std::vector<active_status> ordinary;
		ordinary.push_back(fresh_active_status(poison_status_id, poison_magnitude, now + poison_seconds,
		                                       status_tick_seconds_of(tick_ms), from_caster, now));
		ordinary.push_back(fresh_active_status(defense_shield_status_id, 0, now + shield_seconds,
		                                       status_tick_seconds_of(0), from_caster, now));
		const bool ordinary_changed = shed_statuses_at_death(ordinary, status_of);
		const std::optional<hb::shared::net::entity_status_effects> announced_empty =
			hb::shared::net::entity_status_effects::deserialize(
				build_status_effects(creature_id, ordinary, now).serialize());
		check(ordinary_changed && ordinary.empty() && announced_empty.has_value() && announced_empty->statuses.empty(),
		      "death: with nothing flagged - every row seeded today - a death empties the set and announces the empty "
		      "list, which is what a client drops every body visual on");

		std::vector<active_status> bare;
		std::vector<active_status> only_flagged;
		only_flagged.push_back(fresh_active_status(lasting_ward_status_id, 0, status_indefinite_expiry,
		                                           status_tick_seconds_of(0), from_caster, now));
		check(!shed_statuses_at_death(bare, status_of) && !shed_statuses_at_death(only_flagged, status_of) &&
		          only_flagged.size() == one_survivor,
		      "death: a death that sheds nothing reports no change - a bare body and one holding only survivors announce "
		      "nothing their observers do not already hold");

		// --- A CORPSE TAKES NO TICK FROM A SURVIVOR, AND ITS CLOCK RUNS ON ---
		fallen.dead = true;
		fallen.current_hp = 0;
		npc carcass;
		carcass.dead = true;
		check(!player_takes_status_ticks(fallen) && !creature_takes_status_ticks(carcass),
		      "death: A CORPSE TAKES NO TICK from a status that survived its death, player or creature - a tick paid at 0 "
		      "hp would read as a second kill");
		bool clock_runs = false;
		if (!fallen.statuses.empty())
		{
			active_status& mark = fallen.statuses.front();
			const double due_at = mark.next_tick_at;
			clock_runs = status_tick_comes_due(mark, due_at) && mark.next_tick_at > due_at;
		}
		check(clock_runs,
		      "death: the survivor's tick still comes due on the corpse and its clock moves on - the sweep refuses the "
		      "payment, not the schedule");

		// A revive starts from that set: revive_player and revive_player_in_place
		// clear the dead flag and set the pool but never touch the list.
		fallen.dead = false;
		fallen.current_hp = revived_hp;
		check(holds_only_the_flagged(fallen.statuses) && player_takes_status_ticks(fallen),
		      "death: A REVIVE STARTS FROM THAT SET - the body stands up holding exactly the survivors, and their ticks "
		      "resume (the two revives touch no status: read, not driven)");

		return check.ok();
	}

	bool world_runtime::self_test_character_presence()
	{
		hb::shared::util::self_test_checks check;

		namespace net = hb::shared::net;
		using net::character_presence;

		// the field widths the contract names, so each expected size reads as the sum of its fields
		constexpr std::size_t message_id_bytes = 2;
		constexpr std::size_t u8_bytes = 1;
		constexpr std::size_t u32_bytes = 4;
		constexpr std::size_t u64_bytes = 8;
		constexpr std::size_t request_bytes = message_id_bytes + u32_bytes + u64_bytes + u64_bytes; // 22
		constexpr std::size_t response_bytes = message_id_bytes + u32_bytes + u8_bytes;             // 7

		// values wide enough that a field read at the wrong width, or in the wrong order, cannot round-trip
		constexpr std::uint32_t query_id = 0xA1B2'C3D4;
		constexpr std::uint64_t account_id = 0x0102'0304'0506'0708;
		constexpr std::uint64_t character_id = 0x1112'1314'1516'1718;

		const net::character_presence_request request{
			.query_id = query_id, .account_id = account_id, .character_id = character_id};
		net::message request_message = request.serialize();
		check(request_message.payload.size() == request_bytes,
		      "presence wire: character_presence_request is 22 bytes (id + u32 query_id + u64 account + u64 character)");
		const std::optional<net::character_presence_request> request_back =
			net::character_presence_request::deserialize(request_message);
		check(request_back.has_value() && request_back->query_id == query_id && request_back->account_id == account_id &&
		          request_back->character_id == character_id,
		      "presence wire: character_presence_request round-trips every field in order");
		request_message.payload.pop_back();
		check(!net::character_presence_request::deserialize(request_message).has_value(),
		      "presence wire: a truncated request is refused, never read as a partial character id");

		for (const character_presence presence :
		     {character_presence::absent, character_presence::in_world, character_presence::entering})
		{
			const net::character_presence_response response{.query_id = query_id, .presence = presence};
			net::message response_message = response.serialize();
			const std::optional<net::character_presence_response> response_back =
				net::character_presence_response::deserialize(response_message);
			check(response_message.payload.size() == response_bytes && response_back.has_value() &&
			          response_back->query_id == query_id && response_back->presence == presence,
			      "presence wire: character_presence_response is 7 bytes and round-trips query id and presence");
			response_message.payload.pop_back();
			check(!net::character_presence_response::deserialize(response_message).has_value(),
			      "presence wire: a truncated response is refused - the login server then refuses the delete");
		}
		check(net::character_presence_response{}.presence == character_presence::in_world,
		      "presence wire: a default response says in_world - the value that refuses a delete");

		// THE IDS AND THE BLOCK. A preload is not a game message and neither are these; a client that sends one is
		// refused by is_interserver_message before any handler sees it, so the block's edges are what is pinned.
		constexpr std::uint16_t first_game_id_after_block = 0x0200;
		check(static_cast<int>(net::message_id::character_presence_request) == 0x0103 &&
		          static_cast<int>(net::message_id::character_presence_response) == 0x0104,
		      "presence wire: ids 0x0103 / 0x0104 hold their frozen values");
		check(net::is_interserver_message(net::message_id::preload_request) &&
		          net::is_interserver_message(net::message_id::preload_cancel) &&
		          net::is_interserver_message(net::message_id::character_presence_request) &&
		          net::is_interserver_message(net::message_id::character_presence_response),
		      "presence wire: every login <-> world message is inside the inter-server block");
		check(!net::is_interserver_message(net::message_id::spell_learn_request) &&
		          !net::is_interserver_message(net::message_id::delete_character_request) &&
		          !net::is_interserver_message(static_cast<net::message_id>(net::interserver_message_id_first - 1)) &&
		          !net::is_interserver_message(static_cast<net::message_id>(first_game_id_after_block)),
		      "presence wire: the block's edges are exclusive - 0x00FF and 0x0200 are not inter-server, and no client "
		      "message is");

		// THE VERDICT. Four rows, and the one that matters is the first: a session and a reservation can both hold
		// for the instant between a claim and the erase of its pending entry, and "in the world" must win.
		check(presence_verdict(true, true) == character_presence::in_world,
		      "presence verdict: an entered session wins over a reservation");
		check(presence_verdict(true, false) == character_presence::in_world, "presence verdict: entered -> in_world");
		check(presence_verdict(false, true) == character_presence::entering, "presence verdict: reserved -> entering");
		check(presence_verdict(false, false) == character_presence::absent,
		      "presence verdict: neither -> absent, the only answer that lets a delete through");

		// the reservation table's half of the question, on the real pending_entries
		constexpr std::int64_t reserved_character = 41;
		constexpr std::int64_t other_character = 42;
		pending_entries pending;
		pending_entry entry;
		entry.ticket = "presence";
		entry.account_id = 1;
		entry.character_id = reserved_character;
		entry.deadline_seconds = 100.0;
		pending.reserve(entry);
		check(pending.has_character(reserved_character) && !pending.has_character(other_character),
		      "presence verdict: pending_entries answers by character id, and only for the reserved one");
		pending.cancel("presence");
		check(!pending.has_character(reserved_character), "presence verdict: a cancelled reservation no longer counts");

		return check.ok();
	}

	bool world_runtime::self_test_cache_update_batch()
	{
		hb::shared::util::self_test_checks check;

		namespace net = hb::shared::net;
		constexpr std::uint16_t first_resource = 3;
		constexpr std::uint16_t second_resource = 7;
		constexpr std::uint64_t first_hash = 0x1122334455667788ull;
		constexpr std::uint64_t second_hash = 0x99aabbccddeeff00ull;
		constexpr std::size_t message_id_bytes = 2;

		check(static_cast<int>(net::message_id::cache_update_batch) == 0x00C9,
		      "cache_update_batch wire: id 0x00C9");

		net::cache_update first{.resource = first_resource, .server_hash = first_hash, .bytes = {1, 2, 3}};
		net::cache_update second{.resource = second_resource, .server_hash = second_hash, .bytes = {}};
		net::cache_update_batch batch;
		batch.updates = {first, second};
		const net::message wire = batch.serialize();

		// each entry is byte-identical to a cache_update body (its payload past the message id)
		const net::message single_first = first.serialize();
		const net::message single_second = second.serialize();
		std::vector<std::uint8_t> expected = {static_cast<std::uint8_t>(net::message_id::cache_update_batch), 0, 2, 0};
		expected.insert(expected.end(), single_first.payload.begin() + message_id_bytes, single_first.payload.end());
		expected.insert(expected.end(), single_second.payload.begin() + message_id_bytes, single_second.payload.end());
		check(wire.payload == expected, "cache_update_batch wire: u16 count, then cache_update bodies verbatim");

		const std::optional<net::cache_update_batch> back = net::cache_update_batch::deserialize(wire);
		check(back.has_value() && back->updates.size() == 2 && back->updates[0].resource == first_resource &&
		          back->updates[0].server_hash == first_hash && back->updates[0].bytes == first.bytes &&
		          back->updates[1].resource == second_resource && back->updates[1].bytes.empty(),
		      "cache_update_batch round trip keeps every entry");

		net::message truncated = wire;
		truncated.payload.pop_back();
		truncated.payload.pop_back();
		check(!net::cache_update_batch::deserialize(truncated).has_value(),
		      "cache_update_batch: a count past the payload's end is refused");
		return check.ok();
	}

	bool world_runtime::self_test_cache_ledger_wire()
	{
		hb::shared::util::self_test_checks check;

		namespace net = hb::shared::net;
		constexpr std::uint16_t first_resource = 3;
		constexpr std::uint16_t second_resource = 18;
		constexpr std::uint64_t first_hash = 0x1122334455667788ull;
		constexpr std::uint64_t second_hash = 0x99aabbccddeeff00ull;
		constexpr std::size_t message_id_bytes = 2;
		constexpr std::size_t length_prefix_bytes = 2;
		constexpr std::uint16_t past_the_last_resource = static_cast<std::uint16_t>(net::cache_resource::id_end);

		check(static_cast<int>(net::message_id::cache_ledger_request) == 0x00CA &&
		          static_cast<int>(net::message_id::cache_ledger) == 0x00CB,
		      "cache ledger wire: ids 0x00CA and 0x00CB");

		net::cache_ledger_request request;
		request.locale = "enUS";
		const net::message request_wire = request.serialize();
		check(request_wire.payload.size() == message_id_bytes + length_prefix_bytes + request.locale.size(),
		      "cache ledger wire: the request is the id, then the locale string (u16 length + bytes)");
		const std::optional<net::cache_ledger_request> request_back = net::cache_ledger_request::deserialize(request_wire);
		net::message request_short = request_wire;
		request_short.payload.pop_back();
		check(request_back.has_value() && request_back->locale == request.locale &&
		          !net::cache_ledger_request::deserialize(request_short).has_value(),
		      "cache ledger wire: the request round trips and a truncated one is refused");

		net::cache_ledger ledger;
		ledger.locale = "enUS";
		ledger.resources = {{first_resource, first_hash}, {second_resource, second_hash}};
		const net::message wire = ledger.serialize();
		const std::size_t expected_size = message_id_bytes + length_prefix_bytes + ledger.locale.size() +
		                                  sizeof(std::uint8_t) + 2 * net::cache_ledger::entry_fixed_size;
		check(wire.payload.size() == expected_size, "cache ledger wire: id, locale string, u8 count, then u16 + u64 per entry");
		const std::optional<net::cache_ledger> back = net::cache_ledger::deserialize(wire);
		check(back.has_value() && back->locale == ledger.locale && back->resources.size() == 2 &&
		          back->resources[0].resource == first_resource && back->resources[0].hash == first_hash &&
		          back->resources[1].resource == second_resource && back->resources[1].hash == second_hash,
		      "cache ledger wire: a round trip keeps every entry");

		net::message truncated = wire;
		truncated.payload.pop_back();
		check(!net::cache_ledger::deserialize(truncated).has_value(), "cache ledger wire: a truncation is refused");

		net::cache_ledger duplicate = ledger;
		duplicate.resources[1].resource = first_resource;
		check(!net::cache_ledger::deserialize(duplicate.serialize()).has_value(),
		      "cache ledger wire: a repeated resource id is refused");
		net::cache_ledger zero_id = ledger;
		zero_id.resources[0].resource = 0;
		net::cache_ledger beyond = ledger;
		beyond.resources[0].resource = past_the_last_resource;
		check(!net::cache_ledger::deserialize(zero_id.serialize()).has_value() &&
		          !net::cache_ledger::deserialize(beyond.serialize()).has_value(),
		      "cache ledger wire: an id outside the resources is refused");

		net::cache_ledger over_cap;
		over_cap.locale = ledger.locale;
		for (std::size_t i = 0; i <= net::max_cache_resources; ++i)
		{
			over_cap.resources.push_back({first_resource, first_hash});
		}
		bool thrown = false;
		try
		{
			static_cast<void>(over_cap.serialize());
		}
		catch (const std::length_error&)
		{
			thrown = true;
		}
		// the same bytes with the count forced over the cap are refused on read
		net::message forged = wire;
		forged.payload[message_id_bytes + length_prefix_bytes + ledger.locale.size()] =
			static_cast<std::uint8_t>(net::max_cache_resources + 1);
		check(thrown && !net::cache_ledger::deserialize(forged).has_value(),
		      "cache ledger wire: a send over the cap throws and a read over the cap is refused");
		return check.ok();
	}

	bool world_runtime::self_test_cache_sync_split()
	{
		hb::shared::util::self_test_checks check;

		namespace net = hb::shared::net;
		// the HB-0555 shape: a cold client's ~75 KB answer, six resources of 12.5 KB, plus one unchanged
		constexpr std::size_t changed_count = 6;
		constexpr std::size_t blob_bytes = 12'600;
		constexpr std::uint16_t unchanged_resource = 99;
		net::cache_sync_response whole;
		for (std::size_t i = 0; i < changed_count; ++i)
		{
			net::cache_sync_response::entry entry;
			entry.resource = static_cast<std::uint16_t>(i);
			entry.changed = true;
			entry.server_hash = i;
			entry.bytes.assign(blob_bytes, static_cast<std::uint8_t>(i));
			whole.resources.push_back(std::move(entry));
		}
		whole.resources.push_back(net::cache_sync_response::entry{.resource = unchanged_resource});
		check(whole.serialize().payload.size() > net::max_payload_size, "cache_sync split: the fixture is over the cap");

		const std::vector<net::cache_sync_response> parts = split_cache_sync_response(whole);
		std::vector<std::uint16_t> seen;
		bool all_under = parts.size() > 1;
		bool bytes_kept = true;
		for (const net::cache_sync_response& part : parts)
		{
			const net::message wire = part.serialize();
			all_under = all_under && wire.payload.size() <= net::max_payload_size;
			const std::optional<net::cache_sync_response> back = net::cache_sync_response::deserialize(wire);
			if (!back.has_value())
			{
				bytes_kept = false;
				continue;
			}
			for (const net::cache_sync_response::entry& entry : back->resources)
			{
				seen.push_back(entry.resource);
				const bool expect_bytes = entry.resource != unchanged_resource;
				bytes_kept = bytes_kept && (expect_bytes ? entry.bytes.size() == blob_bytes : entry.bytes.empty());
			}
		}
		check(all_under, "cache_sync split: several parts, each under the payload cap");
		std::vector<std::uint16_t> asked;
		for (const net::cache_sync_response::entry& entry : whole.resources)
		{
			asked.push_back(entry.resource);
		}
		std::ranges::sort(seen);
		std::ranges::sort(asked);
		check(seen == asked, "cache_sync split: every resource rides exactly once");
		check(bytes_kept, "cache_sync split: each part round-trips with its bytes intact");

		// a resource over the cap on its own is left out (logged), the rest still go
		net::cache_sync_response oversized;
		oversized.resources.push_back(
			net::cache_sync_response::entry{.resource = 1, .changed = true, .bytes = std::vector<std::uint8_t>(net::max_payload_size)});
		oversized.resources.push_back(net::cache_sync_response::entry{.resource = unchanged_resource});
		const std::vector<net::cache_sync_response> left = split_cache_sync_response(oversized);
		check(left.size() == 1 && left.front().resources.size() == 1 &&
		          left.front().resources.front().resource == unchanged_resource,
		      "cache_sync split: an over-cap resource is dropped by name, the others sent");
		return check.ok();
	}

	bool world_runtime::self_test_interserver_hello()
	{
		hb::shared::util::self_test_checks check;

		namespace net = hb::shared::net;

		constexpr std::size_t message_id_bytes = 2;
		constexpr std::size_t u8_bytes = 1;
		constexpr std::size_t hello_bytes =
			message_id_bytes + net::schema_library_hash_size + net::client_build_token_size; // 90
		constexpr std::size_t response_bytes =
			message_id_bytes + u8_bytes + net::schema_library_hash_size + net::client_build_token_size; // 91
		// Both servers share one identity; a fixed window keeps the test off the clock.
		const net::build_identity identity{.build_id = 0x00050006, .seed = 0xabcdef0123456789ULL};
		const net::build_identity other_seed{.build_id = identity.build_id, .seed = identity.seed ^ 1};
		constexpr std::uint32_t window = 29000000;
		constexpr std::uint32_t skew_past = static_cast<std::uint32_t>(net::build_proof_window_tolerance) + 1;
		const net::client_build_token login_token = net::make_build_token(identity, window, net::interserver_hello::id);
		const net::client_build_token world_token =
			net::make_build_token(identity, window, net::interserver_hello_response::id);
		const net::client_build_token other_build = net::make_build_token(other_seed, window, net::interserver_hello::id);

		// two well-formed hashes that differ, and the malformed shapes a peer could send
		const std::string world_hash(net::schema_library_hash_size, 'a');
		const std::string other_hash(net::schema_library_hash_size, 'b');
		const std::string uppercase_hash(net::schema_library_hash_size, 'A');
		const std::string short_hash(net::schema_library_hash_size - 1, 'a');

		check(static_cast<int>(net::message_id::interserver_hello) == 0x0105 &&
		          static_cast<int>(net::message_id::interserver_hello_response) == 0x0106 &&
		          net::is_interserver_message(net::message_id::interserver_hello) &&
		          net::is_interserver_message(net::message_id::interserver_hello_response),
		      "schema hello wire: ids 0x0105 / 0x0106 hold their values inside the inter-server block");

		net::message hello_message = net::interserver_hello{.schema_hash = world_hash, .build = login_token}.serialize();
		const std::optional<net::interserver_hello> hello_back = net::interserver_hello::deserialize(hello_message);
		check(hello_message.payload.size() == hello_bytes && hello_back.has_value() &&
		          hello_back->schema_hash == world_hash && hello_back->build == login_token,
		      "schema hello wire: interserver_hello is 90 bytes and round-trips the whole hash and build token");
		hello_message.payload.pop_back();
		check(!net::interserver_hello::deserialize(hello_message).has_value(),
		      "schema hello wire: a truncated hello is refused");

		const net::interserver_hello_response response{.verdict = net::interserver_verdict::accepted,
		                                               .schema_hash = world_hash,
		                                               .build = world_token};
		net::message response_message = response.serialize();
		const std::optional<net::interserver_hello_response> response_back =
			net::interserver_hello_response::deserialize(response_message);
		check(response_message.payload.size() == response_bytes && response_back.has_value() &&
		          response_back->verdict == net::interserver_verdict::accepted && response_back->schema_hash == world_hash &&
		          response_back->build == world_token,
		      "schema hello wire: interserver_hello_response is 91 bytes and round-trips verdict, hash and build token");
		response_message.payload.pop_back();
		check(!net::interserver_hello_response::deserialize(response_message).has_value(),
		      "schema hello wire: a truncated response is refused");
		check(net::interserver_hello_response{}.verdict == net::interserver_verdict::refused_schema_mismatch,
		      "schema hello wire: a default response refuses");

		// THE WORLD'S VERDICT. It always answers with its own hash, so the login server can name both.
		// Debug never enforces the build gate, so the schema checks run with it off and the gate checks force it on.
		const auto answer = [&](const net::interserver_hello& hello, std::string_view hash, bool enforced = false)
		{
			const net::build_check login_check =
				net::check_build_token(hello.build, net::interserver_hello::id, identity, window, enforced);
			return net::answer_interserver_hello(hello, hash, login_check, world_token);
		};
		const net::interserver_hello_response agreed = answer({.schema_hash = world_hash}, world_hash);
		check(agreed.verdict == net::interserver_verdict::accepted && agreed.schema_hash == world_hash,
		      "schema hello verdict: equal hashes are accepted");
		const net::interserver_hello_response mismatched = answer({.schema_hash = other_hash}, world_hash);
		check(mismatched.verdict == net::interserver_verdict::refused_schema_mismatch &&
		          mismatched.schema_hash == world_hash,
		      "schema hello verdict: a mismatch is refused and carries the world's hash");
		for (const std::string& malformed : {uppercase_hash, short_hash, std::string()})
		{
			check(answer({.schema_hash = malformed}, malformed).verdict ==
			          net::interserver_verdict::refused_schema_mismatch,
			      "schema hello verdict: a malformed hash is refused even when both sides send the same bytes");
		}

		// HB-0573: the build gate on the link. Enforced: the login server's proof must verify for 0x0105; the accept
		// carries the world's proof for 0x0106, a refusal a zeroed token.
		const net::interserver_hello_response build_ok =
			answer({.schema_hash = world_hash, .build = login_token}, world_hash, true);
		const net::interserver_hello_response build_bad =
			answer({.schema_hash = world_hash, .build = other_build}, world_hash, true);
		check(build_ok.verdict == net::interserver_verdict::accepted && build_ok.build == world_token,
		      "build gate link: a verifying proof is accepted and the world answers with its own");
		check(build_bad.verdict == net::interserver_verdict::refused_build_mismatch &&
		          build_bad.build == net::client_build_token{},
		      "build gate link: a different seed is refused and the refusal carries a zeroed token");
		check(answer({.schema_hash = world_hash, .build = world_token}, world_hash, true).verdict ==
		          net::interserver_verdict::refused_build_mismatch,
		      "build gate link: a proof made for 0x0106 does not pass as a hello (0x0105)");
		check(answer({.schema_hash = world_hash,
		              .build = net::make_build_token(identity, window + skew_past, net::interserver_hello::id)},
		             world_hash, true)
		              .verdict == net::interserver_verdict::refused_build_mismatch &&
		          answer({.schema_hash = world_hash,
		                  .build = net::make_build_token(identity, window + 1, net::interserver_hello::id)},
		                 world_hash, true)
		                  .verdict == net::interserver_verdict::accepted,
		      "build gate link: a window off by one pairs, off by two refuses (no clock retry between servers)");
		check(answer({.schema_hash = world_hash}, world_hash, true).verdict ==
		          net::interserver_verdict::refused_build_mismatch,
		      "build gate link: a zero token is refused when enforced");
		check(answer({.schema_hash = world_hash, .build = other_build}, world_hash, false).verdict ==
		          net::interserver_verdict::accepted,
		      "build gate link: Debug (not enforced) pairs freely");
		check(answer({.schema_hash = other_hash, .build = other_build}, world_hash, true).verdict ==
		          net::interserver_verdict::refused_schema_mismatch,
		      "build gate link: a schema mismatch is reported as such first");
		check(static_cast<int>(net::interserver_verdict::refused_build_mismatch) == 2,
		      "build gate link: refused_build_mismatch holds its number");

		// THE LOGIN SERVER'S CHECK. An accept is not taken on the world's word: the echoed hash must equal ours.
		const auto accepted = [&](const net::interserver_hello_response& reply, std::string_view hash,
		                          bool enforced = false)
		{
			const net::build_check world_check =
				net::check_build_token(reply.build, net::interserver_hello_response::id, identity, window, enforced);
			return net::interserver_hello_accepted(reply, hash, world_check);
		};
		check(accepted(agreed, world_hash), "schema hello check: an agreed verdict is taken");
		check(!accepted(mismatched, other_hash), "schema hello check: a refusal is a refusal");
		check(!accepted(net::interserver_hello_response{.verdict = net::interserver_verdict::accepted,
		                                                .schema_hash = other_hash},
		                world_hash),
		      "schema hello check: an accept echoing a different hash is refused");
		constexpr std::uint8_t unknown_verdict = 7;
		check(!accepted(net::interserver_hello_response{.verdict = static_cast<net::interserver_verdict>(unknown_verdict),
		                                                .schema_hash = world_hash},
		                world_hash),
		      "schema hello check: an unknown verdict byte is a refusal");
		check(accepted(build_ok, world_hash, true) &&
		          !accepted(net::interserver_hello_response{.verdict = net::interserver_verdict::accepted,
		                                                    .schema_hash = world_hash},
		                    world_hash, true),
		      "build gate link: the login server wants the world's proof to verify when enforced");
		check(!accepted(net::interserver_hello_response{.verdict = net::interserver_verdict::accepted,
		                                                .schema_hash = world_hash,
		                                                .build = net::make_build_token(
		                                                    other_seed, window, net::interserver_hello_response::id)},
		                world_hash, true) &&
		          !accepted(net::interserver_hello_response{.verdict = net::interserver_verdict::accepted,
		                                                    .schema_hash = world_hash,
		                                                    .build = login_token},
		                    world_hash, true),
		      "build gate link: an accept with another seed's proof, or the hello's own proof echoed, is refused");
		check(net::printable_schema_hash(world_hash) == world_hash &&
		          net::printable_schema_hash(uppercase_hash) != uppercase_hash,
		      "schema hello log: a well-formed hash is logged as-is, a malformed one never is");

		return check.ok();
	}

	bool world_runtime::self_test_build_gate()
	{
		hb::shared::util::self_test_checks check;

		namespace net = hb::shared::net;

		// HMAC-SHA256 against RFC 4231 test cases 1-4 and 6 (6: a key longer than the block is hashed first).
		const auto hex = [](std::span<const std::uint8_t> bytes)
		{
			std::string text;
			for (const std::uint8_t byte : bytes)
			{
				text += std::format("{:02x}", byte);
			}
			return text;
		};
		const auto text_bytes = [](std::string_view text)
		{ return std::vector<std::uint8_t>(text.begin(), text.end()); };
		constexpr std::size_t rfc_short_key_bytes = 20;
		constexpr std::size_t rfc_data_bytes = 50;
		constexpr std::size_t rfc_counting_key_bytes = 25;
		constexpr std::size_t rfc_long_key_bytes = 131;
		std::vector<std::uint8_t> counting_key(rfc_counting_key_bytes);
		for (std::size_t index = 0; index < counting_key.size(); ++index)
		{
			counting_key[index] = static_cast<std::uint8_t>(index + 1);
		}
		using hb::shared::password::hmac_sha256;
		check(hex(hmac_sha256(std::vector<std::uint8_t>(rfc_short_key_bytes, 0x0b), text_bytes("Hi There"))) ==
		              "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7" &&
		          hex(hmac_sha256(text_bytes("Jefe"), text_bytes("what do ya want for nothing?"))) ==
		              "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843" &&
		          hex(hmac_sha256(std::vector<std::uint8_t>(rfc_short_key_bytes, 0xaa),
		                          std::vector<std::uint8_t>(rfc_data_bytes, 0xdd))) ==
		              "773ea91e36800e46854db8ebd09181a72959098b3ef8c122d9635514ced565fe" &&
		          hex(hmac_sha256(counting_key, std::vector<std::uint8_t>(rfc_data_bytes, 0xcd))) ==
		              "82558a389a443c0ea4cc819899f2083a85f0faa3e578f8077a2e3ff46729665b" &&
		          hex(hmac_sha256(std::vector<std::uint8_t>(rfc_long_key_bytes, 0xaa),
		                          text_bytes("Test Using Larger Than Block-Size Key - Hash Key First"))) ==
		              "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54",
		      "build proof: HMAC-SHA256 matches RFC 4231 test cases 1, 2, 3, 4 and 6");

		// The proof is the digest's first 16 bytes over (tag, Build ID, window, message id), keyed by the seed LE.
		const net::build_identity ours{.build_id = 0x00070008, .seed = 0x0102030405060708ULL};
		const net::build_identity other_seed{.build_id = ours.build_id, .seed = ours.seed + 1};
		const net::build_identity other_id{.build_id = ours.build_id + 1, .seed = ours.seed};
		constexpr std::uint32_t window = 29000000; // fixed, so the test never depends on the clock
		constexpr std::uint32_t skew_past = static_cast<std::uint32_t>(net::build_proof_window_tolerance) + 1;
		{
			const std::vector<std::uint8_t> key = {0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01};
			std::vector<std::uint8_t> text = text_bytes(net::build_proof_domain_tag);
			const std::vector<std::uint8_t> tail = {0x08, 0x00, 0x07, 0x00, 0x40, 0x81, 0xba, 0x01, 0x20, 0x00};
			text.insert(text.end(), tail.begin(), tail.end());
			const auto digest = hmac_sha256(key, text);
			const net::build_proof proof = net::compute_build_proof(ours.seed, ours.build_id, window,
			                                                        net::message_id::login_request);
			check(static_cast<int>(net::message_id::login_request) == 0x0020 &&
			          std::equal(proof.begin(), proof.end(), digest.begin()),
			      "build proof: the HMAC message is tag || Build ID LE || window LE || message id LE, key = seed LE");
		}

		// The gate's three checks in their order.
		const auto token = [&](const net::build_identity& who, std::uint32_t at, net::message_id id)
		{ return std::optional<net::client_build_token>(net::make_build_token(who, at, id)); };
		const auto verdict = [&](const std::optional<net::client_build_token>& theirs, bool enforced = true)
		{ return net::check_build_token(theirs, net::message_id::login_request, ours, window, enforced); };
		const net::message_id login_id = net::message_id::login_request;
		check(verdict(token(ours, window, login_id)).admitted() &&
		          verdict(token(ours, window + 1, login_id)).admitted() &&
		          verdict(token(ours, window - 1, login_id)).admitted(),
		      "build gate: our proof round-trips, at our window and one either side");
		check(verdict(std::nullopt).result == net::build_check_result::absent &&
		          verdict(token(other_id, window, login_id)).result == net::build_check_result::build_differs &&
		          verdict(token(other_seed, window, login_id)).result == net::build_check_result::proof_differs &&
		          verdict(token(ours, window, net::message_id::enter_game_request)).result ==
		              net::build_check_result::proof_differs,
		      "build gate: no token, another Build ID, another seed and another message id are each refused");
		const net::build_check ahead = verdict(token(ours, window + skew_past, login_id));
		const net::build_check behind = verdict(token(ours, window - skew_past, login_id));
		check(ahead.clock_skew() && ahead.window_delta == 2 && behind.clock_skew() && behind.window_delta == -2,
		      "build gate: two windows off is clock_skew with the signed delta");
		check(verdict(token(other_seed, window + skew_past, login_id)).clock_skew() &&
		          verdict(token(other_id, window + skew_past, login_id)).result == net::build_check_result::build_differs,
		      "build gate: the Build ID is checked before the window, the window before the proof");
		check(verdict(std::nullopt, false).admitted() && verdict(token(other_seed, window, login_id), false).admitted() &&
		          verdict(token(ours, window + skew_past, login_id), false).admitted(),
		      "build gate: everything is admitted when not enforced");
#ifdef DEF_CLAUDE_TESTING
		check(!net::build_gate_enforced && net::local_build_identity().seed == 0,
		      "build gate: Debug does not enforce and keys its proof with seed 0");
#endif
		const std::uint32_t now_window = net::current_build_window();
		check(net::make_build_token(login_id).window == now_window &&
		          net::make_build_token(login_id, 3).window == now_window + 3 &&
		          net::make_build_token(login_id, -3).window == now_window - 3,
		      "build gate: make_build_token applies the session's window offset");

		// Each of the seven requests round-trips its token; legacy and 12-byte v1 bodies read as absent.
		const std::optional<net::client_build_token> sample = token(ours, window, login_id);
		const auto round_trip = [&](auto request, std::string_view label)
		{
			constexpr std::size_t v1_token_bytes = 12;
			request.build = sample;
			net::message with_token = request.serialize();
			const auto back = decltype(request)::deserialize(with_token);
			net::message legacy = with_token;
			legacy.payload.resize(legacy.payload.size() - net::client_build_token_size);
			const auto legacy_back = decltype(request)::deserialize(legacy);
			net::message v1 = legacy;
			v1.payload.insert(v1.payload.end(), v1_token_bytes, std::uint8_t{0x5a});
			const auto v1_back = decltype(request)::deserialize(v1);
			request.build.reset();
			check(back.has_value() && back->build == sample && legacy_back.has_value() && !legacy_back->build.has_value() &&
			          v1_back.has_value() && !v1_back->build.has_value() &&
			          request.serialize().payload.size() == legacy.payload.size(),
			      label);
		};
		round_trip(net::account_create_request{}, "build gate wire: account_create_request carries its token");
		round_trip(net::login_request{}, "build gate wire: login_request carries its token");
		round_trip(net::character_create_request{}, "build gate wire: character_create_request carries its token");
		round_trip(net::change_password_request{}, "build gate wire: change_password_request carries its token");
		round_trip(net::delete_character_request{}, "build gate wire: delete_character_request carries its token");
		round_trip(net::enter_game_request{}, "build gate wire: enter_game_request carries its token");
		round_trip(net::world_enter_request{}, "build gate wire: world_enter_request carries its token");

		// The token is 24 bytes little-endian: the Build ID, the window, then the 16 proof bytes.
		net::login_request probe;
		probe.build = sample;
		const net::message probe_message = probe.serialize();
		const std::size_t token_at = probe_message.payload.size() - net::client_build_token_size;
		constexpr std::size_t window_at = sizeof(std::uint32_t);
		constexpr std::size_t proof_at = window_at + sizeof(std::uint32_t);
		check(net::client_build_token_size == 24 && probe_message.payload[token_at] == 0x08 &&
		          probe_message.payload[token_at + 2] == 0x07 && probe_message.payload[token_at + window_at] == 0x40 &&
		          probe_message.payload[token_at + window_at + 1] == 0x81 &&
		          probe_message.payload[token_at + window_at + 3] == 0x01 &&
		          std::equal(sample->proof.begin(), sample->proof.end(), probe_message.payload.begin() +
		                                                                    static_cast<std::ptrdiff_t>(token_at + proof_at)),
		      "build gate wire: the token is 24 bytes, Build ID, window, then the proof, little-endian");

		// The result values hold their numbers (existing values unchanged; clock_skew right after build_mismatch).
		check(static_cast<int>(net::login_result::build_mismatch) == 3 &&
		          static_cast<int>(net::enter_game_result::build_mismatch) == 8 &&
		          static_cast<int>(net::world_enter_result::build_mismatch) == 3 &&
		          static_cast<int>(net::account_create_result::build_mismatch) == 4 &&
		          static_cast<int>(net::character_create_result::build_mismatch) == 6 &&
		          static_cast<int>(net::change_password_result::build_mismatch) == 4 &&
		          static_cast<int>(net::delete_character_result::build_mismatch) == 4,
		      "build gate wire: every build_mismatch result holds its number");
		check(static_cast<int>(net::login_result::clock_skew) == 4 &&
		          static_cast<int>(net::enter_game_result::clock_skew) == 9 &&
		          static_cast<int>(net::world_enter_result::clock_skew) == 4 &&
		          static_cast<int>(net::account_create_result::clock_skew) == 5 &&
		          static_cast<int>(net::character_create_result::clock_skew) == 7 &&
		          static_cast<int>(net::change_password_result::clock_skew) == 5 &&
		          static_cast<int>(net::delete_character_result::clock_skew) == 5,
		      "build gate wire: every clock_skew result holds its number");

		// server_window rides trailing on the seven responses, only with clock_skew.
		const auto window_tail = [&](auto response, auto skew, auto other, std::string_view label)
		{
			constexpr std::uint32_t sent_window = 0x01020304;
			response.server_window = sent_window;
			response.result = other;
			const net::message plain = response.serialize();
			response.result = skew;
			const net::message skewed = response.serialize();
			const auto back = decltype(response)::deserialize(skewed);
			const auto plain_back = decltype(response)::deserialize(plain);
			check(skewed.payload.size() == plain.payload.size() + sizeof(std::uint32_t) && back.has_value() &&
			          back->result == skew && back->server_window == sent_window && plain_back.has_value() &&
			          plain_back->server_window == 0,
			      label);
		};
		window_tail(net::account_create_response{}, net::account_create_result::clock_skew,
		            net::account_create_result::build_mismatch, "build gate wire: account_create_response server_window");
		window_tail(net::login_response{}, net::login_result::clock_skew, net::login_result::build_mismatch,
		            "build gate wire: login_response server_window");
		window_tail(net::character_create_response{}, net::character_create_result::clock_skew,
		            net::character_create_result::build_mismatch, "build gate wire: character_create_response server_window");
		window_tail(net::change_password_response{}, net::change_password_result::clock_skew,
		            net::change_password_result::build_mismatch, "build gate wire: change_password_response server_window");
		window_tail(net::delete_character_response{}, net::delete_character_result::clock_skew,
		            net::delete_character_result::build_mismatch, "build gate wire: delete_character_response server_window");
		window_tail(net::enter_game_response{}, net::enter_game_result::clock_skew, net::enter_game_result::build_mismatch,
		            "build gate wire: enter_game_response server_window");
		window_tail(net::world_enter_response{}, net::world_enter_result::clock_skew, net::world_enter_result::build_mismatch,
		            "build gate wire: world_enter_response server_window");

		// The log names the failed check and the delta; never a seed or a proof, and our Build ID never.
		const std::string by_seed = net::describe_build_refusal(token(other_seed, window, login_id),
		                                                        verdict(token(other_seed, window, login_id)));
		const std::string by_id = net::describe_build_refusal(token(other_id, window, login_id),
		                                                      verdict(token(other_id, window, login_id)));
		const std::string by_window = net::describe_build_refusal(token(ours, window + skew_past, login_id), ahead);
		const auto leaks = [&](const std::string& text, const net::build_identity& who)
		{
			const std::string proof_hex = hex(net::compute_build_proof(who.seed, who.build_id, window, login_id));
			return text.find("0102030405060708") != std::string::npos || text.find("0102030405060709") != std::string::npos ||
			       text.find("72623859790382856") != std::string::npos || text.find("72623859790382857") != std::string::npos ||
			       text.find(proof_hex.substr(0, 8)) != std::string::npos || text.find("7+8") != std::string::npos;
		};
		check(!leaks(by_seed, other_seed) && !leaks(by_id, other_id) && !leaks(by_window, ours) &&
		          by_seed.find("proof check") != std::string::npos &&
		          by_id.find("their Build ID 7+9 differs") != std::string::npos &&
		          by_window.find("window check") != std::string::npos && by_window.find("delta 2") != std::string::npos,
		      "build gate log: names the failed check and the window delta, never a seed, a proof or our Build ID");

		return check.ok();
	}

	bool world_runtime::self_test_ground_item_windows()
	{
		hb::shared::util::self_test_checks check;

		namespace unix_time = hb::shared::util;
		using std::chrono::milliseconds;
		using std::chrono::seconds;

		constexpr std::int64_t drop_second = 1'700'000'000;           // an arbitrary whole second, UTC
		constexpr milliseconds lifetime{300'000};                     // worldserver.json's 5 minutes
		constexpr milliseconds owner_protect{15'000};                 // and its 15 seconds
		constexpr milliseconds mid_second{250};                       // a drop that lands part-way through a second
		constexpr std::int64_t lifetime_seconds = 300;
		constexpr std::int64_t owner_protect_seconds = 15;
		constexpr std::int64_t stale_future_seconds = 86'400;         // a deadline a day out: config shrank / clock moved
		constexpr std::int64_t honest_remaining_seconds = 5;          // a deadline comfortably inside its window
		constexpr std::uint64_t wire_millis_per_second = 1000;
		constexpr seconds ceil_step{1}; // the most a ceil to whole seconds can ever add

		const unix_time::unix_seconds second{seconds{drop_second}};
		const unix_time::unix_millis exact = second;
		const unix_time::unix_millis inside = exact + mid_second;

		// EXACTLY ON A SECOND: nothing moves. A ceil that pushed an exact deadline a second late would be harmless,
		// but it would also say the rounding was not understood, so the identity is pinned.
		const ground_item_windows on_second = ground_windows_for(exact, lifetime, owner_protect, true);
		check(on_second.dropped_at == second && on_second.despawn_at == second + seconds{lifetime_seconds} &&
		          on_second.owner_protect_until == second + seconds{owner_protect_seconds},
		      "ground windows: a drop exactly on a second stores that second and deadlines exactly one window later");

		// PART-WAY THROUGH A SECOND: dropped_at floors, both deadlines ceil - so neither window is shorter than
		// configured when measured from the real drop instant.
		const ground_item_windows mid = ground_windows_for(inside, lifetime, owner_protect, true);
		check(mid.dropped_at == second, "ground windows: dropped_at FLOORS - a row never claims a second not yet begun");
		check(mid.despawn_at == second + seconds{lifetime_seconds} + ceil_step && mid.despawn_at >= inside + lifetime,
		      "ground windows: despawn_at CEILS - the item never despawns before its configured lifetime");
		check(mid.owner_protect_until.has_value() &&
		          *mid.owner_protect_until == second + seconds{owner_protect_seconds} + ceil_step &&
		          *mid.owner_protect_until >= inside + owner_protect,
		      "ground windows: owner_protect_until CEILS - the owner never loses the claim early");
		check(mid.owner_protect_until.has_value() && *mid.owner_protect_until - (inside + owner_protect) < ceil_step,
		      "ground windows: the ceil costs under one second, never a whole extra second");

		// AN UNOWNED ITEM HAS NO PROTECT DEADLINE AT ALL - the row's rule (NULL exactly when there is no owner)
		const ground_item_windows unowned = ground_windows_for(inside, lifetime, owner_protect, false);
		check(!unowned.owner_protect_until.has_value() && unowned.despawn_at == mid.despawn_at,
		      "ground windows: a free-for-all item stores no protect deadline, and despawns on the same clock");

		// THE LOAD-TIME CLAMP
		ground_item far;
		far.owner_character_id = 7;
		far.despawn_at = second + seconds{stale_future_seconds};
		far.owner_protect_until = second + seconds{stale_future_seconds};
		check(clamp_ground_windows(far, exact, lifetime, owner_protect) &&
		          far.despawn_at == second + seconds{lifetime_seconds} &&
		          far.owner_protect_until == second + seconds{owner_protect_seconds},
		      "ground windows: the load clamp pulls a far deadline back to now plus the configured window");

		ground_item honest;
		honest.owner_character_id = 7;
		honest.despawn_at = second + seconds{honest_remaining_seconds};
		honest.owner_protect_until = second + seconds{honest_remaining_seconds};
		check(!clamp_ground_windows(honest, exact, lifetime, owner_protect) &&
		          honest.despawn_at == second + seconds{honest_remaining_seconds} &&
		          honest.owner_protect_until == second + seconds{honest_remaining_seconds},
		      "ground windows: the load clamp leaves a deadline inside its window exactly as stored");

		ground_item expired;
		expired.despawn_at = second - seconds{honest_remaining_seconds};
		check(!clamp_ground_windows(expired, exact, lifetime, owner_protect) && !expired.owner_protect_until.has_value(),
		      "ground windows: the clamp never EXTENDS a deadline (an already-past despawn stays past) and never invents "
		      "a protect deadline for an unowned item");

		// THE WIRE EDGE
		check(unix_time::to_wire_millis(second) == static_cast<std::uint64_t>(drop_second) * wire_millis_per_second &&
		          unix_time::to_wire_millis(unix_time::unix_seconds_from_db(-1)) == 0u &&
		          unix_time::to_db(unix_time::unix_seconds_from_db(drop_second)) == drop_second,
		      "ground windows: seconds reach the wire as epoch ms, a pre-epoch value clamps to 0, and the column "
		      "round-trips");

		return check.ok();
	}

	bool world_runtime::self_test_aim_tolerance()
	{
		hb::shared::util::self_test_checks check;

		// An aim two tiles east and a comfortable range, so only the tolerance decides.
		constexpr int caster_x = 10;
		constexpr int caster_y = 10;
		constexpr int aim_x = 12;
		constexpr int aim_y = 10;
		constexpr int wide_range = 13; // the seeded cast_range_tiles of all but one spell in hb_world
		const auto decide = [](int target_x, int target_y, int range)
		{ return resolve_aim_tolerance(aim_x, aim_y, target_x, target_y, caster_x, caster_y, range); };

		// The number itself first, so a moved constant reads as a changed rule, not a broken one.
		check(spell_target_tolerance_tiles == 1, "aim tolerance: the tolerance is one tile");

		check(decide(aim_x, aim_y, wide_range) == aim_tolerance_result::on_aim,
		      "aim tolerance: a target still on the named tile holds the aim");
		check(decide(aim_x + 1, aim_y, wide_range) == aim_tolerance_result::moved,
		      "aim tolerance: one tile orthogonally moves the aim");
		check(decide(aim_x + 1, aim_y + 1, wide_range) == aim_tolerance_result::moved,
		      "aim tolerance: one tile DIAGONALLY moves the aim (Chebyshev, not Manhattan)");
		check(decide(aim_x - 1, aim_y, wide_range) == aim_tolerance_result::moved,
		      "aim tolerance: one tile back toward the caster moves the aim");
		check(decide(aim_x + 2, aim_y, wide_range) == aim_tolerance_result::beyond_tolerance,
		      "aim tolerance: two tiles is past the tolerance and holds the aim");
		check(decide(aim_x + 2, aim_y + 2, wide_range) == aim_tolerance_result::beyond_tolerance,
		      "aim tolerance: two tiles diagonally is past the tolerance");

		// The range re-check: a target stepping out of range is not followed.
		constexpr int tight_range = 2; // the aim above sits exactly at this circle radius from the caster
		check(decide(aim_x + 1, aim_y, tight_range) == aim_tolerance_result::beyond_range,
		      "aim tolerance: a step out of range holds the aim rather than extending reach");
		check(decide(aim_x - 1, aim_y + 1, tight_range) == aim_tolerance_result::moved,
		      "aim tolerance: a step that stays within range is still followed");
		check(decide(aim_x - 1, aim_y, tight_range) == aim_tolerance_result::moved,
		      "aim tolerance: a step toward the caster is always in range");

		// Past the tolerance is reported ahead of out of range.
		check(decide(aim_x + 3, aim_y, tight_range) == aim_tolerance_result::beyond_tolerance,
		      "aim tolerance: past the tolerance is reported ahead of out of range");

		// A zero-range spell follows nobody off the caster's tile.
		check(resolve_aim_tolerance(caster_x, caster_y, caster_x, caster_y, caster_x, caster_y, 0) ==
		          aim_tolerance_result::on_aim,
		      "aim tolerance: a zero-range aim on the caster's own tile holds");
		check(resolve_aim_tolerance(caster_x, caster_y, caster_x, caster_y + 1, caster_x, caster_y, 0) ==
		          aim_tolerance_result::beyond_range,
		      "aim tolerance: a zero-range spell follows nobody off the caster's tile");

		return check.ok();
	}

	bool world_runtime::self_test_line_splash_footprint()
	{
		namespace game = hb::shared::game;

		hb::shared::util::self_test_checks check;

		// A corridor walked due east, far past the last step, so the walk is exactly (101..103, 100).
		constexpr int from_x = 100;
		constexpr int from_y = 100;
		constexpr int far_aim_x = 140;
		constexpr int steps_walked = 3;
		spell_definition line_spell;
		line_spell.line_start_tiles = 1;
		line_spell.line_length_tiles = steps_walked;
		line_spell.line_width_tiles = 1;

		std::vector<game::tile_coord> tiles;
		std::vector<tile_source> sources;
		const auto walk = [&](int width, int splash)
		{
			line_spell.line_width_tiles = width;
			tiles.clear();
			sources.clear();
			collect_line_tiles(from_x, from_y, far_aim_x, from_y, line_spell, splash, tiles, sources);
		};
		// How many collected tiles are impacts: a corridor's impact is its whole walked path.
		const auto direct_count = [&sources]
		{
			return std::count_if(sources.begin(), sources.end(),
			                     [](const tile_source& source) { return source.direct; });
		};

		// Splash 0 is the old code, order included (the order the applications are pushed in).
		constexpr int plus_tiles = 5;
		walk(1, line_splash_none);
		check(tiles.size() == steps_walked * plus_tiles,
		      "corridor: splash 0 with width 1 paints the 1999 five-tile plus at every step");
		check(tiles.size() >= plus_tiles && tiles[0] == game::tile_coord{from_x + 1, from_y} &&
		          tiles[1] == game::tile_coord{from_x, from_y} &&
		          tiles[2] == game::tile_coord{from_x + 2, from_y} &&
		          tiles[3] == game::tile_coord{from_x + 1, from_y - 1} &&
		          tiles[4] == game::tile_coord{from_x + 1, from_y + 1},
		      "corridor: splash 0 emits centre, W, E, N, S in exactly the pre-splash order");

		// Width 0 and splash 0 is the bare line.
		walk(0, line_splash_none);
		check(tiles.size() == steps_walked, "corridor: width 0 and splash 0 paint the bare line, one per step");

		// The union: a radius-1 square is 9 tiles per step, never 14 (duplicates would double the spine's damage).
		constexpr int square_1_tiles = 9;
		walk(1, 1);
		check(tiles.size() == steps_walked * square_1_tiles,
		      "corridor: splash 1 over width 1 is 9 tiles per step - the plus unioned with its corners");
		// No tile twice within one step, asserted directly rather than by count.
		std::unordered_set<std::uint32_t> first_step;
		for (int index = 0; index < square_1_tiles; ++index)
		{
			first_step.insert(pack_tile_key(tiles[index].x, tiles[index].y));
		}
		check(first_step.size() == square_1_tiles,
		      "corridor: a step's splash square emits each of its tiles exactly once");
		// The square is centred on the STEP TILE, not on the caster or the aim.
		bool centred = true;
		for (int index = 0; index < square_1_tiles; ++index)
		{
			centred = centred && std::abs(tiles[index].x - (from_x + 1)) <= 1 &&
			          std::abs(tiles[index].y - from_y) <= 1;
		}
		check(centred, "corridor: the splash square is centred on its own step tile");

		// Arms past the square still exist: width 2 over splash 1 is 9 + 4 = 13.
		constexpr int square_1_with_outer_arms = 13;
		walk(2, 1);
		check(tiles.size() == steps_walked * square_1_with_outer_arms,
		      "corridor: a width beyond the splash keeps the arms the square does not cover");
		// A splash at or above the width subsumes the plus.
		walk(1, 2);
		constexpr int square_2_tiles = 25;
		check(tiles.size() == steps_walked * square_2_tiles,
		      "corridor: a splash at or above the width subsumes the plus entirely");

		// Guards: a negative splash reads as none.
		walk(1, -3);
		check(tiles.size() == steps_walked * plus_tiles,
		      "corridor: a negative splash reads as none rather than emptying the step");
		// A zero-length aim paints nothing, splash or not.
		tiles.clear();
		sources.clear();
		collect_line_tiles(from_x, from_y, from_x, from_y, line_spell, 2, tiles, sources);
		check(tiles.empty(), "corridor: a zero-length aim paints nothing, splash or no splash");

		// The line is the direct damage, one impact per step (user, 2026-09-07), across every width and splash.
		// Bloody Shock Wave's shape: radius 0 with a width still has splash arms.
		walk(1, line_splash_none);
		check(sources.size() == tiles.size(),
		      "corridor: every collected tile carries exactly one source entry");
		check(direct_count() == steps_walked &&
		          static_cast<std::size_t>(direct_count()) * plus_tiles == tiles.size(),
		      "corridor: splash 0 marks the step tile direct and the 1999 plus's four arms splash");
		// A splash-1 corridor: nine tiles per step, one direct.
		walk(1, 1);
		check(direct_count() == steps_walked,
		      "corridor: splash 1 marks one impact per step and the square's other eight tiles splash");
		// A bare line is all impact.
		walk(0, line_splash_none);
		check(direct_count() == steps_walked && tiles.size() == static_cast<std::size_t>(steps_walked),
		      "corridor: a bare line is all impact and has nothing to splash onto");
		// Arms past the splash are splash too.
		walk(2, 1);
		check(direct_count() == steps_walked,
		      "corridor: arms reaching past the splash square are splash, never a second impact");

		// direct_only over a real corridor (user, 2026-09-08: Earth Shock Wave is one line), driven through
		// beat_mode_draws_tile on the collector's own tile_source.
		const auto beats_drawn = [&](beat_draw_mode mode)
		{
			std::size_t drawn = 0;
			for (std::size_t index = 0; index < tiles.size(); ++index)
			{
				drawn += beat_mode_draws_tile(mode, sources[index].direct) ? 1u : 0u;
			}
			return drawn;
		};

		// Earth Shock Wave's corridor geometry, read both ways.
		walk(1, 1);
		check(beats_drawn(beat_draw_mode::per_tile) == tiles.size(),
		      "beat mode: `per_tile` still draws every tile of the corridor - a per-tile corridor is unchanged");
		check(beats_drawn(beat_draw_mode::direct_only) == static_cast<std::size_t>(steps_walked),
		      "beat mode: `direct_only` draws ONE beat per walked step - one line, not the three-wide band");
		// No splash tile drawn, asserted per tile.
		bool splash_never_drawn = true;
		bool every_step_drawn = true;
		for (std::size_t index = 0; index < tiles.size(); ++index)
		{
			if (!sources[index].direct)
			{
				splash_never_drawn =
					splash_never_drawn && !beat_mode_draws_tile(beat_draw_mode::direct_only, sources[index].direct);
			}
			else
			{
				every_step_drawn =
					every_step_drawn && beat_mode_draws_tile(beat_draw_mode::direct_only, sources[index].direct);
			}
		}
		check(splash_never_drawn, "beat mode: `direct_only` draws no beat on a splashed tile");
		check(every_step_drawn, "beat mode: `direct_only` draws a beat on every impact tile, missing none");

		// The sweep survives: drawn tiles sit at distinct, increasing distances from the caster.
		int expected_reach = 0;
		bool ramp_is_a_sweep = true;
		for (std::size_t index = 0; index < tiles.size(); ++index)
		{
			if (!beat_mode_draws_tile(beat_draw_mode::direct_only, sources[index].direct))
			{
				continue;
			}
			++expected_reach;
			ramp_is_a_sweep =
				ramp_is_a_sweep &&
				game::chebyshev_distance(from_x, from_y, tiles[index].x, tiles[index].y) == expected_reach;
		}
		check(ramp_is_a_sweep && expected_reach == steps_walked,
		      "beat mode: `direct_only`'s beats ramp one tile at a time from the caster, so the line SWEEPS");

		// On a bare line direct_only and per_tile draw the same picture.
		walk(0, line_splash_none);
		check(beats_drawn(beat_draw_mode::direct_only) == beats_drawn(beat_draw_mode::per_tile) &&
		          beats_drawn(beat_draw_mode::direct_only) == static_cast<std::size_t>(steps_walked),
		      "beat mode: on a bare line `direct_only` and `per_tile` are the same picture");

		// Bloody Shock Wave's shape: direct_only drops the arms and keeps the spine.
		walk(1, line_splash_none);
		check(beats_drawn(beat_draw_mode::direct_only) == static_cast<std::size_t>(steps_walked) &&
		          beats_drawn(beat_draw_mode::per_tile) == static_cast<std::size_t>(steps_walked) * plus_tiles,
		      "beat mode: `direct_only` drops the 1999 plus's arms and keeps the walked line");

		// A corridor starting two tiles out (the seeded line_start_tiles) still sweeps.
		constexpr int line_start_away = 2;
		line_spell.line_start_tiles = line_start_away;
		walk(1, 1);
		int reach_away = line_start_away - 1;
		bool sweeps_from_the_start = true;
		for (std::size_t index = 0; index < tiles.size(); ++index)
		{
			if (!beat_mode_draws_tile(beat_draw_mode::direct_only, sources[index].direct))
			{
				continue;
			}
			++reach_away;
			sweeps_from_the_start =
				sweeps_from_the_start &&
				game::chebyshev_distance(from_x, from_y, tiles[index].x, tiles[index].y) == reach_away;
		}
		check(sweeps_from_the_start && reach_away == steps_walked,
		      "beat mode: a corridor starting 2 tiles out draws consecutive spine tiles, so it sweeps too");
		line_spell.line_start_tiles = 1;

		// The other three modes are bit-for-bit unchanged (the acceptance test; 0085 had a blast radius).
		bool old_modes_unchanged = true;
		for (const beat_draw_mode mode : {beat_draw_mode::none, beat_draw_mode::per_tile, beat_draw_mode::single_at_aim})
		{
			for (const bool direct : {false, true})
			{
				old_modes_unchanged =
					old_modes_unchanged && beat_mode_draws_tile(mode, direct) == (mode == beat_draw_mode::per_tile);
			}
		}
		check(old_modes_unchanged,
		      "beat mode: none / per_tile / single_at_aim draw exactly what they always did, direct or splash");
		// The set is four wide and closed above direct_only.
		check(is_known_beat_mode(static_cast<int>(beat_draw_mode::direct_only)) && !is_known_beat_mode(static_cast<int>(beat_draw_mode::direct_only) + 1),
		      "beat mode: `direct_only` is a known mode and the set is still closed above it");

		return check.ok();
	}

	bool world_runtime::self_test_ground_field_rules()
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		std::vector<game::tile_coord> offsets;
		bool truncated = false;
		const auto has = [&offsets](int dx, int dy)
		{
			return std::any_of(offsets.begin(), offsets.end(),
			                   [dx, dy](const game::tile_coord& t) { return t.x == dx && t.y == dy; });
		};

		// The rect: sizes are full tile counts, not half-extents (a 3x3 laying 7x7 still looks like a cloud).
		collect_field_cell_offsets(ground_field_shape::rect, 3, 3, game::direction::south, offsets, truncated);
		check(offsets.size() == 9 && !truncated, "field rect: 3x3 is NINE cells (a count, not a half-extent)");
		check(has(-1, -1) && has(0, 0) && has(1, 1) && !has(2, 0),
		      "field rect: 3x3 spans -1..+1 on both axes and no further");
		collect_field_cell_offsets(ground_field_shape::rect, 5, 5, game::direction::south, offsets, truncated);
		check(offsets.size() == 25 && has(-2, -2) && has(2, 2) && !has(3, 0),
		      "field rect: 5x5 is 25 cells spanning -2..+2");
		// A non-square rect: width and height are two columns and must not be swapped.
		collect_field_cell_offsets(ground_field_shape::rect, 5, 1, game::direction::south, offsets, truncated);
		check(offsets.size() == 5 && has(-2, 0) && has(2, 0) && !has(0, 1),
		      "field rect: 5x1 lays along x, not y - width and height are not interchangeable");
		// An even size cannot centre exactly; the extra cell goes on the POSITIVE side (the one arbitrary choice).
		collect_field_cell_offsets(ground_field_shape::rect, 4, 1, game::direction::south, offsets, truncated);
		check(offsets.size() == 4 && has(-1, 0) && has(2, 0) && !has(-2, 0),
		      "field rect: an even width puts the extra cell on the POSITIVE side (-1..+2)");

		// The wall lies ACROSS the cast (staged.md:117-120); the client draws it from the same direction.
		collect_field_cell_offsets(ground_field_shape::wall, 5, 1, game::direction::north, offsets, truncated);
		check(offsets.size() == 5, "field wall: a 5-wide wall is five cells");
		check(has(-2, 0) && has(0, 0) && has(2, 0) && !has(0, 1) && !has(0, -1),
		      "field wall: cast NORTH lays EAST-WEST - across the cast, never along it");
		collect_field_cell_offsets(ground_field_shape::wall, 5, 1, game::direction::east, offsets, truncated);
		check(has(0, -2) && has(0, 2) && !has(1, 0) && !has(-1, 0),
		      "field wall: cast EAST lays NORTH-SOUTH");
		// Diagonals are derived, not the 1999 eight-row table: a wall cast north-east runs NW-SE.
		collect_field_cell_offsets(ground_field_shape::wall, 3, 1, game::direction::north_east, offsets, truncated);
		check(offsets.size() == 3 && has(-1, -1) && has(0, 0) && has(1, 1),
		      "field wall: cast NORTH-EAST lays NW-SE (the perpendicular holds on the diagonals too)");
		// field_height is unread on a wall: a wall is a line.
		collect_field_cell_offsets(ground_field_shape::wall, 3, 9, game::direction::north, offsets, truncated);
		check(offsets.size() == 3, "field wall: field_height is UNREAD - a wall is a line, not a rectangle");

		// The 64-cell clamp bounds the wire (one message per cell per observer) and must report that it fired.
		collect_field_cell_offsets(ground_field_shape::rect, 40, 40, game::direction::south, offsets, truncated);
		check(offsets.size() == static_cast<std::size_t>(max_field_cells) && truncated,
		      "field clamp: a 40x40 stops at max_field_cells and reports that it was truncated");
		collect_field_cell_offsets(ground_field_shape::rect, 8, 8, game::direction::south, offsets, truncated);
		check(offsets.size() == static_cast<std::size_t>(max_field_cells) && !truncated,
		      "field clamp: exactly max_field_cells is NOT truncated (the bound is inclusive)");
		// Shape 0 lays nothing - the second gate behind the boot validator, never a guessed shape.
		collect_field_cell_offsets(ground_field_shape::none, 5, 5, game::direction::south, offsets, truncated);
		check(offsets.empty() && !truncated, "field shape 0: places no cells at all, and never a guessed shape");

		// 6a: the one-per-tile key is the GROUP, never the spell id (Fire Wall over Fire Field: one flame, one
		// tick). Pinned as key arithmetic.
		constexpr int group_fire = 1;
		constexpr int group_poison = 2;
		check(same_field_slot(group_fire, 10, 10, group_fire, 10, 10),
		      "field slot: two different fire spells share a group, so they contest the same tile (6a)");
		// Different groups do not collide.
		check(!same_field_slot(group_fire, 10, 10, group_poison, 10, 10),
		      "field slot: fire and poison are different groups - both may hold one tile and both tick (6b)");
		check(!same_field_slot(group_fire, 10, 10, group_fire, 11, 10),
		      "field slot: one group on two different tiles does not contest anything");

		// 6c: one field hits one entity at most once per sweep, and two fields both land; driven through the
		// real key so a too-wide or too-narrow key fails here.
		constexpr std::uint32_t field_a = ground_field_id_base + 1;
		constexpr std::uint32_t field_b = ground_field_id_base + 2;
		constexpr std::uint32_t victim = 4242;
		constexpr std::uint32_t other_victim = 4243;
		std::unordered_set<std::uint64_t> sweep;
		check(sweep.insert(pack_field_hit_key(field_a, victim)).second,
		      "field sweep: the first cell of a field claims its victim");
		check(!sweep.insert(pack_field_hit_key(field_a, victim)).second,
		      "field sweep: a SECOND cell of the SAME field does not hit the same victim again (the straddle)");
		check(sweep.insert(pack_field_hit_key(field_b, victim)).second,
		      "field sweep: a DIFFERENT field still lands on the same victim (6b - both hazards apply)");
		check(sweep.insert(pack_field_hit_key(field_a, other_victim)).second,
		      "field sweep: the same field still lands on a different victim");

		// A place_field-only spell resolves with ZERO beats; a malformed message only shows as a client crash,
		// so the writer's clamp and the round trip are driven here.
		check(std::vector<hb::shared::net::spell_beat>().size() < hb::shared::net::max_spell_beats,
		      "empty beats: the beat cap is a >= test, so 0 beats is never mistaken for a full list");
		hb::shared::net::spell_cast_resolved empty_resolve;
		empty_resolve.cast_id = 7;
		empty_resolve.caster_id = 9;
		empty_resolve.spell_id = 11;
		empty_resolve.aim_x = 13;
		empty_resolve.aim_y = 17;
		const std::optional<hb::shared::net::spell_cast_resolved> round_trip =
			hb::shared::net::spell_cast_resolved::deserialize(empty_resolve.serialize());
		check(round_trip.has_value() && round_trip->beats.empty(),
		      "empty beats: spell_cast_resolved with ZERO beats serializes and reads back cleanly");
		check(round_trip.has_value() && round_trip->cast_id == 7 && round_trip->aim_x == 13 &&
		          round_trip->aim_y == 17,
		      "empty beats: the fields AROUND the empty list survive the round trip");

		// The field cell's wire shape. age_ms and remaining_ms are u32: a u16 countdown already broke statuses
		// past ~65 s (spells.md 4.41).
		hb::shared::net::ground_field_appeared appeared;
		appeared.field_cell_id = ground_field_cell_id_base + 5;
		appeared.field_id = ground_field_id_base + 3;
		appeared.x = 120;
		appeared.y = 240;
		appeared.spell_id = 42;
		appeared.age_ms = 90000;      // past a u16 on purpose
		appeared.remaining_ms = 70000; // and again
		appeared.caster_id = 555;
		const std::optional<hb::shared::net::ground_field_appeared> cell_trip =
			hb::shared::net::ground_field_appeared::deserialize(appeared.serialize());
		check(cell_trip.has_value() && cell_trip->field_cell_id == appeared.field_cell_id &&
		          cell_trip->field_id == appeared.field_id && cell_trip->x == 120 && cell_trip->y == 240 &&
		          cell_trip->spell_id == 42 && cell_trip->caster_id == 555,
		      "field wire: ground_field_appeared round-trips every id and its tile");
		check(cell_trip.has_value() && cell_trip->age_ms == 90000 && cell_trip->remaining_ms == 70000,
		      "field wire: age_ms and remaining_ms are u32 - a value past 65535 survives (spells.md 4.41)");
		hb::shared::net::ground_field_vanished vanished;
		vanished.field_cell_id = ground_field_cell_id_base + 5;
		vanished.reason = static_cast<std::uint8_t>(game::field_vanish_reason::left_area);
		const std::optional<hb::shared::net::ground_field_vanished> vanish_trip =
			hb::shared::net::ground_field_vanished::deserialize(vanished.serialize());
		check(vanish_trip.has_value() && vanish_trip->field_cell_id == vanished.field_cell_id &&
		          vanish_trip->reason == static_cast<std::uint8_t>(game::field_vanish_reason::left_area),
		      "field wire: ground_field_vanished carries its REASON - the field an item's vanish never needed");

		// A placed field burns its own caster even with safe attack ON (user rule, 2026-09-07); the checks after
		// the first pin that safe attack still governs every OTHER victim.
		constexpr bool offensive = true;
		constexpr bool support = false;
		constexpr bool safe_on = true;
		constexpr bool safe_off = false;
		constexpr bool friendly_ok = true;
		constexpr bool friendly_no = false;
		constexpr bool is_caster = true;
		constexpr bool not_caster = false;
		constexpr bool ctrl = true;
		constexpr bool no_ctrl = false;
		check(field_tick_may_strike(offensive, safe_on, no_ctrl, friendly_no, is_caster,
		                            game::attack_permission::allowed),
		      "field caster: an offensive field strikes ITS OWN CASTER with safe attack ON - a placed field is "
		      "not an attack the player is making, so their attack mode does not reach it");
		// The caster branch is not redundant: a player is same-faction with themselves, so without it
		// attack_permission_of says needs_force and safe attack refuses.
		check(field_tick_may_strike(offensive, safe_on, no_ctrl, friendly_no, is_caster,
		                            game::attack_permission::needs_force_friendly),
		      "field caster: the caster is struck even when their own permission verdict would be needs_force "
		      "- the caster branch is what makes that unreachable, and it is not redundant");
		check(!field_tick_may_strike(offensive, safe_on, no_ctrl, friendly_no, not_caster,
		                            game::attack_permission::needs_force_friendly),
		      "field bystander: safe attack STILL protects a protectable third party - the rule moved one "
		      "victim, not the whole gate");
		check(field_tick_may_strike(offensive, safe_off, ctrl, friendly_ok, not_caster,
		                            game::attack_permission::needs_force_friendly),
		      "field bystander: safe attack OFF plus can_target_friendly still lands on a protectable target");
		check(!field_tick_may_strike(offensive, safe_off, ctrl, friendly_ok, not_caster,
		                            game::attack_permission::forbidden),
		      "field bystander: `forbidden` is refused whatever the mode says - it was never the player's to "
		      "decide");
		check(field_tick_may_strike(support, safe_on, no_ctrl, friendly_no, not_caster,
		                            game::attack_permission::forbidden),
		      "field support: a NON-offensive field asks nobody - it reaches whoever stands on it");

		// HB-0427: the spell rule mirrors the swing's split - safe mode with Ctrl reaches a NEUTRAL target only.
		constexpr game::attack_permission neutral = game::attack_permission::needs_force_neutral;
		constexpr game::attack_permission friendly = game::attack_permission::needs_force_friendly;
		check(spell_may_strike(neutral, safe_on, ctrl, friendly_ok) &&
		          !spell_may_strike(neutral, safe_on, no_ctrl, friendly_ok) &&
		          !spell_may_strike(friendly, safe_on, ctrl, friendly_ok) &&
		          !spell_may_strike(friendly, safe_on, no_ctrl, friendly_ok) &&
		          spell_may_strike(friendly, safe_off, ctrl, friendly_ok) &&
		          spell_may_strike(neutral, safe_off, ctrl, friendly_ok) &&
		          spell_may_strike(friendly, safe_off, no_ctrl, friendly_ok) &&
		          spell_may_strike(neutral, safe_off, no_ctrl, friendly_ok) &&
		          !spell_may_strike(neutral, safe_off, ctrl, friendly_no) &&
		          !spell_may_strike(game::attack_permission::forbidden, safe_off, ctrl, friendly_ok) &&
		          spell_may_strike(game::attack_permission::allowed, safe_on, no_ctrl, friendly_no),
		      "spell gate: safe mode + Ctrl reaches a neutral, never a friendly; safe off + Ctrl reaches both; "
		      "safe off reaches both without Ctrl; can_target_friendly and forbidden still bind");
		check(field_tick_may_strike(offensive, safe_on, ctrl, friendly_ok, not_caster, neutral) &&
		          !field_tick_may_strike(offensive, safe_on, ctrl, friendly_ok, not_caster, friendly),
		      "field bystander: a field placed in safe mode with Ctrl strikes a neutral, never a friendly");

		// Gate 7b: the safe-mode cast gate is keyed on the OUTCOME KIND, never a list of spells, so a future
		// field spell is covered.
		spell_definition plain_spell;
		spell_outcome_def damage_row;
		damage_row.kind = static_cast<int>(game::outcome_kind::damage);
		plain_spell.outcomes.push_back(damage_row);
		check(!spell_places_a_field(plain_spell),
		      "safe-mode gate: an ordinary damage spell places no field, so safe attack mode never refuses it");
		spell_definition field_spell = plain_spell;
		spell_outcome_def placement_row;
		placement_row.kind = static_cast<int>(game::outcome_kind::place_field);
		field_spell.outcomes.push_back(placement_row);
		check(spell_places_a_field(field_spell),
		      "safe-mode gate: ONE place_field row anywhere in the set makes it a field spell - a spell that "
		      "burns on impact AND leaves a fire is still refused in safe mode");
		check(!spell_places_a_field(spell_definition{}),
		      "safe-mode gate: a spell with no outcomes at all places nothing and is never refused by it");

		return check.ok();
	}

	bool world_runtime::self_test_move_rate_budget()
	{
		hb::shared::util::self_test_checks check;

		// A walk as the gate sees it: arrival times in, accept/reject out, `ready` its whole state.
		const auto walk = [](double& ready, double now, double floor_seconds)
		{
			if (now < ready)
			{
				return false;
			}
			ready = advance_move_budget(ready, now, floor_seconds);
			return true;
		};

		constexpr double floor_seconds = min_move_interval_seconds;
		// The client's run cadence (0.304 s/tile); the floor sits below it on purpose so an honest run passes.
		constexpr double run_cadence_seconds = 0.304;
		constexpr int long_walk_steps = 400;

		// 1. An honest run is never refused, over a long walk: the old fault was 5 refusals in 170 steps.
		{
			double ready = 0.0;
			int refused = 0;
			for (int step = 0; step < long_walk_steps; ++step)
			{
				if (!walk(ready, run_cadence_seconds * step, floor_seconds))
				{
					++refused;
				}
			}
			check(refused == 0, "move budget: a full run cadence is never refused over a long walk");
		}

		// 2. The logged burst: a stall bunches steps, and exactly move_burst_steps extra land, not one more.
		{
			double ready = 0.0;
			walk(ready, 0.0, floor_seconds);
			// walk normally for a while so the budget is where a moving player's actually is
			for (int step = 1; step < 10; ++step)
			{
				walk(ready, run_cadence_seconds * step, floor_seconds);
			}
			const double stalled_until = run_cadence_seconds * 9 + 0.6; // ~0.6 s of server hitch
			check(walk(ready, stalled_until, floor_seconds),
			      "move budget: the step that ends a stall is accepted");
			check(walk(ready, stalled_until + 0.036, floor_seconds),
			      "move budget: a step bunched 36 ms behind it is accepted (the reported case)");
			check(walk(ready, stalled_until + 0.040, floor_seconds),
			      "move budget: the allowance covers a second bunched step");
			check(!walk(ready, stalled_until + 0.044, floor_seconds),
			      "move budget: past the allowance the burst is refused");
		}

		// 3. Anti-cheat: a flooding client is held to the floor's rate; the head start must not grow.
		{
			double ready = 0.0;
			constexpr double flood_interval_seconds = 0.01; // 100 steps/s of requests
			constexpr int flood_requests = 2000;            // 20 s of them
			int accepted = 0;
			for (int i = 0; i < flood_requests; ++i)
			{
				if (walk(ready, flood_interval_seconds * i, floor_seconds))
				{
					++accepted;
				}
			}
			const double window_seconds = flood_interval_seconds * flood_requests;
			const int rate_limit = static_cast<int>(window_seconds / floor_seconds);
			// the burst allowance is a fixed head start, not a rate: over 20 s it may add at most its own size
			check(accepted <= rate_limit + static_cast<int>(move_burst_steps) + 1,
			      "move budget: a flooding client is held to the floor's sustained rate");
			check(accepted >= rate_limit - 1, "move budget: the sustained rate is not throttled below the floor");
		}

		// 4. Idling banks the allowance and nothing more, or a minute's pause would cross a map in one drain.
		{
			double ready = 0.0;
			walk(ready, 0.0, floor_seconds);
			constexpr double idle_seconds = 60.0;
			int burst = 0;
			for (int i = 0; i < 100; ++i)
			{
				if (!walk(ready, idle_seconds, floor_seconds)) // every step at the SAME instant
				{
					break;
				}
				++burst;
			}
			// A range, not an equality: the last burst step sits on the budget's floating-point edge.
			check(burst <= static_cast<int>(move_burst_steps) + 1,
			      "move budget: a minute of standing still banks no more than the allowance");
			check(burst >= static_cast<int>(move_burst_steps),
			      "move budget: the banked allowance is actually there after a pause");
		}

		// 5. A slowing status stretches the allowance too (counted in floors); 0.667 speed composes to 1.5.
		{
			constexpr double slowed_scale = 1.5;
			const double slowed_floor = min_move_interval_seconds * slowed_scale;
			double ready = 0.0;
			walk(ready, 0.0, slowed_floor);
			// the run cadence that passes at normal speed must now be refused: that IS "acts slower"
			check(!walk(ready, run_cadence_seconds * 0.5, slowed_floor),
			      "move budget: a slowing status refuses a step inside its stretched floor");
			check(walk(ready, slowed_floor, slowed_floor),
			      "move budget: a slowing status accepts a step at its stretched floor");
		}

		return check.ok();
	}

	bool world_runtime::self_test_player_write_units()
	{
		namespace net = hb::shared::net;
		namespace unix_time = hb::shared::util;
		using hb::shared::db::failure_kind;
		using call = scripted_persistence_backend::call;
		using script = std::vector<scripted_persistence_backend::scripted_failure>;
		hb::shared::util::self_test_checks check;

		// 1. THE ID SEQUENCES (user decision Q5): MAX + 1, never repeated, and nothing numbered off a failed read.
		{
			constexpr std::int64_t empty_table_max = 0;
			constexpr std::int64_t stocked_table_max = 41;
			constexpr std::int64_t failed_read = -1;
			row_id_sequence empty_table;
			const bool empty_seeded = empty_table.seed(empty_table_max);
			const std::int64_t first = empty_table.take();
			const std::int64_t second = empty_table.take();
			check(empty_seeded && first == 1 && second == 2,
			      "player writes: an empty table numbers from 1, and a sequence never hands out an id twice");
			row_id_sequence stocked;
			check(stocked.seed(stocked_table_max) && stocked.take() == stocked_table_max + 1,
			      "player writes: a stocked table numbers from MAX + 1");
			row_id_sequence unread;
			check(!unread.seed(failed_read) && !unread.seeded(),
			      "player writes: a failed MAX read numbers nothing - the world refuses to serve instead");
		}

		// 2. A SHOP BUY'S UNIT, built by the helpers handle_shop_buy uses: the charge and the goods in one unit.
		constexpr std::int64_t account_id = 3;
		constexpr std::int64_t character_id = 7;
		constexpr std::uint64_t gold_row_id = 10;
		constexpr int gold_row_item_id = 1; // an arbitrary stack row; this test never reads the catalog
		constexpr std::uint32_t gold_carried = 500;
		constexpr std::int64_t gold_left = 300;
		constexpr std::int64_t row_id_table_max = 100;
		constexpr int sword_id = 50;
		constexpr int sword_durability = 40;
		constexpr int swords_bought = 2;
		const unix_time::unix_seconds stamp = unix_time::now_unix_seconds();

		client_session buyer{net::connection(net::tcp_socket{})};
		buyer.account_id = account_id;
		buyer.character_id = character_id;
		net::inventory_item gold;
		gold.id = gold_row_id;
		gold.item_id = static_cast<std::uint32_t>(gold_row_item_id);
		gold.quantity = gold_carried;
		gold.location = location_inventory;
		buyer.inventory.push_back(gold);
		item_definition sword;
		sword.id = sword_id;
		sword.max_stack = 1;
		sword.max_durability = sword_durability;
		item_id_sequences row_ids;
		static_cast<void>(row_ids.self_test_seed(row_id_table_max));

		write_unit buy = atomic_unit(unit_shop_buy);
		const std::vector<gold_debit_step> debit{{.row_id = gold_row_id, .left = gold_left}};
		queue_gold_debit(debit, stamp, buy);
		apply_gold_debit(buyer, debit);
		const int granted = grant_item(buyer, sword, swords_bought, sword_durability, row_ids, stamp, buy);
		// Each whole sword also takes its item_provenance row (HB-0885) in the same unit.
		constexpr int ops_per_whole_sword = 2;
		check(buy.atomic && granted == swords_bought && buy.ops.size() == 1 + ops_per_whole_sword * swords_bought,
		      "player writes: a shop buy is ONE atomic unit - the gold statement, one insert per sword and its provenance");

		// Idempotent by construction (R4): the debit writes what is LEFT, and every insert is keyed by its own row id.
		const write_op& charge = buy.ops.front();
		check(charge.kind == write_kind::update && charge.values.contains("quantity") &&
		          std::get<std::int64_t>(charge.values.at("quantity")) == gold_left,
		      "player writes: the charge writes the absolute quantity left, never a subtraction");
		bool inserts_keyed = true;
		std::vector<std::int64_t> minted;
		for (const write_op& op : buy.ops)
		{
			if (op.kind != write_kind::insert || op.table != player_items_table)
			{
				continue;
			}
			const std::int64_t row_id = std::get<std::int64_t>(op.values.at(std::string(player_items_key)));
			minted.push_back(row_id);
			inserts_keyed = inserts_keyed && op.condition.size() == 1 &&
			                std::get<std::int64_t>(op.condition.at(std::string(player_items_key))) == row_id;
		}
		check(inserts_keyed && minted == std::vector<std::int64_t>{row_id_table_max + 1, row_id_table_max + 2},
		      "player writes: each minted row carries its server-numbered row as its key and its replay check");
		check(buyer.inventory.size() == 3 && buyer.inventory.front().quantity == gold_left &&
		          buyer.inventory[1].id == static_cast<std::uint64_t>(row_id_table_max + 1),
		      "player writes: the session holds the charge and the swords under the same guids the unit writes");

		persistence_settings fast;
		fast.flush_linger = std::chrono::milliseconds{1};
		fast.connection_retry = std::chrono::milliseconds{10};
		fast.retryable_retry = std::chrono::milliseconds{1};

		// 3. A refusal anywhere in the unit drops the WHOLE purchase: never swords without the charge.
		{
			auto backend = std::make_unique<scripted_persistence_backend>(
				script{{call::execute, 3, failure_kind::refused, 0}});
			const scripted_persistence_backend& fake = *backend;
			persistence_worker worker(std::move(backend), fast);
			check(worker.start(), "player writes: the refusal worker starts");
			worker.enqueue(write_unit(buy));
			worker.pump();
			worker.stop_and_drain();
			check(fake.landed().empty() && worker.stats().dropped_ops == buy.ops.size(),
			      "player writes: a refused sword insert drops the charge with it - nothing of the purchase lands");
		}

		// 4. A COMMIT whose answer was lost is replayed, and nothing of the purchase lands twice.
		{
			auto backend = std::make_unique<scripted_persistence_backend>(
				script{{call::commit, 1, failure_kind::commit_unknown, 0}});
			const scripted_persistence_backend& fake = *backend;
			persistence_worker worker(std::move(backend), fast);
			check(worker.start(), "player writes: the replay worker starts");
			worker.enqueue(write_unit(buy));
			worker.pump();
			worker.stop_and_drain();
			// HB-0898: a provenance row is keyed by its uiid, from the uiid sequence
			constexpr std::int64_t uiid_base = row_id_table_max + item_id_sequences::self_test_uiid_offset;
			const std::vector<std::string> once{std::format("player_items:{}", gold_row_id),
			                                    std::format("item_provenance:{}", uiid_base + 1),
			                                    std::format("player_items:{}", row_id_table_max + 1),
			                                    std::format("item_provenance:{}", uiid_base + 2),
			                                    std::format("player_items:{}", row_id_table_max + 2)};
			check(fake.landed() == once && fake.replayed_executes() == buy.ops.size() && fake.commits() == 1,
			      "player writes: a replayed purchase lands each statement exactly once");
		}

		// 5. A learned spell's row has a generated id, so its replay check keys on the unique (character, spell).
		{
			constexpr int spell_id = 12;
			const write_op learned = spell_row_insert(account_id, character_id, spell_id);
			check(learned.kind == write_kind::insert && learned.condition.size() == 2 &&
			          learned.condition.contains("character_id") && learned.condition.contains("spell_id"),
			      "player writes: a spell book insert replays against its unique (character_id, spell_id) key");
		}

		// 6. THE BARRIER: queued behind a player's unit, it answers only once that unit has landed - even when the
		// first attempt lost the connection and the unit had to be retried.
		{
			auto backend = std::make_unique<scripted_persistence_backend>(
				script{{call::begin, 1, failure_kind::connection_lost, 0}});
			const scripted_persistence_backend& fake = *backend;
			persistence_worker worker(std::move(backend), fast);
			check(worker.start(), "player writes: the barrier worker starts");
			std::size_t landed_before_answer = 0;
			bool answered = false;
			worker.enqueue(write_unit(buy));
			// The test reads the fake's log from the worker thread; a real barrier captures values only.
			worker.enqueue(read_job{"barrier", [&fake, &landed_before_answer, &answered](hb::shared::db::connection&)
			                        {
				                        const std::size_t landed = fake.landed().size();
				                        return persistence_completion([landed, &landed_before_answer, &answered]
				                                                      {
					                                                      landed_before_answer = landed;
					                                                      answered = true;
				                                                      });
			                        }});
			worker.pump();
			worker.stop_and_drain();
			check(answered && landed_before_answer == buy.ops.size(),
			      "player writes: a barrier answers only after the unit queued before it has landed, retry included");
		}

		// 7. The barrier's verdict: absent only when nothing of the character is live or queued behind it.
		{
			using net::character_presence;
			constexpr bool entered = true;
			constexpr bool reserved = true;
			constexpr bool written_after = true;
			check(settled_presence(!entered, !reserved, !written_after) == character_presence::absent,
			      "player writes: gone, unreserved and settled answers absent - the one answer that lets a delete run");
			check(settled_presence(!entered, !reserved, written_after) == character_presence::in_world,
			      "player writes: a character written behind its barrier is never reported absent");
			check(settled_presence(entered, !reserved, !written_after) == character_presence::in_world &&
			          settled_presence(!entered, reserved, !written_after) == character_presence::entering,
			      "player writes: an entered or reserved character keeps its own answer after the barrier");
		}

		// 8. The dirty-item snapshot: worn durability is queued absolute, only for row ids still owned, then cleared.
		{
			constexpr std::uint64_t dropped_row_id = 999;
			constexpr std::uint16_t worn_durability = 39;
			buyer.inventory[1].current_durability = worn_durability;
			buyer.worn_item_row_ids = {buyer.inventory[1].id, dropped_row_id};
			write_unit flush = atomic_unit(unit_durability);
			take_worn_durability(buyer, flush);
			check(flush.ops.size() == 1 &&
			          std::get<std::int64_t>(flush.ops.front().values.at("current_durability")) == worn_durability &&
			          buyer.worn_item_row_ids.empty(),
			      "player writes: worn durability flushes as one absolute statement per owned row, then clears");
		}

		// 9. A stack sold whole takes its usage count and its wear mark with it.
		{
			const std::uint64_t sold_row_id = buyer.inventory[2].id;
			buyer.item_usage_counts[sold_row_id] = 1;
			buyer.worn_item_row_ids.insert(sold_row_id);
			write_unit sale = atomic_unit(unit_shop_sell);
			keep_or_remove_owned_stack(buyer, buyer.inventory.begin() + 2, 0, stamp, sale);
			check(sale.ops.size() == 1 && sale.ops.front().kind == write_kind::remove &&
			          !buyer.item_usage_counts.contains(sold_row_id) && !buyer.worn_item_row_ids.contains(sold_row_id) &&
			          buyer.inventory.size() == 2,
			      "player writes: a whole stack sold is removed by key, its usage and wear bookkeeping with it");
		}

		// 10. The P2 world save's HP-only path: a creature whose hp alone moved is dirty, an untouched one is not.
		{
			constexpr int full_hp = 50;
			npc creature;
			creature.current_hp = full_hp;
			creature.saved = save_image_of(creature);
			const bool clean_skipped = save_image_of(creature) == creature.saved;
			creature.current_hp = full_hp - 1;
			check(clean_skipped && !(save_image_of(creature) == creature.saved),
			      "player writes: the world save counts a creature whose hp alone changed, and skips an untouched one");
		}

		return check.ok();
	}

	bool world_runtime::self_test_async_preload()
	{
		namespace db = hb::shared::db;
		using hb::shared::db::failure_kind;
		using call = scripted_persistence_backend::call;
		using script = std::vector<scripted_persistence_backend::scripted_failure>;
		hb::shared::util::self_test_checks check;

		constexpr std::int64_t account_id = 4;
		constexpr std::int64_t stranger_account_id = 5;
		constexpr std::int64_t character_id = 9;
		constexpr std::int64_t created_level = 1;
		constexpr std::int64_t played_level = 6;
		constexpr std::int64_t played_hp = 40;
		constexpr std::int64_t map_id = 2;
		constexpr std::int64_t spawn_x = 50;
		constexpr std::int64_t logout_x = 55;
		constexpr std::int64_t spawn_y = 60;
		constexpr std::int64_t spawn_direction = 1;
		constexpr std::int64_t sword_row_id = 501;
		constexpr std::int64_t potion_row_id = 502;
		constexpr std::int64_t sword_item_id = 20;
		constexpr std::int64_t potion_item_id = 30;
		constexpr std::int64_t fresh_durability = 40;
		constexpr std::int64_t worn_durability = 17;
		constexpr std::int64_t potion_uses = 3;
		constexpr int spell_id = 12;
		constexpr std::int64_t buyback_id = 31;
		constexpr std::int64_t sale_value = 15;
		constexpr std::int64_t sold_at = 1000;
		constexpr int played_mastery_id = 11;
		constexpr int played_mastery_first = 5;
		constexpr int played_mastery_second = 6;
		constexpr std::int64_t played_mastery_progress = 7;
		constexpr std::int64_t one = 1;
		constexpr std::int64_t zero = 0;
		const std::string character_name = "preloadhero";
		const std::string reservation_ticket = "p4p4";

		// The character as the login server's create leaves it: its row and its position.
		db::fields character_values{{"id", character_id},       {"account_id", account_id}, {"name", character_name},
		                            {"level", created_level},   {"cur_hp", nullptr},        {"cur_mp", nullptr},
		                            {"cur_sp", nullptr}};
		for (const std::string_view column : std::initializer_list<std::string_view>{
		         "sex", "skin", "hair_style", "hair_color", "underwear_color", "strength", "vitality", "dexterity",
		         "intelligence", "magic", "spirit", "agility", "unspent_stat_points", "hunger", "faction", "engagement",
		         "criminal_count", "critical_strikes", "experience", "level_visibility", "map_visibility",
		         "starter_items_granted"})
		{
			character_values.emplace(std::string(column), one);
		}
		write_unit created = atomic_unit("test character create");
		created.ops.push_back(write_op{write_kind::insert, db::schema_kind::player, std::string(characters_table),
		                               character_values, {{"id", character_id}}});
		created.ops.push_back(write_op{write_kind::insert,
		                               db::schema_kind::player,
		                               std::string(character_position_table),
		                               {{"character_id", character_id},
		                                {"map_id", map_id},
		                                {"x", spawn_x},
		                                {"y", spawn_y},
		                                {"direction", spawn_direction}},
		                               {{"character_id", character_id}}});

		// Its play, queued write-behind by the builders the world uses (P3): two items, a wear, a use, a learned
		// spell, a sale, and the logout's save.
		const auto item_values = [character_id, zero, one](std::int64_t item_id, db::value durability)
		{
			return db::fields{{"character_id", character_id},
			                  {"item_id", item_id},
			                  {"quantity", one},
			                  {"location", static_cast<std::int64_t>(location_inventory)},
			                  {"worn_slot", zero},
			                  {"pos_x", zero},
			                  {"pos_y", zero},
			                  {"pos_z", zero},
			                  {"current_durability", std::move(durability)},
			                  {"usage_count", zero},
			                  {"is_soulbound", zero},
			                  {"color_id", zero}}; // the fake store has no column defaults (HB-0502, HB-0597)
		};
		write_unit played = atomic_unit("test play");
		played.ops.push_back(item_row_insert(sword_row_id, item_uiid::none, item_values(sword_item_id, fresh_durability)));
		played.ops.push_back(item_row_insert(potion_row_id, item_uiid::none, item_values(potion_item_id, nullptr)));
		played.ops.push_back(
			item_row_update(static_cast<std::uint64_t>(sword_row_id), {{"current_durability", worn_durability}}));
		played.ops.push_back(item_row_update(static_cast<std::uint64_t>(potion_row_id), {{"usage_count", potion_uses}}));
		played.ops.push_back(spell_row_insert(account_id, character_id, spell_id));
		// HB-0489: a mastery written twice - the upsert keeps one row, holding the second value.
		played.ops.push_back(mastery_row_overwrite(character_id, played_mastery_id, played_mastery_first, zero));
		played.ops.push_back(
			mastery_row_overwrite(character_id, played_mastery_id, played_mastery_second, played_mastery_progress));
		constexpr std::int64_t sold_at_shop = 3; // HB-0538: the row carries its shop, read back with it
		played.ops.push_back(buyback_row_insert(buyback_id, {{"account_id", account_id},
		                                                     {"character_id", character_id},
		                                                     {"shop_id", sold_at_shop},
		                                                     {"item_id", sword_item_id},
		                                                     {"quantity", one},
		                                                     {"sale_value", sale_value},
		                                                     {"current_durability", nullptr},
		                                                     {"sold_at", sold_at},
		                                                     {"is_soulbound", zero},
		                                                     {"color_id", zero}})); // HB-0502/0603: no defaults in the fake
		played.ops.push_back(position_row_update(character_id, {{"x", logout_x}}));
		played.ops.push_back(character_row_update(character_id, {{"level", played_level}, {"cur_hp", played_hp}}));

		// Queued after the read: what the read returned must not include it.
		write_unit dropped = atomic_unit("test drop after the read");
		dropped.ops.push_back(item_row_remove(static_cast<std::uint64_t>(sword_row_id)));

		persistence_settings fast;
		fast.flush_linger = std::chrono::milliseconds{1};
		fast.connection_retry = std::chrono::milliseconds{10};
		fast.retryable_retry = std::chrono::milliseconds{1};

		// 1. ORDER: the read is a job in the writer's FIFO, so it sees exactly what was queued before it - even
		// when the first attempt at those writes lost the connection and had to be retried.
		auto backend = std::make_unique<scripted_persistence_backend>(
			script{{call::begin, 1, failure_kind::connection_lost, 0}});
		scripted_persistence_backend& fake = *backend;
		std::optional<stored_character> ahead;
		std::optional<stored_character> behind;
		// Outlives every use of `fake` below: the worker owns it, and is only joined by the drain.
		persistence_worker worker(std::move(backend), fast);
		check(worker.start(), "async preload: the worker starts");
		// The test reads the fake's store from the worker thread, as the real job reads its connection.
		const auto preload = [&fake, character_id, account_id](std::optional<stored_character>& into)
		{
			return read_job{std::string(job_preload),
			                [&fake, &into, character_id, account_id](db::connection&)
			                {
				                stored_character loaded = load_stored_character(fake.store(), character_id, account_id);
				                return persistence_completion([&into, loaded] { into = loaded; });
			                }};
		};
		worker.enqueue(preload(ahead));
		worker.enqueue(write_unit(created));
		worker.enqueue(write_unit(played));
		worker.enqueue(preload(behind));
		worker.enqueue(write_unit(dropped));
		worker.pump();
		worker.stop_and_drain();
		check(ahead.has_value() && ahead->status == stored_character_status::not_found && ahead->items.empty(),
		      "async preload: a read queued AHEAD of the character's writes does not see them");
		check(behind.has_value() && behind->status == stored_character_status::loaded &&
		          behind->row.name == character_name && behind->row.account_id == account_id &&
		          behind->row.level == played_level && behind->row.cur_hp == played_hp &&
		          !behind->row.cur_mp.has_value() && behind->position.has_value() && behind->position->x == logout_x &&
		          behind->position->map_id == map_id,
		      "async preload: a read queued BEHIND them sees the row and the logout's position, retry included");
		if (behind.has_value())
		{
			const auto item_of = [&behind](std::int64_t row_id)
			{
				const auto found = std::ranges::find(behind->items, row_id, &stored_item::row_id);
				return found == behind->items.end() ? nullptr : &*found;
			};
			const stored_item* sword = item_of(sword_row_id);
			const stored_item* potion = item_of(potion_row_id);
			check(behind->items.size() == 2 && sword != nullptr && sword->current_durability == worn_durability &&
			          potion != nullptr && !potion->current_durability.has_value() &&
			          potion->usage_count == potion_uses,
			      "async preload: the items arrive with their wear and usage counts, a NULL durability still NULL");
			check(behind->spells.size() == 1 && behind->spells.front().spell_id == spell_id && behind->buyback.size() == 1 &&
			          behind->buyback.front().id == buyback_id && behind->buyback.front().sale_value == sale_value &&
			          behind->buyback.front().shop_id == sold_at_shop &&
			          !behind->buyback.front().current_durability.has_value(),
			      "async preload: the spell book and the buy-back pool arrive with the character");
			check(behind->masteries.size() == 1 && behind->masteries.front().mastery_id == played_mastery_id &&
			          behind->masteries.front().mastery == played_mastery_second &&
			          behind->masteries.front().progress == played_mastery_progress,
			      "async preload: a mastery's upsert lands as one row holding its last value, read with the character");
		}
		const stored_character settled = load_stored_character(fake.store(), character_id, account_id);
		check(settled.items.size() == 1 && behind.has_value() && behind->items.size() == 2,
		      "async preload: a unit queued after the read lands after it, and is not in what the read returned");

		// 2. ANOTHER ACCOUNT'S CHARACTER: refused after the one row, and nothing more of it is read or kept.
		{
			probing_row_source probe(fake.store(), "");
			const stored_character stranger = load_stored_character(probe, character_id, stranger_account_id);
			check(stranger.status == stored_character_status::not_owned && probe.reads() == 1 &&
			          stranger.row.name.empty() && !stranger.position.has_value() && stranger.items.empty() &&
			          stranger.spells.empty() && stranger.buyback.empty(),
			      "async preload: another account's character is refused after its row, reading nothing more");
		}

		// 3. A READ THAT FAILS PART WAY keeps nothing: never a character with an empty inventory.
		{
			probing_row_source probe(fake.store(), player_items_table);
			const stored_character failed = load_stored_character(probe, character_id, account_id);
			// row, position, jail (HB-0767), then the items read that fails: 4 reads
			check(failed.status == stored_character_status::read_failed && probe.reads() == 4 &&
			          failed.row.name.empty() && !failed.position.has_value() && failed.items.empty(),
			      "async preload: a read that fails after the row and position discards them - nothing partial");
			db::connection unopened;
			connection_row_source dead(unopened);
			check(load_stored_character(dead, character_id, account_id).status == stored_character_status::read_failed,
			      "async preload: a connection that cannot serve is read_failed, never an exception on the worker");
		}

		// 4. THE RESERVATION carries the whole character to the claim. The world enter restores from this alone:
		// the runtime holds no database handle after boot, so it cannot read one.
		if (behind.has_value())
		{
			pending_entries pending;
			pending_entry entry;
			entry.ticket = reservation_ticket;
			entry.account_id = account_id;
			entry.character_id = character_id;
			entry.character = *behind;
			pending.reserve(std::move(entry));
			const std::optional<pending_entry> claimed = pending.claim(reservation_ticket);
			check(claimed.has_value() && claimed->character.status == stored_character_status::loaded &&
			          claimed->character.row.name == character_name && claimed->character.position.has_value() &&
			          claimed->character.items.size() == 2 && claimed->character.spells.size() == 1 &&
			          claimed->character.buyback.size() == 1 && pending.size() == 0,
			      "async preload: the claim hands over the whole character the preload read, single-use");
		}

		return check.ok();
	}

	npc world_runtime::self_test_creature(std::uint32_t guid, std::int64_t map_id, int x, int y)
	{
		constexpr int test_spawn_id = 1;
		constexpr int test_creature_id = 1;
		constexpr int test_hp = 50;
		npc instance;
		instance.entity.set_id(guid);
		instance.entity.set_tile(static_cast<std::int16_t>(x), static_cast<std::int16_t>(y));
		instance.map_id = map_id;
		instance.spawn_id = test_spawn_id;
		instance.creature_id = test_creature_id;
		instance.max_hp = test_hp;
		instance.current_hp = test_hp;
		// its row as a boot read leaves it: unchanged until it moves
		instance.saved = save_image_of(instance);
		return instance;
	}

	bool world_runtime::self_test_creature_activity()
	{
		hb::shared::util::self_test_checks check;
		const auto listed = [](const std::vector<std::uint32_t>& ids, std::uint32_t id)
		{ return std::find(ids.begin(), ids.end(), id) != ids.end(); };

		constexpr std::int64_t field_map = 7;
		constexpr std::int64_t town_map = 9;
		constexpr std::int64_t owner_character = 44;
		constexpr std::int64_t stranger_character = 45;
		constexpr std::uint32_t wolf_guid = creature_guid_base + 1;
		constexpr std::uint32_t pet_guid = creature_guid_base + 2;
		constexpr std::uint32_t hunter_id = 12;
		constexpr int poison_status_id = 6;
		constexpr double woke_at = 100.0;
		constexpr double fight_seconds = 10.0;
		constexpr double sleep_grace_seconds = creature_tuning{}.sleep_grace_seconds;
		constexpr double short_of_grace = sleep_grace_seconds - 0.5;
		constexpr double long_after = 10.0 * sleep_grace_seconds;
		constexpr int heel_x = 30;
		constexpr int heel_y = 31;

		// THE RADIUS is a ratio of the view range (user, 2026-09-30: 1.5x), never a number of its own.
		check(npc_activation_radius_tiles == activation_radius_tiles(creature_tuning{}.activation_view_percent) &&
		          npc_activation_radius_tiles > aoi_radius_tiles && sleep_grace_seconds == 60.0,
		      "creature activity: the activation radius is 1.5x the view range, and the grace is 60 s");

		creature_activity activity;
		activity.add_map(field_map);
		activity.add_map(town_map);
		npc wolf = self_test_creature(wolf_guid, field_map, 10, 10);

		// 1. A CREATURE JOINS ITS MAP ASLEEP: on the roster, not on the tick's list, owed no save.
		activity.enlist(wolf, 0.0);
		check(!wolf.awake && listed(activity.roster_of(field_map), wolf_guid) && activity.awake().empty() &&
		          !activity.has_changed(field_map),
		      "creature activity: a spawned creature is asleep - rostered, not simulated, owed no save");

		// 2. WAKE: a player in range puts it on the tick's list and on its map's save list, once.
		const bool woke = activity.wake(wolf, woke_at);
		const bool woke_twice = activity.wake(wolf, woke_at);
		check(woke && !woke_twice && wolf.awake && activity.awake().size() == 1 && activity.has_changed(field_map) &&
		          !activity.has_changed(town_map),
		      "creature activity: a wake lists it once for the tick and once for its own map's save step");

		// 3. STAY AWAKE: the player left long ago, but it is mid-fight - each unfinished thing alone keeps it up.
		const double later = woke_at + long_after;
		wolf.target_id = hunter_id;
		wolf.state = npc::ai_state::chase;
		const bool chasing_stays = !creature_activity::may_sleep(wolf, later, sleep_grace_seconds);
		wolf.target_id = 0;
		wolf.state = npc::ai_state::wander;
		wolf.path.assign(1, hb::shared::game::tile_coord{11, 10});
		wolf.path_index = 0;
		const bool walking_stays = !creature_activity::may_sleep(wolf, later, sleep_grace_seconds);
		wolf.path_index = wolf.path.size();
		wolf.moving_streamed = true;
		const bool gliding_stays = !creature_activity::may_sleep(wolf, later, sleep_grace_seconds);
		wolf.moving_streamed = false;
		wolf.flinch_until = later + fight_seconds;
		const bool staggered_stays = !creature_activity::may_sleep(wolf, later, sleep_grace_seconds);
		wolf.flinch_until = 0.0;
		check(chasing_stays && walking_stays && gliding_stays && staggered_stays,
		      "creature activity: a disturbed creature stays awake after the player leaves - a target, a path, "
		      "a glide and a stagger each hold it");

		// 4. A TIMED STATUS runs its whole cycle: awake until it is gone.
		active_status poison;
		poison.status_effect_id = poison_status_id;
		poison.expires_at = later + fight_seconds;
		wolf.statuses.push_back(poison);
		const bool afflicted_stays = !creature_activity::may_sleep(wolf, later, sleep_grace_seconds);
		wolf.statuses.clear();
		// An indefinite status that never ticks (an aura) has no work, so it keeps nobody awake.
		active_status aura;
		aura.status_effect_id = poison_status_id;
		wolf.statuses.push_back(aura);
		const bool aura_settled = creature_activity::is_settled(wolf, later);
		wolf.statuses.clear();
		check(afflicted_stays && aura_settled && creature_activity::is_settled(wolf, later),
		      "creature activity: a timed status keeps its carrier awake until it expires; an indefinite quiet one "
		      "(an aura) does not");

		// 5. THE GRACE: settled is not enough - no player in range for the whole 60 s, counted from the last one.
		check(!creature_activity::may_sleep(wolf, woke_at + short_of_grace, sleep_grace_seconds) &&
		          creature_activity::may_sleep(wolf, woke_at + sleep_grace_seconds, sleep_grace_seconds),
		      "creature activity: a settled creature sleeps at the grace, not before");
		const double seen_again = woke_at + short_of_grace;
		activity.wake(wolf, seen_again);
		check(!creature_activity::may_sleep(wolf, woke_at + sleep_grace_seconds, sleep_grace_seconds) &&
		          creature_activity::may_sleep(wolf, seen_again + sleep_grace_seconds, sleep_grace_seconds),
		      "creature activity: a player back in range restarts the grace");

		// 6. SLEEP: off the tick's list; a wake brings it back.
		activity.put_to_sleep(wolf);
		check(!wolf.awake && activity.awake().empty() && !creature_activity::may_sleep(wolf, later, sleep_grace_seconds),
		      "creature activity: a sleeping creature is off the tick's list");
		check(activity.wake(wolf, later) && activity.awake().size() == 1,
		      "creature activity: a returning player wakes it again");

		// 7. A SUMMON is awake from the start, never sleeps and is never owed a save (it has no row).
		npc pet = self_test_creature(pet_guid, field_map, 12, 12);
		pet.summoner_character_id = owner_character;
		pet.state = npc::ai_state::wander;
		activity.enlist(pet, woke_at);
		check(pet.awake && listed(activity.summons(), pet_guid) && !pet.save_listed &&
		          !creature_activity::may_sleep(pet, later, sleep_grace_seconds) && !take_creature_save(pet, later, true).has_value(),
		      "creature activity: a summon is always awake and never saved");

		// 8. A SUMMON FOLLOWS ITS OWNER'S MAP: left behind on the old map, it lands at heel on the new one.
		pet.target_id = hunter_id;
		pet.state = npc::ai_state::chase;
		check(summon_left_behind(pet, owner_character, town_map) && !summon_left_behind(pet, owner_character, field_map) &&
		          !summon_left_behind(pet, stranger_character, town_map) && !summon_left_behind(wolf, 0, town_map),
		      "creature activity: only a live summon of that owner on another map is brought along");
		move_summon_to_owner(activity, pet, town_map, heel_x, heel_y, later);
		check(pet.map_id == town_map && pet.entity.tile_x() == heel_x &&
		          pet.entity.tile_y() == heel_y && pet.state == npc::ai_state::follow && pet.target_id == 0 && pet.awake &&
		          listed(activity.roster_of(town_map), pet_guid) && !listed(activity.roster_of(field_map), pet_guid) &&
		          !summon_left_behind(pet, owner_character, town_map),
		      "creature activity: a summon follows its owner across maps - rostered there, at heel, still awake");

		// 9. DEATH AND REAPING keep the lists right: a corpse leaves the tick, a reaped one leaves everything.
		activity.mark_dead(wolf);
		wolf.dead = true;
		const bool corpse_listed = listed(activity.corpses(), wolf_guid) && !listed(activity.awake(), wolf_guid);
		const bool corpse_stays_down = !activity.wake(wolf, later) && !wolf.awake;
		activity.retire(wolf);
		activity.retire(pet);
		check(corpse_listed && corpse_stays_down && activity.corpses().empty() && activity.awake().empty() &&
		          activity.summons().empty() && activity.roster_of(field_map).empty() &&
		          activity.roster_of(town_map).empty() && !activity.has_changed(field_map),
		      "creature activity: a corpse stops simulating and cannot be woken; a reaped creature leaves every list");

		return check.ok();
	}

	bool world_runtime::self_test_creature_swing_rest()
	{
		hb::shared::util::self_test_checks check;
		// melee-combat-timing.md: rest = max(floor, attack_delay_ms - rand(0..variance)), as 1999's NpcProcess.
		constexpr int slime_delay_ms = 2100; // the slime row HB-0258 measured
		constexpr double unscaled = 1.0;
		constexpr int full_variance_ms = creature_tuning{}.attack_variance_ms;
		constexpr double min_rest = creature_tuning{}.attack_min_seconds;
		constexpr double tolerance = 1e-9;
		constexpr int no_tick = 0; // the 300 ms tick rounding is self_test_creature_cadence's
		constexpr double slime_longest_seconds = 2.1;
		constexpr double slime_shortest_seconds = 1.4; // 2100 ms less the whole 700 ms variance
		const double longest = creature_swing_rest_seconds(slime_delay_ms, 0, min_rest, no_tick, unscaled);
		const double shortest =
			creature_swing_rest_seconds(slime_delay_ms, full_variance_ms, min_rest, no_tick, unscaled);
		check(std::abs(longest - slime_longest_seconds) < tolerance,
		      "swing rest: no variance rolled rests the whole attack delay");
		check(std::abs(shortest - slime_shortest_seconds) < tolerance,
		      "swing rest: the full variance shaves 700 ms off the delay");
		bool inside = true;
		for (int variance_ms = 0; variance_ms <= full_variance_ms; ++variance_ms)
		{
			const double rest = creature_swing_rest_seconds(slime_delay_ms, variance_ms, min_rest, no_tick, unscaled);
			inside = inside && rest >= shortest - tolerance && rest <= longest + tolerance;
		}
		check(inside, "swing rest: every roll lands between the shaved delay and the delay, never past it");
		// THE FLOOR: a fast creature never strikes faster than the floor, whatever is rolled.
		constexpr int fast_delay_ms = 800;
		check(std::abs(creature_swing_rest_seconds(fast_delay_ms, full_variance_ms, min_rest, no_tick, unscaled) -
		               min_rest) < tolerance,
		      "swing rest: the floor holds when the variance would cut below it");
		// A SLOWING STATUS stretches the result, floor included (the 1999 freeze's +50%).
		constexpr double chilled = 1.5;
		check(std::abs(creature_swing_rest_seconds(slime_delay_ms, 0, min_rest, no_tick, chilled) -
		               slime_longest_seconds * chilled) < tolerance,
		      "swing rest: a slowing status stretches the rest");
		check(std::abs(creature_swing_rest_seconds(fast_delay_ms, full_variance_ms, min_rest, no_tick, chilled) -
		               min_rest * chilled) < tolerance,
		      "swing rest: a slowing status stretches the floor too");
		// THE FLOOR AND THE VARIANCE ARE CONFIG (creatures.attack_min_seconds / attack_variance_ms): a raised floor holds.
		constexpr double raised_floor_seconds = 1.8;
		check(std::abs(creature_swing_rest_seconds(slime_delay_ms, full_variance_ms, raised_floor_seconds, no_tick,
		                                           unscaled) -
		               raised_floor_seconds) < tolerance,
		      "swing rest: a raised creatures.attack_min_seconds is the new floor");
		// THE THREE GLOBAL FACTORS: 1.0 is the authored value, health never rolls below 1, a doubled rate halves the wait.
		constexpr int rolled = 15;
		constexpr int delay_ms = 4000;
		check(scaled_creature_damage(rolled, 1.0) == rolled && scaled_creature_damage(rolled, 2.0) == 30 &&
		          scaled_creature_damage(rolled, 0.5) == 8 && scaled_creature_damage(rolled, 0.0) == 0,
		      "creature factors: damage is the roll times the factor, rounded");
		check(scaled_creature_health(rolled, 1.0) == rolled && scaled_creature_health(rolled, 3.0) == 45 &&
		          scaled_creature_health(1, 0.01) == 1,
		      "creature factors: health is the roll times the factor, never below 1");
		check(std::abs(respawn_delay_seconds(delay_ms, 1.0) - 4.0) < tolerance &&
		          std::abs(respawn_delay_seconds(delay_ms, 2.0) - 2.0) < tolerance &&
		          std::abs(respawn_delay_seconds(delay_ms, 0.5) - 8.0) < tolerance,
		      "creature factors: the respawn rate divides the countdown");
		constexpr int max_hp = 87;
		check(revive_hp_of(max_hp, 1.0) == max_hp && revive_hp_of(max_hp, 0.5) == 43 && revive_hp_of(max_hp, 0.001) == 1 &&
		          revive_hp_of(1, 0.5) == 1,
		      "revive: the Revive button stands a player up at the configured share of max hp, at least 1");
		return check.ok();
	}

	bool world_runtime::self_test_creature_regen(hb::shared::db::database& world, map_service& maps)
	{
		hb::shared::util::self_test_checks check;
		constexpr std::uint32_t creature_guid = creature_guid_base + 1;
		constexpr std::int64_t any_map = 1;
		constexpr std::int64_t summoner = 9;
		constexpr std::uint32_t some_target = 31;
		constexpr int home = 10;
		constexpr double start = 1000.0;
		constexpr double step_seconds = 0.05; // one sim tick
		constexpr double tolerance = 1e-6;
		constexpr int max_hp = 200;
		constexpr int delay_ms = 5000;
		constexpr int tick_ms = 1000;
		constexpr double one_percent = 0.01;
		constexpr double delay_seconds = 5.0;

		// THE TWO USER RULINGS (2026-10-03): damage or a held target restarts the wait, and the percent is a fraction.
		check(regen_clock_restarts(true, false) && regen_clock_restarts(false, true) && !regen_clock_restarts(false, false),
		      "creature regen: damage taken or a held target restarts the wait, nothing else");
		check(regen_tick_amount(max_hp, one_percent) == 2 && regen_tick_amount(18, one_percent) == 1 &&
		          regen_tick_amount(3060, one_percent) == 30 && regen_tick_amount(max_hp, 100.0) == max_hp &&
		          regen_tick_amount(max_hp, 0.0) == 1,
		      "creature regen: a tick is the fraction of max hp, floored, at least 1 and at most the pool");

		self_test_rig rig(world, maps);
		check(rig.loaded, "creature regen: the catalogs load");
		if (!rig.loaded)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const auto wounded = [&](int hp)
		{
			npc subject = self_test_creature(creature_guid, any_map, home, home);
			subject.max_hp = max_hp;
			subject.current_hp = hp;
			subject.regen_delay_ms = delay_ms;
			subject.regen_percent = one_percent;
			subject.regen_tick_ms = tick_ms;
			return subject;
		};
		// Runs the regen step tick by tick until full or `limit_seconds`; the seconds it took.
		const auto run_to_full = [&](npc& subject, double from, double limit_seconds)
		{
			const int steps = static_cast<int>(limit_seconds / step_seconds);
			for (int step = 0; step <= steps; ++step)
			{
				const double now = from + step * step_seconds;
				sim.step_creature_regen(subject, now);
				if (subject.current_hp >= subject.max_hp)
				{
					return now - from;
				}
			}
			return -1.0;
		};

		// THE WAIT AND THE TICK: nothing for regen_time, then one tick every regen_tick until full.
		npc subject = wounded(max_hp - 10);
		sim.restart_regen_clock(subject, start);
		sim.step_creature_regen(subject, start + delay_seconds - step_seconds);
		check(subject.current_hp == max_hp - 10 && subject.regen_pending && !subject.regenerating &&
		          !creature_activity::is_settled(subject, start),
		      "creature regen: nothing is restored inside regen_time, and a wounded creature is not settled");
		sim.step_creature_regen(subject, start + delay_seconds);
		sim.step_creature_regen(subject, start + delay_seconds + step_seconds);
		check(subject.current_hp == max_hp - 8 && subject.regenerating,
		      "creature regen: the first tick lands when regen_time is up, and the next only a regen_tick later");
		const double took = run_to_full(subject, start + delay_seconds + step_seconds, 60.0);
		check(took > 0.0 && std::abs(took + step_seconds - 4.0) < step_seconds + tolerance && !subject.regenerating &&
		          !subject.regen_pending && creature_activity::is_settled(subject, start),
		      "creature regen: 10 hp at 2 a tick is full four ticks after the first, and then it may settle");

		// THE RESTART: a held target, and a blow, each start the wait over.
		npc hunting = wounded(1);
		sim.restart_regen_clock(hunting, start);
		hunting.target_id = some_target;
		sim.step_creature_regen(hunting, start + delay_seconds * 3);
		check(hunting.current_hp == 1 && hunting.regen_ready_time == start + delay_seconds * 3 + delay_seconds,
		      "creature regen: a creature holding a target does not regenerate and its wait starts over");
		hunting.target_id = 0;
		sim.step_creature_regen(hunting, start + delay_seconds * 4);
		check(hunting.current_hp == 3 && hunting.regenerating, "creature regen: the target dropped, it starts after regen_time");
		sim.restart_regen_clock(hunting, start + delay_seconds * 4);
		sim.step_creature_regen(hunting, start + delay_seconds * 4 + step_seconds);
		check(hunting.current_hp == 3 && !hunting.regenerating, "creature regen: a blow interrupts the run and restarts the wait");

		// NEVER: a summon, a corpse, a template that authors none, and the master switch off.
		npc pet = wounded(1);
		pet.summoner_character_id = summoner;
		npc corpse = wounded(1);
		corpse.dead = true;
		npc unauthored = wounded(1);
		unauthored.regen_percent = 0.0;
		for (npc* never : {&pet, &corpse, &unauthored})
		{
			sim.step_creature_regen(*never, start + delay_seconds * 10);
		}
		check(pet.current_hp == 1 && corpse.current_hp == 1 && unauthored.current_hp == 1 && !pet.regen_pending &&
		          !unauthored.regen_pending,
		      "creature regen: a summon, a corpse and a creature with no regen authored never regenerate");
		npc switched = wounded(1);
		world_config off = build_world_config(nlohmann::json::object());
		off.creatures.regen_enabled = false;
		sim.apply_config(off);
		sim.step_creature_regen(switched, start + delay_seconds * 10);
		check(switched.current_hp == 1 && !switched.regen_pending && creature_activity::is_settled(switched, start),
		      "creature regen: creatures.regen_enabled off restores nothing and lets a wounded creature settle");
		sim.apply_config(build_world_config(nlohmann::json::object()));
		sim.step_creature_regen(switched, start + delay_seconds * 10);
		check(switched.current_hp == 3, "creature regen: switched back on, the next tick restores");

		// MEASURED ON THE REAL TEMPLATES: 1 hp to full, from the moment it is left alone.
		constexpr int slime_id = 1;
		constexpr int demon_id = 37;
		constexpr double measure_limit_seconds = 600.0;
		for (const int creature_id : {slime_id, demon_id})
		{
			const creature_template* tmpl = sim.m_creatures.template_of(creature_id);
			check(tmpl != nullptr, "creature regen: the measured template exists");
			if (tmpl == nullptr)
			{
				continue;
			}
			for (const int pool : {tmpl->hp_min, tmpl->hp_max})
			{
				npc measured = self_test_creature(creature_guid, any_map, home, home);
				sim.apply_creature_template(measured, *tmpl, 0);
				measured.max_hp = pool;
				measured.current_hp = 1;
				sim.restart_regen_clock(measured, start);
				const double seconds = run_to_full(measured, start, measure_limit_seconds);
				const int amount = regen_tick_amount(pool, tmpl->regen_percent);
				const int ticks = (pool - 1 + amount - 1) / amount;
				const double expected = (tmpl->regen_time + (ticks - 1) * tmpl->regen_tick) / hb::shared::units::milliseconds_per_second;
				log::info("creature regen measured: '{}' max hp {} from 1 hp is full {:.1f} s after it is left alone "
				          "(wait {} ms, then {} tick(s) of {} hp every {} ms)",
				          tmpl->internal_name, pool, seconds, tmpl->regen_time, ticks, amount, tmpl->regen_tick);
				check(seconds >= 0.0 && std::abs(seconds - expected) <= ticks * step_seconds + step_seconds,
				      "creature regen: the measured time to full is the wait plus the ticks");
			}
		}
		return check.ok();
	}

	bool world_runtime::self_test_creature_save_cycle()
	{
		using script = std::vector<scripted_persistence_backend::scripted_failure>;
		hb::shared::util::self_test_checks check;

		constexpr std::int64_t quiet_map = 3;
		constexpr std::int64_t busy_map = 5;
		constexpr std::int64_t crowded_map = 8;
		constexpr std::size_t live_map_count = 79;
		constexpr std::size_t busy_population = 500;
		constexpr std::size_t busy_awake = 7;
		constexpr std::size_t busy_moved = 4;
		constexpr std::size_t writer_cap = 100;
		constexpr std::size_t crowded_population = 150;
		constexpr std::uint32_t busy_first_guid = creature_guid_base + 1000;
		constexpr std::uint32_t crowded_first_guid = creature_guid_base + 5000;
		constexpr double tolerance = 1e-9;
		constexpr double boot = 1000.0;
		constexpr double first_step_at = 1010.0;
		constexpr double second_step_at = 1020.0;
		constexpr double slept_at = 1030.0;
		constexpr double third_step_at = 1040.0;
		constexpr double fourth_step_at = 1050.0;
		constexpr double shutdown_at = 1060.0;

		// 1. THE CYCLE: 300 s shared out over the live maps, in the order they joined, never caught up in a burst.
		const double interval = creature_activity::step_interval_seconds(live_map_count);
		check(creature_activity::save_cycle_seconds == 300.0 &&
		          std::abs(interval * static_cast<double>(live_map_count) - creature_activity::save_cycle_seconds) <
		              tolerance &&
		          std::abs(creature_activity::step_interval_seconds(0) - creature_activity::save_cycle_seconds) < tolerance,
		      "creature saves: the step interval is the 300 s cycle divided by the live map count");
		{
			creature_activity cycle;
			cycle.add_map(busy_map);
			cycle.add_map(quiet_map);
			cycle.add_map(crowded_map);
			cycle.add_map(quiet_map); // already known: no second place in the cycle
			const double step = creature_activity::step_interval_seconds(cycle.map_count());
			cycle.start_cycle(boot);
			const bool early = cycle.take_due_map(boot + step - tolerance).has_value();
			const std::optional<std::int64_t> first = cycle.take_due_map(boot + step);
			const bool twice = cycle.take_due_map(boot + step).has_value();
			const std::optional<std::int64_t> second = cycle.take_due_map(boot + 2.0 * step);
			const std::optional<std::int64_t> third = cycle.take_due_map(boot + 3.0 * step);
			const std::optional<std::int64_t> wrapped = cycle.take_due_map(boot + 4.0 * step);
			check(cycle.map_count() == 3 && !early && !twice && first == busy_map && second == quiet_map &&
			          third == crowded_map && wrapped == busy_map,
			      "creature saves: one map per step, in joining order, and the cycle wraps after the last");
			// a stall of ten cycles: ONE step when the loop comes back, then the normal wait
			const double after_stall = boot + 10.0 * creature_activity::save_cycle_seconds;
			const std::optional<std::int64_t> resumed = cycle.take_due_map(after_stall);
			check(resumed == quiet_map && !cycle.take_due_map(after_stall + step - tolerance).has_value() &&
			          cycle.take_due_map(after_stall + step) == crowded_map,
			      "creature saves: a stalled loop resumes the cycle - it never queues the missed steps in a burst");
		}

		persistence_settings fast;
		fast.flush_linger = std::chrono::milliseconds{1};
		fast.max_ops_per_transaction = writer_cap;
		auto backend = std::make_unique<scripted_persistence_backend>(script{});
		const scripted_persistence_backend& fake = *backend;
		persistence_worker worker(std::move(backend), fast);
		check(worker.start(), "creature saves: the scripted worker starts");
		// pump until everything queued so far has committed, by the worker's own tick-side count
		const auto land = [&worker](std::uint64_t expected)
		{
			constexpr int max_waits = 2000;
			for (int waits = 0; waits < max_waits && worker.stats().committed_ops < expected; ++waits)
			{
				worker.pump();
				std::this_thread::sleep_for(std::chrono::milliseconds{1});
			}
			return worker.stats().committed_ops;
		};

		// The world: a busy map of 500 creatures of which 7 are awake and 4 of those moved, a quiet map, and a
		// crowded one. The step reaches creatures ONLY through this lookup, which counts every call.
		creature_activity activity;
		activity.add_map(quiet_map);
		activity.add_map(busy_map);
		activity.add_map(crowded_map);
		std::vector<npc> population;
		population.reserve(busy_population + crowded_population);
		for (std::size_t index = 0; index < busy_population; ++index)
		{
			population.push_back(self_test_creature(busy_first_guid + static_cast<std::uint32_t>(index), busy_map,
			                                        static_cast<int>(index), 1));
		}
		for (std::size_t index = 0; index < crowded_population; ++index)
		{
			population.push_back(self_test_creature(crowded_first_guid + static_cast<std::uint32_t>(index),
			                                        crowded_map, static_cast<int>(index), 2));
		}
		std::unordered_map<std::uint32_t, npc*> by_guid;
		for (npc& instance : population)
		{
			activity.enlist(instance, boot);
			by_guid.emplace(instance.entity.id(), &instance);
		}
		std::size_t lookups = 0;
		const npc_lookup find = [&by_guid, &lookups](std::uint32_t id) -> npc*
		{
			++lookups;
			const auto found = by_guid.find(id);
			return found != by_guid.end() ? found->second : nullptr;
		};
		const auto step_right = [](npc& instance)
		{ instance.entity.set_tile(static_cast<std::int16_t>(instance.entity.tile_x() + 1), instance.entity.tile_y()); };
		for (std::size_t index = 0; index < busy_awake; ++index)
		{
			activity.wake(population[index], boot);
			if (index < busy_moved)
			{
				step_right(population[index]);
			}
		}

		// 2. SKIP: a map where nothing was awake costs no lookup and queues nothing.
		const creature_save_step quiet = save_map_creatures(activity, quiet_map, find, worker, first_step_at, false);
		check(quiet.examined == 0 && quiet.written == 0 && lookups == 0 &&
		          activity.map_last_synced_seconds(quiet_map) == first_step_at,
		      "creature saves: a map with nothing awake since its last step is skipped without a scan");

		// 3. K AWAKE = K TOUCHED, and rows written = creatures changed: 7 lookups on a map of 500, 4 rows.
		const creature_save_step busy = save_map_creatures(activity, busy_map, find, worker, first_step_at, false);
		check(busy.examined == busy_awake && lookups == busy_awake && busy.changed == busy_moved &&
		          busy.written == busy_moved && land(busy_moved) == busy_moved,
		      "creature saves: a step on a map with K creatures awake touches K - never the map's 500, never the "
		      "world - and writes exactly the ones that changed");
		check(population[0].last_synced_seconds == first_step_at && population[busy_moved].last_synced_seconds == 0.0 &&
		          activity.map_last_synced_seconds(busy_map) == first_step_at,
		      "creature saves: a written creature and its map carry the time they were last synced");

		// 4. STILL AWAKE = STILL LISTED: the next step looks at the same 7 and, nothing having moved, writes none.
		lookups = 0;
		const creature_save_step again = save_map_creatures(activity, busy_map, find, worker, second_step_at, false);
		check(again.examined == busy_awake && lookups == busy_awake && again.written == 0,
		      "creature saves: creatures still awake stay listed, and an unchanged one is not written twice");

		// 5. ONE GATE: a creature saved as it falls asleep is not written again by its map's step.
		npc& sleeper = population[0];
		step_right(sleeper);
		std::optional<write_op> sleep_row = take_creature_save(sleeper, slept_at, false);
		const bool saved_at_sleep = sleep_row.has_value();
		if (sleep_row.has_value())
		{
			worker.enqueue(single_statement_unit(unit_creature_sleep_save, std::move(*sleep_row)));
		}
		const bool second_gate_closed = !take_creature_save(sleeper, slept_at, false).has_value();
		activity.put_to_sleep(sleeper);
		const creature_save_step after_sleep = save_map_creatures(activity, busy_map, find, worker, third_step_at, false);
		const std::uint64_t landed_after_sleep = land(busy_moved + 1);
		const std::string sleeper_row = std::format("{}:{}", spawned_creatures_table, sleeper.entity.id());
		const auto sleeper_writes = std::count(fake.landed().begin() + static_cast<std::ptrdiff_t>(busy_moved),
		                                       fake.landed().end(), sleeper_row);
		check(saved_at_sleep && second_gate_closed && after_sleep.examined == busy_awake && after_sleep.written == 0 &&
		          landed_after_sleep == busy_moved + 1 && sleeper_writes == 1,
		      "creature saves: a creature saved at sleep and unchanged at its map's step is written exactly once");
		lookups = 0;
		const creature_save_step dropped = save_map_creatures(activity, busy_map, find, worker, fourth_step_at, false);
		check(dropped.examined == busy_awake - 1 && lookups == busy_awake - 1 && !sleeper.save_listed,
		      "creature saves: once asleep and synced it leaves its map's list until it is woken again");

		// 6. THE WRITER'S CAP: a map with 150 changed creatures is one unit, split over transactions, all landed.
		for (std::size_t index = busy_population; index < population.size(); ++index)
		{
			activity.wake(population[index], fourth_step_at);
			step_right(population[index]);
		}
		const std::size_t commits_before = fake.commits();
		const std::uint64_t landed_before = worker.stats().committed_ops;
		const creature_save_step crowded =
			save_map_creatures(activity, crowded_map, find, worker, fourth_step_at, false);
		const std::uint64_t landed_crowded = land(landed_before + crowded_population) - landed_before;
		check(crowded.written == crowded_population && crowded_population > writer_cap &&
		          landed_crowded == crowded_population && fake.commits() - commits_before >= 2,
		      "creature saves: a map past the writer's 100-statement cap lands whole, over more than one transaction");

		// 7. THE DEBUG FULL RESAVE writes a whole map, changed or not - and only that map.
		const std::uint64_t landed_before_resave = worker.stats().committed_ops;
		const creature_save_step resaved = save_map_creatures(activity, busy_map, find, worker, fourth_step_at, true);
		check(resaved.examined == busy_population && resaved.written == busy_population &&
		          land(landed_before_resave + busy_population) == landed_before_resave + busy_population,
		      "creature saves: the forced resave writes every creature of the one map its step names");

		// 8. SHUTDOWN writes everything still owed - asleep, awake, listed or not - through the same gate, and skips
		// a corpse and a summon.
		constexpr std::size_t moved_asleep = 3;
		constexpr std::size_t corpse_index = busy_awake + moved_asleep;
		constexpr std::size_t summon_index = corpse_index + 1;
		constexpr std::int64_t owner_character = 44;
		step_right(population[1]); // awake and listed
		for (std::size_t index = busy_awake; index < busy_awake + moved_asleep; ++index)
		{
			step_right(population[index]); // asleep, never listed: only the shutdown walk can find these
		}
		step_right(population[corpse_index]);
		population[corpse_index].dead = true;
		step_right(population[summon_index]);
		population[summon_index].summoner_character_id = owner_character;
		write_unit shutdown = take_all_creature_saves(population, shutdown_at, false);
		const std::size_t shutdown_rows = shutdown.ops.size();
		const std::uint64_t landed_before_shutdown = worker.stats().committed_ops;
		worker.enqueue(std::move(shutdown));
		const std::uint64_t landed_shutdown = land(landed_before_shutdown + shutdown_rows) - landed_before_shutdown;
		write_unit nothing_left = take_all_creature_saves(population, shutdown_at, false);
		check(shutdown_rows == 1 + moved_asleep && landed_shutdown == shutdown_rows && nothing_left.ops.empty(),
		      "creature saves: shutdown writes every changed creature once, awake or asleep, and no corpse or summon");
		const creature_save_step after_shutdown = save_map_creatures(activity, busy_map, find, worker, shutdown_at, false);
		check(after_shutdown.written == 0, "creature saves: a step after the shutdown save has nothing left to write");

		worker.stop_and_drain();
		return check.ok();
	}

	bool world_runtime::self_test_content_refresh()
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr int old_attack_delay_ms = 1000;
		constexpr int new_attack_delay_ms = 1400;
		constexpr int old_hp_min = 40;
		constexpr int old_hp_max = 60;
		constexpr int new_hp_min = 20;
		constexpr int new_hp_max = 30;
		constexpr int rolled_hp = 55;
		constexpr int hurt_hp = 10;
		constexpr int new_damage_min = 7;
		constexpr int new_damage_max = 9;
		constexpr int new_sight_range = 9;
		constexpr int sight_floor = 4; // combat.creature_min_sight_range_tiles as seeded; this template is passive
		constexpr std::uint16_t old_display_id = 12;
		constexpr std::uint16_t new_display_id = 13;
		constexpr std::int64_t summoner = 77;

		creature_template tmpl;
		tmpl.id = 1;
		tmpl.internal_name = "self_test_creature";
		tmpl.display_id = old_display_id;
		tmpl.hp_min = old_hp_min;
		tmpl.hp_max = old_hp_max;
		tmpl.attack_delay_ms = old_attack_delay_ms;
		tmpl.faction = static_cast<int>(game::faction::enemy);
		creature_spawn_def spawn;
		spawn.id = 1;
		spawn.creature_id = tmpl.id;

		const auto spawned = [&tmpl, &spawn, sight_floor](int current_hp)
		{
			npc instance;
			init_npc_from_template(instance, tmpl, spawn, sight_floor);
			instance.max_hp = rolled_hp;
			instance.current_hp = current_hp;
			return instance;
		};
		npc healthy = spawned(rolled_hp);
		npc hurt = spawned(hurt_hp);
		npc summon = spawned(rolled_hp);
		summon.summoner_character_id = summoner;
		summon.entity.set_faction(game::faction::aresden);

		// 1. NOTHING MOVED: a refresh against the same template changes nothing and announces nothing.
		const creature_refresh idle = refresh_creature(healthy, tmpl, sight_floor);
		check(!idle.reannounce && !idle.vitals_clamped && healthy.max_hp == rolled_hp &&
		          healthy.current_hp == rolled_hp && healthy.attack_delay_ms == old_attack_delay_ms,
		      "content refresh: an unchanged template leaves a live creature exactly as it was");

		// 2. THE TEMPLATE MOVED: slower swing, a lower HP range, new damage, a new sight range.
		tmpl.attack_delay_ms = new_attack_delay_ms;
		tmpl.hp_min = new_hp_min;
		tmpl.hp_max = new_hp_max;
		tmpl.damage_min = new_damage_min;
		tmpl.damage_max = new_damage_max;
		tmpl.sight_range = new_sight_range;
		const creature_refresh moved = refresh_creature(healthy, tmpl, sight_floor);
		check(healthy.attack_delay_ms == new_attack_delay_ms && healthy.damage_min == new_damage_min &&
		          healthy.damage_max == new_damage_max && healthy.aggro_radius == new_sight_range,
		      "content refresh: a live creature takes the changed attack delay, damage range and radii");
		check(moved.vitals_clamped && healthy.max_hp == new_hp_max && healthy.current_hp == new_hp_max,
		      "content refresh: its rolled maximum is pulled into the new range and its HP clamped to it");
		check(moved.reannounce, "content refresh: a changed swing speed is on the wire, so observers are told again");
		const creature_refresh hurt_moved = refresh_creature(hurt, tmpl, sight_floor);
		check(hurt_moved.vitals_clamped && hurt.max_hp == new_hp_max && hurt.current_hp == hurt_hp,
		      "content refresh: a creature already below the new maximum keeps the HP it has");

		// 3. A RAISED RANGE lifts the maximum and never heals.
		tmpl.hp_min = old_hp_max;
		tmpl.hp_max = old_hp_max;
		const creature_refresh raised = refresh_creature(hurt, tmpl, sight_floor);
		check(raised.vitals_clamped && hurt.max_hp == old_hp_max && hurt.current_hp == hurt_hp,
		      "content refresh: a raised HP range lifts the maximum and leaves the current HP alone");

		// 4. LOOK AND TEAM: a new display id is announced; a summon keeps its summoner's faction.
		tmpl.display_id = new_display_id;
		tmpl.faction = static_cast<int>(game::faction::neutral);
		const creature_refresh relooked = refresh_creature(summon, tmpl, sight_floor);
		check(relooked.reannounce && summon.entity.display_id() == new_display_id &&
		          summon.entity.get_faction() == game::faction::aresden,
		      "content refresh: a summon takes the new look and keeps its summoner's faction");
		static_cast<void>(refresh_creature(healthy, tmpl, sight_floor));
		check(healthy.entity.get_faction() == game::faction::neutral,
		      "content refresh: a spawned creature takes its template's new faction");

		// 5. HELD ITEMS: the maximum durability follows the definition, the current value is kept and clamped.
		constexpr std::uint16_t old_max_durability = 100;
		constexpr std::uint16_t worn_to = 80;
		constexpr int lowered_max = 60;
		constexpr int raised_max = 150;
		hb::shared::net::inventory_item sword;
		sword.max_durability = old_max_durability;
		sword.current_durability = worn_to;
		check(!refresh_item_durability(sword, old_max_durability) && sword.current_durability == worn_to,
		      "content refresh: an unchanged maximum durability changes nothing");
		check(refresh_item_durability(sword, raised_max) && sword.max_durability == raised_max &&
		          sword.current_durability == worn_to,
		      "content refresh: a raised maximum durability keeps the current wear");
		check(refresh_item_durability(sword, lowered_max) && sword.max_durability == lowered_max &&
		          sword.current_durability == lowered_max,
		      "content refresh: a lowered maximum durability clamps the current value to it");
		hb::shared::net::inventory_item trinket; // 0/0: indestructible
		check(refresh_item_durability(trinket, lowered_max) && trinket.current_durability == lowered_max,
		      "content refresh: an item that becomes wearable starts whole, never broken");
		check(refresh_item_durability(sword, 0) && sword.max_durability == 0 && sword.current_durability == 0,
		      "content refresh: an item that becomes indestructible reads 0/0");
		return check.ok();
	}

	bool world_runtime::self_test_chase_replan_rule()
	{
		hb::shared::util::self_test_checks check;

		constexpr std::uint32_t prey_id = 12;
		constexpr std::uint32_t other_prey_id = 13;
		constexpr hb::shared::game::tile_coord from{10, 10};
		constexpr hb::shared::game::tile_coord further{11, 10};
		constexpr hb::shared::game::tile_coord prey{20, 10};
		constexpr hb::shared::game::tile_coord prey_moved{21, 10};

		npc chaser;
		chaser.state = npc::ai_state::chase;
		chaser.target_id = prey_id;
		check(chase_replan_due(chaser, from, prey), "chase replan: a chase with no plan searches");

		// The plan a search leaves behind: two steps of path, none taken yet.
		chaser.chase_planned = true;
		chaser.chase_planned_target_id = prey_id;
		chaser.chase_planned_target = prey;
		chaser.chase_planned_from = from;
		chaser.path = {further, {12, 10}};
		chaser.path_index = 0;
		check(!chase_replan_due(chaser, from, prey) && !chase_replan_due(chaser, further, prey),
		      "chase replan: with the target where it was planned to, the path in hand is walked - no search");
		check(chase_replan_due(chaser, from, prey_moved), "chase replan: a target that moved a tile is planned to again");
		chaser.target_id = other_prey_id;
		check(chase_replan_due(chaser, from, prey), "chase replan: another target on the same tile is planned to again");
		chaser.target_id = prey_id;

		// The path ran out short of the target (a partial path to ground it cannot cross).
		chaser.path_index = chaser.path.size();
		check(chase_replan_due(chaser, further, prey),
		      "chase replan: a path that ran out somewhere new is worth one more search from there");
		check(!chase_replan_due(chaser, from, prey),
		      "chase replan: a path that ran out where the last search started is not searched for again");

		// A blocked step throws the plan away, which is the first row again.
		chaser.chase_planned = false;
		check(chase_replan_due(chaser, from, prey), "chase replan: a thrown-away plan searches");
		return check.ok();
	}

	bool world_runtime::self_test_path_search_identity(const map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr std::uint64_t pair_seed = 0x0266;
		constexpr int pairs_per_map = 120;
		constexpr int goal_reach = 24;      // tiles a goal lies within of its start, each axis
		constexpr int start_attempts = 64;  // rolls allowed to find a walkable start
		constexpr int short_budget = 64;    // a budget most searches spend: the partial path and the verdict
		// A hunting field, a map with ground a walker cannot reach, and a town of doors and walls.
		constexpr std::array<std::string_view, 3> probe_maps = {"middleland", "icebound", "aresdencity"};

		hb::shared::util::rng roll(pair_seed);
		game::path_scratch scratch;
		const auto same_search = [&scratch](const game::passability& passable, const game::map_data& map,
		                                    game::tile_coord start, game::tile_coord goal,
		                                    const game::path_options& options)
		{
			game::path_search_cost plain_cost;
			game::path_search_cost scratch_cost;
			const std::vector<game::tile_coord> plain = game::find_path(passable, start, goal, options, &plain_cost);
			scratch.prepare(map.width, map.height);
			const std::vector<game::tile_coord> reused =
				game::find_path(passable, start, goal, scratch, options, &scratch_cost);
			return plain == reused && plain_cost.expanded_nodes == scratch_cost.expanded_nodes &&
			       plain_cost.budget_spent == scratch_cost.budget_spent;
		};

		for (const std::string_view name : probe_maps)
		{
			const game::map_data* map = maps.map_of(maps.id_of(name).value_or(no_map_id));
			check(map != nullptr, "path identity: the probe map is loaded");
			if (map == nullptr)
			{
				continue;
			}
			const map_passability passable(*map);
			game::region_map regions;
			regions.build(passable, map->width, map->height);

			int pairs = 0;
			int arrived = 0;
			int cut_off = 0;
			bool scratch_same = true;
			bool regions_right = true;
			for (int pair = 0; pair < pairs_per_map; ++pair)
			{
				game::tile_coord start{};
				bool placed = false;
				for (int attempt = 0; attempt < start_attempts && !placed; ++attempt)
				{
					start = {roll.range(0, map->width - 1), roll.range(0, map->height - 1)};
					placed = passable.is_walkable(start.x, start.y);
				}
				const game::tile_coord goal{start.x + roll.range(-goal_reach, goal_reach),
				                            start.y + roll.range(-goal_reach, goal_reach)};
				if (!placed || goal == start)
				{
					continue;
				}
				++pairs;
				// The full budget, the short one, and the short one with no partial path.
				const game::path_options full;
				game::path_options brief;
				brief.max_expanded_nodes = short_budget;
				game::path_options strict = brief;
				strict.allow_partial = false;
				scratch_same = scratch_same && same_search(passable, *map, start, goal, full) &&
				               same_search(passable, *map, start, goal, brief) &&
				               same_search(passable, *map, start, goal, strict);

				// A search that did not run out of budget arrives exactly when the regions say it can.
				game::path_search_cost cost;
				const std::vector<game::tile_coord> path = game::find_path(passable, start, goal, full, &cost);
				const bool reached = !path.empty() && path.back() == goal;
				arrived += reached ? 1 : 0;
				cut_off += regions.unreachable(start, goal) ? 1 : 0;
				if (!cost.budget_spent)
				{
					regions_right = regions_right && reached == !regions.unreachable(start, goal);
				}
				else
				{
					regions_right = regions_right && !reached;
				}
			}
			log::info("path identity: '{}' {} pair(s), {} arrived, {} cut off, {} region(s)", name, pairs, arrived,
			          cut_off, regions.region_count());
			check(pairs != 0 && arrived != 0, "path identity: the map gave pairs to search, and some arrive");
			check(scratch_same, "path identity: the reused scratch returns the plain search's path, node count and "
			                    "budget verdict, at a full budget, a short one and with no partial path");
			check(regions_right, "path identity: a goal is cut off by the regions exactly when a full search does "
			                     "not arrive");
		}
		return check.ok();
	}

	bool world_runtime::self_test_creature_sight_floor()
	{
		hb::shared::util::self_test_checks check;

		constexpr int sight_floor = 4;
		constexpr int raised_floor = 6;
		constexpr int short_sight = 2; // slime and giant_ant as authored
		constexpr int long_sight = 9;

		creature_template hunter;
		hunter.id = 1;
		hunter.is_aggressive = true;
		hunter.sight_range = short_sight;
		creature_template grazer = hunter;
		grazer.is_aggressive = false;
		creature_spawn_def spawn;
		spawn.id = 1;
		const auto aggro_of = [&spawn](const creature_template& tmpl, int floor_tiles)
		{
			npc instance;
			init_npc_from_template(instance, tmpl, spawn, floor_tiles);
			return instance.aggro_radius;
		};

		check(aggro_of(hunter, sight_floor) == sight_floor && hunter.sight_range == short_sight,
		      "sight floor: an aggressive creature authored below the floor sees to the floor, its template untouched");
		check(aggro_of(grazer, sight_floor) == short_sight,
		      "sight floor: a passive creature keeps its authored sight range - it never hunts on sight");
		check(aggro_of(hunter, 0) == short_sight, "sight floor: a floor of 0 leaves every creature as authored");
		hunter.sight_range = long_sight;
		check(aggro_of(hunter, sight_floor) == long_sight, "sight floor: a floor never shortens a longer sight range");

		// A content reload of creatures goes through the same list, so a live creature takes the floor too.
		hunter.sight_range = short_sight;
		npc live;
		init_npc_from_template(live, hunter, spawn, 0);
		const bool unfloored = live.aggro_radius == short_sight;
		static_cast<void>(refresh_creature(live, hunter, raised_floor));
		check(unfloored && live.aggro_radius == raised_floor,
		      "sight floor: a reloaded live creature is lifted to the floor like a fresh one");
		return check.ok();
	}

	bool world_runtime::self_test_creature_targeting(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr std::uint32_t hunter_guid = creature_guid_base + 1;
		constexpr std::uint32_t walker_id = 12;
		constexpr std::int64_t walker_character = 44;
		constexpr int wander_tiles = 3;
		constexpr int aggro_tiles = 4;
		constexpr int leash_tiles = 6;
		constexpr int field_half = 10; // the clear ground each side of the spawn point the scenes need
		constexpr int far_east = 9;    // tiles east of the spawn point: beyond the aggro radius of a creature there
		constexpr int near_east = 3;   // inside the aggro radius of a creature one step west of the spawn point
		constexpr int contact_west = 9; // where the far-from-spawn chase takes its target: past the old spawn leash
		constexpr int stray_tiles = leash_tiles + 1; // from the contact point: the first tile past the leash
		constexpr int hop_west = 4;     // a contact point this far west: a chase east strays inside the wander range
		constexpr int sight_gap = 3;    // a player this far from a creature is inside its aggro radius
		constexpr int away_west = 8;   // where the posted creature is left standing, off its post
		constexpr int back_west = 4;   // a tile on its walk back
		constexpr int beyond_west = 9; // a player here is one tile past the posted creature left at away_west
		constexpr int beside_west = 1; // a player here is inside the aggro radius of a creature at back_west
		constexpr int pulled_east = 8; // where the leash-pulled creature of the evade scenes stands
		constexpr int struck_hp = 5;   // a blow's damage in the evade scenes: well under the test creature's hp
		constexpr int ticks_to_decide = 6; // more decisions than a landed blow's flinch can hold a creature for
		constexpr int posted_ticks = 20;
		constexpr int held_ticks = 4;      // decisions made while the target stands still
		constexpr double never = 1.0e12;   // the hunter never strikes: the scenes are about where it goes
		constexpr double glide_seconds = 0.3;
		constexpr double rest_seconds = 0.2;
		constexpr double tick_seconds = 1.0; // longer than a glide and a rest, so every tick decides and steps
		constexpr int walk_back_tick_limit = 200; // a 25% stay roll per finished path: 200 ticks never run out

		self_test_rig rig(world, maps);
		world_runtime& sim = *rig.sim;
		const bool loaded = rig.loaded;

		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		check(loaded && found_field.has_value(),
		      "creature targeting: the catalogs load and a map has clear ground to test on");
		if (!loaded || !found_field.has_value())
		{
			return check.ok();
		}
		const map_identity& field_map = found_field->identity;
		const game::tile_coord centre = found_field->centre;

		double now = 1000.0;
		const auto tile = [&centre](int east) { return static_cast<std::int16_t>(centre.x + east); };
		const auto row = static_cast<std::int16_t>(centre.y);

		// A hostile wanderer on its spawn point, awake, part way down a wander path that leads WEST.
		npc rolled = self_test_creature(hunter_guid, field_map.id, centre.x, centre.y);
		rolled.spawn_x = centre.x;
		rolled.spawn_y = centre.y;
		rolled.is_aggressive = true;
		rolled.entity.set_faction(game::faction::enemy);
		rolled.wander_radius = wander_tiles;
		rolled.aggro_radius = aggro_tiles;
		rolled.leash_radius = leash_tiles;
		rolled.step_interval = glide_seconds;
		rolled.step_pause = rest_seconds;
		rolled.next_attack_time = never;
		npc& hunter = sim.add_npc(std::move(rolled), now);
		sim.wake_creature(hunter, now, scripts::wake_cause::struck);
		hunter.next_decision_time = now;
		hunter.next_step_time = now;
		hunter.path = {{centre.x - 1, centre.y}, {centre.x - 2, centre.y}, {centre.x - 3, centre.y}};
		hunter.path_index = 0;

		// A player to the EAST, out of sight.
		client_session& walker =
			sim.self_test_enter_player(walker_id, walker_character, field_map, tile(far_east), row);

		// 1. NOBODY IN SIGHT: it keeps to its wander path.
		sim.self_test_tick(now, tick_seconds);
		const bool wandered_west = hunter.state == npc::ai_state::wander && hunter.target_id == 0 &&
		                           hunter.entity.tile_x() == centre.x - 1 && hunter.path_index < hunter.path.size();
		check(wandered_west, "creature targeting: with nobody in sight a wanderer takes the next step of its path");

		// 2. A PLAYER STEPS INTO ITS AGGRO RADIUS while path steps remain: acquired at the next decision, and the
		// next step goes toward the player, not on down the wander path.
		sim.self_test_place(walker, tile(near_east), row);
		sim.self_test_tick(now, tick_seconds);
		check(hunter.state == npc::ai_state::chase && hunter.target_id == walker_id,
		      "creature targeting: a wanderer mid-path acquires a hostile player who enters its aggro radius");
		check(hunter.chase_contact == game::tile_coord{centre.x - 1, centre.y},
		      "contact point: an acquisition records the tile the creature stood on as it took the target");
		check(hunter.entity.tile_x() == centre.x && hunter.entity.tile_y() == centre.y,
		      "creature targeting: its next step is toward the player - the wander path is dropped for the target");

		// 2b. THE PLAN IS KEPT (HB-0266): with the target standing still the hunter closes to striking distance on
		// the one search it made, and searches again only when the target steps away.
		const std::size_t searches_at_acquire = sim.m_report_ai.path_calls;
		for (int ticks = 0; ticks < held_ticks; ++ticks)
		{
			sim.self_test_tick(now, tick_seconds);
		}
		check(hunter.state == npc::ai_state::chase && hunter.entity.tile_x() == centre.x + near_east - 1 &&
		          sim.m_report_ai.path_calls == searches_at_acquire,
		      "creature targeting: a chase walks the path it has - no new search while the target stands still");
		sim.self_test_place(walker, tile(near_east + 1), row);
		sim.self_test_tick(now, tick_seconds);
		check(sim.m_report_ai.path_calls == searches_at_acquire + 1 && hunter.entity.tile_x() == centre.x + near_east,
		      "creature targeting: the target steps away, and the chase plans once more and follows");

		// Back to an untargeted wanderer standing on a tile, as a dropped chase leaves it, its last glide over.
		const auto settle = [&sim](npc& subject, int x, int y)
		{
			subject.step_from_x = x;
			subject.step_from_y = y;
			subject.step_started_seconds = 0.0;
			subject.state = npc::ai_state::wander;
			subject.target_id = 0;
			subject.leash_pulled = false;
			subject.post = npc::post_stand::none;
			subject.path.clear();
			subject.path_index = 0;
			subject.chase_planned = false;
			subject.statuses.clear();
			subject.flinch_until = 0.0;
			sim.self_test_place(subject, x, y);
		};
		const auto from_spawn = [&hunter, &centre]()
		{
			return game::chebyshev_distance(hunter.entity.tile_x(), hunter.entity.tile_y(), centre.x, centre.y);
		};

		// 3. THE LEASH IS MEASURED FROM THE POINT OF CONTACT (HB-0272), not from the spawn tile. Far from its
		// spawn - past where the spawn leash refused everything - it acquires, and chases a full chase distance.
		settle(hunter, tile(-contact_west), row);
		sim.self_test_place(walker, tile(-contact_west), row - sight_gap);
		sim.self_test_tick(now, tick_seconds);
		const game::tile_coord far_contact{centre.x - contact_west, centre.y};
		check(contact_west > leash_tiles && hunter.state == npc::ai_state::chase && hunter.target_id == walker_id &&
		          hunter.chase_contact == far_contact,
		      "contact point: a creature standing farther from its spawn than its chase distance still acquires, "
		      "and its contact point is where it stands");
		// The chase runs NORTH, away from the spawn tile. The target stands two tiles past chase_distance from
		// the contact point (HB-0273): kept, and followed until the CREATURE stands at the leash.
		sim.self_test_place(walker, far_contact.x, far_contact.y - leash_tiles - 2);
		bool kept_to_the_edge = true;
		for (int ticks = 0; ticks < walk_back_tick_limit && hunter.entity.tile_y() > far_contact.y - leash_tiles;
		     ++ticks)
		{
			sim.self_test_tick(now, tick_seconds);
			kept_to_the_edge = kept_to_the_edge && hunter.state == npc::ai_state::chase && hunter.target_id == walker_id;
		}
		check(kept_to_the_edge && hunter.entity.tile_y() == far_contact.y - leash_tiles &&
		          hunter.chase_contact == far_contact,
		      "contact point: a target past chase_distance from the contact point is kept - the leash measures the "
		      "creature's own travel, and at chase_distance it still chases");

		// 3b. ITS NEXT STEP takes it past the leash, and the decision after that drops the chase where it stands,
		// with the target two tiles away in plain sight. Outside its wander range that is a LEASH PULL.
		sim.self_test_tick(now, tick_seconds);
		const bool stepped_past = hunter.state == npc::ai_state::chase &&
		                          hunter.entity.tile_y() == far_contact.y - stray_tiles;
		sim.self_test_tick(now, tick_seconds);
		check(stepped_past && hunter.state == npc::ai_state::wander && hunter.target_id == 0 &&
		          hunter.entity.tile_x() == far_contact.x && hunter.entity.tile_y() == far_contact.y - stray_tiles,
		      "contact point: the chase ends when the creature stands chase_distance + 1 from the contact point, "
		      "dropped on that tile");
		check(hunter.leash_pulled && !may_acquire(hunter) && from_spawn() > wander_tiles,
		      "leash pull: dropped by the leash outside its wander range, it stops acquiring targets");
		// The player waits one tile off the spawn tile, on the creature's side: in its sight before it is back.
		sim.self_test_place(walker, tile(-1), row - 1);
		bool took_a_target_while_pulled = false;
		bool ignored_in_sight = false;
		int ticks_ignoring = 0;
		while (ticks_ignoring < walk_back_tick_limit && hunter.target_id == 0)
		{
			sim.self_test_tick(now, tick_seconds);
			++ticks_ignoring;
			took_a_target_while_pulled = took_a_target_while_pulled || (hunter.leash_pulled && hunter.target_id != 0);
			ignored_in_sight = ignored_in_sight ||
			                   (hunter.leash_pulled && hunter.target_id == 0 &&
			                    game::chebyshev_distance(hunter.entity.tile_x(), hunter.entity.tile_y(),
			                                             walker.entity.tile_x(), walker.entity.tile_y()) <= aggro_tiles);
		}
		check(!took_a_target_while_pulled && ignored_in_sight && ticks_ignoring > 1,
		      "leash pull: it ignores a hostile player in its sight while it heads back");
		check(hunter.state == npc::ai_state::chase && hunter.target_id == walker_id && !hunter.leash_pulled &&
		          game::chebyshev_distance(hunter.chase_contact.x, hunter.chase_contact.y, centre.x, centre.y) <=
		              wander_tiles,
		      "leash pull: its wander goals bring it back into its wander range, and there it acquires again");

		// 3c. INSIDE ITS WANDER RANGE the leash drop is no pull: there is nowhere to go back to, so the same
		// decision takes the target again from a new contact point ...
		settle(hunter, tile(-hop_west), row);
		sim.self_test_place(walker, tile(-hop_west + sight_gap), row);
		sim.self_test_tick(now, tick_seconds);
		const bool took_out_west = hunter.target_id == walker_id &&
		                           hunter.chase_contact == game::tile_coord{centre.x - hop_west, centre.y};
		// It has run east to the edge of its wander range: past the leash from that contact point.
		sim.self_test_place(hunter, tile(wander_tiles), row);
		sim.self_test_place(walker, tile(wander_tiles + sight_gap), row);
		sim.self_test_tick(now, tick_seconds);
		check(took_out_west && hop_west + wander_tiles == stray_tiles && hunter.state == npc::ai_state::chase &&
		          hunter.target_id == walker_id && !hunter.leash_pulled &&
		          hunter.chase_contact == game::tile_coord{centre.x + wander_tiles, centre.y},
		      "leash pull: a leash drop inside its wander range is no pull - the target in sight is taken again");
		// ... and the next drop, outside it, is one: the hops end one step past wander range + chase distance.
		const int second_edge = wander_tiles + stray_tiles;
		sim.self_test_place(walker, tile(second_edge - sight_gap), row + 1);
		sim.self_test_place(hunter, tile(second_edge), row);
		sim.self_test_tick(now, tick_seconds);
		check(second_edge <= field_half && hunter.state == npc::ai_state::wander && hunter.target_id == 0 &&
		          hunter.leash_pulled,
		      "leash pull: the second drop, outside its wander range, pulls - a kiter is not followed in hops");

		// THE REPORT counted what all of that cost.
		const creature_ai_cost cost = sim.m_report_ai;

		// 4. NO WANDER RADIUS (a guard, a keeper): guards alone keep the walk back (user, 2026-10-01). Left off
		// its post it is not stranded: its one wander goal is its post, and it walks there.
		sim.self_test_place(walker, tile(field_half), row);
		hunter.wander_radius = 0;
		settle(hunter, tile(-away_west), row);
		bool at_post = false;
		bool left_wander = false;
		for (int ticks = 0; ticks < walk_back_tick_limit && !at_post; ++ticks)
		{
			sim.self_test_tick(now, tick_seconds);
			left_wander = left_wander || hunter.state != npc::ai_state::wander;
			at_post = hunter.entity.tile_x() == centre.x && hunter.entity.tile_y() == centre.y;
		}
		check(at_post && !left_wander, "creature targeting: a posted creature left off its post walks back onto it");
		// On its post it stands: no step, and no path search spent on going nowhere.
		const std::size_t searches_at_post = sim.m_report_ai.path_calls;
		bool stood_still = true;
		for (int ticks = 0; ticks < posted_ticks; ++ticks)
		{
			sim.self_test_tick(now, tick_seconds);
			stood_still = stood_still && hunter.entity.tile_x() == centre.x && hunter.entity.tile_y() == centre.y;
		}
		check(stood_still && sim.m_report_ai.path_calls == searches_at_post,
		      "creature targeting: on its post it stands, and plans nothing");
		// And it searches while it walks back: a hostile player stepping into range on the way is acquired.
		sim.self_test_place(hunter, tile(-back_west), row);
		sim.self_test_tick(now, tick_seconds);
		const bool walking_back = hunter.state == npc::ai_state::wander && hunter.path_index < hunter.path.size();
		sim.self_test_place(walker, tile(-beside_west), row);
		sim.self_test_tick(now, tick_seconds);
		check(walking_back && hunter.state == npc::ai_state::chase && hunter.target_id == walker_id &&
		          hunter.chase_contact.x <= centre.x - back_west + 1,
		      "creature targeting: walking back to its post, never leash-pulled, it still acquires a hostile player");

		// 4a. A POSTED CREATURE'S LEASH PULL ends on its post and nowhere short of it (its post being free).
		settle(hunter, centre.x, row);
		sim.self_test_place(walker, tile(sight_gap), row);
		sim.self_test_tick(now, tick_seconds);
		sim.self_test_place(walker, tile(stray_tiles + 2), row);
		for (int ticks = 0; ticks < walk_back_tick_limit && hunter.target_id != 0; ++ticks)
		{
			sim.self_test_tick(now, tick_seconds);
		}
		const bool posted_pulled = hunter.state == npc::ai_state::wander && hunter.target_id == 0 &&
		                           hunter.leash_pulled && from_spawn() == stray_tiles;
		// Beside its way back, one row off it: passed within a tile, and three tiles from the post.
		sim.self_test_place(walker, tile(sight_gap), row + 1);
		bool acquired_off_post = false;
		for (int ticks = 0; ticks < walk_back_tick_limit && hunter.target_id == 0; ++ticks)
		{
			sim.self_test_tick(now, tick_seconds);
			acquired_off_post = acquired_off_post || (hunter.target_id != 0 && hunter.chase_contact != centre);
		}
		check(posted_pulled && !acquired_off_post && hunter.target_id == walker_id && hunter.chase_contact == centre,
		      "leash pull: a posted creature ignores targets until it is back on its spawn tile, then acquires");

		// 4b. NO LEASH (chase_distance -1, HB-0271): it keeps a target any distance from the contact point, is
		// never leash-pulled, and - posted, its target gone - still walks back to its post.
		hunter.leash_radius = creature_template::chase_unlimited;
		settle(hunter, tile(-away_west), row);
		sim.self_test_place(walker, tile(-beyond_west), row);
		sim.self_test_tick(now, tick_seconds);
		check(hunter.state == npc::ai_state::chase && hunter.target_id == walker_id,
		      "no leash: a creature with no leash acquires where it stands");
		sim.self_test_place(walker, tile(field_half), row);
		bool target_kept = true;
		for (int ticks = 0; ticks < walk_back_tick_limit && hunter.entity.tile_x() < centre.x + field_half - 1; ++ticks)
		{
			sim.self_test_tick(now, tick_seconds);
			target_kept = target_kept && hunter.state == npc::ai_state::chase && hunter.target_id == walker_id &&
			              !hunter.leash_pulled;
		}
		check(target_kept && hunter.entity.tile_x() == centre.x + field_half - 1 &&
		          hunter.entity.tile_x() - hunter.chase_contact.x > leash_tiles,
		      "no leash: a target far past a leash's reach from the contact point is kept and followed, with no pull");
		walker.dead = true;
		sim.sync_tile(walker);
		sim.self_test_tick(now, tick_seconds);
		const bool lost_to_death = hunter.state == npc::ai_state::wander && hunter.target_id == 0 && !hunter.leash_pulled;
		at_post = false;
		left_wander = false;
		for (int ticks = 0; ticks < walk_back_tick_limit && !at_post; ++ticks)
		{
			sim.self_test_tick(now, tick_seconds);
			left_wander = left_wander || hunter.state != npc::ai_state::wander;
			at_post = hunter.entity.tile_x() == centre.x && hunter.entity.tile_y() == centre.y;
		}
		check(lost_to_death && at_post && !left_wander,
		      "no leash: a posted creature whose target is lost far from its post walks back to it, un-pulled");
		walker.dead = false;
		sim.sync_tile(walker);

		// 6. STRUCK WHILE LEASH-PULLED (user, 2026-10-01). The SPAWN leash decides: a striker farther than
		// chase_distance from the creature's own spawn tile is evaded - no damage, no flinch, no status, no target.
		hunter.leash_radius = leash_tiles;
		hunter.wander_radius = wander_tiles;
		const auto pull_at = [&](int east)
		{
			settle(hunter, tile(east), row);
			hunter.leash_pulled = true;
			hunter.evade_logged_ids.clear();
			hunter.next_decision_time = now + never; // the scene reads the blow, not the walk back
			hunter.next_step_time = now + never;
		};
		pull_at(pulled_east);
		sim.self_test_place(walker, tile(pulled_east + 1), row); // beside it, and outside its spawn leash
		hb::shared::net::attack_event swing;
		swing.attacker_id = walker_id;
		swing.target_id = hunter_guid;
		swing.hit = hb::shared::net::attack_hit_landed;
		const int hp_whole = hunter.current_hp;
		const bool evade_killed = sim.apply_health_delta(hunter, -struck_hp, struck_by(walker), &swing, now).killed;
		const bool second_evade = sim.strike_evaded(hunter, walker_id);
		check(!evade_killed && second_evade && hunter.current_hp == hp_whole && hunter.flinch_until == 0.0 &&
		          hunter.target_id == 0 && hunter.state == npc::ai_state::wander && hunter.leash_pulled,
		      "evade: a blow from outside its spawn leash takes no hp, staggers nothing and draws no retaliation");
		check(hunter.evade_logged_ids.size() == 1, "evade: the evade is logged once per striker per return");

		// The same through a spell beat: damage and an affliction rider on its tile, both evaded.
		const status_effect_definition* poison = rig.spells.status_of_name("poison");
		constexpr std::uint32_t evade_cast_id = 9272;
		constexpr int rider_ms = 30000;
		const auto strike_with_spell = [&](std::uint32_t cast_id) -> std::string
		{
			pending_cast cast;
			cast.cast_id = cast_id;
			cast.caster_id = walker_id;
			cast.map_id = field_map.id;
			cast.caster_identity = game::identity_of_player(walker.entity);
			cast.safe_attack = false;
			cast.spell.category = static_cast<int>(game::spell_category::offensive);
			spell_outcome_def burn;
			burn.ordinal = 1;
			burn.kind = static_cast<int>(game::outcome_kind::damage);
			burn.magnitude_min = struck_hp;
			burn.magnitude_max = struck_hp;
			cast.spell.outcomes.push_back(burn);
			spell_outcome_def rider;
			rider.ordinal = 2;
			rider.kind = static_cast<int>(game::outcome_kind::apply_status);
			rider.status_effect_id = poison != nullptr ? poison->id : 0;
			rider.duration_ms = rider_ms;
			cast.spell.outcomes.push_back(rider);
			for (std::size_t index = 0; index < cast.spell.outcomes.size(); ++index)
			{
				scheduled_application application;
				application.outcome_index = index;
				application.tile_x = hunter.entity.tile_x();
				application.tile_y = hunter.entity.tile_y();
				sim.apply_spell_beat(cast, application, &walker, now);
			}
			return cast.victim_notes; // the cast's resolution record: what each outcome did to whom
		};
		constexpr std::string_view evaded_note = "EVADED";
		const std::string evaded_record = strike_with_spell(evade_cast_id);
		check(poison != nullptr && !poison->positive && evaded_record.find(evaded_note) != std::string::npos &&
		          hunter.current_hp == hp_whole && hunter.statuses.empty() && hunter.flinch_until == 0.0 &&
		          hunter.target_id == 0 && hunter.leash_pulled,
		      "evade: a spell from outside its spawn leash reaches it and applies no damage and no status");

		// 6b. A STRIKER INSIDE THE SPAWN LEASH lands: the damage and the status apply, it turns on the striker
		// from a fresh contact point, and the pull is over.
		sim.self_test_place(walker, tile(leash_tiles), row);
		const std::string landed_record = strike_with_spell(evade_cast_id + 1);
		check(landed_record.find(evaded_note) == std::string::npos && hunter.current_hp < hp_whole &&
		          !hunter.statuses.empty() && hunter.flinch_until > now,
		      "evade: a spell from inside its spawn leash lands - damage, stagger and status");
		check(hunter.state == npc::ai_state::chase && hunter.target_id == walker_id && !hunter.leash_pulled &&
		          hunter.chase_contact == game::tile_coord{centre.x + pulled_east, centre.y},
		      "contact point: retaliation records the tile the creature stood on, and ends the pull");

		// 6c. THE TWO ANCHORS NO LONGER DISAGREE (HB-0273): a striker inside the spawn leash yet farther than
		// chase_distance from the creature lands its blow and is KEPT as the target - the leash measures the
		// creature's own travel from its new contact point, not where the striker stands.
		pull_at(pulled_east);
		sim.self_test_place(walker, tile(-leash_tiles), row);
		const int hp_before_far = hunter.current_hp;
		static_cast<void>(sim.apply_health_delta(hunter, -struck_hp, struck_by(walker), nullptr, now));
		const bool far_blow_landed = hunter.current_hp == hp_before_far - struck_hp && hunter.target_id == walker_id &&
		                             !hunter.leash_pulled &&
		                             hunter.chase_contact == game::tile_coord{centre.x + pulled_east, centre.y};
		hunter.next_step_time = now + never;
		bool far_striker_kept = true;
		for (int ticks = 0; ticks < ticks_to_decide; ++ticks)
		{
			sim.self_test_tick(now, tick_seconds);
			far_striker_kept = far_striker_kept && hunter.state == npc::ai_state::chase &&
			                   hunter.target_id == walker_id && !hunter.leash_pulled;
		}
		check(far_blow_landed && far_striker_kept && pulled_east + leash_tiles > leash_tiles,
		      "evade: a striker inside the spawn leash but past chase_distance of the creature lands the blow and is "
		      "kept as its target, decision after decision");
		// It runs at the striker for chase_distance, and its next step past that ends the chase - here inside
		// its wander range, so with no pull, and the striker out of sight is not taken again.
		hunter.next_step_time = now;
		for (int ticks = 0; ticks < walk_back_tick_limit && hunter.target_id != 0; ++ticks)
		{
			sim.self_test_tick(now, tick_seconds);
		}
		check(hunter.state == npc::ai_state::wander && hunter.target_id == 0 && !hunter.leash_pulled &&
		          hunter.entity.tile_x() == centre.x + pulled_east - stray_tiles && from_spawn() <= wander_tiles,
		      "evade: it chases that striker for chase_distance from the new contact point, then breaks off one "
		      "step past it");

		check(sim.tiles_match_scan() && sim.lookups_match_scan(hunter, now),
		      "creature targeting: the tile index followed every placement");

		// 5. THE REPORT, as read before scene 4.
		check(cost.search_calls != 0 && cost.path_calls != 0 && cost.occupancy_calls != 0 &&
		          cost.search_seconds >= 0.0 && cost.occupancy_seconds >= 0.0 &&
		          cost.path_max_seconds <= cost.path_seconds && cost.path_budget_hits == 0,
		      "creature targeting: m_report_ai counted the target searches, path searches and occupancy tests");
		return check.ok();
	}

	std::optional<world_runtime::self_test_field> world_runtime::self_test_clear_field(map_service& maps, int field_half)
	{
		namespace game = hb::shared::game;

		// The first loaded map with a clear square of field_half each way, and that square's centre.
		const int field_side = 2 * field_half + 1;
		for (const map_identity& candidate : maps.loaded_maps())
		{
			const game::map_data* map = maps.map_of(candidate.id);
			if (map == nullptr)
			{
				continue;
			}
			std::vector<int> clear_above(static_cast<std::size_t>(map->width), 0); // passable run ending on this row
			for (int y = 0; y < map->height; ++y)
			{
				int clear_columns = 0;
				for (int x = 0; x < map->width; ++x)
				{
					int& run = clear_above[static_cast<std::size_t>(x)];
					run = map->is_passable(x, y) ? run + 1 : 0;
					clear_columns = run >= field_side ? clear_columns + 1 : 0;
					if (clear_columns >= field_side)
					{
						return self_test_field{candidate, game::tile_coord{x - field_half, y - field_half}};
					}
				}
			}
		}
		return std::nullopt;
	}

	bool world_runtime::self_test_leash_pull(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		// A slime, as seeded: sight 4 (the floor), chase 8, wander 3, one tile per 2.1 s.
		constexpr std::uint32_t slime_guid = creature_guid_base + 1;
		constexpr std::uint32_t pet_guid = creature_guid_base + 2;
		constexpr std::uint32_t prey_guid = creature_guid_base + 3;
		constexpr std::uint32_t kiter_id = 12;
		constexpr std::int64_t kiter_character = 44;
		constexpr int slime_sight = 4;
		constexpr int slime_chase = 8;
		constexpr int slime_wander = 3;
		constexpr int short_chase = 2; // a chase distance below the wander range, for the hop scene
		constexpr int wide_wander = 6;
		constexpr double slime_glide_seconds = 0.32;
		constexpr double slime_rest_seconds = 1.78;
		constexpr double slime_step_seconds = slime_glide_seconds + slime_rest_seconds;
		constexpr double tick_seconds = 0.1;
		constexpr double kite_seconds = 120.0;
		constexpr int field_half = 10;
		constexpr int spawn_west = 8;      // the slime's spawn tile, west of the field's centre: room to retreat east
		constexpr int pet_leash = 2;       // the summon's own chase distance, which a leash to its owner never reads
		constexpr int pet_heel_east = 2;   // the summon starts this far east of its owner
		constexpr int held_ticks = 30;
		constexpr double never = 1.0e12;

		self_test_rig rig(world, maps);
		world_runtime& sim = *rig.sim;
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		check(rig.loaded && found_field.has_value(), "leash pull: the catalogs load and a map has clear ground to test on");
		if (!rig.loaded || !found_field.has_value())
		{
			return check.ok();
		}
		const map_identity& field_map = found_field->identity;
		const game::tile_coord centre = found_field->centre;
		const game::tile_coord spawn{centre.x - spawn_west, centre.y};
		const game::tile_coord field_east{centre.x + field_half, centre.y};

		double now = 1000.0;

		// 1. THE SLOW KITER (the measurement HB-0272 asks for): a player stands where the creature will take
		// them, then retreats east one tile per creature step for 120 simulated seconds.
		struct kite_result
		{
			int acquisitions = 0;
			int drops = 0;
			int pulls = 0;
			int farthest = 0;        // tiles from the spawn tile, the most it reached
			int ended = 0;           // tiles from the spawn tile at the end
			int kiter_steps = 0;
			int give_ups = 0;        // chases the give-up clock ended (HB-0278)
			int gave_up_at = 0;      // tiles from the spawn tile at the first give-up
			double gave_up_after = 0.0; // seconds from the start to the first give-up (0 = never)
			double back_after = 0.0; // seconds from the start to the first return into the wander range
			bool took_a_target_while_pulled = false;
		};
		client_session& kiter = sim.self_test_enter_player(kiter_id, kiter_character, field_map, field_east.x, spawn.y);
		constexpr std::uint64_t kite_roll_seed = 0x0272; // the stay rolls of the walk back, the same every run
		const double seeded_give_up_seconds = sim.m_combat.creature_chase_give_up_seconds;
		const auto kite = [&](int sight, int chase, int wander, double give_up_seconds) -> kite_result
		{
			sim.m_roll.seed(kite_roll_seed);
			sim.m_combat.creature_chase_give_up_seconds = give_up_seconds;
			npc rolled = self_test_creature(slime_guid, field_map.id, spawn.x, spawn.y);
			rolled.spawn_x = spawn.x;
			rolled.spawn_y = spawn.y;
			rolled.is_aggressive = true;
			rolled.entity.set_faction(game::faction::enemy);
			rolled.wander_radius = wander;
			rolled.aggro_radius = sight;
			rolled.leash_radius = chase;
			rolled.step_interval = slime_glide_seconds;
			rolled.step_pause = slime_rest_seconds;
			rolled.next_attack_time = never;
			npc& slime = sim.add_npc(std::move(rolled), now);
			sim.wake_creature(slime, now, scripts::wake_cause::struck);
			slime.next_decision_time = now;
			slime.next_step_time = now;
			// As far off as it will still be taken: at the edge of its sight.
			sim.self_test_place(kiter, spawn.x + sight, spawn.y);

			kite_result result;
			double next_kiter_step = 0.0;
			const double began = now;
			while (now - began < kite_seconds)
			{
				const std::uint32_t target_before = slime.target_id;
				const game::tile_coord contact_before = slime.chase_contact;
				const bool pulled_before = slime.leash_pulled;
				const std::size_t give_ups_before = sim.m_report_ai.chase_give_ups;
				sim.self_test_tick(now, tick_seconds);
				// A give-up and a new take can share one decision, on one tile: the counter tells.
				const bool gave_up = sim.m_report_ai.chase_give_ups != give_ups_before;
				const bool contact_moved = slime.chase_contact != contact_before || gave_up;
				result.acquisitions += slime.target_id != 0 && (target_before == 0 || contact_moved) ? 1 : 0;
				result.drops += target_before != 0 && (slime.target_id == 0 || contact_moved) ? 1 : 0;
				result.pulls += !pulled_before && slime.leash_pulled ? 1 : 0;
				result.give_ups += gave_up ? 1 : 0;
				if (gave_up && result.gave_up_after == 0.0)
				{
					result.gave_up_after = now - began;
					result.gave_up_at = game::chebyshev_distance(slime.entity.tile_x(), slime.entity.tile_y(), spawn.x,
					                                             spawn.y);
				}
				result.took_a_target_while_pulled =
					result.took_a_target_while_pulled || (slime.leash_pulled && slime.target_id != 0);
				if (pulled_before && !slime.leash_pulled && result.back_after == 0.0)
				{
					result.back_after = now - began;
				}
				result.farthest = std::max(result.farthest,
				                           game::chebyshev_distance(slime.entity.tile_x(), slime.entity.tile_y(),
				                                                    spawn.x, spawn.y));
				// The kiter starts walking the moment it is taken, one tile east per creature step, to the field's edge.
				if (result.acquisitions > 0 && next_kiter_step == 0.0)
				{
					next_kiter_step = now + slime_step_seconds;
				}
				if (next_kiter_step != 0.0 && now >= next_kiter_step && kiter.entity.tile_x() < field_east.x)
				{
					sim.self_test_place(kiter, kiter.entity.tile_x() + 1, kiter.entity.tile_y());
					next_kiter_step += slime_step_seconds;
					++result.kiter_steps;
				}
			}
			result.ended = game::chebyshev_distance(slime.entity.tile_x(), slime.entity.tile_y(), spawn.x, spawn.y);
			const std::string give_up_note =
				give_up_seconds < never ? std::format("give-up after {:.0f}s", give_up_seconds) : std::string("no give-up");
			log::info("leash pull kiter: sight {} chase {} wander {} step {:.1f}s, {}, target retreating {} tiles at "
			          "that speed for {:.0f}s -> {} acquisition(s), {} drop(s), {} pull(s), {} give-up(s) (the first "
			          "after {:.1f}s, {} tiles from spawn), farthest {} tiles from spawn, back in wander range {:.1f}s "
			          "after the start, ended {} tiles from spawn",
			          sight, chase, wander, slime_step_seconds, give_up_note, result.kiter_steps, kite_seconds,
			          result.acquisitions, result.drops, result.pulls, result.give_ups, result.gave_up_after,
			          result.gave_up_at, result.farthest, result.back_after, result.ended);
			sim.remove_npc(slime_guid);
			sim.m_combat.creature_chase_give_up_seconds = seeded_give_up_seconds;
			return result;
		};

		// The leash alone first, the give-up clock off: HB-0273's numbers.
		const kite_result slime_kite = kite(slime_sight, slime_chase, slime_wander, never);
		check(slime_kite.acquisitions == 1 && slime_kite.drops == 1 && slime_kite.pulls == 1 &&
		          !slime_kite.took_a_target_while_pulled,
		      "leash pull: a retreating target is taken once, dropped once and not followed in hops");
		check(slime_kite.farthest == slime_chase + 1 && slime_kite.ended <= slime_wander && slime_kite.back_after > 0.0,
		      "leash pull: the chase ends one step past chase_distance from the contact point and the creature "
		      "wanders back into its wander range");
		check(slime_kite.kiter_steps > slime_chase, "leash pull: the target did retreat past the chase distance");

		// 1b. A CHASE DISTANCE SHORTER THAN THE WANDER RANGE: a leash drop inside the wander range is no pull, so
		// it hops after the target there - and no farther than one chase past it, where a drop is a pull.
		const kite_result short_kite = kite(slime_sight, short_chase, wide_wander, never);
		check(short_kite.acquisitions > 1 && short_kite.drops == short_kite.acquisitions && short_kite.pulls <= 1 &&
		          !short_kite.took_a_target_while_pulled,
		      "leash pull: inside its wander range a short-leashed creature takes the target again, hop by hop");
		check(short_kite.farthest <= wide_wander + short_chase + 1 && short_kite.ended <= wide_wander,
		      "leash pull: its hops end one step past wander range + chase distance of the spawn tile, and it "
		      "goes back");
		check(slime_kite.give_ups == 0 && short_kite.give_ups == 0, "leash pull: with the give-up clock off nothing gives up");

		// 1c. THE SAME TWO KITERS UNDER THE GIVE-UP CLOCK (HB-0278): a step of the chase is progress, so a
		// creature that keeps advancing never gives up - the leash ends the chase, exactly as with the clock off.
		const kite_result slime_clocked = kite(slime_sight, slime_chase, slime_wander, seeded_give_up_seconds);
		const kite_result short_clocked = kite(slime_sight, short_chase, wide_wander, seeded_give_up_seconds);
		// The walk back can differ by a rest: the two runs start at different clock readings.
		check(slime_clocked.give_ups == 0 && slime_clocked.acquisitions == slime_kite.acquisitions &&
		          slime_clocked.drops == slime_kite.drops && slime_clocked.pulls == slime_kite.pulls &&
		          slime_clocked.farthest == slime_kite.farthest &&
		          std::abs(slime_clocked.back_after - slime_kite.back_after) <= slime_step_seconds &&
		          slime_clocked.ended <= slime_wander,
		      "give-up: a creature following a retreating target never gives up - the leash ends that chase as before");
		check(short_clocked.give_ups == 0 && short_clocked.acquisitions == short_kite.acquisitions &&
		          short_clocked.farthest == short_kite.farthest &&
		          std::abs(short_clocked.back_after - short_kite.back_after) <= slime_step_seconds,
		      "give-up: the short-leashed kiter is the same with the clock on");

		// 2. SUMMONS ARE UNCHANGED: a pet with its owner present is leashed to the owner by summon_leash_tiles,
		// whatever its contact point and its own chase distance say, and a leash drop heels it with no pull.
		client_session* owner = &kiter;
		const int owner_leash = sim.m_combat.spells.summon_leash_tiles;
		const game::tile_coord owner_tile{centre.x - field_half, centre.y};
		check(owner_leash > pet_leash + pet_heel_east && owner_leash < 2 * field_half,
		      "leash pull: the summon scene fits the field");
		if (owner_leash >= 2 * field_half)
		{
			return check.ok();
		}
		sim.self_test_place(*owner, owner_tile.x, owner_tile.y);
		npc conjured = self_test_creature(pet_guid, field_map.id, owner_tile.x + pet_heel_east, owner_tile.y);
		conjured.summoner_character_id = kiter_character;
		conjured.entity.set_faction(game::faction::aresden);
		conjured.is_aggressive = false; // it takes only what its owner hands it
		conjured.leash_radius = pet_leash;
		conjured.state = npc::ai_state::follow;
		conjured.step_interval = slime_glide_seconds;
		conjured.step_pause = slime_rest_seconds;
		conjured.next_attack_time = never;
		sim.add_npc(std::move(conjured), now);
		npc marked = self_test_creature(prey_guid, field_map.id, owner_tile.x + owner_leash, owner_tile.y);
		marked.entity.set_faction(game::faction::enemy);
		marked.is_aggressive = false;
		sim.add_npc(std::move(marked), now);
		npc* pet = sim.find_npc(pet_guid);
		npc* prey = sim.find_npc(prey_guid);
		check(pet != nullptr && prey != nullptr, "leash pull: the summon and its prey joined the world");
		if (pet == nullptr || prey == nullptr)
		{
			return check.ok();
		}
		const game::tile_coord pet_tile{pet->entity.tile_x(), pet->entity.tile_y()};
		sim.summons_engage(*owner, prey_guid, false, now);
		check(pet->state == npc::ai_state::chase && pet->target_id == prey_guid && pet->chase_contact == pet_tile,
		      "contact point: a summon's inherited target records the tile the summon stood on");
		bool pet_kept = true;
		for (int ticks = 0; ticks < held_ticks; ++ticks)
		{
			sim.self_test_tick(now, tick_seconds);
			pet_kept = pet_kept && pet->state == npc::ai_state::chase && pet->target_id == prey_guid;
		}
		check(pet_kept && game::chebyshev_distance(prey->entity.tile_x(), prey->entity.tile_y(), pet_tile.x, pet_tile.y) >
		                      pet_leash,
		      "summons unchanged: a target inside summon_leash_tiles of the owner is kept, though it stands past the "
		      "summon's own chase distance from the contact point");
		sim.self_test_place(*prey, owner_tile.x + owner_leash + 1, owner_tile.y);
		for (int ticks = 0; ticks < held_ticks && pet->target_id != 0; ++ticks)
		{
			sim.self_test_tick(now, tick_seconds);
		}
		check(pet->target_id == 0 && pet->state == npc::ai_state::follow && !pet->leash_pulled,
		      "summons unchanged: a target past summon_leash_tiles of the owner is dropped, and the summon heels "
		      "with no leash pull");
		check(sim.tiles_match_scan(), "leash pull: the tile index followed every placement");
		return check.ok();
	}

	bool world_runtime::self_test_leash_reach(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		// A slime, as seeded: sight 4 (the floor), chase 8, wander 3, one tile per 2.1 s.
		constexpr std::uint32_t slime_guid = creature_guid_base + 1;
		constexpr std::uint32_t caster_id = 12;
		constexpr std::int64_t caster_character = 44;
		constexpr std::uint64_t roll_seed = 0x0273;
		constexpr int slime_sight = 4;
		constexpr int slime_chase = 8;
		constexpr int slime_wander = 3;
		constexpr double slime_glide_seconds = 0.32;
		constexpr double slime_rest_seconds = 1.78;
		constexpr double tick_seconds = 0.1;
		constexpr double run_seconds = 60.0;
		constexpr double cast_seconds = 2.0; // one spell landing every two seconds, from a caster who never moves
		constexpr int spell_reach = 13;      // tiles: what 62 of the 64 seeded spells reach
		constexpr int inside_spawn_leash = 7; // tiles: out of the slime's sight, inside its chase distance
		constexpr int strike_damage = 1;
		constexpr int sturdy_hp = 100000;    // it must outlive the minute: the run measures where it goes
		constexpr int field_half = 10;
		constexpr int spawn_west = 8;
		constexpr double never = 1.0e12;

		self_test_rig rig(world, maps);
		world_runtime& sim = *rig.sim;
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		check(rig.loaded && found_field.has_value(), "leash reach: the catalogs load and a map has clear ground to test on");
		if (!rig.loaded || !found_field.has_value())
		{
			return check.ok();
		}
		const map_identity& field_map = found_field->identity;
		const game::tile_coord centre = found_field->centre;
		const game::tile_coord spawn{centre.x - spawn_west, centre.y};

		double now = 1000.0;
		const auto make_slime = [&](const map_identity& map, game::tile_coord at) -> npc&
		{
			npc rolled = self_test_creature(slime_guid, map.id, at.x, at.y);
			rolled.spawn_x = at.x;
			rolled.spawn_y = at.y;
			rolled.is_aggressive = true;
			rolled.entity.set_faction(game::faction::enemy);
			rolled.wander_radius = slime_wander;
			rolled.aggro_radius = slime_sight;
			rolled.leash_radius = slime_chase;
			rolled.max_hp = sturdy_hp;
			rolled.current_hp = sturdy_hp;
			rolled.step_interval = slime_glide_seconds;
			rolled.step_pause = slime_rest_seconds;
			rolled.next_attack_time = never;
			npc& slime = sim.add_npc(std::move(rolled), now);
			sim.wake_creature(slime, now, scripts::wake_cause::struck);
			slime.next_decision_time = now;
			slime.next_step_time = now;
			return slime;
		};

		// 1. STRUCK FROM RANGE BY A CASTER WHO STANDS STILL (HB-0273 a): a calm slime on its spawn tile, a blow
		// every two seconds for a minute.
		struct volley_result
		{
			int landed = 0;
			int evaded = 0;
			int takes = 0;   // times it took the caster as its target
			int drops = 0;
			int pulls = 0;
			int farthest = 0;     // tiles from the spawn tile, the most it reached
			int farthest_run = 0; // tiles from its point of contact, the most it reached while chasing
			int ended = 0;        // tiles from the spawn tile at the end
			int ended_gap = 0;    // tiles from the caster at the end
			double reached_after = 0.0; // seconds until it first stood beside the caster (0 = never)
			double dropped_after = 0.0; // seconds until the leash first ended its chase (0 = never)
			double back_after = 0.0;    // seconds until its first leash pull ended (0 = never)
			bool evaded_unpulled = false;
			bool chasing_at_end = false;
		};
		constexpr std::size_t session_count = 2;
		sim.m_clients.reserve(session_count); // the sessions are held by reference below
		client_session& caster =
			sim.self_test_enter_player(caster_id, caster_character, field_map, spawn.x + spell_reach, spawn.y);
		const auto volley = [&](int caster_gap) -> volley_result
		{
			sim.m_roll.seed(roll_seed);
			npc& slime = make_slime(field_map, spawn);
			sim.self_test_place(caster, spawn.x + caster_gap, spawn.y);
			volley_result result;
			const double began = now;
			double next_cast = now;
			while (now - began < run_seconds)
			{
				const std::uint32_t target_before = slime.target_id;
				const bool pulled_before = slime.leash_pulled;
				if (now >= next_cast)
				{
					const int hp_before = slime.current_hp;
					static_cast<void>(sim.apply_health_delta(slime, -strike_damage, struck_by(caster), nullptr, now));
					const bool landed = slime.current_hp < hp_before;
					result.landed += landed ? 1 : 0;
					result.evaded += landed ? 0 : 1;
					result.evaded_unpulled = result.evaded_unpulled || (!landed && !pulled_before);
					next_cast += cast_seconds;
				}
				result.takes += target_before == 0 && slime.target_id != 0 ? 1 : 0;
				const std::uint32_t target_struck = slime.target_id;
				sim.self_test_tick(now, tick_seconds);
				result.takes += target_struck == 0 && slime.target_id != 0 ? 1 : 0;
				result.drops += target_struck != 0 && slime.target_id == 0 ? 1 : 0;
				result.pulls += !pulled_before && slime.leash_pulled ? 1 : 0;
				if (target_struck != 0 && slime.target_id == 0 && result.dropped_after == 0.0)
				{
					result.dropped_after = now - began;
				}
				if (pulled_before && !slime.leash_pulled && result.back_after == 0.0)
				{
					result.back_after = now - began;
				}
				const game::tile_coord here{slime.entity.tile_x(), slime.entity.tile_y()};
				result.farthest = std::max(result.farthest, game::chebyshev_distance(here.x, here.y, spawn.x, spawn.y));
				if (slime.target_id != 0)
				{
					result.farthest_run =
						std::max(result.farthest_run, game::chebyshev_distance(here.x, here.y, slime.chase_contact.x,
					                                                           slime.chase_contact.y));
				}
				const int gap = game::chebyshev_distance(here.x, here.y, caster.entity.tile_x(), caster.entity.tile_y());
				if (gap <= slime.attack_radius && result.reached_after == 0.0)
				{
					result.reached_after = now - began;
				}
			}
			result.ended = game::chebyshev_distance(slime.entity.tile_x(), slime.entity.tile_y(), spawn.x, spawn.y);
			result.ended_gap = game::chebyshev_distance(slime.entity.tile_x(), slime.entity.tile_y(),
			                                            caster.entity.tile_x(), caster.entity.tile_y());
			result.chasing_at_end = slime.state == npc::ai_state::chase && slime.target_id == caster_id;
			log::info("leash reach caster: sight {} chase {} wander {}, caster standing {} tiles from the spawn tile, one "
			          "blow per {:.0f}s for {:.0f}s -> {} landed, {} evaded, {} target take(s), {} drop(s), {} pull(s), "
			          "farthest {} tiles from spawn ({} from a contact point), first dropped after {:.1f}s, first back in "
			          "its wander range after {:.1f}s, beside the caster after {:.1f}s, ended {} tiles from spawn and {} "
			          "from the caster, {}",
			          slime_sight, slime_chase, slime_wander, caster_gap, cast_seconds, run_seconds, result.landed,
			          result.evaded, result.takes, result.drops, result.pulls, result.farthest, result.farthest_run,
			          result.dropped_after, result.back_after, result.reached_after, result.ended, result.ended_gap,
			          result.chasing_at_end ? "still chasing" : "not chasing");
			sim.remove_npc(slime_guid);
			return result;
		};

		const volley_result far_volley = volley(spell_reach);
		check(far_volley.takes >= 1 && far_volley.landed >= 1 && far_volley.farthest_run == slime_chase + 1,
		      "leash reach: struck from past its chase distance, it turns on the caster and runs chase_distance "
		      "toward them before the leash ends the chase");
		check(far_volley.pulls >= 1 && far_volley.evaded >= 1 && !far_volley.evaded_unpulled,
		      "leash reach: pulled back, it evades the caster outside its spawn leash - and evades nothing before that");
		const volley_result near_volley = volley(inside_spawn_leash);
		check(inside_spawn_leash > slime_sight && inside_spawn_leash <= slime_chase && near_volley.takes == 1 &&
		          near_volley.drops == 0 && near_volley.pulls == 0 && near_volley.evaded == 0 &&
		          near_volley.reached_after > 0.0 && near_volley.chasing_at_end && near_volley.ended_gap == 1,
		      "leash reach: struck from inside its chase distance, it reaches the caster, every blow lands and "
		      "nothing is evaded");

		// A target no path reaches is self_test_chase_give_up's (HB-0278).
		check(sim.tiles_match_scan(), "leash reach: the tile index followed every placement");
		return check.ok();
	}

	bool world_runtime::self_test_chase_give_up(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		// A slime, as seeded: sight 4 (the floor), chase 8, wander 3, one tile per 2.1 s.
		constexpr std::uint32_t slime_guid = creature_guid_base + 1;
		constexpr std::uint32_t pet_guid = creature_guid_base + 2;
		constexpr std::uint32_t prey_guid = creature_guid_base + 3;
		constexpr std::uint32_t player_id = 12;
		constexpr std::int64_t player_character = 44;
		constexpr std::uint64_t roll_seed = 0x0278;
		constexpr int slime_sight = 4;
		constexpr int slime_chase = 8;
		constexpr int slime_wander = 3;
		constexpr double slime_glide_seconds = 0.32;
		constexpr double slime_rest_seconds = 1.78;
		constexpr double tick_seconds = 0.1;
		constexpr double decision_slack_seconds = 1.0; // a decision every 0.5 s, and the tick's own grain
		constexpr double open_ground_seconds = 60.0;
		constexpr double stuck_seconds = 60.0;
		constexpr double unreachable_seconds = 120.0;
		constexpr double strike_every_seconds = 2.0;
		constexpr double stalled_before_root_seconds = 5.0; // how long it has been stuck when the root lands
		constexpr double rooted_seconds = 20.0;             // two whole windows
		constexpr int strike_damage = 1;
		constexpr int sturdy_hp = 100000;
		constexpr int field_half = 10;
		constexpr int spawn_west = 8;   // the slime's spawn tile, west of the field's centre
		constexpr int start_east = 8;   // where the open-ground slime starts: outside its wander range
		constexpr int player_east = 10; // where the player stands: in its sight
		constexpr int pet_east = 3;     // the pet's prey stands this far east of the owner
		constexpr int near_gap = 2;     // the ignored player of the acquisition scene
		constexpr int far_gap = 3;      // the other one, farther and valid
		constexpr int far_spawn_least = 6; // a spawn tile this far from a stuck creature leaves it outside its wander range
		constexpr int far_spawn_most = 8;
		constexpr int status_id_scan = 64; // the seeded status ids are well inside this
		constexpr double never = 1.0e12;

		self_test_rig rig(world, maps);
		world_runtime& sim = *rig.sim;
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		check(rig.loaded && found_field.has_value(), "give-up: the catalogs load and a map has clear ground to test on");
		if (!rig.loaded || !found_field.has_value())
		{
			return check.ok();
		}
		const map_identity& field_map = found_field->identity;
		const game::tile_coord centre = found_field->centre;
		const game::tile_coord spawn{centre.x - spawn_west, centre.y};
		const game::tile_coord start{spawn.x + start_east, spawn.y};
		const double give_up_seconds = sim.m_combat.creature_chase_give_up_seconds;
		const double ignore_seconds = sim.m_combat.creature_give_up_ignore_seconds;

		double now = 1000.0;
		const auto make_slime = [&](const map_identity& map, game::tile_coord spawn_tile, game::tile_coord at) -> npc&
		{
			sim.m_roll.seed(roll_seed);
			npc rolled = self_test_creature(slime_guid, map.id, at.x, at.y);
			rolled.spawn_x = spawn_tile.x;
			rolled.spawn_y = spawn_tile.y;
			rolled.is_aggressive = true;
			rolled.entity.set_faction(game::faction::enemy);
			rolled.wander_radius = slime_wander;
			rolled.aggro_radius = slime_sight;
			rolled.leash_radius = slime_chase;
			rolled.max_hp = sturdy_hp;
			rolled.current_hp = sturdy_hp;
			rolled.step_interval = slime_glide_seconds;
			rolled.step_pause = slime_rest_seconds;
			rolled.next_attack_time = never; // it never swings: the scenes are about where it goes
			npc& slime = sim.add_npc(std::move(rolled), now);
			sim.wake_creature(slime, now, scripts::wake_cause::struck);
			slime.next_decision_time = now;
			slime.next_step_time = now;
			return slime;
		};
		const auto apart = [](const npc& subject, game::tile_coord tile)
		{
			return game::chebyshev_distance(subject.entity.tile_x(), subject.entity.tile_y(), tile.x, tile.y);
		};
		constexpr std::size_t session_count = 3;
		sim.m_clients.reserve(session_count); // the sessions are held by reference below
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, field_map, spawn.x + player_east, spawn.y);
		client_session& bystander =
			sim.self_test_enter_player(player_id + 1, player_character + 1, field_map, centre.x, centre.y + field_half);

		// 1. IN REACH IS PROGRESS: a creature beside its target is waiting on its own swing, however long that
		// takes (a slow attacker must not give up between swings). This one never swings, and holds for a minute.
		{
			npc& slime = make_slime(field_map, spawn, start);
			const std::size_t give_ups_before = sim.m_report_ai.chase_give_ups;
			const double began = now;
			while (now - began < open_ground_seconds)
			{
				sim.self_test_tick(now, tick_seconds);
			}
			log::info("chase give-up open ground: a creature beside a player it never swings at for {:.0f}s -> {} "
			          "give-up(s), {} tile(s) from the player, {}",
			          open_ground_seconds, sim.m_report_ai.chase_give_ups - give_ups_before,
			          apart(slime, {player.entity.tile_x(), player.entity.tile_y()}),
			          slime.target_id == player_id ? "still holding the target" : "holding no target");
			check(sim.m_report_ai.chase_give_ups == give_ups_before && slime.state == npc::ai_state::chase &&
			          slime.target_id == player_id &&
			          apart(slime, {player.entity.tile_x(), player.entity.tile_y()}) <= slime.attack_radius,
			      "give-up: a creature standing in reach of its target does not give up, though it never swings");
			sim.remove_npc(slime_guid);
		}

		// 2. THE TARGET IT GAVE UP ON IS PASSED OVER, and only that one: a farther valid target is taken, and the
		// nearer one again once its ignore time is out.
		{
			npc& slime = make_slime(field_map, spawn, spawn);
			sim.self_test_place(player, spawn.x + near_gap, spawn.y);
			sim.self_test_place(bystander, spawn.x, spawn.y + far_gap);
			slime.ignored_target_id = player_id;
			slime.ignored_target_until = now + ignore_seconds;
			sim.self_test_tick(now, tick_seconds);
			check(slime.target_id == bystander.entity.id(),
			      "give-up: acquisition passes over the target it gave up on and takes the farther valid one");
			sim.remove_npc(slime_guid);
			sim.self_test_place(bystander, centre.x, centre.y + field_half);
			npc& alone = make_slime(field_map, spawn, spawn);
			alone.ignored_target_id = player_id;
			alone.ignored_target_until = now + ignore_seconds;
			sim.self_test_tick(now, tick_seconds);
			const bool none_while_ignored = alone.target_id == 0;
			alone.ignored_target_until = now;
			alone.next_decision_time = now;
			sim.self_test_tick(now, tick_seconds);
			check(none_while_ignored && alone.target_id == player_id,
			      "give-up: with only the ignored target in sight it takes nothing, and takes it once the time is out");
			sim.remove_npc(slime_guid);
			sim.self_test_place(player, spawn.x + player_east, spawn.y);
		}

		// 3. A PET LEASHED TO ITS PRESENT OWNER IS NOT ASKED.
		{
			const game::tile_coord owner_tile{player.entity.tile_x(), player.entity.tile_y()};
			npc conjured = self_test_creature(pet_guid, field_map.id, owner_tile.x - 1, owner_tile.y);
			conjured.summoner_character_id = player_character;
			conjured.entity.set_faction(game::faction::aresden);
			conjured.is_aggressive = false;
			conjured.state = npc::ai_state::follow;
			conjured.step_interval = slime_glide_seconds;
			conjured.step_pause = slime_rest_seconds;
			conjured.next_attack_time = never;
			sim.add_npc(std::move(conjured), now);
			npc marked = self_test_creature(prey_guid, field_map.id, owner_tile.x - pet_east, owner_tile.y);
			marked.entity.set_faction(game::faction::enemy);
			marked.is_aggressive = false;
			marked.max_hp = sturdy_hp;
			marked.current_hp = sturdy_hp;
			sim.add_npc(std::move(marked), now);
			npc* pet = sim.find_npc(pet_guid);
			check(pet != nullptr && sim.find_npc(prey_guid) != nullptr, "give-up: the summon and its prey joined the world");
			if (pet == nullptr)
			{
				return check.ok();
			}
			sim.summons_engage(player, prey_guid, false, now);
			const std::size_t give_ups_before = sim.m_report_ai.chase_give_ups;
			const double began = now;
			bool kept = pet->target_id == prey_guid;
			while (now - began < 2.0 * give_up_seconds)
			{
				sim.self_test_tick(now, tick_seconds);
				kept = kept && pet->state == npc::ai_state::chase && pet->target_id == prey_guid;
			}
			check(kept && sim.m_report_ai.chase_give_ups == give_ups_before,
			      "give-up: a pet leashed to its present owner is unchanged - it holds its target past the window");
			sim.remove_npc(pet_guid);
			sim.remove_npc(prey_guid);
		}

		// THE STUCK CREATURE: two walkable tiles in sight of each other that no path joins, on real map data.
		struct cut_off_pair
		{
			map_identity map;
			game::tile_coord creature;
			game::tile_coord target;
		};
		constexpr int nearest_gap = 2; // not adjacent: beside its target a creature is in reach, which is progress
		const auto find_cut_off_pair = [&](bool open_ground) -> std::optional<cut_off_pair>
		{
			for (const map_identity& candidate : maps.loaded_maps())
			{
				const game::map_data* map = maps.map_of(candidate.id);
				const game::region_map* regions = sim.regions_of(candidate.id);
				if (map == nullptr || regions == nullptr)
				{
					continue;
				}
				for (int y = 1; y < map->height - 1; ++y)
				{
					for (int x = 1; x < map->width - 1; ++x)
					{
						bool roomy = map->is_passable(x, y);
						for (int index = 0; roomy && open_ground && index < static_cast<int>(game::direction_count); ++index)
						{
							const game::tile_delta step = game::direction_delta(static_cast<game::direction>(index));
							roomy = map->is_passable(x + step.dx, y + step.dy);
						}
						for (int gap = nearest_gap; roomy && gap <= slime_sight; ++gap)
						{
							for (const game::tile_coord target : {game::tile_coord{x + gap, y}, game::tile_coord{x, y + gap}})
							{
								if (map->is_passable(target.x, target.y) && regions->unreachable({x, y}, target))
								{
									return cut_off_pair{candidate, {x, y}, target};
								}
							}
						}
					}
				}
			}
			return std::nullopt;
		};
		std::optional<cut_off_pair> pair = find_cut_off_pair(true);
		if (!pair.has_value())
		{
			pair = find_cut_off_pair(false);
		}
		check(pair.has_value(), "give-up: a map has two walkable tiles in sight of each other that no path joins");
		if (!pair.has_value())
		{
			return check.ok();
		}
		const game::map_data* cut_map = maps.map_of(pair->map.id);
		const game::region_map* cut_regions = sim.regions_of(pair->map.id);
		// A spawn tile the creature can walk to, far enough off that the stuck creature stands outside its wander
		// range, and farther from the target than its sight so it is not taken again from home.
		std::optional<game::tile_coord> far_spawn;
		for (int dy = -far_spawn_most; dy <= far_spawn_most && !far_spawn.has_value(); ++dy)
		{
			for (int dx = -far_spawn_most; dx <= far_spawn_most && !far_spawn.has_value(); ++dx)
			{
				const game::tile_coord tile{pair->creature.x + dx, pair->creature.y + dy};
				const int from_creature = game::chebyshev_distance(tile.x, tile.y, pair->creature.x, pair->creature.y);
				const int from_target = game::chebyshev_distance(tile.x, tile.y, pair->target.x, pair->target.y);
				if (from_creature >= far_spawn_least && from_target > slime_sight + slime_wander &&
				    cut_map->is_passable(tile.x, tile.y) && !cut_regions->unreachable(pair->creature, tile))
				{
					far_spawn = tile;
				}
			}
		}
		check(far_spawn.has_value(), "give-up: the stuck creature has a reachable spawn tile out of its wander range");
		if (!far_spawn.has_value())
		{
			return check.ok();
		}
		client_session& unreachable_player =
			sim.self_test_enter_player(player_id + 2, player_character + 2, pair->map, pair->target.x, pair->target.y);
		const std::uint32_t unreachable_id = unreachable_player.entity.id();

		// What a run of a stuck creature saw.
		struct stuck_result
		{
			int acquisitions = 0;
			int give_ups = 0;
			int steps = 0;
			int farthest = 0;            // tiles from where it started
			int landed = 0;              // blows that landed (a run with a striker)
			int evaded = 0;
			double first_give_up_after = 0.0;
			double last_step_before_give_up = 0.0;
			double back_after = 0.0;     // seconds until its first leash pull ended
			double holding_seconds = 0.0;
			double settled_seconds = 0.0;
			double longest_gap_seconds = 0.0; // the longest stretch from a give-up to the next take
			double first_retake_after = 0.0;  // seconds from the start to the first take after a give-up
			double first_retake_gap = 0.0;    // seconds from that give-up to it
			bool ends_at_home = false;        // the first give-up's ignore ends on arrival home
			bool retook_before_home = false;  // took its given-up target, unstruck, while the pull was still on
			std::size_t searches = 0;
			std::size_t hopeless = 0;
			bool pulled_at_give_up = false;
			bool took_while_pulled = false;
			bool retook_inside_ignore = false; // acquired its given-up target, unstruck, before the time was out
		};
		const auto run_stuck = [&](npc& stuck, double seconds, double strike_every) -> stuck_result
		{
			stuck_result result;
			const creature_ai_cost cost_before = sim.m_report_ai;
			const game::tile_coord began_at{stuck.entity.tile_x(), stuck.entity.tile_y()};
			const double began = now;
			double next_strike = strike_every > 0.0 ? now + strike_every : never;
			double gave_up_at = 0.0;
			double last_step_at = 0.0;
			while (now - began < seconds)
			{
				const game::tile_coord before{stuck.entity.tile_x(), stuck.entity.tile_y()};
				const std::uint32_t target_before = stuck.target_id;
				bool struck = false;
				if (now >= next_strike)
				{
					const int hp_before = stuck.current_hp;
					static_cast<void>(
						sim.apply_health_delta(stuck, -strike_damage, struck_by(unreachable_player), nullptr, now));
					const bool landed = stuck.current_hp < hp_before;
					result.landed += landed ? 1 : 0;
					result.evaded += landed ? 0 : 1;
					struck = landed;
					next_strike += strike_every;
				}
				const bool pulled_before = stuck.leash_pulled;
				const bool home_before = leash_return_done(stuck);
				const std::size_t give_ups_before = sim.m_report_ai.chase_give_ups;
				sim.self_test_tick(now, tick_seconds);
				const bool gave_up = sim.m_report_ai.chase_give_ups != give_ups_before;
				const bool took = stuck.target_id != 0 && (target_before == 0 || gave_up);
				result.acquisitions += took ? 1 : 0;
				result.retook_inside_ignore = result.retook_inside_ignore ||
				                              (took && !struck && gave_up_at != 0.0 && now - gave_up_at < ignore_seconds - decision_slack_seconds);
				if (took && gave_up_at != 0.0)
				{
					result.longest_gap_seconds = std::max(result.longest_gap_seconds, now - gave_up_at);
					if (result.first_retake_after == 0.0)
					{
						result.first_retake_after = now - began;
						result.first_retake_gap = now - gave_up_at;
					}
					result.retook_before_home = result.retook_before_home || (!struck && !home_before);
				}
				result.took_while_pulled = result.took_while_pulled || (stuck.leash_pulled && stuck.target_id != 0);
				result.holding_seconds += stuck.target_id != 0 ? tick_seconds : 0.0;
				result.settled_seconds += creature_activity::is_settled(stuck, now) ? tick_seconds : 0.0;
				if (gave_up)
				{
					++result.give_ups;
					gave_up_at = now;
					if (result.first_give_up_after == 0.0)
					{
						result.first_give_up_after = now - began;
						result.last_step_before_give_up = last_step_at - began;
						result.pulled_at_give_up = stuck.leash_pulled;
						result.ends_at_home = stuck.ignore_ends_at_home;
					}
				}
				if (pulled_before && !stuck.leash_pulled && result.back_after == 0.0)
				{
					result.back_after = now - began;
				}
				if (before.x != stuck.entity.tile_x() || before.y != stuck.entity.tile_y())
				{
					++result.steps;
					last_step_at = now;
				}
				result.farthest = std::max(result.farthest, apart(stuck, began_at));
			}
			result.searches = sim.m_report_ai.path_calls - cost_before.path_calls;
			result.hopeless = sim.m_report_ai.path_unreachable - cost_before.path_unreachable;
			return result;
		};

		// 4. STUCK OUTSIDE ITS WANDER RANGE: it gives up one window after its last step, and that is a leash pull -
		// it takes nothing, goes back, and the pull ends in its wander range.
		{
			npc& stuck = make_slime(pair->map, *far_spawn, pair->creature);
			const stuck_result result = run_stuck(stuck, stuck_seconds, 0.0);
			log::info("chase give-up stuck: on '{}' a creature at {},{} whose spawn tile is {},{} ({} tiles off, wander "
			          "{}) and a player standing still at {},{} (in sight, no path) for {:.0f}s -> {} acquisition(s), {} "
			          "give-up(s), the first after {:.1f}s ({:.1f}s after its last step), leash-pulled {}; back in its "
			          "wander range after {:.1f}s; {} step(s), {} path search(es); ended {} tiles from its spawn tile, {}",
			          pair->map.name, pair->creature.x, pair->creature.y, far_spawn->x, far_spawn->y,
			          game::chebyshev_distance(pair->creature.x, pair->creature.y, far_spawn->x, far_spawn->y),
			          slime_wander, pair->target.x, pair->target.y, stuck_seconds, result.acquisitions, result.give_ups,
			          result.first_give_up_after, result.first_give_up_after - result.last_step_before_give_up,
			          result.pulled_at_give_up ? "yes" : "no", result.back_after, result.steps, result.searches,
			          apart(stuck, *far_spawn), stuck.target_id != 0 ? "holding a target" : "holding no target");
			const double stalled_for = result.first_give_up_after - result.last_step_before_give_up;
			check(result.acquisitions == 1 && result.give_ups == 1 && stalled_for >= give_up_seconds - slime_glide_seconds - tick_seconds &&
			          stalled_for <= give_up_seconds + decision_slack_seconds,
			      "give-up: a creature that can no longer advance gives up one window after its last step");
			check(result.pulled_at_give_up && !result.took_while_pulled && result.back_after > result.first_give_up_after &&
			          !stuck.leash_pulled && apart(stuck, *far_spawn) <= slime_wander,
			      "give-up: it is a leash pull - it takes no target and goes back into its wander range");
			check(result.ends_at_home && !stuck.ignore_ends_at_home && stuck.ignored_target_id == 0,
			      "give-up: given up outside its wander range, the ignore is over once it is home");
			sim.remove_npc(slime_guid);
		}

		// 4a. THE SAME, WITH THE TARGET IN SIGHT OF ITS WANDER RANGE: arriving home ends the ignore, so the target
		// is taken again there, well inside the ignore time (user, 2026-10-01: the far creature may wait, the near
		// one must not).
		{
			constexpr int near_spawn_from_target = slime_sight + slime_wander - 1;
			std::optional<game::tile_coord> near_spawn;
			int near_spawn_gap = 0;
			for (int dy = -near_spawn_from_target; dy <= near_spawn_from_target; ++dy)
			{
				for (int dx = -near_spawn_from_target; dx <= near_spawn_from_target; ++dx)
				{
					const game::tile_coord tile{pair->target.x + dx, pair->target.y + dy};
					const int from_creature = game::chebyshev_distance(tile.x, tile.y, pair->creature.x, pair->creature.y);
					const int from_target = game::chebyshev_distance(tile.x, tile.y, pair->target.x, pair->target.y);
					if (from_target == near_spawn_from_target && cut_map->is_passable(tile.x, tile.y) &&
					    !cut_regions->unreachable(pair->creature, tile) &&
					    (!near_spawn.has_value() || from_creature < near_spawn_gap))
					{
						near_spawn = tile;
						near_spawn_gap = from_creature;
					}
				}
			}
			check(near_spawn.has_value(), "give-up: the stuck creature has a spawn tile whose wander range sees the target");
			if (!near_spawn.has_value())
			{
				return check.ok();
			}
			npc& stuck = make_slime(pair->map, *near_spawn, pair->creature);
			const stuck_result result = run_stuck(stuck, stuck_seconds, 0.0);
			log::info("chase give-up near home: on '{}' a creature at {},{} whose spawn tile is {},{} (wander {}, {} tiles "
			          "from the target) and a player standing still at {},{} (no path) for {:.0f}s -> {} acquisition(s), "
			          "{} give-up(s), the first after {:.1f}s, leash-pulled {}, ignore ends at home {}; home after {:.1f}s; "
			          "target taken again after {:.1f}s, {:.1f}s after the give-up (ignore {:.0f}s); {} step(s), {} path "
			          "search(es)",
			          pair->map.name, pair->creature.x, pair->creature.y, near_spawn->x, near_spawn->y, slime_wander,
			          near_spawn_from_target, pair->target.x, pair->target.y, stuck_seconds, result.acquisitions,
			          result.give_ups, result.first_give_up_after, result.pulled_at_give_up ? "yes" : "no",
			          result.ends_at_home ? "yes" : "no", result.back_after, result.first_retake_after,
			          result.first_retake_gap, ignore_seconds, result.steps, result.searches);
			check(result.pulled_at_give_up && result.ends_at_home && result.back_after > result.first_give_up_after,
			      "give-up: stuck outside its wander range it is pulled, and the ignore is the kind that ends at home");
			check(!result.retook_before_home && result.first_retake_after >= result.back_after &&
			          result.first_retake_gap > 0.0 && result.first_retake_gap < ignore_seconds - decision_slack_seconds,
			      "give-up: home again with the target still in sight, it takes it back before the ignore time is out - "
			      "and not before it is home");
			sim.remove_npc(slime_guid);
		}

		// 4b. NO LEASH (chase_distance -1): the rule is about progress, so it gives up all the same. A blow from the
		// target it gave up on is answered as any blow is - with no leash nobody is outside its spawn leash, so it
		// lands and the creature turns on the striker, ignore time or not.
		{
			npc& stuck = make_slime(pair->map, *far_spawn, pair->creature);
			stuck.leash_radius = creature_template::chase_unlimited;
			const std::size_t give_ups_before = sim.m_report_ai.chase_give_ups;
			const double began = now;
			while (sim.m_report_ai.chase_give_ups == give_ups_before && now - began < stuck_seconds)
			{
				sim.self_test_tick(now, tick_seconds);
			}
			const bool gave_up = sim.m_report_ai.chase_give_ups == give_ups_before + 1;
			const bool pulled = stuck.leash_pulled && stuck.target_id == 0;
			const bool ignoring = target_ignored(stuck, unreachable_id, now);
			const int hp_before = stuck.current_hp;
			static_cast<void>(sim.apply_health_delta(stuck, -strike_damage, struck_by(unreachable_player), nullptr, now));
			check(gave_up && pulled && ignoring,
			      "give-up: a creature with no leash gives up on no progress too, is pulled, and ignores that target");
			check(stuck.current_hp < hp_before && stuck.target_id == unreachable_id && !stuck.leash_pulled,
			      "give-up: struck by the target it gave up on, it turns on its attacker - being struck is not ignored");
			sim.remove_npc(slime_guid);
		}

		// 5. STUCK INSIDE ITS WANDER RANGE, the target in sight for two minutes (HB-0273's open point): it gives the
		// target up, takes nothing for the ignore time, and takes it again when that is out.
		{
			npc& stuck = make_slime(pair->map, pair->creature, pair->creature);
			const stuck_result result = run_stuck(stuck, unreachable_seconds, 0.0);
			log::info("chase give-up unreachable: on '{}' a creature on its spawn tile {},{} (wander {}) and a player "
			          "standing still at {},{} ({} tiles off, in sight, no path) for {:.0f}s -> {} acquisition(s), {} "
			          "give-up(s), the first after {:.1f}s ({:.1f}s after its last step); the longest wait from a give-up "
			          "to the next take {:.1f}s (ignore {:.0f}s); {} step(s), {} tiles from its spawn tile at the most; "
			          "{} path search(es), {} toward an unreachable goal; held a target {:.1f}s and stood settled {:.1f}s "
			          "of the {:.0f}s; at the end {}, awake {}",
			          pair->map.name, pair->creature.x, pair->creature.y, slime_wander, pair->target.x, pair->target.y,
			          game::chebyshev_distance(pair->creature.x, pair->creature.y, pair->target.x, pair->target.y),
			          unreachable_seconds, result.acquisitions, result.give_ups, result.first_give_up_after,
			          result.first_give_up_after - result.last_step_before_give_up, result.longest_gap_seconds,
			          ignore_seconds, result.steps, result.farthest, result.searches, result.hopeless,
			          result.holding_seconds, result.settled_seconds, unreachable_seconds,
			          stuck.target_id == unreachable_id ? "holding the target" : "holding no target",
			          stuck.awake ? "yes" : "no");
			check(result.give_ups >= 1 && result.first_give_up_after >= give_up_seconds && result.farthest <= slime_wander,
			      "give-up: a creature whose target no path reaches gives it up once the window has passed");
			check(!result.pulled_at_give_up && !result.ends_at_home,
			      "give-up: given up inside its wander range it is not pulled, and the ignore runs its whole time");
			check(!result.retook_inside_ignore && result.longest_gap_seconds >= ignore_seconds - decision_slack_seconds &&
			          result.settled_seconds > 0.0,
			      "give-up: it does not take that target again inside the ignore time, and stands settled meanwhile");
			constexpr std::size_t searches_per_chase = 2; // a plan per tile it can still advance from
			check(result.hopeless <= searches_per_chase * static_cast<std::size_t>(result.acquisitions),
			      "give-up: each chase of an unreachable target costs a couple of short searches, not one a decision");
			sim.remove_npc(slime_guid);
		}

		// 5b. THE SAME, STRUCK BY THAT TARGET EVERY TWO SECONDS (measured, no rule added): retaliation is not
		// ignored, so each blow that finds it untargeted turns it on the striker again.
		{
			npc& stuck = make_slime(pair->map, pair->creature, pair->creature);
			const stuck_result result = run_stuck(stuck, unreachable_seconds, strike_every_seconds);
			log::info("chase give-up struck: the same creature struck by that player every {:.0f}s for {:.0f}s -> {} "
			          "blow(s) landed, {} evaded, {} target take(s), {} give-up(s), the first after {:.1f}s; held a "
			          "target {:.1f}s and stood settled {:.1f}s of the {:.0f}s; {} path search(es)",
			          strike_every_seconds, unreachable_seconds, result.landed, result.evaded, result.acquisitions,
			          result.give_ups, result.first_give_up_after, result.holding_seconds, result.settled_seconds,
			          unreachable_seconds, result.searches);
			check(result.give_ups >= 1 && result.acquisitions >= result.give_ups && result.landed > 0 &&
			          result.evaded == 0,
			      "give-up: a striker it cannot reach is turned on again after each give-up - measured, not ruled on");
			sim.remove_npc(slime_guid);
		}

		// 6. ROOTED: while a status blocks its movement the clock is paused, not started over.
		{
			int rooting_status = 0;
			for (int id = 1; id <= status_id_scan && rooting_status == 0; ++id)
			{
				const status_effect_definition* def = sim.m_spells.status_of(id);
				rooting_status = def != nullptr && def->blocks_move && !def->blocks_attack ? id : 0;
			}
			check(rooting_status != 0, "give-up: the catalog has a status that blocks movement");
			npc& stuck = make_slime(pair->map, pair->creature, pair->creature);
			const std::size_t give_ups_before = sim.m_report_ai.chase_give_ups;
			// Let it walk as near as it can and stand stuck for five seconds.
			game::tile_coord last{stuck.entity.tile_x(), stuck.entity.tile_y()};
			double last_step_at = now;
			const double began = now;
			while (now - last_step_at < stalled_before_root_seconds && now - began < stuck_seconds)
			{
				sim.self_test_tick(now, tick_seconds);
				if (last.x != stuck.entity.tile_x() || last.y != stuck.entity.tile_y())
				{
					last = {stuck.entity.tile_x(), stuck.entity.tile_y()};
					last_step_at = now;
				}
			}
			const bool chasing_when_rooted = stuck.target_id == unreachable_id &&
			                                 sim.m_report_ai.chase_give_ups == give_ups_before;
			active_status root;
			root.status_effect_id = rooting_status;
			root.expires_at = now + rooted_seconds;
			stuck.statuses.push_back(root);
			const double rooted_at = now;
			while (now - rooted_at < rooted_seconds)
			{
				sim.self_test_tick(now, tick_seconds);
			}
			const bool held_while_rooted = stuck.target_id == unreachable_id &&
			                               sim.m_report_ai.chase_give_ups == give_ups_before;
			stuck.statuses.clear();
			const double released_at = now;
			while (sim.m_report_ai.chase_give_ups == give_ups_before && now - released_at < 2.0 * give_up_seconds)
			{
				sim.self_test_tick(now, tick_seconds);
			}
			const double after_release = now - released_at;
			log::info("chase give-up rooted: a creature stuck for {:.1f}s, then rooted for {:.0f}s -> {} give-up(s) while "
			          "rooted; it gave up {:.1f}s after the root ended ({:.0f}s window)",
			          rooted_at - last_step_at, rooted_seconds, held_while_rooted ? 0 : 1, after_release, give_up_seconds);
			check(chasing_when_rooted && held_while_rooted,
			      "give-up: a rooted creature does not give up, however long the root lasts");
			const double owed = give_up_seconds - (rooted_at - last_step_at);
			check(sim.m_report_ai.chase_give_ups == give_ups_before + 1 && after_release >= owed - decision_slack_seconds &&
			          after_release <= owed + decision_slack_seconds,
			      "give-up: the root paused the clock - what was left of the window runs after it, not a whole new one");
			sim.remove_npc(slime_guid);
		}
		// 7. KEPT AWAY BY BODIES ALONE (user, 2026-10-01: "up close that means people can't kite groups properly"):
		// a ring of creatures around it, its target on open ground in sight. The terrain offers a path, so it
		// never gives up; when a body leaves it walks in and swings.
		{
			constexpr std::uint32_t first_wall_guid = creature_guid_base + 10;
			constexpr int wall_gap = 4;               // the target: in sight, not in reach
			constexpr double walled_seconds = 60.0;
			constexpr double released_seconds = 30.0; // the walk in is two steps
			constexpr double fast_rest_seconds = 0.08; // the fastest seeded cadence: 0.4 s a tile
			const auto walled_in = [&](double rest_seconds, std::string_view pace_name, client_session& quarry)
			{
				sim.self_test_place(quarry, spawn.x + wall_gap, spawn.y);
				const std::uint32_t quarry_id = quarry.entity.id();
				npc& slime = make_slime(field_map, spawn, spawn);
				slime.step_pause = rest_seconds;
				std::uint32_t east_guid = 0;
				for (int index = 0; index < static_cast<int>(game::direction_count); ++index)
				{
					const game::tile_delta step = game::direction_delta(static_cast<game::direction>(index));
					const std::uint32_t guid = first_wall_guid + static_cast<std::uint32_t>(index);
					npc body = self_test_creature(guid, field_map.id, spawn.x + step.dx, spawn.y + step.dy);
					body.spawn_x = spawn.x + step.dx;
					body.spawn_y = spawn.y + step.dy;
					body.wander_radius = 0; // on its post: it stands
					body.is_aggressive = false;
					body.entity.set_faction(game::faction::enemy);
					body.max_hp = sturdy_hp;
					body.current_hp = sturdy_hp;
					sim.add_npc(std::move(body), now);
					east_guid = step.dx == 1 && step.dy == 0 ? guid : east_guid;
				}
				npc& walled = *sim.find_npc(slime_guid); // add_npc may have moved the roster
				const creature_ai_cost cost_before = sim.m_report_ai;
				const game::tile_coord stood{walled.entity.tile_x(), walled.entity.tile_y()};
				const double began = now;
				bool held = true;
				bool taken = false;
				while (now - began < walled_seconds)
				{
					sim.self_test_tick(now, tick_seconds);
					taken = taken || walled.target_id == quarry_id;
					held = held && (!taken || (walled.target_id == quarry_id && walled.state == npc::ai_state::chase));
				}
				const std::size_t give_ups = sim.m_report_ai.chase_give_ups - cost_before.chase_give_ups;
				const std::size_t searches = sim.m_report_ai.path_calls - cost_before.path_calls;
				const bool stayed = walled.entity.tile_x() == stood.x && walled.entity.tile_y() == stood.y;
				// A body moves away: the east one, between it and the target.
				sim.remove_npc(east_guid);
				npc& freed = *sim.find_npc(slime_guid);
				freed.next_attack_time = now; // it may swing from here on
				const double released_at = now;
				double swung_after = 0.0;
				while (swung_after == 0.0 && now - released_at < released_seconds)
				{
					const double swing_before = freed.next_attack_time;
					sim.self_test_tick(now, tick_seconds);
					swung_after = freed.next_attack_time != swing_before ? now - released_at : 0.0;
				}
				sim.flush_pending_swing(slime_guid, now); // HB-0637: the swing lands, striking its target down
				log::info("chase give-up walled in ({}): a creature ringed by 8 standing creatures, a player {} tiles off on "
				          "open ground for {:.0f}s -> {} give-up(s), {}, {} path search(es) ({:.2f} a second, one per "
				          "blocked step at a {:.2f}s rest); a body removed -> it swung at the player after {:.1f}s, {} "
				          "tile(s) from them",
				          pace_name, wall_gap, walled_seconds, give_ups,
				          taken && held ? "holding the target throughout" : "target not held",
				          searches, static_cast<double>(searches) / walled_seconds, rest_seconds, swung_after,
				          apart(freed, {quarry.entity.tile_x(), quarry.entity.tile_y()}));
				check(give_ups == 0 && taken && held && stayed,
				      "give-up: a creature kept from its target by bodies alone holds it and never gives up");
				check(swung_after > 0.0 && freed.target_id == quarry_id &&
				          apart(freed, {quarry.entity.tile_x(), quarry.entity.tile_y()}) <= freed.attack_radius,
				      "give-up: when a body moves away it walks in and attacks");
				// One search per blocked step and no more: a decision in between searches for nothing.
				constexpr double grain_slack = 2.0;
				const double blocked_steps = walled_seconds / std::max(rest_seconds, tick_seconds);
				check(static_cast<double>(searches) <= blocked_steps + grain_slack,
				      "give-up: walled in by bodies it plans once per blocked step, not once per decision or tick");
				sim.remove_npc(slime_guid);
				for (int index = 0; index < static_cast<int>(game::direction_count); ++index)
				{
					sim.remove_npc(first_wall_guid + static_cast<std::uint32_t>(index));
				}
			};
			walled_in(slime_rest_seconds, "a slime, 2.1 s a tile", player);
			// Each run ends with its target struck down, so the second has its own.
			walled_in(fast_rest_seconds, "the fastest cadence, 0.4 s a tile", bystander);
		}
		check(sim.tiles_match_scan(), "give-up: the tile index followed every placement");
		return check.ok();
	}

	bool world_runtime::self_test_boot_placement(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace units = hb::shared::units;
		hb::shared::util::self_test_checks check;

		constexpr std::uint64_t roll_seed = 0x0268;
		constexpr int saved_max_hp = 77;
		constexpr int saved_hp = 33;
		constexpr int saved_max_mp = 21;
		constexpr int saved_mp = 5;
		constexpr int saved_dodge = 3;
		constexpr int saved_direction = 2;
		constexpr int pinned_facing = 4;
		constexpr int field_half = 10;
		constexpr int saved_west = 6; // a saved tile this far from a post: outside the ring a blocked anchor searches
		constexpr double boot = 1000.0;
		constexpr double step_at = 1010.0;

		// 1. THE WHOLE SEEDED WORLD: every active spawner's population as saved rows, each saved ON ITS SPAWNER'S
		// ANCHOR - all of one spawner's on one tile, so a placement that read the saved tile would stack them.
		{
			self_test_rig rig(world, maps);
			world_runtime& sim = *rig.sim;
			check(rig.loaded, "boot placement: the catalogs load");
			if (!rig.loaded)
			{
				return check.ok();
			}
			sim.m_roll.seed(roll_seed);
			std::uint32_t next_guid = creature_guid_base + 1;
			boot_placement_report report;
			std::size_t rows = 0;
			std::size_t spawners = 0;
			std::size_t moved = 0;
			std::size_t off_rectangle = 0; // rolled, but onto the anchor or a ring tile: the rectangle had no room
			std::unordered_map<std::int64_t, std::size_t> stale_by_map;
			bool free_tiles = true;
			bool identity_kept = true;
			bool spawn_point_is_tile = true;
			bool in_spawn_area = true;
			bool row_image_kept = true;
			bool stale_rows_listed = true;
			bool facing_ruled = true;
			bool asleep = true;
			const double started = monotonic_seconds();
			for (const creature_spawn_def& spawn : rig.creatures.spawns())
			{
				const game::map_data* map = maps.map_of(spawn.map_id);
				const creature_template* tmpl = rig.creatures.template_of(spawn.creature_id);
				if (map == nullptr || tmpl == nullptr)
				{
					continue;
				}
				++spawners;
				for (int index = 0; index < spawn.spawn_limit; ++index)
				{
					saved_creature row;
					row.guid = next_guid++;
					row.max_hp = saved_max_hp;
					row.current_hp = saved_hp;
					row.max_mp = saved_max_mp;
					row.current_mp = saved_mp;
					row.dodge = saved_dodge;
					row.tile = {spawn.point_x, spawn.point_y};
					row.direction = saved_direction;
					++rows;
					const double pick_started = monotonic_seconds();
					const boot_tile placed = sim.pick_boot_tile(spawn, map, row.tile);
					report.pick_seconds += monotonic_seconds() - pick_started;
					count_boot_tile(report, placed.source);
					if (placed.source == boot_tile_source::left_out)
					{
						log::info("boot placement: spawner {} on '{}' (limit {}, rectangle {}x{} at {},{}, anchor {},{}) had "
						          "no free tile for its creature {} of {}",
						          spawn.id, maps.label_of(spawn.map_id), spawn.spawn_limit, spawn.range_width,
						          spawn.range_height,
						          spawn.range_x, spawn.range_y, spawn.point_x, spawn.point_y, index + 1, spawn.spawn_limit);
						continue;
					}
					free_tiles = free_tiles && map->is_passable(placed.tile.x, placed.tile.y) &&
					             !sim.tile_occupied(spawn.map_id, placed.tile.x, placed.tile.y, 0);
					const npc& instance = sim.resume_creature(row, spawn, *tmpl, placed.tile, boot);
					identity_kept = identity_kept && instance.entity.id() == row.guid && instance.spawn_id == spawn.id &&
					                instance.creature_id == tmpl->id && instance.max_hp == saved_max_hp &&
					                instance.current_hp == saved_hp && instance.max_mp == saved_max_mp &&
					                instance.current_mp == saved_mp && instance.dodge == saved_dodge;
					spawn_point_is_tile = spawn_point_is_tile && instance.spawn_x == placed.tile.x &&
					                      instance.spawn_y == placed.tile.y && instance.entity.tile_x() == placed.tile.x &&
					                      instance.entity.tile_y() == placed.tile.y;
					const bool in_rectangle = spawn.range_width > 0 && spawn.range_height > 0 &&
					                          placed.tile.x >= spawn.range_x && placed.tile.x < spawn.range_x + spawn.range_width &&
					                          placed.tile.y >= spawn.range_y && placed.tile.y < spawn.range_y + spawn.range_height;
					const bool near_anchor = game::chebyshev_distance(placed.tile.x, placed.tile.y, spawn.point_x,
					                                                  spawn.point_y) <= npc_spawn_search_radius;
					in_spawn_area = in_spawn_area && (in_rectangle || near_anchor);
					off_rectangle += placed.source == boot_tile_source::rolled && !in_rectangle ? 1 : 0;
					row_image_kept = row_image_kept &&
					                 instance.saved == creature_save_image{.x = row.tile.x,
					                                                       .y = row.tile.y,
					                                                       .direction = saved_direction,
					                                                       .current_hp = saved_hp,
					                                                       .current_mp = saved_mp};
					const bool stale = save_image_of(instance) != instance.saved;
					stale_rows_listed = stale_rows_listed && stale == instance.save_listed;
					stale_by_map[instance.map_id] += stale ? 1 : 0;
					report.rows_stale += stale ? 1 : 0;
					facing_ruled = facing_ruled && static_cast<int>(instance.entity.facing()) ==
					                                   (spawn.facing >= 0 ? spawn.facing : saved_direction);
					asleep = asleep && !instance.awake;
					moved += placed.tile != row.tile ? 1 : 0;
				}
			}
			const double total_seconds = monotonic_seconds() - started;
			log::info("boot placement: {} saved creature(s) of {} spawner(s), each saved on its spawner's anchor -> {} "
			          "rolled onto a fresh tile ({} of them onto the anchor or a ring tile, the rectangle having no "
			          "room), {} kept the saved tile, {} left out; {} stand on another tile than their row's; the tile "
			          "rolls took {:.2f} ms of {:.2f} ms for the placement; {} row(s) stale and listed for the save cycle",
			          rows, spawners, report.rolled, off_rectangle, report.kept_saved_tile, report.left_out, moved,
			          report.pick_seconds * units::milliseconds_per_second,
			          total_seconds * units::milliseconds_per_second, report.rows_stale);
			check(rows != 0 && report.rolled + report.kept_saved_tile + report.left_out == rows &&
			          sim.m_npcs.size() == report.rolled + report.kept_saved_tile,
			      "boot placement: every saved creature of the seeded world is placed or accounted for");
			check(free_tiles && sim.tiles_match_scan(),
			      "boot placement: each lands on a passable tile no other body holds, and the tile index lists it");
			check(in_spawn_area && spawn_point_is_tile,
			      "boot placement: the tile is inside its spawner's area, and it is the creature's spawn point");
			check(identity_kept, "boot placement: guid, spawner, template, rolled stats and saved pools are kept");
			check(facing_ruled, "boot placement: a pinned spawn facing is applied, any other keeps its saved facing");
			check(row_image_kept && stale_rows_listed && asleep,
			      "boot placement: `saved` still says what the row holds, and a creature whose row is stale is listed "
			      "for its map's next save step, asleep");

			// 1b. THE SAVE CYCLE ABSORBS IT: one map's step writes that map's stale rows, and nothing is left dirty.
			std::int64_t busiest_map = 0;
			std::size_t busiest_stale = 0;
			for (const auto& [map_id, stale] : stale_by_map)
			{
				if (stale > busiest_stale || (stale == busiest_stale && map_id < busiest_map))
				{
					busiest_map = map_id;
					busiest_stale = stale;
				}
			}
			const bool listed_before = sim.m_activity.has_changed(busiest_map);
			const double step_started = monotonic_seconds();
			const creature_save_step step = save_map_creatures(
				sim.m_activity, busiest_map, [&sim](std::uint32_t id) { return sim.find_npc(id); }, sim.m_persistence,
				step_at, false);
			const double step_seconds = monotonic_seconds() - step_started;
			bool map_clean = true;
			for (const std::uint32_t id : sim.m_activity.roster_of(busiest_map))
			{
				const npc* subject = sim.find_npc(id);
				map_clean = map_clean && subject != nullptr && save_image_of(*subject) == subject->saved &&
				            !subject->save_listed;
			}
			log::info("boot placement: the busiest map ({}) has {} stale row(s); its save step examined {}, queued {} "
			          "row(s) as one unit in {:.2f} ms on the tick",
			          busiest_map, busiest_stale, step.examined, step.written,
			          step_seconds * units::milliseconds_per_second);
			check(listed_before && busiest_stale != 0 && step.written == busiest_stale && step.changed == busiest_stale &&
			          map_clean && !sim.m_activity.has_changed(busiest_map),
			      "boot placement: a map's save step writes every stale row of that map once, and leaves none listed");
		}

		// 2. A POST, AND AN AREA WITH NO ROOM, on clear ground in a world of their own.
		self_test_rig rig(world, maps);
		world_runtime& sim = *rig.sim;
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		const creature_template* tmpl =
			rig.creatures.spawns().empty() ? nullptr : rig.creatures.template_of(rig.creatures.spawns().front().creature_id);
		check(rig.loaded && found_field.has_value() && tmpl != nullptr,
		      "boot placement: a map has clear ground to test on and a template to place");
		if (!rig.loaded || !found_field.has_value() || tmpl == nullptr)
		{
			return check.ok();
		}
		sim.m_roll.seed(roll_seed);
		const map_identity& field_map = found_field->identity;
		const game::map_data* field = maps.map_of(field_map.id);
		const game::tile_coord post = found_field->centre;
		const game::tile_coord far_tile{post.x - saved_west, post.y};
		std::uint32_t next_guid = creature_guid_base + 1;
		const auto saved_at = [&next_guid](game::tile_coord tile)
		{
			saved_creature row;
			row.guid = next_guid++;
			row.max_hp = saved_max_hp;
			row.current_hp = saved_hp;
			row.max_mp = saved_max_mp;
			row.current_mp = saved_mp;
			row.dodge = saved_dodge;
			row.tile = tile;
			row.direction = saved_direction;
			return row;
		};
		// A zero-size spawner is its anchor: the post of whatever it spawns.
		creature_spawn_def post_spawn = rig.creatures.spawns().front();
		post_spawn.map_id = field_map.id;
		post_spawn.point_x = post.x;
		post_spawn.point_y = post.y;
		post_spawn.range_x = 0;
		post_spawn.range_y = 0;
		post_spawn.range_width = 0;
		post_spawn.range_height = 0;
		post_spawn.facing = pinned_facing;

		// 2a. Saved off its post - mid-chase, mid-walk-back - it lands ON its post, facing as the spawn pins it.
		const saved_creature guard_row = saved_at(far_tile);
		const boot_tile guard_tile = sim.pick_boot_tile(post_spawn, field, guard_row.tile);
		check(guard_tile.source == boot_tile_source::rolled && guard_tile.tile == post,
		      "boot placement: a creature of a zero-size spawner is placed on the anchor, wherever it was saved");
		const npc& guard = sim.resume_creature(guard_row, post_spawn, *tmpl, guard_tile.tile, boot);
		check(guard.spawn_x == post.x && guard.spawn_y == post.y && guard.entity.tile_x() == post.x &&
		          guard.entity.tile_y() == post.y && static_cast<int>(guard.entity.facing()) == pinned_facing &&
		          guard.save_listed,
		      "boot placement: its post is its spawn point again, it faces as the spawn pins it, and its row is stale");
		// 2b. A second one finds the post held: the tile beside it, as a fresh spawn would.
		const boot_tile second_tile = sim.pick_boot_tile(post_spawn, field, far_tile);
		check(second_tile.source == boot_tile_source::rolled && second_tile.tile != post &&
		          game::chebyshev_distance(second_tile.tile.x, second_tile.tile.y, post.x, post.y) == 1,
		      "boot placement: with the anchor held, the roll falls back to the ring around it, nearest first");

		// 2c. NO ROOM: every tile the roll could give is held. The creature keeps its saved tile when that is
		// free, and is left out of the boot - its row untouched - when that is held too.
		for (int dy = -npc_spawn_search_radius; dy <= npc_spawn_search_radius; ++dy)
		{
			for (int dx = -npc_spawn_search_radius; dx <= npc_spawn_search_radius; ++dx)
			{
				const game::tile_coord tile{post.x + dx, post.y + dy};
				if (!sim.tile_occupied(field_map.id, tile.x, tile.y, 0))
				{
					npc blocker = self_test_creature(next_guid++, field_map.id, tile.x, tile.y);
					sim.add_npc(std::move(blocker), boot);
				}
			}
		}
		const boot_tile crowded = sim.pick_boot_tile(post_spawn, field, far_tile);
		check(crowded.source == boot_tile_source::saved && crowded.tile == far_tile,
		      "boot placement: with no free tile in its spawn area a saved creature keeps its saved tile");
		const npc& kept = sim.resume_creature(saved_at(far_tile), post_spawn, *tmpl, crowded.tile, boot);
		check(kept.entity.tile_x() == far_tile.x && kept.spawn_x == far_tile.x && kept.spawn_y == far_tile.y,
		      "boot placement: the saved tile it keeps is its spawn point");
		const boot_tile refused = sim.pick_boot_tile(post_spawn, field, far_tile);
		check(refused.source == boot_tile_source::left_out,
		      "boot placement: with its saved tile held too it is left out of this boot");
		// 2d. A map that is not loaded has nothing to roll on: the saved tile, as before.
		const boot_tile unloaded = sim.pick_boot_tile(post_spawn, nullptr, far_tile);
		check(unloaded.source == boot_tile_source::saved && unloaded.tile == far_tile,
		      "boot placement: a creature whose map is not loaded keeps its saved tile");
		check(sim.tiles_match_scan(), "boot placement: the tile index followed every placement");
		return check.ok();
	}

	bool world_runtime::self_test_acquisition_filters(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr std::uint32_t hunter_guid = creature_guid_base + 1;
		constexpr std::uint32_t near_creature_guid = creature_guid_base + 2;
		constexpr std::uint32_t far_creature_guid = creature_guid_base + 3;
		constexpr std::uint32_t pet_guid = creature_guid_base + 4;
		constexpr std::uint32_t near_id = 21; // entered first: the earlier session, which wins a tie
		constexpr std::uint32_t far_id = 22;
		constexpr std::int64_t near_character = 61;
		constexpr std::int64_t far_character = 62;
		constexpr std::size_t session_count = 2;
		constexpr int sight = 4;
		constexpr int chase = 8;
		constexpr int near_gap = 1;
		constexpr int mid_gap = 2;
		constexpr int far_gap = 3;
		constexpr int field_half = 10;
		constexpr int pet_gap = 2;      // the pet's nearer candidate stands this far from it
		constexpr int pet_far_gap = 3;
		constexpr double never = 1.0e12;

		self_test_rig rig(world, maps);
		world_runtime& sim = *rig.sim;
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		const game::map_data* map = found_field.has_value() ? maps.map_of(found_field->identity.id) : nullptr;
		check(rig.loaded && map != nullptr, "acquisition: the catalogs load and a map has clear ground to test on");
		if (!rig.loaded || map == nullptr)
		{
			return check.ok();
		}
		const map_identity& field_map = found_field->identity;
		const game::tile_coord centre = found_field->centre;
		const game::tile_coord out_east{centre.x + field_half, centre.y};
		const game::tile_coord out_west{centre.x - field_half, centre.y};
		const double now = 1000.0;

		const auto add_creature = [&](std::uint32_t guid, game::tile_coord at, game::faction team) -> npc&
		{
			npc rolled = self_test_creature(guid, field_map.id, at.x, at.y);
			rolled.spawn_x = at.x;
			rolled.spawn_y = at.y;
			rolled.is_aggressive = false;
			rolled.entity.set_faction(team);
			rolled.next_attack_time = never;
			return sim.add_npc(std::move(rolled), now);
		};
		constexpr std::size_t creature_count = 4;
		sim.m_npcs.reserve(creature_count); // the creatures are held by reference below
		npc& hunter = add_creature(hunter_guid, centre, game::faction::enemy);
		hunter.is_aggressive = true;
		hunter.wander_radius = sight;
		hunter.aggro_radius = sight;
		hunter.leash_radius = chase;
		sim.m_clients.reserve(session_count); // the sessions are held by reference below
		client_session& near_player =
			sim.self_test_enter_player(near_id, near_character, field_map, centre.x + near_gap, centre.y);
		client_session& far_player =
			sim.self_test_enter_player(far_id, far_character, field_map, centre.x - far_gap, centre.y);

		// One decision of an untargeted creature: whom does it take?
		const auto choice_of = [&sim, map, now](npc& subject, npc::ai_state resting) -> std::uint32_t
		{
			subject.state = resting;
			subject.target_id = 0;
			subject.leash_pulled = false;
			subject.path.clear();
			subject.path_index = 0;
			sim.decide_npc(subject, *map, now);
			return subject.target_id;
		};
		const auto choice = [&]() { return choice_of(hunter, npc::ai_state::wander); };

		// 1. THE NEAREST VALID CANDIDATE, as ever, when the nearest is valid.
		check(choice() == near_id, "acquisition: with every candidate valid it takes the nearest");

		// 2. A REFUSED NEARER PLAYER NO LONGER HIDES A VALID FARTHER ONE (user, 2026-10-01), filter by filter.
		sim.m_concealed_ids.insert(near_id);
		const std::uint32_t past_concealed = choice();
		sim.m_concealed_ids.erase(near_id);
		check(past_concealed == far_id, "acquisition: a concealed player beside it does not hide a visible one farther off");
		near_player.arrival_grace_until = now + player_tuning{}.arrival_grace_seconds;
		const std::uint32_t past_arriving = choice();
		near_player.arrival_grace_until = 0.0;
		check(past_arriving == far_id,
		      "acquisition: a player under arrival grace beside it does not hide a player farther off");
		near_player.dead = true;
		sim.sync_tile(near_player);
		const std::uint32_t past_corpse = choice();
		near_player.dead = false;
		sim.sync_tile(near_player);
		check(past_corpse == far_id, "acquisition: a corpse beside it is no candidate");
		// A guard: its own faction's player is no prey, the other faction's is.
		hunter.entity.set_faction(game::faction::aresden);
		near_player.entity.set_faction(game::faction::aresden);
		far_player.entity.set_faction(game::faction::elvine);
		const std::uint32_t past_friend = choice();
		sim.m_concealed_ids.insert(far_id);
		const std::uint32_t nobody_valid = choice();
		sim.m_concealed_ids.erase(far_id);
		check(past_friend == far_id && nobody_valid == 0,
		      "acquisition: a friendly player beside a guard does not hide a hostile one, and with none valid it "
		      "takes nothing");
		hunter.entity.set_faction(game::faction::enemy);

		// 3. THE TIE ORDER IS KEPT: two players at one distance, the earlier session wins - among the VALID.
		sim.self_test_place(far_player, centre.x - near_gap, centre.y);
		const std::uint32_t tie_winner = choice();
		sim.m_concealed_ids.insert(near_id);
		const std::uint32_t tie_runner_up = choice();
		sim.m_concealed_ids.erase(near_id);
		check(tie_winner == near_id && tie_runner_up == far_id,
		      "acquisition: of two players at one distance the earlier session is taken, and the later one when "
		      "the earlier is refused");

		// 4. CREATURES, the same way: a guard among monsters, the players out of sight.
		sim.self_test_place(near_player, out_east.x, out_east.y);
		sim.self_test_place(far_player, out_west.x, out_west.y);
		hunter.entity.set_faction(game::faction::aresden);
		npc& near_creature = add_creature(near_creature_guid, {centre.x, centre.y + near_gap}, game::faction::enemy);
		npc& far_creature = add_creature(far_creature_guid, {centre.x, centre.y - far_gap}, game::faction::enemy);
		const std::uint32_t nearest_monster = choice();
		sim.m_concealed_ids.insert(near_creature_guid);
		const std::uint32_t past_hidden_monster = choice();
		sim.m_concealed_ids.erase(near_creature_guid);
		near_creature.entity.set_faction(game::faction::aresden);
		const std::uint32_t past_friendly_creature = choice();
		near_creature.entity.set_faction(game::faction::enemy);
		check(nearest_monster == near_creature_guid && past_hidden_monster == far_creature_guid &&
		          past_friendly_creature == far_creature_guid,
		      "acquisition: a concealed or friendly creature beside it does not hide a hostile one farther off");

		// 5. PLAYERS AND CREATURES TOGETHER: the nearer of the two valid candidates, and the player on a tie.
		sim.self_test_place(far_player, centre.x - mid_gap, centre.y); // the elvine player, hostile to this guard
		sim.self_test_place(far_creature, centre.x, centre.y - mid_gap);
		sim.self_test_place(near_creature, out_east.x, out_east.y - 1);
		const std::uint32_t tie_across_kinds = choice();
		sim.self_test_place(far_creature, centre.x, centre.y - near_gap);
		const std::uint32_t creature_nearer = choice();
		sim.self_test_place(far_creature, centre.x, centre.y - far_gap);
		const std::uint32_t player_nearer = choice();
		// The nearer of them refused: the other kind is taken, not nothing.
		sim.m_concealed_ids.insert(far_id);
		const std::uint32_t past_hidden_player = choice();
		sim.m_concealed_ids.erase(far_id);
		check(tie_across_kinds == far_id && creature_nearer == far_creature_guid && player_nearer == far_id &&
		          past_hidden_player == far_creature_guid,
		      "acquisition: across players and creatures the nearest valid one is taken, a player winning a tie");
		const bool index_agrees = sim.tiles_match_scan() && sim.lookups_match_scan(hunter, now);

		// 6. THE LEASH TEST IS ONE OF THE FILTERS: a pet's candidate past its summoner's leash is refused, and a
		// farther one inside it is taken.
		const int owner_leash = sim.m_combat.spells.summon_leash_tiles;
		check(owner_leash > sight && owner_leash + 1 <= 2 * field_half, "acquisition: the pet scene fits the field");
		if (owner_leash + 1 > 2 * field_half)
		{
			return check.ok();
		}
		sim.remove_npc(hunter_guid);
		sim.self_test_place(far_player, out_east.x, out_east.y - pet_far_gap);
		client_session& owner = near_player;
		sim.self_test_place(owner, out_west.x, out_west.y);
		const game::tile_coord pet_tile{out_west.x + owner_leash - 1, out_west.y};
		npc& pet = add_creature(pet_guid, pet_tile, game::faction::aresden);
		pet.summoner_character_id = near_character;
		pet.is_aggressive = true;
		pet.aggro_radius = sight;
		pet.leash_radius = chase;
		pet.next_step_time = never;
		npc* outside = sim.find_npc(near_creature_guid);
		npc* inside = sim.find_npc(far_creature_guid);
		check(outside != nullptr && inside != nullptr, "acquisition: the pet's candidates are in the world");
		if (outside == nullptr || inside == nullptr)
		{
			return check.ok();
		}
		sim.self_test_place(*outside, pet_tile.x + pet_gap, pet_tile.y); // one tile past the leash to the owner
		sim.self_test_place(*inside, pet_tile.x - pet_far_gap, pet_tile.y);
		const std::uint32_t pet_choice = choice_of(pet, npc::ai_state::follow);
		sim.self_test_place(*outside, pet_tile.x + 1, pet_tile.y); // exactly at the leash
		const std::uint32_t pet_choice_inside = choice_of(pet, npc::ai_state::follow);
		check(pet_choice == far_creature_guid && pet_choice_inside == near_creature_guid,
		      "acquisition: a pet passes over a nearer candidate past its summoner's leash for a farther one inside "
		      "it, and takes the nearer one once it stands inside");
		check(index_agrees && sim.tiles_match_scan() && sim.lookups_match_scan(pet, now),
		      "acquisition: the tile index answers every filtered lookup as the full scans do");
		return check.ok();
	}

	bool world_runtime::self_test_posted_creature(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr std::uint32_t guard_guid = creature_guid_base + 1;
		constexpr std::uint32_t post_blocker_guid = creature_guid_base + 2;
		constexpr std::uint32_t ring_blocker_guid = creature_guid_base + 10; // + a compass direction
		constexpr std::uint32_t walker_id = 12;
		constexpr std::int64_t walker_character = 44;
		constexpr int sight = 4;
		constexpr int chase = 6;
		constexpr int stray_tiles = chase + 1;
		constexpr int away_west = 5;   // where the displaced guard starts, on the post's row
		constexpr int field_half = 10;
		constexpr int struck_hp = 5;
		constexpr int settle_tick_limit = 60;
		constexpr double never = 1.0e12;
		constexpr double glide_seconds = 0.3;
		constexpr double rest_seconds = 0.2;
		constexpr double tick_seconds = 1.0; // longer than a glide and a rest, so every tick decides and steps

		self_test_rig rig(world, maps);
		world_runtime& sim = *rig.sim;
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		check(rig.loaded && found_field.has_value(), "posted: the catalogs load and a map has clear ground to test on");
		if (!rig.loaded || !found_field.has_value())
		{
			return check.ok();
		}
		const map_identity& field_map = found_field->identity;
		const game::tile_coord post = found_field->centre;
		const double retry_seconds = sim.m_combat.creature_post_retry_seconds;

		double now = 1000.0;
		const auto add_blocker = [&](std::uint32_t guid, game::tile_coord at)
		{
			// A body of the guard's own faction, asleep: it holds its tile and does nothing else.
			npc rolled = self_test_creature(guid, field_map.id, at.x, at.y);
			rolled.spawn_x = at.x;
			rolled.spawn_y = at.y;
			rolled.is_aggressive = false;
			rolled.entity.set_faction(game::faction::enemy);
			sim.add_npc(std::move(rolled), now);
		};

		npc rolled = self_test_creature(guard_guid, field_map.id, post.x - away_west, post.y);
		rolled.spawn_x = post.x;
		rolled.spawn_y = post.y;
		rolled.is_aggressive = true;
		rolled.entity.set_faction(game::faction::enemy);
		rolled.wander_radius = 0;
		rolled.aggro_radius = sight;
		rolled.leash_radius = chase;
		rolled.step_interval = glide_seconds;
		rolled.step_pause = rest_seconds;
		rolled.next_attack_time = never;
		// The guard is added first and held by reference: the storage is reserved, and a removal moves only the
		// last creature.
		constexpr std::size_t creature_count = 2 + static_cast<std::size_t>(game::direction_count);
		sim.m_npcs.reserve(creature_count);
		npc& guard = sim.add_npc(std::move(rolled), now);
		sim.wake_creature(guard, now, scripts::wake_cause::struck);
		guard.next_decision_time = now;
		guard.next_step_time = now;
		add_blocker(post_blocker_guid, post);
		client_session& walker =
			sim.self_test_enter_player(walker_id, walker_character, field_map, post.x + field_half, post.y);

		const auto from_post = [&guard, &post]()
		{
			return game::chebyshev_distance(guard.entity.tile_x(), guard.entity.tile_y(), post.x, post.y);
		};
		const auto searches = [&sim]() { return sim.m_report_ai.path_calls; };
		// Ticks until it stands beside its post, or the limit.
		const auto settle = [&]()
		{
			for (int ticks = 0; ticks < settle_tick_limit && guard.post != npc::post_stand::beside; ++ticks)
			{
				sim.self_test_tick(now, tick_seconds);
			}
			return guard.post == npc::post_stand::beside;
		};
		// Ticks up to, not past, the next try at the post: did it stand still and search for nothing?
		const auto stands_until_retry = [&]()
		{
			const game::tile_coord stood{guard.entity.tile_x(), guard.entity.tile_y()};
			const std::size_t searches_before = searches();
			bool stood_still = true;
			int ticks = 0;
			while (now + tick_seconds < guard.next_post_retry_time)
			{
				sim.self_test_tick(now, tick_seconds);
				++ticks;
				stood_still = stood_still && guard.entity.tile_x() == stood.x && guard.entity.tile_y() == stood.y &&
				              guard.post == npc::post_stand::beside;
			}
			return stood_still && ticks > 1 && searches() == searches_before;
		};
		// Back to an untargeted, un-pulled guard standing on a tile.
		const auto stand_guard = [&](int x, int y)
		{
			guard.state = npc::ai_state::wander;
			guard.target_id = 0;
			guard.leash_pulled = false;
			guard.post = npc::post_stand::none;
			guard.path.clear();
			guard.path_index = 0;
			guard.chase_planned = false;
			guard.flinch_until = 0.0;
			guard.step_from_x = x;
			guard.step_from_y = y;
			guard.step_started_seconds = 0.0;
			sim.self_test_place(guard, x, y);
		};

		// 1. DISPLACED, NOT PULLED, ITS POST HELD (user, 2026-10-01): it walks to a free tile beside the post on
		// one path search, and stands there. That counts as back.
		const std::size_t searches_at_start = searches();
		const bool settled = settle();
		const double settled_at = now;
		check(settled && from_post() == 1 && searches() == searches_at_start + 1,
		      "posted: its post held by another body, it walks to a free tile beside it on one path search");
		check(leash_return_done(guard) && guard.state == npc::ai_state::wander && guard.target_id == 0,
		      "posted: standing beside its held post counts as returned");
		check(guard.next_post_retry_time == settled_at + retry_seconds && retry_seconds > tick_seconds,
		      "posted: its next try at the post is combat.creature_post_retry_seconds away");

		// 2. BETWEEN TRIES it stands and searches for nothing; the try itself, the post still held, costs no
		// path search either.
		const bool stood_first_wait = stands_until_retry();
		const game::tile_coord beside_tile{guard.entity.tile_x(), guard.entity.tile_y()};
		const std::size_t searches_before_retry = searches();
		sim.self_test_tick(now, tick_seconds);
		sim.self_test_tick(now, tick_seconds);
		check(stood_first_wait, "posted: between tries it stands still and runs no path search");
		check(guard.post == npc::post_stand::beside && guard.entity.tile_x() == beside_tile.x &&
		          guard.entity.tile_y() == beside_tile.y && searches() == searches_before_retry &&
		          guard.next_post_retry_time > settled_at + retry_seconds,
		      "posted: a try that finds the post still held leaves it standing, with the next try a full wait off");

		// 3. IT TAKES TARGETS from beside its post, and a real leash pull ENDS there: a chase west, past the
		// leash, the walk back to a held post.
		sim.self_test_place(walker, beside_tile.x - sight, beside_tile.y);
		sim.self_test_tick(now, tick_seconds);
		const game::tile_coord contact = guard.chase_contact;
		const bool took_beside = guard.state == npc::ai_state::chase && guard.target_id == walker_id &&
		                         guard.post == npc::post_stand::none && contact == beside_tile;
		check(took_beside, "posted: standing beside its held post it takes a hostile player in sight");
		sim.self_test_place(walker, post.x - field_half, post.y);
		for (int ticks = 0; ticks < settle_tick_limit && guard.target_id != 0; ++ticks)
		{
			sim.self_test_tick(now, tick_seconds);
		}
		const bool pulled = guard.leash_pulled && guard.target_id == 0 &&
		                    game::chebyshev_distance(guard.entity.tile_x(), guard.entity.tile_y(), contact.x, contact.y) ==
		                        stray_tiles;
		// The player stands outside its spawn leash: while it heads back, their blow is evaded.
		const bool evaded_on_the_way = sim.strike_evaded(guard, walker_id);
		const bool settled_again = settle();
		const bool pull_held_until_settled = guard.leash_pulled;
		sim.self_test_tick(now, tick_seconds); // the decision that finds it back
		check(pulled && field_half > chase && evaded_on_the_way && settled_again && pull_held_until_settled &&
		          from_post() == 1,
		      "posted: leash-pulled, it evades on the way back and stays pulled until it stands beside its held post");
		check(!guard.leash_pulled && may_acquire(guard) && !sim.strike_evaded(guard, walker_id),
		      "posted: beside its held post the leash pull is over - it may acquire, and evades nothing");
		const int hp_before = guard.current_hp;
		static_cast<void>(sim.apply_health_delta(guard, -struck_hp, struck_by(walker), nullptr, now));
		check(guard.current_hp == hp_before - struck_hp && guard.target_id == walker_id,
		      "posted: a blow from outside its spawn leash now lands, and it turns on the striker");

		// 4. BESIDE THE POST FOR ANY OTHER REASON (displaced at boot, left there by a fight): it settles where it
		// stands, without a step or a search. The post freed, it waits for its try, then takes the post.
		sim.self_test_place(walker, post.x + field_half, post.y);
		stand_guard(post.x - 1, post.y);
		const std::size_t searches_beside = searches();
		sim.self_test_tick(now, tick_seconds);
		const bool settled_in_place = guard.post == npc::post_stand::beside && guard.entity.tile_x() == post.x - 1 &&
		                              guard.entity.tile_y() == post.y && searches() == searches_beside;
		check(settled_in_place, "posted: already beside its held post, it settles there with no step and no search");
		sim.remove_npc(post_blocker_guid);
		const bool waited_for_the_try = stands_until_retry();
		sim.self_test_tick(now, tick_seconds);
		sim.self_test_tick(now, tick_seconds);
		sim.self_test_tick(now, tick_seconds);
		check(waited_for_the_try, "posted: its post freed between tries, it still waits for the try");
		check(guard.entity.tile_x() == post.x && guard.entity.tile_y() == post.y &&
		          guard.post == npc::post_stand::none && searches() == searches_beside + 1,
		      "posted: at its next try it finds the post free and takes it, on one path search");

		// 5. NO FREE TILE BESIDE THE POST EITHER: it walks as near as it can and stands there, which counts as
		// back; a tile beside the post freed, the next try moves it there; the post freed, the one after takes it.
		stand_guard(post.x - away_west, post.y);
		add_blocker(post_blocker_guid, post);
		for (int index = 0; index < static_cast<int>(game::direction_count); ++index)
		{
			const game::tile_delta step = game::direction_delta(static_cast<game::direction>(index));
			add_blocker(ring_blocker_guid + static_cast<std::uint32_t>(index), {post.x + step.dx, post.y + step.dy});
		}
		const bool settled_outside = settle();
		check(settled_outside && from_post() == 2 && leash_return_done(guard),
		      "posted: with every tile beside its held post taken it stands as near as it can walk, and that "
		      "counts as returned");
		const bool stood_outside = stands_until_retry();
		sim.self_test_tick(now, tick_seconds);
		sim.self_test_tick(now, tick_seconds);
		check(stood_outside && from_post() == 2 && guard.post == npc::post_stand::beside,
		      "posted: a try that finds the post and every tile beside it taken leaves it standing");
		sim.remove_npc(ring_blocker_guid + static_cast<std::uint32_t>(game::direction::west));
		const bool waited_outside = stands_until_retry();
		for (int ticks = 0; ticks < settle_tick_limit && from_post() != 1; ++ticks)
		{
			sim.self_test_tick(now, tick_seconds);
		}
		const bool moved_beside = settle() && from_post() == 1;
		check(waited_outside && moved_beside,
		      "posted: a tile beside its held post freed, its next try moves it there");
		sim.remove_npc(post_blocker_guid);
		const bool waited_beside = stands_until_retry();
		for (int ticks = 0; ticks < settle_tick_limit && guard.post != npc::post_stand::none; ++ticks)
		{
			sim.self_test_tick(now, tick_seconds);
		}
		check(waited_beside && from_post() == 0 && guard.post == npc::post_stand::none,
		      "posted: the post freed, its next try takes it");
		check(sim.tiles_match_scan(), "posted: the tile index followed every placement");
		return check.ok();
	}

	world_runtime::self_test_rig::self_test_rig(hb::shared::db::database& world, map_service& maps)
		: sky(sky_config{}),
		  writer(std::make_unique<scripted_persistence_backend>(
					 std::vector<scripted_persistence_backend::scripted_failure>{}),
	             persistence_settings{}),
		  reader(std::make_unique<scripted_persistence_backend>(
					 std::vector<scripted_persistence_backend::scripted_failure>{}),
	             persistence_settings{})
	{
		// The serving side as app.cpp builds it.
		loaded = items.load(world) && creatures.load(world) && spells.load(world) && dialogue.load(world) &&
		         shops.load(world) && spell_shops.load(world, spells);
		world_config config = build_world_config(nlohmann::json::object());
		config.max_players = 1;
		// HB-0770: every blow hits (a chance of 100 draws no roll), so a test that is not about the hit roll keeps its
		// rng sequence; the hit-roll tests lower it themselves.
		config.combat.physical.chance_min_pct = percent_dice_sides;
		config.combat.physical.chance_max_pct = percent_dice_sides;
		sim = std::make_unique<world_runtime>(world, maps, creatures, items, dialogue, shops, spells, spell_shops, sky,
		                                      writer, reader, config, std::uint16_t{0}, std::uint16_t{0},
		                                      std::string{});
		// HB-0898: whole items mint uiids, so a test that seeds nothing still mints them, far from any row id
		static_cast<void>(sim->m_item_ids.uiids.seed(item_id_sequences::self_test_uiid_offset));
		sim->m_self_test_units_settle_at_once = true; // HB-0845: no worker runs the settle barriers here
	}

	world_runtime::self_test_rig::~self_test_rig() = default;

	world_runtime::client_session& world_runtime::self_test_enter_player(std::uint32_t object_id,
	                                                                      std::int64_t character_id,
	                                                                      const map_identity& map, int x, int y)
	{
		m_clients.push_back(client_session{hb::shared::net::connection(hb::shared::net::tcp_socket{}), false, 0, 0,
		                                   std::string{}, hb::shared::game::player{}, 0.0});
		client_session& session = m_clients.back();
		session.entered = true;
		session.character_id = character_id;
		session.map_id = map.id;
		session.entity.set_id(object_id);
		session.entity.set_tile(static_cast<std::int16_t>(x), static_cast<std::int16_t>(y));
		session.accept_sequence = ++m_accept_sequence;
		sync_tile(session);
		return session;
	}

	void world_runtime::self_test_place(client_session& session, int x, int y)
	{
		session.entity.set_tile(static_cast<std::int16_t>(x), static_cast<std::int16_t>(y));
		sync_tile(session);
	}

	void world_runtime::self_test_place(npc& subject, int x, int y)
	{
		subject.entity.set_tile(static_cast<std::int16_t>(x), static_cast<std::int16_t>(y));
		sync_tile(subject);
	}

	void world_runtime::self_test_tick(double& now, double seconds)
	{
		now += seconds;
		advance_entities(seconds);
		tick_npcs(now);
		resolve_pending_swings(now); // HB-0637: swings land on the tick, as on the world loop's resolver poll
	}

	bool world_runtime::scan_tile_occupied(std::int64_t map_id, int x, int y, std::uint32_t exclude_id) const
	{
		for (const client_session& other : m_clients)
		{
			if (!other.entered || other.dead || other.entity.id() == exclude_id || other.map_id != map_id)
			{
				continue;
			}
			if (other.entity.tile_x() == x && other.entity.tile_y() == y)
			{
				return true;
			}
		}
		for (const std::uint32_t id : m_activity.roster_of(map_id))
		{
			const npc* other = find_npc(id);
			if (other == nullptr || other->dead || id == exclude_id)
			{
				continue;
			}
			if (other->entity.tile_x() == x && other->entity.tile_y() == y)
			{
				return true;
			}
		}
		return false;
	}

	world_runtime::client_session* world_runtime::scan_nearest_prey_player(const npc& subject, int radius,
	                                                                       const prey_terms& terms)
	{
		client_session* best = nullptr;
		int best_distance = radius + 1;
		for (client_session& client : m_clients)
		{
			if (!player_is_prey(subject, client, terms))
			{
				continue;
			}
			const int distance = hb::shared::game::chebyshev_distance(
				client.entity.tile_x(), client.entity.tile_y(), subject.entity.tile_x(), subject.entity.tile_y());
			if (distance <= radius && distance < best_distance)
			{
				best_distance = distance;
				best = &client;
			}
		}
		return best;
	}

	npc* world_runtime::scan_nearest_prey_creature(const npc& subject, int radius, const prey_terms& terms)
	{
		namespace game = hb::shared::game;
		npc* best = nullptr;
		int best_distance = radius + 1;
		for (const std::uint32_t id : m_activity.roster_of(subject.map_id))
		{
			npc* listed = find_npc(id);
			if (listed == nullptr || !creature_is_prey(subject, *listed, terms))
			{
				continue;
			}
			const int distance = game::chebyshev_distance(listed->entity.tile_x(), listed->entity.tile_y(),
			                                              subject.entity.tile_x(), subject.entity.tile_y());
			if (distance <= radius && distance < best_distance)
			{
				best_distance = distance;
				best = listed;
			}
		}
		return best;
	}

	bool world_runtime::scan_player_near(const npc& subject, int radius) const
	{
		return std::any_of(m_clients.begin(), m_clients.end(),
		                   [&subject, radius](const client_session& client)
		                   {
			                   return client.entered && !client.dead && client.map_id == subject.map_id &&
			                          hb::shared::game::chebyshev_distance(
										  client.entity.tile_x(), client.entity.tile_y(), subject.entity.tile_x(),
										  subject.entity.tile_y()) <= radius;
		                   });
	}

	bool world_runtime::tiles_match_scan() const
	{
		std::size_t expected = 0;
		for (const client_session& client : m_clients)
		{
			const bool present = client.entered && !client.dead;
			expected += present ? 1 : 0;
			const bool listed = m_tiles.holds(client.map_id, client.entity.tile_x(), client.entity.tile_y(),
			                                  client.entity.id());
			if (present != client.tile_slot.listed || (present && !listed))
			{
				log::error("tile index: player {} at ({},{}) on map {} is {} but {}", client.entity.id(),
				           client.entity.tile_x(), client.entity.tile_y(), client.map_id,
				           present ? "present" : "absent", listed ? "listed there" : "not listed there");
				return false;
			}
		}
		for (const npc& subject : m_npcs)
		{
			const bool present = !subject.dead;
			expected += present ? 1 : 0;
			const bool listed = m_tiles.holds(subject.map_id, subject.entity.tile_x(), subject.entity.tile_y(),
			                                  subject.entity.id());
			if (present != subject.tile_slot.listed || (present && !listed))
			{
				log::error("tile index: creature {} at ({},{}) on map {} is {} but {}", subject.entity.id(),
				           subject.entity.tile_x(), subject.entity.tile_y(), subject.map_id,
				           present ? "present" : "absent", listed ? "listed there" : "not listed there");
				return false;
			}
		}
		if (m_tiles.size() != expected)
		{
			log::error("tile index: {} listed, {} entered living player(s) and live creature(s)", m_tiles.size(),
			           expected);
			return false;
		}
		return true;
	}

	std::vector<std::uint32_t> world_runtime::scan_sleepers_near(const client_session& session) const
	{
		std::vector<std::uint32_t> ids;
		for (const std::uint32_t id : m_activity.roster_of(session.map_id))
		{
			const npc* subject = find_npc(id);
			if (subject == nullptr || subject->awake || subject->dead)
			{
				continue;
			}
			if (hb::shared::game::chebyshev_distance(session.entity.tile_x(), session.entity.tile_y(),
			                                         subject->entity.tile_x(), subject->entity.tile_y()) <=
			    m_npc_activation_radius_tiles)
			{
				ids.push_back(id);
			}
		}
		return ids;
	}

	bool world_runtime::sleepers_match_scan(std::size_t& compared, std::size_t& largest)
	{
		// Every creature is put to sleep for the comparison so crowds of sleepers fall in range, then restored.
		std::vector<bool> was_awake;
		for (npc& subject : m_npcs)
		{
			was_awake.push_back(subject.awake);
			subject.awake = false;
		}
		bool same = true;
		for (const client_session& client : m_clients)
		{
			if (client.entered && !client.dead)
			{
				const std::vector<std::uint32_t> indexed = sleepers_near(client);
				same = same && indexed == scan_sleepers_near(client);
				compared += indexed.empty() ? 0 : 1;
				largest = std::max(largest, indexed.size());
			}
		}
		for (std::size_t slot = 0; slot < m_npcs.size(); ++slot)
		{
			m_npcs[slot].awake = was_awake[slot];
		}
		return same;
	}

	bool world_runtime::lookups_match_scan(const npc& subject, double now)
	{
		namespace game = hb::shared::game;
		// What the AI asks: its prey inside its aggro radius, by its own terms, and a player inside the
		// activation radius; the wider radius is asked of the prey lookups too.
		const prey_terms terms = prey_terms_of(subject, present_owner_of(subject), now);
		bool same = nearest_prey_player(subject, subject.aggro_radius, terms) ==
		                scan_nearest_prey_player(subject, subject.aggro_radius, terms) &&
		            nearest_prey_player(subject, m_npc_activation_radius_tiles, terms) ==
		                scan_nearest_prey_player(subject, m_npc_activation_radius_tiles, terms) &&
		            nearest_prey_creature(subject, subject.aggro_radius, terms) ==
		                scan_nearest_prey_creature(subject, subject.aggro_radius, terms) &&
		            nearest_prey_creature(subject, m_npc_activation_radius_tiles, terms) ==
		                scan_nearest_prey_creature(subject, m_npc_activation_radius_tiles, terms) &&
		            m_tiles.any_within(subject.map_id, subject.entity.tile_x(), subject.entity.tile_y(),
		                               m_npc_activation_radius_tiles, tile_index::occupant_kind::player) ==
		                scan_player_near(subject, m_npc_activation_radius_tiles);
		// HB-0432: the one search over both kinds finds the nearer of the two scans' picks, a summon on the same
		// footing as a player; a distance tie may go to either.
		const client_session* scan_player = scan_nearest_prey_player(subject, subject.aggro_radius, terms);
		const npc* scan_creature = scan_nearest_prey_creature(subject, subject.aggro_radius, terms);
		const auto distance_to = [&subject](int x, int y)
		{ return game::chebyshev_distance(x, y, subject.entity.tile_x(), subject.entity.tile_y()); };
		constexpr int none_found = std::numeric_limits<int>::max();
		const int player_distance =
			scan_player != nullptr ? distance_to(scan_player->entity.tile_x(), scan_player->entity.tile_y()) : none_found;
		const int creature_distance = scan_creature != nullptr
		                                  ? distance_to(scan_creature->entity.tile_x(), scan_creature->entity.tile_y())
		                                  : none_found;
		const found_prey one = nearest_prey(subject, subject.aggro_radius, terms);
		const bool took_player = one.player != nullptr && one.player == scan_player;
		const bool took_creature = one.creature != nullptr && one.creature == scan_creature;
		if (player_distance == none_found && creature_distance == none_found)
		{
			same = same && one.player == nullptr && one.creature == nullptr;
		}
		else if (player_distance < creature_distance)
		{
			same = same && took_player;
		}
		else if (creature_distance < player_distance)
		{
			same = same && took_creature;
		}
		else
		{
			same = same && (took_player || took_creature);
		}
		// Its own tile and the eight around it, with and without itself excluded.
		for (int dy = -1; dy <= 1 && same; ++dy)
		{
			for (int dx = -1; dx <= 1 && same; ++dx)
			{
				const int x = subject.entity.tile_x() + dx;
				const int y = subject.entity.tile_y() + dy;
				same = tile_occupied(subject.map_id, x, y, subject.entity.id()) ==
				           scan_tile_occupied(subject.map_id, x, y, subject.entity.id()) &&
				       tile_occupied(subject.map_id, x, y, 0) == scan_tile_occupied(subject.map_id, x, y, 0);
			}
		}
		if (!same)
		{
			log::error("tile index: a lookup for creature {} at ({},{}) on map {} differs from the scan",
			           subject.entity.id(), subject.entity.tile_x(), subject.entity.tile_y(), subject.map_id);
		}
		return same;
	}

	bool world_runtime::self_test_creature_ai_bench(hb::shared::db::database& world, map_service& maps,
	                                                std::string_view bench_map)
	{
		namespace game = hb::shared::game;
		namespace units = hb::shared::units;
		hb::shared::util::self_test_checks check;

		constexpr std::uint64_t bench_seed = 0x0266;
		constexpr std::size_t player_count = 40;
		constexpr int players_per_spawn = 2;
		constexpr int player_search_radius = 6; // tiles around a spawn point a player is stood within
		constexpr std::uint32_t first_player_id = 1000;
		constexpr std::int64_t first_character_id = 1000;
		constexpr int tick_count = 300;
		constexpr double tick_seconds = 0.1; // 30 s of world time, inside the 60 s sleep grace
		constexpr int player_move_ticks = 20; // each player tries one step every 2 s, so chases must re-plan
		constexpr double never = 1.0e12;      // no creature strikes: the bench measures thinking, not combat
		constexpr std::uint64_t fnv_offset = 14695981039346656037ull;
		constexpr std::uint64_t fnv_prime = 1099511628211ull;

		self_test_rig rig(world, maps);
		world_runtime& sim = *rig.sim;
		const std::optional<std::int64_t> map_id = maps.id_of(bench_map);
		const game::map_data* map = map_id.has_value() ? maps.map_of(*map_id) : nullptr;
		check(rig.loaded && map_id.has_value() && map != nullptr, "creature ai bench: the catalogs and the bench map load");
		if (!rig.loaded || !map_id.has_value() || map == nullptr)
		{
			return check.ok();
		}
		const map_identity field{*map_id, std::string(bench_map)};
		sim.m_roll.seed(bench_seed);
		double now = 1000.0;

		// The map's whole population as a boot rolls it, every creature awake and none able to strike.
		for (const creature_spawn_def& spawn : rig.creatures.spawns())
		{
			if (spawn.map_id != field.id)
			{
				continue;
			}
			for (int rolled = 0; rolled < spawn.spawn_limit; ++rolled)
			{
				const creature_template* tmpl = rig.creatures.template_of(spawn.creature_id);
				const std::optional<game::tile_coord> tile = tmpl != nullptr ? sim.pick_spawn_tile(spawn, *map)
				                                                             : std::optional<game::tile_coord>{};
				if (!tile.has_value())
				{
					break;
				}
				sim.add_npc(sim.roll_creature(spawn, *tmpl, tile->x, tile->y), now).next_attack_time = never;
			}
		}
		for (npc& subject : sim.m_npcs)
		{
			sim.wake_creature(subject, now, scripts::wake_cause::struck);
		}
		// Players stood beside the aggressive spawns, so those creatures hunt.
		const auto is_free = [&sim, map, &field](int x, int y)
		{ return map->is_passable(x, y) && !sim.tile_occupied(field.id, x, y, 0); };
		sim.m_clients.reserve(player_count); // the sessions are held by reference below
		for (const creature_spawn_def& spawn : rig.creatures.spawns())
		{
			const creature_template* tmpl = rig.creatures.template_of(spawn.creature_id);
			if (spawn.map_id != field.id || tmpl == nullptr || !tmpl->is_aggressive)
			{
				continue;
			}
			for (int stood = 0; stood < players_per_spawn && sim.m_clients.size() < player_count; ++stood)
			{
				int x = 0;
				int y = 0;
				if (find_free_tile_near(spawn.point_x, spawn.point_y, player_search_radius, is_free, x, y))
				{
					const auto index = static_cast<std::uint32_t>(sim.m_clients.size());
					sim.self_test_enter_player(first_player_id + index, first_character_id + index, field, x, y);
				}
			}
		}
		check(!sim.m_npcs.empty() && !sim.m_clients.empty(),
		      "creature ai bench: the map's population is rolled and players stand beside its aggressive spawns");

		// The full scans are the slow thing the index replaced: every creature's lookups are compared this often.
		constexpr int lookup_check_ticks = 10;
		std::size_t chasing_peak = 0;
		double tick_total_seconds = 0.0;
		bool index_agrees = sim.tiles_match_scan();
		std::size_t sleepers_compared = 0;
		std::size_t sleepers_largest = 0;
		for (int tick = 0; tick < tick_count; ++tick)
		{
			now += tick_seconds;
			if (tick % player_move_ticks == 0)
			{
				// One step for each player, its direction turning with the round: a fixed, repeatable walk.
				const int round = tick / player_move_ticks;
				for (std::size_t index = 0; index < sim.m_clients.size(); ++index)
				{
					client_session& player = sim.m_clients[index];
					const game::tile_delta step = game::direction_delta(static_cast<game::direction>(
						(static_cast<int>(index) + round) % static_cast<int>(game::direction_count)));
					const int x = player.entity.tile_x() + step.dx;
					const int y = player.entity.tile_y() + step.dy;
					if (is_free(x, y))
					{
						sim.self_test_place(player, x, y);
					}
				}
			}
			sim.advance_entities(tick_seconds);
			const double started = monotonic_seconds();
			sim.tick_npcs(now);
			tick_total_seconds += monotonic_seconds() - started;
			const auto chasing = static_cast<std::size_t>(
				std::count_if(sim.m_npcs.begin(), sim.m_npcs.end(),
			                  [](const npc& subject) { return subject.state == npc::ai_state::chase; }));
			chasing_peak = std::max(chasing_peak, chasing);
			// The tile index against the scans it replaced: what it lists, and what each creature would be told.
			index_agrees = index_agrees && sim.tiles_match_scan();
			if (tick % lookup_check_ticks == 0)
			{
				index_agrees = index_agrees &&
				               std::all_of(sim.m_npcs.begin(), sim.m_npcs.end(),
				                           [&sim, now](const npc& subject)
				                           { return sim.lookups_match_scan(subject, now); });
				index_agrees = index_agrees && sim.sleepers_match_scan(sleepers_compared, sleepers_largest);
			}
		}
		check(index_agrees, "creature ai bench: on every tick the tile index lists what the full scans find, and on "
		                    "every tenth it answers every creature's lookups as they do, ties included");

		check(sleepers_compared != 0 && sleepers_largest >= 2,
		      "creature ai bench: the wake lookup was compared with the roster scan on non-empty sets, two or more at once");

		// Where everything ended, so two runs of one build can be told to agree.
		std::uint64_t ending = fnv_offset;
		const auto fold = [&ending](std::uint64_t value) { ending = (ending ^ value) * fnv_prime; };
		for (const npc& subject : sim.m_npcs)
		{
			fold(subject.entity.id());
			fold(static_cast<std::uint64_t>(subject.entity.tile_x()));
			fold(static_cast<std::uint64_t>(subject.entity.tile_y()));
			fold(static_cast<std::uint64_t>(subject.state));
			fold(subject.target_id);
		}
		const creature_ai_cost& cost = sim.m_report_ai;
		log::info("creature ai bench: '{}' {} creature(s), {} player(s), {} tick(s), peak {} chasing; target search "
		          "{} call(s) {:.3f} ms, path search {} call(s) {:.3f} ms (max {:.3f} ms; {} node(s) expanded, most {}, "
		          "{} at the node budget, {} toward an unreachable goal), occupancy {} call(s) {:.3f} ms; {} chase "
		          "give-up(s); tick_npcs total {:.3f} ms; ending {:016x}",
		          bench_map, sim.m_npcs.size(), sim.m_clients.size(), tick_count, chasing_peak, cost.search_calls,
		          cost.search_seconds * units::milliseconds_per_second, cost.path_calls,
		          cost.path_seconds * units::milliseconds_per_second,
		          cost.path_max_seconds * units::milliseconds_per_second, cost.path_nodes, cost.path_max_nodes,
		          cost.path_budget_hits, cost.path_unreachable, cost.occupancy_calls,
		          cost.occupancy_seconds * units::milliseconds_per_second, cost.chase_give_ups,
		          tick_total_seconds * units::milliseconds_per_second, ending);
		check(chasing_peak != 0 && cost.search_calls != 0 && cost.path_calls != 0 && cost.occupancy_calls != 0,
		      "creature ai bench: creatures hunted, searched, planned and stepped");
		return check.ok();
	}

	bool world_runtime::self_test_content_reload(hb::shared::db::database& world, map_service& maps)
	{
		using hb::shared::net::cache_resource;
		using hb::shared::net::cache_service;
		hb::shared::util::self_test_checks check;

		// Rows are edited and put back, so this runs only on a verify run's throwaway schema, never a kept one.
		if (!world.schema_name().starts_with(hb::shared::db::verify_prefix))
		{
			log::info("self-test skip: the content reload test edits hb_world rows, and '{}' is not a verify schema",
			          world.schema_name());
			return true;
		}

		constexpr std::int64_t damage_step = 7;
		constexpr std::int64_t second_damage_step = 3;
		constexpr std::int64_t mana_step = 5;
		constexpr std::int64_t attack_delay_step = 250;
		constexpr std::int64_t misplaced_defense = 5;
		constexpr std::int64_t unknown_beat_mode = 9;
		constexpr int sight_floor = 4; // combat.creature_min_sight_range_tiles as seeded

		// The serving side as app.cpp builds it: fingerprint first, then load.
		content_fingerprints fingerprints{};
		for (const content_group group : all_content_groups)
		{
			fingerprints[content_group_index(group)] = content_reload::fingerprint(world, group);
		}
		item_service items;
		creature_service creatures;
		spell_service spells;
		dialogue_service dialogue;
		shop_service shops;
		spell_shop_service spell_shops;
		const bool loaded = items.load(world) && creatures.load(world) && spells.load(world) &&
		                    dialogue.load(world) && shops.load(world) && spell_shops.load(world, spells);
		const std::array owned = {cache_resource::items, cache_resource::creatures, cache_resource::npc_dialogue,
		                          cache_resource::spells, cache_resource::status_effects};
		const std::array<std::string, 1> locales = {std::string(hb::shared::net::cache_default_locale)};
		cache_service cache;
		check(loaded && cache.load(world, owned, locales), "content reload: the serving catalogs and cache load");
		serving_content serving{items, creatures, spells, dialogue, shops, spell_shops, maps, fingerprints};

		// The rows the test edits, read as they stand: a weapon, a spell that costs mana, a creature and a shop.
		std::int64_t weapon_id = 0;
		std::int64_t weapon_damage_max = 0;
		const hb::shared::db::row_set item_rows = world.select_rows("items", {"id", "item_type", "damage_max"}, {});
		for (const hb::shared::db::row_set::row_view row : item_rows)
		{
			if (row.int64(1) == static_cast<std::int64_t>(hb::shared::game::item_type::weapon) && row.int64(2) > 0)
			{
				weapon_id = row.int64(0);
				weapon_damage_max = row.int64(2);
				break;
			}
		}
		std::int64_t spell_id = 0;
		std::int64_t spell_mana_cost = 0;
		for (const auto& [id, spell] : spells.definitions())
		{
			if (spell.mana_cost > 0 && (spell_id == 0 || id < spell_id))
			{
				spell_id = id;
				spell_mana_cost = spell.mana_cost;
			}
		}
		std::int64_t creature_id = 0;
		std::int64_t creature_attack_delay = 0;
		std::int64_t creature_hp_min = 0;
		std::int64_t creature_hp_max = 0;
		std::int64_t creature_chase_distance = 0;
		const hb::shared::db::row_set creature_rows =
			world.select_rows("creatures", {"id", "attack_delay_ms", "hp_min", "hp_max", "chase_distance"}, {});
		for (const hb::shared::db::row_set::row_view row : creature_rows)
		{
			if (row.int64(3) > 1)
			{
				creature_id = row.int64(0);
				creature_attack_delay = row.int64(1);
				creature_hp_min = row.int64(2);
				creature_hp_max = row.int64(3);
				creature_chase_distance = row.int64(4);
				break;
			}
		}
		std::int64_t shop_id = 0;
		std::int64_t shop_can_repair = 0;
		const hb::shared::db::row_set shop_rows = world.select_rows("shops", {"id", "can_repair"}, {});
		if (!shop_rows.empty())
		{
			shop_id = shop_rows[0].int64(0);
			shop_can_repair = shop_rows[0].int64(1);
		}
		std::int64_t outcome_id = 0;
		std::int64_t outcome_beat_mode = 0;
		const hb::shared::db::row_set outcome_rows = world.select_rows("spell_outcomes", {"id", "emits_beats"}, {});
		if (!outcome_rows.empty())
		{
			outcome_id = outcome_rows[0].int64(0);
			outcome_beat_mode = outcome_rows[0].int64(1);
		}
		check(weapon_id != 0 && spell_id != 0 && creature_id != 0 && shop_id != 0 && outcome_id != 0,
		      "content reload: the verify world holds a weapon, a mana spell, a creature, a shop and an outcome to edit");
		if (!check.ok())
		{
			return false;
		}

		// One check as the runtime runs it: the reader's two builds, then the tick's apply. Every swap and push is
		// recorded in order, and `at_push` reads the serving catalog at the moment a blob goes out.
		std::vector<std::string> events;
		std::function<void()> at_swap;
		std::function<bool()> at_push;
		bool every_push_saw_the_new_rows = true;
		sweep_hooks hooks;
		hooks.swapped = [&events, &at_swap](content_group group)
		{
			events.push_back(std::format("swap {}", content_group_name(group)));
			if (at_swap)
			{
				at_swap();
			}
		};
		hooks.push = [&events, &at_push, &every_push_saw_the_new_rows](
						 const hb::shared::net::cache_service::locale_updates& updates)
		{
			for (const auto& [locale, list] : updates)
			{
				for (const hb::shared::net::cache_update& update : list)
				{
					events.push_back(std::format("push {}", update.resource));
					if (at_push && !at_push())
					{
						every_push_saw_the_new_rows = false;
					}
				}
			}
		};
		const auto run_check = [&]()
		{
			events.clear();
			cache_service::rebuilt_set rebuilt = cache_service::rebuild_all(world, owned, locales);
			content_build built = content_reload::build(world, fingerprints);
			return content_reload::apply(std::move(built), std::move(rebuilt), serving, cache, hooks);
		};
		const auto event_at = [&events](std::string_view name)
		{ return std::find(events.begin(), events.end(), name) - events.begin(); };
		const auto absent = [&events, &event_at](std::string_view name)
		{ return event_at(name) == static_cast<std::ptrdiff_t>(events.size()); };
		const std::string push_items = std::format("push {}", static_cast<std::uint16_t>(cache_resource::items));
		const std::string push_spells = std::format("push {}", static_cast<std::uint16_t>(cache_resource::spells));
		const auto set_row = [&world](const std::string& table, std::int64_t id, hb::shared::db::fields values)
		{ return world.update(table, values, {{"id", id}}) == 1; };

		// 1. NOTHING CHANGED: nothing is loaded, swapped or pushed.
		const sweep_result idle = run_check();
		check(!idle.dropped && idle.reloaded == 0 && idle.refused == 0 && idle.pushed == 0 && events.empty(),
		      "content reload: an unchanged check swaps nothing and pushes nothing");

		// 2. AN ITEM'S DAMAGE: the catalog holds it before the items blob goes out.
		const std::int64_t new_damage_max = weapon_damage_max + damage_step;
		const bool item_edited = set_row("items", weapon_id, {{"damage_max", new_damage_max}});
		at_push = [&items, weapon_id, new_damage_max]()
		{
			const item_definition* def = items.definition_of(static_cast<int>(weapon_id));
			return def != nullptr && def->damage_max == new_damage_max;
		};
		const sweep_result item_sweep = run_check();
		check(item_edited && item_sweep.reloaded == 1 && item_sweep.pushed == 1 && events.size() == 2 &&
		          events[0] == "swap items" && events[1] == push_items && every_push_saw_the_new_rows,
		      "content reload: a changed item row reaches the item catalog, and only then is the items blob pushed");

		// 2b. HB-0840: the runtime's own vetting (sweep_hooks::vetted, the boot's affix checks) refuses a fresh
		// catalog as a load fault does; the row put back, the serving fingerprint matches and nothing reloads.
		constexpr std::int64_t vetted_damage_step = 2;
		const bool vetted_edited = set_row("items", weapon_id, {{"damage_max", new_damage_max + vetted_damage_step}});
		hooks.vetted = [](content_group group, const content_build&) -> std::string
		{ return group == content_group::items ? std::string("self-test vetting fault") : std::string(); };
		at_push = {};
		const sweep_result vetted_sweep = run_check();
		hooks.vetted = {};
		const item_definition* vetted_kept = items.definition_of(static_cast<int>(weapon_id));
		const bool vetted_refused =
			vetted_edited && vetted_sweep.refused == 1 && vetted_sweep.reloaded == 0 &&
			vetted_sweep.verdicts[content_group_index(content_group::items)] == reload_verdict::refused &&
			absent("swap items") && vetted_kept != nullptr && vetted_kept->damage_max == new_damage_max;
		const bool vetted_restored = set_row("items", weapon_id, {{"damage_max", new_damage_max}});
		const sweep_result vetted_settled = run_check();
		check(vetted_refused && vetted_restored && vetted_settled.reloaded == 0 && vetted_settled.refused == 0,
		      "content reload: a fresh item catalog the runtime's vetting faults is refused and the serving rows stay");

		// 3. A SPELL'S MANA COST: the same order, and the spell shops are re-listed against the new catalog.
		const std::int64_t new_mana_cost = spell_mana_cost + mana_step;
		const bool spell_edited = set_row("spells", spell_id, {{"mana_cost", new_mana_cost}});
		at_push = [&spells, spell_id, new_mana_cost]()
		{
			const spell_definition* def = spells.definition_of(static_cast<int>(spell_id));
			return def != nullptr && def->mana_cost == new_mana_cost;
		};
		const sweep_result spell_sweep = run_check();
		check(spell_edited && spell_sweep.reloaded == 2 && !absent("swap spells") && !absent("swap spell shops") &&
		          !absent(push_spells) && event_at("swap spells") < event_at(push_spells) &&
		          event_at("swap spell shops") < event_at(push_spells) && every_push_saw_the_new_rows,
		      "content reload: a changed spell row reaches the spell catalog before the spells blob is pushed");

		// 4. A CREATURE'S ATTACK DELAY AND HP RANGE: a live creature takes them in the swap itself.
		const creature_template* serving_template = creatures.template_of(static_cast<int>(creature_id));
		npc live;
		creature_spawn_def spawn;
		if (serving_template != nullptr)
		{
			init_npc_from_template(live, *serving_template, spawn, sight_floor);
		}
		live.max_hp = static_cast<int>(creature_hp_max);
		live.current_hp = static_cast<int>(creature_hp_max);
		const std::int64_t new_attack_delay = creature_attack_delay + attack_delay_step;
		const std::int64_t lowered_hp = std::max<std::int64_t>(1, creature_hp_max / 2);
		const bool creature_edited =
			set_row("creatures", creature_id,
			        {{"attack_delay_ms", new_attack_delay}, {"hp_min", lowered_hp}, {"hp_max", lowered_hp}});
		at_push = nullptr;
		at_swap = [&creatures, &live, creature_id]()
		{
			if (const creature_template* fresh = creatures.template_of(static_cast<int>(creature_id)))
			{
				static_cast<void>(refresh_creature(live, *fresh, sight_floor));
			}
		};
		const sweep_result creature_sweep = run_check();
		at_swap = nullptr;
		check(creature_edited && creature_sweep.reloaded == 1 && !absent("swap creatures") &&
		          live.attack_delay_ms == new_attack_delay && live.max_hp == lowered_hp &&
		          live.current_hp == lowered_hp,
		      "content reload: a changed creature row reaches the catalog and a live creature takes the new attack "
		      "delay with its HP clamped to the new maximum");

		// 4b. THE CHASE DISTANCE (HB-0271): -1 is no leash and is a valid row, one below it is a fault the reload
		// refuses (the serving template keeps -1), and the same row at a boot is clamped to the default and reported.
		constexpr std::int64_t no_leash_distance = creature_template::chase_unlimited;
		constexpr std::int64_t below_no_leash = no_leash_distance - 1;
		const bool unleashed_edited = set_row("creatures", creature_id, {{"chase_distance", no_leash_distance}});
		const sweep_result unleashed_sweep = run_check();
		const creature_template* unleashed_template = creatures.template_of(static_cast<int>(creature_id));
		check(unleashed_edited && unleashed_sweep.reloaded == 1 && unleashed_sweep.refused == 0 &&
		          unleashed_template != nullptr && unleashed_template->chase_distance == creature_template::chase_unlimited,
		      "content reload: a chase distance of -1 (no leash) is a valid row and reaches the creature catalog");
		const bool below_edited = set_row("creatures", creature_id, {{"chase_distance", below_no_leash}});
		const sweep_result below_sweep = run_check();
		const creature_template* kept_template = creatures.template_of(static_cast<int>(creature_id));
		check(below_edited && below_sweep.refused == 1 && below_sweep.reloaded == 0 && kept_template != nullptr &&
		          kept_template->chase_distance == creature_template::chase_unlimited,
		      "content reload: a chase distance below -1 is refused and the serving creature keeps its old leash");
		creature_service boot_creatures;
		const bool boot_loaded = boot_creatures.load(world);
		const creature_template* clamped_template = boot_creatures.template_of(static_cast<int>(creature_id));
		check(boot_loaded && clamped_template != nullptr &&
		          clamped_template->chase_distance == creature_template::default_chase_distance &&
		          !boot_creatures.report().faults().empty(),
		      "creature load: a chase distance below -1 is clamped to the default and reported as a fault");
		const bool distance_restored = set_row("creatures", creature_id, {{"chase_distance", creature_chase_distance}});
		const sweep_result distance_back = run_check();
		check(distance_restored && distance_back.reloaded == 1 && distance_back.refused == 0,
		      "content reload: the creature's own chase distance, put back, reloads cleanly");

		// 5. A SHOP: not a cache resource, reloaded on the same check, nothing to push.
		const std::int64_t new_can_repair = shop_can_repair != 0 ? 0 : 1;
		const bool shop_edited = set_row("shops", shop_id, {{"can_repair", new_can_repair}});
		const sweep_result shop_sweep = run_check();
		const shop_definition* shop = shops.shop_of(static_cast<int>(shop_id));
		check(shop_edited && shop_sweep.reloaded == 1 && shop_sweep.pushed == 0 && events.size() == 1 &&
		          events[0] == "swap shops" && shop != nullptr && shop->can_repair == (new_can_repair != 0),
		      "content reload: a changed shop row reaches the shop catalog on the same check, with nothing pushed");

		// 5b. A PRICE ONLY (HB-0530): every price lives in shop_item_costs, so a cost edit alone must reload the shops.
		const hb::shared::db::row_set cost_rows =
			world.select_rows("shop_item_costs", {"shop_item_id", "currency_item_id", "amount"}, {});
		check(!cost_rows.empty(), "content reload: the verify world holds a shop cost row to edit");
		if (!cost_rows.empty())
		{
			const std::int64_t cost_listing = cost_rows[0].int64(0);
			const std::int64_t cost_currency = cost_rows[0].int64(1);
			const std::int64_t cost_amount = cost_rows[0].int64(2);
			const hb::shared::db::where cost_key = {{"shop_item_id", cost_listing}, {"currency_item_id", cost_currency}};
			const auto set_cost = [&world, &cost_key](std::int64_t amount)
			{ return world.update("shop_item_costs", {{"amount", amount}}, cost_key) == 1; };
			const std::optional<std::uint64_t> shops_before = fingerprints[content_group_index(content_group::shops)];
			const bool cost_edited = set_cost(cost_amount + 1);
			const sweep_result cost_sweep = run_check();
			check(cost_edited && cost_sweep.reloaded == 1 && events.size() == 1 && events[0] == "swap shops" &&
			          fingerprints[content_group_index(content_group::shops)] != shops_before,
			      "content reload: a cost-only edit moves the shops fingerprint and reloads the shop catalog");
			const bool cost_restored = set_cost(cost_amount);
			const sweep_result cost_back = run_check();
			check(cost_restored && cost_back.reloaded == 1 && cost_back.refused == 0,
			      "content reload: the cost, put back, reloads cleanly");
		}

		// 6. A ROW THE CATALOG REFUSES (defense on a weapon), with a damage edit riding along: neither side moves.
		const std::int64_t refused_damage_max = new_damage_max + second_damage_step;
		const bool fault_edited =
			set_row("items", weapon_id, {{"damage_max", refused_damage_max}, {"defense", misplaced_defense}});
		const std::optional<std::uint64_t> items_fingerprint_before = fingerprints[content_group_index(content_group::items)];
		const sweep_result refused = run_check();
		const item_definition* kept = items.definition_of(static_cast<int>(weapon_id));
		check(fault_edited && refused.refused == 1 && refused.reloaded == 0 && refused.pushed == 0 &&
		          refused.withheld == 1 && events.empty() && kept != nullptr && kept->damage_max == new_damage_max &&
		          fingerprints[content_group_index(content_group::items)] == items_fingerprint_before,
		      "content reload: a refused reload swaps nothing, pushes nothing and keeps the old rows on both sides");
		const sweep_result refused_again = run_check();
		check(refused_again.refused == 1 && refused_again.pushed == 0 && events.empty(),
		      "content reload: the next check tries the refused catalog again, and refuses it again");

		// 7. THE FAULT FIXED: the held-back edit now reaches the server, then the clients.
		const bool fault_fixed = set_row("items", weapon_id, {{"defense", std::int64_t{0}}});
		at_push = [&items, weapon_id, refused_damage_max]()
		{
			const item_definition* def = items.definition_of(static_cast<int>(weapon_id));
			return def != nullptr && def->damage_max == refused_damage_max;
		};
		const sweep_result fixed = run_check();
		check(fault_fixed && fixed.reloaded == 1 && fixed.refused == 0 && fixed.pushed == 1 && events.size() == 2 &&
		          events[0] == "swap items" && events[1] == push_items && every_push_saw_the_new_rows,
		      "content reload: once the row is fixed the catalog reloads and the withheld blob is pushed after it");

		// 8. A REFUSED SPELL CATALOG keeps back both of its blobs, and the spell shops (whose own rows stand) wait
		// for it without a refusal of their own.
		const std::int64_t refused_mana_cost = new_mana_cost + mana_step;
		const bool spell_fault_edited = set_row("spells", spell_id, {{"mana_cost", refused_mana_cost}}) &&
		                                set_row("spell_outcomes", outcome_id, {{"emits_beats", unknown_beat_mode}});
		const sweep_result spell_refused = run_check();
		const spell_definition* kept_spell = spells.definition_of(static_cast<int>(spell_id));
		check(spell_fault_edited && spell_refused.refused == 1 && spell_refused.reloaded == 0 &&
		          spell_refused.pushed == 0 && spell_refused.withheld == 2 && events.empty() &&
		          spell_refused.verdicts[content_group_index(content_group::spell_shops)] == reload_verdict::unchanged &&
		          kept_spell != nullptr && kept_spell->mana_cost == new_mana_cost,
		      "content reload: a refused spell catalog keeps the old cost, withholds the spell and status blobs, and "
		      "leaves the spell shops alone");
		const bool spell_fault_fixed = set_row("spell_outcomes", outcome_id, {{"emits_beats", outcome_beat_mode}});
		at_push = [&spells, spell_id, refused_mana_cost]()
		{
			const spell_definition* def = spells.definition_of(static_cast<int>(spell_id));
			return def != nullptr && def->mana_cost == refused_mana_cost;
		};
		const sweep_result spell_fixed = run_check();
		check(spell_fault_fixed && spell_fixed.reloaded == 2 && spell_fixed.refused == 0 && !absent(push_spells) &&
		          event_at("swap spells") < event_at(push_spells) && every_push_saw_the_new_rows,
		      "content reload: once the outcome is fixed the spell catalog reloads, then the spells blob is pushed");

		// 9. THE OBJECT CATALOG (HB-0330, HB-0334): a footprint tile taken out and put back reaches the maps' blocking,
		// a use range edit reaches the catalog and the placement's stream radius, and a footprint that would block a
		// teleport source is refused with the old catalog kept. Every row is put back inside this section.
		{
			namespace game = hb::shared::game;
			constexpr int whole_map_radius = std::numeric_limits<int>::max();
			constexpr int near_offset_max = 8; // well inside the table's offset CHECK and the wire's i8
			const std::string swap_objects = std::format("swap {}", content_group_name(content_group::gameobjects));
			const auto footprint_row = [](std::int64_t type, int dx, int dy)
			{
				return hb::shared::db::fields{{"gameobject_id", type},
				                              {"dx", static_cast<std::int64_t>(dx)},
				                              {"dy", static_cast<std::int64_t>(dy)}};
			};

			// A placement whose type blocks a tile, a placed interactive type, and a placement beside a teleport.
			struct found_placement
			{
				std::int64_t map_id = no_map_id;
				map_object_instance object;
			};
			std::optional<found_placement> blocking;
			std::optional<found_placement> usable;
			std::optional<found_placement> beside_teleport;
			game::footprint_offset over_teleport{};
			for (const map_identity& identity : maps.loaded_maps())
			{
				std::vector<map_object_instance> placed;
				maps.objects_in_interest(identity.id, 0, 0, whole_map_radius, placed);
				std::vector<map_teleport> teleports;
				maps.teleports_in_interest(identity.id, 0, 0, whole_map_radius, teleports);
				for (const map_object_instance& candidate : placed)
				{
					const gameobject_definition* type = maps.gameobject_of(candidate.gameobject_id);
					if (type == nullptr)
					{
						continue;
					}
					if (!blocking.has_value() && !type->footprint.empty())
					{
						blocking = found_placement{identity.id, candidate};
					}
					if (!usable.has_value() && type->interactive() &&
					    type->use_rule->use_range < game::gameobject_use_range_max)
					{
						usable = found_placement{identity.id, candidate};
					}
					for (const map_teleport& teleport : teleports)
					{
						const int dx = teleport.x - candidate.x;
						const int dy = teleport.y - candidate.y;
						if (!beside_teleport.has_value() && std::abs(dx) <= near_offset_max &&
						    std::abs(dy) <= near_offset_max)
						{
							beside_teleport = found_placement{identity.id, candidate};
							over_teleport = {.dx = static_cast<std::int8_t>(dx), .dy = static_cast<std::int8_t>(dy)};
						}
					}
				}
			}
			if (!blocking.has_value() || !usable.has_value())
			{
				log::warning("content reload self-test: the verify world lacks a blocking or a usable placement (world "
				             "data 0009/0010 not applied?) - object footprint and use range cases SKIPPED");
			}
			else
			{
				// 9a. A FOOTPRINT TILE OUT, then back: the placement's tile count follows each swap.
				const std::int64_t blocking_type = blocking->object.gameobject_id;
				const game::footprint_offset taken = maps.gameobject_of(blocking_type)->footprint.front();
				const game::map_data* blocking_map = maps.map_of(blocking->map_id);
				const int tile_x = blocking->object.x + taken.dx;
				const int tile_y = blocking->object.y + taken.dy;
				const int count_before = game::object_block_count(*blocking_map, tile_x, tile_y);
				const bool tile_removed =
					world.remove("gameobject_footprints", footprint_row(blocking_type, taken.dx, taken.dy)) == 1;
				const sweep_result tile_out = run_check();
				const int count_out = game::object_block_count(*blocking_map, tile_x, tile_y);
				// read now: the next swap replaces the catalog this definition lives in
				const gameobject_definition* narrowed = maps.gameobject_of(blocking_type);
				const bool tile_left_catalog =
					narrowed != nullptr && std::ranges::find(narrowed->footprint, taken) == narrowed->footprint.end();
				const bool tile_restored =
					world.insert("gameobject_footprints", footprint_row(blocking_type, taken.dx, taken.dy)) >= 0;
				const sweep_result tile_back = run_check();
				check(tile_removed && tile_out.reloaded == 1 && tile_out.refused == 0 && !absent(swap_objects) &&
				          tile_left_catalog && count_out < count_before && tile_restored && tile_back.reloaded == 1 &&
				          game::object_block_count(*blocking_map, tile_x, tile_y) == count_before,
				      "content reload: a footprint tile taken out and put back reaches the maps' blocking each time");

				// 9b. A USE RANGE: the catalog and the placement's stream radius follow it.
				const std::int64_t usable_type = usable->object.gameobject_id;
				const int range_before = maps.gameobject_of(usable_type)->use_rule->use_range;
				const auto set_range = [&world, usable_type](int range)
				{
					return world.update("gameobject_use_rules", {{"use_range", static_cast<std::int64_t>(range)}},
					                    {{"gameobject_id", usable_type}}) == 1;
				};
				const bool range_widened = set_range(range_before + 1);
				const sweep_result range_sweep = run_check();
				// read now: the next swap replaces the catalog this definition lives in
				const gameobject_definition* widened = maps.gameobject_of(usable_type);
				const map_object_instance* restreamed =
					maps.object_on(usable->map_id, usable->object.object_id);
				const bool range_reached = widened != nullptr && widened->use_rule->use_range == range_before + 1 &&
				                           restreamed != nullptr &&
				                           restreamed->stream_radius_tiles ==
				                               game::gameobject_stream_radius_tiles(widened->category, range_before + 1);
				const bool range_put_back = set_range(range_before);
				const sweep_result range_back = run_check();
				check(range_widened && range_sweep.reloaded == 1 && range_reached && range_put_back &&
				          range_back.reloaded == 1 && maps.gameobject_of(usable_type)->use_rule->use_range == range_before,
				      "content reload: a use range edit reaches the catalog and the placement's stream radius");
			}
			if (!beside_teleport.has_value())
			{
				log::warning("content reload self-test: no placement stands within {} of a teleport - the refusal case "
				             "SKIPPED",
				             near_offset_max);
			}
			else
			{
				// 9c. A FOOTPRINT OVER A TELEPORT SOURCE is refused whole; taking it back out leaves nothing to do.
				const std::int64_t teleport_type = beside_teleport->object.gameobject_id;
				const game::map_data* teleport_map = maps.map_of(beside_teleport->map_id);
				const int teleport_x = beside_teleport->object.x + over_teleport.dx;
				const int teleport_y = beside_teleport->object.y + over_teleport.dy;
				const std::vector<game::footprint_offset> kept_footprint =
					maps.gameobject_of(teleport_type)->footprint;
				const bool already_listed =
					std::ranges::find(kept_footprint, over_teleport) != kept_footprint.end();
				const bool over_inserted =
					!already_listed &&
					world.insert("gameobject_footprints",
					             footprint_row(teleport_type, over_teleport.dx, over_teleport.dy)) >= 0;
				log::info("content reload self-test: the game objects refusal logged next is expected");
				const sweep_result over_sweep = run_check();
				const bool over_removed =
					world.remove("gameobject_footprints",
					             footprint_row(teleport_type, over_teleport.dx, over_teleport.dy)) == 1;
				const sweep_result over_back = run_check();
				check(over_inserted && over_sweep.refused == 1 &&
				          over_sweep.verdicts[content_group_index(content_group::gameobjects)] ==
				              reload_verdict::refused &&
				          maps.gameobject_of(teleport_type)->footprint == kept_footprint &&
				          !teleport_map->is_object_blocked(teleport_x, teleport_y) && over_removed &&
				          over_back.verdicts[content_group_index(content_group::gameobjects)] ==
				              reload_verdict::unchanged,
				      "content reload: a footprint over a teleport source is refused and the old catalog kept");
			}
		}

		// 10. HB-0840: the /reload hook's affix vetting (affix_reload_fault). A spell catalog that drops the status a
		// poison affix names is refused; fresh items are judged against fresh spells only when those pass their checks.
		const affix_definition* named_poison = nullptr;
		const effect_definition* named_poison_effect = nullptr;
		std::vector<hb::shared::net::appearance_color_cache_row> affix_palette;
		for (const auto& entry : items.affixes())
		{
			const affix_definition& affix = entry.second;
			if (affix.color_id != 0)
			{
				affix_palette.push_back({.usage = static_cast<std::uint8_t>(hb::shared::game::appearance_usage::item),
				                         .id = static_cast<std::uint16_t>(affix.color_id)});
			}
			// F.9 / G.8: the status is on one of the affix's own effect rows
			for (const int effect_id : affix.effect_ids)
			{
				const effect_definition* acts = items.effect_of(effect_id);
				if (acts != nullptr && acts->status_effect_id != 0 && named_poison == nullptr)
				{
					named_poison = &affix;
					named_poison_effect = acts;
				}
			}
		}
		const effect_definition* poison_effect = named_poison_effect;
		check(poison_effect != nullptr && spells.status_of(poison_effect->status_effect_id) != nullptr,
		      "content reload: the verify world seeds a poison affix whose status serves");
		if (poison_effect != nullptr)
		{
			const int named_status = poison_effect->status_effect_id;
			const std::size_t spells_at = content_group_index(content_group::spells);
			const std::size_t items_at = content_group_index(content_group::items);
			content_build dropped;
			dropped.trusted = true;
			dropped.groups[spells_at].changed = true;
			dropped.spells.emplace(); // no status at all
			const std::string dropped_fault = affix_reload_fault(content_group::spells, dropped, serving, affix_palette);
			hooks.vetted = [&serving, &affix_palette](content_group group, const content_build& fresh)
			{ return affix_reload_fault(group, fresh, serving, affix_palette); };
			log::info("content reload self-test: the spells refusal logged next is expected");
			const sweep_result dropped_sweep = content_reload::apply(std::move(dropped),
			                                                         cache_service::rebuilt_set{.trusted = true},
			                                                         serving, cache, hooks);
			hooks.vetted = {};
			check(dropped_fault.find("status_effect_id") != std::string::npos && dropped_sweep.refused == 1 &&
			          dropped_sweep.reloaded == 0 && dropped_sweep.verdicts[spells_at] == reload_verdict::refused &&
			          spells.status_of(named_status) != nullptr,
			      "content reload: a spell catalog dropping the status a poison affix names is refused, the status kept");

			content_build both;
			both.trusted = true;
			both.groups[items_at].changed = true;
			both.groups[spells_at].changed = true;
			both.items.emplace();
			both.items->self_test_define_effect(*poison_effect);
			both.items->self_test_define_affix(*named_poison);
			both.spells.emplace();
			const std::string against_fresh = affix_reload_fault(content_group::items, both, serving, affix_palette);
			both.groups[spells_at].failure = "self-test: the spell catalog failed to load";
			const std::string against_serving = affix_reload_fault(content_group::items, both, serving, affix_palette);
			check(against_fresh.find("status_effect_id") != std::string::npos && against_serving.empty(),
			      "content reload: fresh items are vetted against the fresh spells when those serve, else the serving ones");
		}

		// The verify schema is left as it was found.
		at_push = nullptr;
		const bool restored =
			set_row("items", weapon_id, {{"damage_max", weapon_damage_max}}) &&
			set_row("spells", spell_id, {{"mana_cost", spell_mana_cost}}) &&
			set_row("creatures", creature_id,
			        {{"attack_delay_ms", creature_attack_delay}, {"hp_min", creature_hp_min}, {"hp_max", creature_hp_max}}) &&
			set_row("shops", shop_id, {{"can_repair", shop_can_repair}});
		const sweep_result back = run_check();
		const item_definition* restored_item = items.definition_of(static_cast<int>(weapon_id));
		check(restored && back.refused == 0 && restored_item != nullptr &&
		          restored_item->damage_max == weapon_damage_max,
		      "content reload: the edited rows are put back, and the catalogs follow them back");
		return check.ok();
	}

	bool world_runtime::self_test_config_apply(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 4;
		constexpr std::uint32_t player_id = 31;
		constexpr std::int64_t player_character = 71;
		constexpr std::uint32_t creature_guid = creature_guid_base + 1;
		constexpr double now = 1000.0;
		constexpr int flat_damage = 10;
		constexpr double tripled = 3.0;
		constexpr int wide_view_percent = 200;
		constexpr double short_grace_seconds = 4.0;
		constexpr double half = 0.5;
		constexpr std::size_t fewer_players = 7;
		constexpr double slow_clock_push_seconds = 9.0;
		constexpr double other_day_cycle_seconds = 10.0;
		constexpr int wounded_hp = 1;

		self_test_rig rig(world, maps);
		world_runtime& sim = *rig.sim;
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		check(rig.loaded && found_field.has_value(), "config apply: the catalogs load and a map has clear ground to test on");
		if (!rig.loaded || !found_field.has_value())
		{
			return check.ok();
		}
		const game::tile_coord centre = found_field->centre;
		npc striker = self_test_creature(creature_guid, found_field->identity.id, centre.x, centre.y);
		striker.damage_min = flat_damage;
		striker.damage_max = flat_damage;
		sim.m_clients.reserve(1); // the session is held by reference below
		client_session& player = sim.self_test_enter_player(player_id, player_character, found_field->identity,
		                                                    centre.x + 1, centre.y);

		// BEFORE: the seeded behaviour of each new key.
		const world_config seeded = build_world_config(nlohmann::json::object());
		const sky_service::phase_durations phases_before = rig.sky.wire_phase_durations();
		sim.begin_arrival_grace(player, now);
		const bool seeded_grace = player.arrival_grace_until == now + seeded.players.arrival_grace_seconds;
		player.stats.level = 1;
		sim.recompute_max_pools(player);
		player.current_hp = wounded_hp;
		sim.grant_experience(player, sim.m_levels.bracket(1), experience_source::other);
		check(sim.roll_creature_damage(striker) == flat_damage && seeded_grace &&
		          sim.m_npc_activation_radius_tiles == npc_activation_radius_tiles && player.stats.level == 2 &&
		          player.current_hp == player.max_hp,
		      "config apply: as seeded a creature deals its roll, the grace is 10 s, the radius 30 tiles, and a level-up heals");

		// THE GROWTH TERM (HB-0778): 0 is the plain power curve, and a positive growth lifts a level by e^(growth x level).
		{
			constexpr int probe_level = 100;
			constexpr double probe_growth = 0.02;
			leveling_config plain;
			plain.growth = 0.0;
			leveling_config grown = plain;
			grown.growth = probe_growth;
			level_table plain_table;
			level_table grown_table;
			plain_table.build(plain);
			grown_table.build(grown);
			const double power_need = plain.base * std::pow(static_cast<double>(probe_level), plain.exponent) *
			                          plain.curve_factor;
			const double expected_grown = power_need * std::exp(probe_growth * static_cast<double>(probe_level));
			check(plain_table.bracket(probe_level) == static_cast<std::uint64_t>(std::llround(power_need)) &&
			          grown_table.bracket(probe_level) == static_cast<std::uint64_t>(std::llround(expected_grown)),
			      "leveling: growth 0 is base x L^exponent, and a positive growth multiplies a level's need by e^(growth x L)");
		}

		// THE SWAP: one call, and the next read of every key sees the new value.
		world_config tuned = seeded;
		tuned.creatures.damage_factor = tripled;
		tuned.creatures.activation_view_percent = wide_view_percent;
		tuned.players.arrival_grace_seconds = short_grace_seconds;
		tuned.chat.rate_burst = 1;
		tuned.combat.revive_hp_fraction = half;
		tuned.leveling.level_up_full_heal = false;
		tuned.max_players = fewer_players;
		tuned.sky.clock_push_seconds = slow_clock_push_seconds;
		tuned.sky.day_cycle_seconds = other_day_cycle_seconds;
		sim.apply_config(tuned);
		check(sim.m_combat == tuned.combat && sim.m_leveling == tuned.leveling && sim.m_ground == tuned.ground &&
		          sim.m_creature_tuning == tuned.creatures && sim.m_player_tuning == tuned.players &&
		          sim.m_chat_tuning == tuned.chat && sim.m_max_players == fewer_players,
		      "config apply: every tunable block is swapped in one call");
		check(sim.roll_creature_damage(striker) == flat_damage * static_cast<int>(tripled),
		      "config apply: creatures.damage_factor 3.0 triples the next swing's roll");
		check(sim.m_npc_activation_radius_tiles == activation_radius_tiles(wide_view_percent) &&
		          sim.m_npc_activation_radius_tiles == 2 * aoi_radius_tiles,
		      "config apply: creatures.activation_view_percent 200 wakes creatures at twice the view range");
		sim.begin_arrival_grace(player, now);
		check(player.arrival_grace_until == now + short_grace_seconds,
		      "config apply: players.arrival_grace_seconds is what the next arrival gets");
		const bool first_line = sim.take_chat_token(player, now);
		const bool second_line = sim.take_chat_token(player, now);
		check(first_line && !second_line, "config apply: chat.rate_burst 1 lets one line through, then limits");
		player.current_hp = wounded_hp;
		sim.grant_experience(player, sim.m_levels.bracket(2), experience_source::other);
		check(player.stats.level == 3 && player.current_hp == wounded_hp,
		      "config apply: with experience.level_up_full_heal off a level-up leaves the pools as they were");
		check(revive_hp_of(player.max_hp, sim.m_combat.revive_hp_fraction) ==
		          std::max(1, static_cast<int>(std::floor(player.max_hp * half))),
		      "config apply: combat.death.revive_hp_fraction 0.5 revives at half hp");
		const sky_service::phase_durations phases_after = rig.sky.wire_phase_durations();
		check(rig.sky.clock_push_seconds() == slow_clock_push_seconds &&
		          phases_after.day_seconds != phases_before.day_seconds &&
		          phases_after.day_seconds + phases_after.night_seconds == static_cast<int>(other_day_cycle_seconds),
		      "config apply: the sky takes every key, the day length derived again (HB-0311)");

		// HB-0780 / 0782 / 0786 / 0779 / 0781 on the seeded values: the experience bonus, level gold, the heal's last
		// level, the bow's shots per wear and the map level cap.
		sim.apply_config(seeded);
		player.entity.set_faction(game::faction::aresden); // a traveler stops at its level cap
		{
			namespace net = hb::shared::net;
			constexpr int award_experience = 100;
			constexpr std::int64_t outside_map_id = -7; // a map id no row holds: the player "stands" outside the cap's map
			constexpr int barracks_cap = 29;
			constexpr int bow_shots = 3;
			const leveling_config& rules = seeded.leveling;

			// HB-0780: a modifier multiplies the kill award; a plain creature pays the template's.
			creature_template tier;
			tier.experience_min = award_experience;
			tier.experience_max = award_experience;
			npc plain = self_test_creature(creature_guid + 1, found_field->identity.id, centre.x, centre.y);
			npc modified = self_test_creature(creature_guid + 2, found_field->identity.id, centre.x, centre.y);
			modified.modifier = scripts::entity_modifier_id::berserk;
			check(sim.creature_experience_award(plain, tier) == static_cast<std::uint64_t>(award_experience) &&
			          sim.creature_experience_award(modified, tier) ==
			              static_cast<std::uint64_t>(std::llround(award_experience * rules.modifier_bonus)),
			      "experience: a creature that rolled an entity modifier pays experience.modifier_bonus times the award");

			// HB-0782 / 0786: the level gold and the full heal both stop after their last level.
			const auto level_from = [&sim, &player](int from_level, int levels)
			{
				player.stats.level = from_level;
				player.experience = 0;
				sim.recompute_max_pools(player);
				player.current_hp = wounded_hp;
				std::uint64_t need = 0;
				for (int step = 0; step < levels; ++step)
				{
					need += sim.m_levels.bracket(from_level + step);
				}
				sim.grant_experience(player, need, experience_source::other);
			};
			std::int64_t purse = sim.player_gold(player);
			const int heal_last = rules.level_up_full_heal_last_level;
			level_from(heal_last - 1, 1);
			check(player.stats.level == heal_last &&
			          sim.player_gold(player) - purse == sim.level_gold_for(heal_last - 1, heal_last) &&
			          player.current_hp == player.max_hp,
			      "leveling: the last level in the heal range refills the pools (and pays its gold)");
			purse = sim.player_gold(player);
			level_from(heal_last, 1);
			check(player.stats.level == heal_last + 1 &&
			          sim.player_gold(player) - purse == sim.level_gold_for(heal_last, heal_last + 1) &&
			          player.current_hp == wounded_hp,
			      "leveling: the level past the heal range heals nothing");
			purse = sim.player_gold(player);
			level_from(heal_last - 1, 3);
			check(player.stats.level == heal_last + 2 &&
			          sim.player_gold(player) - purse == sim.level_gold_for(heal_last - 1, heal_last + 2) &&
			          player.current_hp == player.max_hp,
			      "leveling: a wounded jump over the last level pays only the levels in range and heals (it gained level 20)");
			purse = sim.player_gold(player);
			level_from(1, 2);
			check(player.stats.level == 3 && sim.player_gold(player) - purse == 2 * rules.level_gold,
			      "leveling: a jump of two levels from the start pays level_gold for each");

			// HB-0782: citizenship lifts a banked traveler through settle_level, and that level pays its gold too.
			player.entity.set_faction(game::faction::traveler);
			player.stats.level = game::traveler_level_cap;
			player.experience = sim.m_levels.bracket(game::traveler_level_cap);
			sim.recompute_max_pools(player);
			purse = sim.player_gold(player);
			player.entity.set_faction(game::faction::aresden);
			const bool settled = sim.settle_level(player);
			check(settled && player.stats.level == rules.level_gold_last_level &&
			          sim.player_gold(player) - purse == rules.level_gold,
			      "leveling: the citizenship path (settle_level) pays the level 20 gold exactly once");

			// The action notices the player was sent since a queue mark, in order.
			const auto notices_since = [&player](std::size_t mark)
			{
				std::vector<net::action_notice> found;
				for (const net::message& sent : self_test_queued_messages(player, mark))
				{
					if (const std::optional<net::action_notice> read = net::action_notice::deserialize(sent))
					{
						found.push_back(*read);
					}
				}
				return found;
			};
			const auto count_code = [](const std::vector<net::action_notice>& notices, net::notice_code code)
			{
				return std::ranges::count_if(notices, [code](const net::action_notice& notice)
				                             { return notice.code == static_cast<std::uint16_t>(code); });
			};

			// HB-0788: a level that pays into the purse sends level_gold_paid once, with the amount.
			std::size_t mark = player.conn.queued_bytes().size();
			level_from(1, 1);
			std::vector<net::action_notice> paid_notices = notices_since(mark);
			const auto notice_of = [](const std::vector<net::action_notice>& notices, net::notice_code code)
			{
				const auto found = std::ranges::find_if(notices, [code](const net::action_notice& notice)
				                                        { return notice.code == static_cast<std::uint16_t>(code); });
				return found != notices.end() ? std::optional<net::action_notice>(*found) : std::nullopt;
			};
			const std::optional<net::action_notice> paid_notice = notice_of(paid_notices, net::notice_code::level_gold_paid);
			check(count_code(paid_notices, net::notice_code::level_gold_paid) == 1 &&
			          count_code(paid_notices, net::notice_code::level_gold_mailed) == 0 && paid_notice.has_value() &&
			          paid_notice->required_value == rules.level_gold,
			      "level gold: a level paid into the purse sends level_gold_paid (70) once, carrying the gold");

			// HB-0788: a purse that cannot take the gold gets it by system mail (never the ground) and level_gold_mailed.
			const int gold_item = sim.m_items.gold_item_id();
			for (hb::shared::net::inventory_item& stack : player.inventory)
			{
				if (static_cast<int>(stack.item_id) == gold_item)
				{
					stack.quantity = static_cast<std::uint32_t>(unlimited_stack_cap - 1);
				}
			}
			const std::size_t ground_before = sim.m_ground_items.size();
			const std::int64_t full_purse = sim.player_gold(player);
			const auto level_gold_letters = [&player, &rules]()
			{
				// A letter lands in mail_arrivals until the inbox has loaded, so both lists count.
				const auto is_level_gold = [&rules](const mail_letter_record& letter)
				{
					return letter.sender_kind == net::mail_sender_kind::system && letter.gold == rules.level_gold;
				};
				return std::ranges::count_if(player.mail, is_level_gold) +
				       std::ranges::count_if(player.mail_arrivals, is_level_gold);
			};
			const auto letters_before = level_gold_letters();
			constexpr std::int64_t letter_id_floor = 70000; // a rig starts unseeded, and id 0 reads as "no letter"
			check(sim.m_mail_letter_ids.seed(letter_id_floor), "level gold: the letter id sequence is seeded");
			const std::size_t batches_before = sim.m_mail_system_batches.size();
			const std::size_t gold_units_before = [&rig]()
			{
				std::size_t found = 0;
				for (const write_unit& queued : rig.writer.self_test_outgoing_units())
				{
					found += queued.label == unit_level_gold ? 1 : 0;
				}
				return found;
			}();
			mark = player.conn.queued_bytes().size();
			level_from(1, 1);
			const std::vector<net::action_notice> mailed_notices = notices_since(mark);
			const std::optional<net::action_notice> mailed_notice =
				notice_of(mailed_notices, net::notice_code::level_gold_mailed);
			check(sim.m_ground_items.size() == ground_before && sim.player_gold(player) == full_purse &&
			          level_gold_letters() == letters_before + 1 &&
			          count_code(mailed_notices, net::notice_code::level_gold_mailed) == 1 &&
			          count_code(mailed_notices, net::notice_code::level_gold_paid) == 0 && mailed_notice.has_value() &&
			          mailed_notice->required_value == rules.level_gold,
			      "level gold: gold that does not fit the purse goes by system mail with level_gold_mailed (71), and "
			      "nothing lies on the ground");

			// HB-0788: the fix itself - ONE unit holds the character row and the letter insert, and its refusal takes
			// the letter back out of memory and settles the batch as refused.
			std::vector<write_unit> gold_units;
			for (write_unit& queued : rig.writer.self_test_outgoing_units())
			{
				if (queued.label == unit_level_gold)
				{
					gold_units.push_back(std::move(queued));
				}
			}
			const auto has_op = [](const write_unit& held, write_kind kind, std::string_view table)
			{
				return std::ranges::any_of(held.ops, [kind, table](const write_op& op)
				                           { return op.kind == kind && op.table == table; });
			};
			check(gold_units.size() == gold_units_before + 1 && gold_units.back().atomic &&
			          has_op(gold_units.back(), write_kind::update, characters_table) &&
			          has_op(gold_units.back(), write_kind::insert, mail_letters_table) &&
			          sim.m_mail_system_batches.size() == batches_before + 1,
			      "level gold: ONE atomic unit holds the character row update and the mail letter insert");
			if (!gold_units.empty() && gold_units.back().on_refused)
			{
				gold_units.back().on_refused();
			}
			check(level_gold_letters() == letters_before && sim.m_mail_system_batches.size() == batches_before,
			      "level gold: a refused unit takes the letter out of memory and settles its batch as refused");

			// HB-0789: experience_gained is what the grant banked, a level-up included, and 0 on a send that is no gain.
			const auto experience_sent = [&player](std::size_t from)
			{
				std::optional<net::entity_experience> last;
				for (const net::message& sent : self_test_queued_messages(player, from))
				{
					if (const std::optional<net::entity_experience> read = net::entity_experience::deserialize(sent))
					{
						last = read;
					}
				}
				return last;
			};
			constexpr std::uint64_t small_gain = 5;
			constexpr std::uint64_t level_up_extra = 3;
			player.stats.level = 1;
			player.experience = 0;
			mark = player.conn.queued_bytes().size();
			sim.grant_experience(player, small_gain, experience_source::other);
			const std::optional<net::entity_experience> small_sent = experience_sent(mark);
			const std::uint64_t first_need = sim.m_levels.bracket(1);
			mark = player.conn.queued_bytes().size();
			sim.grant_experience(player, first_need + level_up_extra, experience_source::other);
			const std::optional<net::entity_experience> level_up_sent = experience_sent(mark);
			mark = player.conn.queued_bytes().size();
			sim.send_experience(player);
			const std::optional<net::entity_experience> plain_sent = experience_sent(mark);
			check(small_sent.has_value() && small_sent->experience_gained == small_gain && level_up_sent.has_value() &&
			          level_up_sent->experience_gained == first_need + level_up_extra && plain_sent.has_value() &&
			          plain_sent->experience_gained == 0,
			      "experience: entity_experience carries the grant (a level-up too), and 0 on a send that is not a gain");

			// HB-0789 wire: the appended field round-trips, and an older server's shorter message reads as 0.
			net::entity_experience wired;
			constexpr std::uint16_t wire_probe_level = 7; // any level that is not the default of 1
			wired.level = wire_probe_level;
			wired.experience_gained = small_gain;
			net::message wired_message = wired.serialize();
			const std::optional<net::entity_experience> wired_read = net::entity_experience::deserialize(wired_message);
			wired_message.payload.resize(wired_message.payload.size() - sizeof(std::uint32_t));
			const std::optional<net::entity_experience> old_read = net::entity_experience::deserialize(wired_message);
			check(wired_read.has_value() && wired_read->experience_gained == small_gain && wired_read->level == wire_probe_level &&
			          old_read.has_value() && old_read->experience_gained == 0 && old_read->level == wire_probe_level,
			      "experience: experience_gained round-trips on the wire, and a message without it reads as 0");

			// HB-0790: a traveler at its cap gets traveler_level_cap when the bank fills, then is throttled, then again.
			constexpr std::uint64_t dropped_grant = 10;
			player.entity.set_faction(game::faction::traveler);
			player.stats.level = game::traveler_level_cap;
			player.experience = 0;
			player.next_traveler_cap_notice_seconds = 0.0;
			const double saved_now_seconds = sim.m_now_seconds;
			sim.m_now_seconds = 0.0;
			const std::uint64_t cap_bracket = sim.m_levels.bracket(game::traveler_level_cap);
			mark = player.conn.queued_bytes().size();
			sim.grant_experience(player, cap_bracket, experience_source::other);
			const std::vector<net::action_notice> fill_notices = notices_since(mark);
			const std::optional<net::entity_experience> fill_sent = experience_sent(mark);
			mark = player.conn.queued_bytes().size();
			sim.grant_experience(player, dropped_grant, experience_source::other);
			const std::vector<net::action_notice> throttled_notices = notices_since(mark);
			const std::optional<net::entity_experience> dropped_sent = experience_sent(mark);
			constexpr double past_throttle_seconds = 1.0; // just beyond the notice gap
			sim.m_now_seconds = static_cast<double>(rules.traveler_cap_notice_seconds) + past_throttle_seconds;
			mark = player.conn.queued_bytes().size();
			sim.grant_experience(player, dropped_grant, experience_source::other);
			const std::vector<net::action_notice> later_notices = notices_since(mark);
			const auto cap_notice = std::ranges::find_if(
				fill_notices, [](const net::action_notice& notice)
				{ return notice.code == static_cast<std::uint16_t>(net::notice_code::traveler_level_cap); });
			check(count_code(fill_notices, net::notice_code::traveler_level_cap) == 1 && cap_notice != fill_notices.end() &&
			          cap_notice->required_value == game::traveler_level_cap + 1 && fill_sent.has_value() &&
			          fill_sent->experience_gained == cap_bracket &&
			          count_code(throttled_notices, net::notice_code::traveler_level_cap) == 0 && dropped_sent.has_value() &&
			          dropped_sent->experience_gained == 0 &&
			          count_code(later_notices, net::notice_code::traveler_level_cap) == 1,
			      "traveler cap: traveler_level_cap (72, cap + 1) when the bank fills, throttled for the notice seconds "
			      "while the experience is dropped (gained 0), and sent again once they pass");
			player.entity.set_faction(game::faction::aresden);
			sim.m_now_seconds = saved_now_seconds;

			// HB-0779: a bow wears once per combat.durability.bow_shots_per_wear shots (the counter alone, no bow worn here).
			player.bow_shots_since_wear = 0;
			for (int shot = 1; shot < bow_shots; ++shot)
			{
				sim.apply_bow_shot_wear(player);
			}
			const bool counting = player.bow_shots_since_wear == bow_shots - 1;
			sim.apply_bow_shot_wear(player);
			check(seeded.combat.bow_shots_per_wear == bow_shots && counting && player.bow_shots_since_wear == 0,
			      "bow wear: the counter runs to combat.durability.bow_shots_per_wear shots, then wears and starts again");

			// HB-0781: a capped map refuses a character above its cap with the notice, and no one else.
			const std::int64_t capped_map = found_field->identity.id;
			maps.self_test_set_max_level(capped_map, barracks_cap);
			player.map_id = outside_map_id;
			const auto refused_at = [&sim, &player, capped_map](int level)
			{
				player.stats.level = level;
				const std::size_t mark = player.conn.queued_bytes().size();
				const bool refused = sim.map_level_refused(player, capped_map);
				std::optional<net::action_notice> notice;
				for (const net::message& sent : self_test_queued_messages(player, mark))
				{
					if (const std::optional<net::action_notice> read = net::action_notice::deserialize(sent))
					{
						notice = read;
					}
				}
				return std::pair{refused, notice};
			};
			const auto [over_refused, over_notice] = refused_at(barracks_cap + 1);
			const auto [at_refused, at_notice] = refused_at(barracks_cap);
			check(over_refused && over_notice.has_value() &&
			          over_notice->code == static_cast<std::uint16_t>(net::notice_code::map_level_cap) &&
			          over_notice->required_value == barracks_cap + 1 && !at_refused && !at_notice.has_value(),
			      "map level cap: level 30 into a max_level 29 map is refused with map_level_cap 30; level 29 enters");
			player.stats.level = barracks_cap + 1;
			const map_teleport into_barracks{.x = centre.x, .y = centre.y, .dest_map_id = capped_map,
			                                 .dest_x = centre.x, .dest_y = centre.y};
			const bool warped = sim.perform_warp(player, into_barracks);
			player.map_id = capped_map;
			check(!warped && !sim.map_level_refused(player, capped_map),
			      "map level cap: the warp is refused, and a character already inside who is over the cap stays");
			maps.self_test_set_max_level(capped_map, 0);
			player.map_id = outside_map_id;
			check(!sim.map_level_refused(player, capped_map), "map level cap: max_level 0 means no cap");
		}
		return check.ok();
	}

	std::vector<hb::shared::net::message> world_runtime::self_test_queued_messages(const client_session& session,
	                                                                               std::size_t from)
	{
		namespace net = hb::shared::net;
		const std::vector<std::uint8_t>& bytes = session.conn.queued_bytes();
		std::vector<net::message> found;
		std::size_t at = from;
		while (at + net::frame_header_size <= bytes.size())
		{
			const std::size_t size = static_cast<std::size_t>(bytes[at]) |
			                         (static_cast<std::size_t>(bytes[at + 1]) << hb::shared::units::bits_per_byte);
			const std::size_t start = at + net::frame_header_size;
			if (start + size > bytes.size())
			{
				break;
			}
			net::message one;
			one.payload.assign(bytes.begin() + static_cast<std::ptrdiff_t>(start),
			                   bytes.begin() + static_cast<std::ptrdiff_t>(start + size));
			found.push_back(std::move(one));
			at = start + size;
		}
		return found;
	}

	bool world_runtime::self_test_config_push(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		// 1. THE WIRE: the id, ten i32 in the contract's order (HB-0770 took the two defense fields), then the u8
		// INT-lift flag (HB-0568), then (HB-0775) the i32 AGI bow bonus and the u8 full swing slowest percent.
		constexpr std::size_t rules_field_count = 10;
		constexpr std::size_t rules_flag_offset = net::message_id_size + rules_field_count * sizeof(std::int32_t);
		constexpr std::size_t rules_agi_offset = rules_flag_offset + sizeof(std::uint8_t);
		// HB-0840 appends the u16 attack_swing_floor_ms
		constexpr std::size_t rules_slowest_offset = rules_agi_offset + sizeof(std::int32_t);
		constexpr std::size_t rules_floor_offset = rules_slowest_offset + sizeof(std::uint8_t);
		constexpr std::size_t rules_poison_offset = rules_floor_offset + sizeof(std::uint16_t); // G.5's u32
		constexpr std::size_t rules_payload_bytes = rules_poison_offset + sizeof(std::uint32_t);
		constexpr std::uint8_t rules_flag_sample = 1; // the non-default value, so the byte is exercised
		constexpr std::int32_t rules_agi_sample = 11;
		constexpr std::uint8_t rules_slowest_sample = 12;
		constexpr std::uint16_t rules_floor_sample = 13; // low byte only, so the high byte reads 0
		constexpr std::uint32_t rules_poison_sample = 14; // low byte only, as above
		constexpr std::uint8_t rules_id_low = 0xF8;
		net::world_rules sample;
		sample.stat_cap_per = 1;
		sample.stat_total_max = 2;
		sample.attack_swing_ms = 3;
		sample.crit_attack_range = 4;
		sample.hand_damage_floor = 5;
		sample.hand_str_per_damage_side = 6;
		sample.str_damage_ppm_per_point = 7;
		sample.shop_buyback_markup_per_mille = 8;
		sample.shop_repair_rate_per_mille = 9;
		sample.ranged_max_range_tiles = 10;
		sample.spell_int_requirement_ignored = rules_flag_sample;
		sample.agi_damage_bonus_per_mille = rules_agi_sample;
		sample.full_swing_slowest_pct = rules_slowest_sample;
		sample.attack_swing_floor_ms = rules_floor_sample;
		sample.weapon_poison_tick_ms = rules_poison_sample;
		const net::message packed = sample.serialize();
		const std::optional<net::world_rules> read_back = net::world_rules::deserialize(packed);
		bool fields_in_order = packed.payload.size() == rules_payload_bytes;
		for (std::size_t field = 0; fields_in_order && field < rules_field_count; ++field)
		{
			fields_in_order = packed.payload[net::message_id_size + field * sizeof(std::int32_t)] == field + 1;
		}
		fields_in_order = fields_in_order && packed.payload[rules_flag_offset] == rules_flag_sample &&
		                  packed.payload[rules_agi_offset] == rules_agi_sample &&
		                  packed.payload[rules_slowest_offset] == rules_slowest_sample &&
		                  packed.payload[rules_floor_offset] == rules_floor_sample &&
		                  packed.payload[rules_floor_offset + 1] == 0 &&
		                  packed.payload[rules_poison_offset] == rules_poison_sample;
		check(fields_in_order && packed.payload[0] == rules_id_low && packed.payload[1] == 0 &&
		          read_back.has_value() && *read_back == sample,
		      "world_rules: id 0x00F8, ten little-endian i32 in the contract's order, the u8 INT-lift flag, then the "
		      "i32 AGI bow bonus and the u8 full swing slowest percent (HB-0775), then the u16 swing floor and the u32 "
		      "poison tick (HB-0840), 54 bytes, round trip");

		constexpr int field_half = 4;
		constexpr int player_offset = 2;
		constexpr std::uint32_t first_id = 61;
		constexpr std::uint32_t second_id = 62;
		constexpr std::uint32_t entering_id_floor = 63;
		constexpr std::int64_t first_character = 161;
		constexpr std::int64_t second_character = 162;
		constexpr std::int64_t entering_character = 163;
		constexpr int start_level = 5;
		self_test_rig rig(world, maps);
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		check(rig.loaded && found_field.has_value(), "config push: the catalogs load and a map has clear ground to test on");
		if (!rig.loaded || !found_field.has_value())
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const game::tile_coord centre = found_field->centre;
		sim.m_clients.reserve(3); // the sessions are held by reference below
		client_session& first = sim.self_test_enter_player(first_id, first_character, found_field->identity,
		                                                   centre.x + player_offset, centre.y);
		client_session& second = sim.self_test_enter_player(second_id, second_character, found_field->identity,
		                                                    centre.x - player_offset, centre.y);
		const world_config seeded = build_world_config(nlohmann::json::object());
		for (client_session* session : {&first, &second})
		{
			for (int* stat : {&session->stats.strength, &session->stats.vitality, &session->stats.dexterity,
			                  &session->stats.intelligence, &session->stats.magic, &session->stats.spirit,
			                  &session->stats.agility})
			{
				*stat = net::character_stat_base;
			}
			session->stats.level = start_level;
			sim.recompute_max_pools(*session);
			session->current_hp = session->max_hp;
			session->current_mp = session->max_mp;
			session->current_sp = session->max_sp;
			session->max_hunger = seeded.combat.hunger_max;
			session->hunger = seeded.combat.hunger_max;
		}
		second.dead = true;
		second.current_hp = 0;
		const auto since = [](const client_session& session) { return session.conn.queued_bytes().size(); };
		const auto ids_of = [](const std::vector<net::message>& messages)
		{
			std::vector<net::message_id> ids;
			for (const net::message& one : messages)
			{
				ids.push_back(net::peek_message_id(one).value_or(net::message_id::world_enter_request));
			}
			return ids;
		};
		const auto count_of = [&ids_of](const std::vector<net::message>& messages, net::message_id id)
		{
			const std::vector<net::message_id> ids = ids_of(messages);
			return std::count(ids.begin(), ids.end(), id);
		};
		const auto last_of = [](const std::vector<net::message>& messages, net::message_id id) -> const net::message*
		{
			for (auto it = messages.rbegin(); it != messages.rend(); ++it)
			{
				if (net::peek_message_id(*it) == id)
				{
					return &*it;
				}
			}
			return nullptr;
		};

		// 2. THE DEFAULTS as world_rules carries them: fractions per-mille, the total derived.
		constexpr std::int32_t seeded_str_ppm = 2000; // 1999 STR / 500, in parts per million
		constexpr std::int32_t derived_total = 557; // 80 + 3 x 159
		const net::world_rules seeded_rules = sim.current_rules();
		check(seeded_rules.stat_cap_per == seeded.combat.stat_cap_per && seeded_rules.stat_total_max == derived_total &&
		          seeded_rules.attack_swing_ms == seeded.combat.attack_swing_ms &&
		          seeded_rules.str_damage_ppm_per_point == seeded_str_ppm &&
		          seeded_rules.shop_buyback_markup_per_mille == game::shop_rates::default_buyback_markup_per_mille &&
		          seeded_rules.ranged_max_range_tiles == seeded.combat.ranged.max_range_tiles,
		      "config push: the seeded rules, per-mille fractions, the STR damage per point in ppm, the derived stat total and the bow's reach");

		// 3. A SWAP THE CLIENT DOES NOT MIRROR sends nothing.
		world_config tuned = seeded;
		tuned.creatures.damage_factor = 2.0;
		std::size_t mark = since(first);
		sim.apply_config(tuned);
		check(self_test_queued_messages(first, mark).empty(), "config push: a server-only key pushes nothing");

		// 4. A MIRRORED KEY: world_rules to every entered session, once, with the new value.
		constexpr int slower_swing_ms = 900;
		constexpr int wider_crit = 4; // differs from the 3-tile default, so the push has a change to carry
		tuned.combat.attack_swing_ms = slower_swing_ms;
		tuned.combat.crit_attack_range = wider_crit;
		tuned.combat.hand_damage_floor = 2; // a batch-1 live key the client mirrors
		constexpr int shorter_bow_reach = 10; // differs from the 15-tile default
		tuned.combat.ranged.max_range_tiles = shorter_bow_reach;
		mark = since(first);
		std::size_t mark_second = since(second);
		sim.apply_config(tuned);
		const std::vector<net::message> after_swing = self_test_queued_messages(first, mark);
		const net::message* rules_sent = last_of(after_swing, net::message_id::world_rules);
		const std::optional<net::world_rules> pushed =
			rules_sent != nullptr ? net::world_rules::deserialize(*rules_sent) : std::nullopt;
		check(after_swing.size() == 1 && pushed.has_value() && pushed->attack_swing_ms == slower_swing_ms &&
		          pushed->crit_attack_range == wider_crit && pushed->hand_damage_floor == 2 &&
		          pushed->ranged_max_range_tiles == shorter_bow_reach &&
		          count_of(self_test_queued_messages(second, mark_second), net::message_id::world_rules) == 1,
		      "config push: a swing, crit, hand-damage or bow-reach change sends world_rules once to every entered "
		      "player");

		// 5. POOLS: maxima re-derived, the current trimmed never raised, the dead left dead; pushed after the state.
		const int old_max_hp = first.max_hp;
		for (auto& [term, weight] : tuned.combat.max_hp.terms)
		{
			weight *= 2.0;
		}
		mark = since(first);
		sim.apply_config(tuned);
		const int doubled_max = tuned.combat.max_hp.evaluate(first.stats);
		const std::vector<net::message> after_raise = self_test_queued_messages(first, mark);
		const net::message* stats_sent = last_of(after_raise, net::message_id::stats_updated);
		const std::optional<net::stats_updated> stats_pushed =
			stats_sent != nullptr ? net::stats_updated::deserialize(*stats_sent) : std::nullopt;
		check(first.max_hp == doubled_max && doubled_max > old_max_hp && first.current_hp == old_max_hp &&
		          stats_pushed.has_value() && stats_pushed->max_hp == doubled_max &&
		          count_of(after_raise, net::message_id::entity_hp) >= 1 &&
		          count_of(after_raise, net::message_id::vitals_update) == 1 &&
		          count_of(after_raise, net::message_id::world_rules) == 0,
		      "config push: a raised max HP is re-derived without a heal, and stats_updated carries the new maximum");
		for (auto& [term, weight] : tuned.combat.max_hp.terms)
		{
			weight *= 0.125;
		}
		sim.apply_config(tuned);
		check(first.current_hp == first.max_hp && first.max_hp < old_max_hp && second.current_hp == 0,
		      "config push: a lowered max HP trims the current pool to it; a dead player stays at 0");

		// 6. HUNGER: the bar's maximum and the current value follow, and vitals_update says so.
		constexpr int small_hunger = 40;
		tuned.combat.hunger_max = small_hunger;
		mark = since(first);
		sim.apply_config(tuned);
		const std::vector<net::message> after_hunger = self_test_queued_messages(first, mark);
		const net::message* vitals_sent = last_of(after_hunger, net::message_id::vitals_update);
		const std::optional<net::vitals_update> vitals_pushed =
			vitals_sent != nullptr ? net::vitals_update::deserialize(*vitals_sent) : std::nullopt;
		check(first.max_hunger == small_hunger && first.hunger == small_hunger && vitals_pushed.has_value() &&
		          vitals_pushed->max_hunger == small_hunger && vitals_pushed->hunger == small_hunger,
		      "config push: a lowered hunger_max trims every player's hunger and pushes vitals_update");

		// 7. THE CURVE: the table rebuilt, a player it now owes a level levelled (points, no corpse healed), the bar sent.
		first.experience = sim.m_levels.bracket(start_level) - 1;
		second.experience = sim.m_levels.bracket(start_level) - 1;
		const int unspent_before = first.unspent_stat_points;
		tuned.leveling.base = seeded.leveling.base / 2.0;
		mark = since(first);
		sim.apply_config(tuned);
		const std::vector<net::message> after_curve = self_test_queued_messages(first, mark);
		const int gained = first.stats.level - start_level;
		check(gained >= 1 &&
		          first.unspent_stat_points == unspent_before + gained * tuned.leveling.points_per_level &&
		          second.stats.level > start_level && second.current_hp == 0 &&
		          count_of(after_curve, net::message_id::entity_experience) == 1 &&
		          count_of(after_curve, net::message_id::stats_updated) == 1,
		      "config push: a lowered curve levels up who it now owes, grants the points, heals no corpse, and pushes");
		const int levelled_to = first.stats.level;
		tuned.leveling.base = seeded.leveling.base * 2.0;
		mark = since(first);
		sim.apply_config(tuned);
		check(first.stats.level == levelled_to &&
		          count_of(self_test_queued_messages(first, mark), net::message_id::entity_experience) == 1,
		      "config push: a raised curve never takes a level away, and the bar is re-sent");
		constexpr std::uint64_t held_at_cap = 50;
		const int real_level = first.stats.level;
		const std::uint64_t real_experience = first.experience;
		first.stats.level = sim.m_levels.max_level();
		first.experience = held_at_cap;
		const bool settled_at_cap = sim.settle_level(first);
		check(!settled_at_cap && first.experience == held_at_cap,
		      "config push: settling a character at the cap keeps the experience it holds");
		first.stats.level = real_level;
		first.experience = real_experience;

		// 8. THE DAY: phases derived again, the clock keeps its place, and world_clock goes out now.
		const double time_before = rig.sky.time01();
		constexpr double short_day_seconds = 600.0;
		tuned.sky.day_cycle_seconds = short_day_seconds;
		mark = since(first);
		sim.apply_config(tuned);
		check(rig.sky.time01() == time_before &&
		          count_of(self_test_queued_messages(first, mark), net::message_id::world_clock) == 1,
		      "config push: a new day length keeps the time of day and pushes world_clock at once");

		// 9. SHOP RATES: the rules carry them, an open shop is closed, and the server prices with them.
		constexpr std::uint32_t shop_npc_guid = 99;
		constexpr std::int32_t steeper_repair = 800;
		constexpr int repaired_value = 100;
		constexpr int steeper_price = 80; // a broken 100-gold item at 0.8
		first.talk_npc_guid = shop_npc_guid;
		first.shop_id = 1;
		tuned.shop.repair_rate_per_mille = steeper_repair;
		mark = since(first);
		sim.apply_config(tuned);
		const std::vector<net::message> after_shop = self_test_queued_messages(first, mark);
		const std::vector<net::message_id> shop_ids = ids_of(after_shop);
		const net::message* shop_rules = last_of(after_shop, net::message_id::world_rules);
		const std::optional<net::world_rules> shop_pushed =
			shop_rules != nullptr ? net::world_rules::deserialize(*shop_rules) : std::nullopt;
		check(first.shop_id == 0 && first.talk_npc_guid == 0 && shop_ids.size() == 2 &&
		          shop_ids[0] == net::message_id::world_rules && shop_ids[1] == net::message_id::npc_interact_end &&
		          shop_pushed.has_value() && shop_pushed->shop_repair_rate_per_mille == steeper_repair &&
		          game::shop_repair_cost(0, 1, repaired_value, sim.m_shop_rates) == steeper_price,
		      "config push: a shop-rate change sends the rates, then closes the open shop; the server prices with them");

		// 10. THE SHARED PRICES: a buy-back is the sale value exactly (HB-0564), ceiling for repairs, a worthless sale free.
		const game::shop_rates rates;
		constexpr int odd_sale = 10;
		constexpr int sell_price = 7;
		constexpr int max_durability = 3;
		constexpr int two_left = 2;       // one point missing: 1/3 x 7 x 0.5 = 1.17 -> 2
		constexpr int repair_one = 2;
		check(game::shop_buyback_price(odd_sale, rates) == odd_sale && game::shop_buyback_price(0, rates) == 0 &&
		          game::shop_repair_cost(two_left, max_durability, sell_price, rates) == repair_one &&
		          game::shop_repair_cost(max_durability, max_durability, sell_price, rates) == 0 &&
		          game::shop_repair_cost(0, 0, sell_price, rates) == 0,
		      "shop prices: buy-back is the sale value, repair is an exact ceiling, whole or indestructible costs nothing");

		// 11. STAT ENFORCEMENT (user, 2026-10-03): any failing build goes back to the base with every point unspent.
		constexpr int level_three = 3;
		constexpr int earned_at_three = 16; // 10 + 3 x 2
		constexpr int all_high = 200;
		constexpr int over_cap = 250;
		constexpr int under_base = 9;
		constexpr int raised = 15;
		constexpr int sixty = 60;
		constexpr int sound_allocated = 6; // +4 STR, +2 DEX
		const auto build = [](std::array<int, net::character_stat_count> values, int level)
		{
			stat_block stats;
			stats.strength = values[0];
			stats.vitality = values[1];
			stats.dexterity = values[2];
			stats.intelligence = values[3];
			stats.magic = values[4];
			stats.spirit = values[5];
			stats.agility = values[6];
			stats.level = level;
			return stats;
		};
		const auto all_base = [](const stat_block& stats)
		{
			const std::array<int, game::primary_stat_count> values = primary_stats_of(stats);
			return std::all_of(values.begin(), values.end(),
			                   [](int value) { return value == net::character_stat_base; });
		};
		const int cap = seeded.combat.stat_cap_per;
		const int ppl = seeded.leveling.points_per_level;
		const int base = net::character_stat_base;
		stat_block everything = build({all_high, all_high, all_high, all_high, all_high, all_high, all_high}, level_three);
		const stat_check everything_check = check_entry_stats(everything, cap, ppl);
		stat_block spirit = build({base, base, base, base, base, all_high, base}, level_three);
		const stat_check spirit_check = check_entry_stats(spirit, cap, ppl);
		stat_block strong = build({over_cap, base, raised, base, base, base, base}, level_three);
		const stat_check strong_check = check_entry_stats(strong, cap, ppl);
		stat_block weak = build({under_base, base, base, base, base, base, base}, level_three);
		const stat_check weak_check = check_entry_stats(weak, cap, ppl);
		stat_block pair = build({sixty, base, sixty, base, base, base, base}, level_three);
		const stat_check pair_check = check_entry_stats(pair, cap, ppl);
		const stat_block sound_before = build({base + 4, base, base + 2, base, base, base, base}, level_three);
		stat_block sound = sound_before;
		const stat_check sound_check = check_entry_stats(sound, cap, ppl);
		check(all_base(everything) && everything_check.unspent == earned_at_three && !everything_check.reasons.empty() &&
		          all_base(spirit) && spirit_check.unspent == earned_at_three &&
		          all_base(strong) && strong_check.unspent == earned_at_three &&
		          strong_check.reasons.find("over the cap") != std::string::npos &&
		          all_base(weak) && weak_check.unspent == earned_at_three &&
		          weak_check.reasons.find("under the base") != std::string::npos &&
		          all_base(pair) && pair_check.unspent == earned_at_three,
		      "stat enforcement: all at 200, Spirit 200, STR 250 + DEX 15, a 9 and STR + DEX 60 at level 3 each reset "
		      "all seven to 10 with the 16 earned points unspent");
		check(sound_check.reasons.empty() && primary_stats_of(sound) == primary_stats_of(sound_before) &&
		          sound_check.unspent == earned_at_three - sound_allocated && everything.level == level_three,
		      "stat enforcement: a sound build is untouched and only its unspent pool reconciled");

		// 12. WORLD ENTRY: a failing build is let in reset, with the warning; world_rules rides right behind the
		// response, and hunger comes in under the current bar.
		constexpr std::string_view entering_name = "Enforced";
		constexpr std::string_view entering_ticket = "0311031103110311031103110311abcd";
		constexpr int stored_hunger = 999;
		pending_entry entry;
		entry.ticket = std::string(entering_ticket);
		entry.account_id = entering_character;
		entry.character_id = entering_character;
		entry.character_name = std::string(entering_name);
		entry.map_id = found_field->identity.id;
		entry.spawn = spawn_point{.x = centre.x, .y = centre.y, .direction = 0};
		stored_character_row& row = entry.character.row;
		row.name = std::string(entering_name);
		for (std::int64_t* stat : {&row.strength, &row.vitality, &row.dexterity, &row.intelligence, &row.magic,
		                           &row.spirit, &row.agility})
		{
			*stat = all_high;
		}
		row.level = level_three;
		row.hunger = stored_hunger;
		sim.m_pending.reserve(std::move(entry));
		sim.m_next_object_id = std::max(sim.m_next_object_id, entering_id_floor);
		sim.m_clients.push_back(client_session{net::connection(net::tcp_socket{}), false, 0, 0, std::string{},
		                                       game::player{}, 0.0});
		client_session& entering = sim.m_clients.back();
		net::world_enter_request request;
		request.character = std::string(entering_name);
		request.ticket = std::string(entering_ticket);
		{
			// HB-0573: with the build gate forced on, a missing or wrong token is refused BEFORE the ticket is claimed,
			// so the reservation is still there for the legitimate entry below.
			sim.m_test_force_build_gate = true;
			const net::build_identity local = net::local_build_identity();
			const net::build_identity wrong_seed{.build_id = local.build_id, .seed = local.seed ^ 1};
			const std::uint32_t local_window = net::current_build_window();
			const net::world_enter_result without_token = sim.handle_world_enter(entering, request).result;
			request.build = net::make_build_token(wrong_seed, local_window, net::world_enter_request::id);
			const net::world_enter_result with_wrong_token = sim.handle_world_enter(entering, request).result;
			// one window past the tolerance plus one, so a minute edge between the two clock reads cannot admit it
			constexpr std::int32_t skewed_offset = static_cast<std::int32_t>(net::build_proof_window_tolerance) + 2;
			request.build = net::make_build_token(net::world_enter_request::id, skewed_offset);
			const net::world_enter_response skewed = sim.handle_world_enter(entering, request);
			request.build = net::make_build_token(net::world_enter_request::id);
			sim.m_test_force_build_gate = false;
			check(without_token == net::world_enter_result::build_mismatch &&
			          with_wrong_token == net::world_enter_result::build_mismatch &&
			          skewed.result == net::world_enter_result::clock_skew &&
			          skewed.server_window - local_window <= 1 &&
			          sim.m_pending.find(std::string(entering_ticket)) != nullptr && !entering.entered,
			      "build gate world: with the gate on, no token / a wrong seed is build_mismatch, a skewed window is "
			      "clock_skew carrying the world's window, and the reservation can still be claimed");
		}
		// The log lines written while the entry runs (the observer must outlive its removal; this frame does).
		struct entry_log_capture
		{
			std::vector<std::string> lines;

			static void on_line(void* context, hb::log::level entry_level, std::string_view message)
			{
				static_cast<void>(entry_level);
				static_cast<entry_log_capture*>(context)->lines.push_back(std::string(message));
			}
		};
		entry_log_capture entry_log;
		hb::log::set_observer(&entry_log_capture::on_line, &entry_log);
		const bool admitted = sim.admit_to_world(entering, request.serialize());
		hb::log::set_observer(nullptr, nullptr);
		const std::vector<net::message> entry_messages = self_test_queued_messages(entering, 0);
		const std::optional<net::world_enter_response> response =
			entry_messages.empty() ? std::nullopt : net::world_enter_response::deserialize(entry_messages[0]);
		const bool warned = std::any_of(entry_log.lines.begin(), entry_log.lines.end(), [](const std::string& line)
		                                { return line.find("stat enforcement: character 163 ('Enforced')") !=
		                                         std::string::npos; });
		check(admitted && entering.entered && response.has_value() &&
		          response->result == net::world_enter_result::ok && entry_messages.size() >= 2 &&
		          net::peek_message_id(entry_messages[1]) == net::message_id::world_rules,
		      "world entry: a character over every cap is let in, and world_rules follows the response at once");
		check(response.has_value() &&
		          std::all_of(response->stats.begin(), response->stats.end(),
		                      [](std::uint16_t value) { return value == net::character_stat_base; }) &&
		          response->unspent_stat_points == earned_at_three && response->hunger == small_hunger && warned,
		      "world entry: the reset build, every earned point unspent, hunger under the current bar, and one "
		      "'stat enforcement:' warning naming the character");
		return check.ok();
	}

	bool world_runtime::self_test_bag_slots(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		namespace unix_time = hb::shared::util;
		hb::shared::util::self_test_checks check;

		// Seeded items the rule is measured on (hb_world items).
		constexpr int dagger_id = 2;
		constexpr int potion_id = 41;
		constexpr int potion_stack = 50;
		constexpr int field_half = 2;
		constexpr std::uint32_t player_id = 41;
		constexpr std::int64_t player_character = 81;
		constexpr std::int64_t minted_row_id_floor = 5000; // clear of the hand-numbered rows below
		constexpr std::uint64_t hand_row_id_base = 1000;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		check(rig.loaded && found_field.has_value(), "bag slots: the catalogs load and a map has clear ground to test on");
		if (!rig.loaded || !found_field.has_value())
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const item_definition* dagger_def = rig.items.definition_of(dagger_id);
		const item_definition* potion_def = rig.items.definition_of(potion_id);
		const item_definition* gold_def = rig.items.definition_of(rig.items.gold_item_id());
		const bool seeded = dagger_def != nullptr && potion_def != nullptr && gold_def != nullptr &&
		                    dagger_def->max_stack == 1 && potion_def->max_stack == potion_stack &&
		                    gold_def->max_stack < 0 &&
		                    gold_def->item_type == static_cast<int>(game::item_type::currency);
		check(seeded, "bag slots: the seed holds a dagger (no stack), a potion (stack 50) and gold (unlimited currency)");
		if (!seeded)
		{
			return check.ok();
		}
		const item_definition& dagger = *dagger_def;
		const item_definition& potion = *potion_def;
		const item_definition& gold = *gold_def;

		const game::tile_coord centre = found_field->centre;
		sim.m_clients.reserve(1); // the session is held by reference below
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, found_field->identity, centre.x, centre.y);
		static_cast<void>(sim.m_item_ids.self_test_seed(minted_row_id_floor));
		const unix_time::unix_seconds stamp = unix_time::now_unix_seconds();
		const world_config defaults = build_world_config(nlohmann::json::object());
		const auto set_limit = [&sim, &defaults](int slots)
		{
			world_config tuned = defaults;
			tuned.ground.inventory_max = slots;
			sim.apply_config(tuned);
		};
		std::uint64_t next_hand_row_id = hand_row_id_base;
		const auto hold = [&player, &next_hand_row_id](const item_definition& def, int quantity, std::uint8_t location)
		{
			net::inventory_item row;
			row.id = next_hand_row_id++;
			row.item_id = static_cast<std::uint32_t>(def.id);
			row.quantity = static_cast<std::uint32_t>(quantity);
			row.location = location;
			player.inventory.push_back(row);
		};

		// 1. A SLOT: one row up to max_stack; a row over it counts each stack; currency none; unknown one.
		constexpr int two_stacks = 2;
		constexpr int three_stacks = 3;
		constexpr int gold_pile = 10000;
		item_definition endless = dagger;
		endless.max_stack = -1;
		check(row_slots(&potion, 1) == 1 && row_slots(&potion, potion_stack) == 1 &&
		          row_slots(&potion, potion_stack + 1) == two_stacks &&
		          row_slots(&potion, two_stacks * potion_stack) == two_stacks &&
		          row_slots(&potion, two_stacks * potion_stack + 1) == three_stacks,
		      "bag slots: a stack is one slot up to max_stack, and a row over it counts ceil(quantity / max_stack)");
		check(row_slots(&gold, gold_pile) == 0 && row_slots(&dagger, 1) == 1 && row_slots(nullptr, 1) == 1 &&
		          row_slots(&endless, gold_pile) == 1,
		      "bag slots: gold takes no slot, an unlimited stack is one, and an unknown item counts one");
		check(defaults.ground.inventory_max == 50, "bag slots: the default limit is 50");

		// 2. ONE STACK PER ITEM ID (HB-0376): 99 potions into an empty bag take one stack of 50, never a second.
		constexpr int bought = 99;
		const bag_intake big_buy = sim.bag_intake_of(player, potion, bought);
		write_unit buy = atomic_unit(unit_shop_buy);
		const int granted =
			grant_item(player, potion, big_buy.accepted, potion.max_durability, sim.m_item_ids, stamp, buy);
		check(big_buy.accepted == potion_stack && big_buy.topped_up == 0 && big_buy.slots == 1 &&
		          big_buy.slots_wanted == 1 && granted == potion_stack && player.inventory.size() == 1 &&
		          player.inventory[0].quantity == potion_stack && buy.ops.size() == 1 &&
		          sim.bag_slots_used(player) == 1,
		      "bag slots: 99 potions into an empty bag take one stack of 50 and mint one row, never a second");
		const bag_intake past_full = sim.bag_intake_of(player, potion, 1);
		write_unit no_room = atomic_unit(unit_shop_buy);
		const int spilled = grant_item(player, potion, 1, potion.max_durability, sim.m_item_ids, stamp, no_room);
		check(past_full.accepted == 0 && past_full.slots_wanted == 0 && spilled == 0 && no_room.ops.empty() &&
		          player.inventory.size() == 1,
		      "bag slots: beside a full stack nothing comes in and grant_item mints no second stack");
		player.inventory[0].quantity = potion_stack - 1;
		const bag_intake one_more = sim.bag_intake_of(player, potion, 1);
		write_unit top_up = atomic_unit(unit_shop_buy);
		static_cast<void>(grant_item(player, potion, 1, potion.max_durability, sim.m_item_ids, stamp, top_up));
		check(one_more.accepted == 1 && one_more.topped_up == 1 && one_more.slots == 0 &&
		          player.inventory.size() == 1 && player.inventory[0].quantity == potion_stack &&
		          top_up.ops.size() == 1 && top_up.ops.front().kind == write_kind::update,
		      "bag slots: a grant fills the stack held, taking no slot and minting no row");

		// 3. WORN PIECES COUNT, gold does not, so taking gear off never changes the count.
		hold(dagger, 1, location_equipped);
		hold(gold, gold_pile, location_inventory);
		const int with_worn = sim.bag_slots_used(player);
		player.inventory[1].location = location_inventory;
		const int taken_off = sim.bag_slots_used(player);
		player.inventory[1].location = location_equipped;
		check(with_worn == two_stacks && taken_off == with_worn,
		      "bag slots: a worn piece occupies a slot and gold none, so unequipping cannot push a character over");

		// 4. AT THE LIMIT: limit - 1 takes one, a grant past it is refused whole, a stack still tops up.
		constexpr int limit = 3;
		constexpr int short_stack = 40;
		constexpr int stack_room = potion_stack - short_stack;
		constexpr int gold_gain = 5000;
		constexpr int unheld_item_id = 999'999; // a stacking item the bag holds none of
		item_definition unheld_stack = potion;
		unheld_stack.id = unheld_item_id;
		set_limit(limit);
		const bag_intake one_dagger = sim.bag_intake_of(player, dagger, 1);
		const bag_intake two_daggers = sim.bag_intake_of(player, dagger, 2);
		check(one_dagger.accepted == 1 && two_daggers.accepted == 1 && two_daggers.slots_wanted == 2,
		      "bag slots: one slot under the limit takes one item whole, and only one of two (a purchase is refused)");
		write_unit last = atomic_unit(unit_shop_buy);
		static_cast<void>(grant_item(player, dagger, 1, dagger.max_durability, sim.m_item_ids, stamp, last));
		check(sim.bag_slots_used(player) == limit && sim.bag_intake_of(player, dagger, 1).accepted == 0 &&
		          sim.bag_intake_of(player, unheld_stack, 1).accepted == 0,
		      "bag slots: at the limit nothing that needs a slot comes in");
		player.inventory[0].quantity = short_stack;
		const bag_intake fits = sim.bag_intake_of(player, potion, stack_room);
		const bag_intake spills = sim.bag_intake_of(player, potion, stack_room + 1);
		check(fits.accepted == stack_room && fits.slots == 0 && spills.accepted == stack_room &&
		          spills.slots_wanted == 0 && sim.bag_intake_of(player, gold, gold_gain).accepted == gold_gain,
		      "bag slots: at the limit a stack still tops up, the unit past its room never opens a second, and gold "
		      "always fits");

		// 5. LOWERED BELOW WHAT IS HELD: accepted, nothing taken, no NEW slot until back under.
		constexpr int lowered = 2;
		set_limit(lowered);
		const int held_over = sim.bag_slots_used(player);
		const int top_up_expected = bag_tops_up_at(held_over, lowered) ? stack_room : 0;
		check(sim.m_ground.inventory_max == lowered && held_over == limit && player.inventory.size() == 4 &&
		          sim.bag_intake_of(player, dagger, 1).accepted == 0 &&
		          sim.bag_intake_of(player, gold, gold_gain).accepted == gold_gain,
		      "bag slots: a lowered limit is applied, takes nothing away, and an over-limit bag gains no new slot");
		check(sim.bag_intake_of(player, potion, stack_room + 1).accepted == top_up_expected,
		      "bag slots: an over-limit bag tops up its stack exactly as bag_tops_up_at rules, and no further");
		const auto drop_daggers_at = [&player, &dagger](std::uint8_t location)
		{
			std::erase_if(player.inventory, [&dagger, location](const net::inventory_item& row)
			              { return static_cast<int>(row.item_id) == dagger.id && row.location == location; });
		};
		drop_daggers_at(location_inventory);
		const bool still_full = sim.bag_slots_used(player) == lowered && sim.bag_intake_of(player, dagger, 1).accepted == 0;
		drop_daggers_at(location_equipped);
		check(still_full && sim.bag_slots_used(player) == lowered - 1 && sim.bag_intake_of(player, dagger, 1).accepted == 1,
		      "bag slots: back AT the limit still takes nothing, back UNDER it takes a new slot again");

		// 6. A LEGACY OVER-MAX ROW counts each stack in it, takes no top-up, and no second stack opens beside it.
		constexpr int legacy_quantity = 120;
		constexpr int roomy_limit = 10;
		set_limit(roomy_limit);
		player.inventory.front().quantity = legacy_quantity;
		const bag_intake beside_legacy = sim.bag_intake_of(player, potion, 1);
		check(sim.bag_slots_used(player) == three_stacks && beside_legacy.topped_up == 0 &&
		          beside_legacy.accepted == 0 && beside_legacy.slots == 0,
		      "bag slots: a stored row of 120 potions counts three slots, is never topped up, and gets no twin");

		// 7. A PARTIAL PICKUP: what the stack has room for is taken, the rest stays on the ground under the same id.
		constexpr int ground_quantity = 120;
		player.inventory.clear();
		hold(potion, short_stack, location_inventory);
		set_limit(two_stacks);
		write_unit placed_unit = atomic_unit(unit_drop);
		const std::uint32_t ground_id = sim.spawn_ground_item(player.map_id, centre.x, centre.y, potion,
		                                                      ground_quantity, std::nullopt, std::nullopt, placed_unit);
		const auto on_ground = [&sim](std::uint32_t instance_id)
		{
			for (const ground_item& item : sim.m_ground_items)
			{
				if (item.instance_id == instance_id)
				{
					return item.quantity;
				}
			}
			return 0;
		};
		std::string detail;
		const bool first_take = sim.take_top_ground_item(player, player.map_id, centre.x, centre.y, true, detail);
		check(ground_id != 0 && first_take && player.inventory.size() == 1 &&
		          player.inventory[0].quantity == potion_stack && on_ground(ground_id) == ground_quantity - stack_room &&
		          std::ranges::count(player.known_ground_item_ids, ground_id) == 1,
		      "bag slots: a pickup of 120 beside a 40 stack takes the 10 it has room for and leaves 110 lying, shown "
		      "again");
		const bool refused = !sim.take_top_ground_item(player, player.map_id, centre.x, centre.y, true, detail);
		check(refused && on_ground(ground_id) == ground_quantity - stack_room && player.inventory.size() == 1,
		      "bag slots: beside a full stack a pickup takes nothing, free slot or not, and leaves the pile whole");
		player.inventory.clear();
		const bool fresh_take = sim.take_top_ground_item(player, player.map_id, centre.x, centre.y, true, detail);
		check(fresh_take && player.inventory.size() == 1 && player.inventory[0].quantity == potion_stack &&
		          on_ground(ground_id) == ground_quantity - stack_room - potion_stack,
		      "bag slots: with no stack held a pickup opens ONE stack of at most 50, never two");
		set_limit(static_cast<int>(player.inventory.size()));
		write_unit gold_unit = atomic_unit(unit_drop);
		const std::uint32_t gold_ground = sim.spawn_ground_item(player.map_id, centre.x, centre.y, gold, gold_gain,
		                                                        std::nullopt, std::nullopt, gold_unit);
		const bool gold_taken = sim.take_top_ground_item(player, player.map_id, centre.x, centre.y, true, detail);
		check(gold_ground != 0 && gold_taken && on_ground(gold_ground) == 0 &&
		          player.inventory.back().quantity == static_cast<std::uint32_t>(gold_gain) &&
		          sim.bag_slots_used(player) == sim.m_ground.inventory_max,
		      "bag slots: gold is picked up whole into a full bag and takes no slot");
		const write_op shrunk = ground_row_update(static_cast<std::int64_t>(ground_id), {{"quantity", std::int64_t{1}}});
		check(shrunk.kind == write_kind::update && shrunk.schema == hb::shared::db::schema_kind::gamedata &&
		          shrunk.table == ground_items_table && shrunk.condition.size() == 1 &&
		          std::get<std::int64_t>(shrunk.condition.at("ground_instance_id")) == static_cast<std::int64_t>(ground_id),
		      "bag slots: the ground stack's smaller quantity is one keyed update of its own row");
		{
			// the fresh-landing flag: a stream-in or re-send is silent (0), only the landing moment says 1
			using appeared_message = hb::shared::net::ground_item_appeared;
			appeared_message landed;
			landed.ground_instance_id = ground_id;
			landed.fresh = appeared_message::fresh_landed;
			appeared_message known = landed;
			known.fresh = appeared_message::fresh_known;
			const auto landed_back = appeared_message::deserialize(landed.serialize());
			const auto known_back = appeared_message::deserialize(known.serialize());
			check(landed_back.has_value() && known_back.has_value() &&
			          landed_back->fresh == appeared_message::fresh_landed &&
			          known_back->fresh == appeared_message::fresh_known &&
			          landed_back->ground_instance_id == ground_id && appeared_message{}.fresh == appeared_message::fresh_known,
			      "ground item appeared: the fresh flag survives the wire round trip and defaults to silent");
		}

		// 8. A SPELL'S GRANTS TO ITS CASTER, judged before the cost as the resolve judges them: quantities summed
		// per item, every item whole beside its one stack, a roll group as its worst member.
		constexpr int conjured = 30;
		constexpr int grouped_potions = 20;
		constexpr int small_stack = 10; // room for the 30 alone, not for 30 + the group's 20
		constexpr int roll_group = 1;
		const auto conjure = [](const item_definition& def, int quantity, int group)
		{
			spell_outcome_def outcome;
			outcome.kind = static_cast<int>(game::outcome_kind::create_item);
			outcome.target = static_cast<int>(game::outcome_target::caster);
			outcome.item_id = def.id;
			outcome.quantity = quantity;
			outcome.roll_group = group;
			return outcome;
		};
		spell_definition conjuring;
		conjuring.outcomes = {conjure(potion, conjured, 0), conjure(dagger, 1, roll_group),
		                      conjure(potion, grouped_potions, roll_group)};
		player.inventory.clear();
		set_limit(roomy_limit); // section 7 left a full one-slot bag; here only the stack decides
		const self_grant_need into_empty = sim.self_grant_need_of(player, conjuring);
		check(into_empty.fits_whole && into_empty.slots_wanted == two_stacks,
		      "bag slots: into an empty bag a self-grant cast fits whole, wanting a potion stack and a dagger slot");
		hold(potion, short_stack, location_inventory);
		const self_grant_need beside_short = sim.self_grant_need_of(player, conjuring);
		check(!beside_short.fits_whole && beside_short.slots_wanted == 0,
		      "bag slots: beside a 40 stack the potions do not fit whole, so the release refuses before the cost, "
		      "though no new slot is wanted");
		player.inventory.clear();
		hold(potion, small_stack, location_inventory);
		const self_grant_need beside_small = sim.self_grant_need_of(player, conjuring);
		check(!beside_small.fits_whole,
		      "bag slots: a roll group counts its worst member beside the rest - 30 + 20 potions do not fit a "
		      "stack with room for 40");

		// 9. THE FAN WRAPS: a new row always lands on the chest, however many the bag holds.
		constexpr int many_rows = 200;
		constexpr int fan_reach_x = (pickup_fan_columns / 2) * pickup_fan_step;
		constexpr int fan_reach_y = (pickup_fan_rows / 2) * pickup_fan_step;
		player.inventory.clear();
		const bag_slot first_slot = next_bag_slot(player);
		bool on_chest = true;
		bool wraps = false;
		for (int row = 1; row <= many_rows; ++row)
		{
			hold(dagger, 1, location_inventory);
			const bag_slot slot = next_bag_slot(player);
			on_chest = on_chest && std::abs(slot.x - inventory_center_x) <= fan_reach_x &&
			           std::abs(slot.y - inventory_center_y) <= fan_reach_y;
			if (row == pickup_fan_columns * pickup_fan_rows)
			{
				wraps = slot.x == first_slot.x && slot.y == first_slot.y;
			}
		}
		check(on_chest && wraps, "bag slots: the placement fan starts over after 25 rows, so row 200 is still on the chest");

		// 10. THE SNAPSHOT'S BOUND (HB-0282): one frame's worth; past it nothing is sent, never a clamped part.
		constexpr std::size_t rows_over = 44;
		const auto snapshots_since = [&player](std::size_t mark)
		{
			std::vector<net::inventory_update> found;
			for (const net::message& sent : self_test_queued_messages(player, mark))
			{
				if (net::peek_message_id(sent) != net::message_id::inventory_update)
				{
					continue;
				}
				if (const std::optional<net::inventory_update> update = net::inventory_update::deserialize(sent))
				{
					found.push_back(*update);
				}
			}
			return found;
		};
		player.inventory.clear();
		for (std::size_t row = 0; row < net::max_inventory_items + rows_over; ++row)
		{
			hold(dagger, 1, location_inventory);
		}
		std::size_t snapshot_mark = player.conn.queued_bytes().size();
		sim.send_inventory_snapshot(player);
		const std::size_t refused_rows = player.snapshot_rows_refused;
		const bool none_sent = snapshots_since(snapshot_mark).empty();
		player.inventory.resize(net::max_inventory_items);
		snapshot_mark = player.conn.queued_bytes().size();
		sim.send_inventory_snapshot(player);
		const std::vector<net::inventory_update> at_bound = snapshots_since(snapshot_mark);
		check(refused_rows == net::max_inventory_items + rows_over && none_sent && player.snapshot_rows_refused == 0 &&
		          at_bound.size() == 1 && at_bound[0].items.size() == net::max_inventory_items &&
		          at_bound[0].slot_limit == sim.m_ground.inventory_max,
		      "bag slots: a bag past the snapshot's bound is not sent; at the bound it is sent whole with its header");

		// 11. THE WIRE: 8-byte header, 29-byte rows, u16 pos_z, and a count past the bound refused
		constexpr std::uint16_t wire_slot_limit = 50;
		constexpr std::uint16_t wire_slots_used = 7;
		// the count follows the message id, slot_limit and slots_used
		constexpr std::size_t count_offset = net::message_id_size + sizeof(std::uint16_t) + sizeof(std::uint16_t);
		constexpr unsigned low_byte_mask = 0xFFu;
		constexpr unsigned high_byte_shift = 8;
		net::inventory_update one;
		one.slot_limit = wire_slot_limit;
		one.slots_used = wire_slots_used;
		net::inventory_item layered;
		layered.pos_z = net::inventory_pos_z_max;
		one.items.push_back(layered);
		const net::message one_wire = one.serialize();
		const std::optional<net::inventory_update> one_back = net::inventory_update::deserialize(one_wire);
		check(one_wire.payload.size() == net::inventory_update_header_size + net::inventory_item_wire_size &&
		          one_back.has_value() && one_back->slot_limit == wire_slot_limit && one_back->slots_used == wire_slots_used &&
		          one_back->items.size() == 1 && one_back->items[0].pos_z == net::inventory_pos_z_max,
		      "bag wire: header 8 bytes, a row 29, and pos_z carries 65535");
		net::message over_bound = one_wire;
		const std::uint16_t too_many = static_cast<std::uint16_t>(net::max_inventory_items + 1);
		over_bound.payload[count_offset] = static_cast<std::uint8_t>(too_many & low_byte_mask);
		over_bound.payload[count_offset + 1] = static_cast<std::uint8_t>(too_many >> high_byte_shift);
		check(!net::inventory_update::deserialize(over_bound).has_value(),
		      "bag wire: a count past the bound is refused, never clamped");
		net::inventory_move_request moved;
		moved.pos_z = net::inventory_pos_z_max;
		const std::optional<net::inventory_move_request> moved_back =
			net::inventory_move_request::deserialize(moved.serialize());
		check(moved_back.has_value() && moved_back->pos_z == net::inventory_pos_z_max,
		      "bag wire: a move carries a u16 pos_z");

		// 12. THE CEILING: 1.5x the limit, at least 200, never past the wire's bound (user, 2026-10-14)
		const auto ceiling_at = [&sim](int limit)
		{
			sim.m_ground.inventory_max = limit;
			return sim.bag_slot_ceiling();
		};
		const int limit_kept = sim.m_ground.inventory_max;
		constexpr int small_limit = 50;
		constexpr int large_limit = 500;
		const int at_50 = ceiling_at(small_limit);
		const int at_500 = ceiling_at(large_limit);
		const int at_top = ceiling_at(static_cast<int>(net::max_inventory_items));
		sim.m_ground.inventory_max = limit_kept;
		check(at_50 == bag_ceiling_floor && at_500 == large_limit + large_limit / bag_ceiling_headroom_divisor &&
		          at_top == static_cast<int>(net::max_inventory_items),
		      "bag slots: the ceiling is 200 at a limit of 50, 750 at 500, and the wire's bound at the top");

		// 13. THE ROW BOUND (HB-0282 review): currency takes no slot, so rows can fill while slots stay free. The
		// intake refuses a new row there, as the grant would, so no caller charges for what it cannot get.
		sim.m_ground.inventory_max = static_cast<int>(net::max_inventory_items);
		player.inventory.clear();
		hold(dagger, 1, location_inventory);
		while (player.inventory.size() < net::max_inventory_items)
		{
			hold(gold, 1, location_inventory); // currency rows: no slot, but a row each
		}
		const bool slots_free = sim.bag_slots_used(player) < sim.m_ground.inventory_max;
		const bag_intake new_row = sim.bag_intake_of(player, dagger, 1);
		const bag_intake new_stack = sim.bag_intake_of(player, potion, 1);
		const std::size_t rows_before = player.inventory.size();
		write_unit row_unit = atomic_unit(unit_item_grant);
		const int minted = grant_item(player, dagger, 1, dagger.max_durability, sim.m_item_ids,
		                              unix_time::now_unix_seconds(), row_unit);
		check(slots_free && rows_free(player) == 0 && new_row.accepted == 0 && new_stack.accepted == 0 &&
		          minted == 0 && player.inventory.size() == rows_before,
		      "bag slots: at the row bound with slots free, the intake and the grant both refuse a new row");
		check(sim.gold_fits(player, 1),
		      "bag slots: at the row bound gold still tops up the stack it holds (no new row)");

		// 14. OVER THE LIMIT, THROUGH THE PICKUP (the HB-0282 live report): limit 50, 122 daggers and gold held, a
		// dagger on the ground is refused and stays where it lies.
		constexpr int live_limit = 50;
		constexpr int live_daggers = 122;
		sim.m_ground.inventory_max = live_limit;
		player.inventory.clear();
		for (int held_dagger = 0; held_dagger < live_daggers; ++held_dagger)
		{
			hold(dagger, 1, location_inventory);
		}
		hold(gold, 1, location_inventory);
		const std::size_t over_rows = player.inventory.size();
		write_unit over_unit = atomic_unit(unit_drop);
		const std::uint32_t over_ground = sim.spawn_ground_item(player.map_id, centre.x, centre.y, dagger, 1,
		                                                        std::nullopt, std::nullopt, over_unit);
		std::string over_detail;
		const bool over_taken =
			sim.take_top_ground_item(player, player.map_id, centre.x, centre.y, true, over_detail);
		check(over_ground != 0 && !over_taken && player.inventory.size() == over_rows && on_ground(over_ground) == 1,
		      "bag slots: 122 slots against a limit of 50 - a pickup is refused and the dagger stays on the ground");
		player.inventory.clear();
		sim.m_ground.inventory_max = limit_kept;
		return check.ok();
	}

	bool world_runtime::self_test_durability_update(hb::shared::db::database& world, map_service& maps)
	{
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr int dagger_id = 2;
		constexpr int field_half = 2;
		constexpr std::uint32_t player_id = 43;
		constexpr std::int64_t player_character = 83;
		constexpr std::uint64_t first_guid = 7001;
		constexpr std::uint64_t second_guid = 7002;
		constexpr std::uint16_t start_durability = 100;
		constexpr int wear_amount = 3;
		constexpr std::size_t message_id_offset = 0;
		constexpr std::size_t count_offset = net::message_id_size;

		// 1. THE WIRE: 4-byte header, 10-byte entries, and a count past the bound refused, never clamped.
		net::item_durability_update wire;
		wire.items.push_back({.row_id = 0x0102030405060708ULL, .current_durability = 0xBEEF});
		wire.items.push_back({.row_id = 2, .current_durability = 0});
		const net::message wire_message = wire.serialize();
		const std::optional<net::item_durability_update> wire_back = net::item_durability_update::deserialize(wire_message);
		check(wire_message.payload.size() ==
		              net::item_durability_update_header_size + 2 * net::item_durability_entry_wire_size &&
		          wire_back.has_value() && wire_back->items.size() == 2 && wire_back->items[0].row_id == 0x0102030405060708ULL &&
		          wire_back->items[0].current_durability == 0xBEEF && wire_back->items[1].row_id == 2 &&
		          net::peek_message_id(wire_message) == net::message_id::item_durability_update,
		      "durability wire: header 4 bytes, an entry 10, and the fields round-trip");
		net::message over_bound = wire_message;
		const std::uint16_t too_many = static_cast<std::uint16_t>(net::max_item_durability_entries + 1);
		over_bound.payload[count_offset] = static_cast<std::uint8_t>(too_many & 0xFFu);
		over_bound.payload[count_offset + 1] = static_cast<std::uint8_t>(too_many >> 8);
		net::message short_body = wire_message;
		short_body.payload.pop_back();
		check(!net::item_durability_update::deserialize(over_bound).has_value() &&
		          !net::item_durability_update::deserialize(short_body).has_value() &&
		          message_id_offset == 0,
		      "durability wire: a count past the bound and a short body are refused, never clamped");
		net::item_durability_update at_bound;
		at_bound.items.resize(net::max_item_durability_entries);
		check(at_bound.fits() && net::item_durability_update::deserialize(at_bound.serialize()).has_value(),
		      "durability wire: a message at the bound fits one frame and reads back");

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		const item_definition* dagger_def = rig.loaded ? rig.items.definition_of(dagger_id) : nullptr;
		check(rig.loaded && found_field.has_value() && dagger_def != nullptr,
		      "durability update: the catalogs load and a map has clear ground to test on");
		if (!rig.loaded || !found_field.has_value() || dagger_def == nullptr)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		sim.m_clients.reserve(1);
		client_session& player = sim.self_test_enter_player(player_id, player_character, found_field->identity,
		                                                    found_field->centre.x, found_field->centre.y);
		player.inventory.clear();
		for (const std::uint64_t row_id : {first_guid, second_guid})
		{
			net::inventory_item row;
			row.id = row_id;
			row.item_id = static_cast<std::uint32_t>(dagger_def->id);
			row.quantity = 1;
			row.location = location_inventory;
			row.max_durability = start_durability;
			row.current_durability = start_durability;
			player.inventory.push_back(row);
		}
		struct sent_since
		{
			std::vector<net::item_durability_update> updates;
			int snapshots = 0;
		};
		const auto drain = [&player](std::size_t mark)
		{
			sent_since seen;
			for (const net::message& sent : self_test_queued_messages(player, mark))
			{
				if (const std::optional<net::item_durability_update> update = net::item_durability_update::deserialize(sent))
				{
					seen.updates.push_back(*update);
				}
				seen.snapshots += net::peek_message_id(sent) == net::message_id::inventory_update ? 1 : 0;
			}
			return seen;
		};

		// 2. A QUIET TICK sends nothing.
		std::size_t mark = player.conn.queued_bytes().size();
		sim.flush_durability_sends();
		const sent_since quiet = drain(mark);
		check(quiet.updates.empty() && quiet.snapshots == 0, "durability update: a tick with no wear sends nothing");

		// 3. COALESCING: two wears of one item and one of another in a tick give ONE message, last value per row id,
		// and no full snapshot.
		mark = player.conn.queued_bytes().size();
		sim.wear_item(player, *sim.find_inventory_item(player, first_guid), wear_amount);
		sim.wear_item(player, *sim.find_inventory_item(player, first_guid), wear_amount);
		sim.wear_item(player, *sim.find_inventory_item(player, second_guid), wear_amount);
		const sent_since before_flush = drain(mark);
		sim.flush_durability_sends();
		const sent_since worn = drain(mark);
		std::uint16_t first_seen = 0;
		std::uint16_t second_seen = 0;
		if (worn.updates.size() == 1)
		{
			for (const net::item_durability_entry& entry : worn.updates[0].items)
			{
				(entry.row_id == first_guid ? first_seen : second_seen) = entry.current_durability;
			}
		}
		check(before_flush.updates.empty() && worn.updates.size() == 1 && worn.updates[0].items.size() == 2 &&
		          worn.snapshots == 0 && first_seen == start_durability - 2 * wear_amount &&
		          second_seen == start_durability - wear_amount,
		      "durability update: wears in one tick give one message, last value per item, and no full snapshot");
		mark = player.conn.queued_bytes().size();
		sim.flush_durability_sends();
		check(drain(mark).updates.empty(), "durability update: the flush clears its set, so the next tick is quiet");

		// 4. A BREAK stays a full snapshot and leaves nothing pending for the update.
		mark = player.conn.queued_bytes().size();
		sim.wear_item(player, *sim.find_inventory_item(player, second_guid), start_durability);
		sim.flush_durability_sends();
		const sent_since broke = drain(mark);
		check(broke.snapshots >= 1 && broke.updates.empty() &&
		          sim.find_inventory_item(player, second_guid)->current_durability == 0,
		      "durability update: an item worn to 0 sends a full snapshot and no durability update");
		return check.ok();
	}

	bool world_runtime::self_test_object_interaction_wire()
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		// the field widths the contract names, so each expected size reads as the sum of its fields
		constexpr std::size_t u8_bytes = 1;
		constexpr std::size_t u16_bytes = 2;
		constexpr std::size_t u32_bytes = 4;
		constexpr std::size_t id_only_bytes = net::message_id_size + u32_bytes;              // 6
		constexpr std::size_t id_and_byte_bytes = net::message_id_size + u32_bytes + u8_bytes; // 7
		constexpr std::size_t appeared_u16_fields = 3; // display_id, x, y
		constexpr std::size_t gameobject_id_at = net::message_id_size + u32_bytes + appeared_u16_fields * u16_bytes;
		constexpr std::size_t felled_flag_bytes = 1; // HB-0750: the felled u8 appended after the type
		constexpr std::size_t appeared_bytes = gameobject_id_at + u32_bytes + felled_flag_bytes; // 17
		constexpr std::uint32_t low_byte_mask = 0xFF;
		// id, range, action, kind, then (HB-0645) the strike tool's type and sub-type and the required skill
		constexpr std::size_t action_kind_at = u32_bytes + u8_bytes + u8_bytes;
		// and (HB-0660) the type's art id, last
		constexpr std::size_t blob_row_bytes = action_kind_at + u8_bytes + u8_bytes + u8_bytes + u16_bytes + u16_bytes + u16_bytes;
		constexpr std::size_t display_blob_row_bytes = blob_row_bytes - u16_bytes;
		constexpr std::size_t old_blob_row_bytes = display_blob_row_bytes - u16_bytes;
		constexpr std::uint16_t rock_color_id = 3;
		constexpr std::uint16_t campfire_art_id = 1038;
		constexpr std::uint32_t object_id = 0x40000123;
		constexpr std::uint32_t gameobject_id = 0x00A1B2C3;
		constexpr std::uint16_t display_id = 1031;
		constexpr std::int16_t tile_x = 132;
		constexpr std::int16_t tile_y = 38;
		constexpr std::uint8_t mailbox_range = 3;
		constexpr std::uint32_t second_type = 608;
		constexpr std::uint8_t widest_range = 30;

		// 1. THE IDS: 0x00F9..0x00FC as agreed, none in the inter-server block; resource 8 below the loc slices.
		check(static_cast<std::uint16_t>(net::message_id::object_interact_request) == 0x00F9 &&
		          static_cast<std::uint16_t>(net::message_id::object_dialog_open) == 0x00FA &&
		          static_cast<std::uint16_t>(net::message_id::object_dialog_close_request) == 0x00FB &&
		          static_cast<std::uint16_t>(net::message_id::object_dialog_end) == 0x00FC &&
		          !net::is_interserver_message(net::message_id::object_interact_request) &&
		          !net::is_interserver_message(net::message_id::object_dialog_end) &&
		          static_cast<std::uint16_t>(net::cache_resource::gameobject_interactions) == 8 &&
		          !net::is_localized_cache_resource(net::cache_resource::gameobject_interactions) &&
		          static_cast<std::uint16_t>(net::notice_code::wrong_faction) == 24 &&
		          static_cast<std::uint16_t>(net::notice_code::item_required) == 25,
		      "object wire: ids 0x00F9-0x00FC, cache resource 8, notice codes 24 and 25");

		// 2. object_appeared: the catalog id appended LAST, so the old fields keep their offsets.
		net::object_appeared appeared;
		appeared.object_id = object_id;
		appeared.display_id = display_id;
		appeared.x = tile_x;
		appeared.y = tile_y;
		appeared.gameobject_id = gameobject_id;
		appeared.felled = 1;
		const net::message appeared_message = appeared.serialize();
		const std::optional<net::object_appeared> appeared_back = net::object_appeared::deserialize(appeared_message);
		bool tail_is_type = appeared_message.payload.size() == appeared_bytes;
		for (std::size_t byte = 0; tail_is_type && byte < u32_bytes; ++byte)
		{
			tail_is_type = appeared_message.payload[gameobject_id_at + byte] ==
			               ((gameobject_id >> (byte * hb::shared::units::bits_per_byte)) & low_byte_mask);
		}
		check(tail_is_type && appeared_back.has_value() && appeared_back->object_id == object_id &&
		          appeared_back->display_id == display_id && appeared_back->x == tile_x && appeared_back->y == tile_y &&
		          appeared_back->gameobject_id == gameobject_id && appeared_back->felled == 1,
		      "object wire: object_appeared is 17 bytes, the u32 gameobject_id then the felled u8, and round-trips");

		// 3. THE FOUR MESSAGES: sizes and round trips.
		const net::message request_message = net::object_interact_request{.object_id = object_id}.serialize();
		const std::optional<net::object_interact_request> request_back =
			net::object_interact_request::deserialize(request_message);
		const net::object_dialog_open open{
			.object_id = object_id, .dialog_kind = static_cast<std::uint8_t>(game::gameobject_dialog_kind::mailbox)};
		const net::message open_message = open.serialize();
		const std::optional<net::object_dialog_open> open_back = net::object_dialog_open::deserialize(open_message);
		const net::message close_message = net::object_dialog_close_request{.object_id = object_id}.serialize();
		const std::optional<net::object_dialog_close_request> close_back =
			net::object_dialog_close_request::deserialize(close_message);
		const net::object_dialog_end end{
			.object_id = object_id, .reason = static_cast<std::uint8_t>(net::object_dialog_end_reason::out_of_range)};
		const net::message end_message = end.serialize();
		const std::optional<net::object_dialog_end> end_back = net::object_dialog_end::deserialize(end_message);
		check(request_message.payload.size() == id_only_bytes && request_back.has_value() &&
		          request_back->object_id == object_id && close_message.payload.size() == id_only_bytes &&
		          close_back.has_value() && close_back->object_id == object_id,
		      "object wire: object_interact_request and object_dialog_close_request are 6 bytes and round-trip");
		check(open_message.payload.size() == id_and_byte_bytes && open_back.has_value() &&
		          open_back->object_id == object_id && open_back->dialog_kind == open.dialog_kind &&
		          end_message.payload.size() == id_and_byte_bytes && end_back.has_value() &&
		          end_back->object_id == object_id && end_back->reason == end.reason,
		      "object wire: object_dialog_open and object_dialog_end are 7 bytes and round-trip");

		// 4. THE CACHE BLOB: a u16 count, then 11-byte rows; a truncated blob parses as nothing.
		const auto dialog_action = static_cast<std::uint8_t>(game::gameobject_action::dialog);
		const auto strike_action = static_cast<std::uint8_t>(game::gameobject_action::strike);
		const auto mailbox_kind = static_cast<std::uint8_t>(game::gameobject_dialog_kind::mailbox);
		constexpr std::uint8_t strike_profession = 1;
		constexpr std::uint8_t tool_type = 8;
		constexpr std::uint8_t tool_sub_type = 16;
		constexpr std::uint16_t strike_skill = 300; // above a byte: the u16 must carry it whole
		const std::vector<net::gameobject_interaction_cache_row> rows = {
			{.gameobject_id = gameobject_id, .use_range = mailbox_range, .action = dialog_action,
			 .action_kind = mailbox_kind},
			{.gameobject_id = second_type, .use_range = widest_range, .action = strike_action,
			 .action_kind = strike_profession, .required_item_type = tool_type, .required_item_sub_type = tool_sub_type,
			 .required_skill = strike_skill, .display_id = campfire_art_id, .color_id = rock_color_id}};
		const std::vector<std::uint8_t> blob = net::serialize_gameobject_interactions_blob(rows);
		const std::vector<net::gameobject_interaction_cache_row> parsed = net::parse_gameobject_interactions_blob(blob);
		const std::vector<std::uint8_t> truncated(blob.begin(), blob.end() - 1);
		std::vector<std::uint8_t> trailing = blob;
		trailing.push_back(0); // one stray byte past the last row
		// the layout from before the art id: the same rows without their last two bytes, which read display_id 0
		std::vector<std::uint8_t> old_blob(blob.begin(), blob.begin() + u16_bytes);
		for (std::size_t row_at = 0; row_at < rows.size(); ++row_at)
		{
			const auto row_begin = blob.begin() + u16_bytes + static_cast<std::ptrdiff_t>(row_at * blob_row_bytes);
			old_blob.insert(old_blob.end(), row_begin, row_begin + static_cast<std::ptrdiff_t>(old_blob_row_bytes));
		}
		// the layout from before the colour: the same rows without their last two bytes, which read color_id 0
		std::vector<std::uint8_t> display_blob(blob.begin(), blob.begin() + u16_bytes);
		for (std::size_t row_at = 0; row_at < rows.size(); ++row_at)
		{
			const auto row_begin = blob.begin() + u16_bytes + static_cast<std::ptrdiff_t>(row_at * blob_row_bytes);
			display_blob.insert(display_blob.end(), row_begin,
			                    row_begin + static_cast<std::ptrdiff_t>(display_blob_row_bytes));
		}
		const std::vector<net::gameobject_interaction_cache_row> display_parsed =
			net::parse_gameobject_interactions_blob(display_blob);
		check(parsed.size() == rows.size() && parsed[1].color_id == rock_color_id && parsed[0].color_id == 0 &&
		          display_parsed.size() == rows.size() && display_parsed[1].display_id == campfire_art_id &&
		          display_parsed[1].color_id == 0,
		      "object wire: the gameobject_interactions color_id rides after display_id, and a blob from before it reads 0");
		const std::vector<net::gameobject_interaction_cache_row> old_parsed =
			net::parse_gameobject_interactions_blob(old_blob);
		check(old_parsed.size() == rows.size() && old_parsed[1].required_skill == strike_skill &&
		          old_parsed[1].display_id == 0 && parsed[1].display_id == campfire_art_id && parsed[0].display_id == 0,
		      "object wire: the gameobject_interactions display_id rides last on a row, and a blob from before it reads 0");
		check(blob.size() == u16_bytes + rows.size() * blob_row_bytes && parsed.size() == rows.size() &&
		          parsed[0].gameobject_id == gameobject_id && parsed[0].use_range == mailbox_range &&
		          parsed[0].action == dialog_action && parsed[0].action_kind == mailbox_kind &&
		          parsed[1].gameobject_id == second_type && parsed[1].use_range == widest_range &&
		          parsed[1].action == strike_action && parsed[1].action_kind == strike_profession &&
		          parsed[1].required_item_type == tool_type && parsed[1].required_item_sub_type == tool_sub_type &&
		          parsed[1].required_skill == strike_skill && parsed[0].required_skill == 0 &&
		          blob[u16_bytes + action_kind_at] == mailbox_kind &&
		          net::parse_gameobject_interactions_blob(truncated).empty() &&
		          net::parse_gameobject_interactions_blob(trailing).empty(),
		      "object wire: the gameobject_interactions blob (15-byte rows, the strike gates appended) round-trips, and a "
		      "truncated one or one with trailing bytes parses as nothing");
		return check.ok();
	}

	bool world_runtime::self_test_object_use_refusal()
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr int range = 3;
		constexpr int min_level = 10;
		constexpr std::int64_t key_item = 7;
		constexpr double now = 100.0;
		constexpr double later = 130.0;

		gameobject_use_rule open_rule;
		open_rule.use_range = range;
		object_use_input input;
		input.now = now;

		// 1. RANGE is Chebyshev and inclusive: the edge and its diagonal open, one tile past refuses.
		input.distance = range;
		const bool at_edge = !object_use_refusal(open_rule, input).has_value();
		input.distance = game::chebyshev_distance(0, 0, range, range);
		const bool diagonal = !object_use_refusal(open_rule, input).has_value();
		input.distance = range + 1;
		check(at_edge && diagonal && object_use_refusal(open_rule, input) == net::notice_code::too_far,
		      "object use: range 3 opens at 3 and at (3,3), and refuses at 4 with too_far");

		// 2. "NONE": no faction, no item, level 1 and no cooldown admit any player, whatever it carries.
		input.distance = range;
		input.level = 1;
		input.faction = game::faction::elvine;
		input.carries_required_item = false;
		input.ready_at = 0.0;
		check(!object_use_refusal(open_rule, input).has_value(),
		      "object use: a rule with no requirements opens for any faction and level, carrying nothing");

		// 3. EACH GATE ALONE.
		gameobject_use_rule gated = open_rule;
		gated.min_level = min_level;
		gated.faction = game::faction::aresden;
		gated.required_item_id = key_item;
		object_use_input met = input;
		met.level = min_level;
		met.faction = game::faction::aresden;
		met.carries_required_item = true;
		object_use_input low = met;
		low.level = min_level - 1;
		object_use_input foreign = met;
		foreign.faction = game::faction::elvine;
		object_use_input empty_handed = met;
		empty_handed.carries_required_item = false;
		object_use_input cooling = met;
		cooling.ready_at = later;
		object_use_input cooled = met;
		cooled.now = later;
		cooled.ready_at = later;
		check(!object_use_refusal(gated, met).has_value() &&
		          object_use_refusal(gated, low) == net::notice_code::level_too_low &&
		          object_use_refusal(gated, foreign) == net::notice_code::wrong_faction &&
		          object_use_refusal(gated, empty_handed) == net::notice_code::item_required &&
		          object_use_refusal(gated, cooling) == net::notice_code::on_cooldown &&
		          !object_use_refusal(gated, cooled).has_value(),
		      "object use: level, faction, item and cooldown each refuse alone, and the cooldown ends at its time");

		// 4. THE ORDER: range -> level -> faction -> item -> cooldown, so the first unmet one is the message.
		object_use_input everything_wrong = cooling;
		everything_wrong.distance = range + 1;
		everything_wrong.level = 1;
		everything_wrong.faction = game::faction::traveler;
		everything_wrong.carries_required_item = false;
		object_use_input from_level = everything_wrong;
		from_level.distance = range;
		object_use_input from_faction = from_level;
		from_faction.level = min_level;
		object_use_input from_item = from_faction;
		from_item.faction = game::faction::aresden;
		check(object_use_refusal(gated, everything_wrong) == net::notice_code::too_far &&
		          object_use_refusal(gated, from_level) == net::notice_code::level_too_low &&
		          object_use_refusal(gated, from_faction) == net::notice_code::wrong_faction &&
		          object_use_refusal(gated, from_item) == net::notice_code::item_required,
		      "object use: the first unmet check wins, range -> level -> faction -> item -> cooldown");

		// 5. CARRYING: in the bag or worn counts; in storage or an empty row does not.
		client_session holder{net::connection(net::tcp_socket{}), false, 0, 0, std::string{}, game::player{}, 0.0};
		const auto hold = [&holder](std::int64_t item_id, std::uint32_t quantity, game::item_location location)
		{
			net::inventory_item row;
			row.item_id = static_cast<std::uint32_t>(item_id);
			row.quantity = quantity;
			row.location = static_cast<std::uint8_t>(location);
			holder.inventory.push_back(row);
		};
		hold(key_item, 1, game::item_location::storage);
		hold(key_item, 0, game::item_location::inventory);
		const bool stored_only = carries_item(holder, key_item);
		hold(key_item, 1, game::item_location::equipped);
		const bool worn = carries_item(holder, key_item);
		holder.inventory.clear();
		hold(key_item, 1, game::item_location::inventory);
		check(!stored_only && worn && carries_item(holder, key_item) && !carries_item(holder, key_item + 1),
		      "object use: a required item counts in the bag or worn, never in storage or as an empty row");
		return check.ok();
	}

	bool world_runtime::self_test_object_dialog(hb::shared::db::database& world, map_service& maps)
	{
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr std::uint32_t player_id = 71;
		constexpr std::int64_t player_character = 171;
		constexpr std::uint32_t never_streamed_id = 0x7FFFFFFF;
		constexpr double now = 10.0;
		constexpr int whole_map_radius = std::numeric_limits<int>::max();

		// 1. A PLACED INTERACTIVE OBJECT on the self-test's world (the mailboxes, world data 0009).
		std::optional<map_identity> object_map;
		map_object_instance object;
		const gameobject_definition* definition = nullptr;
		for (const map_identity& identity : maps.loaded_maps())
		{
			std::vector<map_object_instance> placed;
			maps.objects_in_interest(identity.id, 0, 0, whole_map_radius, placed);
			for (const map_object_instance& candidate : placed)
			{
				const gameobject_definition* type = maps.gameobject_of(candidate.gameobject_id);
				if (type != nullptr && type->interactive())
				{
					object_map = identity;
					object = candidate;
					definition = type;
					break;
				}
			}
			if (object_map.has_value())
			{
				break;
			}
		}
		if (!object_map.has_value())
		{
			log::warning("object dialog self-test: no interactive object is placed in this world (world data 0009 "
			             "not applied?) - SKIPPED");
			return check.ok();
		}
		self_test_rig rig(world, maps);
		check(rig.loaded, "object dialog: the catalogs load");
		if (!rig.loaded)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const int range = definition->use_rule->use_range;
		sim.m_clients.reserve(1); // the session is held by reference below
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, *object_map, object.x + range, object.y);
		const auto mark = [&player]() { return player.conn.queued_bytes().size(); };
		const auto sent_since = [&player](std::size_t from)
		{
			std::vector<net::message_id> ids;
			for (const net::message& one : self_test_queued_messages(player, from))
			{
				if (const std::optional<net::message_id> id = net::peek_message_id(one))
				{
					ids.push_back(*id);
				}
			}
			return ids;
		};
		const auto last_of_kind = [&player](std::size_t from, net::message_id kind) -> std::optional<net::message>
		{
			std::optional<net::message> found;
			for (const net::message& one : self_test_queued_messages(player, from))
			{
				if (net::peek_message_id(one) == kind)
				{
					found = one;
				}
			}
			return found;
		};
		const net::object_interact_request use{.object_id = object.object_id};

		// 2. STREAMED with its catalog type.
		std::size_t from = mark();
		sim.stream_objects(player);
		bool streamed_with_type = false;
		for (const net::message& one : self_test_queued_messages(player, from))
		{
			const std::optional<net::object_appeared> appeared = net::object_appeared::deserialize(one);
			streamed_with_type = streamed_with_type ||
			                     (appeared.has_value() && appeared->object_id == object.object_id &&
			                      appeared->gameobject_id == static_cast<std::uint32_t>(object.gameobject_id));
		}
		check(streamed_with_type, "object dialog: object_appeared carries the placement's catalog type");

		// 3. OPENS at exactly use_range.
		from = mark();
		sim.handle_object_interact(player, use, now);
		const std::optional<net::message> opened = last_of_kind(from, net::message_id::object_dialog_open);
		const std::optional<net::object_dialog_open> open =
			opened.has_value() ? net::object_dialog_open::deserialize(*opened) : std::nullopt;
		check(open.has_value() && open->object_id == object.object_id &&
		          open->dialog_kind == static_cast<std::uint8_t>(*definition->dialog) &&
		          player.dialog_object_id == object.object_id,
		      "object dialog: a request at exactly use_range opens the type's dialog");

		// 4. CLOSE: a close naming another object is ignored; the open one is answered with end(closed).
		from = mark();
		sim.handle_object_dialog_close(player, net::object_dialog_close_request{.object_id = object.object_id + 1});
		const bool other_ignored = sent_since(from).empty() && player.dialog_object_id == object.object_id;
		sim.handle_object_dialog_close(player, net::object_dialog_close_request{.object_id = object.object_id});
		const std::optional<net::message> closed = last_of_kind(from, net::message_id::object_dialog_end);
		const std::optional<net::object_dialog_end> close_end =
			closed.has_value() ? net::object_dialog_end::deserialize(*closed) : std::nullopt;
		check(other_ignored && close_end.has_value() &&
		          close_end->reason == static_cast<std::uint8_t>(net::object_dialog_end_reason::closed) &&
		          player.dialog_object_id == 0,
		      "object dialog: a close for another object is ignored, the open one ends with reason closed");

		// 5. ONE TILE OUT is refused with too_far, and nothing opens.
		sim.self_test_place(player, object.x + range + 1, object.y);
		from = mark();
		sim.handle_object_interact(player, use, now);
		const std::optional<net::message> notice = last_of_kind(from, net::message_id::action_notice);
		const std::optional<net::action_notice> refused =
			notice.has_value() ? net::action_notice::deserialize(*notice) : std::nullopt;
		check(refused.has_value() && refused->code == static_cast<std::uint16_t>(net::notice_code::too_far) &&
		          !last_of_kind(from, net::message_id::object_dialog_open).has_value() && player.dialog_object_id == 0,
		      "object dialog: one tile past use_range is refused with too_far and opens nothing");

		// 6. WALKING AWAY: opened at the edge, a step out ends it with reason out_of_range; staying in keeps it.
		sim.self_test_place(player, object.x + range, object.y);
		sim.handle_object_interact(player, use, now);
		from = mark();
		sim.enforce_object_dialog_range(player);
		const bool kept_in_range = sent_since(from).empty() && player.dialog_object_id == object.object_id;
		sim.self_test_place(player, object.x + range + 1, object.y);
		sim.enforce_object_dialog_range(player);
		const std::optional<net::message> walked = last_of_kind(from, net::message_id::object_dialog_end);
		const std::optional<net::object_dialog_end> walk_end =
			walked.has_value() ? net::object_dialog_end::deserialize(*walked) : std::nullopt;
		check(kept_in_range && walk_end.has_value() && walk_end->object_id == object.object_id &&
		          walk_end->reason == static_cast<std::uint8_t>(net::object_dialog_end_reason::out_of_range) &&
		          player.dialog_object_id == 0,
		      "object dialog: in range the window stays; a step past use_range ends it with reason out_of_range");

		// 7. RE-OPENING the open object sends no end; stale ids and a corpse are dropped without a reply.
		sim.self_test_place(player, object.x + range, object.y);
		sim.handle_object_interact(player, use, now);
		from = mark();
		sim.handle_object_interact(player, use, now);
		const std::vector<net::message_id> reopened = sent_since(from);
		from = mark();
		sim.handle_object_interact(player, net::object_interact_request{.object_id = never_streamed_id}, now);
		player.dead = true;
		sim.handle_object_interact(player, use, now);
		player.dead = false;
		check(reopened.size() == 1 && reopened[0] == net::message_id::object_dialog_open && sent_since(from).empty(),
		      "object dialog: re-opening the open object sends only the open; an unknown id and a corpse get nothing");
		return check.ok();
	}

	bool world_runtime::self_test_shop_sell_refusals(hb::shared::db::database& world, map_service& maps)
	{
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr std::uint32_t player_id = 72;
		constexpr std::int64_t player_character = 172;
		constexpr std::uint32_t keeper_guid = creature_guid_base + 72;
		constexpr std::uint64_t never_owned_row_id = 0x7FFFFFFF;
		constexpr std::uint64_t coin_row_id = 0x7FFFFFF0;
		constexpr double now = 10.0;

		// A map with an initial point and a passable tile beside it for the shopkeeper.
		std::optional<map_identity> shop_map;
		spawn_point stand{};
		hb::shared::game::tile_coord keeper_tile{};
		for (const map_identity& identity : maps.loaded_maps())
		{
			const hb::shared::game::map_data* data = maps.map_of(identity.id);
			const std::vector<spawn_point> points = maps.spawn_points_of(identity.id);
			if (data == nullptr || points.empty())
			{
				continue;
			}
			for (const hb::shared::game::tile_coord beside : {hb::shared::game::tile_coord{points[0].x + 1, points[0].y},
			                                                   hb::shared::game::tile_coord{points[0].x, points[0].y + 1}})
			{
				if (!shop_map.has_value() && data->is_passable(beside.x, beside.y))
				{
					shop_map = identity;
					stand = points[0];
					keeper_tile = beside;
				}
			}
			if (shop_map.has_value())
			{
				break;
			}
		}
		// A shop that buys, and a currency item to offer it.
		std::int64_t shop_id = 0;
		for (const hb::shared::db::row_set::row_view row : world.select_rows("shops", {"id", "can_sell"}, {}))
		{
			if (shop_id == 0 && row.int64(1) != 0)
			{
				shop_id = row.int64(0);
			}
		}
		std::int64_t coin_item_id = 0;
		for (const hb::shared::db::row_set::row_view row : world.select_rows("items", {"id", "item_type"}, {}))
		{
			if (coin_item_id == 0 && row.int64(1) == static_cast<std::int64_t>(hb::shared::game::item_type::currency))
			{
				coin_item_id = row.int64(0);
			}
		}
		if (!shop_map.has_value() || shop_id == 0 || coin_item_id == 0)
		{
			log::warning("shop sell self-test: no map with a free tile beside its initial point, no buying shop or no "
			             "currency item in this world - SKIPPED");
			return check.ok();
		}
		self_test_rig rig(world, maps);
		check(rig.loaded, "shop sell: the catalogs load");
		if (!rig.loaded)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		sim.m_clients.reserve(1); // the session is held by reference below
		client_session& player = sim.self_test_enter_player(player_id, player_character, *shop_map, stand.x, stand.y);
		const auto sent_since = [&player](std::size_t from) { return self_test_queued_messages(player, from); };
		const auto notice_in = [](const std::vector<net::message>& sent) -> std::optional<net::notice_code>
		{
			for (const net::message& one : sent)
			{
				if (net::peek_message_id(one) != net::message_id::action_notice)
				{
					continue;
				}
				if (const std::optional<net::action_notice> notice = net::action_notice::deserialize(one))
				{
					return static_cast<net::notice_code>(notice->code);
				}
			}
			return std::nullopt;
		};
		const net::shop_sell_request unknown_item{.npc_guid = keeper_guid, .row_id = never_owned_row_id, .quantity = 1};

		// 1. NO SHOP OPEN: the client's stale window with that keeper is closed, and nothing else is said.
		std::size_t from = player.conn.queued_bytes().size();
		sim.handle_shop_sell(player, unknown_item);
		const std::vector<net::message> stale = sent_since(from);
		const std::optional<net::npc_interact_end> closed =
			stale.size() == 1 && net::peek_message_id(stale[0]) == net::message_id::npc_interact_end
				? net::npc_interact_end::deserialize(stale[0])
				: std::nullopt;
		check(closed.has_value() && closed->npc_guid == keeper_guid,
		      "shop sell: a sale with no shop open closes the client's stale shop window with that keeper");

		// The shop opened with a keeper beside the player.
		npc keeper = self_test_creature(keeper_guid, shop_map->id, keeper_tile.x, keeper_tile.y);
		static_cast<void>(sim.add_npc(std::move(keeper), now));
		player.talk_npc_guid = keeper_guid;
		player.shop_id = static_cast<std::uint32_t>(shop_id);

		// 2. AN ITEM NOT IN THE BAG is answered item_gone.
		from = player.conn.queued_bytes().size();
		sim.handle_shop_sell(player, unknown_item);
		check(notice_in(sent_since(from)) == net::notice_code::item_gone,
		      "shop sell: an item that is not in the bag is refused with item_gone");

		// 3. CURRENCY is answered not_sellable, and stays in the bag.
		net::inventory_item coin;
		coin.id = coin_row_id;
		coin.item_id = static_cast<std::uint32_t>(coin_item_id);
		coin.quantity = 1;
		coin.location = static_cast<std::uint8_t>(location_inventory);
		player.inventory.push_back(coin);
		from = player.conn.queued_bytes().size();
		sim.handle_shop_sell(player, net::shop_sell_request{.npc_guid = keeper_guid, .row_id = coin_row_id, .quantity = 1});
		check(notice_in(sent_since(from)) == net::notice_code::not_sellable &&
		          sim.find_inventory_item(player, coin_row_id) != player.inventory.end(),
		      "shop sell: currency is refused with not_sellable and kept");

		// 4. A DEAD SELLER gets nothing: the death screen is the answer.
		player.dead = true;
		from = player.conn.queued_bytes().size();
		sim.handle_shop_sell(player, net::shop_sell_request{.npc_guid = keeper_guid, .row_id = coin_row_id, .quantity = 1});
		player.dead = false;
		check(sent_since(from).empty() && sim.find_inventory_item(player, coin_row_id) != player.inventory.end(),
		      "shop sell: a dead seller is refused without a notice and keeps the item");
		return check.ok();
	}

	bool world_runtime::self_test_spawn_tile_pick(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr int side = 40;
		constexpr int anchor = 20;
		constexpr int open_x = 33;
		constexpr int open_y = 7;
		constexpr int picks = 25;

		self_test_rig rig(world, maps);
		check(rig.loaded, "spawn tile pick: the catalogs load");
		if (!rig.loaded)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;

		// A walled rectangle with one usable tile far from its blocked anchor: 1 in 1600 per random roll.
		game::map_data walled;
		walled.width = side;
		walled.height = side;
		walled.tile_id.assign(static_cast<std::size_t>(side * side), 0);
		walled.attributes.assign(static_cast<std::size_t>(side * side), game::map_flags::blocked);
		walled.attributes[walled.index(open_x, open_y)] = game::map_flags::none;
		creature_spawn_def spawn;
		spawn.map_id = no_map_id; // no loaded map: nothing occupies its tiles
		spawn.point_x = anchor;
		spawn.point_y = anchor;
		spawn.range_x = 0;
		spawn.range_y = 0;
		spawn.range_width = side;
		spawn.range_height = side;

		bool every_pick_found_it = true;
		for (int pick = 0; pick < picks; ++pick)
		{
			const std::optional<game::tile_coord> tile = sim.pick_spawn_tile(spawn, walled);
			every_pick_found_it = every_pick_found_it && tile.has_value() && tile->x == open_x && tile->y == open_y;
		}
		check(every_pick_found_it,
		      "spawn tile pick: a rectangle whose random rolls miss still yields its one usable tile, every time");

		walled.attributes[walled.index(open_x, open_y)] = game::map_flags::blocked;
		check(!sim.pick_spawn_tile(spawn, walled).has_value(),
		      "spawn tile pick: a rectangle, anchor and rings with no usable tile yield nothing");
		return check.ok();
	}

	bool world_runtime::self_test_map_respawn(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr std::uint32_t player_id = 91;
		constexpr std::int64_t player_character = 191;
		constexpr double start = 1000.0; // past the sleep grace, as a server clock always is
		constexpr double short_of = 0.5; // a moment before a window ends
		constexpr double long_wait = 3600.0; // far longer than any respawn countdown
		constexpr double later_visit = 5000.0;
		constexpr double boot_visit = 9000.0;
		constexpr int boot_case_least_limit = 2; // two die before case 5, and one must still stand asleep
		constexpr creature_tuning defaults{};

		// THE RULE AND ITS DIALS (user, 2026-10-07; boot window extended 2026-10-08).
		check(defaults.spawn_active_seconds == 60.0 && defaults.boot_spawn_window_seconds == 180.0,
		      "map respawn: the fresh-spawn window defaults to 60 s, the boot window to 180 s (3 minutes)");

		self_test_rig rig(world, maps);
		check(rig.loaded, "map respawn: the catalogs load");
		if (!rig.loaded)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		sim.m_clients.reserve(1);
		check(!sim.map_respawns(no_map_id, false, start) && sim.map_respawns(no_map_id, true, start),
		      "map respawn: outside the boot window only a map with a player respawns");

		// A spawn whose whole search area sits beyond the activation radius of a far corner of its map.
		const creature_spawn_def* chosen = nullptr;
		const game::map_data* chosen_map = nullptr;
		game::tile_coord far_corner{};
		for (const creature_spawn_def& spawn : rig.creatures.spawns())
		{
			const game::map_data* map = maps.map_of(spawn.map_id);
			// its longest countdown must end inside the boot window, or case 5 has nothing to see
			const double longest_countdown = respawn_delay_seconds(spawn.respawn_delay_ms + defaults.respawn_jitter_ms,
			                                                       defaults.respawn_rate_factor);
			if (map == nullptr || spawn.spawn_limit < boot_case_least_limit || longest_countdown >= defaults.boot_spawn_window_seconds)
			{
				continue;
			}
			const game::tile_coord corner{spawn.point_x < map->width / 2 ? map->width - 1 : 0,
			                              spawn.point_y < map->height / 2 ? map->height - 1 : 0};
			const int reach = std::max(spawn.range_width, spawn.range_height) + npc_spawn_search_radius;
			if (game::chebyshev_distance(corner.x, corner.y, spawn.point_x, spawn.point_y) >
			    sim.m_npc_activation_radius_tiles + reach)
			{
				chosen = &spawn;
				chosen_map = map;
				far_corner = corner;
				break;
			}
		}
		std::optional<map_identity> identity;
		for (const map_identity& loaded : maps.loaded_maps())
		{
			if (chosen != nullptr && loaded.id == chosen->map_id)
			{
				identity = loaded;
			}
		}
		if (chosen == nullptr || !identity)
		{
			log::warning("map respawn self-test: no loaded spawn lies far enough from a map corner - SKIPPED");
			return check.ok();
		}
		const creature_spawn_def& spawn = *chosen;
		const auto alive = [&sim, &spawn]()
		{
			return sim.m_alive_per_spawn[spawn.id];
		};
		// One respawn pass at `now`, as the run loop makes it.
		const auto pass = [&sim](double now)
		{
			sim.m_now_seconds = now;
			sim.respawn_creatures(now);
		};
		// The spawn's newest live creature at or past `from_guid`, or nullptr.
		const auto newest_since = [&sim, &spawn](std::uint32_t from_guid) -> npc*
		{
			npc* found = nullptr;
			for (std::uint32_t guid = from_guid; guid < sim.m_next_creature_guid; ++guid)
			{
				npc* candidate = sim.find_npc(guid);
				if (candidate != nullptr && candidate->spawn_id == spawn.id && !candidate->dead)
				{
					found = candidate;
				}
			}
			return found;
		};
		// Kills one live creature of the spawn; false when it has none.
		const auto kill_one = [&sim, &newest_since](double now)
		{
			npc* victim = newest_since(creature_guid_base);
			if (victim == nullptr)
			{
				return false;
			}
			sim.kill_creature(*victim, now);
			return true;
		};
		// The first pass starts the countdown, the second lands on its due moment; returns that moment.
		const auto run_out_countdown = [&sim, &spawn, &pass](double now)
		{
			pass(now);
			const auto timer = sim.m_spawn_respawn_time.find(spawn.id);
			const double due = timer != sim.m_spawn_respawn_time.end() ? timer->second : now;
			pass(due);
			return due;
		};
		// Puts the creature through the sleep gate at `now`, as the tick's sweep does.
		const auto sweep = [&sim](npc& subject, double now)
		{
			sim.m_sleep_ids.clear();
			if (creature_activity::may_sleep(subject, now, sim.m_creature_tuning.sleep_grace_seconds))
			{
				sim.m_sleep_ids.push_back(subject.entity.id());
			}
			sim.sleep_settled_creatures(now);
		};

		// The spawn at its cap, and a player standing in the far corner of its map.
		sim.m_now_seconds = start;
		bool placed = true;
		while (placed && alive() < spawn.spawn_limit)
		{
			placed = sim.spawn_one(spawn, *chosen_map) != nullptr;
		}
		check(alive() == spawn.spawn_limit, "map respawn: the spawn fills to its cap");
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, *identity, far_corner.x, far_corner.y);

		// 1. A DEATH ON A PLAYER'S MAP RESPAWNS, FAR FROM THE PLAYER, AND THE NEWCOMER IS ACTIVE FOR ITS WINDOW.
		check(kill_one(start), "map respawn: a creature of the spawn dies");
		const std::uint32_t before_respawn = sim.m_next_creature_guid;
		const double born = run_out_countdown(start);
		npc* fresh = newest_since(before_respawn);
		check(alive() == spawn.spawn_limit && fresh != nullptr,
		      "map respawn: a death on a map with a player respawns when the countdown runs out");
		if (fresh == nullptr)
		{
			return check.ok();
		}
		check(game::chebyshev_distance(fresh->entity.tile_x(), fresh->entity.tile_y(), far_corner.x, far_corner.y) >
		          sim.m_npc_activation_radius_tiles,
		      "map respawn: the newcomer is born beyond every player's activation radius");
		check(fresh->awake && fresh->active_until_seconds == born + defaults.spawn_active_seconds,
		      "map respawn: born unseen, it is awake for the fresh-spawn window");

		// 2. THE WINDOW ENDS OUT OF VIEW: IT FREEZES.
		sweep(*fresh, born + defaults.spawn_active_seconds - short_of);
		check(fresh->awake, "map respawn: inside its window an unseen newcomer keeps simulating");
		sweep(*fresh, born + defaults.spawn_active_seconds);
		check(!fresh->awake, "map respawn: its window over and no player in range, it freezes");

		// 3. IN VIEW IT STAYS ACTIVE, PAST ITS WINDOW AND PAST THE GRACE.
		const double seen_at = born + defaults.spawn_active_seconds + short_of;
		sim.self_test_place(player, fresh->entity.tile_x() + 1, fresh->entity.tile_y());
		sim.wake_creatures_near(player, seen_at);
		check(fresh->awake, "map respawn: a player coming near wakes it");
		const double long_after = seen_at + long_wait;
		sweep(*fresh, long_after);
		check(fresh->awake && fresh->last_player_near_seconds == long_after,
		      "map respawn: a creature with a player in range never freezes");
		sim.self_test_place(player, far_corner.x, far_corner.y);

		// 4. AN EMPTY MAP DOES NOT RESPAWN, HOWEVER LONG IT WAITS.
		player.entered = false;
		sim.sync_tile(player);
		check(kill_one(later_visit), "map respawn: another creature of the spawn dies");
		pass(later_visit);
		pass(later_visit + long_wait);
		check(alive() == spawn.spawn_limit - 1 && !sim.m_spawn_respawn_time.contains(spawn.id),
		      "map respawn: a map with no player starts no countdown and respawns nothing");

		// 5. THE BOOT WINDOW: EVERY CREATURE PLACED AT BOOT SIMULATES, EVERY MAP RESPAWNS, AND BOTH STOP WHEN IT CLOSES.
		// One live creature of the spawn, put to sleep as a boot places them all (case 3's visit woke its neighbours).
		std::uint32_t boot_placed_id = 0;
		for (std::uint32_t guid = creature_guid_base; guid < sim.m_next_creature_guid && boot_placed_id == 0; ++guid)
		{
			npc* candidate = sim.find_npc(guid);
			if (candidate != nullptr && candidate->spawn_id == spawn.id && !candidate->dead)
			{
				sim.m_activity.put_to_sleep(*candidate);
				boot_placed_id = guid;
			}
		}
		std::size_t live_before_boot = 0;
		for (const npc& subject : sim.m_npcs)
		{
			live_before_boot += subject.dead ? 0 : 1;
		}
		sim.open_boot_window(boot_visit);
		// HB-0647: the spawn's map opens at its own round's start, with the full window from there.
		const auto round_start = sim.m_boot_map_start_seconds.find(spawn.map_id);
		check(round_start != sim.m_boot_map_start_seconds.end() && round_start->second >= boot_visit,
		      "map respawn: the boot rounds give the spawn's map a start");
		const double map_start = round_start != sim.m_boot_map_start_seconds.end() ? round_start->second : boot_visit;
		const double window_end = map_start + defaults.boot_spawn_window_seconds;
		npc* boot_placed = sim.find_npc(boot_placed_id);
		if (map_start > boot_visit)
		{
			check(boot_placed != nullptr && !boot_placed->awake && !sim.map_respawns(spawn.map_id, false, boot_visit),
			      "map respawn: before its boot round a map stays asleep and does not respawn");
		}
		sim.wake_boot_rounds(map_start);
		boot_placed = sim.find_npc(boot_placed_id);
		check(boot_placed != nullptr && boot_placed->awake && boot_placed->active_until_seconds == window_end,
		      "map respawn: a creature placed at boot is awake, unseen, until its round's window closes");
		check(sim.m_boot_spawn_window_end_seconds >= window_end && sim.boot_window_end_of(spawn.map_id, map_start) == window_end &&
		          sim.map_respawns(spawn.map_id, false, window_end - short_of) &&
		          !sim.map_respawns(spawn.map_id, false, window_end),
		      "map respawn: the boot window opens a map until its round's end and no longer");
		const std::uint32_t before_boot = sim.m_next_creature_guid;
		const double boot_born = run_out_countdown(map_start);
		npc* boot_fresh = newest_since(before_boot);
		check(boot_born < window_end && alive() == spawn.spawn_limit && boot_fresh != nullptr,
		      "map respawn: inside the boot window a map with no player respawns");
		if (boot_fresh == nullptr)
		{
			return check.ok();
		}

		// 6. ITS UNSEEN NEWCOMER FREEZES WHEN THE WINDOW CLOSES, WITH NO WINDOW OF ITS OWN BEYOND IT.
		check(boot_fresh->awake && boot_fresh->active_until_seconds == window_end,
		      "map respawn: a creature born in the boot window on an empty map is active until the window closes");
		sweep(*boot_fresh, window_end - short_of);
		check(boot_fresh->awake, "map respawn: before the boot window closes it keeps simulating");
		sweep(*boot_fresh, window_end);
		check(!boot_fresh->awake, "map respawn: unseen when the boot window closes, it freezes");
		boot_placed = sim.find_npc(boot_placed_id);
		if (boot_placed != nullptr)
		{
			sweep(*boot_placed, window_end - short_of);
			const bool awake_inside = boot_placed->awake;
			sweep(*boot_placed, window_end);
			check(awake_inside && !boot_placed->awake,
			      "map respawn: the boot-placed creature simulates to the window's end, then freezes unseen");
		}
		check(kill_one(window_end), "map respawn: a creature dies after the boot window");
		pass(window_end);
		pass(window_end + long_wait);
		check(alive() == spawn.spawn_limit - 1,
		      "map respawn: once the boot window closes a map with no player respawns nothing");

		// 7. THE BOOT ROUNDS (HB-0647): ORDER, SPACING, ONE ROUND PER MAP, EVERY CREATURE WOKEN ONCE.
		sim.wake_boot_rounds(sim.m_boot_spawn_window_end_seconds);
		const std::vector<boot_round>& rounds = sim.m_boot_rounds;
		const auto home = [&sim](std::int64_t map_id)
		{
			return map_id == sim.m_starting_map_id || map_id == sim.m_aresden_home_map_id ||
			       map_id == sim.m_elvine_home_map_id;
		};
		check(!rounds.empty() && sim.m_boot_next_round == rounds.size(), "boot rounds: every round has started");
		std::size_t woken = 0;
		std::size_t maps_in_rounds = 0;
		bool spaced = true;
		bool ordered = true;
		bool within_budget = true;
		std::int64_t last_later_map = no_map_id;
		int last_phase = 0;
		// The phase of a round's first map: 0 the homes, 1 the other towns, 2 the rest.
		const auto round_phase = [&sim, &home](const boot_round& round)
		{
			const std::int64_t first = round.map_ids.front();
			return home(first) ? 0 : (sim.town_of_map(first).has_value() ? 1 : 2);
		};
		for (std::size_t index = 0; index < rounds.size(); ++index)
		{
			const boot_round& round = rounds[index];
			woken += round.woken;
			maps_in_rounds += round.map_ids.size();
			spaced = spaced && round.start_seconds == boot_visit + static_cast<double>(index) * sim.boot_round_interval_seconds();
			within_budget = within_budget && (round.map_ids.size() == 1 || index < 2 ||
			                                  round.creatures <= boot_round_creature_budget);
			for (const std::int64_t map_id : round.map_ids)
			{
				const bool is_home = home(map_id);
				const bool is_town = !is_home && sim.town_of_map(map_id).has_value();
				const int phase = is_home ? 0 : (is_town ? 1 : 2);
				// Phases never go back, and a home or town round holds only its own kind (empty rounds are skipped).
				ordered = ordered && phase >= last_phase && (phase == 2 || round_phase(round) == phase);
				last_phase = phase;
				if (!is_home && !is_town)
				{
					ordered = ordered && map_id > last_later_map;
					last_later_map = map_id;
				}
			}
		}
		check(home(rounds.empty() ? no_map_id : rounds.front().map_ids.front()) && ordered,
		      "boot rounds: default and the two homes first, then the other town maps, then the rest by map id");
		check(spaced, "boot rounds: each round starts one interval after the one before");
		check(within_budget, "boot rounds: a later round keeps to its creature budget unless one map alone exceeds it");
		check(maps_in_rounds == sim.m_boot_map_start_seconds.size() && maps_in_rounds == maps.loaded_maps().size(),
		      "boot rounds: every loaded map sits in exactly one round");
		check(woken == live_before_boot && sim.m_boot_window_cost.activated == live_before_boot,
		      "boot rounds: every creature alive at boot is woken exactly once");
		sim.wake_boot_rounds(sim.m_boot_spawn_window_end_seconds + long_wait);
		check(sim.m_boot_window_cost.activated == live_before_boot, "boot rounds: a started round never wakes again");
		// A map added after the rounds were planned belongs to no round: as after the window, asleep until a player.
		constexpr std::int64_t late_map_id = 987654321;
		check(!sim.m_boot_map_start_seconds.contains(late_map_id) && !sim.map_respawns(late_map_id, false, boot_visit) &&
		          !sim.map_respawns(late_map_id, false, sim.m_boot_spawn_window_end_seconds - short_of) &&
		          sim.map_respawns(late_map_id, true, boot_visit) && sim.boot_window_end_of(late_map_id, boot_visit) == 0.0,
		      "boot rounds: a map outside every round behaves as after the window closes");
		const boot_round& last = rounds.back();
		const double last_end = last.start_seconds + defaults.boot_spawn_window_seconds;
		check(sim.m_boot_spawn_window_end_seconds == last_end,
		      "boot rounds: the boot window (and its hitch threshold) lasts until the last round's window ends");
		for (const npc& subject : sim.m_npcs)
		{
			if (!subject.dead && subject.map_id == last.map_ids.front() && subject.spawn_id != spawn.id)
			{
				check(subject.active_until_seconds == last_end,
				      "boot rounds: a last-round creature is active for the full window from its own round's start");
				break;
			}
		}
		return check.ok();
	}

	bool world_runtime::self_test_random_spawns(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr std::uint64_t roll_seed = 0x0391;
		constexpr std::string_view field_map = "middleland"; // big and open: every rule below has room on it
		constexpr std::uint32_t player_id = 92;
		constexpr std::int64_t player_character = 192;
		constexpr double start = 1000.0;
		constexpr double long_wait = 3600.0;
		constexpr int quick_respawn_ms = 1000;
		constexpr int weight_rolls = 20000;
		constexpr double weight_tolerance = 0.02; // about four standard deviations of the rarest member's share
		constexpr double whole_weight = 100.0;
		constexpr std::array<int, 4> town_weights{45, 45, 5, 5}; // the Aresden and Elvine lists
		constexpr int town_singles = 10;
		constexpr int group_rounds = 40;
		constexpr int roomy_limit = 100000; // never the binding cap where the cap is not what is tested
		constexpr int follower_least = 2;
		constexpr int follower_most = 4;
		constexpr int small_cap = 5;
		constexpr int four_strong_followers = 3; // a leader and three: four of the small cap's five
		constexpr int keep_away_tiles = 7;
		constexpr int beyond_any_map = 100000; // a distance no tile of any map can keep
		constexpr int one_follower = 1;
		constexpr creature_tuning defaults{};

		self_test_rig rig(world, maps);
		world_runtime& sim = *rig.sim;
		const std::optional<std::int64_t> map_id = maps.id_of(field_map);
		const game::map_data* map = map_id.has_value() ? maps.map_of(*map_id) : nullptr;
		check(rig.loaded, "random spawns: the catalogs load");
		if (!rig.loaded || map == nullptr)
		{
			log::warning("random spawns self-test: '{}' is not loaded - SKIPPED", field_map);
			return check.ok();
		}
		std::vector<int> kinds; // four distinct creatures to be the members
		for (const creature_spawn_def& spawn : rig.creatures.spawns())
		{
			if (kinds.size() < town_weights.size() && std::find(kinds.begin(), kinds.end(), spawn.creature_id) == kinds.end())
			{
				kinds.push_back(spawn.creature_id);
			}
		}
		if (kinds.size() < town_weights.size())
		{
			log::warning("random spawns self-test: fewer than {} creatures are spawned anywhere - SKIPPED",
			             town_weights.size());
			return check.ok();
		}
		sim.m_roll.seed(roll_seed);
		sim.m_clients.reserve(1);
		const map_identity field{*map_id, std::string(field_map)};
		// The map's own creature limit (HB-0416) is not what this test measures; its rule's cap is.
		rig.creatures.self_test_define_map_limit(field.id, roomy_limit);
		const auto rule_of = [&kinds, &town_weights, &field](int limit, int followers_min, int followers_max,
		                                                    int distance)
		{
			random_spawn_rule rule;
			rule.map_id = field.id;
			rule.spawn_limit = limit;
			rule.respawn_delay_ms = quick_respawn_ms;
			rule.min_player_distance_tiles = distance;
			for (std::size_t index = 0; index < town_weights.size(); ++index)
			{
				rule.members.push_back({kinds[index], town_weights[index], followers_min, followers_max});
			}
			return rule;
		};
		const auto is_kind = [&kinds](int creature_id)
		{
			return std::find(kinds.begin(), kinds.end(), creature_id) != kinds.end();
		};
		// The random spawns placed since `from_guid`.
		const auto placed_since = [&sim](std::uint32_t from_guid)
		{
			std::vector<npc*> placed;
			for (std::uint32_t guid = from_guid; guid < sim.m_next_creature_guid; ++guid)
			{
				npc* body = sim.find_npc(guid);
				if (body != nullptr && body->random_spawn && !body->dead)
				{
					placed.push_back(body);
				}
			}
			return placed;
		};

		// 1. THE WEIGHTS: each member's share of many rolls is its weight's share.
		const random_spawn_rule town = rule_of(roomy_limit, 0, 0, keep_away_tiles);
		std::array<int, town_weights.size()> rolled{};
		for (int roll = 0; roll < weight_rolls; ++roll)
		{
			const int picked = sim.pick_random_member(town).creature_id;
			for (std::size_t index = 0; index < kinds.size(); ++index)
			{
				rolled[index] += picked == kinds[index] ? 1 : 0;
			}
		}
		bool shares_hold = true;
		for (std::size_t index = 0; index < town_weights.size(); ++index)
		{
			const double share = static_cast<double>(rolled[index]) / weight_rolls;
			shares_hold = shares_hold && std::abs(share - town_weights[index] / whole_weight) <= weight_tolerance;
		}
		check(shares_hold, "random spawns: over many rolls each member's share is its weight's share (45/45/5/5)");

		// 2. A TOWN SPAWNS SINGLES: no followers, no spawner, no row.
		bool singles = true;
		const std::uint32_t before_town = sim.m_next_creature_guid;
		for (int round = 0; round < town_singles; ++round)
		{
			singles = singles && sim.spawn_random_group(town, *map, start).size() == 1;
		}
		const std::vector<npc*> townsfolk = placed_since(before_town);
		const bool town_bodies = std::all_of(townsfolk.begin(), townsfolk.end(), [&is_kind, &field](const npc* body)
		{
			return body->map_id == field.id && body->spawn_id == 0 && !body->is_persisted() && is_kind(body->creature_id);
		});
		check(singles && townsfolk.size() == static_cast<std::size_t>(town_singles) && town_bodies &&
		          sim.random_alive_on(field.id) == town_singles,
		      "random spawns: a town's rule places single creatures of its list, no spawner owns them, none is stored");

		// 3. FOLLOWERS: each leader brings followers_min..followers_max of its own kind, beside it.
		const random_spawn_rule packs = rule_of(roomy_limit, follower_least, follower_most, 0);
		bool counts_in_range = true;
		bool same_kind_beside = true;
		int fewest = follower_most;
		int most = follower_least;
		for (int round = 0; round < group_rounds; ++round)
		{
			const std::vector<std::uint32_t> group = sim.spawn_random_group(packs, *map, start);
			const int followers = static_cast<int>(group.size()) - 1;
			counts_in_range = counts_in_range && followers >= follower_least && followers <= follower_most;
			fewest = std::min(fewest, followers);
			most = std::max(most, followers);
			const npc* leader = group.empty() ? nullptr : sim.find_npc(group.front());
			for (const std::uint32_t id : group)
			{
				const npc* body = sim.find_npc(id);
				same_kind_beside = same_kind_beside && leader != nullptr && body != nullptr &&
				                   body->creature_id == leader->creature_id &&
				                   game::chebyshev_distance(body->entity.tile_x(), body->entity.tile_y(),
				                                            leader->entity.tile_x(), leader->entity.tile_y()) <=
				                       random_follower_reach_tiles;
			}
		}
		check(counts_in_range && fewest == follower_least && most == follower_most,
		      "random spawns: every leader brings followers within its range, and the range's ends both occur");
		check(same_kind_beside, "random spawns: followers are the leader's kind and stand beside it");

		// 4. THE CAP COUNTS FOLLOWERS: a group that would overrun it brings fewer, and a full map places none.
		const int already = sim.random_alive_on(field.id);
		const random_spawn_rule capped = rule_of(already + small_cap, four_strong_followers, four_strong_followers, 0);
		const std::size_t first_group = sim.spawn_random_group(capped, *map, start).size();
		const std::size_t second_group = sim.spawn_random_group(capped, *map, start).size();
		const std::size_t third_group = sim.spawn_random_group(capped, *map, start).size();
		check(first_group == four_strong_followers + 1 && second_group == 1 && third_group == 0 &&
		          sim.random_alive_on(field.id) == already + small_cap,
		      "random spawns: followers count against the cap - 4, then a lone 1, then none, at 5 of 5");

		// 5. THE DISTANCE RULE: nothing is placed within 7 tiles of a player, and the rest of the map is open.
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, field, map->width / 2, map->height / 2);
		const random_spawn_rule wary = rule_of(roomy_limit, follower_least, follower_most, keep_away_tiles);
		const std::uint32_t before_wary = sim.m_next_creature_guid;
		for (int round = 0; round < group_rounds; ++round)
		{
			static_cast<void>(sim.spawn_random_group(wary, *map, start));
		}
		int nearest = beyond_any_map;
		int west = map->width;
		int east = 0;
		for (const npc* body : placed_since(before_wary))
		{
			nearest = std::min(nearest, game::chebyshev_distance(body->entity.tile_x(), body->entity.tile_y(),
			                                                     player.entity.tile_x(), player.entity.tile_y()));
			west = std::min(west, static_cast<int>(body->entity.tile_x()));
			east = std::max(east, static_cast<int>(body->entity.tile_x()));
		}
		check(nearest >= keep_away_tiles, "random spawns: no leader or follower lands within 7 tiles of a player");
		check(east - west > map->width / 2, "random spawns: they land anywhere on the map, not around one point");
		check(sim.spawn_random_group(rule_of(roomy_limit, 0, 0, beyond_any_map), *map, start).empty(),
		      "random spawns: when no tile keeps the distance the round is skipped");

		// 6. NOTHING IS STORED: placing, killing, reaping, saving and sleeping a random spawn queue no write.
		sim.m_persistence.pump();
		const std::size_t pending_before = sim.m_persistence.stats().pending_ops;
		const std::vector<std::uint32_t> doomed = sim.spawn_random_group(town, *map, start);
		npc* victim = doomed.empty() ? nullptr : sim.find_npc(doomed.front());
		const std::vector<npc*> stored_check = placed_since(before_town);
		bool never_listed = true;
		for (npc* body : stored_check)
		{
			sim.m_activity.list_changed(*body);
			never_listed = never_listed && !body->save_listed && !take_creature_save(*body, start, true).has_value();
		}
		if (victim != nullptr)
		{
			const int alive_before_kill = sim.random_alive_on(field.id);
			sim.kill_creature(*victim, start);
			check(sim.random_alive_on(field.id) == alive_before_kill - 1, "random spawns: a death frees a place");
			sim.reap_dead_creatures(start + sim.m_combat.corpse_linger_seconds + 1.0);
		}
		sim.m_persistence.pump();
		check(never_listed && victim != nullptr && sim.m_persistence.stats().pending_ops == pending_before,
		      "random spawns: none is listed for a save or saved, and placing, killing and reaping queue no write");

		// 7. THE GATES (HB-0390): an empty map respawns nothing, every map does in the boot window, a player's map does.
		rig.creatures.self_test_define_random_spawn(rule_of(roomy_limit, one_follower, one_follower, 0));
		const auto pass = [&sim](double now)
		{
			sim.m_now_seconds = now;
			sim.respawn_creatures(now);
		};
		// The first pass starts the map's countdown, the second lands on its due moment; returns that moment.
		const auto run_out_countdown = [&sim, &field, &pass](double now)
		{
			pass(now);
			const auto timer = sim.m_random_respawn_time.find(field.id);
			const double due = timer != sim.m_random_respawn_time.end() ? timer->second : now;
			pass(due);
			return due;
		};
		player.entered = false;
		sim.sync_tile(player);
		const int empty_before = sim.random_alive_on(field.id);
		pass(start);
		pass(start + long_wait);
		check(sim.random_alive_on(field.id) == empty_before && !sim.m_random_respawn_time.contains(field.id),
		      "random spawns: a map with no player starts no countdown and places nothing");

		const double boot_at = start + 2.0 * long_wait;
		const double window_end = boot_at + defaults.boot_spawn_window_seconds;
		// The field map's boot round opens at boot_at (HB-0647: each map's window runs from its own round's start).
		sim.m_boot_map_start_seconds[field.id] = boot_at;
		sim.m_boot_spawn_window_end_seconds = window_end;
		const std::uint32_t before_boot = sim.m_next_creature_guid;
		const double boot_born = run_out_countdown(boot_at);
		// Only this map's bodies are the group asked about.
		std::vector<npc*> boot_group = placed_since(before_boot);
		std::erase_if(boot_group, [&field](const npc* body) { return body->map_id != field.id; });
		check(boot_born < window_end && boot_group.size() == static_cast<std::size_t>(one_follower + 1),
		      "random spawns: inside the boot window a map with no player places a group");
		check(std::all_of(boot_group.begin(), boot_group.end(), [window_end](const npc* body)
		                  { return body->awake && body->active_until_seconds == window_end; }),
		      "random spawns: born unseen in the boot window, leader and follower are active until it closes");

		sim.m_boot_map_start_seconds.clear();
		sim.m_boot_spawn_window_end_seconds = 0.0;
		player.entered = true;
		sim.sync_tile(player);
		const double visit_at = window_end + long_wait;
		const std::uint32_t before_visit = sim.m_next_creature_guid;
		const double visit_born = run_out_countdown(visit_at);
		const std::vector<npc*> visit_group = placed_since(before_visit);
		check(visit_group.size() == static_cast<std::size_t>(one_follower + 1) &&
		          std::all_of(visit_group.begin(), visit_group.end(), [visit_born, &defaults](const npc* body)
		                      { return body->awake && body->active_until_seconds == visit_born + defaults.spawn_active_seconds; }),
		      "random spawns: with a player on the map a group respawns, each body active for the fresh-spawn window");
		return check.ok();
	}

	bool world_runtime::self_test_random_tether(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		// A slime, as seeded: sight 4 (the floor), chase 8, wander 3, one tile per 2.1 s.
		constexpr std::uint32_t slime_guid = creature_guid_base + 1;
		constexpr std::uint32_t kiter_id = 13;
		constexpr std::int64_t kiter_character = 45;
		constexpr int slime_sight = 4;
		constexpr int slime_chase = 8;
		constexpr int slime_wander = 3;
		constexpr double slime_glide_seconds = 0.32;
		constexpr double slime_rest_seconds = 1.78;
		constexpr double slime_step_seconds = slime_glide_seconds + slime_rest_seconds;
		constexpr double tick_seconds = 0.1;
		constexpr double kite_seconds = 120.0;
		constexpr double wander_seconds = 60.0;
		constexpr int field_half = 10;
		constexpr int birth_west = 8; // the slime's birth tile, west of the field's centre: room to chase east
		constexpr double never = 1.0e12;
		constexpr std::uint64_t tether_roll_seed = 0x0393;

		self_test_rig rig(world, maps);
		world_runtime& sim = *rig.sim;
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		check(rig.loaded && found_field.has_value(), "random tether: the catalogs load and a map has clear ground");
		if (!rig.loaded || !found_field.has_value())
		{
			return check.ok();
		}
		const map_identity& field_map = found_field->identity;
		const game::tile_coord centre = found_field->centre;
		const game::tile_coord birth{centre.x - birth_west, centre.y};
		const game::tile_coord field_west{centre.x - field_half, centre.y};
		const game::tile_coord field_east{centre.x + field_half, centre.y};
		sim.m_roll.seed(tether_roll_seed);
		sim.m_combat.creature_chase_give_up_seconds = never; // the tether alone decides here
		double now = 1000.0;
		sim.m_clients.reserve(1);
		client_session& kiter = sim.self_test_enter_player(kiter_id, kiter_character, field_map, field_east.x, birth.y);

		const auto place_slime = [&](bool random_spawn, int chase, game::tile_coord at) -> npc&
		{
			npc rolled = self_test_creature(slime_guid, field_map.id, at.x, at.y);
			rolled.random_spawn = random_spawn;
			rolled.spawn_x = at.x;
			rolled.spawn_y = at.y;
			rolled.is_aggressive = true;
			rolled.entity.set_faction(game::faction::enemy);
			rolled.wander_radius = slime_wander;
			rolled.aggro_radius = slime_sight;
			rolled.leash_radius = chase;
			rolled.step_interval = slime_glide_seconds;
			rolled.step_pause = slime_rest_seconds;
			rolled.next_attack_time = never;
			npc& slime = sim.add_npc(std::move(rolled), now);
			sim.wake_creature(slime, now, scripts::wake_cause::struck);
			slime.next_decision_time = now;
			slime.next_step_time = now;
			return slime;
		};
		struct kite_result
		{
			bool held_at_end = false; // still on its target when the kite ends
			bool pulled = false;      // a leash pull sent it home at some point
			int farthest = 0;         // tiles from its birth tile, the most it reached
			int ended = 0;            // tiles from its birth tile at the end
		};
		// The kiter stands at the edge of its sight, then walks east one tile per creature step to the field's edge.
		const auto kite = [&](npc& slime) -> kite_result
		{
			sim.self_test_place(kiter, birth.x + slime_sight, birth.y);
			kite_result result;
			double next_kiter_step = 0.0;
			const double began = now;
			while (now - began < kite_seconds)
			{
				sim.self_test_tick(now, tick_seconds);
				result.pulled = result.pulled || slime.leash_pulled;
				result.farthest = std::max(result.farthest, game::chebyshev_distance(slime.entity.tile_x(),
				                                                                     slime.entity.tile_y(), birth.x,
				                                                                     birth.y));
				if (slime.target_id != 0 && next_kiter_step == 0.0)
				{
					next_kiter_step = now + slime_step_seconds;
				}
				if (next_kiter_step != 0.0 && now >= next_kiter_step && kiter.entity.tile_x() < field_east.x)
				{
					sim.self_test_place(kiter, kiter.entity.tile_x() + 1, kiter.entity.tile_y());
					next_kiter_step += slime_step_seconds;
				}
			}
			result.held_at_end = slime.target_id == kiter.entity.id();
			result.ended = game::chebyshev_distance(slime.entity.tile_x(), slime.entity.tile_y(), birth.x, birth.y);
			return result;
		};

		// 1. A RANDOM SPAWN FOLLOWS WHILE ITS TARGET STAYS WITHIN chase_distance OF IT, HOWEVER FAR IT GOES.
		npc& roamer = place_slime(true, slime_chase, birth);
		const kite_result random_kite = kite(roamer);
		check(random_kite.held_at_end && !random_kite.pulled && random_kite.farthest > slime_chase,
		      "random tether: a random spawn keeps chasing a target inside chase_distance of it, past chase_distance "
		      "from where it started, with no leash pull");

		// 2. PAST chase_distance IT LETS GO, AND WANDERS ON FROM THERE WITH NO WALK BACK.
		const game::tile_coord let_go{roamer.entity.tile_x(), roamer.entity.tile_y()};
		sim.self_test_place(kiter, let_go.x - (slime_chase + 1), let_go.y);
		roamer.next_decision_time = now;
		sim.self_test_tick(now, tick_seconds);
		check(roamer.target_id == 0 && roamer.state == npc::ai_state::wander && !roamer.leash_pulled &&
		          roamer.spawn_x == birth.x && roamer.spawn_y == birth.y,
		      "random tether: a target one tile past chase_distance is dropped, no pull, the spawn tile left as marked");
		// Its first wander goal after letting go: around where it stood, not its birth tile.
		std::optional<game::tile_coord> first_goal;
		const double wander_began = now;
		while (!first_goal.has_value() && now - wander_began < wander_seconds)
		{
			sim.self_test_tick(now, tick_seconds);
			if (!roamer.path.empty())
			{
				first_goal = roamer.path.back();
			}
		}
		check(first_goal.has_value() && roamer.target_id == 0 &&
		          game::chebyshev_distance(first_goal->x, first_goal->y, let_go.x, let_go.y) <= slime_wander + 1 &&
		          game::chebyshev_distance(first_goal->x, first_goal->y, birth.x, birth.y) > slime_wander,
		      "random tether: it wanders on around where it let go, with no walk back toward its birth tile");
		sim.self_test_place(kiter, roamer.entity.tile_x() + 1, roamer.entity.tile_y());
		roamer.next_decision_time = now;
		sim.self_test_tick(now, tick_seconds);
		check(roamer.target_id == kiter.entity.id(), "random tether: it may take a target again at once");
		sim.remove_npc(slime_guid);

		// 3. chase_distance -1 IS NO TETHER: a target across the whole field is never dropped for distance.
		npc& unbound = place_slime(true, creature_template::chase_unlimited, field_west);
		sim.self_test_place(kiter, field_east.x, field_east.y);
		sim.take_target(unbound, kiter.entity.id());
		bool kept = true;
		for (int decision = 0; decision < static_cast<int>(wander_seconds / tick_seconds); ++decision)
		{
			sim.self_test_place(kiter, field_east.x, field_east.y); // it stays as far off as the field allows
			sim.self_test_tick(now, tick_seconds);
			kept = kept && unbound.target_id == kiter.entity.id();
		}
		check(kept, "random tether: with chase_distance -1 a random spawn never drops its target for distance");
		sim.remove_npc(slime_guid);

		// 4. A FIXED SPAWN IS UNCHANGED: leashed from its point of contact, pulled home, back in its wander range.
		npc& guard = place_slime(false, slime_chase, birth);
		const kite_result fixed_kite = kite(guard);
		check(!fixed_kite.held_at_end && fixed_kite.pulled && fixed_kite.farthest == slime_chase + 1 &&
		          fixed_kite.ended <= slime_wander && guard.spawn_x == birth.x && guard.spawn_y == birth.y,
		      "random tether: a fixed spawn still breaks off one step past chase_distance from its contact point and "
		      "goes back to its spawn tile");
		sim.remove_npc(slime_guid);
		return check.ok();
	}

	bool world_runtime::self_test_creature_cadence(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace units = hb::shared::units;
		hb::shared::util::self_test_checks check;

		// 1999's cadence knobs (Game.cpp:8907, 8970-8980; Wmain.cpp:554) and two seeded ATimes.
		constexpr int jitter_ms = 300;
		constexpr int tick_ms = 300;
		constexpr int variance_ms = 700;
		constexpr double attack_floor_seconds = 0.6;
		constexpr int troll_delay_ms = 700;
		constexpr int wyvern_delay_ms = 600;
		constexpr double troll_walk_seconds = 0.48;  // 1999: 8 frames x 60 ms
		constexpr double wyvern_walk_seconds = 0.72; // 1999: 8 frames x 90 ms
		constexpr double one_tick_beat = 0.9;        // the shortest a 600-899 ms beat can last on a 300 ms timer
		constexpr double two_tick_beat = 1.2;
		constexpr double troll_wander_mean = 1.0;    // (200 x 0.9 + 100 x 1.2) / 300
		constexpr double troll_chase_mean_most = 0.95;
		constexpr double tolerance = 1e-9;
		constexpr int jitter_rolls = 5000;
		constexpr int chase_rolls_per_jitter = 20;
		constexpr std::uint64_t cadence_roll_seed = 0x0394;
		constexpr double never = 1.0e12;

		// 1. TICK ROUNDING: a beat lands on the first whole tick strictly past it; tick 0 leaves it as it was.
		constexpr int last_one_tick_ms = 899; // 1999 fired on `>`, so a beat of exactly 900 waits for the next tick
		constexpr int exactly_three_ticks_ms = 900;
		constexpr double troll_untimed_seconds = 0.7;
		constexpr int no_tick = 0;
		check(std::abs(action_beat_seconds(troll_delay_ms, 0, 0.0, tick_ms) - one_tick_beat) < tolerance &&
		          std::abs(action_beat_seconds(last_one_tick_ms, 0, 0.0, tick_ms) - one_tick_beat) < tolerance &&
		          std::abs(action_beat_seconds(exactly_three_ticks_ms, 0, 0.0, tick_ms) - two_tick_beat) < tolerance &&
		          std::abs(action_beat_seconds(wyvern_delay_ms, variance_ms, attack_floor_seconds, tick_ms) -
		                   one_tick_beat) < tolerance &&
		          std::abs(action_beat_seconds(troll_delay_ms, 0, 0.0, no_tick) - troll_untimed_seconds) < tolerance,
		      "cadence: 700 and 899 ms beat at 0.9 s, 900 at 1.2 s, the 0.6 s floor at 0.9 s, no tick leaves 0.7 s");
		constexpr double chilled = 1.5;
		check(std::abs(creature_swing_rest_seconds(troll_delay_ms, 0, attack_floor_seconds, tick_ms, chilled) -
		               one_tick_beat * chilled) < tolerance,
		      "cadence: a slowing status stretches the ticked swing beat");

		self_test_rig rig(world, maps);
		world_runtime& sim = *rig.sim;
		constexpr int field_half = 6;
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		check(rig.loaded && found_field.has_value(), "cadence: the catalogs load and a map has clear ground");
		if (!rig.loaded || !found_field.has_value())
		{
			return check.ok();
		}
		const map_identity& field_map = found_field->identity;
		const game::tile_coord centre = found_field->centre;
		sim.m_roll.seed(cadence_roll_seed);
		sim.m_creature_tuning.action_jitter_ms = jitter_ms;
		sim.m_creature_tuning.action_tick_ms = tick_ms;
		sim.m_creature_tuning.attack_variance_ms = variance_ms;
		sim.m_creature_tuning.attack_min_seconds = attack_floor_seconds;
		sim.m_combat.creature_chase_give_up_seconds = never;

		// 2. JITTER: rolled once per creature, 0..299, every value reachable; 0 configured rolls nothing.
		int lowest = jitter_ms;
		int highest = -1;
		for (int roll = 0; roll < jitter_rolls; ++roll)
		{
			const int rolled = sim.roll_action_jitter();
			lowest = std::min(lowest, rolled);
			highest = std::max(highest, rolled);
		}
		sim.m_creature_tuning.action_jitter_ms = 0;
		const int unjittered = sim.roll_action_jitter();
		sim.m_creature_tuning.action_jitter_ms = jitter_ms;
		check(lowest == 0 && highest == jitter_ms - 1 && unjittered == 0,
		      "cadence: the jitter rolls 0 to 299 and creatures.action_jitter_ms 0 rolls nothing");

		// 3. TROLL AND WYVERN BEATS against 1999's projected means: wander 1.0 / 0.9 s, chase about 0.91 / 0.9 s.
		const auto beats = [&](int delay_ms, npc::ai_state state, int samples_per_jitter)
		{
			npc sample = self_test_creature(creature_guid_base + 1, field_map.id, centre.x, centre.y);
			sample.move_delay_ms = delay_ms;
			sample.state = state;
			std::vector<double> rolled;
			for (int jitter = 0; jitter < jitter_ms; ++jitter)
			{
				sample.action_jitter_ms = jitter;
				for (int sample_index = 0; sample_index < samples_per_jitter; ++sample_index)
				{
					rolled.push_back(sim.step_beat_seconds(sample));
				}
			}
			return rolled;
		};
		const auto mean_of = [](const std::vector<double>& values)
		{ return std::accumulate(values.begin(), values.end(), 0.0) / static_cast<double>(values.size()); };
		const auto all_ticked = [&](const std::vector<double>& values)
		{
			return std::all_of(values.begin(), values.end(),
			                   [&](double beat)
			                   {
				                   return std::abs(beat - one_tick_beat) < tolerance ||
				                          std::abs(beat - two_tick_beat) < tolerance;
			                   });
		};
		const std::vector<double> troll_wander = beats(troll_delay_ms, npc::ai_state::wander, 1);
		const std::vector<double> troll_chase = beats(troll_delay_ms, npc::ai_state::chase, chase_rolls_per_jitter);
		const std::vector<double> wyvern_wander = beats(wyvern_delay_ms, npc::ai_state::wander, 1);
		const std::vector<double> wyvern_chase = beats(wyvern_delay_ms, npc::ai_state::chase, chase_rolls_per_jitter);
		log::info("creature cadence: troll wander {:.3f}s chase {:.3f}s a tile, wyvern wander {:.3f}s chase {:.3f}s "
		          "(1999 projected: 1.000 / 0.914, 0.900 / 0.900)",
		          mean_of(troll_wander), mean_of(troll_chase), mean_of(wyvern_wander), mean_of(wyvern_chase));
		check(all_ticked(troll_wander) && std::abs(mean_of(troll_wander) - troll_wander_mean) < tolerance,
		      "cadence: a troll wanders a tile per 0.9 or 1.2 s, 1.0 s on average, as 1999's 1000 ms");
		check(all_ticked(troll_chase) && mean_of(troll_chase) >= one_tick_beat &&
		          mean_of(troll_chase) <= troll_chase_mean_most,
		      "cadence: a chasing troll steps every 0.9 or 1.2 s, 0.90-0.95 s on average, as 1999's 914 ms");
		const auto all_one_tick = [&](const std::vector<double>& values)
		{
			return std::all_of(values.begin(), values.end(),
			                   [&](double beat) { return std::abs(beat - one_tick_beat) < tolerance; });
		};
		check(all_one_tick(wyvern_wander) && all_one_tick(wyvern_chase),
		      "cadence: a wyvern steps every 0.9 s, wandering or chasing, as 1999's 900 ms");

		// 4. THE walk_ms DEFAULT PATH: 0 is the shared walk, a value retimes it, back to 0 reverts it; the glide is
		// the walk, or the beat when the walk is longer.
		const double default_walk_seconds = game::action_duration_seconds(game::timing_of(game::creature_action::walk));
		const auto walk_of = [](const npc& subject)
		{ return subject.entity.action_duration(static_cast<std::uint8_t>(game::creature_action::walk)); };
		creature_template troll_row;
		troll_row.move_delay_ms = troll_delay_ms;
		troll_row.attack_delay_ms = troll_delay_ms;
		npc troll = self_test_creature(creature_guid_base + 2, field_map.id, centre.x, centre.y);
		apply_creature_template(troll, troll_row, 0);
		const double walk_unset = walk_of(troll);
		troll_row.walk_ms = static_cast<int>(troll_walk_seconds * units::milliseconds_per_second);
		apply_creature_template(troll, troll_row, 0);
		const double walk_set = walk_of(troll);
		sim.pace_step(troll);
		const bool troll_glides_its_walk = std::abs(troll.step_interval - troll_walk_seconds) < tolerance &&
		                                   std::abs(troll.step_interval + troll.step_pause - one_tick_beat) < tolerance;
		troll_row.walk_ms = 0;
		apply_creature_template(troll, troll_row, 0);
		check(std::abs(walk_unset - default_walk_seconds) < tolerance &&
		          std::abs(walk_set - troll_walk_seconds) < tolerance &&
		          std::abs(walk_of(troll) - default_walk_seconds) < tolerance && troll.move_delay_ms == troll_delay_ms,
		      "cadence: walk_ms 0 keeps the shared walk, 480 retimes it to 0.48 s, a reload back to 0 reverts it");
		check(troll_glides_its_walk, "cadence: a troll glides its 0.48 s walk and rests the rest of its 0.9 s beat");
		creature_template wyvern_row;
		wyvern_row.move_delay_ms = wyvern_delay_ms;
		wyvern_row.walk_ms = static_cast<int>(wyvern_walk_seconds * units::milliseconds_per_second);
		npc wyvern = self_test_creature(creature_guid_base + 3, field_map.id, centre.x, centre.y);
		apply_creature_template(wyvern, wyvern_row, 0);
		sim.pace_step(wyvern);
		constexpr int long_walk_ms = 1000; // longer than any 0.9 s beat
		creature_template long_row;
		long_row.move_delay_ms = wyvern_delay_ms;
		long_row.walk_ms = long_walk_ms;
		npc strider = self_test_creature(creature_guid_base + 4, field_map.id, centre.x, centre.y);
		apply_creature_template(strider, long_row, 0);
		sim.pace_step(strider);
		check(std::abs(wyvern.step_interval - wyvern_walk_seconds) < tolerance &&
		          std::abs(wyvern.step_interval + wyvern.step_pause - one_tick_beat) < tolerance &&
		          std::abs(strider.step_interval - one_tick_beat) < tolerance && strider.step_pause < tolerance &&
		          std::abs(on_tile_rest_seconds(strider) - min_step_pause_seconds) < tolerance,
		      "cadence: a wyvern glides 0.72 s of its 0.9 s beat; a walk longer than the beat glides the beat, and its "
		      "rest when it does not step is still a tick");

		// 5. ONE ACTION PER BEAT: a troll walks to a player and swings; the player steps back and it follows. No
		// two actions - steps or swings - ever fall inside one beat.
		constexpr std::uint32_t troll_guid = creature_guid_base + 5;
		constexpr std::uint32_t quarry_id = 14;
		constexpr std::int64_t quarry_character = 46;
		constexpr int start_gap = 3;
		constexpr int sturdy_hp = 1000000;
		constexpr double fight_seconds = 8.0;
		constexpr double follow_seconds = 8.0;
		double now = 1000.0;
		sim.m_clients.reserve(1);
		client_session& quarry =
			sim.self_test_enter_player(quarry_id, quarry_character, field_map, centre.x + start_gap, centre.y);
		quarry.max_hp = sturdy_hp;
		quarry.current_hp = sturdy_hp;
		npc hunter_row = self_test_creature(troll_guid, field_map.id, centre.x, centre.y);
		troll_row.walk_ms = static_cast<int>(troll_walk_seconds * units::milliseconds_per_second);
		apply_creature_template(hunter_row, troll_row, 0);
		hunter_row.spawn_x = centre.x;
		hunter_row.spawn_y = centre.y;
		hunter_row.is_aggressive = true;
		hunter_row.entity.set_faction(game::faction::enemy);
		hunter_row.aggro_radius = field_half;
		hunter_row.leash_radius = creature_template::chase_unlimited;
		hunter_row.wander_radius = 0;
		npc& hunter = sim.add_npc(std::move(hunter_row), now);
		sim.wake_creature(hunter, now, scripts::wake_cause::struck);
		hunter.next_decision_time = now;
		hunter.next_step_time = now;

		enum class action_kind
		{
			step,
			swing,
		};
		struct action_seen
		{
			double at = 0.0;
			action_kind kind = action_kind::step;
		};
		std::vector<action_seen> actions;
		const auto watch = [&](double seconds)
		{
			const double began = now;
			while (now - began < seconds)
			{
				const game::tile_coord before{hunter.entity.tile_x(), hunter.entity.tile_y()};
				const double swing_before = hunter.next_attack_time;
				sim.self_test_tick(now, tick_interval_seconds);
				if (hunter.entity.tile_x() != before.x || hunter.entity.tile_y() != before.y)
				{
					actions.push_back({now, action_kind::step});
				}
				else if (hunter.next_attack_time != swing_before)
				{
					actions.push_back({now, action_kind::swing});
				}
			}
		};
		watch(fight_seconds);
		sim.self_test_place(quarry, quarry.entity.tile_x() + 1, quarry.entity.tile_y());
		watch(follow_seconds);
		const auto count_of = [&](action_kind kind)
		{
			return std::count_if(actions.begin(), actions.end(),
			                     [kind](const action_seen& seen) { return seen.kind == kind; });
		};
		bool step_after_swing = false;
		bool swing_after_step = false;
		double shortest_gap = never;
		for (std::size_t index = 1; index < actions.size(); ++index)
		{
			shortest_gap = std::min(shortest_gap, actions[index].at - actions[index - 1].at);
			step_after_swing = step_after_swing || (actions[index - 1].kind == action_kind::swing &&
			                                        actions[index].kind == action_kind::step);
			swing_after_step = swing_after_step || (actions[index - 1].kind == action_kind::step &&
			                                        actions[index].kind == action_kind::swing);
		}
		check(count_of(action_kind::step) >= start_gap && count_of(action_kind::swing) >= start_gap &&
		          step_after_swing && swing_after_step && shortest_gap >= one_tick_beat - tolerance,
		      "cadence: one action per beat - a step pushes the swing to the next beat and a swing the step");
		sim.remove_npc(troll_guid);

		// 6. NO STOP BETWEEN STEPS DUE WITHIN A TICK: a creature whose glide fills its beat keeps its walk going
		// down a path; one that rests on the tile stops between steps.
		const auto walk_path = [&](const creature_template& row, std::uint32_t guid)
		{
			npc walker_row = self_test_creature(guid, field_map.id, centre.x, centre.y);
			apply_creature_template(walker_row, row, 0);
			walker_row.spawn_x = centre.x;
			walker_row.spawn_y = centre.y;
			walker_row.wander_radius = field_half;
			walker_row.is_aggressive = false;
			walker_row.next_attack_time = never;
			npc& walker = sim.add_npc(std::move(walker_row), now);
			sim.wake_creature(walker, now, scripts::wake_cause::struck);
			walker.next_decision_time = now;
			walker.next_step_time = now;
			walker.path = {{centre.x - 1, centre.y}, {centre.x - 2, centre.y}, {centre.x - 3, centre.y}};
			walker.path_index = 0;
			bool stopped_mid_path = false;
			const double began = now;
			while (walker.path_index < walker.path.size() && now - began < follow_seconds)
			{
				const bool streaming_before = walker.moving_streamed;
				sim.self_test_tick(now, tick_interval_seconds);
				stopped_mid_path = stopped_mid_path || (streaming_before && !walker.moving_streamed &&
				                                        walker.path_index < walker.path.size());
			}
			sim.remove_npc(guid);
			return stopped_mid_path;
		};
		long_row.walk_ms = long_walk_ms;
		const bool strider_stopped = walk_path(long_row, creature_guid_base + 6);
		const bool troll_stopped = walk_path(troll_row, creature_guid_base + 7);
		check(!strider_stopped && troll_stopped,
		      "cadence: a step due within a tick sends no stop between steps; a 0.42 s rest on the tile still does");
		return check.ok();
	}

	bool world_runtime::self_test_preload_duplicate(hb::shared::db::database& world, map_service& maps)
	{
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr std::uint32_t player_id = 73;
		constexpr std::int64_t player_character = 173;
		constexpr std::int64_t player_account = 273;
		constexpr double now = 10.0;

		const std::vector<map_identity> loaded = maps.loaded_maps();
		if (loaded.empty())
		{
			log::warning("preload self-test: no map is loaded - SKIPPED");
			return check.ok();
		}
		self_test_rig rig(world, maps);
		check(rig.loaded, "preload: the catalogs load");
		if (!rig.loaded)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		sim.m_clients.reserve(1);
		static_cast<void>(sim.self_test_enter_player(player_id, player_character, loaded.front(), 0, 0));

		net::preload_request request;
		request.ticket = "dup1";
		request.account_id = static_cast<std::uint64_t>(player_account);
		request.character_id = static_cast<std::uint64_t>(player_character);
		request.character_name = "dupehero";
		stored_character read;
		read.status = stored_character_status::loaded;
		const net::preload_response response = sim.handle_preload(request, now, std::move(read));
		check(response.result == net::preload_result::already_in_game && response.ticket == request.ticket,
		      "preload: a character still in the world on another session is refused as already_in_game");
		return check.ok();
	}

	bool world_runtime::self_test_entry_recall(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr double now = 10.0;
		constexpr std::size_t player_cap = 16;
		constexpr std::int64_t off_map_tile = 100000;
		constexpr std::int64_t first_character = 500;
		constexpr std::int64_t first_account = 600;
		constexpr std::int64_t aresden_value = static_cast<std::int64_t>(game::faction::aresden);
		constexpr std::int64_t traveler_value = static_cast<std::int64_t>(game::faction::traveler);

		self_test_rig rig(world, maps);
		check(rig.loaded, "entry recall: the catalogs load");
		const std::int64_t start_id = maps.id_of(game::starting_map_name).value_or(no_map_id);
		const game::map_data* start_map = maps.map_of(start_id);
		if (!rig.loaded || start_map == nullptr)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		sim.m_max_players = player_cap;

		// A town other than the start map, when one is loaded with a spawn point; else the start map is home.
		std::int64_t town_id = start_id;
		for (const map_identity& candidate : maps.loaded_maps())
		{
			if (candidate.id != start_id && !maps.spawn_points_of(candidate.id).empty())
			{
				town_id = candidate.id;
				break;
			}
		}
		sim.m_aresden_home_map_id = town_id;
		const std::vector<spawn_point> town_points = maps.spawn_points_of(town_id);
		const std::vector<spawn_point> start_points = maps.spawn_points_of(start_id);
		check(!town_points.empty() && !start_points.empty(), "entry recall: the home and start maps have spawn points");
		if (town_points.empty() || start_points.empty())
		{
			return check.ok();
		}

		int blocked_x = -1;
		int blocked_y = -1;
		for (int y = 0; y < start_map->height && blocked_x < 0; ++y)
		{
			for (int x = 0; x < start_map->width && blocked_x < 0; ++x)
			{
				if (start_map->is_blocked(x, y))
				{
					blocked_x = x;
					blocked_y = y;
				}
			}
		}
		check(blocked_x >= 0, "entry recall: the start map has a blocked tile to test");

		std::int64_t serial = 0;
		struct outcome
		{
			net::preload_result result = net::preload_result::server_error;
			std::optional<pending_entry> entry;
		};
		const auto enter = [&](std::int64_t faction, std::optional<stored_position> position) -> outcome
		{
			++serial;
			net::preload_request request;
			request.ticket = std::format("recall{:02}", serial);
			request.account_id = static_cast<std::uint64_t>(first_account + serial);
			request.character_id = static_cast<std::uint64_t>(first_character + serial);
			request.character_name = std::format("recall{}", serial);
			stored_character read;
			read.status = stored_character_status::loaded;
			read.row.faction = faction;
			read.position = position;
			outcome result;
			result.result = sim.handle_preload(request, now, std::move(read)).result;
			result.entry = sim.m_pending.claim(request.ticket);
			return result;
		};
		const auto at = [](std::int64_t map_id, std::int64_t x, std::int64_t y)
		{ return std::optional<stored_position>(stored_position{map_id, x, y, 0}); };
		const auto went_to = [](const outcome& got, std::int64_t map_id, const spawn_point& point, bool recalled)
		{
			return got.result == net::preload_result::ok && got.entry.has_value() && got.entry->map_id == map_id &&
			       got.entry->spawn.x == point.x && got.entry->spawn.y == point.y && got.entry->recalled == recalled;
		};

		const outcome blocked = enter(aresden_value, at(start_id, blocked_x, blocked_y));
		check(went_to(blocked, town_id, town_points.front(), true),
		      "entry recall: a citizen saved on a blocked tile is recalled to the home town's spawn point");
		const outcome off_map = enter(aresden_value, at(start_id, off_map_tile, off_map_tile));
		check(went_to(off_map, town_id, town_points.front(), true),
		      "entry recall: an out-of-bounds position is recalled to the home town");
		const outcome unknown_map = enter(aresden_value, at(no_map_id, 1, 1));
		check(went_to(unknown_map, town_id, town_points.front(), true),
		      "entry recall: an unknown map is recalled to the home town");
		const outcome traveler = enter(traveler_value, at(start_id, blocked_x, blocked_y));
		check(went_to(traveler, start_id, start_points.front(), true),
		      "entry recall: a traveler goes to the beginner zone (the starting map's spawn point)");
		const outcome fresh = enter(traveler_value, std::nullopt);
		check(went_to(fresh, start_id, start_points.front(), false),
		      "entry recall: a character with no saved position enters at the start without a recall");

		const spawn_point& start_point = start_points.front();
		const outcome valid = enter(aresden_value, at(start_id, start_point.x, start_point.y));
		check(went_to(valid, start_id, start_point, false),
		      "entry recall: a usable saved position is entered as stored, with no recall");

		// Home differs from the start map: the citizen goes home, not to the beginner zone.
		check(town_id != start_id, "entry recall: a loaded town other than the starting map exists to test");
		if (town_id != start_id)
		{
			check(maps.self_test_set_active(start_id, false), "entry recall: the starting map can be taken out of service");
			const outcome inactive = enter(aresden_value, at(start_id, start_point.x, start_point.y));
			check(maps.self_test_set_active(start_id, true), "entry recall: the starting map is put back in service");
			check(went_to(inactive, town_id, town_points.front(), true),
			      "entry recall: a usable tile on an inactive map is recalled to the home town");
		}

		// Home equals the start map: the citizen's recall lands on the starting map's spawn point.
		sim.m_aresden_home_map_id = start_id;
		const outcome home_is_start = enter(aresden_value, at(start_id, blocked_x, blocked_y));
		check(went_to(home_is_start, start_id, start_point, true),
		      "entry recall: a citizen whose home is the starting map is recalled to its spawn point");
		// A home town that is not loaded falls through to the starting map.
		sim.m_aresden_home_map_id = no_map_id;
		const outcome no_home = enter(aresden_value, at(start_id, blocked_x, blocked_y));
		check(went_to(no_home, start_id, start_point, true),
		      "entry recall: a citizen whose home town is not loaded is recalled to the starting map");
		sim.m_aresden_home_map_id = town_id;

		// The rig is this test's own; the two ids are put back all the same.
		const std::int64_t kept_start_id = sim.m_starting_map_id;
		sim.m_aresden_home_map_id = no_map_id;
		sim.m_starting_map_id = no_map_id;
		const outcome nowhere = enter(aresden_value, at(start_id, blocked_x, blocked_y));
		check(nowhere.result == net::preload_result::position_invalid && !nowhere.entry.has_value(),
		      "entry recall: when no home spawn resolves the login is refused explicitly, never left hanging");
		sim.m_starting_map_id = kept_start_id;
		sim.m_aresden_home_map_id = town_id;
		return check.ok();
	}

	bool world_runtime::self_test_entry_recall_round_trip(hb::shared::db::database& world, map_service& maps)
	{
		namespace db = hb::shared::db;
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr double now = 10.0;
		constexpr std::size_t player_cap = 16;
		constexpr std::int64_t account_id = 700;
		constexpr std::int64_t first_character = 710;
		constexpr std::int64_t off_map_tile = 100000;
		constexpr std::int64_t created_level = 1;
		constexpr std::int64_t appearance_value = 1;
		constexpr std::int64_t zero = 0;
		constexpr std::int64_t stored_direction = 1;
		constexpr std::chrono::seconds read_wait{5}; // a scripted read answers in milliseconds; this only bounds a hang
		constexpr std::chrono::milliseconds pump_gap{1};
		constexpr std::int64_t aresden_value = static_cast<std::int64_t>(game::faction::aresden);
		constexpr std::int64_t traveler_value = static_cast<std::int64_t>(game::faction::traveler);

		self_test_rig rig(world, maps);
		const std::int64_t start_id = maps.id_of(game::starting_map_name).value_or(no_map_id);
		const game::map_data* start_map = maps.map_of(start_id);
		const std::vector<spawn_point> start_points = maps.spawn_points_of(start_id);
		check(rig.loaded && start_map != nullptr && !start_points.empty(),
		      "recall round trip: the catalogs load and the starting map has a spawn point");
		if (!rig.loaded || start_map == nullptr || start_points.empty())
		{
			return check.ok();
		}
		std::int64_t town_id = no_map_id;
		for (const map_identity& candidate : maps.loaded_maps())
		{
			if (candidate.id != start_id && !maps.spawn_points_of(candidate.id).empty())
			{
				town_id = candidate.id;
				break;
			}
		}
		check(town_id != no_map_id, "recall round trip: a loaded town other than the starting map exists");
		if (town_id == no_map_id)
		{
			return check.ok();
		}
		const spawn_point town_point = maps.spawn_points_of(town_id).front();
		const spawn_point start_point = start_points.front();
		int blocked_x = -1;
		int blocked_y = -1;
		for (int y = 0; y < start_map->height && blocked_x < 0; ++y)
		{
			for (int x = 0; x < start_map->width && blocked_x < 0; ++x)
			{
				if (start_map->is_blocked(x, y))
				{
					blocked_x = x;
					blocked_y = y;
				}
			}
		}
		check(blocked_x >= 0, "recall round trip: the starting map has a blocked tile to test");

		// A world of its own, writing through a scripted backend whose store the next login reads back.
		persistence_settings fast;
		fast.flush_linger = std::chrono::milliseconds{1};
		auto backend = std::make_unique<scripted_persistence_backend>(
			std::vector<scripted_persistence_backend::scripted_failure>{});
		scripted_persistence_backend& fake = *backend;
		persistence_worker writer(std::move(backend), fast);
		check(writer.start(), "recall round trip: the scripted writer starts");
		world_config config = build_world_config(nlohmann::json::object());
		config.max_players = player_cap;
		// Declared after the writer, so it drains the writer before the writer is gone.
		world_runtime sim(world, maps, rig.creatures, rig.items, rig.dialogue, rig.shops, rig.spells, rig.spell_shops,
		                  rig.sky, writer, rig.reader, config, std::uint16_t{0}, std::uint16_t{0},
		                  std::string{});
		sim.m_aresden_home_map_id = town_id;

		// The character as the store holds it, and how many position rows have landed for it - read on the worker
		// thread behind everything queued before, as the real preload reads.
		struct read_back
		{
			std::optional<stored_character> character;
			std::size_t position_writes = 0;
		};
		const auto read_store = [&](std::int64_t character_id)
		{
			read_back result;
			bool answered = false;
			const std::string position_key = std::format("{}:{}", character_position_table, character_id);
			writer.enqueue(read_job{"recall round trip read",
			                        [&fake, &result, &answered, character_id, account_id, position_key](db::connection&)
			                        {
				                        stored_character loaded = load_stored_character(fake.store(), character_id,
				                                                                        account_id);
				                        const auto writes = static_cast<std::size_t>(
					                        std::ranges::count(fake.landed(), position_key));
				                        return persistence_completion(
					                        [&result, &answered, loaded, writes]
					                        {
						                        result.character = loaded;
						                        result.position_writes = writes;
						                        answered = true;
					                        });
			                        }});
			const auto deadline = std::chrono::steady_clock::now() + read_wait;
			while (!answered && std::chrono::steady_clock::now() < deadline)
			{
				writer.pump();
				std::this_thread::sleep_for(pump_gap);
			}
			return result;
		};

		std::int64_t serial = 0;
		struct character_seed
		{
			std::int64_t id = 0;
			std::string name;
		};
		// The login server's create: the row, and a position row unless the case has none.
		const auto create = [&](std::int64_t faction, std::optional<stored_position> position)
		{
			++serial;
			character_seed seed{first_character + serial, std::format("recalltrip{}", serial)};
			db::fields values{{"id", seed.id},          {"account_id", account_id}, {"name", seed.name},
			                  {"level", created_level}, {"cur_hp", nullptr},        {"cur_mp", nullptr},
			                  {"cur_sp", nullptr},      {"faction", faction}};
			for (const std::string_view column : std::initializer_list<std::string_view>{
			         "sex", "skin", "hair_style", "hair_color", "underwear_color", "hunger"})
			{
				values.emplace(std::string(column), appearance_value);
			}
			for (const std::string_view column : std::initializer_list<std::string_view>{
			         "strength", "vitality", "dexterity", "intelligence", "magic", "spirit", "agility"})
			{
				values.emplace(std::string(column), static_cast<std::int64_t>(net::character_stat_base));
			}
			for (const std::string_view column : std::initializer_list<std::string_view>{
			         "unspent_stat_points", "engagement", "criminal_count", "critical_strikes", "experience",
			         "level_visibility", "map_visibility"})
			{
				values.emplace(std::string(column), zero);
			}
			values.emplace("starter_items_granted", std::int64_t{1}); // HB-0629: an existing character
			write_unit created = atomic_unit("recall round trip create");
			created.ops.push_back(write_op{write_kind::insert, db::schema_kind::player, std::string(characters_table),
			                               values, {{"id", seed.id}}});
			if (position.has_value())
			{
				created.ops.push_back(write_op{write_kind::insert,
				                               db::schema_kind::player,
				                               std::string(character_position_table),
				                               {{"character_id", seed.id},
				                                {"map_id", position->map_id},
				                                {"x", position->x},
				                                {"y", position->y},
				                                {"direction", position->direction}},
				                               {{"character_id", seed.id}}});
			}
			writer.enqueue(std::move(created));
			return seed;
		};

		// One login, preload through world entry, then the store as the next login would read it.
		struct login
		{
			bool reserved = false;
			bool entered = false;
			std::int64_t map_id = no_map_id;
			spawn_point spawn;
			bool recalled = false;
			std::size_t writes_before = 0; // position rows landed before this login: the create's own counts
			read_back after;
		};
		std::int64_t ticket_serial = 0;
		const auto log_in = [&](const character_seed& seed)
		{
			login result;
			read_back before = read_store(seed.id);
			if (!before.character.has_value() || before.character->status != stored_character_status::loaded)
			{
				return result;
			}
			result.writes_before = before.position_writes;
			++ticket_serial;
			net::preload_request request;
			request.ticket = std::format("trip{:02}", ticket_serial);
			request.account_id = static_cast<std::uint64_t>(account_id);
			request.character_id = static_cast<std::uint64_t>(seed.id);
			request.character_name = seed.name;
			const bool ok = sim.handle_preload(request, now, std::move(*before.character)).result ==
			                net::preload_result::ok;
			const pending_entry* pending = sim.m_pending.find(request.ticket);
			result.reserved = ok && pending != nullptr;
			if (!result.reserved)
			{
				return result;
			}
			result.map_id = pending->map_id;
			result.spawn = pending->spawn;
			result.recalled = pending->recalled;
			sim.m_clients.push_back(client_session{net::connection(net::tcp_socket{}), false, 0, 0, std::string{},
			                                       game::player{}, 0.0});
			net::world_enter_request enter;
			enter.character = seed.name;
			enter.ticket = request.ticket;
			result.entered = sim.handle_world_enter(sim.m_clients.back(), enter).result == net::world_enter_result::ok;
			result.after = read_store(seed.id);
			// Off the tile and out of the world with no logout save, so only the entry's own write is measured.
			sim.m_clients.back().entered = false;
			sim.sync_tile(sim.m_clients.back());
			sim.m_clients.pop_back();
			return result;
		};
		const auto rewrote = [](const login& got) { return got.after.position_writes == got.writes_before + 1; };
		const auto untouched = [](const login& got) { return got.after.position_writes == got.writes_before; };
		const auto stored_at = [](const login& got, std::int64_t map_id, const spawn_point& point)
		{
			return got.after.character.has_value() && got.after.character->position.has_value() &&
			       got.after.character->position->map_id == map_id && got.after.character->position->x == point.x &&
			       got.after.character->position->y == point.y;
		};
		const auto at = [](std::int64_t map_id, std::int64_t x, std::int64_t y)
		{ return std::optional<stored_position>(stored_position{map_id, x, y, stored_direction}); };

		// Every unusable position: recalled home, entered there, and the row rewritten to the landing tile at once.
		const auto recalled_and_saved = [&](std::int64_t faction, std::optional<stored_position> position,
		                                    std::int64_t home_id, const spawn_point& home_point, std::string_view what)
		{
			const character_seed seed = create(faction, position);
			const login first = log_in(seed);
			check(first.reserved && first.entered && first.recalled && first.map_id == home_id &&
			          first.spawn.x == home_point.x && first.spawn.y == home_point.y,
			      std::format("recall round trip: {} enters recalled at the home spawn", what));
			check(stored_at(first, home_id, home_point) && rewrote(first),
			      std::format("recall round trip: {} has its position row rewritten to the landing tile", what));
			const login second = log_in(seed);
			check(second.reserved && second.entered && !second.recalled && second.map_id == home_id &&
			          second.spawn.x == home_point.x && second.spawn.y == home_point.y && untouched(second),
			      std::format("recall round trip: {} logs in again where it was recalled, not recalled again", what));
		};
		recalled_and_saved(aresden_value, at(start_id, blocked_x, blocked_y), town_id, town_point,
		                   "a citizen on a blocked tile (home differs from the start)");
		recalled_and_saved(aresden_value, at(start_id, off_map_tile, off_map_tile), town_id, town_point,
		                   "a citizen out of bounds");
		recalled_and_saved(aresden_value, at(no_map_id, start_point.x, start_point.y), town_id, town_point,
		                   "a citizen on an unknown map");
		recalled_and_saved(traveler_value, at(start_id, blocked_x, blocked_y), start_id, start_point,
		                   "a traveler on a blocked tile (home is the start map)");
		{
			// The map is back in service before the second login, which must find the row already home.
			const character_seed seed = create(aresden_value, at(start_id, start_point.x, start_point.y));
			check(maps.self_test_set_active(start_id, false), "recall round trip: the starting map leaves service");
			const login first = log_in(seed);
			check(maps.self_test_set_active(start_id, true), "recall round trip: the starting map returns to service");
			check(first.entered && first.recalled && first.map_id == town_id && stored_at(first, town_id, town_point) &&
			          rewrote(first),
			      "recall round trip: a character on an inactive map is recalled home and its row rewritten");
			const login second = log_in(seed);
			check(second.entered && !second.recalled && second.map_id == town_id && untouched(second),
			      "recall round trip: the next login enters at home without a recall");
		}
		{
			// No position row: the starting map's spawn, no recall, and no row written by the entry.
			const character_seed seed = create(traveler_value, std::nullopt);
			const login first = log_in(seed);
			check(first.entered && !first.recalled && first.map_id == start_id && first.spawn.x == start_point.x &&
			          first.spawn.y == start_point.y && untouched(first),
			      "recall round trip: a character with no position row enters at the start spawn, nothing written");
		}
		{
			// A usable position is entered as stored and its row is never touched.
			const character_seed seed = create(aresden_value, at(start_id, start_point.x, start_point.y));
			const login first = log_in(seed);
			check(first.entered && !first.recalled && first.map_id == start_id && first.spawn.x == start_point.x &&
			          first.spawn.y == start_point.y && stored_at(first, start_id, start_point) &&
			          untouched(first),
			      "recall round trip: a usable position enters as stored and its row is left untouched");
		}
		return check.ok();
	}

	bool world_runtime::self_test_post_action_move_hold(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;
		using reason = net::move_reject_reason;

		constexpr int field_half = 4;
		constexpr std::uint32_t player_id = 74;
		constexpr std::int64_t player_character = 174;
		constexpr std::uint32_t dummy_guid = creature_guid_base + 74;
		constexpr int player_hp = 100;
		constexpr int west = -1;
		constexpr int east = 1;
		constexpr double scene_gap = 10.0;     // far past every hold and the movement budget between scenes
		constexpr double just_inside = 0.001;  // a millisecond short of a boundary
		constexpr double hit_after_swing = 0.1; // a blow landing early in a swing
		constexpr double mid_flinch = 0.1;
		constexpr int light_blow = -1;           // a surviving hit: the flinch without the death
		const double hold = game::post_action_move_hold_seconds;
		const double tolerance = move_hold_skew_tolerance_seconds;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		check(rig.loaded && found_field.has_value(), "move hold: the catalogs load and a map has clear ground to test on");
		if (!rig.loaded || !found_field.has_value())
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const game::tile_coord centre = found_field->centre;
		const double swing = static_cast<double>(sim.m_combat.attack_swing_ms) / hb::shared::units::milliseconds_per_second;
		sim.m_clients.reserve(1); // the session is held by reference below
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, found_field->identity, centre.x, centre.y);
		player.max_hp = player_hp;
		player.current_hp = player_hp;
		// A peace-stance swing target beside the player: animation-only, so it never dies or bleeds.
		npc rolled = self_test_creature(dummy_guid, found_field->identity.id, centre.x + east, centre.y);
		rolled.entity.set_faction(game::faction::enemy);
		npc& dummy = sim.add_npc(std::move(rolled), 0.0);

		std::uint16_t sequence = 0;
		// One step along the row: its refusal reason, or nullopt when it was confirmed.
		const auto step = [&sim, &player, &sequence](int dx, double at) -> std::optional<reason>
		{
			net::move_request request;
			request.sequence = ++sequence;
			request.from_x = player.entity.tile_x();
			request.from_y = player.entity.tile_y();
			request.to_x = static_cast<std::int16_t>(request.from_x + dx);
			request.to_y = request.from_y;
			request.direction = static_cast<std::uint8_t>(game::direction_from_delta(dx, 0));
			const std::size_t mark = player.conn.queued_bytes().size();
			sim.handle_move(player, request, at);
			for (const net::message& sent : self_test_queued_messages(player, mark))
			{
				const std::optional<net::move_reject> refused = net::move_reject::deserialize(sent);
				if (refused.has_value() && refused->sequence == request.sequence)
				{
					return refused->reason;
				}
			}
			return std::nullopt;
		};
		const auto swing_at = [&sim, &player, &dummy](double at)
		{
			net::attack_request request;
			request.target_id = dummy.entity.id();
			request.attack_type = attack_type_basic;
			request.stance = stance_peace;
			sim.handle_attack(player, request, at);
		};
		const auto stands_at = [&player, &centre](int east_of_centre)
		{ return player.entity.tile_x() == centre.x + east_of_centre && player.entity.tile_y() == centre.y; };

		// 1. A SWING holds steps through the swing and the hold after it, less the tolerance.
		double at = 1000.0;
		swing_at(at);
		check(player.last_attack_seconds == at, "move hold: the test swing is accepted");
		const double swing_end = at + swing;
		check(step(west, at + swing / 2.0) == reason::action_recovery, "move hold: a step mid-swing is refused");
		check(step(west, swing_end + hold - tolerance - just_inside) == reason::action_recovery,
		      "move hold: a step inside hold - tolerance after the swing is refused as action_recovery");
		// 2. A HELD ATTACK is not slowed: the next swing on the beat lands while steps are still held.
		swing_at(swing_end);
		check(player.last_attack_seconds == swing_end, "move hold: swing after swing is accepted on the swing's beat");
		const double second_release = swing_end + swing + hold - tolerance;
		check(step(west, second_release - just_inside) == reason::action_recovery,
		      "move hold: the second swing starts its own hold");
		check(!step(west, second_release).has_value() && stands_at(west),
		      "move hold: a step at swing end + hold - tolerance is accepted");

		// 3. A CANCEL starts the hold; a cancel with nothing armed does not.
		at += scene_gap;
		player.cast_armed = true;
		sim.handle_spell_cancel(player, net::spell_cancel_request{}, at);
		check(!player.cast_armed, "move hold: the cancel ends the cast");
		check(step(east, at + hold - tolerance - just_inside) == reason::action_recovery,
		      "move hold: a step inside the hold after a cast cancel is refused");
		check(!step(east, at + hold - tolerance).has_value() && stands_at(0),
		      "move hold: a step at cancel + hold - tolerance is accepted");
		at += scene_gap;
		sim.handle_spell_cancel(player, net::spell_cancel_request{}, at);
		check(!step(west, at).has_value() && stands_at(west), "move hold: a cancel with nothing armed holds nothing");

		// 4. A STEP MID-CAST cancels the cast and is itself refused by the hold the cancel starts.
		at += scene_gap;
		player.cast_armed = true;
		check(step(east, at) == reason::action_recovery && !player.cast_armed,
		      "move hold: a step mid-cast cancels the cast and is refused as action_recovery");
		check(!step(east, at + hold - tolerance).has_value() && stands_at(0),
		      "move hold: the step after the cancel's hold is accepted");

		// 5. THE STAGGER is unchanged: a bare hit staggers with its own reason and starts no hold.
		at += scene_gap;
		const double hold_before_hit = player.move_hold_until;
		static_cast<void>(sim.apply_health_delta(player, light_blow, struck_by(dummy), nullptr, at));
		check(player.flinch_until > at && player.move_hold_until == hold_before_hit,
		      "move hold: a hit with no cast flinches and starts no hold");
		check(step(west, at + mid_flinch) == reason::staggered, "move hold: a flinching step is refused as staggered");
		check(!step(west, player.flinch_until).has_value() && stands_at(west),
		      "move hold: the step as the flinch ends is accepted - a hit alone adds no hold");
		// A hit early in a swing: the stagger reason while it plays, then the hold's own, then free.
		at += scene_gap;
		sim.self_test_place(player, centre.x, centre.y);
		swing_at(at);
		static_cast<void>(sim.apply_health_delta(player, light_blow, struck_by(dummy), nullptr, at + hit_after_swing));
		check(step(west, at + hit_after_swing + mid_flinch) == reason::staggered,
		      "move hold: the stagger wins while both run");
		check(player.flinch_until < at + swing + hold - tolerance &&
		          step(west, player.flinch_until) == reason::action_recovery,
		      "move hold: once the flinch ends the swing's hold still refuses, as action_recovery");
		check(!step(west, at + swing + hold - tolerance).has_value() && stands_at(west),
		      "move hold: the step after the swing's hold is accepted");
		return check.ok();
	}

	bool world_runtime::self_test_cast_gear()
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		// A hand-built catalog (HB-0388): rows and items named for what they do; no id means anything.
		constexpr int save_35_row = 1;
		constexpr int save_30_row = 2;
		constexpr int save_20_row = 3;
		constexpr int bonus_15_row = 4;
		constexpr int bonus_10_row = 5;
		constexpr int save_on_use_row = 6;
		constexpr int wand_35_id = 101;
		constexpr int wand_30_id = 102;
		constexpr int necklace_20_id = 103;
		constexpr int wand_bonus_10_id = 104;
		constexpr int sword_id = 105;
		constexpr int bow_id = 106;
		constexpr int shield_id = 107;
		constexpr int odd_item_id = 108;
		constexpr int penalty_10_row = 7;
		constexpr int resurrection_like_id = 109; // a 30% save beside a 10% damage penalty (HB-0388)
		constexpr int necklace_bonus_10_id = 110;
		constexpr int penalty_10 = 10;
		constexpr int save_35 = 35;
		constexpr int save_30 = 30;
		constexpr int save_20 = 20;
		constexpr int bonus_15 = 15;
		constexpr int bonus_10 = 10;
		constexpr std::uint16_t full_durability = 10;
		const auto effect_row = [](int id, game::item_effect kind, game::effect_trigger trigger, int value)
		{
			effect_definition effect;
			effect.id = id;
			effect.kind = static_cast<int>(kind);
			effect.trigger = static_cast<int>(trigger);
			effect.value_min = value;
			effect.value_max = value;
			return effect;
		};
		const auto item = [](int id, game::equip_position slot, game::item_sub_type sub_type,
		                     std::initializer_list<int> effect_ids)
		{
			item_definition definition;
			definition.id = id;
			definition.equip_position = static_cast<int>(slot);
			definition.item_sub_type = static_cast<int>(sub_type);
			std::size_t slot_index = 0;
			for (const int effect_id : effect_ids)
			{
				definition.effect_ids[slot_index++] = effect_id;
			}
			return definition;
		};
		item_service catalog;
		const game::effect_trigger on_cast = game::effect_trigger::on_cast;
		catalog.self_test_define_effect(effect_row(save_35_row, game::item_effect::mana_save, on_cast, save_35));
		catalog.self_test_define_effect(effect_row(save_30_row, game::item_effect::mana_save, on_cast, save_30));
		catalog.self_test_define_effect(effect_row(save_20_row, game::item_effect::mana_save, on_cast, save_20));
		catalog.self_test_define_effect(
			effect_row(bonus_15_row, game::item_effect::magic_damage_bonus, on_cast, bonus_15));
		catalog.self_test_define_effect(
			effect_row(bonus_10_row, game::item_effect::magic_damage_bonus, on_cast, bonus_10));
		catalog.self_test_define_effect(
			effect_row(save_on_use_row, game::item_effect::mana_save, game::effect_trigger::on_item_use, save_35));
		catalog.self_test_define_effect(
			effect_row(penalty_10_row, game::item_effect::magic_damage_penalty, on_cast, penalty_10));
		const game::item_sub_type wand = game::item_sub_type::wand;
		catalog.self_test_define(item(wand_35_id, game::equip_position::right_hand, wand, {save_35_row, bonus_15_row}));
		catalog.self_test_define(item(wand_30_id, game::equip_position::right_hand, wand, {save_30_row}));
		catalog.self_test_define(
			item(necklace_20_id, game::equip_position::neck, game::item_sub_type::none, {save_20_row}));
		catalog.self_test_define(item(wand_bonus_10_id, game::equip_position::right_hand, wand, {bonus_10_row}));
		catalog.self_test_define(item(sword_id, game::equip_position::right_hand, game::item_sub_type::dagger, {}));
		catalog.self_test_define(item(bow_id, game::equip_position::bow, game::item_sub_type::bow, {}));
		catalog.self_test_define(item(shield_id, game::equip_position::left_hand, game::item_sub_type::shield, {}));
		catalog.self_test_define(
			item(odd_item_id, game::equip_position::neck, game::item_sub_type::none, {save_on_use_row}));
		catalog.self_test_define(
			item(resurrection_like_id, game::equip_position::right_hand, wand, {save_30_row, penalty_10_row}));
		catalog.self_test_define(
			item(necklace_bonus_10_id, game::equip_position::neck, game::item_sub_type::none, {bonus_10_row}));

		const auto held = [](int id, std::uint8_t location)
		{
			net::inventory_item row;
			row.item_id = static_cast<std::uint32_t>(id);
			row.location = location;
			row.max_durability = full_durability;
			row.current_durability = full_durability;
			return row;
		};
		const auto worn = [&held](int id) { return held(id, location_equipped); };
		const auto bagged = [&held](int id) { return held(id, location_inventory); };
		net::inventory_item broken_wand = worn(wand_35_id);
		broken_wand.current_durability = 0;
		const auto gear = [&catalog](const std::vector<net::inventory_item>& inventory)
		{ return worn_cast_gear_of(inventory, catalog); };

		// 1. MANA SAVE: the equipped wand counts, the same wand in the bag or broken does not, saves sum, cap at 80.
		check(gear({worn(wand_35_id)}).mana_save_pct == save_35, "cast gear: an equipped wand's mana save counts");
		check(gear({bagged(wand_35_id)}).mana_save_pct == game::mana_save_pct_none &&
		          gear({broken_wand}).mana_save_pct == game::mana_save_pct_none,
		      "cast gear: the same wand in the bag, or broken in the hand, saves nothing");
		check(gear({worn(wand_30_id), worn(necklace_20_id)}).mana_save_pct == save_30 + save_20,
		      "cast gear: two equipped items' saves sum");
		check(gear({worn(wand_35_id), worn(wand_30_id), worn(necklace_20_id)}).mana_save_pct ==
		          game::mana_save_pct_cap,
		      "cast gear: three saves summing past 80 are capped at 80, 1999's MS max");
		check(gear({worn(odd_item_id)}).mana_save_pct == game::mana_save_pct_none,
		      "cast gear: a mana_save row that fires on_item_use is no on_cast save");
		// HB-0840 F.9: an affixed wand adds its Mana Save affix's own effect row to the type's; in the bag nothing
		constexpr int mana_save_affix_id = 60843;
		constexpr int mana_save_effect_id = 908443;
		constexpr int affix_save = 7;
		effect_definition mana_save_effect;
		mana_save_effect.id = mana_save_effect_id;
		mana_save_effect.kind = static_cast<int>(game::item_effect::mana_save);
		mana_save_effect.trigger = static_cast<int>(game::affix_trigger_of(game::item_effect::mana_save));
		mana_save_effect.value_min = affix_save;
		mana_save_effect.value_max = affix_save;
		catalog.self_test_define_effect(mana_save_effect);
		affix_definition mana_save_affix;
		mana_save_affix.id = mana_save_affix_id;
		mana_save_affix.internal_name = "hb0840_mana_save";
		mana_save_affix.affix_kind = static_cast<int>(game::affix_kind::suffix);
		mana_save_affix.item_classes = static_cast<int>(game::affix_item_class::weapon);
		mana_save_affix.effect_ids[0] = mana_save_effect_id;
		catalog.self_test_define_affix(mana_save_affix);
		const auto affixed = [](net::inventory_item row)
		{
			row.affix.affix_id = static_cast<std::uint16_t>(mana_save_affix_id);
			return row;
		};
		check(gear({affixed(worn(wand_30_id))}).mana_save_pct == save_30 + affix_save &&
		          gear({affixed(bagged(wand_30_id))}).mana_save_pct == game::mana_save_pct_none,
		      "cast gear: a worn Mana Save affix adds its effect row's value to the wand's save; in the bag nothing");

		// 2. THE 1999 ROUNDING: the kept share rounded down, never below one, a free spell stays free.
		constexpr int cost_30 = 30;
		constexpr int cost_30_at_35 = 19; // 30 x 0.65 = 19.5, truncated
		constexpr int cost_100 = 100;
		constexpr int cost_100_at_cap = 20;
		constexpr int save_past_cap = 95;
		check(game::mana_cost_after_save(cost_30, save_35) == cost_30_at_35 &&
		          game::mana_cost_after_save(cost_30, game::mana_save_pct_none) == cost_30 &&
		          game::mana_cost_after_save(1, game::mana_save_pct_cap) == game::mana_saved_cost_floor &&
		          game::mana_cost_after_save(0, save_35) == 0 &&
		          game::mana_cost_after_save(cost_100, save_past_cap) == cost_100_at_cap,
		      "cast gear: 30 at 35% costs 19, nothing saved costs 30, 1 never drops to 0, a free spell stays "
		      "free, and a save past the cap is read at 80");

		// 3. THE DAMAGE BONUS: a factor, composed as a product, and only from the hand.
		constexpr double factor_tolerance = 1e-9;
		constexpr int roll = 100;
		constexpr int roll_at_15 = 115;
		constexpr double berserk_like = 2.0;
		constexpr int roll_at_15_and_double = 230;
		const double one_wand = gear({worn(wand_35_id)}).magic_damage_factor;
		const double both = gear({worn(wand_35_id), worn(wand_bonus_10_id)}).magic_damage_factor;
		check(std::abs(one_wand - game::magic_damage_bonus_factor(bonus_15)) < factor_tolerance &&
		          gear({bagged(wand_35_id)}).magic_damage_factor == game::magic_damage_factor_normal,
		      "cast gear: an equipped 15% bonus is x1.15, the same wand in the bag x1.0");
		check(std::abs(both - game::magic_damage_bonus_factor(bonus_15) * game::magic_damage_bonus_factor(bonus_10)) <
		          factor_tolerance,
		      "cast gear: two bonuses compose as a product, as status output factors do");
		check(scale_damage_output(roll, fold_damage_output_factor(game::magic_damage_factor_normal, one_wand)) ==
		              roll_at_15 &&
		          scale_damage_output(roll, fold_damage_output_factor(berserk_like, one_wand)) == roll_at_15_and_double,
		      "cast gear: a 100 roll pays 115 with the wand, and 230 beside a doubling status factor");

		// 3b. THE DAMAGE PENALTY (the Resurrection Wand, user 2026-10-07): the same product, the other way.
		constexpr int roll_at_minus_10 = 90;
		constexpr int roll_at_plus_10_minus_10 = 99; // 100 x 1.10 x 0.90, clear of a rounding tie
		constexpr int penalty_past_whole = 150;
		const double penalised = gear({worn(resurrection_like_id)}).magic_damage_factor;
		const double mixed = gear({worn(resurrection_like_id), worn(necklace_bonus_10_id)}).magic_damage_factor;
		check(scale_damage_output(roll, penalised) == roll_at_minus_10 &&
		          gear({worn(resurrection_like_id)}).mana_save_pct == save_30 &&
		          gear({bagged(resurrection_like_id)}).magic_damage_factor == game::magic_damage_factor_normal,
		      "cast gear: a 100 roll lands 90 with an equipped 10% penalty (its 30% save still counts), 100 from the bag");
		check(scale_damage_output(roll, mixed) == roll_at_plus_10_minus_10,
		      "cast gear: a 10% bonus and a 10% penalty compose as one product - 100 lands 99, not 100");
		check(game::magic_damage_penalty_factor(penalty_past_whole) == 0.0 &&
		          game::magic_damage_penalty_factor(-penalty_10) == game::magic_damage_factor_normal,
		      "cast gear: a penalty past 100% reads as 100 (deals nothing, never negative); a negative one as none");

		// 4. THE HAND RULE (1999 Game.cpp:17586): free hands or a wand alone in the weapon hand.
		spell_definition needs_hands;
		needs_hands.requires_wand = true;
		spell_definition free_hands = needs_hands;
		free_hands.requires_wand = false;
		net::inventory_item broken_sword = worn(sword_id);
		broken_sword.current_durability = 0;
		const auto hands_open = [&catalog, &needs_hands](const std::vector<net::inventory_item>& inventory)
		{ return spell_hands_gate_open(needs_hands, inventory, catalog); };
		check(hands_open({}) && hands_open({worn(wand_35_id)}) && hands_open({worn(necklace_20_id)}),
		      "hand rule: empty hands, a wand, or a necklace cast");
		check(!hands_open({worn(sword_id)}) && !hands_open({worn(bow_id)}) && !hands_open({worn(shield_id)}) &&
		          !hands_open({worn(wand_35_id), worn(shield_id)}),
		      "hand rule: a sword, a bow, a shield - or a shield beside a wand - refuse");
		check(!hands_open({broken_sword}) && hands_open({bagged(sword_id), bagged(shield_id)}),
		      "hand rule: a broken sword still fills the hand; the same weapons in the bag do not");
		check(spell_hands_gate_open(free_hands, {worn(sword_id), worn(shield_id)}, catalog),
		      "hand rule: a spell with requires_wand 0 ignores what the hands hold");

		// 4b. BOTH HANDS (HB-0460): a bow fills both hands as a two-hander does - beside nothing in either hand.
		using ep = game::equip_position;
		check(game::occupies_both_hands(ep::bow) && game::occupies_both_hands(ep::two_hand) &&
		          !game::occupies_both_hands(ep::left_hand) && !game::occupies_both_hands(ep::right_hand),
		      "both hands: a bow and a two-hander fill both hands; a shield or a one-hander fills one");
		check(game::equip_positions_clash(ep::bow, ep::left_hand) &&
		          game::equip_positions_clash(ep::left_hand, ep::bow) &&
		          game::equip_positions_clash(ep::bow, ep::right_hand) &&
		          game::equip_positions_clash(ep::bow, ep::two_hand) &&
		          game::equip_positions_clash(ep::two_hand, ep::bow) && game::equip_positions_clash(ep::bow, ep::bow),
		      "both hands: a bow refuses a shield, a right-hand weapon, a two-hander and another bow");
		check(game::equip_positions_clash(ep::two_hand, ep::left_hand) &&
		          !game::equip_positions_clash(ep::left_hand, ep::right_hand) &&
		          !game::equip_positions_clash(ep::bow, ep::neck) && !game::equip_positions_clash(ep::bow, ep::none),
		      "both hands: a two-hander still refuses a shield; shield + sword, bow + necklace and an empty slot wear");
		// 5. THE ITEM GATE: nullopt is open; an id opens only when that item is worn and whole.
		spell_definition gated;
		gated.required_item_id = wand_30_id;
		check(spell_item_gate_open(spell_definition{}, {}), "item gate: a spell naming no item needs nothing");
		check(!spell_item_gate_open(gated, {}) && !spell_item_gate_open(gated, {bagged(wand_30_id)}) &&
		          !spell_item_gate_open(gated, {worn(wand_35_id)}),
		      "item gate: refused with no item, the item only in the bag, or another wand in the hand");
		net::inventory_item broken_gate_wand = worn(wand_30_id);
		broken_gate_wand.current_durability = 0;
		check(spell_item_gate_open(gated, {worn(wand_30_id)}) && !spell_item_gate_open(gated, {broken_gate_wand}),
		      "item gate: open with the item equipped, shut again once it is broken");
		return check.ok();
	}

	bool world_runtime::self_test_teleport_casts(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 3;
		constexpr std::uint32_t caster_id = 90;
		constexpr std::int64_t caster_character = 190;
		constexpr std::uint32_t watcher_id = 91;
		constexpr std::int64_t watcher_character = 191;
		constexpr std::uint32_t blocker_guid = creature_guid_base + 90;
		constexpr int ample_stat = 1'000;   // past every INT / level / SPI requirement
		constexpr int ample_mana = 100'000; // past the synthetic cost
		constexpr int teleport_mana = 7;
		constexpr int jump_tiles = 3;       // the landing offset from the caster's start
		constexpr int blocker_offset = 2;
		constexpr int synthetic_spell_id = 60'000; // inside the wire's u16, past every seeded id
		constexpr double past_wind_up = 60.0;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		check(rig.loaded && found_field.has_value(), "teleport casts: the catalogs load and a map has clear ground");
		if (!rig.loaded || !found_field.has_value())
		{
			return check.ok();
		}
		const game::map_data* map = maps.map_of(found_field->identity.id);
		const game::tile_coord centre = found_field->centre;

		// A wall with a standable neighbour well outside the clear square, so no test body sits near it.
		std::optional<game::tile_coord> wall;
		std::optional<game::tile_coord> beside_wall;
		constexpr std::array<game::tile_coord, 4> neighbour_steps = {
			game::tile_coord{1, 0}, game::tile_coord{-1, 0}, game::tile_coord{0, 1}, game::tile_coord{0, -1}};
		for (int y = 0; y < map->height && !wall.has_value(); ++y)
		{
			for (int x = 0; x < map->width && !wall.has_value(); ++x)
			{
				for (const game::tile_coord& step : neighbour_steps)
				{
					const int near_x = x + step.x;
					const int near_y = y + step.y;
					if (!map->is_passable(x, y) && map->is_passable(near_x, near_y) &&
					    game::chebyshev_distance(centre.x, centre.y, near_x, near_y) > field_half + 1)
					{
						wall = game::tile_coord{x, y};
						beside_wall = game::tile_coord{near_x, near_y};
						break;
					}
				}
			}
		}
		check(wall.has_value(), "teleport casts: the test map holds a wall with a standable neighbour");
		if (!wall.has_value())
		{
			return check.ok();
		}

		spell_definition teleport;
		teleport.id = synthetic_spell_id;
		teleport.spell_name = "selftest_teleport";
		teleport.behaviour = static_cast<int>(game::spell_behaviour::direct);
		teleport.target_kind = static_cast<int>(game::spell_target::destination);
		teleport.category = static_cast<int>(game::spell_category::support);
		teleport.mana_cost = teleport_mana;
		teleport.cast_range_tiles = game::attack_reach_tiles;
		teleport.retarget_each_tick = false;
		spell_outcome_def hop;
		hop.id = synthetic_spell_id;
		hop.kind = static_cast<int>(game::outcome_kind::teleport_to_aim);
		hop.target = static_cast<int>(game::outcome_target::target_tile);
		hop.beat_mode = beat_draw_mode::none;
		teleport.outcomes = {hop};
		check(spell_service::destination_pairing_fault(teleport).empty(),
		      "teleport casts: the synthetic spell pairs its destination target with its outcome");
		rig.spells.self_test_install(teleport);

		world_runtime& sim = *rig.sim;
		sim.m_clients.reserve(2); // the sessions are held by reference below
		client_session& player = sim.self_test_enter_player(caster_id, caster_character, found_field->identity, centre.x, centre.y);
		client_session& watcher = sim.self_test_enter_player(watcher_id, watcher_character, found_field->identity,
		                                                     centre.x, centre.y + 1);
		player.stats.intelligence = ample_stat;
		player.stats.level = ample_stat;
		player.stats.spirit = ample_stat;
		player.max_mp = ample_mana;
		player.current_mp = ample_mana;
		player.known_spells = {synthetic_spell_id};
		double at = 1000.0;
		npc placed = self_test_creature(blocker_guid, found_field->identity.id, centre.x + blocker_offset, centre.y);
		placed.entity.set_faction(game::faction::enemy);
		sim.add_npc(std::move(placed), at);
		npc& blocker = *sim.find_npc(blocker_guid); // looked up after the add: it may move the roster

		const auto notices_since = [&player](std::size_t mark)
		{
			std::vector<net::notice_code> codes;
			for (const net::message& sent : self_test_queued_messages(player, mark))
			{
				if (const std::optional<net::action_notice> notice = net::action_notice::deserialize(sent))
				{
					codes.push_back(static_cast<net::notice_code>(notice->code));
				}
			}
			return codes;
		};
		const auto said = [](const std::vector<net::notice_code>& codes, net::notice_code code)
		{ return std::find(codes.begin(), codes.end(), code) != codes.end(); };
		const auto release_at = [&](int x, int y)
		{
			net::spell_release_request request;
			request.spell_id = static_cast<std::uint16_t>(synthetic_spell_id);
			request.tile_x = static_cast<std::uint16_t>(x);
			request.tile_y = static_cast<std::uint16_t>(y);
			const std::size_t mark = player.conn.queued_bytes().size();
			sim.handle_spell_release(player, request, std::max(at, player.cast_resolve_seconds)); // once wound up
			return notices_since(mark);
		};
		const auto resolve = [&]()
		{
			at += past_wind_up;
			const std::size_t mark = player.conn.queued_bytes().size();
			sim.resolve_pending_casts(at);
			return notices_since(mark);
		};
		const auto held_armed = [&player]() { return player.cast_armed && !player.cast_released; };
		const auto stands_on = [&player](int x, int y)
		{ return player.entity.tile_x() == x && player.entity.tile_y() == y; };

		net::spell_arm_request arm_request;
		arm_request.spell_id = static_cast<std::uint16_t>(synthetic_spell_id);
		sim.handle_spell_arm(player, arm_request, at);
		const int paid = player.cast_mana_cost;
		check(player.cast_armed && paid > 0, "teleport casts: the destination spell arms and works out a mana cost");

		// 1. THE REFUSALS: each answers no_valid_target (out_of_range for reach), holds the arm and spends nothing.
		std::vector<net::notice_code> codes = release_at(centre.x, centre.y);
		check(held_armed() && said(codes, net::notice_code::no_valid_target) && player.current_mp == ample_mana,
		      "teleport casts: aiming at the caster's own tile is refused (code 14), the arm held, nothing spent");
		codes = release_at(centre.x + blocker_offset, centre.y);
		check(held_armed() && said(codes, net::notice_code::no_valid_target) && player.current_mp == ample_mana,
		      "teleport casts: aiming at a tile held by a living body is refused (code 14), the arm held");
		codes = release_at(centre.x, centre.y + 1);
		check(held_armed() && said(codes, net::notice_code::no_valid_target),
		      "teleport casts: aiming at another player's tile is refused (code 14), the arm held");
		codes = release_at(centre.x + teleport.cast_range_tiles + 1, centre.y);
		check(held_armed() && said(codes, net::notice_code::out_of_range) && player.current_mp == ample_mana,
		      "teleport casts: an aim past the range is refused (out_of_range, the existing gate), the arm held");
		sim.self_test_place(player, beside_wall->x, beside_wall->y);
		codes = release_at(wall->x, wall->y);
		check(held_armed() && said(codes, net::notice_code::no_valid_target) && player.current_mp == ample_mana,
		      "teleport casts: aiming at a wall, with no line of sight asked of the tile beside it, is refused (code 14)");
		sim.self_test_place(player, centre.x, centre.y);

		// 2. TAKEN DURING THE WIND-UP: the release goes, then the tile is held at the resolve - un-released, nothing paid.
		const int landing_x = centre.x + jump_tiles;
		codes = release_at(landing_x, centre.y);
		check(player.cast_released && codes.empty(), "teleport casts: a free tile within range releases the cast");
		sim.self_test_place(blocker, landing_x, centre.y);
		codes = resolve();
		check(held_armed() && said(codes, net::notice_code::no_valid_target) && stands_on(centre.x, centre.y) &&
		          player.current_mp == ample_mana,
		      "teleport casts: a tile taken during the wind-up un-releases the cast (code 14), the caster unmoved, no mana");

		// 3. THE LANDING: the body steps off, the same arm is released again and lands EXACTLY on the aim.
		sim.self_test_place(blocker, centre.x + blocker_offset, centre.y + blocker_offset);
		codes = release_at(landing_x, centre.y);
		check(player.cast_released, "teleport casts: the freed tile releases the held cast");
		const std::uint8_t aimed_facing = player.entity.facing();
		const std::size_t watched_mark = watcher.conn.queued_bytes().size();
		codes = resolve();
		check(!player.cast_armed && stands_on(landing_x, centre.y) && player.current_mp == ample_mana - paid,
		      std::format("teleport casts: the landing cast stands the caster on ({},{}) exactly and charges {} mana "
		                  "(stands on ({},{}), paid {})",
		                  landing_x, centre.y, paid, player.entity.tile_x(), player.entity.tile_y(),
		                  ample_mana - player.current_mp));
		check(player.entity.facing() == aimed_facing,
		      "teleport casts: the landing keeps the facing the release turned toward the aim");
		check(!self_test_queued_messages(watcher, watched_mark).empty(),
		      "teleport casts: a same-map landing is announced to the observers around it");

		// 4. A CORPSE DOES NOT HOLD A TILE, a living body does.
		sim.self_test_place(blocker, landing_x - 1, centre.y);
		check(!sim.destination_open(player, teleport, landing_x - 1, centre.y),
		      "teleport casts: a living body on the tile closes it");
		blocker.dead = true;
		sim.sync_tile(blocker);
		check(sim.destination_open(player, teleport, landing_x - 1, centre.y),
		      "teleport casts: a dead body's tile is open (corpses do not occupy)");
		blocker.dead = false;
		sim.sync_tile(blocker);

		// 5. THE EXACT LANDING AT THE WARP: the default slides to a free neighbour, the exact one aborts untouched.
		map_teleport onto_blocker{};
		onto_blocker.dest_map_id = found_field->identity.id;
		onto_blocker.dest_x = blocker.entity.tile_x();
		onto_blocker.dest_y = blocker.entity.tile_y();
		check(!sim.perform_warp(player, onto_blocker, warp_landing::exact) && stands_on(landing_x, centre.y),
		      "teleport casts: an exact warp onto a held tile aborts and leaves the caster where they stand");
		check(sim.perform_warp(player, onto_blocker) &&
		          !stands_on(blocker.entity.tile_x(), blocker.entity.tile_y()),
		      "teleport casts: the default warp onto the same tile does not stand on the held tile (it slides)");

		// 6. THE GM CLICK (HB-0678): a direct exact warp on a request, gated by role and toggle on every request, with
		//    no range, mana, cooldown or Magic gain, and NO spell involved: the Teleport spell is removed from the
		//    catalog first, so a pass proves the click reads no spell row.
		constexpr std::string_view shipped_teleport_name = "teleport";
		rig.spells.self_test_erase(shipped_teleport_name);
		rig.spells.self_test_erase(teleport.spell_name); // the synthetic destination spell, id 60000, as well
		check(rig.spells.definition_of_name(shipped_teleport_name) == nullptr &&
		          rig.spells.definition_of(synthetic_spell_id) == nullptr,
		      "gm teleport: the test runs with no 'teleport' spell and no destination-kind spell loaded");
		// the click's role gate is the /teleport row: absent, it refuses; present at role 50, a GM passes
		game::chat_command_def teleport_row;
		teleport_row.id = static_cast<std::uint16_t>(chat_commands::chat_command_id::teleport);
		teleport_row.invoker = "teleport";
		teleport_row.role_level = game::gm_role_level;
		teleport_row.parameters.push_back(game::chat_command_parameter_def{
			0, game::chat_value_kind::boolean, true, game::gm_role_level, "chatcmd.teleport.param.state", ""});
		static_cast<void>(sim.m_chat_commands.link({}));
		sim.self_test_place(player, centre.x, centre.y);
		sim.self_test_place(blocker, centre.x + blocker_offset, centre.y + blocker_offset);
		player.gm_available = true;
		player.role_level = game::gm_role_level;
		const int mana_before = player.current_mp;
		const std::size_t mastery_marks = player.masteries_unsaved.size();
		const auto click = [&](int x, int y)
		{
			net::gm_teleport_request request;
			request.tile_x = static_cast<std::uint16_t>(x);
			request.tile_y = static_cast<std::uint16_t>(y);
			const std::size_t mark = player.conn.queued_bytes().size();
			sim.handle_gm_teleport(player, request);
			at += past_wind_up;
			sim.resolve_pending_casts(at);
			return notices_since(mark);
		};
		const std::optional<net::gm_teleport_request> wire =
			net::gm_teleport_request::deserialize(net::gm_teleport_request{7, 9}.serialize());
		check(wire.has_value() && wire->tile_x == 7 && wire->tile_y == 9,
		      "gm teleport: the request round-trips its tile");
		player.gm_teleport = false;
		click(landing_x, centre.y);
		check(stands_on(centre.x, centre.y), "gm teleport: a GM with the toggle off is dropped, unmoved");
		player.gm_teleport = true;
		click(landing_x, centre.y);
		check(stands_on(centre.x, centre.y), "gm teleport: with no /teleport row loaded the click is refused");
		static_cast<void>(sim.m_chat_commands.link({teleport_row}));
		player.gm_teleport = false;
		click(landing_x, centre.y);
		check(stands_on(centre.x, centre.y), "gm teleport: with the row loaded, a GM with the toggle off is still dropped");
		player.gm_teleport = true;
		player.gm_available = false;
		click(landing_x, centre.y);
		check(stands_on(centre.x, centre.y), "gm teleport: a player's request is dropped even with the toggle on");
		player.gm_available = true;
		const std::size_t watch_mark = watcher.conn.queued_bytes().size();
		const std::size_t mover_mark = player.conn.queued_bytes().size();
		codes = click(landing_x, centre.y);
		check(stands_on(landing_x, centre.y) && codes.empty(), "gm teleport: a GM with the toggle on lands exactly on the tile");
		check(player.current_mp == mana_before && player.spell_cooldown_until.empty() && !player.cast_armed &&
		          player.masteries_unsaved.size() == mastery_marks && sim.m_pending_casts.empty(),
		      "gm teleport: no mana, no cooldown, no arm and no Magic gain");
		const auto visuals_since = [](client_session& session, std::size_t mark)
		{
			std::vector<net::gm_teleport_visual> found;
			for (const net::message& sent : self_test_queued_messages(session, mark))
			{
				if (const std::optional<net::gm_teleport_visual> visual = net::gm_teleport_visual::deserialize(sent))
				{
					found.push_back(*visual);
				}
			}
			return found;
		};
		const std::vector<net::gm_teleport_visual> seen_by_watcher = visuals_since(watcher, watch_mark);
		const std::vector<net::gm_teleport_visual> seen_by_mover = visuals_since(player, mover_mark);
		check(seen_by_watcher.size() == 1 && seen_by_mover.size() == 1 && seen_by_watcher[0].mover_id == caster_id &&
		          seen_by_watcher[0].from_x == centre.x && seen_by_watcher[0].from_y == centre.y &&
		          seen_by_watcher[0].to_x == landing_x && seen_by_watcher[0].to_y == centre.y,
		      "gm teleport: the mover and an observer each get gm_teleport_visual exactly once, with both ends");
		std::optional<game::tile_coord> far_tile;
		for (int y = 0; y < map->height && !far_tile.has_value(); ++y)
		{
			for (int x = 0; x < map->width && !far_tile.has_value(); ++x)
			{
				if (game::chebyshev_distance(landing_x, centre.y, x, y) > teleport.cast_range_tiles &&
				    map->is_passable(x, y) && !sim.tile_occupied(found_field->identity.id, x, y, caster_id))
				{
					far_tile = game::tile_coord{x, y};
				}
			}
		}
		check(far_tile.has_value(), "gm teleport: the test map holds a free tile past the spell's range");
		if (far_tile.has_value())
		{
			click(far_tile->x, far_tile->y);
			check(stands_on(far_tile->x, far_tile->y), "gm teleport: there is no range limit");
		}
		sim.self_test_place(player, centre.x, centre.y);
		codes = click(centre.x, centre.y);
		check(said(codes, net::notice_code::no_valid_target) && stands_on(centre.x, centre.y),
		      "gm teleport: the caster's own tile is refused (code 14)");
		codes = click(blocker.entity.tile_x(), blocker.entity.tile_y());
		check(said(codes, net::notice_code::no_valid_target) && stands_on(centre.x, centre.y),
		      "gm teleport: a tile held by a living body is refused (code 14)");
		codes = click(wall->x, wall->y);
		check(said(codes, net::notice_code::no_valid_target) && stands_on(centre.x, centre.y),
		      "gm teleport: a wall is refused (code 14)");

		// 7. THE /teleport COMMAND (HB-0678): on, off, a bare toggle, a fresh login off, a player refused.
		constexpr std::uint32_t login_object = 0x7F000501;
		constexpr std::int64_t login_character = 9501;
		chat_commands::cmd_teleport command;
		chat_commands::chat_command_context context{sim, caster_character, 0, game::gm_role_level, "gm"};
		const auto run = [&](std::vector<game::parsed_argument> args) { return command.execute(context, args); };
		const auto word = [](bool on)
		{
			game::parsed_argument argument;
			argument.value_kind = game::chat_value_kind::boolean;
			argument.text = on ? "on" : "off";
			argument.number = on ? 1 : 0;
			return argument;
		};
		player.gm_teleport = false;
		const chat_commands::chat_command_result turned_on = run({word(true)});
		const bool on_held = player.gm_teleport;
		const chat_commands::chat_command_result turned_off = run({word(false)});
		const bool off_held = !player.gm_teleport;
		check(turned_on.code == net::chat_command_notice::ok && on_held &&
		          turned_on.args == std::vector<std::string>{"chatcmd.teleport.on"} &&
		          turned_off.code == net::chat_command_notice::ok && off_held &&
		          turned_off.args == std::vector<std::string>{"chatcmd.teleport.off"},
		      "teleport command: on and off set the toggle and answer their keys");
		const chat_commands::chat_command_result toggled_up = run({});
		const bool toggled_on = player.gm_teleport;
		const chat_commands::chat_command_result toggled_down = run({});
		check(toggled_up.args == std::vector<std::string>{"chatcmd.teleport.on"} && toggled_on &&
		          toggled_down.args == std::vector<std::string>{"chatcmd.teleport.off"} && !player.gm_teleport,
		      "teleport command: a bare /teleport toggles");
		chat_commands::chat_command_context absent{sim, login_character, 0, game::gm_role_level, "nobody"};
		check(command.execute(absent, {}).code == net::chat_command_notice::command_failed,
		      "teleport command: a caller not in the world fails without a change");
		static_cast<void>(run({word(true)}));
		chat_commands::chat_command_manager manager;
		manager.add<chat_commands::cmd_teleport>(chat_commands::chat_command_id::teleport);
		game::chat_command_def row;
		row.id = static_cast<std::uint16_t>(chat_commands::chat_command_id::teleport);
		row.invoker = "teleport";
		row.role_level = game::gm_role_level;
		row.parameters.push_back(game::chat_command_parameter_def{
			0, game::chat_value_kind::boolean, true, game::gm_role_level, "chatcmd.teleport.param.state", ""});
		check(manager.link({row}) == 1, "teleport command: the row links to its class");
		net::chat_command_request request;
		request.command_id = row.id;
		const chat_commands::chat_command_manager::resolution refused =
			manager.resolve(request, game::player_role_level);
		const chat_commands::chat_command_manager::resolution allowed = manager.resolve(request, game::gm_role_level);
		check(refused.reason == chat_commands::chat_command_reason::role_too_low &&
		          refused.reply.code == net::chat_command_notice::unknown_command &&
		          allowed.reason == chat_commands::chat_command_reason::ok,
		      "teleport command: a player (role below 50) is answered unknown_command, a GM runs it");
		// a fresh login: a new session starts with the toggle off, however the last one ended (checked last: the
		// roster may move the sessions held above)
		client_session& relogged =
			sim.self_test_enter_player(login_object, login_character, found_field->identity, centre.x, centre.y);
		check(!relogged.gm_teleport, "teleport command: a fresh login starts with the toggle off");

		return check.ok();
	}

	const spell_definition* world_runtime::self_test_gate_spell_on_wand(self_test_rig& rig)
	{
		namespace game = hb::shared::game;
		const spell_definition* base = nullptr;
		for (const auto& [id, spell] : rig.spells.definitions())
		{
			const bool castable = spell.behaviour != static_cast<int>(game::spell_behaviour::unimplemented);
			if (castable && spell.requires_wand && !spell.required_item_id.has_value() && spell.mana_cost > 0 &&
			    (base == nullptr || id < base->id))
			{
				base = &spell;
			}
		}
		const item_definition* wand = nullptr;
		for (const auto& [id, item] : rig.items.definitions())
		{
			if (item.item_sub_type == static_cast<int>(game::item_sub_type::wand) &&
			    item.equip_position == static_cast<int>(game::equip_position::right_hand) &&
			    (wand == nullptr || id < wand->id))
			{
				wand = &item;
			}
		}
		if (base == nullptr || wand == nullptr)
		{
			return nullptr;
		}
		int unused_spell_id = 0;
		for (const auto& [id, spell] : rig.spells.definitions())
		{
			unused_spell_id = std::max(unused_spell_id, id + 1);
		}
		spell_definition fixture = *base;
		fixture.id = unused_spell_id;
		fixture.spell_name = "self_test_item_gated";
		fixture.required_item_id = wand->id;
		rig.spells.self_test_install(std::move(fixture));
		return rig.spells.definition_of(unused_spell_id);
	}

	bool world_runtime::self_test_gear_casts(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 3;
		constexpr std::uint32_t player_id = 88;
		constexpr std::int64_t player_character = 188;
		constexpr std::uint32_t target_guid = creature_guid_base + 88;
		constexpr int target_hp = 10'000;
		constexpr int ample_stat = 1'000;   // past every seeded INT / level / SPI requirement
		constexpr int ample_mana = 100'000; // past every seeded mana cost
		constexpr int low_hp = 1;
		constexpr std::uint64_t gate_item_row_id = 2001;
		constexpr std::uint64_t weapon_row_id = 2002;
		constexpr std::uint64_t potion_row_id = 2003;
		constexpr std::uint32_t potion_stack = 2;
		constexpr double past_wind_up = 60.0; // past every seeded cast_ms
		constexpr int fixed_roll = 100;
		constexpr int fixed_roll_at_15 = 115;
		constexpr int bonus_15 = 15;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		check(rig.loaded && found_field.has_value(), "gear casts: the catalogs load and a map has clear ground");
		if (!rig.loaded || !found_field.has_value())
		{
			return check.ok();
		}

		// The shipped content, found by what it is, never by id: the item-gated spell and its item, a castable
		// requires_wand spell with no item, a weapon-hand weapon that is no wand, a damage spell, and a use potion.
		const spell_definition* gated = nullptr;
		const spell_definition* hands_spell = nullptr;
		const spell_definition* damage_spell = nullptr;
		for (const auto& [id, spell] : rig.spells.definitions())
		{
			const bool castable = spell.behaviour != static_cast<int>(game::spell_behaviour::unimplemented);
			if (castable && spell.required_item_id.has_value() &&
			    rig.items.definition_of(*spell.required_item_id) != nullptr && (gated == nullptr || id < gated->id))
			{
				gated = &spell;
			}
			if (castable && spell.requires_wand && !spell.required_item_id.has_value() && spell.mana_cost > 0 &&
			    (hands_spell == nullptr || id < hands_spell->id))
			{
				hands_spell = &spell;
			}
			const bool damages = std::any_of(spell.outcomes.begin(), spell.outcomes.end(), [](const spell_outcome_def& o)
			                                 { return o.kind == static_cast<int>(game::outcome_kind::damage); });
			if (castable && damages && (damage_spell == nullptr || id < damage_spell->id))
			{
				damage_spell = &spell;
			}
		}
		const item_definition* weapon = nullptr;
		const item_definition* potion = nullptr;
		for (const auto& [id, item] : rig.items.definitions())
		{
			if (item.equip_position == static_cast<int>(game::equip_position::right_hand) &&
			    item.item_sub_type != static_cast<int>(game::item_sub_type::wand) &&
			    (weapon == nullptr || id < weapon->id))
			{
				weapon = &item;
			}
			const effect_definition* use = rig.items.effect_fired_on(item, game::effect_trigger::on_item_use);
			if (use != nullptr && use->kind == static_cast<int>(game::item_effect::heal) &&
			    (potion == nullptr || id < potion->id))
			{
				potion = &item;
			}
		}
		// No seeded spell names an item since the item rebuild (0040): gate one on the seeded wand instead.
		if (gated == nullptr)
		{
			gated = self_test_gate_spell_on_wand(rig);
		}
		const bool seeded = gated != nullptr && hands_spell != nullptr && damage_spell != nullptr && weapon != nullptr &&
		                    potion != nullptr;
		check(seeded, "gear casts: hb_world holds an item-gated spell and its item, a requires_wand spell, a damage "
		              "spell, a weapon-hand weapon and a healing potion (HB-0388 seed)");
		if (!seeded)
		{
			return check.ok();
		}
		const item_definition& gate_item = *rig.items.definition_of(*gated->required_item_id);

		world_runtime& sim = *rig.sim;
		sim.m_clients.reserve(1); // the session is held by reference below
		const game::tile_coord centre = found_field->centre;
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, found_field->identity, centre.x, centre.y);
		player.stats.intelligence = ample_stat;
		player.stats.level = ample_stat;
		player.stats.spirit = ample_stat;
		player.max_mp = ample_mana;
		player.current_mp = ample_mana;
		player.known_spells = {gated->id, hands_spell->id};

		const auto hold = [&player](std::uint64_t row_id, const item_definition& def, std::uint32_t quantity,
		                            std::uint8_t location)
		{
			net::inventory_item row;
			row.id = row_id;
			row.item_id = static_cast<std::uint32_t>(def.id);
			row.quantity = quantity;
			row.location = location;
			row.max_durability = static_cast<std::uint16_t>(def.max_durability);
			row.current_durability = row.max_durability;
			player.inventory.push_back(row);
		};
		const auto move_to = [&player](std::uint64_t row_id, std::uint8_t location)
		{
			for (net::inventory_item& row : player.inventory)
			{
				if (row.id == row_id)
				{
					row.location = location;
				}
			}
		};
		// The notices one call queued, in order.
		const auto notices_since = [&player](std::size_t mark)
		{
			std::vector<net::notice_code> codes;
			for (const net::message& sent : self_test_queued_messages(player, mark))
			{
				if (const std::optional<net::action_notice> notice = net::action_notice::deserialize(sent))
				{
					codes.push_back(static_cast<net::notice_code>(notice->code));
				}
			}
			return codes;
		};
		const auto said = [](const std::vector<net::notice_code>& codes, net::notice_code code)
		{ return std::find(codes.begin(), codes.end(), code) != codes.end(); };
		double at = 1000.0;
		const auto arm = [&sim, &player, &notices_since, &at](const spell_definition& spell)
		{
			net::spell_arm_request request;
			request.spell_id = static_cast<std::uint16_t>(spell.id);
			const std::size_t mark = player.conn.queued_bytes().size();
			sim.handle_spell_arm(player, request, at);
			return notices_since(mark);
		};
		const auto release = [&sim, &player, &notices_since, &at](const spell_definition& spell)
		{
			net::spell_release_request request;
			request.spell_id = static_cast<std::uint16_t>(spell.id);
			request.tile_x = static_cast<std::uint16_t>(player.entity.tile_x());
			request.tile_y = static_cast<std::uint16_t>(player.entity.tile_y());
			const std::size_t mark = player.conn.queued_bytes().size();
			sim.handle_spell_release(player, request, std::max(at, player.cast_resolve_seconds)); // once wound up
			return notices_since(mark);
		};
		const auto resolve = [&sim, &player, &notices_since, &at]()
		{
			at += past_wind_up;
			const std::size_t mark = player.conn.queued_bytes().size();
			sim.resolve_pending_casts(at);
			return notices_since(mark);
		};

		// 1. THE ITEM GATE AT ARM: refused before any cost, nothing armed, item_required said; armed with the item.
		hold(gate_item_row_id, gate_item, 1, location_inventory);
		std::vector<net::notice_code> codes = arm(*gated);
		check(!player.cast_armed && player.current_mp == ample_mana && said(codes, net::notice_code::item_required),
		      "gear casts: the gated spell, its item only in the bag, arms nothing, spends nothing, says item_required");
		move_to(gate_item_row_id, location_equipped);
		codes = arm(*gated);
		check(player.cast_armed && codes.empty(), "gear casts: with its item equipped the gated spell arms");

		// 2. AT RELEASE: the item taken off refuses the click and holds the arm; worn again, the release goes.
		move_to(gate_item_row_id, location_inventory);
		codes = release(*gated);
		check(player.cast_armed && !player.cast_released && said(codes, net::notice_code::item_required),
		      "gear casts: a release with the item taken off is refused, the arm held, item_required said");
		move_to(gate_item_row_id, location_equipped);
		codes = release(*gated);
		check(player.cast_released, "gear casts: the release goes once the item is worn again");

		// 3. AT RESOLVE: the item let go after the release ends the cast unpaid.
		move_to(gate_item_row_id, location_inventory);
		codes = resolve();
		check(!player.cast_armed && player.current_mp == ample_mana && said(codes, net::notice_code::item_required),
		      "gear casts: the item let go before the resolve cancels the cast unpaid, item_required said");

		// 4. PAID WITH THE ITEM, LESS ITS MANA SAVE.
		move_to(gate_item_row_id, location_equipped);
		static_cast<void>(arm(*gated));
		static_cast<void>(release(*gated));
		static_cast<void>(resolve());
		const int expected_cost = game::mana_cost_after_save(
			gated->mana_cost, worn_cast_gear_of(player.inventory, rig.items).mana_save_pct);
		check(!player.cast_armed && player.current_mp == ample_mana - expected_cost,
		      std::format("gear casts: the gated spell resolves with its item worn and costs {} of its {} mana (the "
		                  "item's save applied; paid {})",
		                  expected_cost, gated->mana_cost, ample_mana - player.current_mp));

		// 5. THE HAND RULE: a weapon in the weapon hand refuses before any cost; free hands cast.
		player.current_mp = ample_mana;
		move_to(gate_item_row_id, location_inventory);
		hold(weapon_row_id, *weapon, 1, location_equipped);
		codes = arm(*hands_spell);
		check(!player.cast_armed && player.current_mp == ample_mana && said(codes, net::notice_code::hands_not_free),
		      std::format("gear casts: '{}' with '{}' in the weapon hand arms nothing, spends nothing, says "
		                  "hands_not_free",
		                  hands_spell->spell_name, weapon->item_name));
		move_to(weapon_row_id, location_inventory);
		codes = arm(*hands_spell);
		check(player.cast_armed && codes.empty(), "gear casts: with free hands the same spell arms");
		move_to(weapon_row_id, location_equipped);
		codes = release(*hands_spell);
		check(player.cast_armed && !player.cast_released && said(codes, net::notice_code::hands_not_free),
		      "gear casts: a weapon taken up before the release refuses the click and holds the arm");
		sim.handle_spell_cancel(player, net::spell_cancel_request{}, at);
		move_to(weapon_row_id, location_inventory);

		// 6. THE DAMAGE BONUS ON A LANDED HIT: a fixed 100 roll pays 100 bare-handed and 115 with a 15% factor.
		npc placed = self_test_creature(target_guid, found_field->identity.id, centre.x + 1, centre.y);
		placed.entity.set_faction(game::faction::enemy);
		placed.max_hp = target_hp;
		placed.current_hp = target_hp;
		npc& target = sim.add_npc(std::move(placed), at);
		spell_definition fixed = *damage_spell;
		const auto damage_row = std::find_if(fixed.outcomes.begin(), fixed.outcomes.end(), [](const spell_outcome_def& o)
		                                     { return o.kind == static_cast<int>(game::outcome_kind::damage); });
		spell_outcome_def outcome = *damage_row;
		outcome.magnitude_min = fixed_roll;
		outcome.magnitude_max = fixed_roll;
		outcome.magnitude_bonus = 0;
		outcome.scale_stat = 0;
		outcome.chance_pct = outcome_chance_certain_pct;
		fixed.outcomes = {outcome};
		const auto strike = [&sim, &player, &target, &fixed, &found_field, &at](std::uint32_t cast_id, double factor)
		{
			pending_cast cast;
			cast.cast_id = cast_id;
			cast.caster_id = player.entity.id();
			cast.map_id = found_field->identity.id;
			cast.caster_identity = game::identity_of_player(player.entity);
			cast.safe_attack = false;
			cast.spell = fixed;
			cast.caster_stats = player.stats;
			cast.caster_magic_damage_factor = factor;
			scheduled_application application;
			application.tile_x = target.entity.tile_x();
			application.tile_y = target.entity.tile_y();
			const int before = target.current_hp;
			sim.apply_spell_beat(cast, application, &player, at);
			return before - target.current_hp;
		};
		constexpr std::uint32_t bare_cast_id = 9001;
		constexpr std::uint32_t wand_cast_id = 9002;
		const int bare = strike(bare_cast_id, game::magic_damage_factor_normal);
		const int boosted = strike(wand_cast_id, game::magic_damage_bonus_factor(bonus_15));
		check(bare == fixed_roll && boosted == fixed_roll_at_15,
		      std::format("gear casts: a fixed {} roll of '{}' lands {} bare and {} with a 15% bonus (got {} and {})",
		                  fixed_roll, damage_spell->spell_name, fixed_roll, fixed_roll_at_15, bare, boosted));

		// 7. A POTION THROUGH ITS EFFECT SLOT: the on_item_use row heals within its band and spends one unit.
		const effect_definition& heal = *rig.items.effect_fired_on(*potion, game::effect_trigger::on_item_use);
		player.max_hp = target_hp;
		player.current_hp = low_hp;
		hold(potion_row_id, *potion, potion_stack, location_inventory);
		net::use_item_request use;
		use.row_id = potion_row_id;
		sim.handle_use_item(player, use, at);
		const int healed = player.current_hp - low_hp;
		const auto left = std::find_if(player.inventory.begin(), player.inventory.end(),
		                               [](const net::inventory_item& row) { return row.id == potion_row_id; });
		check(healed >= heal.value_min && healed <= heal.value_max && left != player.inventory.end() &&
		          left->quantity == potion_stack - 1,
		      std::format("gear casts: '{}' heals {} through its on_item_use slot (band {}..{}) and spends one unit",
		                  potion->item_name, healed, heal.value_min, heal.value_max));
		return check.ok();
	}

	// --- HB-0466: rings on either finger, the full-body suit, and cure_poison ---

	bool world_runtime::self_test_item_slot_codes(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;
		using ep = game::equip_position;

		constexpr int field_half = 3;
		constexpr std::uint32_t player_id = 87;
		constexpr std::int64_t player_character = 187;
		// Test-only definitions, numbered clear of any seeded item / effect id.
		constexpr int ring_id = 990'001;
		constexpr int suit_id = 990'002;
		constexpr int helm_id = 990'003;
		constexpr int boots_id = 990'004;
		constexpr int necklace_id = 990'005;
		constexpr int cure_id = 990'006;
		constexpr int cure_effect_row = 990'001;
		constexpr std::uint64_t first_ring = 3001;
		constexpr std::uint64_t second_ring = 3002;
		constexpr std::uint64_t third_ring = 3003;
		constexpr std::uint64_t suit_row_id = 3004;
		constexpr std::uint64_t helm_row_id = 3005;
		constexpr std::uint64_t boots_row_id = 3006;
		constexpr std::uint64_t necklace_row_id = 3007;
		constexpr std::uint64_t cure_row_id = 3008;
		constexpr std::uint32_t cure_stack = 2;
		constexpr int poison_magnitude = 1;
		constexpr int poison_ms = 60'000;

		// 1. THE SHARED RULES: a ring fits either finger and nothing else; the suit clashes with clothing only.
		check(game::fits_slot(ep::finger, ep::right_finger) && game::fits_slot(ep::finger, ep::left_finger) &&
		          !game::fits_slot(ep::finger, ep::neck) && game::fits_slot(ep::head, ep::head) &&
		          !game::fits_slot(ep::none, ep::none),
		      "item slots: a ring fits finger 10 or 11, nothing else; a helm fits the head");
		check(game::equip_positions_clash(ep::full_body, ep::head) && game::equip_positions_clash(ep::feet, ep::full_body) &&
		          game::equip_positions_clash(ep::full_body, ep::back) &&
		          !game::equip_positions_clash(ep::full_body, ep::neck) &&
		          !game::equip_positions_clash(ep::full_body, ep::right_finger) &&
		          !game::equip_positions_clash(ep::full_body, ep::right_hand),
		      "item slots: a full_body clashes with head, feet and back, never neck, a finger or a hand");
		check(game::choose_finger_slot(false, false) == ep::right_finger &&
		          game::choose_finger_slot(true, false) == ep::left_finger &&
		          game::choose_finger_slot(false, true) == ep::right_finger &&
		          game::choose_finger_slot(true, true) == ep::right_finger,
		      "item slots: a ring takes the right finger, else the left, else replaces the right");

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		const status_effect_definition* poison = rig.spells.status_of_name(cure_poison_status_name);
		check(rig.loaded && found_field.has_value() && poison != nullptr,
		      "item slots: the catalogs load, a map has clear ground, and the poison status exists");
		if (!rig.loaded || !found_field.has_value() || poison == nullptr)
		{
			return check.ok();
		}
		const auto define = [&rig](int id, ep position, int effect_row)
		{
			item_definition definition;
			definition.id = id;
			definition.equip_position = static_cast<int>(position);
			definition.effect_ids[0] = effect_row;
			rig.items.self_test_define(definition);
		};
		effect_definition cure;
		cure.id = cure_effect_row;
		cure.kind = static_cast<int>(game::item_effect::cure_poison);
		cure.trigger = static_cast<int>(game::effect_trigger::on_item_use);
		rig.items.self_test_define_effect(cure);
		define(ring_id, ep::finger, game::no_item_effect);
		define(suit_id, ep::full_body, game::no_item_effect);
		define(helm_id, ep::head, game::no_item_effect);
		define(boots_id, ep::feet, game::no_item_effect);
		define(necklace_id, ep::neck, game::no_item_effect);
		define(cure_id, ep::none, cure_effect_row);

		world_runtime& sim = *rig.sim;
		sim.m_clients.reserve(1); // the session is held by reference below
		const game::tile_coord centre = found_field->centre;
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, found_field->identity, centre.x, centre.y);
		const auto hold = [&player](std::uint64_t row_id, int item_id, std::uint32_t quantity)
		{
			net::inventory_item row;
			row.id = row_id;
			row.item_id = static_cast<std::uint32_t>(item_id);
			row.quantity = quantity;
			row.location = location_inventory;
			player.inventory.push_back(row);
		};
		const auto row_of = [&player](std::uint64_t row_id) -> const net::inventory_item&
		{
			return *std::find_if(player.inventory.begin(), player.inventory.end(),
			                     [row_id](const net::inventory_item& row) { return row.id == row_id; });
		};
		const auto worn_in = [&row_of](std::uint64_t row_id, ep slot)
		{
			const net::inventory_item& row = row_of(row_id);
			return row.location == location_equipped && row.worn_slot == static_cast<std::uint8_t>(slot);
		};
		const auto bagged = [&row_of](std::uint64_t row_id)
		{
			const net::inventory_item& row = row_of(row_id);
			return row.location == location_inventory && row.worn_slot == 0;
		};
		const auto equip = [&sim, &player](std::uint64_t row_id, ep target)
		{
			net::equip_request request;
			request.row_id = row_id;
			request.target_slot = static_cast<std::uint8_t>(target);
			sim.handle_equip(player, request);
		};
		for (const std::uint64_t row_id : {first_ring, second_ring, third_ring})
		{
			hold(row_id, ring_id, 1);
		}
		hold(suit_row_id, suit_id, 1);
		hold(helm_row_id, helm_id, 1);
		hold(boots_row_id, boots_id, 1);
		hold(necklace_row_id, necklace_id, 1);
		hold(cure_row_id, cure_id, cure_stack);

		// 2. RINGS: two fit, recorded as 10 and 11; a third replaces the right; a named finger is honoured.
		equip(first_ring, ep::none);
		equip(second_ring, ep::none);
		check(worn_in(first_ring, ep::right_finger) && worn_in(second_ring, ep::left_finger),
		      "rings: the first goes on the right finger (10), the second on the left (11)");
		equip(third_ring, ep::none);
		check(bagged(first_ring) && worn_in(second_ring, ep::left_finger) && worn_in(third_ring, ep::right_finger),
		      "rings: a third with both fingers taken replaces the right-finger ring");
		equip(first_ring, ep::left_finger);
		check(worn_in(first_ring, ep::left_finger) && bagged(second_ring) && worn_in(third_ring, ep::right_finger),
		      "rings: a ring dropped on the left finger displaces only that finger's ring");
		equip(third_ring, ep::left_finger);
		check(worn_in(third_ring, ep::left_finger) && bagged(first_ring),
		      "rings: a worn ring moved to the other finger displaces the ring there");
		equip(second_ring, ep::neck);
		equip(helm_row_id, ep::left_finger);
		check(bagged(second_ring) && bagged(helm_row_id),
		      "rings: a ring named for the neck, or a helm named for a finger, is refused");

		// 3. THE SUIT: it clears head and feet but keeps the necklace and the ring; a helm then clears the suit.
		equip(helm_row_id, ep::none);
		equip(boots_row_id, ep::none);
		equip(necklace_row_id, ep::none);
		equip(suit_row_id, ep::none);
		check(worn_in(suit_row_id, ep::full_body) && bagged(helm_row_id) && bagged(boots_row_id) &&
		          worn_in(necklace_row_id, ep::neck) && worn_in(third_ring, ep::left_finger),
		      "full body: the suit unequips the helm and boots, keeps the necklace and the ring");
		equip(helm_row_id, ep::none);
		check(worn_in(helm_row_id, ep::head) && bagged(suit_row_id) && worn_in(necklace_row_id, ep::neck),
		      "full body: a helm put on over the suit takes the suit off");

		// 4. CURE POISON: the potion ends the poison status and spends one unit.
		static_cast<void>(sim.m_script_bridge.set_status_effect(player.entity.id(), cure_poison_status_name,
		                                                        poison_magnitude, poison_ms, player.entity.id()));
		const auto poisoned = [&player, poison]()
		{
			return std::any_of(player.statuses.begin(), player.statuses.end(), [poison](const active_status& status)
			                   { return status.status_effect_id == poison->id; });
		};
		const bool was_poisoned = poisoned();
		net::use_item_request use;
		use.row_id = cure_row_id;
		sim.handle_use_item(player, use, 1000.0);
		check(was_poisoned && !poisoned() && row_of(cure_row_id).quantity == cure_stack - 1,
		      "cure poison: a poisoned player who uses the item is poisoned no longer, and one unit is spent");
		return check.ok();
	}

	// --- HB-0395 phase 1 groundwork (server-A): the single points the creature hooks will fire from ---

	bool world_runtime::self_test_health_funnel_outcome(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 3;
		constexpr std::uint32_t victim_id = 89;
		constexpr std::int64_t victim_character = 189;
		constexpr std::uint32_t shooter_id = 90;
		constexpr std::int64_t shooter_character = 190;
		constexpr std::uint32_t creature_guid = creature_guid_base + 89;
		constexpr std::uint32_t absent_caster = creature_guid_base + 90; // no such creature: a caster already reaped
		constexpr std::uint32_t beat_cast_id = 9501;
		constexpr std::uint32_t test_field_id = 9502;
		constexpr int shooter_east = 2;  // the shooter stands two tiles east of the victim
		constexpr int creature_south = 1; // the creature one tile south of it, out of the spell's tile
		constexpr int pool_hp = 1000;    // outlasts every blow until the last scene kills on purpose
		constexpr int blow = 7;
		constexpr int arrow_raw = 9;
		constexpr int poison_magnitude = 5;
		constexpr double poison_seconds = 30.0;
		constexpr double start = 1000.0;
		constexpr double just_after = 0.001;
		constexpr int overkill_factor = 2; // a blow twice what is left: the funnel reports it whole

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		check(rig.loaded && found_field.has_value(), "health funnel: the catalogs load and a map has clear ground");
		if (!rig.loaded || !found_field.has_value())
		{
			return check.ok();
		}
		const game::tile_coord centre = found_field->centre;
		const std::int64_t map_id = found_field->identity.id;
		const game::map_data* field_map = maps.map_of(map_id);
		const status_effect_definition* poison = rig.spells.status_of_name("poison");
		const bool ready = poison != nullptr && poison->default_tick_ms > 0 && maps.damage_allowed(map_id) &&
		                   field_map != nullptr && !hb::shared::game::is_no_damage_tile(*field_map, centre.x, centre.y) &&
		                   !hb::shared::game::is_no_damage_tile(*field_map, centre.x + shooter_east, centre.y);
		check(ready, "health funnel: hb_world holds a periodic poison and the test ground allows damage");
		if (!ready)
		{
			return check.ok();
		}

		world_runtime& sim = *rig.sim;
		sim.m_clients.reserve(2); // both sessions are held by reference below
		client_session& victim =
			sim.self_test_enter_player(victim_id, victim_character, found_field->identity, centre.x, centre.y);
		client_session& shooter = sim.self_test_enter_player(shooter_id, shooter_character, found_field->identity,
		                                                     centre.x + shooter_east, centre.y);
		victim.max_hp = pool_hp;
		victim.current_hp = pool_hp;
		npc placed = self_test_creature(creature_guid, map_id, centre.x, centre.y + creature_south);
		placed.max_hp = pool_hp;
		placed.current_hp = pool_hp;
		npc& creature = sim.add_npc(std::move(placed), start);
		double at = start;

		// 1. THE FUNNEL'S OWN ANSWER: the damage it applied, never the number it was handed for a heal or an evade.
		const health_outcome hurt =
			sim.apply_health_delta(victim, -blow, health_source{}, nullptr, at, damage_delivery::melee);
		check(hurt.damage == blow && !hurt.killed && victim.current_hp == pool_hp - blow &&
		          sim.m_funnel_record.last_delivery == damage_delivery::melee,
		      "health funnel: a blow on a player returns the damage applied and records its delivery");
		const health_outcome mended =
			sim.apply_health_delta(victim, blow, health_source{}, nullptr, at, damage_delivery::other);
		check(mended.damage == 0 && !mended.killed && victim.current_hp == pool_hp,
		      "health funnel: a heal returns no damage");
		creature.leash_pulled = true; // heading home, and the striker is nowhere: the blow is evaded
		const health_outcome evaded = sim.apply_health_delta(creature, -blow, health_source{nullptr, absent_caster},
		                                                     nullptr, at, damage_delivery::melee);
		creature.leash_pulled = false;
		check(evaded.damage == 0 && !evaded.killed && creature.current_hp == pool_hp,
		      "health funnel: a creature's evade returns no damage");

		// What one caller showed and what the victim actually lost.
		struct shown_blow
		{
			bool sent = false;
			int shown = 0;
			int taken = 0;
		};
		const auto spell_hit_since = [](const client_session& listener, std::size_t mark, std::uint32_t target)
		{
			shown_blow seen;
			for (const net::message& sent : self_test_queued_messages(listener, mark))
			{
				const std::optional<net::spell_hit> hit = net::spell_hit::deserialize(sent);
				if (hit.has_value() && hit->target_id == target)
				{
					seen.sent = true;
					seen.shown = hit->amount;
				}
			}
			return seen;
		};

		// 2. A SPELL BEAT stamps the funnel's number: an arriving player's grace shows 0, not the roll.
		spell_outcome_def burst;
		burst.ordinal = 1;
		burst.kind = static_cast<int>(game::outcome_kind::damage);
		burst.magnitude_min = blow;
		burst.magnitude_max = blow;
		pending_cast beat_cast;
		beat_cast.cast_id = beat_cast_id;
		beat_cast.caster_id = absent_caster;
		beat_cast.kind = caster_kind::creature;
		beat_cast.target_rule = cast_target_rule::everyone; // no faction question: the number is under test
		beat_cast.map_id = map_id;
		beat_cast.spell.category = static_cast<int>(game::spell_category::offensive);
		beat_cast.spell.outcomes.push_back(burst);
		scheduled_application on_victim;
		on_victim.tile_x = victim.entity.tile_x();
		on_victim.tile_y = victim.entity.tile_y();
		const auto beat = [&]()
		{
			const std::size_t mark = victim.conn.queued_bytes().size();
			const int before = victim.current_hp;
			sim.apply_spell_beat(beat_cast, on_victim, nullptr, at);
			shown_blow seen = spell_hit_since(victim, mark, victim_id);
			seen.taken = before - victim.current_hp;
			return seen;
		};
		sim.begin_arrival_grace(victim, at);
		const shown_blow graced_beat = beat();
		check(graced_beat.sent && graced_beat.shown == 0 && graced_beat.taken == 0 &&
		          sim.m_funnel_record.last_delivery == damage_delivery::spell,
		      std::format("health funnel: a spell on an arriving player shows what the grace let through, 0 (showed "
		                  "{}, took {})",
		                  graced_beat.shown, graced_beat.taken));
		sim.end_arrival_grace(victim);
		const shown_blow open_beat = beat();
		check(open_beat.sent && open_beat.shown == blow && open_beat.taken == blow,
		      "health funnel: a spell on a settled player shows the damage it took");

		// 3. AN ARROW, the same: the shooter is told what the target lost.
		pending_arrow arrow;
		arrow.attacker_id = shooter_id;
		arrow.target_id = victim_id;
		arrow.map_id = map_id;
		arrow.raw_damage = arrow_raw;
		const auto shoot = [&]()
		{
			const std::size_t mark = shooter.conn.queued_bytes().size();
			const int before = victim.current_hp;
			sim.land_arrow(arrow, at);
			shown_blow seen;
			for (const net::message& sent : self_test_queued_messages(shooter, mark))
			{
				if (const std::optional<net::ranged_impact> impact = net::ranged_impact::deserialize(sent))
				{
					seen.sent = true;
					seen.shown = impact->damage;
				}
			}
			seen.taken = before - victim.current_hp;
			return seen;
		};
		sim.begin_arrival_grace(victim, at);
		const shown_blow graced_arrow = shoot();
		check(graced_arrow.sent && graced_arrow.shown == 0 && graced_arrow.taken == 0 &&
		          sim.m_funnel_record.last_delivery == damage_delivery::arrow,
		      std::format("health funnel: an arrow on an arriving player shows 0 (showed {}, took {})",
		                  graced_arrow.shown, graced_arrow.taken));
		sim.end_arrival_grace(victim);
		const shown_blow open_arrow = shoot();
		check(open_arrow.sent && open_arrow.taken > 0 && open_arrow.shown == open_arrow.taken,
		      "health funnel: an arrow on a settled player shows the damage it took");

		// 4. A FIELD TICK, the same.
		ground_field field;
		field.field_id = test_field_id;
		field.caster_id = absent_caster;
		field.map_id = map_id;
		std::string field_notes;
		int notes_kept = 0;
		int notes_dropped = 0;
		const std::string field_label = "health funnel field";
		const auto burn = [&]()
		{
			const std::size_t mark = victim.conn.queued_bytes().size();
			const int before = victim.current_hp;
			sim.resolve_field_damage_outcome(field, nullptr, &victim, nullptr, victim_id, true, field_label, burst,
			                                 false, at, field_notes, notes_kept, notes_dropped);
			shown_blow seen = spell_hit_since(victim, mark, victim_id);
			seen.taken = before - victim.current_hp;
			return seen;
		};
		sim.begin_arrival_grace(victim, at);
		const shown_blow graced_field = burn();
		check(graced_field.sent && graced_field.shown == 0 && graced_field.taken == 0 &&
		          sim.m_funnel_record.last_delivery == damage_delivery::field,
		      std::format("health funnel: a field on an arriving player shows 0 (showed {}, took {})",
		                  graced_field.shown, graced_field.taken));
		sim.end_arrival_grace(victim);
		const shown_blow open_field = burn();
		check(open_field.sent && open_field.shown == blow && open_field.taken == blow,
		      "health funnel: a field on a settled player shows the damage it took");

		// 5. A STATUS TICK on a creature: the funnel's answer is the hp it lost.
		const double poison_tick = status_tick_seconds_of(poison->default_tick_ms);
		creature.statuses.push_back(fresh_active_status(poison->id, poison_magnitude, at + poison_seconds, poison_tick,
		                                                status_source{}, at));
		sim.wake_creature(creature, at, scripts::wake_cause::status_landed);
		const int creature_before = creature.current_hp;
		at += poison_tick + just_after;
		sim.tick_status_effects(at);
		const int ticked = creature_before - creature.current_hp;
		check(ticked > 0 && sim.m_funnel_record.last_delivery == damage_delivery::status_tick &&
		          sim.m_funnel_record.last_outcome.damage == ticked && !sim.m_funnel_record.last_outcome.killed,
		      std::format("health funnel: a poison tick on a creature returns the {} hp it took", ticked));

		// 6. THE KILL: overkill is reported whole, with the kill.
		creature.current_hp = blow;
		const health_outcome felled = sim.apply_health_delta(creature, -blow * overkill_factor, health_source{},
		                                                     nullptr, at, damage_delivery::other);
		check(felled.killed && felled.damage == blow * overkill_factor && creature.dead,
		      "health funnel: a killing blow returns the kill and the whole blow");
		return check.ok();
	}

	bool world_runtime::self_test_creature_damage_point(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 3;
		constexpr std::uint32_t player_id = 91;
		constexpr std::int64_t player_character = 191;
		constexpr std::uint32_t attacker_guid = creature_guid_base + 91;
		constexpr std::uint32_t victim_guid = creature_guid_base + 92;
		constexpr int pool_hp = 1000;
		constexpr int fixed_roll = 20; // damage_min == damage_max: the roll is known
		constexpr int armoured = 25;   // a creature victim's flat defense (HB-0770), so the armour step shows
		constexpr int adjacent = 1;
		constexpr double start = 1000.0;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		check(rig.loaded && found_field.has_value(), "creature damage: the catalogs load and a map has clear ground");
		if (!rig.loaded || !found_field.has_value())
		{
			return check.ok();
		}
		const game::tile_coord centre = found_field->centre;
		const std::int64_t map_id = found_field->identity.id;
		world_runtime& sim = *rig.sim;
		sim.m_clients.reserve(1); // the session is held by reference below
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, found_field->identity, centre.x + adjacent, centre.y);
		player.max_hp = pool_hp;
		player.current_hp = pool_hp;
		npc attacker_row = self_test_creature(attacker_guid, map_id, centre.x, centre.y);
		attacker_row.entity.set_faction(game::faction::enemy);
		attacker_row.damage_min = fixed_roll;
		attacker_row.damage_max = fixed_roll;
		npc victim_row = self_test_creature(victim_guid, map_id, centre.x - adjacent, centre.y);
		victim_row.max_hp = pool_hp;
		victim_row.current_hp = pool_hp;
		sim.add_npc(std::move(attacker_row), start);
		sim.add_npc(std::move(victim_row), start);
		npc& attacker = *sim.find_npc(attacker_guid); // looked up after both adds: add_npc may move the roster
		npc& victim = *sim.find_npc(victim_guid);

		// THE ONE POINT: the template roll times the creature damage factor, floored at 1 against no armour.
		const int expected = std::max(1, scaled_creature_damage(fixed_roll, sim.m_creature_tuning.damage_factor));
		check(sim.creature_outgoing_damage(attacker) == expected,
		      std::format("creature damage: the outgoing point turns a fixed {} into {}", fixed_roll, expected));

		// A PLAYER victim takes it, and the swing's resolution it is told about (HB-0637) carries the same number.
		const std::size_t mark = player.conn.queued_bytes().size();
		sim.creature_attack(attacker, player, start);
		const std::vector<net::swing_resolution> resolved = self_test_swing_resolutions(player, mark);
		const std::optional<net::swing_resolution> swing =
			resolved.empty() ? std::nullopt : std::optional<net::swing_resolution>(resolved.back());
		check(pool_hp - player.current_hp == expected && swing.has_value() && swing->damage == expected &&
		          swing->outcome == net::swing_outcome::landed &&
		          swing->attacker_id == attacker_guid && sim.m_funnel_record.last_delivery == damage_delivery::melee,
		      std::format("creature damage: a player takes {} and is shown it (took {})", expected,
		                  pool_hp - player.current_hp));

		// A CREATURE victim takes the same roll through the same point, its flat defense cut by the resolve.
		sim.creature_attack_creature(attacker, victim, start);
		check(pool_hp - victim.current_hp == expected,
		      std::format("creature damage: an unarmoured creature takes the same {} (took {})", expected,
		                  pool_hp - victim.current_hp));
		victim.current_hp = pool_hp;
		victim.flat_defense = armoured;
		// the armour is rolled and capped (HB-0770), so the blow lands anywhere in a range
		const landed_damage_range through_armour =
			landed_damage_range_of(sim.m_combat.physical, sim.creature_outgoing_damage(attacker), armoured);
		sim.creature_attack_creature(attacker, victim, start);
		const int armoured_took = pool_hp - victim.current_hp;
		check(victim.flat_defense == armoured && armoured_took >= through_armour.least &&
		          armoured_took <= through_armour.most,
		      std::format("creature damage: armour {} cuts it to {}..{} on the same point (took {})", armoured,
		                  through_armour.least, through_armour.most, armoured_took));
		return check.ok();
	}

	bool world_runtime::self_test_attack_gate_reach(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 3;
		constexpr std::uint32_t player_id = 93;
		constexpr std::int64_t player_character = 193;
		constexpr std::uint32_t attacker_guid = creature_guid_base + 93;
		constexpr std::uint32_t victim_guid = creature_guid_base + 94;
		constexpr int pool_hp = 1000;
		constexpr int melee_reach = 1;
		constexpr int beyond_reach = melee_reach + 1;
		constexpr double start = 1000.0;

		// THE REACH, pure: a creature's own swing holds its attack reach and nothing past it.
		npc reach_probe;
		reach_probe.attack_radius = melee_reach;
		const scripts::reach_band own_swing = clamped_reach({.max_tiles = reach_probe.attack_radius});
		check(own_swing.holds(melee_reach) && !own_swing.holds(beyond_reach),
		      "attack gate: the swing holds within attack_radius and not past it");

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		check(rig.loaded && found_field.has_value(), "attack gate: the catalogs load and a map has clear ground");
		if (!rig.loaded || !found_field.has_value())
		{
			return check.ok();
		}
		const game::tile_coord centre = found_field->centre;
		const std::int64_t map_id = found_field->identity.id;
		world_runtime& sim = *rig.sim;
		sim.m_clients.reserve(1); // the session is held by reference below
		client_session& player = sim.self_test_enter_player(player_id, player_character, found_field->identity,
		                                                    centre.x + melee_reach, centre.y);
		player.max_hp = pool_hp;
		player.current_hp = pool_hp;
		npc attacker_row = self_test_creature(attacker_guid, map_id, centre.x, centre.y);
		attacker_row.entity.set_faction(game::faction::enemy);
		attacker_row.attack_radius = melee_reach;
		npc victim_row = self_test_creature(victim_guid, map_id, centre.x - melee_reach, centre.y);
		victim_row.max_hp = pool_hp;
		victim_row.current_hp = pool_hp;
		sim.add_npc(std::move(attacker_row), start);
		sim.add_npc(std::move(victim_row), start);
		npc& attacker = *sim.find_npc(attacker_guid); // looked up after both adds: add_npc may move the roster
		npc& victim = *sim.find_npc(victim_guid);
		// Both settled on their tiles, so only the reach decides.
		attacker.next_step_time = 0.0;
		victim.next_step_time = 0.0;

		// A PLAYER: struck at reach, untouched one tile past it.
		take_target(attacker, player_id);
		sim.run_attack_gate(attacker, start);
		sim.flush_pending_swing(attacker_guid, start); // HB-0637: the blow lands at its impact
		const bool player_struck = player.current_hp < pool_hp;
		player.current_hp = pool_hp;
		sim.self_test_place(player, centre.x + beyond_reach, centre.y);
		sim.run_attack_gate(attacker, start);
		check(player_struck && player.current_hp == pool_hp,
		      "attack gate: a player is struck at melee reach and not one tile past it");

		// A CREATURE: the same gate, the same answers.
		take_target(attacker, victim_guid);
		sim.run_attack_gate(attacker, start);
		sim.flush_pending_swing(attacker_guid, start);
		const bool creature_struck = victim.current_hp < pool_hp;
		victim.current_hp = pool_hp;
		sim.self_test_place(victim, centre.x - beyond_reach, centre.y);
		sim.run_attack_gate(attacker, start);
		check(creature_struck && victim.current_hp == pool_hp,
		      "attack gate: a creature is struck at melee reach and not one tile past it");
		return check.ok();
	}

	bool world_runtime::self_test_target_switch_keeps_leash()
	{
		hb::shared::util::self_test_checks check;

		constexpr std::int64_t map_id = 1;
		constexpr int start_x = 10;
		constexpr int start_y = 10;
		constexpr int chased_tiles = 3; // how far it ran before the switch
		constexpr std::uint32_t subject_guid = creature_guid_base + 95;
		constexpr std::uint32_t first_target = 96;
		constexpr std::uint32_t second_target = 97;
		constexpr std::uint32_t third_target = 98;
		constexpr int measured_gap = 4;
		constexpr double progress_at = 50.0;

		npc subject = self_test_creature(subject_guid, map_id, start_x, start_y);
		take_target(subject, first_target);
		subject.entity.set_tile(static_cast<std::int16_t>(start_x + chased_tiles), static_cast<std::int16_t>(start_y));
		subject.chase_best_gap = measured_gap;
		subject.chase_progress_time = progress_at;
		subject.path.push_back({start_x + chased_tiles + 1, start_y});
		subject.chase_planned = true;

		// THE SWITCH: a new target, the old plan dropped, the contact point and the give-up clock kept.
		switch_target(subject, second_target);
		check(subject.target_id == second_target && subject.state == npc::ai_state::chase &&
		          subject.path.empty() && !subject.chase_planned,
		      "target switch: the new target is taken and the old path dropped");
		check(subject.chase_contact == hb::shared::game::tile_coord{start_x, start_y} &&
		          subject.chase_best_gap == measured_gap && subject.chase_progress_time == progress_at,
		      "target switch: the leash anchor and the give-up clock stand");

		// TAKING a target is the other thing: it re-anchors where the creature stands and restarts the clock.
		take_target(subject, third_target);
		check(subject.chase_contact == hb::shared::game::tile_coord{start_x + chased_tiles, start_y} &&
		          subject.chase_best_gap == npc::chase_gap_unmeasured && subject.chase_progress_time == 0.0,
		      "target switch: take_target re-anchors and restarts the give-up clock");

		// A creature not chasing has no anchor to keep: the switch takes the target.
		npc idle = self_test_creature(subject_guid, map_id, start_x, start_y);
		switch_target(idle, first_target);
		check(idle.target_id == first_target && idle.state == npc::ai_state::chase &&
		          idle.chase_contact == hb::shared::game::tile_coord{start_x, start_y},
		      "target switch: a creature not chasing takes the target, anchored where it stands");
		return check.ok();
	}

	bool world_runtime::self_test_status_end_funnel(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 3;
		constexpr std::uint32_t player_id = 99;
		constexpr std::int64_t player_character = 199;
		constexpr std::uint32_t creature_guid = creature_guid_base + 99;
		constexpr std::uint32_t test_field_id = 9503;
		constexpr int pool_hp = 1000;
		constexpr int graze = 1;               // the smallest blow that breaks on damage
		constexpr int ward_ms = 60000;         // outlasts the scene
		constexpr double long_seconds = 100.0; // a carried status that outlasts the scene
		constexpr double short_seconds = 1.0;  // a carried status that expires inside it
		constexpr double past_expiry = 2.0;
		constexpr std::size_t one_status = 1;
		constexpr std::size_t both_statuses = 2; // invisible and poison, carried together at the death
		constexpr int no_magnitude = 0;
		constexpr int not_periodic_ms = 0;
		constexpr int adjacent = 1;
		constexpr double start = 1000.0;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		check(rig.loaded && found_field.has_value(), "status end: the catalogs load and a map has clear ground");
		if (!rig.loaded || !found_field.has_value())
		{
			return check.ok();
		}
		// Invisible breaks on damage, a cast and an attack, and dies with its carrier: one row drives every reason.
		const status_effect_definition* invisible = rig.spells.status_of_name("invisible");
		const status_effect_definition* poison = rig.spells.status_of_name("poison");
		const bool seeded = invisible != nullptr && poison != nullptr && invisible->breaks_on_damage &&
		                    invisible->breaks_on_cast && invisible->breaks_on_attack &&
		                    !invisible->persists_through_death && !poison->persists_through_death;
		check(seeded, "status end: hb_world holds invisible (breaks on damage, cast and attack) and poison");
		if (!seeded)
		{
			return check.ok();
		}
		const game::tile_coord centre = found_field->centre;
		const std::int64_t map_id = found_field->identity.id;
		world_runtime& sim = *rig.sim;
		sim.m_clients.reserve(1); // the session is held by reference below
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, found_field->identity, centre.x, centre.y);
		player.max_hp = pool_hp;
		player.current_hp = pool_hp;
		npc placed = self_test_creature(creature_guid, map_id, centre.x + adjacent, centre.y);
		placed.max_hp = pool_hp;
		placed.current_hp = pool_hp;
		npc& creature = sim.add_npc(std::move(placed), start);
		sim.wake_creature(creature, start, scripts::wake_cause::struck);
		double at = start;

		const auto ended = [&sim](status_end_reason reason)
		{ return sim.m_funnel_record.statuses_ended[static_cast<std::size_t>(reason)]; };
		const auto carry = [&at](std::vector<active_status>& statuses, const status_effect_definition& status,
		                         double seconds)
		{
			statuses.push_back(
				fresh_active_status(status.id, no_magnitude, at + seconds, status_tick_seconds_of(not_periodic_ms),
				                    status_source{}, at));
		};

		// THE APPLY POINT knows its carrier.
		const bool on_creature = sim.apply_status(carrier_of(creature), creature.statuses, *invisible, no_magnitude,
		                                          ward_ms, not_periodic_ms, status_source{}, at);
		const status_carrier creature_carrier = sim.m_funnel_record.last_applied_to;
		const bool on_player =
			sim.apply_status(carrier_of(player), player.statuses, *invisible, no_magnitude, ward_ms,
			                 not_periodic_ms, status_source{}, at);
		const status_carrier player_carrier = sim.m_funnel_record.last_applied_to;
		check(on_creature && on_player && creature_carrier.id == creature_guid && creature_carrier.creature &&
		          player_carrier.id == player_id && !player_carrier.creature,
		      "status end: the apply point names the creature and the player it lands on");

		// A DAMAGE BREAK, through the health funnel.
		const std::size_t damage_before = ended(status_end_reason::broken_by_damage);
		static_cast<void>(
			sim.apply_health_delta(creature, -graze, health_source{}, nullptr, at, damage_delivery::other));
		check(creature.statuses.empty() && ended(status_end_reason::broken_by_damage) == damage_before + one_status,
		      "status end: a blow breaks the creature's invisibility through the funnel");

		// A CAST BREAK and an ATTACK BREAK on the player.
		const std::size_t cast_before = ended(status_end_reason::broken_by_cast);
		const bool cast_broke = sim.break_statuses_on_cast(carrier_of(player), player.statuses);
		check(cast_broke && player.statuses.empty() && ended(status_end_reason::broken_by_cast) == cast_before + one_status,
		      "status end: winding up a cast breaks invisibility through the funnel");
		carry(player.statuses, *invisible, long_seconds);
		const std::size_t attack_before = ended(status_end_reason::broken_by_attack);
		const bool attack_broke = sim.break_statuses_on_attack(carrier_of(player), player.statuses);
		check(attack_broke && player.statuses.empty() &&
		          ended(status_end_reason::broken_by_attack) == attack_before + one_status,
		      "status end: an attack breaks invisibility through the funnel");

		// EXPIRY, in the tick sweep.
		carry(creature.statuses, *invisible, short_seconds);
		const std::size_t expired_before = ended(status_end_reason::expired);
		sim.tick_status_effects(at + past_expiry);
		check(creature.statuses.empty() && ended(status_end_reason::expired) == expired_before + one_status,
		      "status end: an expired status leaves through the funnel");

		// A SPELL'S DISPEL and a FIELD'S.
		spell_outcome_def dispel;
		dispel.ordinal = 1;
		dispel.kind = static_cast<int>(game::outcome_kind::remove_status);
		dispel.status_effect_id = invisible->id;
		carry(creature.statuses, *invisible, long_seconds);
		const std::size_t spell_before = ended(status_end_reason::dispelled_by_spell);
		pending_cast cast;
		scheduled_application application;
		const std::string label = "status end";
		sim.resolve_remove_status_outcome(cast, application, cast.spell, dispel, nullptr, &creature, creature_guid,
		                                  cast.caster_id, label, false, at);
		check(creature.statuses.empty() && ended(status_end_reason::dispelled_by_spell) == spell_before + one_status,
		      "status end: a spell's dispel removes through the funnel");
		carry(creature.statuses, *invisible, long_seconds);
		const std::size_t field_before = ended(status_end_reason::dispelled_by_field);
		ground_field field;
		field.field_id = test_field_id;
		field.map_id = map_id;
		std::string field_notes;
		int notes_kept = 0;
		int notes_dropped = 0;
		sim.resolve_field_remove_status_outcome(field, nullptr, &creature, creature_guid, true, label, dispel, false,
		                                        at, field_notes, notes_kept, notes_dropped);
		check(creature.statuses.empty() && ended(status_end_reason::dispelled_by_field) == field_before + one_status,
		      "status end: a field's dispel removes through the funnel");

		// DEATH: both kills shed through the funnel, every status counted.
		carry(creature.statuses, *invisible, long_seconds);
		carry(creature.statuses, *poison, long_seconds);
		const std::size_t creature_death_before = ended(status_end_reason::death);
		sim.kill_creature(creature, at);
		check(creature.statuses.empty() && ended(status_end_reason::death) == creature_death_before + both_statuses,
		      "status end: a creature's death sheds both its statuses through the funnel");
		carry(player.statuses, *invisible, long_seconds);
		const std::size_t player_death_before = ended(status_end_reason::death);
		sim.kill_player(player, at);
		check(player.statuses.empty() && ended(status_end_reason::death) == player_death_before + one_status,
		      "status end: a player's death sheds through the funnel");
		return check.ok();
	}

	bool world_runtime::self_test_arm_time_spell_cost(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 3;
		constexpr std::uint32_t player_id = 100;
		constexpr std::int64_t player_character = 200;
		constexpr int ample_stat = 1'000;   // past every seeded INT / level / SPI requirement
		constexpr int ample_mana = 100'000; // past every seeded mana cost
		constexpr std::uint64_t gate_item_row_id = 2101;
		constexpr double past_wind_up = 60.0; // past every seeded cast_ms
		constexpr int changed_after_arm = 3;  // stands in for gear that changed between the arm and the resolve
		constexpr double start = 1000.0;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		check(rig.loaded && found_field.has_value(), "arm-time cost: the catalogs load and a map has clear ground");
		if (!rig.loaded || !found_field.has_value())
		{
			return check.ok();
		}
		// The item-gated spell gear_casts resolves: its item may carry a mana save, which the arm must fold in.
		const spell_definition* gated = nullptr;
		for (const auto& [id, spell] : rig.spells.definitions())
		{
			const bool castable = spell.behaviour != static_cast<int>(game::spell_behaviour::unimplemented);
			if (castable && spell.mana_cost > 0 && spell.required_item_id.has_value() &&
			    rig.items.definition_of(*spell.required_item_id) != nullptr && (gated == nullptr || id < gated->id))
			{
				gated = &spell;
			}
		}
		if (gated == nullptr)
		{
			gated = self_test_gate_spell_on_wand(rig); // none seeded since the item rebuild (0040)
		}
		check(gated != nullptr, "arm-time cost: an item-gated spell with a mana cost, seeded or gated on the seeded wand");
		if (gated == nullptr)
		{
			return check.ok();
		}
		const item_definition& gate_item = *rig.items.definition_of(*gated->required_item_id);

		world_runtime& sim = *rig.sim;
		sim.m_clients.reserve(1); // the session is held by reference below
		const game::tile_coord centre = found_field->centre;
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, found_field->identity, centre.x, centre.y);
		player.stats.intelligence = ample_stat;
		player.stats.level = ample_stat;
		player.stats.spirit = ample_stat;
		player.max_mp = ample_mana;
		player.current_mp = ample_mana;
		player.known_spells = {gated->id};
		net::inventory_item worn;
		worn.id = gate_item_row_id;
		worn.item_id = static_cast<std::uint32_t>(gate_item.id);
		worn.quantity = 1;
		worn.location = location_equipped;
		worn.max_durability = static_cast<std::uint16_t>(gate_item.max_durability);
		worn.current_durability = worn.max_durability;
		player.inventory.push_back(worn);

		double at = start;
		const auto arm = [&sim, &player, gated, &at]()
		{
			player.spell_cooldown_until.clear(); // each scene casts afresh
			net::spell_arm_request request;
			request.spell_id = static_cast<std::uint16_t>(gated->id);
			sim.handle_spell_arm(player, request, at);
		};
		const auto release_and_resolve = [&sim, &player, gated, &at]()
		{
			net::spell_release_request request;
			request.spell_id = static_cast<std::uint16_t>(gated->id);
			request.tile_x = static_cast<std::uint16_t>(player.entity.tile_x());
			request.tile_y = static_cast<std::uint16_t>(player.entity.tile_y());
			sim.handle_spell_release(player, request, std::max(at, player.cast_resolve_seconds)); // once wound up
			at += past_wind_up;
			sim.resolve_pending_casts(at);
		};

		// 1. THE ARM WORKS THE COST OUT, once, with the worn save, and spends nothing yet.
		const int worked_out = sim.cast_mana_cost(player, *gated);
		arm();
		check(player.cast_armed && player.cast_mana_cost == worked_out && player.current_mp == ample_mana,
		      std::format("arm-time cost: the arm stores {} mana for '{}' and spends nothing", worked_out,
		                  gated->spell_name));

		// 2. THE RESOLVE CHARGES IT, and the cast forgets it.
		release_and_resolve();
		check(!player.cast_armed && ample_mana - player.current_mp == worked_out && player.cast_mana_cost == 0,
		      std::format("arm-time cost: the resolve charges the stored {} (paid {})", worked_out,
		                  ample_mana - player.current_mp));

		// 3. CHARGED FROM THE ARM, never worked out again: a cost moved after the arm is what is paid.
		player.current_mp = ample_mana;
		arm();
		player.cast_mana_cost = worked_out + changed_after_arm;
		release_and_resolve();
		check(ample_mana - player.current_mp == worked_out + changed_after_arm,
		      "arm-time cost: the resolve pays the arm's figure, not a fresh one");

		// 4. A CANCEL forgets it.
		arm();
		sim.handle_spell_cancel(player, net::spell_cancel_request{}, at);
		check(!player.cast_armed && player.cast_mana_cost == 0, "arm-time cost: a cancelled arm keeps no cost");

		// 5. NO AIM DURING THE WIND-UP (HB-0447): an early release is dropped and the arm held; one inside the
		//    tolerance of the wind-up's end is taken.
		constexpr double long_wind_up = 1.0; // far past the tolerance, whatever the seeded cast_ms
		constexpr double inside_tolerance = cast_timing_tolerance_seconds / 2.0;
		arm();
		player.cast_resolve_seconds = at + long_wind_up;
		net::spell_release_request early;
		early.spell_id = static_cast<std::uint16_t>(gated->id);
		early.tile_x = static_cast<std::uint16_t>(player.entity.tile_x());
		early.tile_y = static_cast<std::uint16_t>(player.entity.tile_y());
		sim.handle_spell_release(player, early, at);
		const bool early_dropped = player.cast_armed && !player.cast_released;
		sim.handle_spell_release(player, early, player.cast_resolve_seconds - inside_tolerance);
		check(early_dropped && player.cast_released,
		      "cast timing: a release during the wind-up is dropped, the arm held; one at its end is taken");
		sim.handle_spell_cancel(player, net::spell_cancel_request{}, at);

		// 6. NEVER MID-STEP (HB-0447): an arm while the step still slides is dropped; one settled within tolerance arms.
		player.settled_at_seconds = at + long_wind_up;
		arm();
		const bool mid_step_dropped = !player.cast_armed;
		player.settled_at_seconds = at + inside_tolerance;
		arm();
		check(mid_step_dropped && player.cast_armed,
		      "cast timing: an arm mid-step is dropped; one on a settled tile (within tolerance) arms");
		sim.handle_spell_cancel(player, net::spell_cancel_request{}, at);

		// 7. ONE WIND-UP AT A TIME (HB-0851): a re-arm mid wind-up is dropped and the resolve time and cast id stay;
		//    once wound up, a new arm is taken and replaces the cast.
		player.settled_at_seconds = 0.0;
		arm();
		player.cast_resolve_seconds = at + long_wind_up;
		const double held_resolve = player.cast_resolve_seconds;
		const std::uint32_t held_cast_id = player.cast_id;
		at += inside_tolerance;
		arm();
		const bool rearm_ignored = player.cast_armed && player.cast_resolve_seconds == held_resolve &&
		                           player.cast_id == held_cast_id;
		at = held_resolve;
		arm();
		check(rearm_ignored && player.cast_armed && player.cast_id != held_cast_id,
		      "cast timing: a re-arm mid wind-up is ignored (resolve time kept); one once wound up is accepted");
		sim.handle_spell_cancel(player, net::spell_cancel_request{}, at);
		return check.ok();
	}

	bool world_runtime::self_test_creature_cast_target_rule(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 4;
		constexpr std::uint32_t player_id = 101;
		constexpr std::int64_t player_character = 201;
		constexpr std::uint32_t caster_guid = creature_guid_base + 101;
		constexpr std::uint32_t ally_guid = creature_guid_base + 102;
		constexpr std::uint32_t keeper_guid = creature_guid_base + 103;
		constexpr int pool_hp = 1000;
		constexpr int blast = 12;
		constexpr int blast_radius = 1; // caster in the middle, the three others on its edge
		constexpr int blast_mana = 10;
		constexpr int caster_mana = 25; // two blasts, not three
		constexpr int blast_range = 8;
		constexpr double start = 1000.0;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		check(rig.loaded && found_field.has_value(), "creature cast: the catalogs load and a map has clear ground");
		if (!rig.loaded || !found_field.has_value())
		{
			return check.ok();
		}
		const game::tile_coord centre = found_field->centre;
		const std::int64_t map_id = found_field->identity.id;
		const game::map_data* field_map = maps.map_of(map_id);
		const spell_definition* damage_spell = nullptr;
		for (const auto& [id, spell] : rig.spells.definitions())
		{
			const bool damages = std::any_of(spell.outcomes.begin(), spell.outcomes.end(), [](const spell_outcome_def& o)
			                                 { return o.kind == static_cast<int>(game::outcome_kind::damage); });
			if (damages && (damage_spell == nullptr || id < damage_spell->id))
			{
				damage_spell = &spell;
			}
		}
		const bool ready = damage_spell != nullptr && maps.damage_allowed(map_id) && field_map != nullptr &&
		                   !hb::shared::game::is_no_damage_tile(*field_map, centre.x - blast_radius, centre.y) &&
		                   !hb::shared::game::is_no_damage_tile(*field_map, centre.x + blast_radius, centre.y) &&
		                   !hb::shared::game::is_no_damage_tile(*field_map, centre.x, centre.y + blast_radius);
		check(ready, "creature cast: hb_world holds a damage spell and the test ground allows damage");
		if (!ready)
		{
			return check.ok();
		}

		// A blast around the caster at a known size: one locked beat, every tile paying the whole roll.
		spell_definition blast_spell = *damage_spell;
		const auto damage_row = std::find_if(blast_spell.outcomes.begin(), blast_spell.outcomes.end(),
		                                     [](const spell_outcome_def& o)
		                                     { return o.kind == static_cast<int>(game::outcome_kind::damage); });
		spell_outcome_def outcome = *damage_row;
		outcome.target = static_cast<int>(game::outcome_target::area_around_caster);
		outcome.radius = blast_radius;
		outcome.magnitude_min = blast;
		outcome.magnitude_max = blast;
		outcome.magnitude_bonus = 0;
		outcome.scale_stat = 0;
		outcome.chance_pct = outcome_chance_certain_pct;
		outcome.roll_group = 0;
		outcome.strike_count = strike_count_single;
		outcome.scatter_radius = scatter_radius_none;
		outcome.splash_damage_pct = splash_damage_pct_full;
		blast_spell.outcomes = {outcome};
		blast_spell.retarget_each_tick = false;
		blast_spell.mana_cost = blast_mana;
		blast_spell.cast_range_tiles = blast_range;
		blast_spell.max_hits_per_target_per_tick = 0;
		blast_spell.max_hits_per_target_total = 0;

		world_runtime& sim = *rig.sim;
		sim.m_clients.reserve(1); // the session is held by reference below
		client_session& player = sim.self_test_enter_player(player_id, player_character, found_field->identity,
		                                                    centre.x + blast_radius, centre.y);
		player.max_hp = pool_hp;
		player.current_hp = pool_hp;
		npc caster_row = self_test_creature(caster_guid, map_id, centre.x, centre.y);
		caster_row.entity.set_faction(game::faction::enemy);
		caster_row.max_hp = pool_hp;
		caster_row.current_hp = pool_hp;
		caster_row.max_mp = caster_mana;
		caster_row.current_mp = caster_mana;
		npc ally_row = self_test_creature(ally_guid, map_id, centre.x - blast_radius, centre.y);
		ally_row.entity.set_faction(game::faction::enemy); // the caster's own side
		ally_row.max_hp = pool_hp;
		ally_row.current_hp = pool_hp;
		npc keeper_row = self_test_creature(keeper_guid, map_id, centre.x, centre.y + blast_radius);
		keeper_row.entity.set_invulnerable(true);
		keeper_row.max_hp = pool_hp;
		keeper_row.current_hp = pool_hp;
		sim.add_npc(std::move(caster_row), start);
		sim.add_npc(std::move(ally_row), start);
		sim.add_npc(std::move(keeper_row), start);
		npc& caster = *sim.find_npc(caster_guid); // looked up after every add: add_npc may move the roster
		npc& ally = *sim.find_npc(ally_guid);
		npc& keeper = *sim.find_npc(keeper_guid);

		const auto heal_everyone = [&]()
		{
			player.current_hp = pool_hp;
			caster.current_hp = pool_hp;
			ally.current_hp = pool_hp;
			keeper.current_hp = pool_hp;
		};
		const auto cast = [&](cast_target_rule rule, int aim_x)
		{
			const std::size_t mark = player.conn.queued_bytes().size();
			const bool cast_went = sim.resolve_creature_cast(caster, blast_spell, aim_x, centre.y, rule, start);
			std::optional<net::spell_hit> told;
			for (const net::message& sent : self_test_queued_messages(player, mark))
			{
				const std::optional<net::spell_hit> hit = net::spell_hit::deserialize(sent);
				if (hit.has_value() && hit->target_id == player_id)
				{
					told = hit;
				}
			}
			return std::pair{cast_went, told};
		};

		// 1. FACTION: the blast spares its own side, its keeper and itself; the player it hunts takes the base roll.
		const auto [faction_went, faction_hit] = cast(cast_target_rule::faction, centre.x);
		check(faction_went && pool_hp - player.current_hp == blast && ally.current_hp == pool_hp &&
		          keeper.current_hp == pool_hp && caster.current_hp == pool_hp,
		      std::format("creature cast: a faction blast hits the player for its base {} and spares its own side, "
		                  "the keeper and itself (player took {}, ally {})",
		                  blast, pool_hp - player.current_hp, pool_hp - ally.current_hp));
		check(faction_hit.has_value() && faction_hit->caster_id == caster_guid && faction_hit->amount == blast,
		      "creature cast: the player is told by the existing spell_hit, the creature's guid as the caster");
		check(caster.current_mp == caster_mana - blast_mana, "creature cast: the blast is paid from the creature's mana");

		// 2. EVERYONE: its own side is struck too; the keeper and the caster are not.
		heal_everyone();
		const auto [everyone_went, everyone_hit] = cast(cast_target_rule::everyone, centre.x);
		check(everyone_went && pool_hp - player.current_hp == blast && pool_hp - ally.current_hp == blast &&
		          keeper.current_hp == pool_hp && caster.current_hp == pool_hp && everyone_hit.has_value(),
		      std::format("creature cast: an everyone blast strikes the player and its own side, never the keeper or "
		                  "itself (player took {}, ally {}, keeper {})",
		                  pool_hp - player.current_hp, pool_hp - ally.current_hp, pool_hp - keeper.current_hp));

		// 3. REFUSALS spend nothing: an aim beyond range, then a pool that cannot pay.
		heal_everyone();
		const int mana_left = caster.current_mp;
		const std::size_t casts_before = sim.m_pending_casts.size();
		const auto [far_went, far_hit] = cast(cast_target_rule::everyone, centre.x + blast_range + 1);
		check(!far_went && !far_hit.has_value() && caster.current_mp == mana_left &&
		          sim.m_pending_casts.size() == casts_before,
		      "creature cast: an aim beyond the spell's range is refused unpaid");
		const auto [poor_went, poor_hit] = cast(cast_target_rule::everyone, centre.x);
		check(mana_left < blast_mana && !poor_went && !poor_hit.has_value() && caster.current_mp == mana_left &&
		          player.current_hp == pool_hp && ally.current_hp == pool_hp,
		      "creature cast: a creature that cannot pay casts nothing and spends nothing");
		return check.ok();
	}

	bool world_runtime::self_test_creature_cast_outlives_caster(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 4;
		constexpr std::uint32_t near_id = 104;
		constexpr std::int64_t near_character = 204;
		constexpr std::uint32_t far_id = 105;
		constexpr std::int64_t far_character = 205;
		constexpr std::uint32_t caster_guid = creature_guid_base + 104;
		constexpr int pool_hp = 1000;
		constexpr int blast = 12;
		constexpr int near_tiles = 1;
		constexpr int far_tiles = 2;
		constexpr int blast_radius = far_tiles;
		constexpr int step_ms = 200; // each tile out lands this much later
		constexpr double step_seconds = static_cast<double>(step_ms) / hb::shared::units::milliseconds_per_second;
		constexpr double just_after = 0.001;
		constexpr double start = 1000.0;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		check(rig.loaded && found_field.has_value(), "dying caster: the catalogs load and a map has clear ground");
		if (!rig.loaded || !found_field.has_value())
		{
			return check.ok();
		}
		const game::tile_coord centre = found_field->centre;
		const std::int64_t map_id = found_field->identity.id;
		const game::map_data* field_map = maps.map_of(map_id);
		const spell_definition* damage_spell = nullptr;
		for (const auto& [id, spell] : rig.spells.definitions())
		{
			const bool damages = std::any_of(spell.outcomes.begin(), spell.outcomes.end(), [](const spell_outcome_def& o)
			                                 { return o.kind == static_cast<int>(game::outcome_kind::damage); });
			if (damages && (damage_spell == nullptr || id < damage_spell->id))
			{
				damage_spell = &spell;
			}
		}
		const bool ready = damage_spell != nullptr && maps.damage_allowed(map_id) && field_map != nullptr &&
		                   !hb::shared::game::is_no_damage_tile(*field_map, centre.x + near_tiles, centre.y) &&
		                   !hb::shared::game::is_no_damage_tile(*field_map, centre.x + far_tiles, centre.y);
		check(ready, "dying caster: hb_world holds a damage spell and the test ground allows damage");
		if (!ready)
		{
			return check.ok();
		}

		// A death blast whose ring lands a beat at a time, so its caster can die between the beats.
		spell_definition blast_spell = *damage_spell;
		const auto damage_row = std::find_if(blast_spell.outcomes.begin(), blast_spell.outcomes.end(),
		                                     [](const spell_outcome_def& o)
		                                     { return o.kind == static_cast<int>(game::outcome_kind::damage); });
		spell_outcome_def outcome = *damage_row;
		outcome.target = static_cast<int>(game::outcome_target::area_around_caster);
		outcome.radius = blast_radius;
		outcome.magnitude_min = blast;
		outcome.magnitude_max = blast;
		outcome.magnitude_bonus = 0;
		outcome.scale_stat = 0;
		outcome.chance_pct = outcome_chance_certain_pct;
		outcome.roll_group = 0;
		outcome.strike_count = strike_count_single;
		outcome.scatter_radius = scatter_radius_none;
		outcome.splash_damage_pct = splash_damage_pct_full;
		blast_spell.outcomes = {outcome};
		blast_spell.retarget_each_tick = true;
		blast_spell.beat_step_ms = step_ms;
		blast_spell.mana_cost = 0;
		blast_spell.max_hits_per_target_per_tick = 0;
		blast_spell.max_hits_per_target_total = 0;

		world_runtime& sim = *rig.sim;
		sim.m_clients.reserve(2); // both sessions are held by reference below
		client_session& near_player = sim.self_test_enter_player(near_id, near_character, found_field->identity,
		                                                         centre.x + near_tiles, centre.y);
		client_session& far_player = sim.self_test_enter_player(far_id, far_character, found_field->identity,
		                                                        centre.x + far_tiles, centre.y);
		near_player.max_hp = pool_hp;
		near_player.current_hp = pool_hp;
		far_player.max_hp = pool_hp;
		far_player.current_hp = pool_hp;
		npc placed = self_test_creature(caster_guid, map_id, centre.x, centre.y);
		placed.entity.set_faction(game::faction::enemy);
		npc& caster = sim.add_npc(std::move(placed), start);

		const bool cast_went =
			sim.resolve_creature_cast(caster, blast_spell, centre.x, centre.y, cast_target_rule::faction, start);
		check(cast_went && near_player.current_hp == pool_hp && far_player.current_hp == pool_hp,
		      "dying caster: the blast is scheduled and has not reached either player yet");

		// THE CASTER DIES before the first ring: the ring still lands.
		sim.kill_creature(caster, start);
		sim.advance_pending_casts(start + near_tiles * step_seconds + just_after);
		check(pool_hp - near_player.current_hp == blast && far_player.current_hp == pool_hp,
		      std::format("dying caster: the near ring lands after the caster's death (took {})",
		                  pool_hp - near_player.current_hp));

		// THE BODY IS GONE before the second: the cast judges by its snapshot and still lands.
		sim.remove_npc(caster_guid);
		sim.advance_pending_casts(start + far_tiles * step_seconds + just_after);
		check(pool_hp - far_player.current_hp == blast && sim.m_pending_casts.empty(),
		      std::format("dying caster: the far ring lands after the body is gone, and the cast retires whole (took {})",
		                  pool_hp - far_player.current_hp));
		return check.ok();
	}
#endif

} // namespace hb::server
