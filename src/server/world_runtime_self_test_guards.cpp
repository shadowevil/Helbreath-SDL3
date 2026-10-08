#include "world_runtime.h"

#include "scripts/probe_scripts.h"

#include "shared/util/self_test.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// HB-0401: a creature's critical swing and its chosen reach (creature_choose_action's critical and reach_tiles, on
// probe scripts), then the first shipped scripts - the guards' combat style and the faction enforcer - on the
// self-test's real catalogs. Debug builds only. Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	namespace sc = scripts;

	bool world_runtime::self_test_creature_critical_reach(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 6;
		constexpr int slime_id = 1;
		constexpr std::uint32_t hunter_guid = creature_guid_base + 40'101;
		constexpr std::uint32_t player_id = 4011;
		constexpr std::int64_t player_character = 40'111;
		constexpr int sight = 6;
		constexpr int chase = 12;
		constexpr int melee_reach = 1;
		constexpr int long_reach = 3;
		constexpr int short_of_target = long_reach - 1;
		constexpr int past_sight = 99;
		constexpr int pool_hp = 1000;
		constexpr int fixed_roll = 20;
		constexpr int test_critical_bonus = 10; // the seed's bonus may be 0; a known one proves it is added
		constexpr double never = 1.0e12;
		constexpr double now = 90.0;

		sc::probe_journal journal;
		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const game::map_data* map = field.has_value() ? maps.map_of(field->identity.id) : nullptr;
		const bool ready = rig.loaded && map != nullptr && rig.creatures.template_of(slime_id) != nullptr &&
		                   maps.damage_allowed(field->identity.id);
		check(ready, "critical reach: the catalogs load and a map has clear ground");
		if (!ready)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const game::tile_coord centre = field->centre;
		sim.m_now_seconds = now;
		sim.m_npcs.reserve(1);
		sim.m_clients.reserve(1); // held by reference below
		npc hunter_row = self_test_creature(hunter_guid, field->identity.id, centre.x, centre.y);
		hunter_row.spawn_x = centre.x;
		hunter_row.spawn_y = centre.y;
		hunter_row.entity.set_faction(game::faction::enemy);
		hunter_row.next_attack_time = never;
		npc& hunter = sim.add_npc(std::move(hunter_row), now);
		hunter.is_aggressive = true;
		hunter.aggro_radius = sight;
		hunter.leash_radius = chase;
		hunter.attack_radius = melee_reach;
		hunter.damage_min = fixed_roll;
		hunter.damage_max = fixed_roll;
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, field->identity, centre.x + long_reach, centre.y);
		player.max_hp = pool_hp;
		const auto install = [&sim, &journal](sc::probe_config config)
		{
			config.creature_ids = {slime_id};
			sc::script_registry registry;
			registry.add(sc::make_probe(sc::entity_script_id::probe_first, "probe_reach", std::move(config)));
			sim.m_scripts.self_test_replace_registry(std::move(registry));
			static_cast<void>(sim.m_scripts.relink_creatures(sim.m_npcs));
			journal.calls.clear();
		};
		// One swing at the player, with what it was told about it.
		const auto gate = [&]()
		{
			player.current_hp = pool_hp;
			take_target(hunter, player_id);
			hunter.next_step_time = 0.0;
			const std::size_t mark = player.conn.queued_bytes().size();
			sim.run_attack_gate(hunter, now);
			std::optional<hb::shared::net::attack_event> swing;
			for (const hb::shared::net::message& sent : self_test_queued_messages(player, mark))
			{
				if (const std::optional<hb::shared::net::attack_event> event =
				        hb::shared::net::attack_event::deserialize(sent))
				{
					swing = event;
				}
			}
			return swing;
		};
		const auto last = [&journal](sc::hook_id hook)
		{
			std::optional<sc::probe_call> found;
			for (const sc::probe_call& call : journal.calls)
			{
				if (call.hook == hook)
				{
					found = call;
				}
			}
			return found;
		};
		const auto probe_on_hooks = [](sc::probe_journal& heard, sc::hook_mask hooks)
		{
			sc::probe_config made;
			made.hooks = hooks;
			made.journal = &heard;
			return made;
		};
		const sc::hook_mask action_and_blow =
			sc::hook_bit(sc::hook_id::creature_choose_action) | sc::hook_bit(sc::hook_id::creature_damage_outgoing);

		// Untouched: the fields arrive as basic and the template's reach, and a swing past it is no swing.
		install(probe_on_hooks(journal, action_and_blow));
		const std::optional<hb::shared::net::attack_event> held = gate();
		const std::optional<sc::probe_call> arrived = last(sc::hook_id::creature_choose_action);
		check(!held.has_value() && player.current_hp == pool_hp && arrived.has_value() && !arrived->critical &&
		          arrived->reach == melee_reach && reach_of(hunter) == melee_reach,
		      "critical reach: choose_action's critical arrives false and its reach as the creature's own; past it "
		      "nothing swings");

		// A critical in a longer reach: it lands from there, goes out as a critical, and carries the flat bonus.
		sc::probe_config critical = probe_on_hooks(journal, action_and_blow);
		critical.critical_to = true;
		critical.reach_to = long_reach;
		install(critical);
		const int seeded_bonus = sim.m_combat.critical_flat_bonus;
		sim.m_combat.critical_flat_bonus = test_critical_bonus;
		const std::optional<hb::shared::net::attack_event> struck = gate();
		const std::optional<sc::probe_call> blow = last(sc::hook_id::creature_damage_outgoing);
		// An unarmoured player and no output status: the bonus lands whole on top of the basic roll.
		const int basic_damage = sim.creature_outgoing_damage(hunter, sim.player_defense(player), attack_type_basic);
		const int landed = pool_hp - player.current_hp;
		sim.m_combat.critical_flat_bonus = seeded_bonus;
		check(struck.has_value() && struck->attack_type == attack_type_critical &&
		          landed == basic_damage + test_critical_bonus && blow.has_value() && blow->critical &&
		          blow->base == landed,
		      std::format("critical reach: a critical lands from {} tiles as attack_type 2 with the flat bonus ({} = a "
		                  "basic {} + {}), and creature_damage_outgoing is told so",
		                  long_reach, landed, basic_damage, test_critical_bonus));

		// The chase closes to the reach last chosen: in reach it holds; with the template's 1 it plans a path.
		hunter.state = npc::ai_state::chase;
		hunter.path.clear();
		sim.decide_npc(hunter, *map, now);
		const bool held_at_reach = hunter.path.empty() && reach_of(hunter) == long_reach;
		hunter.scripted_reach_tiles = 0;
		take_target(hunter, player_id);
		hunter.state = npc::ai_state::chase;
		sim.decide_npc(hunter, *map, now);
		check(held_at_reach && !hunter.path.empty(),
		      "critical reach: a chaser holds at the reach it chose and closes in at its template's");

		// A reach short of the target: no swing. One past its sight: clamped to the sight, and counted refused.
		sc::probe_config shorter = probe_on_hooks(journal, action_and_blow);
		shorter.reach_to = short_of_target;
		install(shorter);
		check(!gate().has_value() && player.current_hp == pool_hp && reach_of(hunter) == short_of_target,
		      "critical reach: a target past the chosen reach is not struck");
		sc::probe_config too_far = probe_on_hooks(journal, action_and_blow);
		too_far.reach_to = past_sight;
		install(too_far);
		const std::size_t refused_before = sim.m_scripts.refusals(sc::hook_id::creature_choose_action);
		static_cast<void>(gate());
		check(reach_of(hunter) == sight &&
		          sim.m_scripts.refusals(sc::hook_id::creature_choose_action) == refused_before + 1,
		      "critical reach: a reach past its sight is clamped to the sight and counted as refused");

		// No script choosing any more: the template's reach again, a basic swing.
		sim.m_scripts.self_test_replace_registry(sc::script_registry{});
		static_cast<void>(sim.m_scripts.relink_creatures(sim.m_npcs));
		const std::optional<hb::shared::net::attack_event> unscripted = gate();
		check(!unscripted.has_value() && reach_of(hunter) == melee_reach,
		      "critical reach: with no script the creature's own reach stands again");
		return check.ok();
	}

	bool world_runtime::self_test_guard_scripts(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		// The guards and the spell the scripts name (their own copies are private to them; these are the test's).
		constexpr int aresden_guard_id = 56;
		constexpr int elvine_guard_id = 57;
		constexpr int neutral_guard_id = 58;
		constexpr std::int32_t lightning_id = 18;
		constexpr int critical_reach = 4;
		constexpr int cast_max = 6;            // the spell swing's farthest gap (guard_combat's default)
		constexpr int first_cast_gap = critical_reach + 1;
		constexpr int past_cast_max = cast_max + 1;
		constexpr double casts_landed_seconds = 5.0; // past every beat of a Lightning cast
		constexpr int field_half = 8;
		constexpr int slime_id = 1;
		constexpr std::uint32_t guard_guid = creature_guid_base + 40'201;
		constexpr std::uint32_t monster_guid = creature_guid_base + 40'202;
		constexpr std::uint32_t player_id = 4021;
		constexpr std::int64_t player_character = 40'211;
		constexpr std::uint32_t bystander_id = 4022;
		constexpr std::int64_t bystander_character = 40'212;
		constexpr int splash_radius = 1;
		constexpr int splash_blow = 30;
		constexpr int struck_blow = 1;
		constexpr int pool_hp = 1000;
		constexpr int guard_mana = 1000;
		constexpr int fixed_roll = 20;
		constexpr int test_critical_bonus = 10; // the seed's bonus may be 0; a known one proves every swing carries it
		constexpr int near_gap = 2;
		constexpr int cast_pause_ms = 2000;
		constexpr double past_pause_seconds = 3.0; // the pause above, ended
		constexpr double never = 1.0e12;
		constexpr double now = 100.0;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const game::map_data* map = field.has_value() ? maps.map_of(field->identity.id) : nullptr;
		const creature_template* guard_template = rig.loaded ? rig.creatures.template_of(aresden_guard_id) : nullptr;
		const spell_definition* lightning = rig.loaded ? rig.spells.definition_of(lightning_id) : nullptr;
		const bool ready = rig.loaded && map != nullptr && guard_template != nullptr && lightning != nullptr &&
		                   rig.creatures.template_of(slime_id) != nullptr && maps.damage_allowed(field->identity.id);
		check(ready, "guard scripts: the catalogs load, the guards and Lightning exist, a map has clear ground");
		if (!ready)
		{
			return check.ok();
		}

		// LINKED: the three guards each run their own entity script and the faction enforcer; nothing else runs either.
		sc::script_registry shipped;
		sc::register_all(shipped);
		shipped.link_spells(rig.spells);
		shipped.link_creatures(rig.creatures);
		const auto runs = [&shipped](int creature_id, sc::entity_script_id entity)
		{
			const sc::creature_links* links = shipped.links_of(creature_id);
			return links != nullptr && links->entity == shipped.find(entity) &&
			       links->behavior == shipped.find(sc::behavior_script_id::faction_enforcer) &&
			       !links->entity->faulted();
		};
		std::size_t others_linked = 0;
		for (const auto& [id, tmpl] : rig.creatures.templates())
		{
			const sc::creature_links* links = shipped.links_of(id);
			const bool guard = id == aresden_guard_id || id == elvine_guard_id || id == neutral_guard_id;
			if (!guard && links != nullptr && (links->entity != nullptr || links->behavior != nullptr))
			{
				++others_linked;
			}
		}
		check(shipped.link_faults().empty() && runs(aresden_guard_id, sc::entity_script_id::guard_aresden) &&
		          runs(elvine_guard_id, sc::entity_script_id::guard_elvine) &&
		          runs(neutral_guard_id, sc::entity_script_id::guard_neutral) && others_linked == 0,
		      std::format("guard scripts: each guard type runs its own entity script and the faction enforcer, with no "
		                  "fault, and no other creature runs either ({} others)",
		                  others_linked));

		world_runtime& sim = *rig.sim;
		const game::tile_coord centre = field->centre;
		const std::int64_t map_id = field->identity.id;
		sim.m_now_seconds = now;
		sim.m_npcs.reserve(2);
		sim.m_clients.reserve(2); // held by reference below
		npc guard_row = self_test_creature(guard_guid, map_id, centre.x, centre.y);
		guard_row.creature_id = aresden_guard_id;
		guard_row.spawn_x = centre.x;
		guard_row.spawn_y = centre.y;
		guard_row.entity.set_faction(game::faction::aresden);
		guard_row.next_attack_time = never;
		guard_row.is_aggressive = true;
		guard_row.aggro_radius = guard_template->sight_range;
		guard_row.attack_radius = guard_template->attack_range;
		guard_row.damage_min = fixed_roll;
		guard_row.damage_max = fixed_roll;
		guard_row.max_mp = guard_mana;
		guard_row.current_mp = guard_mana;
		npc& guard = sim.add_npc(std::move(guard_row), now);
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, field->identity, centre.x + near_gap, centre.y);
		player.entity.set_faction(game::faction::elvine);
		player.max_hp = pool_hp;
		// The player sees the guard, as the interest stream would have told it: a spell's packets reach its observers.
		player.known_ids.push_back(guard_guid);
		check(guard.scripted, "guard scripts: a placed Aresden guard is built with its scripts");

		// One gate at `at` with the player standing `gap` tiles east, and the swing it was shown; gate() is at `now`.
		std::size_t gate_mark = 0;
		const auto gate_at = [&](int gap, double at)
		{
			sim.self_test_place(player, centre.x + gap, centre.y);
			player.current_hp = pool_hp;
			take_target(guard, player_id);
			guard.next_step_time = 0.0;
			gate_mark = player.conn.queued_bytes().size();
			sim.m_now_seconds = at;
			sim.run_attack_gate(guard, at);
			std::optional<hb::shared::net::attack_event> swing;
			for (const hb::shared::net::message& sent : self_test_queued_messages(player, gate_mark))
			{
				if (const std::optional<hb::shared::net::attack_event> event =
				        hb::shared::net::attack_event::deserialize(sent))
				{
					swing = event;
				}
			}
			return swing;
		};
		const auto gate = [&gate_at, now](int gap)
		{
			return gate_at(gap, now);
		};
		// Whether the last gate told the guard's Lightning after its swing: the motion first, then the spell's packets.
		const auto cast_after_swing = [&]()
		{
			std::optional<std::size_t> swing_at;
			std::optional<std::size_t> cast_at;
			const std::vector<hb::shared::net::message> sent = self_test_queued_messages(player, gate_mark);
			for (std::size_t index = 0; index < sent.size(); ++index)
			{
				const std::optional<hb::shared::net::spell_cast_resolved> resolved =
					hb::shared::net::spell_cast_resolved::deserialize(sent[index]);
				if (!swing_at.has_value() && hb::shared::net::attack_event::deserialize(sent[index]).has_value())
				{
					swing_at = index;
				}
				if (!cast_at.has_value() && resolved.has_value() && resolved->caster_id == guard_guid &&
				    resolved->spell_id == lightning_id)
				{
					cast_at = index;
				}
			}
			return swing_at.has_value() && cast_at.has_value() && *swing_at < *cast_at;
		};
		// A spell swing: the attack motion with no blow, marked as a spell's.
		const auto spell_swing = [](const std::optional<hb::shared::net::attack_event>& swing)
		{
			constexpr auto spell_delivery = static_cast<std::uint8_t>(hb::shared::net::attack_delivery::spell);
			return swing.has_value() && swing->delivery == spell_delivery && swing->attack_type == attack_type_basic &&
			       swing->hit == hb::shared::net::attack_hit_missed && swing->damage == 0 && swing->killed == 0;
		};
		// The player's HP once every beat of the casts in flight has landed.
		const auto after_beats = [&]()
		{
			sim.advance_pending_casts(now + casts_landed_seconds);
			return player.current_hp;
		};

		// ALWAYS CRITICAL WITHIN 4: adjacent-ish and at the reach's edge alike, each blow the basic roll plus the bonus
		// (an unarmoured player), and never a cast there.
		const int seeded_bonus = sim.m_combat.critical_flat_bonus;
		sim.m_combat.critical_flat_bonus = test_critical_bonus;
		const int basic_blow = sim.creature_outgoing_damage(guard, sim.player_defense(player), attack_type_basic);
		constexpr auto melee_delivery = static_cast<std::uint8_t>(hb::shared::net::attack_delivery::melee);
		bool every_critical = true;
		for (int gap = 1; gap <= critical_reach; ++gap)
		{
			const std::optional<hb::shared::net::attack_event> swing = gate(gap);
			every_critical = every_critical && swing.has_value() && swing->attack_type == attack_type_critical &&
			                 swing->delivery == melee_delivery &&
			                 pool_hp - player.current_hp == basic_blow + test_critical_bonus &&
			                 guard.current_mp == guard_mana && !cast_after_swing();
		}
		check(every_critical,
		      std::format("guard scripts: a guard strikes a critical (a basic {} + the bonus {}) at every gap from 1 to 4 "
		                  "and never casts there",
		                  basic_blow, test_critical_bonus));

		// 5 AND 6 WITH MANA: the attack is a spell swing - its motion with no blow - and the Lightning it carries, paid
		// from its own pool, is what lands. With the pause at 0 every ranged swing casts.
		bool every_spell_swing = true;
		int lightning_blow = 0;
		for (int gap = first_cast_gap; gap <= cast_max; ++gap)
		{
			const int mana_before = guard.current_mp;
			const std::optional<hb::shared::net::attack_event> swing = gate(gap);
			const bool motion_only = spell_swing(swing) && player.current_hp == pool_hp && cast_after_swing();
			lightning_blow = pool_hp - after_beats();
			every_spell_swing = every_spell_swing && motion_only && lightning_blow > 0 &&
			                    guard.current_mp == mana_before - lightning->mana_cost && reach_of(guard) == cast_max;
		}
		check(every_spell_swing,
		      std::format("guard scripts: at 5 and 6 tiles an enemy player takes a spell swing (motion, no blow) and the "
		                  "Lightning it carries for {} MP (the last dealt {})",
		                  lightning->mana_cost, lightning_blow));

		// 7 TILES: no swing and no cast; its reach is 6, so the chase closes in.
		const int mana_at_seven = guard.current_mp;
		const std::optional<hb::shared::net::attack_event> seven_swing = gate(past_cast_max);
		const bool seven_quiet = !seven_swing.has_value() && !cast_after_swing() && guard.current_mp == mana_at_seven &&
		                         reach_of(guard) == cast_max;
		guard.state = npc::ai_state::chase;
		guard.path.clear();
		guard.path_index = 0;
		sim.decide_npc(guard, *map, now);
		check(seven_quiet && !guard.path.empty(),
		      "guard scripts: at 7 tiles a guard neither swings nor casts, and closes in");

		// NO MANA AT 5: no swing and no cast; its reach drops to 4 and the chase closes to it.
		guard.current_mp = 0;
		const std::optional<hb::shared::net::attack_event> broke_swing = gate(first_cast_gap);
		const bool broke_quiet = !broke_swing.has_value() && player.current_hp == pool_hp && !cast_after_swing() &&
		                         reach_of(guard) == critical_reach;
		guard.state = npc::ai_state::chase;
		guard.path.clear();
		guard.path_index = 0;
		sim.decide_npc(guard, *map, now);
		check(broke_quiet && !guard.path.empty(),
		      "guard scripts: with no mana at 5 tiles a guard neither swings nor casts, and closes to 4");
		guard.current_mp = guard_mana;

		// A CAST PAUSE (HB-0404): cast_pause_ms is the framework's cast cooldown, asked through can_cast. Inside it a
		// guard at 5 tiles neither swings nor casts and its reach drops to 4; once it ends the spell swing comes back.
		sc::script_entry* guard_entry = sim.m_scripts.registry().find(sc::entity_script_id::guard_aresden);
		std::string pause_fault;
		const bool pause_read =
			guard_entry != nullptr && guard_entry->read_settings({{"cast_pause_ms", cast_pause_ms}}, pause_fault);
		const bool pause_first_cast = spell_swing(gate(first_cast_gap)) && cast_after_swing();
		const int mana_in_pause = guard.current_mp;
		const std::optional<hb::shared::net::attack_event> pause_swing = gate(first_cast_gap);
		const bool pause_held = !pause_swing.has_value() && !cast_after_swing() && guard.current_mp == mana_in_pause &&
		                        reach_of(guard) == critical_reach;
		const bool pause_over_cast =
			spell_swing(gate_at(first_cast_gap, now + past_pause_seconds)) && cast_after_swing();
		sim.advance_pending_casts(now + past_pause_seconds + casts_landed_seconds);
		check(pause_read && pause_first_cast && pause_held && pause_over_cast,
		      std::format("guard scripts: a {} ms cast pause holds a guard at 5 tiles to no swing and no cast after "
		                  "its spell swing, and the spell swing comes back once it ends ({})",
		                  cast_pause_ms, pause_fault));
		// The later checks run at `now` again: the pause and the cooldown it left go.
		if (guard_entry != nullptr)
		{
			guard_entry->reset_settings();
		}
		guard.cast_cooldowns.clear();

		// A SAME-FACTION PLAYER WHO STRUCK IT (user, 2026-10-07): fair game while the guard fights back - its Lightning
		// lands on them, while a same-faction bystander in the splash who never struck is spared.
		player.entity.set_faction(game::faction::aresden);
		sim.self_test_place(player, centre.x + first_cast_gap, centre.y);
		guard.target_id = 0;
		guard.state = npc::ai_state::wander;
		guard.max_hp = pool_hp;
		guard.current_hp = pool_hp;
		static_cast<void>(sim.apply_health_delta(guard, -struck_blow, struck_by(player), nullptr, now,
		                                         damage_delivery::melee));
		const bool retaliates = guard.target_id == player_id;
		const std::optional<hb::shared::net::attack_event> ally_swing = gate(first_cast_gap);
		const bool ally_motion = spell_swing(ally_swing) && cast_after_swing();
		const int ally_blow = pool_hp - after_beats();
		check(retaliates && ally_motion && ally_blow > 0,
		      std::format("guard scripts: a same-faction player who struck a guard and stepped to 5 tiles takes its spell "
		                  "swing and the Lightning (dealt {})",
		                  ally_blow));
		client_session& bystander = sim.self_test_enter_player(bystander_id, bystander_character, field->identity,
		                                                       centre.x + first_cast_gap, centre.y + splash_radius);
		bystander.entity.set_faction(game::faction::aresden);
		bystander.max_hp = pool_hp;
		bystander.current_hp = pool_hp;
		player.current_hp = pool_hp;
		// A splash copy of Lightning (its own footprint may be a point): a certain, fixed blow around the aim.
		spell_definition splash_spell = *lightning;
		const auto damage_row = std::find_if(splash_spell.outcomes.begin(), splash_spell.outcomes.end(),
		                                     [](const spell_outcome_def& outcome)
		                                     { return outcome.kind == static_cast<int>(game::outcome_kind::damage); });
		const bool has_damage_row = damage_row != splash_spell.outcomes.end();
		if (has_damage_row)
		{
			spell_outcome_def outcome = *damage_row;
			outcome.target = static_cast<int>(game::outcome_target::area_around_target);
			outcome.radius = splash_radius;
			outcome.magnitude_min = splash_blow;
			outcome.magnitude_max = splash_blow;
			outcome.magnitude_bonus = 0;
			outcome.scale_stat = 0;
			outcome.chance_pct = outcome_chance_certain_pct;
			outcome.roll_group = 0;
			outcome.strike_count = strike_count_single;
			outcome.scatter_radius = scatter_radius_none;
			outcome.splash_damage_pct = splash_damage_pct_full;
			splash_spell.outcomes = {outcome};
			splash_spell.retarget_each_tick = false;
			splash_spell.mana_cost = 0;
			splash_spell.max_hits_per_target_per_tick = 0;
			splash_spell.max_hits_per_target_total = 0;
		}
		const bool splash_went =
			has_damage_row && sim.resolve_creature_cast(guard, splash_spell, player.entity.tile_x(),
			                                            player.entity.tile_y(), cast_target_rule::faction, now);
		sim.advance_pending_casts(now + casts_landed_seconds);
		check(splash_went && pool_hp - player.current_hp == splash_blow && bystander.current_hp == pool_hp,
		      std::format("guard scripts: a guard's splash hits the same-faction player who struck it ({}) and spares a "
		                  "same-faction bystander who did not ({})",
		                  pool_hp - player.current_hp, pool_hp - bystander.current_hp));
		sim.self_test_place(bystander, centre.x - field_half, centre.y - field_half);
		player.entity.set_faction(game::faction::elvine);

		// A CREATURE target takes the same critical.
		npc monster_row = self_test_creature(monster_guid, map_id, centre.x, centre.y + near_gap);
		monster_row.entity.set_faction(game::faction::enemy);
		monster_row.is_aggressive = false;
		monster_row.max_hp = pool_hp;
		monster_row.current_hp = pool_hp;
		sim.add_npc(std::move(monster_row), now);
		npc& placed_guard = *sim.find_npc(guard_guid); // add_npc may move the roster
		npc& monster = *sim.find_npc(monster_guid);
		take_target(placed_guard, monster_guid);
		placed_guard.next_step_time = 0.0;
		monster.next_step_time = 0.0;
		monster.step_pause = 0.0;
		sim.run_attack_gate(placed_guard, now);
		const int monster_critical =
			sim.creature_outgoing_damage(placed_guard, sim.creature_defense(monster), attack_type_critical);
		const int monster_basic =
			sim.creature_outgoing_damage(placed_guard, sim.creature_defense(monster), attack_type_basic);
		sim.m_combat.critical_flat_bonus = seeded_bonus;
		check(monster.current_hp == pool_hp - monster_critical && monster_critical > monster_basic,
		      std::format("guard scripts: a monster within 4 takes the guard's critical too ({} against a basic {})",
		                  monster_critical, monster_basic));
		return check.ok();
	}

	bool world_runtime::self_test_creature_cast_cooldown(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 4;
		constexpr int slime_id = 1;
		constexpr std::int32_t lightning_id = 18;
		constexpr std::uint32_t caster_guid = creature_guid_base + 40'401;
		constexpr std::uint32_t player_id = 4041;
		constexpr std::int64_t player_character = 40'411;
		constexpr int target_gap = 2; // inside Lightning's reach, past a slime's melee
		constexpr int sight = 6;
		constexpr int cooldown_ms = 2000;
		constexpr double inside_cooldown = 1.0; // seconds after it started
		constexpr double between_ends = 2.5;    // past a cooldown started at 0, short of one restarted at 1
		constexpr double past_cooldown = 3.0;
		constexpr double never = 1.0e12;
		constexpr double now = 120.0;

		sc::probe_journal journal;
		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const spell_definition* lightning = rig.loaded ? rig.spells.definition_of(lightning_id) : nullptr;
		const bool ready = rig.loaded && field.has_value() && rig.creatures.template_of(slime_id) != nullptr &&
		                   lightning != nullptr && lightning->mana_cost > 0 &&
		                   lightning->cast_range_tiles >= target_gap && maps.damage_allowed(field->identity.id);
		check(ready, "cast cooldown: the catalogs load, Lightning costs mana and reaches, a map has clear ground");
		if (!ready)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const game::tile_coord centre = field->centre;
		sim.m_now_seconds = now;
		sim.m_npcs.reserve(1);
		sim.m_clients.reserve(1);
		npc caster_row = self_test_creature(caster_guid, field->identity.id, centre.x, centre.y);
		caster_row.entity.set_faction(game::faction::enemy);
		caster_row.next_attack_time = never;
		caster_row.is_aggressive = true;
		caster_row.aggro_radius = sight;
		caster_row.max_mp = lightning->mana_cost;
		npc& caster = sim.add_npc(std::move(caster_row), now);
		static_cast<void>(
			sim.self_test_enter_player(player_id, player_character, field->identity, centre.x + target_gap, centre.y));

		// A probe choosing Lightning with the cooldown at every gate, never asking can_cast: the framework rule alone.
		sc::probe_config chooser;
		chooser.creature_ids = {slime_id};
		chooser.hooks = sc::hook_bit(sc::hook_id::creature_choose_action);
		chooser.journal = &journal;
		chooser.spell_to = lightning_id;
		chooser.cast_cooldown_to = cooldown_ms;
		sc::script_registry registry;
		registry.add(sc::make_probe(sc::entity_script_id::probe_first, "probe_cooldown", std::move(chooser)));
		sim.m_scripts.self_test_replace_registry(std::move(registry));
		static_cast<void>(sim.m_scripts.relink_creatures(sim.m_npcs));
		const sc::script_world& bridge = sim.m_script_bridge;
		// One gate at `at`; true when a cast went out.
		const auto gate = [&sim, &caster](double at)
		{
			sim.m_now_seconds = at;
			take_target(caster, player_id);
			caster.next_step_time = 0.0;
			const std::size_t casts_before = sim.m_pending_casts.size();
			sim.run_attack_gate(caster, at);
			return sim.m_pending_casts.size() > casts_before;
		};
		const auto cooling = [&caster](double at)
		{
			return cast_cooling_down(caster, lightning_id, at);
		};

		// CAN_CAST: false for spell 0 and without the mana; true with the mana and no cooldown.
		caster.current_mp = 0;
		const bool broke_refused = !bridge.can_cast(caster_guid, lightning_id);
		caster.current_mp = lightning->mana_cost;
		check(!bridge.can_cast(caster_guid, sc::script_world::no_spell) && broke_refused &&
		          bridge.can_cast(caster_guid, lightning_id),
		      "cast cooldown: can_cast is false for spell 0 and without the mana, true with the mana and no cooldown");

		// A REFUSED CAST starts nothing: refused as unaffordable, it never went out.
		caster.current_mp = 0;
		const bool broke_cast = gate(now);
		check(!broke_cast && caster.cast_cooldowns.empty() && !cooling(now),
		      "cast cooldown: a cast refused as unaffordable starts no cooldown");

		// A CAST THAT WENT OUT starts it: can_cast is false until it ends, with the mana there, and true after.
		caster.current_mp = lightning->mana_cost;
		const bool cast_went = gate(now);
		caster.current_mp = lightning->mana_cost; // the cast spent it
		sim.m_now_seconds = now + inside_cooldown;
		const bool gated = !bridge.can_cast(caster_guid, lightning_id);
		sim.m_now_seconds = now + past_cooldown;
		const bool open_again = bridge.can_cast(caster_guid, lightning_id);
		check(cast_went && gated && open_again,
		      std::format("cast cooldown: a cast that went out gates can_cast for its {} ms, and it opens after",
		                  cooldown_ms));

		// OUT OF RANGE starts one when none runs, and leaves a running one as it stands (no restart).
		caster.cast_cooldowns.clear();
		settle_cast_cooldown(caster, lightning_id, sc::cast_refusal::out_of_range, cooldown_ms, now);
		const bool range_started = cooling(now + inside_cooldown);
		settle_cast_cooldown(caster, lightning_id, sc::cast_refusal::out_of_range, cooldown_ms, now + inside_cooldown);
		const bool range_kept = cooling(now + inside_cooldown) && !cooling(now + between_ends);
		check(range_started && range_kept,
		      "cast cooldown: an out_of_range refusal starts the cooldown when none runs and keeps a running one");

		// EVERY OTHER REFUSAL starts nothing.
		caster.cast_cooldowns.clear();
		settle_cast_cooldown(caster, lightning_id, sc::cast_refusal::invalid_target, cooldown_ms, now);
		settle_cast_cooldown(caster, lightning_id, sc::cast_refusal::unknown_spell, cooldown_ms, now);
		settle_cast_cooldown(caster, lightning_id, sc::cast_refusal::unaffordable, cooldown_ms, now);
		check(caster.cast_cooldowns.empty(),
		      "cast cooldown: an invalid target, an unknown spell or no mana starts no cooldown");

		// It dies with the creature.
		start_cast_cooldown(caster, lightning_id, cooldown_ms, now);
		const bool held_alive = cooling(now);
		sim.m_now_seconds = now;
		sim.kill_creature(caster, now);
		check(held_alive && caster.cast_cooldowns.empty(), "cast cooldown: a creature's cooldowns die with it");
		return check.ok();
	}

	bool world_runtime::self_test_faction_enforcer(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr int aresden_guard_id = 56;
		constexpr int neutral_guard_id = 58;
		constexpr int field_half = 8;
		constexpr int slime_id = 1;
		constexpr std::uint32_t guard_guid = creature_guid_base + 40'301;
		constexpr std::uint32_t neutral_guid = creature_guid_base + 40'302;
		constexpr std::uint32_t monster_guid = creature_guid_base + 40'303;
		constexpr std::uint32_t friend_id = 4031;
		constexpr std::uint32_t enemy_id = 4032;
		constexpr std::int64_t friend_character = 40'311;
		constexpr std::int64_t enemy_character = 40'312;
		constexpr int friend_gap = 1;
		constexpr int monster_gap = 3;
		constexpr int enemy_gap = 5;
		constexpr int closer_gap = 2;
		constexpr int far_off = 7; // inside the field, outside the neutral guard's interest below
		constexpr int pool_hp = 1000;
		constexpr int light_blow = 1;
		constexpr double never = 1.0e12;
		constexpr double now = 110.0;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const game::map_data* map = field.has_value() ? maps.map_of(field->identity.id) : nullptr;
		const creature_template* guard_template = rig.loaded ? rig.creatures.template_of(aresden_guard_id) : nullptr;
		const bool ready = rig.loaded && map != nullptr && guard_template != nullptr &&
		                   rig.creatures.template_of(neutral_guard_id) != nullptr &&
		                   rig.creatures.template_of(slime_id) != nullptr;
		check(ready, "faction enforcer: the catalogs load, the guards exist, a map has clear ground");
		if (!ready)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const game::tile_coord centre = field->centre;
		const std::int64_t map_id = field->identity.id;
		sim.m_now_seconds = now;
		sim.m_npcs.reserve(3);
		sim.m_clients.reserve(2); // held by reference below
		const auto guard_of = [&](std::uint32_t guid, int creature_id, game::faction team, int y)
		{
			npc row = self_test_creature(guid, map_id, centre.x, y);
			row.creature_id = creature_id;
			row.spawn_x = centre.x;
			row.spawn_y = y;
			row.entity.set_faction(team);
			row.next_attack_time = never;
			row.is_aggressive = true;
			row.aggro_radius = guard_template->sight_range;
			row.attack_radius = guard_template->attack_range;
			row.leash_radius = guard_template->chase_distance;
			row.max_hp = pool_hp;
			row.current_hp = pool_hp;
			sim.add_npc(std::move(row), now);
		};
		guard_of(guard_guid, aresden_guard_id, game::faction::aresden, centre.y);
		npc monster_row = self_test_creature(monster_guid, map_id, centre.x + monster_gap, centre.y);
		monster_row.entity.set_faction(game::faction::enemy);
		monster_row.is_aggressive = false;
		sim.add_npc(std::move(monster_row), now);
		client_session& ally =
			sim.self_test_enter_player(friend_id, friend_character, field->identity, centre.x - friend_gap, centre.y);
		ally.entity.set_faction(game::faction::aresden);
		client_session& enemy =
			sim.self_test_enter_player(enemy_id, enemy_character, field->identity, centre.x - enemy_gap, centre.y);
		enemy.entity.set_faction(game::faction::elvine);
		npc& guard = *sim.find_npc(guard_guid);
		npc& monster = *sim.find_npc(monster_guid);
		const auto decide_from_rest = [&](npc& subject)
		{
			subject.state = npc::ai_state::wander;
			subject.target_id = 0;
			subject.leash_pulled = false;
			subject.path.clear();
			subject.path_index = 0;
			sim.decide_npc(subject, *map, now);
			return subject.target_id;
		};

		// The nearest ENEMY, creature or player alike; a friendly player beside it is no candidate.
		const std::uint32_t first_pick = decide_from_rest(guard);
		sim.self_test_place(monster, centre.x + enemy_gap + 1, centre.y);
		const std::uint32_t player_nearer = decide_from_rest(guard);
		check(guard.scripted && first_pick == monster_guid && player_nearer == enemy_id,
		      std::format("faction enforcer: a guard takes the nearest enemy - a monster at {}, else an enemy player at "
		                  "{} - and never the friendly player at {} (took {} then {})",
		                  monster_gap, enemy_gap, friend_gap, first_pick, player_nearer));

		// A chaser re-takes the nearest every beat: a monster coming nearer than the player it chases wins it.
		sim.self_test_place(monster, centre.x + closer_gap, centre.y);
		sim.decide_npc(guard, *map, now);
		check(guard.target_id == monster_guid && guard.state == npc::ai_state::chase,
		      "faction enforcer: a guard chasing an enemy player switches to a monster that comes nearer");

		// A same-faction player is fought only once they strike it.
		sim.self_test_place(monster, centre.x + field_half, centre.y + field_half);
		sim.self_test_place(enemy, centre.x - field_half, centre.y - field_half);
		const std::uint32_t idle_pick = decide_from_rest(guard);
		guard.state = npc::ai_state::wander;
		guard.target_id = 0;
		static_cast<void>(sim.apply_health_delta(guard, -light_blow, struck_by(ally), nullptr, now,
		                                         damage_delivery::melee));
		check(idle_pick != friend_id && guard.target_id == friend_id,
		      "faction enforcer: a guard leaves its own faction's player alone until that player strikes it");

		// THE NEUTRAL GUARD hunts creatures alone: an enemy player beside it is never taken, nor answered when it
		// strikes; a monster farther off is.
		guard_of(neutral_guid, neutral_guard_id, game::faction::neutral, centre.y);
		npc& neutral = *sim.find_npc(neutral_guid);
		npc& far_monster = *sim.find_npc(monster_guid);
		sim.self_test_place(*sim.find_npc(guard_guid), centre.x - far_off, centre.y + far_off);
		sim.self_test_place(enemy, centre.x + friend_gap, centre.y);
		sim.self_test_place(far_monster, centre.x - monster_gap, centre.y);
		const std::uint32_t neutral_pick = decide_from_rest(neutral);
		neutral.state = npc::ai_state::wander;
		neutral.target_id = 0;
		static_cast<void>(sim.apply_health_delta(neutral, -light_blow, struck_by(enemy), nullptr, now,
		                                         damage_delivery::melee));
		check(neutral.scripted && neutral_pick == monster_guid && neutral.target_id == 0,
		      std::format("faction enforcer: a neutral guard takes the monster over the player beside it (took {}) and "
		                  "does not turn on a player who strikes it (now {})",
		                  neutral_pick, neutral.target_id));
		return check.ok();
	}

	bool world_runtime::self_test_peace_rules(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr int aresden_guard_id = 56;
		constexpr int neutral_guard_id = 58;
		constexpr int rabbit_id = 2;
		constexpr int field_half = 4;
		constexpr std::uint32_t neutral_guid = creature_guid_base + 40'401;
		constexpr std::uint32_t striker_id = 4041;
		constexpr std::int64_t striker_character = 40'411;
		constexpr std::uint32_t victim_id = 4042;
		constexpr std::int64_t victim_character = 40'412;
		constexpr std::uint8_t stance_combat = 1;
		constexpr int pool_hp = 1000;
		constexpr std::uint8_t both_protections =
			net::entity_protection_keeper | net::entity_protection_player_proof;
		constexpr double now = 120.0;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const creature_template* neutral_template =
			rig.loaded ? rig.creatures.template_of(neutral_guard_id) : nullptr;
		const creature_template* aresden_template =
			rig.loaded ? rig.creatures.template_of(aresden_guard_id) : nullptr;
		const creature_template* rabbit_template = rig.loaded ? rig.creatures.template_of(rabbit_id) : nullptr;
		const bool ready = rig.loaded && field.has_value() && neutral_template != nullptr &&
		                   aresden_template != nullptr && rabbit_template != nullptr &&
		                   maps.damage_allowed(field->identity.id);
		check(ready, "peace rules: the catalogs load, the guards and the rabbit exist, a map has clear ground");
		if (!ready)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const game::tile_coord centre = field->centre;
		const std::int64_t map_id = field->identity.id;
		sim.m_now_seconds = now;

		// THE RULE: only an aggressive neutral creature that is no keeper keeps the peace - the neutral guard, not the
		// faction guards nor the passive wildlife.
		const auto proof_of = [&](const creature_template& tmpl)
		{
			npc built = self_test_creature(neutral_guid, map_id, centre.x, centre.y);
			apply_creature_template(built, tmpl, 0);
			return built.entity.is_player_proof();
		};
		check(proof_of(*neutral_template) && !proof_of(*aresden_template) && !proof_of(*rabbit_template),
		      "peace rules: the neutral guard is player-proof by rule; a faction guard and a rabbit are not");

		// THE VERDICT: a player may never strike it, Ctrl or not; it still reads as neutral, not as a keeper.
		npc neutral_row = self_test_creature(neutral_guid, map_id, centre.x, centre.y);
		apply_creature_template(neutral_row, *neutral_template, 0);
		neutral_row.max_hp = pool_hp;
		neutral_row.current_hp = pool_hp;
		sim.m_npcs.reserve(1);
		sim.m_clients.reserve(2); // held by reference below
		npc& neutral = sim.add_npc(std::move(neutral_row), now);
		client_session& striker =
			sim.self_test_enter_player(striker_id, striker_character, field->identity, centre.x + 1, centre.y);
		striker.entity.set_faction(game::faction::aresden);
		const game::combatant_identity guard_identity = game::identity_of_creature(neutral.entity);
		const game::attack_permission verdict =
			game::attack_permission_of(game::identity_of_player(striker.entity), guard_identity, sim.m_combat.pvp);
		check(verdict == game::attack_permission::forbidden && !game::may_strike(verdict, false, true) &&
		          game::compute_relationship(game::identity_of_player(striker.entity), guard_identity) ==
		              game::relationship::neutral,
		      "peace rules: a player's verdict on the neutral guard is forbidden, Ctrl or not, and it still reads neutral");

		// A SWING with safe mode off and Ctrl held is refused: no blow, and the guard does not turn on the player.
		net::attack_request request;
		request.target_id = neutral_guid;
		request.attack_type = attack_type_basic;
		request.stance = stance_combat;
		request.attack_modes = net::pack_attack_modes(false, true);
		sim.handle_attack(striker, request, now);
		check(neutral.current_hp == pool_hp && neutral.target_id == 0,
		      "peace rules: a player's swing at the neutral guard is refused - no damage, no retaliation");

		// ON THE WIRE: both protection bits survive the appear packet's round trip.
		net::entity_appeared appeared;
		appeared.kind = net::entity_kind::creature;
		appeared.object_id = neutral_guid;
		appeared.protection = both_protections;
		const std::optional<net::entity_appeared> read = net::entity_appeared::deserialize(appeared.serialize());
		check(read.has_value() && read->protection == both_protections,
		      "peace rules: entity_appeared carries the keeper and player-proof bits");

		// TRAVELERS ARE NEVER CRIMINALS (user, 2026-10-07): a traveler who kills a same-nation civilian is not
		// branded; a faction member who does is.
		client_session& victim =
			sim.self_test_enter_player(victim_id, victim_character, field->identity, centre.x - 1, centre.y);
		victim.entity.set_faction(game::faction::aresden);
		victim.entity.set_engagement(game::engagement::civilian);
		striker.entity.set_faction(game::faction::traveler);
		striker.entity.set_criminal_count(0);
		sim.judge_player_kill(striker, victim, now);
		const int traveler_count = striker.entity.get_criminal_count();
		striker.entity.set_faction(game::faction::aresden);
		sim.judge_player_kill(striker, victim, now);
		check(traveler_count == 0 && striker.entity.get_criminal_count() == sim.m_combat.criminal.brand_per_kill,
		      std::format("peace rules: a traveler's murder brands nobody (count {}); a nation member's brands them ({})",
		                  traveler_count, striker.entity.get_criminal_count()));
		return check.ok();
	}

	bool world_runtime::self_test_summon_owner_stream(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 4;
		constexpr std::uint32_t summon_guid = creature_guid_base + 40'501;
		constexpr std::uint32_t wild_guid = creature_guid_base + 40'502;
		constexpr std::uint32_t owner_id = 4051;
		constexpr std::uint32_t owner_new_id = 4053; // the id a relog would give the same character
		constexpr std::int64_t owner_character = 40'511;
		constexpr std::uint32_t watcher_id = 4052;
		constexpr std::int64_t watcher_character = 40'512;
		constexpr std::uint32_t round_trip_owner = 0x01020304; // every byte distinct, so an order slip shows
		constexpr double now = 130.0;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "summon owner: the catalogs load and a map has clear ground");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const game::tile_coord centre = field->centre;
		const std::int64_t map_id = field->identity.id;
		sim.m_now_seconds = now;
		sim.m_npcs.reserve(2);
		sim.m_clients.reserve(2); // held by reference below
		client_session& owner =
			sim.self_test_enter_player(owner_id, owner_character, field->identity, centre.x - 1, centre.y);
		client_session& watcher =
			sim.self_test_enter_player(watcher_id, watcher_character, field->identity, centre.x + 1, centre.y);

		// The last entity_appeared the watcher was sent for `id` since `mark`.
		const auto appeared_since = [&watcher](std::size_t mark, std::uint32_t id)
		{
			std::optional<net::entity_appeared> found;
			for (const net::message& sent : self_test_queued_messages(watcher, mark))
			{
				const std::optional<net::entity_appeared> appeared = net::entity_appeared::deserialize(sent);
				if (appeared.has_value() && appeared->object_id == id)
				{
					found = appeared;
				}
			}
			return found;
		};

		// A SUMMON names its owner's object id; a wild creature names nobody.
		npc summon_row = self_test_creature(summon_guid, map_id, centre.x, centre.y + 1);
		summon_row.summoner_character_id = owner_character;
		npc wild_row = self_test_creature(wild_guid, map_id, centre.x, centre.y - 1);
		std::size_t mark = watcher.conn.queued_bytes().size();
		sim.add_npc(std::move(summon_row), now, spawn_kind::summon);
		sim.add_npc(std::move(wild_row), now);
		sim.restream_subject(summon_guid);
		sim.restream_subject(wild_guid);
		const std::optional<net::entity_appeared> first = appeared_since(mark, summon_guid);
		const std::optional<net::entity_appeared> wild = appeared_since(mark, wild_guid);
		check(first.has_value() && first->summon_flags == net::entity_summon_summoned &&
		          first->summoner_id == owner_id && wild.has_value() && wild->summon_flags == 0 &&
		          wild->summoner_id == 0,
		      std::format("summon owner: a summon appears flagged with its owner's id ({}), a wild creature with none",
		                  first.has_value() ? first->summoner_id : 0));

		// THE OWNER LOGS OUT: everyone watching the summon is sent it again, flagged still, naming nobody.
		owner.entered = false;
		mark = watcher.conn.queued_bytes().size();
		sim.resend_summons_of(owner_character);
		const std::optional<net::entity_appeared> orphaned = appeared_since(mark, summon_guid);
		const std::optional<net::entity_appeared> wild_again = appeared_since(mark, wild_guid);
		check(orphaned.has_value() && orphaned->summon_flags == net::entity_summon_summoned &&
		          orphaned->summoner_id == 0 && !wild_again.has_value(),
		      "summon owner: on the owner's logout a watcher is re-sent the summon naming no owner, and nothing else");

		// THE OWNER LOGS BACK IN under a new object id: the watcher learns the new one.
		owner.entity.set_id(owner_new_id);
		owner.entered = true;
		mark = watcher.conn.queued_bytes().size();
		sim.resend_summons_of(owner_character);
		const std::optional<net::entity_appeared> returned = appeared_since(mark, summon_guid);
		check(returned.has_value() && returned->summoner_id == owner_new_id &&
		          known_contains(watcher.known_ids, summon_guid),
		      std::format("summon owner: on the owner's return a watcher is re-sent the summon with the new id {} (got {})",
		                  owner_new_id, returned.has_value() ? returned->summoner_id : 0));

		// ON THE WIRE: both fields survive the round trip, appended after the subtitles.
		net::entity_appeared appeared;
		appeared.kind = net::entity_kind::creature;
		appeared.object_id = summon_guid;
		appeared.summon_flags = net::entity_summon_summoned;
		appeared.summoner_id = round_trip_owner;
		const std::optional<net::entity_appeared> read = net::entity_appeared::deserialize(appeared.serialize());
		check(read.has_value() && read->summon_flags == net::entity_summon_summoned &&
		          read->summoner_id == round_trip_owner,
		      "summon owner: entity_appeared carries summon_flags and summoner_id");
		return check.ok();
	}

} // namespace hb::server

#endif // DEF_CLAUDE_TESTING
