#include "world_runtime.h"

#include "scripts/entity/attack_modules/spellcasting_module.h"
#include "scripts/probe_scripts.h"
#include "shared/game/dialogue.h"

#include "shared/util/self_test.h"
#include "shared/util/units.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// HB-0401 / HB-0405: declared attacks (picked by the gap, the chase stopping at the farthest usable one, a critical,
// a clamped reach; on probe scripts), then the first shipped scripts - the guards' declared attacks and the faction
// enforcer - on the self-test's real catalogs. Debug builds only. Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	namespace sc = scripts;

	namespace
	{

		// The last call of one hook in a journal, if any.
		std::optional<sc::probe_call> last_call(const sc::probe_journal& journal, sc::hook_id hook)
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
		}

		// How many calls of one hook a journal holds.
		std::size_t calls_of_hook(const sc::probe_journal& journal, sc::hook_id hook)
		{
			return static_cast<std::size_t>(std::count_if(journal.calls.begin(), journal.calls.end(),
			                                               [hook](const sc::probe_call& call) { return call.hook == hook; }));
		}

	} // namespace

	bool world_runtime::self_test_declared_attacks(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 6;
		constexpr int slime_id = 1;
		constexpr std::int32_t lightning_id = 18;
		constexpr std::uint32_t hunter_guid = creature_guid_base + 40'101;
		constexpr std::uint32_t player_id = 4011;
		constexpr std::int64_t player_character = 40'111;
		constexpr int sight = 6;
		constexpr int chase = 12;
		constexpr int melee_reach = 1;
		constexpr int swing_reach = 2;          // the declared critical swing: 1-2
		constexpr int spell_from = 3;           // the declared spell swing: 3-5
		constexpr int spell_reach = 5;
		constexpr int spell_gap = 4;            // inside the spell's band, past the swing's
		constexpr int past_sight = 99;
		constexpr int mid_gap = 3;
		constexpr int pool_hp = 1000;
		constexpr int ample_mana = 1000;
		constexpr int fixed_roll = 20;
		constexpr int test_critical_bonus = 10; // the seed's bonus may be 0; a known one proves it is added
		constexpr double never = 1.0e12;
		constexpr double now = 90.0;

		sc::probe_journal journal;
		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const game::map_data* map = field.has_value() ? maps.map_of(field->identity.id) : nullptr;
		const spell_definition* lightning = rig.loaded ? rig.spells.definition_of(lightning_id) : nullptr;
		const bool ready = rig.loaded && map != nullptr && rig.creatures.template_of(slime_id) != nullptr &&
		                   lightning != nullptr && lightning->cast_range_tiles >= spell_reach &&
		                   maps.damage_allowed(field->identity.id);
		check(ready, "declared attacks: the catalogs load, Lightning reaches and a map has clear ground");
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
			sim.self_test_enter_player(player_id, player_character, field->identity, centre.x + swing_reach, centre.y);
		player.max_hp = pool_hp;
		player.known_ids.push_back(hunter_guid); // a spell's packets reach its observers
		// A critical swing at 1-2 and a spell swing at 3-5, declared by an entity probe that also hears `hooks`.
		const sc::attack_option critical_swing{.kind = sc::attack_kind::swing,
		                                       .reach = {.min_tiles = melee_reach, .max_tiles = swing_reach},
		                                       .critical = true};
		const sc::attack_option spell_swing{.kind = sc::attack_kind::spell,
		                                    .spell_id = lightning_id,
		                                    .reach = {.min_tiles = spell_from, .max_tiles = spell_reach},
		                                    .cast_with_swing = true};
		const auto install = [&sim, &journal](std::optional<sc::attack_list> attacks, sc::hook_mask hooks)
		{
			sc::probe_config config;
			config.creature_ids = {slime_id};
			config.attacks = attacks;
			config.hooks = hooks;
			config.journal = &journal;
			sc::script_registry registry;
			registry.add(sc::make_probe(sc::entity_script_id::probe_first, "probe_attacks", std::move(config)));
			sim.m_scripts.self_test_replace_registry(std::move(registry));
			static_cast<void>(sim.m_scripts.relink_creatures(sim.m_npcs));
			journal.calls.clear();
		};
		// One gate with the player `gap` tiles east, and the swing it was shown.
		const auto gate = [&](int gap)
		{
			sim.self_test_place(player, centre.x + gap, centre.y);
			player.current_hp = pool_hp;
			take_target(hunter, player_id);
			hunter.next_step_time = 0.0;
			const std::size_t mark = player.conn.queued_bytes().size();
			sim.run_attack_gate(hunter, now);
			return self_test_landed_gate_swing(sim, player, hunter.entity.id(), now, mark);
		};
		// Whether a chaser `gap` tiles from its target plans a path (it does when the gap is past where it stops).
		const auto closes_in = [&](int gap)
		{
			sim.self_test_place(player, centre.x + gap, centre.y);
			take_target(hunter, player_id);
			hunter.path.clear();
			hunter.path_index = 0;
			sim.decide_npc(hunter, *map, now);
			return !hunter.path.empty();
		};
		const sc::hook_mask attack_hooks =
			sc::hook_bit(sc::hook_id::creature_before_attack) | sc::hook_bit(sc::hook_id::creature_on_attack);

		// BY THE GAP: at 2 the first declared attack (the critical swing) is the one before_attack is handed, and it
		// lands as attack_type 2 with the flat bonus, creature_on_attack told it is a critical.
		install(sc::attack_list{critical_swing, spell_swing}, attack_hooks);
		hunter.max_mp = ample_mana;
		hunter.current_mp = ample_mana;
		const int seeded_bonus = sim.m_combat.critical_flat_bonus;
		sim.m_combat.critical_flat_bonus = test_critical_bonus;
		const std::optional<hb::shared::net::attack_event> struck = gate(swing_reach);
		const std::optional<sc::probe_call> handed = last_call(journal, sc::hook_id::creature_before_attack);
		const std::optional<sc::probe_call> blow = last_call(journal, sc::hook_id::creature_on_attack);
		const int basic_damage = sim.creature_outgoing_damage(hunter, sim.player_defense(player), attack_type_basic);
		const int landed = pool_hp - player.current_hp;
		sim.m_combat.critical_flat_bonus = seeded_bonus;
		check(struck.has_value() && struck->attack_type == attack_type_critical &&
		          landed == basic_damage + test_critical_bonus && handed.has_value() && handed->critical &&
		          handed->reach == swing_reach && handed->gap == swing_reach && blow.has_value() && blow->critical &&
		          blow->base == landed,
		      std::format("declared attacks: at {} tiles the critical swing is picked and lands as attack_type 2 with the "
		                  "flat bonus ({} = a basic {} + {})",
		                  swing_reach, landed, basic_damage, test_critical_bonus));

		// At 4, with the mana, the spell swing: its motion with no blow, and the cast it carries.
		const std::size_t casts_before = sim.m_pending_casts.size();
		const std::optional<hb::shared::net::attack_event> carried = gate(spell_gap);
		const std::optional<sc::probe_call> spell_pick = last_call(journal, sc::hook_id::creature_before_attack);
		constexpr auto spell_delivery = static_cast<std::uint8_t>(hb::shared::net::attack_delivery::spell);
		check(carried.has_value() && carried->delivery == spell_delivery && carried->damage == 0 &&
		          player.current_hp == pool_hp && sim.m_pending_casts.size() == casts_before + 1 &&
		          hunter.current_mp == ample_mana - lightning->mana_cost && spell_pick.has_value() &&
		          spell_pick->spell == lightning_id && !spell_pick->critical,
		      "declared attacks: past the swing's reach the spell swing is picked and casts from its own mana");

		// THE CHASE stops at the farthest attack it can use now: 5 with the mana (it holds at 4), 2 without (it closes
		// in from 4, and at 4 nothing is attacked).
		hunter.current_mp = ample_mana;
		const int reach_with_mana = sim.reach_of(hunter);
		const bool holds_with_mana = !closes_in(spell_gap);
		hunter.current_mp = 0;
		const int reach_without = sim.reach_of(hunter);
		const bool closes_without = closes_in(spell_gap);
		journal.calls.clear();
		const std::optional<hb::shared::net::attack_event> broke = gate(spell_gap);
		check(reach_with_mana == spell_reach && holds_with_mana && reach_without == swing_reach && closes_without &&
		          !broke.has_value() && player.current_hp == pool_hp &&
		          calls_of_hook(journal, sc::hook_id::creature_before_attack) == 0,
		      std::format("declared attacks: the chase stops at the farthest usable reach ({} with mana, {} without), and "
		                  "with nothing usable at the gap before_attack is not asked",
		                  reach_with_mana, reach_without));

		// A reach past the framework's ceiling (the player's spell view range, not the sight) is clamped to it, and the
		// swing that used it counted as refused.
		const sc::attack_option long_swing{.kind = sc::attack_kind::swing,
		                                   .reach = {.min_tiles = melee_reach, .max_tiles = past_sight}};
		install(sc::attack_list{long_swing}, attack_hooks);
		const std::optional<hb::shared::net::attack_event> far_swing = gate(mid_gap);
		check(sim.reach_of(hunter) == hb::shared::game::attack_reach_tiles && far_swing.has_value() &&
		          sim.m_scripts.refused_answers(sc::hook_id::creature_before_attack) == 1,
		      "declared attacks: a reach past the view range (not the sight) is clamped to it and counted as refused");

		// No declaration: the template's one swing, out to its attack reach.
		install(std::nullopt, attack_hooks);
		const std::optional<hb::shared::net::attack_event> unscripted = gate(swing_reach);
		check(!unscripted.has_value() && sim.reach_of(hunter) == melee_reach &&
		          calls_of_hook(journal, sc::hook_id::creature_before_attack) == 0,
		      "declared attacks: with no declaration the creature's own swing and reach stand");

		// AN UNKNOWN SPELL ID (a script naming a missing spell) has a band nothing holds: no crash, no cast.
		constexpr std::int32_t missing_spell_id = 65'000;
		const sc::attack_option ghost_spell{.kind = sc::attack_kind::spell,
		                                    .spell_id = missing_spell_id,
		                                    .reach = {.min_tiles = spell_from, .max_tiles = spell_reach},
		                                    .cast_with_swing = true};
		install(sc::attack_list{ghost_spell}, attack_hooks);
		hunter.current_mp = ample_mana;
		const std::size_t casts_ghost = sim.m_pending_casts.size();
		const std::optional<hb::shared::net::attack_event> ghost_cast = gate(spell_gap);
		check(!sim.attack_band(ghost_spell).holds(spell_gap) && !ghost_cast.has_value() &&
		          sim.m_pending_casts.size() == casts_ghost,
		      "declared attacks: a creature naming an unknown spell id has no reach and casts nothing");

		// THE CIRCLE FOR SPELLS (HB-0415): a spell band is held against the circle's whole-tile gap, so a creature at
		// (13,13) - 18.4 tiles out - cannot cast and one at (15,0) can; a swing's melee band stays on the square.
		const sc::reach_band full_circle{.min_tiles = melee_reach, .max_tiles = game::attack_reach_tiles};
		check(!full_circle.holds(game::reach_gap_tiles(13, 13)) && full_circle.holds(game::reach_gap_tiles(15, 0)) &&
		          full_circle.holds(game::reach_gap_tiles(10, 11)) && !full_circle.holds(game::reach_gap_tiles(11, 11)) &&
		          full_circle.holds(game::reach_gap_tiles(12, 9)),
		      "declared attacks: a spell band holds (15,0), (10,11) and (12,9) but not (13,13) or (11,11)");
		const sc::reach_band melee_band = clamped_reach({.min_tiles = melee_reach, .max_tiles = melee_reach});
		check(melee_band.holds(game::chebyshev_distance(0, 0, 1, 1)) &&
		          !melee_band.holds(game::chebyshev_distance(0, 0, 2, 0)) &&
		          clamped_reach({.min_tiles = melee_reach, .max_tiles = past_sight}).max_tiles ==
		              game::attack_reach_tiles,
		      "declared attacks: a melee band still measures the square (a diagonal neighbour is adjacent)");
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
		constexpr int cast_max = 6;            // the spell swing's farthest gap (the guards' default)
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
		constexpr int cast_roll = 0;    // under every spell's chance: the cast-first roll always casts
		constexpr int no_cast_roll = 99; // past the guard's 50%: the roll falls to the swings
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
			if (!guard && links != nullptr && links->behavior != nullptr)
			{
				++others_linked;
			}
		}
		check(shipped.link_faults().empty() && runs(aresden_guard_id, sc::entity_script_id::guard_aresden) &&
		          runs(elvine_guard_id, sc::entity_script_id::guard_elvine) &&
		          runs(neutral_guard_id, sc::entity_script_id::guard_neutral) && others_linked == 0,
		      std::format("guard scripts: each guard type runs its own entity script and the faction enforcer, with no "
		                  "fault, and no other creature runs the enforcer ({} others)",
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
			return self_test_landed_gate_swing(sim, player, guard.entity.id(), at, gate_mark);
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

		// A CRITICAL WITHIN 4 when the cast roll misses: adjacent-ish and at the reach's edge alike, each blow a normal
		// one (the critical bonus is off by default, an unarmoured player), and no cast.
		const int seeded_bonus = sim.m_combat.critical_flat_bonus;
		sim.m_combat.critical_flat_bonus = test_critical_bonus;
		sim.m_forced_attack_roll = no_cast_roll;
		const int basic_blow = sim.creature_outgoing_damage(guard, sim.player_defense(player), attack_type_basic);
		constexpr auto melee_delivery = static_cast<std::uint8_t>(hb::shared::net::attack_delivery::melee);
		bool every_critical = true;
		for (int gap = 1; gap <= critical_reach; ++gap)
		{
			const std::optional<hb::shared::net::attack_event> swing = gate(gap);
			every_critical = every_critical && swing.has_value() && swing->attack_type == attack_type_critical &&
			                 swing->delivery == melee_delivery && pool_hp - player.current_hp == basic_blow &&
			                 guard.current_mp == guard_mana && !cast_after_swing();
		}
		check(every_critical,
		      std::format("guard scripts: with the cast roll missing, a guard strikes a critical with a normal blow ({}, "
		                  "no bonus {}) at every gap from 1 to 4",
		                  basic_blow, test_critical_bonus));

		// THE CAST ROLL AT 1-4: a roll under the guard's 50% casts even inside its critical reach (the full range).
		sim.m_forced_attack_roll = cast_roll;
		const std::optional<hb::shared::net::attack_event> close_cast = gate(near_gap);
		check(spell_swing(close_cast) && cast_after_swing(),
		      "guard scripts: a cast roll under the chance casts Lightning even at 2 tiles, inside the critical reach");
		sim.advance_pending_casts(now + casts_landed_seconds);

		// 5 AND 6 WITH MANA: the attack is a spell swing - its motion with no blow - and the Lightning it carries, paid
		// from its own pool, is what lands. With the pause at 0 and the roll casting, every ranged swing casts.
		bool every_spell_swing = true;
		int lightning_blow = 0;
		for (int gap = first_cast_gap; gap <= cast_max; ++gap)
		{
			const int mana_before = guard.current_mp;
			const std::optional<hb::shared::net::attack_event> swing = gate(gap);
			const bool motion_only = spell_swing(swing) && player.current_hp == pool_hp && cast_after_swing();
			lightning_blow = pool_hp - after_beats();
			every_spell_swing = every_spell_swing && motion_only && lightning_blow > 0 &&
			                    guard.current_mp == mana_before - lightning->mana_cost && sim.reach_of(guard) == cast_max;
		}
		check(every_spell_swing,
		      std::format("guard scripts: at 5 and 6 tiles an enemy player takes a spell swing (motion, no blow) and the "
		                  "Lightning it carries for {} MP (the last dealt {})",
		                  lightning->mana_cost, lightning_blow));

		// 7 TILES: no swing and no cast; its reach is 6, so the chase closes in.
		const int mana_at_seven = guard.current_mp;
		const std::optional<hb::shared::net::attack_event> seven_swing = gate(past_cast_max);
		const bool seven_quiet = !seven_swing.has_value() && !cast_after_swing() && guard.current_mp == mana_at_seven &&
		                         sim.reach_of(guard) == cast_max;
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
		                         sim.reach_of(guard) == critical_reach;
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
			guard_entry != nullptr && guard_entry->read_settings(
				{{"spells", nlohmann::json::array({{{"spell_id", lightning_id},
			                                        {"to_tiles", cast_max},
			                                        {"chance_percent", sc::default_cast_chance_percent},
			                                        {"cooldown_ms", cast_pause_ms}}})}},
				pause_fault);
		const bool pause_first_cast = spell_swing(gate(first_cast_gap)) && cast_after_swing();
		const int mana_in_pause = guard.current_mp;
		const std::optional<hb::shared::net::attack_event> pause_swing = gate(first_cast_gap);
		const bool pause_held = !pause_swing.has_value() && !cast_after_swing() && guard.current_mp == mana_in_pause &&
		                        sim.reach_of(guard) == critical_reach;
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
		sim.m_forced_attack_roll = no_cast_roll;
		take_target(placed_guard, monster_guid);
		placed_guard.next_step_time = 0.0;
		monster.next_step_time = 0.0;
		monster.step_pause = 0.0;
		sim.run_attack_gate(placed_guard, now);
		sim.flush_pending_swing(guard_guid, now); // HB-0637: the blow lands at its impact
		const int monster_critical =
			sim.creature_outgoing_damage(placed_guard, sim.creature_defense(monster), attack_type_critical);
		const int monster_basic =
			sim.creature_outgoing_damage(placed_guard, sim.creature_defense(monster), attack_type_basic);
		sim.m_combat.critical_flat_bonus = seeded_bonus;
		check(monster.current_hp == pool_hp - monster_basic && monster_critical > monster_basic,
		      std::format("guard scripts: a monster within 4 takes the guard's critical too, a normal blow ({} against "
		                  "the flat-bonus critical {})",
		                  monster_basic, monster_critical));
		sim.m_forced_attack_roll.reset();
		return check.ok();
	}

	bool world_runtime::self_test_beast_scripts(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		// The two creatures that strike the guards' way (HB-0410) and the reaches they were given.
		struct beast
		{
			int creature_id = 0;
			sc::entity_script_id script = sc::entity_script_id::none;
			int critical_reach = 0;
			int cast_max = 0;
			std::uint32_t guid = 0;
			std::string_view name;
		};
		constexpr int cyclops_id = 19;
		constexpr int hellhound_id = 15;
		const std::array<beast, 2> beasts = {
			beast{.creature_id = cyclops_id, .script = sc::entity_script_id::cyclops, .critical_reach = 3,
		          .cast_max = 6, .guid = creature_guid_base + 40'501, .name = "cyclops"},
			beast{.creature_id = hellhound_id, .script = sc::entity_script_id::hellhound, .critical_reach = 2,
		          .cast_max = 6, .guid = creature_guid_base + 40'502, .name = "hellhound"}};
		constexpr std::int32_t lightning_id = 18;
		constexpr double casts_landed_seconds = 5.0; // past every beat of a Lightning cast
		constexpr int field_half = 8;
		constexpr std::uint32_t player_id = 4051;
		constexpr std::int64_t player_character = 40'511;
		constexpr int pool_hp = 1000;
		constexpr int beast_mana = 1000;
		constexpr int fixed_roll = 20;
		constexpr int test_critical_bonus = 10; // the seed's bonus may be 0; a known one proves every swing carries it
		constexpr int near_gap = 2;
		constexpr int cast_roll = 0;     // under the 50%: the cast-first roll casts
		constexpr int no_cast_roll = 99; // past it: the roll falls to the swings
		constexpr double never = 1.0e12;
		constexpr double now = 100.0;

		for (const beast& animal : beasts)
		{
			const std::string label = std::format("{} scripts", animal.name);
			const int first_cast_gap = animal.critical_reach + 1;
			const int past_cast_max = animal.cast_max + 1;
			self_test_rig rig(world, maps);
			const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
			const game::map_data* map = field.has_value() ? maps.map_of(field->identity.id) : nullptr;
			const creature_template* animal_template =
				rig.loaded ? rig.creatures.template_of(animal.creature_id) : nullptr;
			const spell_definition* lightning = rig.loaded ? rig.spells.definition_of(lightning_id) : nullptr;
			// The world data gives the creature the mana for Lightning: a pool that could never cast would be silent.
			const bool ready = rig.loaded && map != nullptr && animal_template != nullptr && lightning != nullptr &&
			                   animal_template->mp_min >= lightning->mana_cost && maps.damage_allowed(field->identity.id);
			check(ready, std::format("{}: the catalogs load, the creature has mana for Lightning, a map has clear ground",
			                         label));
			if (!ready)
			{
				continue;
			}

			// LINKED: this creature runs its own entity script, with no fault.
			sc::script_registry shipped;
			sc::register_all(shipped);
			shipped.link_spells(rig.spells);
			shipped.link_creatures(rig.creatures);
			const sc::creature_links* links = shipped.links_of(animal.creature_id);
			check(shipped.link_faults().empty() && links != nullptr && links->entity == shipped.find(animal.script) &&
			          !links->entity->faulted() && links->behavior == nullptr,
			      std::format("{}: the creature runs its own entity script, with no fault", label));

			world_runtime& sim = *rig.sim;
			const game::tile_coord centre = field->centre;
			sim.m_now_seconds = now;
			sim.m_npcs.reserve(1);
			sim.m_clients.reserve(1); // held by reference below
			npc row = self_test_creature(animal.guid, field->identity.id, centre.x, centre.y);
			row.creature_id = animal.creature_id;
			row.spawn_x = centre.x;
			row.spawn_y = centre.y;
			row.entity.set_faction(game::faction::enemy);
			row.next_attack_time = never;
			row.is_aggressive = true;
			row.aggro_radius = animal_template->sight_range;
			row.attack_radius = animal_template->attack_range;
			row.damage_min = fixed_roll;
			row.damage_max = fixed_roll;
			row.max_mp = beast_mana;
			row.current_mp = beast_mana;
			npc& hunter = sim.add_npc(std::move(row), now);
			client_session& player = sim.self_test_enter_player(player_id, player_character, field->identity,
			                                                    centre.x + near_gap, centre.y);
			player.entity.set_faction(game::faction::elvine);
			player.max_hp = pool_hp;
			player.known_ids.push_back(animal.guid);
			check(hunter.scripted, std::format("{}: a placed creature is built with its script", label));

			// One gate with the player standing `gap` tiles east, and the swing it was shown.
			std::size_t gate_mark = 0;
			const auto gate = [&](int gap)
			{
				sim.self_test_place(player, centre.x + gap, centre.y);
				player.current_hp = pool_hp;
				take_target(hunter, player_id);
				hunter.next_step_time = 0.0;
				gate_mark = player.conn.queued_bytes().size();
				sim.m_now_seconds = now;
				sim.run_attack_gate(hunter, now);
				return self_test_landed_gate_swing(sim, player, hunter.entity.id(), now, gate_mark);
			};
			// Whether the last gate told the creature's Lightning after its swing.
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
					if (!cast_at.has_value() && resolved.has_value() && resolved->caster_id == animal.guid &&
					    resolved->spell_id == lightning_id)
					{
						cast_at = index;
					}
				}
				return swing_at.has_value() && cast_at.has_value() && *swing_at < *cast_at;
			};
			const auto spell_swing = [](const std::optional<hb::shared::net::attack_event>& swing)
			{
				constexpr auto spell_delivery = static_cast<std::uint8_t>(hb::shared::net::attack_delivery::spell);
				return swing.has_value() && swing->delivery == spell_delivery && swing->attack_type == attack_type_basic &&
				       swing->hit == hb::shared::net::attack_hit_missed && swing->damage == 0 && swing->killed == 0;
			};
			const auto close_in = [&]()
			{
				hunter.state = npc::ai_state::chase;
				hunter.path.clear();
				hunter.path_index = 0;
				sim.decide_npc(hunter, *map, now);
				return !hunter.path.empty();
			};

			// A CRITICAL WITHIN ITS REACH: each blow the basic roll plus the bonus, and never a cast there.
			const int seeded_bonus = sim.m_combat.critical_flat_bonus;
			sim.m_combat.critical_flat_bonus = test_critical_bonus;
			sim.m_forced_attack_roll = no_cast_roll;
			const int basic_blow = sim.creature_outgoing_damage(hunter, sim.player_defense(player), attack_type_basic);
			constexpr auto melee_delivery = static_cast<std::uint8_t>(hb::shared::net::attack_delivery::melee);
			bool every_critical = true;
			for (int gap = 1; gap <= animal.critical_reach; ++gap)
			{
				const std::optional<hb::shared::net::attack_event> swing = gate(gap);
				every_critical = every_critical && swing.has_value() && swing->attack_type == attack_type_critical &&
				                 swing->delivery == melee_delivery && pool_hp - player.current_hp == basic_blow &&
				                 hunter.current_mp == beast_mana && !cast_after_swing();
			}
			sim.m_combat.critical_flat_bonus = seeded_bonus;
			check(every_critical, std::format("{}: with the cast roll missing, a critical with a normal blow ({}, no bonus "
			                                  "{}) at every gap from 1 to {}",
			                                  label, basic_blow, test_critical_bonus, animal.critical_reach));
			sim.m_forced_attack_roll = cast_roll;

			// PAST IT, OUT TO ITS CAST REACH: a spell swing (motion, no blow) carrying Lightning from its own mana.
			bool every_spell_swing = true;
			int lightning_blow = 0;
			for (int gap = first_cast_gap; gap <= animal.cast_max; ++gap)
			{
				const int mana_before = hunter.current_mp;
				const std::optional<hb::shared::net::attack_event> swing = gate(gap);
				const bool motion_only = spell_swing(swing) && player.current_hp == pool_hp && cast_after_swing();
				sim.advance_pending_casts(now + casts_landed_seconds);
				lightning_blow = pool_hp - player.current_hp;
				every_spell_swing = every_spell_swing && motion_only && lightning_blow > 0 &&
				                    hunter.current_mp == mana_before - lightning->mana_cost &&
				                    sim.reach_of(hunter) == animal.cast_max;
			}
			check(every_spell_swing,
			      std::format("{}: at {} to {} tiles a spell swing (motion, no blow) carries Lightning for {} MP (the "
			                  "last dealt {})",
			                  label, first_cast_gap, animal.cast_max, lightning->mana_cost, lightning_blow));

			// ONE PAST THE CAST REACH: no swing and no cast, and the chase closes in.
			const int mana_past = hunter.current_mp;
			const std::optional<hb::shared::net::attack_event> past_swing = gate(past_cast_max);
			const bool past_quiet = !past_swing.has_value() && !cast_after_swing() && hunter.current_mp == mana_past &&
			                        sim.reach_of(hunter) == animal.cast_max;
			check(past_quiet && close_in(),
			      std::format("{}: at {} tiles it neither swings nor casts, and closes in", label, past_cast_max));

			// NO MANA: no swing and no cast at the first spell gap; its reach drops to the critical and the chase closes.
			hunter.current_mp = 0;
			const std::optional<hb::shared::net::attack_event> broke_swing = gate(first_cast_gap);
			const bool broke_quiet = !broke_swing.has_value() && player.current_hp == pool_hp && !cast_after_swing() &&
			                         sim.reach_of(hunter) == animal.critical_reach;
			check(broke_quiet && close_in(),
			      std::format("{}: with no mana at {} tiles it neither swings nor casts, and closes to {}", label,
			                  first_cast_gap, animal.critical_reach));
		}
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

		// A probe declaring Lightning alone (no swing reaches the gap, so nothing but the cast can act) and setting
		// its cooldown at before_attack, never asking can_cast: the framework rule alone.
		sc::probe_config chooser;
		chooser.creature_ids = {slime_id};
		chooser.attacks = sc::attack_list{{.kind = sc::attack_kind::spell,
		                                   .spell_id = lightning_id,
		                                   .reach = {.max_tiles = target_gap}}};
		chooser.hooks = sc::hook_bit(sc::hook_id::creature_before_attack);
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

		// WITHOUT THE MANA the spell is not usable: nothing goes out and nothing starts.
		caster.current_mp = 0;
		const bool broke_cast = gate(now);
		check(!broke_cast && caster.cast_cooldowns.empty() && !cooling(now),
		      "cast cooldown: a spell without the mana is not cast and starts no cooldown");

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
		settle_cast_cooldown(caster, lightning_id, sc::cast_refusal::unknown_spell, cooldown_ms, now);
		settle_cast_cooldown(caster, lightning_id, sc::cast_refusal::not_enough_mana, cooldown_ms, now);
		check(caster.cast_cooldowns.empty(),
		      "cast cooldown: an unknown spell or no mana starts no cooldown");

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

	bool world_runtime::self_test_pets(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 4;
		constexpr int pendant_id = 990'436;    // outside every seeded item id
		constexpr int summon_row = 990'436;    // outside every seeded item_effects id
		constexpr std::uint64_t pendant_guid = 990'436;
		constexpr int pet_id = 5;   // above its tier: summon_pet's values are no min/max band
		constexpr int pet_tier = 0;
		constexpr std::uint32_t owner_id = 4071;
		constexpr std::int64_t owner_character = 40'711;
		constexpr std::uint32_t watcher_id = 4072;
		constexpr std::int64_t watcher_character = 40'712;
		constexpr double now = 140.0;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "pets: the catalogs load and a map has clear ground");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const game::tile_coord centre = field->centre;
		sim.m_now_seconds = now;
		sim.m_clients.reserve(2); // held by reference below

		effect_definition summon;
		summon.id = summon_row;
		summon.kind = static_cast<int>(game::item_effect::summon_pet);
		summon.trigger = static_cast<int>(game::effect_trigger::on_equip);
		summon.pet_id = pet_id;
		summon.pet_tier = pet_tier;
		effect_definition banded = summon;
		banded.kind = static_cast<int>(game::item_effect::heal);
		banded.value_min = 2;
		banded.value_max = 1;
		check(!item_service::value_band_inverted(summon) && item_service::value_band_inverted(banded),
		      "pets: a summon_pet row carries no band (named pet columns); an inverted band is a fault");
		rig.items.self_test_define_effect(summon);
		item_definition pendant;
		pendant.id = pendant_id;
		pendant.equip_position = static_cast<int>(game::equip_position::neck);
		pendant.effect_ids.front() = summon_row;
		rig.items.self_test_define(pendant);

		client_session& owner =
			sim.self_test_enter_player(owner_id, owner_character, field->identity, centre.x - 1, centre.y);
		client_session& watcher =
			sim.self_test_enter_player(watcher_id, watcher_character, field->identity, centre.x + 1, centre.y);
		net::inventory_item worn;
		worn.guid = pendant_guid;
		worn.item_id = static_cast<decltype(worn.item_id)>(pendant_id);
		worn.location = location_equipped;
		owner.inventory.push_back(worn);
		sim.restream_subject(owner_id); // the watcher sees the owner, as a pet's observers must

		// The last pet appearance a session was sent since `mark`; whether it was told `id` vanished.
		const auto pet_shown = [](client_session& session, std::size_t mark)
		{
			std::optional<net::entity_appeared> found;
			for (const net::message& sent : self_test_queued_messages(session, mark))
			{
				const std::optional<net::entity_appeared> appeared = net::entity_appeared::deserialize(sent);
				if (appeared.has_value() && appeared->kind == net::entity_kind::pet)
				{
					found = appeared;
				}
			}
			return found;
		};
		const auto vanished = [](client_session& session, std::size_t mark, std::uint32_t id,
		                         game::entity_vanish_reason reason)
		{
			for (const net::message& sent : self_test_queued_messages(session, mark))
			{
				const std::optional<net::entity_vanished> gone = net::entity_vanished::deserialize(sent);
				if (gone.has_value() && gone->object_id == id)
				{
					return gone->reason == static_cast<std::uint8_t>(reason);
				}
			}
			return false;
		};
		constexpr std::uint8_t summoned = static_cast<std::uint8_t>(game::pet_arrival::summoned);
		constexpr std::uint8_t already_present = static_cast<std::uint8_t>(game::pet_arrival::already_present);
		constexpr game::entity_vanish_reason removed = game::entity_vanish_reason::removed;
		constexpr game::entity_vanish_reason left_view = game::entity_vanish_reason::left_view;

		// SUMMONED: the worn pendant brings its pet out, to its owner and to whoever sees the owner.
		std::size_t owner_mark = owner.conn.queued_bytes().size();
		std::size_t watcher_mark = watcher.conn.queued_bytes().size();
		owner.pet_stale = true;
		owner.pet_summoned = true; // as equip_item sets it
		sim.settle_pets();
		const std::uint32_t pet_object = owner.pet.object_id;
		const std::optional<net::entity_appeared> seen = pet_shown(watcher, watcher_mark);
		check(pet_object != 0 && seen.has_value() && seen->object_id == pet_object && seen->pet_id == pet_id &&
		          seen->pet_tier == pet_tier && seen->summoner_id == owner_id && seen->display_id == 0 &&
		          seen->creature_id == 0 && seen->name.empty() && seen->x == owner.entity.tile_x() &&
		          seen->y == owner.entity.tile_y() && pet_shown(owner, owner_mark).has_value(),
		      "pets: a worn summon_pet pendant shows its pet to the owner and the watcher, on the owner's tile");
		check(seen.has_value() && seen->pet_arrival == summoned && !owner.pet_summoned,
		      "pets: the pet an equip brings out arrives as summoned, once");
		check(sim.find_session(pet_object) == nullptr && sim.find_npc(pet_object) == nullptr,
		      "pets: a pet is neither a player nor a creature, so nothing can target it");

		// UNEQUIPPED through the funnel: it vanishes for both.
		owner_mark = owner.conn.queued_bytes().size();
		watcher_mark = watcher.conn.queued_bytes().size();
		unequip_item(owner, owner.inventory.back(), unequip_cause::requested);
		sim.settle_pets();
		check(owner.pet.object_id == 0 && sim.m_pets_out == 0 && vanished(owner, owner_mark, pet_object, removed) &&
		          vanished(watcher, watcher_mark, pet_object, removed),
		      "pets: taking the pendant off vanishes the pet for everyone, as removed");

		// DEATH and REVIVE: gone with the corpse, back once alive.
		owner.inventory.back().location = location_equipped;
		owner.pet_stale = true;
		sim.settle_pets();
		const std::uint32_t second_pet = owner.pet.object_id;
		watcher_mark = watcher.conn.queued_bytes().size();
		owner.dead = true;
		owner.pet_stale = true;
		sim.settle_pets();
		const bool gone_dead = owner.pet.object_id == 0 && vanished(watcher, watcher_mark, second_pet, removed);
		watcher_mark = watcher.conn.queued_bytes().size();
		owner.dead = false;
		owner.pet_stale = true;
		sim.settle_pets();
		const std::optional<net::entity_appeared> revived = pet_shown(watcher, watcher_mark);
		check(gone_dead && owner.pet.object_id != 0 && revived.has_value() && revived->pet_arrival == already_present,
		      "pets: the pet vanishes (removed) with its owner's death and returns, already present, with the revive");

		// INTEREST AREA: the owner leaving the watcher's view takes the pet as left_view; coming back, already present.
		const std::uint32_t third_pet = owner.pet.object_id;
		watcher_mark = watcher.conn.queued_bytes().size();
		std::erase(watcher.known_ids, owner_id);
		sim.reconcile_pet_view(watcher, owner_id);
		const bool left = vanished(watcher, watcher_mark, third_pet, left_view);
		watcher_mark = watcher.conn.queued_bytes().size();
		watcher.known_ids.push_back(owner_id);
		sim.reconcile_pet_view(watcher, owner_id);
		const std::optional<net::entity_appeared> back = pet_shown(watcher, watcher_mark);
		check(left && back.has_value() && back->pet_arrival == already_present,
		      "pets: a pet leaving view vanishes as left_view and re-enters already present, never summoned");

		// ON THE WIRE: the two appended bytes round-trip, and a non-pet carries no_pet_id.
		net::entity_appeared appeared;
		appeared.kind = net::entity_kind::pet;
		appeared.pet_id = pet_id;
		appeared.pet_tier = pet_tier;
		appeared.pet_arrival = summoned;
		const std::optional<net::entity_appeared> read = net::entity_appeared::deserialize(appeared.serialize());
		const std::optional<net::entity_appeared> plain =
			net::entity_appeared::deserialize(net::entity_appeared{}.serialize());
		check(read.has_value() && read->kind == net::entity_kind::pet && read->pet_id == pet_id &&
		          read->pet_tier == pet_tier && plain.has_value() && plain->pet_id == net::no_pet_id,
		      "pets: entity_appeared carries pet_id and pet_tier; a non-pet carries no_pet_id");
		check(read.has_value() && read->pet_arrival == summoned && plain.has_value() &&
		          plain->pet_arrival == already_present,
		      "pets: entity_appeared carries pet_arrival; a non-pet is already_present");
		// HB-0430: the summoner's name and the remaining lifetime ride after pet_arrival; a plain one carries neither.
		constexpr std::uint32_t remaining_ms = 599'000;
		net::entity_appeared summoned_one;
		summoned_one.summoner_name = "Owner";
		summoned_one.summon_remaining_ms = remaining_ms;
		const std::optional<net::entity_appeared> owned = net::entity_appeared::deserialize(summoned_one.serialize());
		check(owned.has_value() && owned->summoner_name == "Owner" && owned->summon_remaining_ms == remaining_ms &&
		          plain.has_value() && plain->summoner_name.empty() && plain->summon_remaining_ms == 0,
		      "summons: entity_appeared carries summoner_name and summon_remaining_ms; a plain one carries neither");
		net::entity_vanished gone;
		gone.object_id = pet_object;
		gone.reason = static_cast<std::uint8_t>(removed);
		const net::message gone_message = gone.serialize();
		const std::optional<net::entity_vanished> gone_read = net::entity_vanished::deserialize(gone_message);
		constexpr std::size_t vanished_payload_bytes = 5; // u32 object_id + u8 reason
		check(gone_read.has_value() && gone_read->object_id == pet_object &&
		          gone_read->reason == static_cast<std::uint8_t>(removed) &&
		          gone_message.payload.size() == net::message_id_size + vanished_payload_bytes,
		      "pets: entity_vanished carries its reason in a 5-byte payload");

		// HB-0544, on the same verify world: the seeded animation rows load as exactly the compiled defaults and the blob
		// round-trips; the resource id is pinned, and a malformed blob parses as nothing.
		net::cache_service animation_cache;
		const std::array animation_owned = {net::cache_resource::animation};
		const std::array<std::string, 1> animation_locales = {std::string(net::cache_default_locale)};
		const bool animation_loaded = animation_cache.load(world, animation_owned, animation_locales);
		const std::span<const std::uint8_t> animation_bytes =
			animation_cache.structure_bytes(net::cache_resource::animation);
		const std::optional<game::animation_table> seeded_animation = net::parse_animation_blob(animation_bytes);
		const std::vector<std::uint8_t> default_blob = net::serialize_animation_blob(game::default_animation);
		constexpr std::size_t timing_bytes = 4; // u16 period + u8 frames + u8 loops
		constexpr std::size_t count_bytes = 3;  // hair count + the two action counts
		constexpr std::size_t animation_blob_bytes =
			count_bytes + timing_bytes * (game::entity_action_count + game::creature_action_count);
		check(animation_loaded && seeded_animation.has_value() && *seeded_animation == game::default_animation &&
		          default_blob.size() == animation_blob_bytes &&
		          std::ranges::equal(default_blob, animation_bytes),
		      "animation: the seeded action_timings + hair_styles equal the compiled defaults, byte for byte");
		std::vector<std::uint8_t> zero_hair = default_blob;
		zero_hair[0] = 0;
		std::vector<std::uint8_t> animation_trailing = default_blob;
		animation_trailing.push_back(0);
		std::vector<std::uint8_t> short_count = default_blob;
		short_count[1] = static_cast<std::uint8_t>(game::entity_action_count - 1);
		constexpr std::uint16_t pinned_animation_id = 23;
		check(!net::parse_animation_blob(zero_hair).has_value() && !net::parse_animation_blob(animation_trailing).has_value() &&
		          !net::parse_animation_blob(short_count).has_value() &&
		          static_cast<std::uint16_t>(net::cache_resource::animation) == pinned_animation_id &&
		          !net::is_localized_cache_resource(net::cache_resource::animation),
		      "animation: cache resource 23 is a structure; a zero hair count, wrong action count or trailing byte is refused");

		// HB-0442, on the same verify world: the appearance_colors cache loads, round-trips, and settles a stored id.
		net::cache_service palette_cache;
		const std::array palette_owned = {net::cache_resource::appearance_colors};
		const std::array<std::string, 1> palette_locales = {std::string(net::cache_default_locale)};
		const bool palette_loaded = palette_cache.load(world, palette_owned, palette_locales);
		const std::span<const std::uint8_t> palette_bytes =
			palette_cache.structure_bytes(net::cache_resource::appearance_colors);
		const std::vector<net::appearance_color_cache_row> palette = net::parse_appearance_colors_blob(palette_bytes);
		const bool sorted = std::ranges::is_sorted(palette, [](const auto& a, const auto& b)
		                                           { return a.usage != b.usage ? a.usage < b.usage : a.id < b.id; });
		check(palette_loaded && !palette.empty() && sorted &&
		          net::serialize_appearance_colors_blob(palette) ==
		              std::vector<std::uint8_t>(palette_bytes.begin(), palette_bytes.end()),
		      "appearance colors: the cache loads the seeded palette sorted by (usage, id) and round-trips byte for byte");
		// HB-0569: a row carries blend_mode and signed channels; the reader consumes the blob exactly; every loaded row
		// holds its mode's range (luminance 0..255, add -255..255).
		constexpr std::int16_t signed_offset = -99;
		const std::vector<net::appearance_color_cache_row> signed_rows = {
			net::appearance_color_cache_row{.usage = static_cast<std::uint8_t>(game::appearance_usage::armor), .id = 10,
		                                    .blend_mode = static_cast<std::uint8_t>(game::tint_blend::add),
		                                    .red = signed_offset, .green = 0, .blue = 255}};
		std::vector<std::uint8_t> signed_bytes = net::serialize_appearance_colors_blob(signed_rows);
		const bool signed_round_trip = net::parse_appearance_colors_blob(signed_bytes) == signed_rows;
		signed_bytes.push_back(0);
		const bool palette_in_range = std::ranges::all_of(palette, [](const net::appearance_color_cache_row& row)
		{
			const bool luminance = row.blend_mode == static_cast<std::uint8_t>(game::tint_blend::luminance);
			const int low = luminance ? 0 : -255;
			return (luminance || row.blend_mode == static_cast<std::uint8_t>(game::tint_blend::add)) && row.red >= low &&
			       row.green >= low && row.blue >= low && row.red <= 255 && row.green <= 255 && row.blue <= 255;
		});
		check(signed_round_trip && net::parse_appearance_colors_blob(signed_bytes).empty() && palette_in_range,
		      "appearance colors: blend_mode and signed channels round-trip, a trailing byte is refused, loaded rows hold their range");
		constexpr std::uint16_t missing_color = 0xFFFF;
		const std::uint16_t first_skin =
			net::appearance_color_or_first(palette, game::appearance_usage::skin, missing_color);
		const std::uint16_t kept_skin = net::appearance_color_or_first(palette, game::appearance_usage::skin, first_skin);
		check(first_skin != 0 && kept_skin == first_skin,
		      "appearance colors: a held id is kept; a missing one falls back to the usage's lowest id");
		game::appearance zero_look;
		game::appearance good_look;
		good_look.skin = static_cast<std::uint8_t>(first_skin);
		good_look.hair_color = static_cast<std::uint8_t>(first_skin);
		good_look.underwear_color = static_cast<std::uint8_t>(first_skin);
		check(!game::is_valid(zero_look) && game::is_valid(good_look),
		      "appearance colors: a 0 skin, hair or underwear colour is never valid");

		// HB-0450: restore_mana and restore_stamina roll into MP / SP, capped at the max, and push vitals_update.
		constexpr int restore_amount = 7;
		constexpr int pool_max = 50;
		constexpr int pool_near_full = 47;
		effect_definition restore;
		restore.value_min = restore_amount;
		restore.value_max = restore_amount;
		owner.max_mp = pool_max;
		owner.current_mp = 0;
		owner.max_sp = pool_max;
		owner.current_sp = pool_near_full;
		restore.kind = static_cast<int>(game::item_effect::restore_mana);
		owner_mark = owner.conn.queued_bytes().size();
		static_cast<void>(sim.apply_item_effect(owner, restore, now));
		restore.kind = static_cast<int>(game::item_effect::restore_stamina);
		static_cast<void>(sim.apply_item_effect(owner, restore, now));
		bool vitals_sent = false;
		for (const net::message& sent : self_test_queued_messages(owner, owner_mark))
		{
			vitals_sent = vitals_sent || net::vitals_update::deserialize(sent).has_value();
		}
		check(owner.current_mp == restore_amount && owner.current_sp == pool_max && vitals_sent &&
		          game::item_effect_of_key("restore_mana") == game::item_effect::restore_mana &&
		          game::item_effect_of_key("restore_stamina") == game::item_effect::restore_stamina,
		      "potions: restore_mana adds its roll to MP, restore_stamina caps SP at its max, and vitals_update follows");
		net::item_catalog_cache tinted;
		net::item_cache_row potion;
		potion.color_id = restore_amount;
		potion.mastery_id = static_cast<std::int8_t>(net::mastery_not_applicable); // HB-0493: -1 survives the trip
		tinted.items.push_back(potion);
		const net::item_catalog_cache tinted_back = net::parse_items_blob(net::serialize_items_blob(tinted));
		std::string tint_fault;
		check(tinted_back.items.size() == 1 && tinted_back.items.front().color_id == restore_amount &&
		          tinted_back.items.front().mastery_id == net::mastery_not_applicable &&
		          sim.item_tints_resolve(tint_fault),
		      "potions: item_cache_row carries color_id; every seeded item tint resolves in appearance_colors");

		// HB-0489 MASTERIES: the agreed ids, the roster blob, the owner message, the boot check and the one write path.
		check(static_cast<std::uint16_t>(net::message_id::character_masteries) == 0x0205 &&
		          static_cast<std::uint16_t>(net::cache_resource::masteries) == 21 &&
		          static_cast<std::uint16_t>(net::cache_resource::loc_mastery) == 22 &&
		          !net::is_localized_cache_resource(net::cache_resource::masteries) &&
		          net::is_localized_cache_resource(net::cache_resource::loc_mastery) &&
		          !net::is_localized_cache_resource(net::cache_resource::chat_commands) &&
		          net::is_localized_cache_resource(net::cache_resource::script_strings),
		      "masteries wire: message 0x0205, resources 21 (structure) and 22 (strings)");
		check(static_cast<std::uint16_t>(net::cache_resource::loc_other) == 28 &&
		          net::is_localized_cache_resource(net::cache_resource::loc_other),
		      "localization wire: loc_other (28) is a strings slice");
		constexpr std::uint8_t probe_rank = 100;
		constexpr std::uint8_t probe_kind = 1;
		constexpr std::int16_t probe_sort = -3;
		const std::vector<net::mastery_cache_row> roster_probe = {
			net::mastery_cache_row{.id = 0, .internal_name = "hand_to_hand", .bonuses = {{probe_rank, probe_kind}}},
			net::mastery_cache_row{.id = 10, .internal_name = "magic_resistance", .mastery_group = 3, .gain_type = 3,
		                           .element = 0, .start_mastery = 5, .sort_order = probe_sort}};
		const std::vector<std::uint8_t> roster_bytes = net::serialize_masteries_blob(roster_probe);
		std::vector<std::uint8_t> roster_short = roster_bytes;
		roster_short.pop_back();
		check(net::parse_masteries_blob(roster_bytes) == roster_probe && net::parse_masteries_blob(roster_short).empty(),
		      "masteries wire: the roster blob round-trips (element, negative sort, bonuses); a short blob is empty");
		constexpr std::uint32_t probe_progress = 70000;
		net::character_masteries held;
		held.masteries = {{.mastery_id = 2, .mastery = 40, .progress = probe_progress}, {.mastery_id = 15, .mastery = 5}};
		const net::message held_message = held.serialize();
		const std::optional<net::character_masteries> held_back = net::character_masteries::deserialize(held_message);
		net::message over_max = held_message;
		constexpr std::size_t first_value_offset = 4; // u16 id, u8 count, u8 mastery_id
		over_max.payload[first_value_offset] = net::mastery_max + 1;
		net::message trailing = held_message;
		trailing.payload.push_back(0);
		net::message short_by_one = held_message;
		short_by_one.payload.pop_back();
		net::message over_count = held_message;
		constexpr std::size_t count_offset = 2; // after the u16 id
		over_count.payload[count_offset] = static_cast<std::uint8_t>(net::max_character_masteries + 1);
		check(held_back.has_value() && held_back->masteries == held.masteries &&
		          !net::character_masteries::deserialize(over_max).has_value() &&
		          !net::character_masteries::deserialize(trailing).has_value() &&
		          !net::character_masteries::deserialize(short_by_one).has_value() &&
		          !net::character_masteries::deserialize(over_count).has_value(),
		      "masteries wire: character_masteries round-trips; a value over 100, a count over 64, a short payload or a "
		      "trailing byte is refused");
		std::string mastery_fault;
		check(sim.item_masteries_resolve(mastery_fault) && sim.mastery_of(0) != nullptr,
		      "masteries: the roster holds Hand to hand (id 0) and every seeded item's mastery_id resolves");
		const net::mastery_cache_row* trained = sim.mastery_of(10);
		if (trained != nullptr)
		{
			constexpr int raised = 250; // clamps to mastery_max
			constexpr std::uint32_t raised_progress = 9;
			owner_mark = owner.conn.queued_bytes().size();
			const bool set = sim.set_mastery(owner, trained->id, raised, raised_progress);
			std::optional<net::character_masteries> pushed;
			for (const net::message& sent : self_test_queued_messages(owner, owner_mark))
			{
				if (const auto parsed = net::character_masteries::deserialize(sent))
				{
					pushed = parsed;
				}
			}
			const auto entry = std::ranges::find(owner.masteries, trained->id, &net::character_mastery_entry::mastery_id);
			check(set && entry != owner.masteries.end() && entry->mastery == net::mastery_max &&
			          entry->progress == raised_progress && pushed.has_value() && pushed->masteries == owner.masteries &&
			          !sim.set_mastery(owner, std::numeric_limits<std::uint8_t>::max(), 1, 0),
			      "masteries: set_mastery clamps to 100, re-sends the set complete to the owner, refuses an unknown id");
		}
		else
		{
			check(false, "masteries: the seeded roster carries magic_resistance (id 10)");
		}

		// HB-0490 MASTERY GAIN: the 7.8 curve, carry-over, the stop at 100, no-target, the bundled send, and id -1.
		constexpr int probe_top_cost = 10000;
		constexpr int last_step_from = 99;
		constexpr int mid_step_from = 49;
		constexpr std::uint32_t mid_step_cost = 1250; // ceil(10000 * 0.5^3)
		constexpr int double_trap_from = 9;           // 10000 * 10^3 / 100^3 is exactly 10; a double gave 11
		constexpr std::uint32_t double_trap_cost = 10;
		check(mastery_step_cost(double_trap_from, probe_top_cost) == double_trap_cost,
		      "mastery gain: step 9 costs exactly 10 (integer ceiling, no double round-up)");
		check(mastery_step_cost(0, probe_top_cost) == mastery_step_cost_floor &&
		          mastery_step_cost(last_step_from, probe_top_cost) == static_cast<std::uint32_t>(probe_top_cost) &&
		          mastery_step_cost(mid_step_from, probe_top_cost) == mid_step_cost,
		      "mastery gain: step 0 costs the floor 5, step 49 costs 1250, step 99 costs top_step_cost");
		constexpr std::uint32_t carry_units = 12; // 5 + 5 for two floor steps, 2 left over
		constexpr int carried_mastery = 2;
		constexpr std::uint32_t carried_progress = 2;
		const mastery_advance carried = advance_mastery(0, 0, carry_units, probe_top_cost);
		check(carried.mastery == carried_mastery && carried.progress == carried_progress,
		      "mastery gain: 12 units from 0 take two floor steps and carry 2 over");
		constexpr std::uint32_t near_top_progress = probe_top_cost - 1;
		const mastery_advance topped =
			advance_mastery(last_step_from, near_top_progress, mastery_units_success, probe_top_cost);
		const mastery_advance held_top = advance_mastery(net::mastery_max, 0, mastery_units_success, probe_top_cost);
		check(topped.mastery == net::mastery_max && topped.progress == 0 && held_top.mastery == net::mastery_max &&
		          held_top.progress == 0,
		      "mastery gain: the last step lands on 100 with progress dropped; at 100 nothing moves");
		constexpr int hand = hand_to_hand_mastery_id;
		static_cast<void>(sim.set_mastery(owner, hand, 0, 0));
		owner.masteries_unsent = false;
		owner_mark = owner.conn.queued_bytes().size();
		const bool zero_moved = sim.raise_mastery(owner, hand, 0);
		check(!zero_moved && !owner.masteries_unsent && owner.masteries_unsaved.empty(),
		      "mastery gain: 0 units (a swing at no target) moves and marks nothing");
		const bool raised_a = sim.raise_mastery(owner, hand, mastery_units_success);
		const bool raised_b = sim.raise_mastery(owner, hand, mastery_units_attempt);
		const bool raised_c = sim.raise_mastery(owner, hand, mastery_units_success);
		int before_flush = 0;
		for (const net::message& sent : self_test_queued_messages(owner, owner_mark))
		{
			before_flush += net::character_masteries::deserialize(sent).has_value() ? 1 : 0;
		}
		sim.flush_mastery_sends();
		int after_flush = 0;
		for (const net::message& sent : self_test_queued_messages(owner, owner_mark))
		{
			after_flush += net::character_masteries::deserialize(sent).has_value() ? 1 : 0;
		}
		const auto hand_entry = std::ranges::find(owner.masteries, static_cast<std::uint8_t>(hand),
		                                          &net::character_mastery_entry::mastery_id);
		check(raised_a && raised_b && raised_c && before_flush == 0 && after_flush == 1 &&
		          hand_entry != owner.masteries.end() && hand_entry->mastery == 1 && hand_entry->progress == 0 &&
		          owner.masteries_unsaved.contains(static_cast<std::uint8_t>(hand)),
		      "mastery gain: three gains send nothing until the flush, then exactly one 0x0205 (5 units: 0 -> 1)");
		// Two owners in one pass: each gets exactly one 0x0205, however many gains it held.
		watcher.masteries_unsent = false;
		owner_mark = owner.conn.queued_bytes().size();
		const std::size_t watcher_gain_mark = watcher.conn.queued_bytes().size();
		const bool pair_raised = sim.raise_mastery(owner, hand, mastery_units_success) &&
		                         sim.raise_mastery(owner, hand, mastery_units_attempt) &&
		                         sim.raise_mastery(watcher, hand, mastery_units_success) &&
		                         sim.raise_mastery(watcher, hand, mastery_units_attempt);
		sim.flush_mastery_sends();
		int owner_sends = 0;
		for (const net::message& sent : self_test_queued_messages(owner, owner_mark))
		{
			owner_sends += net::character_masteries::deserialize(sent).has_value() ? 1 : 0;
		}
		int watcher_sends = 0;
		for (const net::message& sent : self_test_queued_messages(watcher, watcher_gain_mark))
		{
			watcher_sends += net::character_masteries::deserialize(sent).has_value() ? 1 : 0;
		}
		check(pair_raised && owner_sends == 1 && watcher_sends == 1,
		      "mastery gain: two owners with gains in one pass get exactly one 0x0205 each");
		watcher.masteries_unsaved.clear();
		write_unit flushed = atomic_unit(unit_mastery_set);
		sim.take_mastery_progress(owner, flushed);
		check(flushed.ops.size() == 1 && owner.masteries_unsaved.empty(),
		      "mastery gain: the marked mastery persists as one row upsert and the mark clears");

		const auto not_applicable = static_cast<int>(net::mastery_not_applicable);
		const std::size_t held_count = owner.masteries.size();
		const bool raise_na = sim.raise_mastery(owner, not_applicable, mastery_units_success);
		const bool set_na = sim.set_mastery(owner, not_applicable, 1, 0);
		std::vector<net::character_mastery_entry> before_load = owner.masteries;
		sim.load_character_masteries(owner, {stored_mastery{net::mastery_not_applicable, 1, 0}});
		const bool load_dropped_na = owner.masteries.empty();
		owner.masteries = std::move(before_load);
		const bool roster_clean = std::ranges::none_of(sim.m_mastery_roster, [](const net::mastery_cache_row& row)
		                                               { return row.internal_name == "not_applicable"; });
		check(!raise_na && !set_na && owner.masteries.size() == held_count && owner.masteries_unsaved.empty() &&
		          load_dropped_na && roster_clean,
		      "mastery gain: id -1 (not_applicable) is never raised, set, loaded, stored or in the roster resource");
		return check.ok();
	}

	bool world_runtime::self_test_spell_grants(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 4;
		constexpr int staff_id = 990'643;     // outside every seeded item id
		constexpr int grant_row = 990'643;    // outside every seeded item_effects id
		constexpr std::uint64_t staff_guid = 990'643;
		constexpr std::uint32_t player_id = 4073;
		constexpr std::int64_t player_character = 40'713;
		constexpr double now = 150.0;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const spell_definition* spell = rig.loaded ? rig.spells.definition_of_name("magic_missile") : nullptr;
		check(rig.loaded && field.has_value() && spell != nullptr,
		      "spell grants: the catalogs load, a map has clear ground and Magic Missile exists");
		if (!rig.loaded || !field.has_value() || spell == nullptr)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		sim.m_now_seconds = now;
		sim.m_clients.reserve(1); // held by reference below

		effect_definition grant;
		grant.id = grant_row;
		grant.kind = static_cast<int>(game::item_effect::grants_spell_while_equipped);
		grant.trigger = static_cast<int>(game::effect_trigger::on_equip);
		grant.spell_id = spell->id;
		rig.items.self_test_define_effect(grant);
		item_definition staff;
		staff.id = staff_id;
		staff.item_name = "self_test_granting_staff";
		staff.is_equippable = true;
		staff.equip_position = static_cast<int>(game::equip_position::right_hand);
		staff.effect_ids.front() = grant_row;
		rig.items.self_test_define(staff);
		std::string fault;
		check(item_effects_resolve(rig.items, rig.spells, fault), "spell grants: the granting staff passes the boot check");

		client_session& player = sim.self_test_enter_player(player_id, player_character, field->identity,
		                                                    field->centre.x, field->centre.y);
		player.known_spells.clear();
		net::inventory_item held;
		held.guid = staff_guid;
		held.item_id = static_cast<decltype(held.item_id)>(staff_id);
		held.location = location_inventory;
		player.inventory.push_back(held);
		const auto staff_row = [&player]() -> net::inventory_item& { return *find_inventory_item(player, staff_guid); };
		const auto wear = [&]()
		{
			staff_row().location = location_equipped;
			player.grants_stale = true; // as handle_equip sets it
			sim.settle_spell_grants(now);
		};
		// The last spell_grants sent since `mark`, if any.
		const auto grants_sent = [&player](std::size_t mark)
		{
			std::optional<net::spell_grants> found;
			for (const net::message& sent : self_test_queued_messages(player, mark))
			{
				if (const std::optional<net::spell_grants> grants = net::spell_grants::deserialize(sent);
				    grants.has_value())
				{
					found = grants;
				}
			}
			return found;
		};
		const auto granted_once = [&](const std::optional<net::spell_grants>& grants)
		{
			return grants.has_value() && grants->spell_ids.size() == 1 && grants->spell_ids.front() == spell->id;
		};
		const auto revoked = [&](const std::optional<net::spell_grants>& grants)
		{
			return grants.has_value() && grants->spell_ids.empty() && player.granted_spells.empty() &&
			       !has_spell(player, spell->id);
		};

		// EQUIP grants; the learned book is untouched.
		std::size_t mark = player.conn.queued_bytes().size();
		wear();
		check(granted_once(grants_sent(mark)) && has_spell(player, spell->id) && !sim.knows_spell(player, spell->id) &&
		          player.known_spells.empty(),
		      "spell grants: wearing the staff grants its spell, sends it, and leaves the learned book alone");
		mark = player.conn.queued_bytes().size();
		player.grants_stale = true;
		sim.settle_spell_grants(now);
		check(!grants_sent(mark).has_value(), "spell grants: an unchanged set sends nothing");

		// Each way off revokes: take off, swap, break, drop.
		const std::array causes = {unequip_cause::requested, unequip_cause::displaced, unequip_cause::broken};
		for (const unequip_cause cause : causes)
		{
			wear();
			mark = player.conn.queued_bytes().size();
			unequip_item(player, staff_row(), cause);
			sim.settle_spell_grants(now);
			check(revoked(grants_sent(mark)),
			      std::format("spell grants: unequip cause {} revokes the spell", static_cast<int>(cause)));
		}
		wear();
		mark = player.conn.queued_bytes().size();
		erase_inventory_item(player, staff_guid, item_departure::dropped);
		sim.settle_spell_grants(now);
		check(revoked(grants_sent(mark)), "spell grants: the worn staff dropped revokes the spell");

		// ENTRY: a staff worn at login grants with the entry snapshot.
		held.location = location_equipped;
		player.inventory.push_back(held);
		player.granted_spells.clear();
		mark = player.conn.queued_bytes().size();
		sim.send_entry_snapshot(player);
		check(granted_once(grants_sent(mark)) && has_spell(player, spell->id) && !player.grants_stale,
		      "spell grants: the entry snapshot grants a staff already worn");

		// An ARMED cast of the granted spell ends with the staff, unpaid.
		player.cast_armed = true;
		player.cast_spell_id = spell->id;
		mark = player.conn.queued_bytes().size();
		unequip_item(player, staff_row(), unequip_cause::requested);
		sim.settle_spell_grants(now);
		check(revoked(grants_sent(mark)) && !player.cast_armed,
		      "spell grants: taking the staff off ends the armed cast of its spell");

		// LEARNED + granted: coming off never takes a learned spell.
		player.known_spells.push_back(spell->id);
		wear();
		player.cast_armed = true;
		player.cast_spell_id = spell->id;
		unequip_item(player, staff_row(), unequip_cause::requested);
		sim.settle_spell_grants(now);
		check(player.granted_spells.empty() && sim.knows_spell(player, spell->id) && has_spell(player, spell->id) &&
		          player.cast_armed,
		      "spell grants: a learned spell survives the granting staff coming off, its armed cast too");
		player.cast_armed = false;

		// The boot check: a grant needs on_equip.
		effect_definition misfired = grant;
		misfired.trigger = static_cast<int>(game::effect_trigger::on_cast);
		rig.items.self_test_define_effect(misfired);
		std::string misfired_fault;
		check(!item_effects_resolve(rig.items, rig.spells, misfired_fault) && !misfired_fault.empty(),
		      "spell grants: a grant on any trigger but on_equip fails the boot check");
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
		static_cast<void>(
			sim.self_test_enter_player(owner_id, owner_character, field->identity, centre.x - 1, centre.y));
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
		const std::size_t mark = watcher.conn.queued_bytes().size();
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

	bool world_runtime::self_test_summon_lifecycle(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 4;
		constexpr int slime_id = 1;
		constexpr std::uint32_t owner_id = 4061;
		constexpr std::int64_t owner_character = 40'611;
		constexpr std::uint32_t watcher_id = 4062;
		constexpr std::int64_t watcher_character = 40'612;
		constexpr std::int64_t other_map_id = 987'654;
		constexpr double now = 200.0;
		constexpr double just_before = 1.0;
		constexpr double half_second = 0.5;
		constexpr double tolerance = 1e-9;
		constexpr int authored_short_ms = 1000;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "summon lifecycle: the catalogs load and a map has clear ground");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const game::tile_coord centre = field->centre;
		const std::int64_t map_id = field->identity.id;
		sim.m_now_seconds = now;
		sim.m_npcs.reserve(4);
		sim.m_clients.reserve(2); // held by reference below
		client_session& owner =
			sim.self_test_enter_player(owner_id, owner_character, field->identity, centre.x - 1, centre.y);
		client_session& watcher =
			sim.self_test_enter_player(watcher_id, watcher_character, field->identity, centre.x + 1, centre.y);
		spell_outcome_def outcome;
		outcome.kind = static_cast<int>(game::outcome_kind::summon);
		outcome.creature_id = slime_id;
		outcome.duration_ms = authored_short_ms; // an authored duration does not shorten it: the setting is the lifetime

		// Whether a session was sent an appearance of `id` since `mark`.
		const auto appeared_for = [](client_session& session, std::size_t mark, std::uint32_t id)
		{
			for (const net::message& sent : self_test_queued_messages(session, mark))
			{
				const std::optional<net::entity_appeared> appeared = net::entity_appeared::deserialize(sent);
				if (appeared.has_value() && appeared->object_id == id)
				{
					return true;
				}
			}
			return false;
		};
		// Whether a session was told `id` died (the status message a kill's observers get) since `mark`.
		const auto laid_down_for = [](client_session& session, std::size_t mark, std::uint32_t id)
		{
			for (const net::message& sent : self_test_queued_messages(session, mark))
			{
				const std::optional<net::entity_status_changed> status = net::entity_status_changed::deserialize(sent);
				if (status.has_value() && status->object_id == id && status->dead == 1)
				{
					return true;
				}
			}
			return false;
		};
		// Whether `id` lies dead as a dismissed summon, with that reason.
		const auto dismissed_as = [&sim](std::uint32_t id, scripts::despawn_reason reason)
		{
			const npc* body = sim.find_npc(id);
			return body != nullptr && body->dead && body->dismissed_as == reason;
		};

		// 1. THE CONJURING TICK: the owner and a bystander are sent the appearance by summon_creature itself.
		const std::size_t owner_mark = owner.conn.queued_bytes().size();
		std::size_t watcher_mark = watcher.conn.queued_bytes().size();
		std::string note;
		const npc* first = sim.summon_creature(owner, outcome, map_id, now, note);
		const std::uint32_t first_id = first != nullptr ? first->entity.id() : 0;
		check(first != nullptr && appeared_for(owner, owner_mark, first_id) &&
		          appeared_for(watcher, watcher_mark, first_id),
		      "summon lifecycle: the conjuring tick sends the appearance to the owner and a nearby player");

		// 2. THE LIFETIME: summons.lifetime_minutes from the conjuring, not the spell's authored duration.
		const double lifetime = static_cast<double>(sim.m_summon_tuning.lifetime_minutes) * hb::shared::units::seconds_per_minute;
		check(first != nullptr && std::abs(first->expires_at_seconds - (now + lifetime)) < tolerance,
		      std::format("summon lifecycle: a summon lasts summons.lifetime_minutes ({}) whatever its spell authors",
		                  sim.m_summon_tuning.lifetime_minutes));
		sim.m_last_summon_abandon_seconds = 0.0;
		sim.reap_dead_creatures(now + lifetime - just_before);
		const bool kept = sim.find_npc(first_id) != nullptr && sim.live_summon_count(owner_character) == 1;
		watcher_mark = watcher.conn.queued_bytes().size();
		sim.reap_dead_creatures(now + lifetime);
		check(kept && dismissed_as(first_id, scripts::despawn_reason::summon_expired) &&
		          sim.live_summon_count(owner_character) == 0 && laid_down_for(watcher, watcher_mark, first_id),
		      "summon lifecycle: it stays until its lifetime, then dies where it stands: observers told, the owner's "
		      "count released");
		sim.reap_dead_creatures(now + lifetime + sim.m_combat.corpse_linger_seconds + just_before);
		check(sim.find_npc(first_id) == nullptr && !known_contains(watcher.known_ids, first_id),
		      "summon lifecycle: the expired summon's corpse is reaped after the linger");

		// 3. LEFT BEHIND: past twice the streaming radius, on another map; never at the radius, never offline.
		const npc* second = sim.summon_creature(owner, outcome, map_id, now, note);
		const std::uint32_t second_id = second != nullptr ? second->entity.id() : 0;
		check(second != nullptr, "summon lifecycle: a second summon is conjured once the first is gone");
		if (second == nullptr)
		{
			return check.ok();
		}
		const int radius = summon_abandon_radius_tiles;
		check(radius == summon_abandon_factor * aoi_radius_tiles,
		      "summon lifecycle: the abandonment radius is twice the streaming radius");
		const int summon_x = second->entity.tile_x();
		const int summon_y = second->entity.tile_y();
		owner.entity.set_tile(static_cast<std::int16_t>(summon_x + radius), static_cast<std::int16_t>(summon_y));
		const bool kept_at_radius = !summon_abandoned(*second, &owner);
		owner.entity.set_tile(static_cast<std::int16_t>(summon_x + radius + 1), static_cast<std::int16_t>(summon_y));
		const bool lost_past_radius = summon_abandoned(*second, &owner);
		owner.entered = false;
		const bool kept_offline = !summon_abandoned(*second, sim.find_session_by_character(owner_character));
		owner.entered = true;
		owner.map_id = other_map_id;
		owner.entity.set_tile(static_cast<std::int16_t>(summon_x), static_cast<std::int16_t>(summon_y));
		const bool lost_on_other_map = summon_abandoned(*second, &owner);
		owner.map_id = map_id;
		check(kept_at_radius && lost_past_radius && kept_offline && lost_on_other_map &&
		          !summon_abandoned(*second, nullptr),
		      "summon lifecycle: abandoned past 2x the radius or on another map; kept at the radius and with no "
		      "owner online");

		// 4. THE SWEEP: once a second, with the reason, the bystander told, the count released.
		owner.entity.set_tile(static_cast<std::int16_t>(summon_x + radius + 1), static_cast<std::int16_t>(summon_y));
		const std::optional<scripts::despawn_reason> why = sim.summon_dismissal(*second, now, true);
		check(why.has_value() && *why == scripts::despawn_reason::summon_abandoned &&
		          !sim.summon_dismissal(*second, now, false).has_value(),
		      "summon lifecycle: an abandoned summon is dismissed as summon_abandoned, only on a sweep tick");
		sim.m_last_summon_abandon_seconds = now;
		sim.reap_dead_creatures(now + half_second);
		const bool waited = sim.find_npc(second_id) != nullptr && !sim.find_npc(second_id)->dead;
		watcher_mark = watcher.conn.queued_bytes().size();
		sim.reap_dead_creatures(now + summon_abandon_check_interval_seconds);
		check(waited && dismissed_as(second_id, scripts::despawn_reason::summon_abandoned) &&
		          sim.live_summon_count(owner_character) == 0 && laid_down_for(watcher, watcher_mark, second_id),
		      "summon lifecycle: the abandonment sweep runs once a second; the summon dies where it stands, observers "
		      "told, count released");
		return check.ok();
	}

	bool world_runtime::self_test_summon_logout(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 4;
		constexpr int slime_id = 1;
		constexpr std::uint32_t owner_id = 4071;
		constexpr std::int64_t owner_character = 40'711;
		constexpr std::uint32_t watcher_id = 4072;
		constexpr std::int64_t watcher_character = 40'712;
		constexpr std::uint32_t wild_guid = creature_guid_base + 40'713;
		constexpr std::size_t summons_conjured = 2;
		constexpr double now = 300.0;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "summon logout: the catalogs load and a map has clear ground");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const game::tile_coord centre = field->centre;
		const std::int64_t map_id = field->identity.id;
		sim.m_now_seconds = now;
		sim.m_npcs.reserve(4);
		sim.m_clients.reserve(2); // held by reference below
		client_session& owner =
			sim.self_test_enter_player(owner_id, owner_character, field->identity, centre.x - 1, centre.y);
		client_session& watcher =
			sim.self_test_enter_player(watcher_id, watcher_character, field->identity, centre.x + 1, centre.y);
		spell_outcome_def outcome;
		outcome.kind = static_cast<int>(game::outcome_kind::summon);
		outcome.creature_id = slime_id;
		std::string note;
		std::vector<std::uint32_t> ids;
		for (std::size_t index = 0; index < summons_conjured; ++index)
		{
			const npc* conjured = sim.summon_creature(owner, outcome, map_id, now, note);
			if (conjured != nullptr)
			{
				ids.push_back(conjured->entity.id());
			}
		}
		sim.add_npc(self_test_creature(wild_guid, map_id, centre.x, centre.y - 1), now);
		check(ids.size() == summons_conjured && sim.live_summon_count(owner_character) == 2,
		      "summon logout: two summons are conjured for the owner");
		if (ids.size() != summons_conjured)
		{
			return check.ok();
		}

		// THE OWNER LEAVES: every summon of theirs dies where it stands; a wild creature is untouched.
		const std::uint64_t experience_before = owner.experience;
		const std::size_t ground_before = sim.m_ground_items.size();
		const std::size_t mark = watcher.conn.queued_bytes().size();
		sim.dismiss_summons_of(owner_character, scripts::despawn_reason::summon_owner_left, now);
		std::vector<std::uint32_t> laid_down;
		for (const net::message& sent : self_test_queued_messages(watcher, mark))
		{
			const std::optional<net::entity_status_changed> status = net::entity_status_changed::deserialize(sent);
			if (status.has_value() && status->dead == 1)
			{
				laid_down.push_back(status->object_id);
			}
		}
		const auto died = [&sim, &laid_down, now](std::uint32_t id)
		{
			const npc* body = sim.find_npc(id);
			return body != nullptr && body->dead && body->dead_since == now &&
			       body->entity.action() == static_cast<std::uint8_t>(game::creature_action::dying) &&
			       std::find(laid_down.begin(), laid_down.end(), id) != laid_down.end();
		};
		check(died(ids[0]) && died(ids[1]) && sim.find_npc(wild_guid) != nullptr && !sim.find_npc(wild_guid)->dead &&
		          laid_down.size() == summons_conjured,
		      "summon logout: each summon is laid down dead and every observer is told, as for a kill; a wild creature "
		      "is untouched");
		check(owner.experience == experience_before && sim.m_ground_items.size() == ground_before,
		      "summon logout: no experience and no drop");
		check(sim.live_summon_count(owner_character) == 0,
		      "summon logout: the owner's summon count is released");

		// THE REAPING: after the linger it is despawned, with the dismissal's reason.
		const npc* corpse = sim.find_npc(ids[0]);
		check(corpse != nullptr && corpse->dismissed_as == scripts::despawn_reason::summon_owner_left,
		      "summon logout: the corpse carries the summon_owner_left reason for its despawn");
		sim.reap_dead_creatures(now + sim.m_combat.corpse_linger_seconds + 1.0);
		check(sim.find_npc(ids[0]) == nullptr && sim.find_npc(ids[1]) == nullptr && sim.find_npc(wild_guid) != nullptr,
		      "summon logout: after the linger the dismissed summons are reaped and nothing else is");
		return check.ok();
	}

	bool world_runtime::self_test_citizenship(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;
		constexpr int field_half = 3;
		constexpr std::uint32_t player_id = 515;
		constexpr std::int64_t player_character = 5151;
		constexpr std::uint32_t officer_guid = creature_guid_base + 5151;
		constexpr std::uint64_t plenty = 100'000'000; // far past the 19 -> 20 bracket
		constexpr int far_tiles = game::npc_interaction_range_tiles + 1;
		const std::string_view aresden_hall = "cityhall_1";
		const std::string_view elvine_hall = "cityhall_2";

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const std::optional<std::int64_t> hall_one = maps.id_of(aresden_hall);
		const std::optional<std::int64_t> hall_two = maps.id_of(elvine_hall);
		const bool ready = rig.loaded && field.has_value() && hall_one.has_value() && hall_two.has_value();
		check(ready, "citizenship: the catalogs load, both city halls exist and a map has clear ground");
		if (!ready)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		check(sim.town_of_map(*hall_one) == game::faction::aresden &&
		          sim.town_of_map(*hall_two) == game::faction::elvine && !sim.town_of_map(field->identity.id).has_value(),
		      "citizenship: cityhall_1 leads to Aresden, cityhall_2 to Elvine, open ground to no town");

		const game::tile_coord centre = field->centre;
		sim.m_clients.reserve(1);
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, field->identity, centre.x, centre.y);
		player.entity.set_faction(game::faction::traveler);
		player.stats.level = game::traveler_level_cap;
		player.experience = 0;
		const std::uint64_t bracket = sim.m_levels.bracket(game::traveler_level_cap);
		static_cast<void>(sim.advance_experience(player, plenty));
		check(player.stats.level == game::traveler_level_cap && bracket > 0 && player.experience == bracket,
		      "citizenship: a traveler at the cap stays at 19 and banks the full bracket to level 20, overflow discarded");

		npc officer = self_test_creature(officer_guid, field->identity.id, centre.x + 1, centre.y);
		const auto notice_of = [&](const auto& call)
		{
			const std::size_t mark = player.conn.queued_bytes().size();
			call();
			std::uint16_t code = 0;
			for (const net::message& sent : self_test_queued_messages(player, mark))
			{
				if (const std::optional<net::action_notice> notice = net::action_notice::deserialize(sent))
				{
					code = notice->code;
				}
			}
			return code;
		};
		const auto code_of = [](net::notice_code code) { return static_cast<std::uint16_t>(code); };
		const std::uint16_t no_town = notice_of([&] { sim.handle_citizenship_request(player, officer); });
		player.map_id = *hall_one;
		officer.map_id = *hall_one;
		officer.entity.set_tile(static_cast<std::int16_t>(centre.x + far_tiles), static_cast<std::int16_t>(centre.y));
		const std::uint16_t too_far = notice_of([&] { sim.handle_citizenship_request(player, officer); });
		officer.entity.set_tile(static_cast<std::int16_t>(centre.x + 1), static_cast<std::int16_t>(centre.y));
		player.stats.level = game::traveler_level_cap - 1;
		const std::uint16_t too_low = notice_of([&] { sim.handle_citizenship_request(player, officer); });
		player.stats.level = game::traveler_level_cap;
		player.gm_mode = true; // no GM bypass: the same rules apply
		player.entity.set_engagement(game::engagement::combatant); // HB-0519: citizenship resets it to civilian
		const std::uint16_t granted = notice_of([&] { sim.handle_citizenship_request(player, officer); });
		player.gm_mode = false;
		const bool now_aresden = player.entity.get_faction() == game::faction::aresden;
		const bool leveled_at_once = player.stats.level == game::traveler_level_cap + 1;
		check(player.entity.get_engagement() == game::engagement::civilian && !player.engagement_changed_at.has_value(),
		      "citizenship: a new citizen is a civilian, with no switch time, so enlisting is open at once");
		const std::uint16_t again = notice_of([&] { sim.handle_citizenship_request(player, officer); });
		check(no_town == code_of(net::notice_code::no_hall_town) &&
		          too_far == code_of(net::notice_code::officer_out_of_range) &&
		          too_low == code_of(net::notice_code::below_level_cap) &&
		          granted == code_of(net::notice_code::citizenship_granted) && now_aresden &&
		          again == code_of(net::notice_code::not_traveler),
		      "citizenship: no town, too far and below the cap each refuse with their own notice; at the cap the "
		      "Aresden hall grants Aresden; a citizen asking again is refused as not a traveler");
		check(leveled_at_once, "citizenship: a full-bank traveler is level 20 right after the grant");
		return check.ok();
	}

	bool world_runtime::self_test_engagement_switch(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;
		constexpr int field_half = 3;
		constexpr std::uint32_t player_id = 519;
		constexpr std::int64_t player_character = 5191;
		constexpr std::uint32_t enemy_id = 520;
		constexpr std::int64_t enemy_character = 5201;
		constexpr std::uint32_t officer_guid = creature_guid_base + 5191;
		constexpr std::int64_t start_unix = 1'000'000;
		constexpr std::int64_t seconds_per_minute = 60;
		const std::string_view aresden_hall = "cityhall_1";
		const std::string_view elvine_hall = "cityhall_2";

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const std::optional<std::int64_t> hall_one = maps.id_of(aresden_hall);
		const std::optional<std::int64_t> hall_two = maps.id_of(elvine_hall);
		const bool ready = rig.loaded && field.has_value() && hall_one.has_value() && hall_two.has_value();
		check(ready, "engagement switch: the catalogs load, both city halls exist and a map has clear ground");
		if (!ready)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const game::tile_coord centre = field->centre;
		sim.m_clients.reserve(2);
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, field->identity, centre.x, centre.y);
		client_session& enemy =
			sim.self_test_enter_player(enemy_id, enemy_character, field->identity, centre.x, centre.y + 1);
		enemy.entity.set_faction(game::faction::elvine);
		enemy.entity.set_engagement(game::engagement::combatant);
		npc officer = self_test_creature(officer_guid, *hall_one, centre.x + 1, centre.y);
		player.map_id = *hall_one;
		player.entity.set_engagement(game::engagement::civilian);
		const std::int64_t cooldown = static_cast<std::int64_t>(sim.m_city_hall_tuning.switch_cooldown_minutes) *
		                              seconds_per_minute;

		const auto notice_of = [&](std::int64_t now_unix)
		{
			const std::size_t mark = player.conn.queued_bytes().size();
			sim.handle_engagement_request(player, officer, now_unix);
			std::uint16_t code = 0;
			for (const net::message& sent : self_test_queued_messages(player, mark))
			{
				if (const std::optional<net::action_notice> notice = net::action_notice::deserialize(sent))
				{
					code = notice->code;
				}
			}
			return code;
		};
		const auto code_of = [](net::notice_code code) { return static_cast<std::uint16_t>(code); };
		const auto may_attack = [&]()
		{
			return game::attack_permission_of(game::identity_of_player(player.entity),
			                                  game::identity_of_player(enemy.entity),
			                                  sim.m_combat.pvp) != game::attack_permission::forbidden;
		};

		// A traveler is refused.
		player.entity.set_faction(game::faction::traveler);
		const std::uint16_t traveler = notice_of(start_unix);
		// The wrong town: an Aresden citizen at the Elvine hall.
		player.entity.set_faction(game::faction::aresden);
		officer.map_id = *hall_two;
		player.map_id = *hall_two;
		const std::uint16_t wrong_town = notice_of(start_unix);
		officer.map_id = *hall_one;
		player.map_id = *hall_one;
		check(traveler == code_of(net::notice_code::not_hall_citizen) &&
		          wrong_town == code_of(net::notice_code::not_hall_citizen) &&
		          player.entity.get_engagement() == game::engagement::civilian && !player.engagement_changed_at.has_value(),
		      "engagement switch: a traveler and a citizen at another town's hall are refused as not_hall_citizen");

		// Civilian -> combatant at the own hall, never switched before: allowed, and the attack gate opens.
		const bool gate_closed = !may_attack();
		player.gm_mode = true; // no GM bypass, and no GM block either
		const std::uint16_t enlisted = notice_of(start_unix);
		player.gm_mode = false;
		check(gate_closed && enlisted == code_of(net::notice_code::enlisted_combatant) &&
		          player.entity.get_engagement() == game::engagement::combatant &&
		          player.engagement_changed_at == start_unix && may_attack(),
		      "engagement switch: a civilian enlists at their own hall, the switch time is kept, and the enemy-faction "
		      "attack gate opens");

		// The cooldown: one second short refuses, the full wait allows.
		const std::uint16_t too_soon = notice_of(start_unix + cooldown - 1);
		check(cooldown > 0 && too_soon == code_of(net::notice_code::switch_cooldown) &&
		          player.entity.get_engagement() == game::engagement::combatant,
		      "engagement switch: a second switch inside the cooldown is refused with switch_cooldown");

		// A criminal may not return to civilian.
		player.entity.set_criminal_count(1);
		const std::uint16_t criminal = notice_of(start_unix + cooldown);
		player.entity.set_criminal_count(0);
		check(criminal == code_of(net::notice_code::criminal_cannot_return) &&
		          player.entity.get_engagement() == game::engagement::combatant,
		      "engagement switch: a criminal combatant is refused with criminal_cannot_return");

		// Combatant -> civilian after the wait: allowed, and the gate closes again.
		const std::uint16_t returned = notice_of(start_unix + cooldown);
		check(returned == code_of(net::notice_code::returned_civilian) &&
		          player.entity.get_engagement() == game::engagement::civilian &&
		          player.engagement_changed_at == start_unix + cooldown && !may_attack(),
		      "engagement switch: after the cooldown a combatant returns to civilian and the attack gate closes");

		// Out of reach.
		officer.entity.set_tile(static_cast<std::int16_t>(centre.x + game::npc_interaction_range_tiles + 1),
		                        static_cast<std::int16_t>(centre.y));
		const std::uint16_t far = notice_of(start_unix + cooldown * 2);
		check(far == code_of(net::notice_code::officer_out_of_range),
		      "engagement switch: out of the officer's reach is refused with officer_out_of_range");
		return check.ok();
	}

	bool world_runtime::self_test_recall_scroll(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;
		constexpr int recall_spell_id = 56;
		constexpr int missing_spell_id = 59'999;
		constexpr int scroll_id = 9524;
		constexpr int dud_scroll_id = 9525;
		constexpr int recall_effect_id = 9524;
		constexpr int dud_effect_id = 9525;
		constexpr int field_half = 2;
		constexpr std::uint32_t player_id = 524;
		constexpr std::int64_t player_character = 5241;
		constexpr std::uint64_t scroll_guid = 52401;
		constexpr std::uint64_t dud_guid = 52402;
		constexpr std::uint32_t scrolls_held = 2;
		constexpr double late = 60.0; // past every beat of the cast

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const spell_definition* recall = rig.loaded ? rig.spells.definition_of(recall_spell_id) : nullptr;
		const bool ready = field.has_value() && recall != nullptr && recall->spell_name == "recall";
		check(ready, "recall scroll: the catalogs load, a clear field, and spell 56 is recall");
		if (!ready)
		{
			return check.ok();
		}
		// Its tooltip line is keyed by kind (effect.cast_on_self.description), both ways.
		check(game::item_effect_key(game::item_effect::cast_on_self) == "cast_on_self" &&
		          game::item_effect_of_key("cast_on_self") == game::item_effect::cast_on_self,
		      "recall scroll: cast_on_self has its localization key, and the key maps back to the kind");
		const auto define = [&rig](int item_id, int effect_id, int spell_id)
		{
			effect_definition effect;
			effect.id = effect_id;
			effect.effect_name = "self_test_cast_on_self";
			effect.kind = static_cast<int>(game::item_effect::cast_on_self);
			effect.trigger = static_cast<int>(game::effect_trigger::on_item_use);
			effect.spell_id = spell_id;
			rig.items.self_test_define_effect(effect);
			item_definition scroll;
			scroll.id = item_id;
			scroll.item_name = "self_test_scroll";
			scroll.item_type = static_cast<int>(game::item_type::consumable);
			scroll.item_sub_type = static_cast<int>(game::item_sub_type::scroll);
			scroll.material_type = static_cast<int>(game::material_type::paper);
			scroll.max_stack = static_cast<int>(scrolls_held);
			scroll.max_usage = 1;
			scroll.effect_ids.front() = effect_id;
			rig.items.self_test_define(scroll);
		};
		define(scroll_id, recall_effect_id, recall_spell_id);
		define(dud_scroll_id, dud_effect_id, missing_spell_id);

		world_runtime& sim = *rig.sim;
		const game::tile_coord centre = field->centre;
		sim.m_clients.reserve(1);
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, field->identity, centre.x, centre.y);
		const auto carry = [&player](std::uint64_t guid, int item_id)
		{
			net::inventory_item row;
			row.guid = guid;
			row.item_id = static_cast<std::uint32_t>(item_id);
			row.quantity = scrolls_held;
			row.location = location_inventory;
			player.inventory.push_back(row);
		};
		carry(scroll_guid, scroll_id);
		carry(dud_guid, dud_scroll_id);
		const auto held = [&](std::uint64_t guid) -> std::uint32_t
		{
			const auto found = sim.find_inventory_item(player, guid);
			return found != player.inventory.end() ? found->quantity : 0;
		};

		// A refused cast keeps the scroll: a spell the catalog cannot cast answers cast_failed.
		player.current_mp = 0;
		const std::size_t mark = player.conn.queued_bytes().size();
		sim.handle_use_item(player, net::use_item_request{.guid = dud_guid}, 0.0);
		bool failed = false;
		for (const net::message& message : self_test_queued_messages(player, mark))
		{
			const std::optional<net::action_notice> notice = net::action_notice::deserialize(message);
			failed = failed || (notice.has_value() &&
			                    notice->code == static_cast<std::uint16_t>(net::notice_code::cast_failed));
		}
		check(failed && held(dud_guid) == scrolls_held,
		      "recall scroll: a scroll whose spell cannot be cast answers cast_failed and is not spent");

		// The recall scroll: no mana, no wind-up, no learned spell - the reader leaves the field and one scroll goes.
		const std::int64_t from_map = player.map_id;
		const int from_x = player.entity.tile_x();
		const int from_y = player.entity.tile_y();
		sim.handle_use_item(player, net::use_item_request{.guid = scroll_guid}, 0.0);
		sim.advance_pending_casts(late);
		const bool moved = player.map_id != from_map || player.entity.tile_x() != from_x ||
		                   player.entity.tile_y() != from_y;
		check(moved && held(scroll_guid) == scrolls_held - 1 && player.current_mp == 0 && !player.cast_armed,
		      "recall scroll: reading it at 0 MP recalls the reader at once and spends one scroll");
		return check.ok();
	}

} // namespace hb::server

#endif // DEF_CLAUDE_TESTING
