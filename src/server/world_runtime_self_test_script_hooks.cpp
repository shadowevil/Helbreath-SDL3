#include "world_runtime.h"
#include "world_runtime_self_test_ids.h"

#include "scripts/probe_scripts.h"

#include "shared/game/item.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <initializer_list>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// HB-0395 wave 3, named by HB-0405: every hook fired at its own point, on probe scripts (scripts/probe_scripts.h) in a
// rig's own host - its inputs, a reference edit changing the outcome, each cancel field, end_chain changing nothing
// but the later scripts, the split ids, the fire order, and an inert subscriber leaving every outcome as it is with
// none. Debug builds only. Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	namespace
	{

		namespace sc = scripts;

		// The calls of one hook in a journal, in the order they were heard.
		std::vector<sc::probe_call> calls_of(const sc::probe_journal& journal, sc::hook_id hook)
		{
			std::vector<sc::probe_call> found;
			for (const sc::probe_call& call : journal.calls)
			{
				if (call.hook == hook)
				{
					found.push_back(call);
				}
			}
			return found;
		}

		// The last call of one hook, if any.
		std::optional<sc::probe_call> last_of(const sc::probe_journal& journal, sc::hook_id hook)
		{
			const std::vector<sc::probe_call> heard = calls_of(journal, hook);
			return heard.empty() ? std::optional<sc::probe_call>() : std::optional<sc::probe_call>(heard.back());
		}

		// Where a hook was first heard in a journal, or the journal's size.
		std::size_t first_index(const sc::probe_journal& journal, sc::hook_id hook)
		{
			const auto found = std::find_if(journal.calls.begin(), journal.calls.end(),
			                                [hook](const sc::probe_call& call) { return call.hook == hook; });
			return static_cast<std::size_t>(found - journal.calls.begin());
		}

		// A probe hearing `hooks`, recording into `journal`.
		sc::probe_config probe_on(sc::probe_journal& journal, sc::hook_mask hooks)
		{
			sc::probe_config made;
			made.hooks = hooks;
			made.journal = &journal;
			return made;
		}

		// The lowest-id spell with a damage outcome and a reach of at least one tile: what a creature is told to cast.
		const spell_definition* reaching_damage_spell(const spell_service& spells)
		{
			const spell_definition* found = nullptr;
			for (const auto& [id, spell] : spells.definitions())
			{
				const bool damages =
					std::any_of(spell.outcomes.begin(), spell.outcomes.end(), [](const spell_outcome_def& outcome)
				                { return outcome.kind == static_cast<int>(hb::shared::game::outcome_kind::damage); });
				const bool built = spell.behaviour != static_cast<int>(hb::shared::game::spell_behaviour::unimplemented);
				if (damages && built && spell.cast_range_tiles >= 1 && spell.mana_cost > 0 &&
				    (found == nullptr || id < found->id))
				{
					found = &spell;
				}
			}
			return found;
		}

		// A spell id the catalog does not hold.
		std::int32_t unknown_spell_id(const spell_service& spells)
		{
			int highest = 0;
			for (const auto& [id, spell] : spells.definitions())
			{
				highest = std::max(highest, id);
			}
			return highest + 1;
		}

		// The first level whose bracket holds every grant a test makes, so no level-up moves the experience it reads.
		int roomy_level(const level_table& levels)
		{
			constexpr std::uint64_t roomy_bracket = 1'000'000;
			int level = 1;
			while (level + 1 < levels.max_level() && levels.bracket(level) < roomy_bracket)
			{
				++level;
			}
			return level;
		}

	} // namespace

	bool world_runtime::self_test_script_hooks_creature_life(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 3;
		constexpr int slime_id = 1;
		constexpr std::uint32_t life_ucid = creature_ucid_base + 39'901;
		constexpr std::uint32_t pet_ucid = creature_ucid_base + 39'902;
		constexpr std::uint32_t corpse_ucid = creature_ucid_base + 39'903;
		constexpr std::uint32_t regen_ucid = creature_ucid_base + 39'904;
		constexpr std::uint32_t dismissed_ucid = creature_ucid_base + 39'905;
		constexpr std::int64_t summoner_character = 39'901;
		constexpr int spot_offset = 2;
		constexpr int regen_edit = 4;
		constexpr int mana_edit = 7;
		constexpr int nothing = 0;
		constexpr int pool = 100;
		constexpr int wounded_hp = 10;
		constexpr double regen_percent = 5.0;
		constexpr int regen_tick_ms = 1000;
		constexpr double mana_interval = 5.0;
		constexpr double past_due = 1.0;
		constexpr double now = 70.0;
		constexpr std::size_t one_creature = 1;

		sc::probe_journal journal;
		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const bool ready = rig.loaded && field.has_value() && rig.creatures.template_of(slime_id) != nullptr;
		check(ready, "hooks (creature life): the catalogs load, a map has clear ground and the slime exists");
		if (!ready)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const std::int64_t map_id = field->identity.id;
		const game::tile_coord centre = field->centre;
		sim.m_now_seconds = now;
		sim.m_npcs.reserve(4); // held by reference below
		// One entity probe on the slime, hearing `config`'s hooks; every live slime relinked onto it.
		const auto install = [&sim, &journal](sc::probe_config config)
		{
			config.creature_ids = {slime_id};
			config.flags.summon_use = true;
			sc::script_registry registry;
			registry.add(sc::make_probe(sc::entity_script_id::probe_first, "probe_life", std::move(config)));
			sim.m_scripts.self_test_replace_registry(std::move(registry));
			static_cast<void>(sim.m_scripts.relink_creatures(sim.m_npcs));
			journal.calls.clear();
		};
		const auto last = [&journal](sc::hook_id hook) { return last_of(journal, hook); };

		// creature_after_spawn: add_npc, with the spawn kind.
		install(probe_on(journal, sc::hook_bit(sc::hook_id::creature_after_spawn)));
		npc& life = sim.add_npc(self_test_creature(life_ucid, map_id, centre.x, centre.y), now, spawn_kind::respawn);
		const std::optional<sc::probe_call> spawned = last(sc::hook_id::creature_after_spawn);
		check(spawned.has_value() && spawned->subject == life_ucid &&
		          spawned->cause == static_cast<std::int64_t>(sc::spawn_cause::respawn),
		      "hooks (creature life): creature_after_spawn fires in add_npc with its spawn kind");

		// creature_after_wake: start_awake, with the cause its waker passed.
		install(probe_on(journal, sc::hook_bit(sc::hook_id::creature_after_wake)));
		if (life.awake)
		{
			sim.m_activity.put_to_sleep(life);
		}
		sim.wake_creature(life, now, sc::wake_cause::struck);
		const std::optional<sc::probe_call> woke = last(sc::hook_id::creature_after_wake);
		check(woke.has_value() && woke->subject == life_ucid &&
		          woke->cause == static_cast<std::int64_t>(sc::wake_cause::struck),
		      "hooks (creature life): creature_after_wake fires as it starts to simulate, with its cause");

		// creature_after_reload: a creatures reload, once per live scripted creature.
		install(probe_on(journal, sc::hook_bit(sc::hook_id::creature_after_reload)));
		sim.on_content_reloaded(content_group::creatures);
		check(calls_of(journal, sc::hook_id::creature_after_reload).size() == one_creature &&
		          last(sc::hook_id::creature_after_reload)->subject == life_ucid,
		      "hooks (creature life): creature_after_reload fires for the live creature after a creatures reload");

		// creature_on_regen, the HP heal line: the amount a script sets is what heals; 0 heals nothing; an end_chain
		// with no edit heals the base amount up to its max HP (end_chain changes nothing in the game).
		npc regen_row = self_test_creature(regen_ucid, map_id, centre.x + spot_offset, centre.y);
		regen_row.regen_percent = regen_percent;
		regen_row.regen_tick_ms = regen_tick_ms;
		npc& healing = sim.add_npc(std::move(regen_row), now);
		const auto heal_tick = [&]()
		{
			healing.current_hp = wounded_hp;
			healing.regen_ready_time = now - past_due;
			sim.step_creature_regen(healing, now);
			return healing.current_hp - wounded_hp;
		};
		sc::probe_config heal_edit = probe_on(journal, sc::hook_bit(sc::hook_id::creature_on_regen));
		heal_edit.amount_to = regen_edit;
		install(heal_edit);
		const int healed_by = heal_tick();
		const std::optional<sc::probe_call> healed = last(sc::hook_id::creature_on_regen);
		sc::probe_config heal_none = heal_edit;
		heal_none.amount_to = nothing;
		install(heal_none);
		const int healed_none = heal_tick();
		sc::probe_config heal_ended = probe_on(journal, sc::hook_bit(sc::hook_id::creature_on_regen));
		heal_ended.flow = sc::hook_flow::end_chain;
		install(heal_ended);
		const int healed_ended = heal_tick();
		const std::optional<sc::probe_call> ended = last(sc::hook_id::creature_on_regen);
		check(!sim.m_creature_tuning.regen_enabled ||
		          (healed.has_value() && healed->base > 0 &&
		           healed->cause == static_cast<std::int64_t>(sc::pool_kind::hp) && healed_by == regen_edit &&
		           healed_none == nothing && ended.has_value() &&
		           healed_ended == std::min<std::int64_t>(ended->base, healing.max_hp - wounded_hp)),
		      std::format("hooks (creature life): creature_on_regen (hp) heals what it leaves ({}), 0 heals nothing ({}), "
		                  "and an end_chain heals the base ({})",
		                  healed_by, healed_none, healed_ended));

		// creature_on_regen on its own mana timer: the amount set is what it gains; 0 gains nothing.
		const auto mana_tick = [&healing, &sim, now]()
		{
			healing.max_mp = pool;
			healing.current_mp = 0;
			healing.mana_regen_interval_seconds = mana_interval;
			healing.mana_regen_stepped_seconds = now;
			healing.next_mana_regen_seconds = now - past_due;
			sim.step_creature_mana_regen(healing, now);
			return healing.current_mp;
		};
		sc::probe_config mana_edit_config = probe_on(journal, sc::hook_bit(sc::hook_id::creature_on_regen));
		mana_edit_config.amount_to = mana_edit;
		install(mana_edit_config);
		const int gained = mana_tick();
		const std::optional<sc::probe_call> mana = last(sc::hook_id::creature_on_regen);
		sc::probe_config mana_none = mana_edit_config;
		mana_none.amount_to = nothing;
		install(mana_none);
		const int gained_none = mana_tick();
		check(mana.has_value() && mana->base > 0 && mana->cause == static_cast<std::int64_t>(sc::pool_kind::mp) &&
		          gained == mana_edit && gained_none == nothing,
		      std::format("hooks (creature life): creature_on_regen (mp) gains what it leaves ({}), 0 gains nothing ({})",
		                  gained, gained_none));

		// creature_before_despawn: remove_npc with its reason, before the instances go.
		install(probe_on(journal, sc::hook_bit(sc::hook_id::creature_before_despawn)));
		const std::size_t destroyed_before = journal.destroyed;
		sim.remove_npc(life_ucid, sc::despawn_reason::summon_expired);
		const std::optional<sc::probe_call> gone = last(sc::hook_id::creature_before_despawn);
		check(gone.has_value() && gone->subject == life_ucid &&
		          gone->cause == static_cast<std::int64_t>(sc::despawn_reason::summon_expired) &&
		          journal.destroyed == destroyed_before + 1,
		      "hooks (creature life): creature_before_despawn fires in remove_npc with its reason, then the instance "
		      "goes");

		// The reaping passes both reasons: a summon past its lifetime, and a corpse past its linger.
		npc pet = self_test_creature(pet_ucid, map_id, centre.x - spot_offset, centre.y);
		pet.summoner_character_id = summoner_character;
		pet.expires_at_seconds = now - past_due;
		sim.add_npc(std::move(pet), now);
		npc corpse_row = self_test_creature(corpse_ucid, map_id, centre.x, centre.y + spot_offset);
		corpse_row.random_spawn = true; // never persisted: the reaping writes no row
		npc& corpse = sim.add_npc(std::move(corpse_row), now);
		sim.kill_creature(corpse, now);
		journal.calls.clear();
		const double reaped_at = now + sim.m_combat.corpse_linger_seconds + past_due;
		sim.reap_dead_creatures(reaped_at); // the corpse goes; the expired summon is laid dead
		sim.reap_dead_creatures(reaped_at + sim.m_combat.corpse_linger_seconds + past_due); // and its corpse goes
		const std::vector<sc::probe_call> reaped = calls_of(journal, sc::hook_id::creature_before_despawn);
		const auto reason_of = [&reaped](std::uint64_t ucid)
		{
			const auto found = std::find_if(reaped.begin(), reaped.end(),
			                                [ucid](const sc::probe_call& call) { return call.subject == ucid; });
			return found != reaped.end() ? found->cause : sc::probe_absent;
		};
		check(reason_of(pet_ucid) == static_cast<std::int64_t>(sc::despawn_reason::summon_expired) &&
		          reason_of(corpse_ucid) == static_cast<std::int64_t>(sc::despawn_reason::corpse_reaped),
		      "hooks (creature life): the reaping despawns an expired summon and a lingering corpse with their reasons");

		// A dismissed summon dies without a kill: no creature_before_death (so no death spell), no creature_on_death;
		// its despawn names why. It holds the mana a death spell would need, and the probe names a spell to cast.
		const spell_definition* death_spell = reaching_damage_spell(rig.spells);
		sc::probe_config dismissal = probe_on(journal, sc::hook_bit(sc::hook_id::creature_before_death) |
		                                                   sc::hook_bit(sc::hook_id::creature_on_death) |
		                                                   sc::hook_bit(sc::hook_id::creature_before_despawn));
		dismissal.spell_to = death_spell != nullptr ? death_spell->id : 0;
		dismissal.rule_to = sc::spell_hits::everyone;
		install(dismissal);
		npc dismissed_row = self_test_creature(dismissed_ucid, map_id, centre.x + spot_offset, centre.y + spot_offset);
		dismissed_row.summoner_character_id = summoner_character;
		dismissed_row.max_mp = pool;
		dismissed_row.current_mp = pool;
		npc& dismissed = sim.add_npc(std::move(dismissed_row), now);
		const std::size_t casts_before = sim.m_pending_casts.size();
		sim.dismiss_summon(dismissed, sc::despawn_reason::summon_owner_left, now);
		sim.reap_dead_creatures(now + sim.m_combat.corpse_linger_seconds + past_due);
		const std::optional<sc::probe_call> left = last(sc::hook_id::creature_before_despawn);
		check(death_spell != nullptr && calls_of(journal, sc::hook_id::creature_before_death).empty() &&
		          calls_of(journal, sc::hook_id::creature_on_death).empty() &&
		          sim.m_pending_casts.size() == casts_before && left.has_value() && left->subject == dismissed_ucid &&
		          left->cause == static_cast<std::int64_t>(sc::despawn_reason::summon_owner_left),
		      "hooks (creature life): a dismissed summon fires no death hook and casts no death spell; its despawn "
		      "names summon_owner_left");
		return check.ok();
	}

	bool world_runtime::self_test_script_hooks_creature_decisions(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 6;
		constexpr int slime_id = 1;
		constexpr std::uint32_t hunter_ucid = creature_ucid_base + 39'911;
		constexpr std::uint32_t near_id = 3991;
		constexpr std::uint32_t far_id = 3992;
		constexpr std::int64_t near_character = 39'911;
		constexpr std::int64_t far_character = 39'912;
		constexpr std::uint32_t no_such_id = 3999;
		constexpr int sight = 4;
		constexpr int chase = 8;
		constexpr int near_gap = 1;
		constexpr int too_near = 0; // a stop_at_tiles under adjacent: clamped to 1
		constexpr int pool_hp = 1000;
		constexpr int blow_edit = 2;
		constexpr int swing_damage = 10;
		constexpr int ample_mana = 1000;
		constexpr int cost_edit = 1;
		constexpr double casts_landed_seconds = 5.0; // past every beat of a cast
		constexpr double never = 1.0e12;
		constexpr double now = 80.0;

		sc::probe_journal journal;
		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const game::map_data* map = field.has_value() ? maps.map_of(field->identity.id) : nullptr;
		const spell_definition* spell = rig.loaded ? reaching_damage_spell(rig.spells) : nullptr;
		const bool ready = rig.loaded && map != nullptr && rig.creatures.template_of(slime_id) != nullptr &&
		                   spell != nullptr && maps.damage_allowed(field->identity.id);
		check(ready, "hooks (creature decisions): the catalogs load, a map has clear ground, a damage spell reaches");
		if (!ready)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const game::tile_coord centre = field->centre;
		sim.m_now_seconds = now;
		sim.m_npcs.reserve(1);
		sim.m_clients.reserve(2); // held by reference below
		npc hunter_row = self_test_creature(hunter_ucid, field->identity.id, centre.x, centre.y);
		hunter_row.spawn_x = centre.x;
		hunter_row.spawn_y = centre.y;
		hunter_row.entity.set_faction(game::faction::enemy);
		hunter_row.next_attack_time = never;
		npc& hunter = sim.add_npc(std::move(hunter_row), now);
		hunter.is_aggressive = true;
		hunter.wander_radius = sight;
		hunter.aggro_radius = sight;
		hunter.leash_radius = chase;
		hunter.attack_radius = near_gap;
		hunter.damage_min = swing_damage; // every swing lands something the checks can read
		hunter.damage_max = swing_damage;
		client_session& near_player =
			sim.self_test_enter_player(near_id, near_character, field->identity, centre.x + near_gap, centre.y);
		client_session& far_player =
			sim.self_test_enter_player(far_id, far_character, field->identity, centre.x - near_gap, centre.y);
		near_player.max_hp = pool_hp;
		far_player.max_hp = pool_hp;
		const auto install = [&sim, &journal](sc::probe_config config)
		{
			config.creature_ids = {slime_id};
			sc::script_registry registry;
			registry.add(sc::make_probe(sc::entity_script_id::probe_first, "probe_decide", std::move(config)));
			sim.m_scripts.self_test_replace_registry(std::move(registry));
			static_cast<void>(sim.m_scripts.relink_creatures(sim.m_npcs));
			journal.calls.clear();
		};
		const auto choice = [&sim, &hunter, map, now]()
		{
			hunter.state = npc::ai_state::wander;
			hunter.target_id = 0;
			hunter.leash_pulled = false;
			hunter.path.clear();
			hunter.path_index = 0;
			sim.decide_npc(hunter, *map, now);
			return hunter.target_id;
		};
		const auto last = [&journal](sc::hook_id hook) { return last_of(journal, hook); };
		const auto mask = [](std::initializer_list<sc::hook_id> hooks)
		{
			sc::hook_mask bits = 0;
			for (const sc::hook_id hook : hooks)
			{
				bits |= sc::hook_bit(hook);
			}
			return bits;
		};

		// creature_before_engage: cancel takes no target this beat; untouched, the search takes the near player.
		sc::probe_config hold_off = probe_on(journal, sc::hook_bit(sc::hook_id::creature_before_engage));
		hold_off.cancel_to = true;
		install(hold_off);
		const std::uint32_t cancelled_choice = choice();
		install(probe_on(journal, sc::hook_bit(sc::hook_id::creature_before_engage)));
		const std::uint32_t searched = choice();
		check(cancelled_choice == 0 && searched == near_id && last(sc::hook_id::creature_before_engage).has_value(),
		      "hooks (creature decisions): creature_before_engage's cancel takes no target; untouched the search runs");

		// A chaser switched to another prey keeps its leash anchor, and creature_after_engage names both takings.
		const game::tile_coord contact = hunter.chase_contact;
		sc::probe_config retarget =
			probe_on(journal, mask({sc::hook_id::creature_before_engage, sc::hook_id::creature_after_engage}));
		retarget.retarget_to = far_id;
		install(retarget);
		sim.decide_npc(hunter, *map, now);
		const std::optional<sc::probe_call> picked = last(sc::hook_id::creature_before_engage);
		const std::optional<sc::probe_call> switched = last(sc::hook_id::creature_after_engage);
		check(hunter.target_id == far_id && hunter.state == npc::ai_state::chase && hunter.chase_contact == contact &&
		          picked.has_value() && picked->other == near_id && picked->seen == near_id && switched.has_value() &&
		          switched->other == far_id &&
		          switched->cause == static_cast<std::int64_t>(sc::engage_cause::picked_by_script),
		      std::format("hooks (creature decisions): a pick switches a chaser keeping its anchor, and "
		                  "creature_after_engage says a script picked it (now {})",
		                  hunter.target_id));
		install(probe_on(journal, sc::hook_bit(sc::hook_id::creature_after_engage)));
		static_cast<void>(choice());
		const std::optional<sc::probe_call> found = last(sc::hook_id::creature_after_engage);
		check(found.has_value() && found->other == near_id &&
		          found->cause == static_cast<std::int64_t>(sc::engage_cause::found_by_search),
		      "hooks (creature decisions): creature_after_engage fires as the search takes a target");
		sc::probe_config bad_pick = probe_on(journal, sc::hook_bit(sc::hook_id::creature_before_engage));
		bad_pick.retarget_to = no_such_id;
		install(bad_pick);
		check(choice() == near_id && sim.m_scripts.refused_answers(sc::hook_id::creature_before_engage) == 1,
		      "hooks (creature decisions): a pick that is no prey is refused, counted, and the search runs");

		// creature_after_disengage: the chase drop's reason and the target it let go.
		install(probe_on(journal, sc::hook_bit(sc::hook_id::creature_after_disengage)));
		static_cast<void>(choice());
		near_player.dead = true;
		sim.sync_tile(near_player);
		sim.decide_npc(hunter, *map, now);
		near_player.dead = false;
		sim.sync_tile(near_player);
		const std::optional<sc::probe_call> lost = last(sc::hook_id::creature_after_disengage);
		check(lost.has_value() && lost->other == near_id &&
		          lost->cause == static_cast<std::int64_t>(sc::disengage_reason::gone),
		      "hooks (creature decisions): creature_after_disengage fires at the chase drop with its reason and target");

		// creature_before_chase: told the target and the gap, stop_at_tiles starting at its reach; cancel keeps the
		// path it has; a stop under adjacent is clamped and counted.
		install(probe_on(journal, sc::hook_bit(sc::hook_id::creature_before_chase)));
		static_cast<void>(choice());
		const std::optional<sc::probe_call> chased = last(sc::hook_id::creature_before_chase);
		const game::tile_coord stale_step{centre.x, centre.y + near_gap};
		hunter.path = {stale_step};
		sim.decide_npc(hunter, *map, now);
		const bool held = hunter.path.empty();
		sc::probe_config no_plan = probe_on(journal, sc::hook_bit(sc::hook_id::creature_before_chase));
		no_plan.cancel_to = true;
		install(no_plan);
		hunter.path = {stale_step};
		sim.decide_npc(hunter, *map, now);
		const bool kept = hunter.path.size() == 1;
		sc::probe_config hugging = probe_on(journal, sc::hook_bit(sc::hook_id::creature_before_chase));
		hugging.stop_at_to = too_near;
		install(hugging);
		sim.decide_npc(hunter, *map, now);
		check(chased.has_value() && chased->other == near_id && chased->gap == near_gap && chased->reach == near_gap &&
		          held && kept && sim.m_scripts.refused_answers(sc::hook_id::creature_before_chase) == 1,
		      "hooks (creature decisions): creature_before_chase is told the gap and its reach, cancel keeps the path, "
		      "a stop under adjacent is clamped and counted");

		// The attack gate: both players adjacent, the hunter's own target the near one.
		hunter.next_step_time = 0.0;
		const auto gate = [&]()
		{
			near_player.current_hp = pool_hp;
			far_player.current_hp = pool_hp;
			take_target(hunter, near_id);
			sim.run_attack_gate(hunter, now);
			sim.flush_pending_swing(hunter.entity.id(), now); // HB-0637: the blow lands at its impact
		};

		// creature_before_attack: told the target, the gap and the attack it would use; cancel is no action.
		install(probe_on(journal, sc::hook_bit(sc::hook_id::creature_before_attack)));
		gate();
		const std::optional<sc::probe_call> planned = last(sc::hook_id::creature_before_attack);
		const bool swung = near_player.current_hp < pool_hp && far_player.current_hp == pool_hp;
		sc::probe_config called_off = probe_on(journal, sc::hook_bit(sc::hook_id::creature_before_attack));
		called_off.cancel_to = true;
		install(called_off);
		gate();
		check(swung && planned.has_value() && planned->other == near_id && planned->gap == near_gap &&
		          planned->reach == near_gap && !planned->critical && near_player.current_hp == pool_hp,
		      "hooks (creature decisions): creature_before_attack is told its target, the gap and its swing, and "
		      "cancel holds the swing back");

		// creature_on_attack (a swing): the damage set is what lands; creature_after_attack reports it.
		sc::probe_config blow =
			probe_on(journal, mask({sc::hook_id::creature_on_attack, sc::hook_id::creature_after_attack}));
		blow.amount_to = blow_edit;
		install(blow);
		gate();
		const std::optional<sc::probe_call> outgoing = last(sc::hook_id::creature_on_attack);
		const std::optional<sc::probe_call> landed = last(sc::hook_id::creature_after_attack);
		check(near_player.current_hp == pool_hp - blow_edit && outgoing.has_value() && outgoing->base > 0 &&
		          outgoing->other == near_id && outgoing->victim == static_cast<std::int64_t>(sc::victim_kind::player) &&
		          outgoing->cause == static_cast<std::int64_t>(sc::delivery_kind::melee) && landed.has_value() &&
		          landed->other == near_id && landed->landed == blow_edit && !landed->killed &&
		          first_index(journal, sc::hook_id::creature_on_attack) <
		              first_index(journal, sc::hook_id::creature_after_attack),
		      std::format("hooks (creature decisions): creature_on_attack's damage is the blow (took {}), and "
		                  "creature_after_attack reports it",
		                  pool_hp - near_player.current_hp));

		// A spell attack, charged what creature_on_cast leaves it, then creature_after_cast.
		sc::probe_config caster = probe_on(journal, mask({sc::hook_id::creature_before_attack,
		                                                  sc::hook_id::creature_on_cast,
		                                                  sc::hook_id::creature_after_cast}));
		caster.spell_to = spell->id;
		caster.amount_to = cost_edit;
		install(caster);
		hunter.max_mp = ample_mana;
		hunter.current_mp = ample_mana;
		const std::size_t casts_before = sim.m_pending_casts.size();
		gate();
		const std::optional<sc::probe_call> cost = last(sc::hook_id::creature_on_cast);
		const std::optional<sc::probe_call> cast_out = last(sc::hook_id::creature_after_cast);
		check(hunter.current_mp == ample_mana - cost_edit && cost.has_value() && cost->spell == spell->id &&
		          cost->base == spell->mana_cost && sim.m_pending_casts.size() == casts_before + 1 &&
		          near_player.current_hp == pool_hp && cast_out.has_value() && cast_out->spell == spell->id,
		      std::format("hooks (creature decisions): a spell attack is cast instead of a swing, charged the cost "
		                  "creature_on_cast left ({} of {}), and creature_after_cast fires",
		                  ample_mana - hunter.current_mp, spell->mana_cost));

		// Q4: creature_on_attack covers the creature's spell damage too, in the victim's funnel.
		sc::probe_config spell_blow =
			probe_on(journal, mask({sc::hook_id::creature_before_attack, sc::hook_id::creature_on_attack}));
		spell_blow.spell_to = spell->id;
		spell_blow.amount_to = blow_edit;
		install(spell_blow);
		hunter.current_mp = ample_mana;
		gate();
		sim.advance_pending_casts(now + casts_landed_seconds);
		std::size_t spell_hits_on_near = 0;
		for (const sc::probe_call& call : calls_of(journal, sc::hook_id::creature_on_attack))
		{
			const bool by_spell = call.cause == static_cast<std::int64_t>(sc::delivery_kind::spell);
			if (by_spell && call.other == near_id)
			{
				++spell_hits_on_near;
			}
		}
		check(spell_hits_on_near > 0 &&
		          near_player.current_hp == pool_hp - blow_edit * static_cast<int>(spell_hits_on_near),
		      std::format("hooks (creature decisions): creature_on_attack fires for the creature's spell damage ({} "
		                  "hit(s)) and its damage is what lands (took {})",
		                  spell_hits_on_near, pool_hp - near_player.current_hp));

		// creature_cast_refused: an unknown spell, and one it cannot pay; the first swing runs instead.
		sc::probe_config unknown =
			probe_on(journal, mask({sc::hook_id::creature_before_attack, sc::hook_id::creature_cast_refused}));
		unknown.spell_to = unknown_spell_id(rig.spells);
		install(unknown);
		gate();
		const std::optional<sc::probe_call> refused = last(sc::hook_id::creature_cast_refused);
		check(refused.has_value() && refused->cause == static_cast<std::int64_t>(sc::cast_refusal::unknown_spell) &&
		          near_player.current_hp < pool_hp &&
		          sim.m_scripts.refused_answers(sc::hook_id::creature_before_attack) == 1,
		      "hooks (creature decisions): an unknown spell fires creature_cast_refused and the first swing lands");
		sc::probe_config broke =
			probe_on(journal, mask({sc::hook_id::creature_before_attack, sc::hook_id::creature_cast_refused}));
		broke.spell_to = spell->id;
		install(broke);
		hunter.current_mp = 0;
		gate();
		const std::optional<sc::probe_call> unpaid = last(sc::hook_id::creature_cast_refused);
		check(unpaid.has_value() && unpaid->cause == static_cast<std::int64_t>(sc::cast_refusal::not_enough_mana) &&
		          unpaid->spell == spell->id,
		      "hooks (creature decisions): a spell it cannot pay is refused as not_enough_mana");
		return check.ok();
	}

	bool world_runtime::self_test_script_hooks_combat(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 3;
		constexpr int slime_id = 1;
		constexpr std::uint32_t victim_ucid = creature_ucid_base + 39'921;
		constexpr std::uint32_t second_ucid = creature_ucid_base + 39'922;
		constexpr std::uint32_t third_ucid = creature_ucid_base + 39'923;
		constexpr std::uint32_t fourth_ucid = creature_ucid_base + 39'924;
		constexpr std::uint32_t striker_ucid = creature_ucid_base + 39'925;
		constexpr std::size_t creature_count = 5; // one victim per kill, and a striker
		constexpr std::uint32_t player_id = 3993;
		constexpr std::int64_t player_character = 39'921;
		constexpr int pool_hp = 1000;
		constexpr int blow = 50;
		constexpr int incoming_edit = 3;
		constexpr int dealing_add = 5;
		constexpr int small_blow = 10;
		constexpr int taking_edit = 1;
		constexpr std::uint64_t credit_edit = 10;
		constexpr std::uint64_t no_credit = 0;
		constexpr int ample_mana = 1000;
		constexpr int far_spawn = 100; // a spawn this far: every striker stands outside its leash
		constexpr int no_leash = 0;
		constexpr int striker_gap = 2;
		constexpr double now = 90.0;

		sc::probe_journal journal;
		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const spell_definition* spell = rig.loaded ? reaching_damage_spell(rig.spells) : nullptr;
		const bool ready = rig.loaded && field.has_value() && rig.creatures.template_of(slime_id) != nullptr &&
		                   spell != nullptr && maps.damage_allowed(field->identity.id);
		check(ready, "hooks (combat): the catalogs load, a map has clear ground and a damage spell exists");
		if (!ready)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const game::tile_coord centre = field->centre;
		sim.m_now_seconds = now;
		sim.m_npcs.reserve(creature_count); // held by pointer below
		sim.m_clients.reserve(1);
		// A fresh victim on the centre tile (the last one's corpse holds none), hearing whatever is installed.
		npc* victim = nullptr;
		const auto fresh = [&sim, &victim, &field, centre, now](std::uint32_t ucid)
		{
			victim = &sim.add_npc(self_test_creature(ucid, field->identity.id, centre.x, centre.y), now);
			victim->entity.set_faction(game::faction::enemy);
		};
		fresh(victim_ucid);
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, field->identity, centre.x + 1, centre.y);
		player.max_hp = pool_hp;
		player.current_hp = pool_hp;
		player.stats.level = roomy_level(sim.m_levels);
		player.experience = 0;
		// An entity probe on the slime and a world probe, as a scene names them.
		const auto install = [&sim, &journal](std::optional<sc::probe_config> on_creature,
		                                      std::optional<sc::probe_config> on_world)
		{
			sc::script_registry registry;
			if (on_creature.has_value())
			{
				on_creature->creature_ids = {slime_id};
				registry.add(sc::make_probe(sc::entity_script_id::probe_first, "probe_creature", std::move(*on_creature)));
			}
			if (on_world.has_value())
			{
				registry.add(sc::make_probe(sc::world_script_id::probe_first, "probe_world", std::move(*on_world)));
			}
			sim.m_scripts.self_test_replace_registry(std::move(registry));
			static_cast<void>(sim.m_scripts.relink_creatures(sim.m_npcs));
			journal.calls.clear();
		};
		// A living victim back to full, untargeted; never a corpse brought back.
		const auto refresh = [&victim]()
		{
			victim->max_hp = pool_hp;
			victim->current_hp = pool_hp;
			victim->target_id = 0;
			victim->state = npc::ai_state::wander;
		};
		const auto strike = [&](int amount)
		{
			return sim.apply_health_delta(*victim, -amount, struck_by(player), nullptr, now, damage_delivery::melee);
		};
		const auto by_script = [&journal](const std::string& script)
		{
			return std::count_if(journal.calls.begin(), journal.calls.end(),
			                     [&script](const sc::probe_call& call) { return call.script == script; });
		};
		const sc::hook_mask both_hits =
			sc::hook_bit(sc::hook_id::creature_on_hit) | sc::hook_bit(sc::hook_id::player_on_hit);

		// creature_on_hit: the damage set is what lands, and what is shown.
		sc::probe_config cut = probe_on(journal, sc::hook_bit(sc::hook_id::creature_on_hit));
		cut.amount_to = incoming_edit;
		install(cut, std::nullopt);
		refresh();
		const health_outcome cut_blow = strike(blow);
		const std::vector<sc::probe_call> incoming = calls_of(journal, sc::hook_id::creature_on_hit);
		check(cut_blow.damage == incoming_edit && victim->current_hp == pool_hp - incoming_edit && incoming.size() == 1 &&
		          incoming.front().base == blow && incoming.front().other == player_id &&
		          incoming.front().subject == victim_ucid &&
		          incoming.front().cause == static_cast<std::int64_t>(sc::delivery_kind::melee),
		      "hooks (combat): creature_on_hit's damage is the damage landed and shown, with its inputs");

		// THE SPLIT IDS: creature_on_hit and player_on_hit are two hooks. A creature's script and a world script each
		// subscribing both hear only their own family's blow, and neither is faulted for subscribing both.
		install(probe_on(journal, both_hits), probe_on(journal, both_hits));
		refresh();
		static_cast<void>(strike(small_blow));
		const bool creature_heard_own = journal.calls.size() == 1 && journal.calls[0].script == "probe_creature" &&
		                                journal.calls[0].hook == sc::hook_id::creature_on_hit;
		journal.calls.clear();
		player.current_hp = pool_hp;
		static_cast<void>(
			sim.apply_health_delta(player, -small_blow, struck_by(*victim), nullptr, now, damage_delivery::melee));
		const bool world_heard_player = journal.calls.size() == 1 && journal.calls[0].script == "probe_world" &&
		                                journal.calls[0].hook == sc::hook_id::player_on_hit;
		const bool none_faulted = !sim.m_scripts.registry().find(sc::entity_script_id::probe_first)->faulted() &&
		                          !sim.m_scripts.registry().find(sc::world_script_id::probe_first)->faulted();
		check(creature_heard_own && world_heard_player && none_faulted,
		      "hooks (combat): creature_on_hit and player_on_hit no longer alias - each script hears its own family's "
		      "blow, and subscribing both is no fault");

		// player_on_attack before the victim's: the attacker's buff, then the victim sees it as its base.
		sc::probe_config buff = probe_on(journal, sc::hook_bit(sc::hook_id::player_on_attack));
		buff.amount_add = dealing_add;
		install(probe_on(journal, sc::hook_bit(sc::hook_id::creature_on_hit)), buff);
		refresh();
		const health_outcome buffed = strike(blow);
		const bool order = journal.calls.size() == 2 && journal.calls[0].hook == sc::hook_id::player_on_attack &&
		                   journal.calls[1].hook == sc::hook_id::creature_on_hit &&
		                   journal.calls[0].subject == player_id && journal.calls[0].other == victim_ucid &&
		                   journal.calls[1].base == blow + dealing_add;
		check(buffed.damage == blow + dealing_add && order,
		      "hooks (combat): player_on_attack buffs the blow, and the victim's creature_on_hit runs after it");

		// creature_after_hit, then creature_before_retaliate: retaliate as the script leaves it.
		const sc::hook_mask hit_then_turn =
			sc::hook_bit(sc::hook_id::creature_after_hit) | sc::hook_bit(sc::hook_id::creature_before_retaliate);
		sc::probe_config calm = probe_on(journal, hit_then_turn);
		calm.flag_to = false;
		install(calm, std::nullopt);
		refresh();
		victim->is_aggressive = true;
		static_cast<void>(strike(small_blow));
		const std::optional<sc::probe_call> hit = last_of(journal, sc::hook_id::creature_after_hit);
		const std::optional<sc::probe_call> turn = last_of(journal, sc::hook_id::creature_before_retaliate);
		check(victim->target_id == 0 && hit.has_value() && turn.has_value() && turn->flag && hit->other == player_id &&
		          hit->landed == small_blow && !hit->killed && turn->other == player_id &&
		          first_index(journal, sc::hook_id::creature_after_hit) <
		              first_index(journal, sc::hook_id::creature_before_retaliate) &&
		          hit->cause == static_cast<std::int64_t>(sc::delivery_kind::melee),
		      "hooks (combat): creature_after_hit reports the blow, then creature_before_retaliate's false holds it back");
		sc::probe_config provoked = probe_on(journal, hit_then_turn);
		provoked.flag_to = true;
		install(provoked, std::nullopt);
		refresh();
		victim->is_aggressive = false;
		victim->wander_radius = 0;
		static_cast<void>(strike(small_blow));
		check(victim->target_id == player_id,
		      "hooks (combat): creature_before_retaliate's true turns a creature that would not on its attacker");

		// creature_attack_dodged: a creature heading home evades a striker outside its spawn leash.
		npc striker_row = self_test_creature(striker_ucid, field->identity.id, centre.x - striker_gap, centre.y);
		striker_row.entity.set_faction(game::faction::enemy);
		npc& striker = sim.add_npc(std::move(striker_row), now);
		install(probe_on(journal, sc::hook_bit(sc::hook_id::creature_attack_dodged)), std::nullopt);
		refresh();
		const int victim_spawn_x = victim->spawn_x;
		const int victim_leash = victim->leash_radius;
		victim->leash_pulled = true;
		victim->spawn_x = centre.x + far_spawn;
		victim->leash_radius = no_leash;
		const health_outcome evaded =
			sim.apply_health_delta(*victim, -small_blow, struck_by(striker), nullptr, now, damage_delivery::melee);
		victim->leash_pulled = false;
		victim->spawn_x = victim_spawn_x;
		victim->leash_radius = victim_leash;
		victim->evade_logged_ids.clear();
		const std::optional<sc::probe_call> dodged = last_of(journal, sc::hook_id::creature_attack_dodged);
		check(evaded.damage == 0 && victim->current_hp == pool_hp && dodged.has_value() &&
		          dodged->subject == striker_ucid && dodged->other == victim_ucid,
		      "hooks (combat): creature_attack_dodged tells the striker its victim evaded");

		// THE KILL: creature_on_death on the creature's table (its experience as it leaves it), then player_after_kill
		// for the killer, after the grant. The creature's script, subscribing player_after_kill too, never hears it.
		sc::probe_config credited = probe_on(journal, sc::hook_bit(sc::hook_id::creature_on_death) |
		                                                  sc::hook_bit(sc::hook_id::player_after_kill));
		credited.amount_to = static_cast<std::int64_t>(credit_edit);
		install(credited, probe_on(journal, sc::hook_bit(sc::hook_id::player_after_kill)));
		refresh();
		const std::uint64_t experience_before = player.experience;
		const std::uint64_t award = sim.creature_experience_award(*victim, *rig.creatures.template_of(slime_id));
		static_cast<void>(strike(pool_hp));
		const std::vector<sc::probe_call> deaths_on = calls_of(journal, sc::hook_id::creature_on_death);
		const std::vector<sc::probe_call> kills = calls_of(journal, sc::hook_id::player_after_kill);
		check(victim->dead && deaths_on.size() == 1 && kills.size() == 1 && kills.front().script == "probe_world" &&
		          deaths_on.front().base == static_cast<std::int64_t>(award) &&
		          deaths_on.front().other == player_id && deaths_on.front().subject == victim_ucid &&
		          kills.front().subject == player_id && kills.front().other == victim_ucid &&
		          kills.front().kind == slime_id &&
		          first_index(journal, sc::hook_id::creature_on_death) <
		              first_index(journal, sc::hook_id::player_after_kill) &&
		          player.experience == experience_before + credit_edit,
		      std::format("hooks (combat): creature_on_death sets the kill's experience (gained {}), then the killer's "
		                  "player_after_kill; the creature's own script never hears a player hook",
		                  player.experience - experience_before));
		sc::probe_config none_credited = probe_on(journal, sc::hook_bit(sc::hook_id::creature_on_death));
		none_credited.amount_to = static_cast<std::int64_t>(no_credit);
		fresh(second_ucid);
		install(none_credited, probe_on(journal, sc::hook_bit(sc::hook_id::player_after_kill)));
		refresh();
		const std::uint64_t experience_held = player.experience;
		static_cast<void>(strike(pool_hp));
		check(player.experience == experience_held && calls_of(journal, sc::hook_id::player_after_kill).size() == 1,
		      "hooks (combat): creature_on_death at 0 grants nothing, and player_after_kill is still heard");

		// END_CHAIN changes nothing in the game: an end_chain on creature_on_death with no edit grants the whole award,
		// and the world's player_after_kill (another table) is still heard.
		sc::probe_config ended = probe_on(journal, sc::hook_bit(sc::hook_id::creature_on_death));
		ended.flow = sc::hook_flow::end_chain;
		fresh(third_ucid);
		install(ended, probe_on(journal, sc::hook_bit(sc::hook_id::player_after_kill)));
		refresh();
		const std::uint64_t experience_ended = player.experience;
		const std::uint64_t ended_award = sim.creature_experience_award(*victim, *rig.creatures.template_of(slime_id));
		static_cast<void>(strike(pool_hp));
		check(player.experience == experience_ended + ended_award &&
		          calls_of(journal, sc::hook_id::player_after_kill).size() == 1,
		      std::format("hooks (combat): an end_chain on creature_on_death leaves the award whole ({} of {}) and the "
		                  "killer's hook still runs",
		                  player.experience - experience_ended, ended_award));

		// creature_before_death: a death spell casts on its own tile, hitting everyone; after_hit on the killing blow
		// says killed, and before_retaliate is not asked.
		sc::probe_config blast = probe_on(journal, sc::hook_bit(sc::hook_id::creature_before_death) | hit_then_turn);
		blast.spell_to = spell->id;
		blast.rule_to = sc::spell_hits::everyone;
		fresh(fourth_ucid);
		install(blast, std::nullopt);
		refresh();
		victim->max_mp = ample_mana;
		victim->current_mp = ample_mana;
		const std::size_t casts_before = sim.m_pending_casts.size();
		static_cast<void>(strike(pool_hp));
		const std::optional<sc::probe_call> died = last_of(journal, sc::hook_id::creature_before_death);
		const std::optional<sc::probe_call> last_hit = last_of(journal, sc::hook_id::creature_after_hit);
		const bool blasted = sim.m_pending_casts.size() == casts_before + 1 &&
		                     sim.m_pending_casts.back().caster_id == fourth_ucid &&
		                     sim.m_pending_casts.back().target_rule == cast_target_rule::everyone;
		check(died.has_value() && died->other == player_id && blasted && victim->dead &&
		          victim->current_mp == ample_mana - spell->mana_cost && last_hit.has_value() && last_hit->killed &&
		          calls_of(journal, sc::hook_id::creature_before_retaliate).empty(),
		      "hooks (combat): creature_before_death's spell casts as everyone; the killing blow's after_hit says killed "
		      "and nothing asks it to retaliate");

		// player_on_hit on the player, then player_before_death before kill_player.
		sc::probe_config shield = probe_on(journal, sc::hook_bit(sc::hook_id::player_on_hit));
		shield.amount_to = taking_edit;
		install(std::nullopt, shield);
		player.current_hp = pool_hp;
		const health_outcome shielded =
			sim.apply_health_delta(player, -small_blow, struck_by(*victim), nullptr, now, damage_delivery::melee);
		const std::vector<sc::probe_call> taken = calls_of(journal, sc::hook_id::player_on_hit);
		check(shielded.damage == taking_edit && player.current_hp == pool_hp - taking_edit && taken.size() == 1 &&
		          taken.front().subject == player_id && taken.front().other == fourth_ucid &&
		          by_script("probe_world") == 1,
		      "hooks (combat): player_on_hit's damage is what the player loses");
		install(std::nullopt, probe_on(journal, sc::hook_bit(sc::hook_id::player_before_death)));
		static_cast<void>(
			sim.apply_health_delta(player, -pool_hp, struck_by(*victim), nullptr, now, damage_delivery::melee));
		const std::vector<sc::probe_call> deaths = calls_of(journal, sc::hook_id::player_before_death);
		check(player.dead && deaths.size() == 1 && deaths.front().subject == player_id &&
		          deaths.front().other == fourth_ucid,
		      "hooks (combat): player_before_death fires once before kill_player with its killer");
		return check.ok();
	}

	bool world_runtime::self_test_script_hooks_player(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 3;
		constexpr std::uint32_t player_id = 3994;
		constexpr std::int64_t player_character = 39'941;
		constexpr int armor_id = self_test_ids::script_hooks_armor_id;
		constexpr int potion_id = self_test_ids::script_hooks_potion_id;
		constexpr int heal_effect_id = self_test_ids::script_hooks_heal_effect_id;
		constexpr std::uint64_t armor_row_id = 399'401;
		constexpr std::uint64_t potion_row_id = 399'402;
		constexpr int heal_points = 5;
		constexpr int armor_durability = 10;
		constexpr int wear = 3;
		constexpr int wear_edit = 1;
		constexpr int potion_stack = 10;
		constexpr int pool = 1000;
		constexpr int wounded = 500;
		constexpr std::uint64_t small_grant = 2;
		constexpr std::int64_t world_add = 1;
		constexpr std::int64_t map_add = 10;
		constexpr std::int64_t item_add = 100;
		constexpr std::int64_t gold_paid = 100;
		constexpr std::int64_t gold_add = 50;
		constexpr int ample_stat = 1'000;
		constexpr int cost_edit = 0;
		constexpr int regen_edit = 3;
		constexpr double regen_wait = 1.0e5;
		constexpr double now = 100.0;

		sc::probe_journal journal;
		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const spell_definition* spell = nullptr;
		if (rig.loaded)
		{
			for (const auto& [id, candidate] : rig.spells.definitions())
			{
				const bool castable = candidate.behaviour != static_cast<int>(game::spell_behaviour::unimplemented) &&
				                      candidate.mana_cost > 0 && !candidate.required_item_id.has_value();
				if (castable && (spell == nullptr || id < spell->id))
				{
					spell = &candidate;
				}
			}
		}
		const bool ready = rig.loaded && field.has_value() && spell != nullptr &&
		                   rig.items.definition_of(rig.items.gold_item_id()) != nullptr;
		check(ready, "hooks (player): the catalogs load, a map has clear ground, a castable spell and gold exist");
		if (!ready)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const std::int64_t map_id = field->identity.id;
		const game::tile_coord centre = field->centre;
		sim.m_now_seconds = now;

		// The test's own items: a durable body armour and a potion, as the item fire points' test makes them.
		effect_definition heal;
		heal.id = heal_effect_id;
		heal.kind = static_cast<int>(game::item_effect::heal);
		heal.trigger = static_cast<int>(game::effect_trigger::on_item_use);
		heal.value_min = heal_points;
		heal.value_max = heal_points;
		rig.items.self_test_define_effect(heal);
		item_definition armor;
		armor.id = armor_id;
		armor.item_name = "self_test_hook_armor";
		armor.equip_position = static_cast<int>(game::equip_position::body);
		armor.item_type = static_cast<int>(game::item_type::armor);
		armor.is_equippable = true;
		armor.max_durability = armor_durability;
		rig.items.self_test_define(armor);
		item_definition potion;
		potion.id = potion_id;
		potion.item_name = "self_test_hook_potion";
		potion.item_type = static_cast<int>(game::item_type::consumable);
		potion.max_stack = potion_stack;
		potion.max_usage = 1;
		potion.effect_ids.front() = heal_effect_id;
		rig.items.self_test_define(potion);

		sim.m_clients.reserve(1);
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, field->identity, centre.x, centre.y);
		player.max_hp = pool;
		player.current_hp = pool;
		player.stats.level = roomy_level(sim.m_levels); // no level-up moves the experience or the pools read below
		player.experience = 0;
		player.item_scripts = &sim.m_scripts; // as world entry sets it
		const auto hold = [&player](std::uint64_t row_id, int item_id, std::uint32_t quantity, bool worn)
		{
			net::inventory_item item;
			item.id = row_id;
			item.item_id = static_cast<std::uint32_t>(item_id);
			item.quantity = quantity;
			item.location = worn ? location_equipped : location_inventory;
			item.max_durability = item_id == armor_id ? static_cast<std::uint16_t>(armor_durability) : 0;
			item.current_durability = item.max_durability;
			player.inventory.push_back(item);
		};
		// A world, a map and an item probe as a scene names them; every held item's instance built again.
		const auto install = [&](std::optional<sc::probe_config> on_world, std::optional<sc::probe_config> on_map,
		                         std::optional<sc::probe_config> on_item, int item_id)
		{
			sc::script_registry registry;
			if (on_world.has_value())
			{
				registry.add(sc::make_probe(sc::world_script_id::probe_first, "probe_world", std::move(*on_world)));
			}
			if (on_map.has_value())
			{
				on_map->map_ids = {map_id};
				registry.add(sc::make_probe(sc::map_script_id::probe_first, "probe_map", std::move(*on_map)));
			}
			if (on_item.has_value())
			{
				on_item->item_ids = {item_id};
				registry.add(sc::make_probe(sc::item_script_id::probe_first, "probe_item", std::move(*on_item)));
			}
			sim.m_scripts.self_test_replace_registry(std::move(registry));
			for (const net::inventory_item& item : player.inventory)
			{
				sim.m_scripts.build_item(script_key_of(item), static_cast<int>(item.item_id));
			}
			journal.calls.clear();
		};
		const auto with_add = [&journal](sc::hook_id hook, std::int64_t add)
		{
			sc::probe_config made = probe_on(journal, sc::hook_bit(hook));
			made.amount_add = add;
			return made;
		};

		// player_on_gain_experience through grant_experience: world, then map, then worn item, each edit carried.
		hold(armor_row_id, armor_id, 1, true);
		const sc::hook_id gaining = sc::hook_id::player_on_gain_experience;
		install(with_add(gaining, world_add), with_add(gaining, map_add), with_add(gaining, item_add), armor_id);
		const std::uint64_t before = player.experience;
		const int level_before = player.stats.level;
		sim.grant_experience(player, small_grant, experience_source::other);
		const std::vector<sc::probe_call> gains = calls_of(journal, gaining);
		check(gains.size() == 3 && gains[0].script == "probe_world" && gains[1].script == "probe_map" &&
		          gains[2].script == "probe_item" && gains[0].seen == small_grant &&
		          gains[2].seen == small_grant + world_add + map_add && gains[0].subject == player_id &&
		          gains[0].cause == static_cast<std::int64_t>(sc::experience_from::other) &&
		          player.experience == before + small_grant + world_add + map_add + item_add &&
		          player.stats.level == level_before,
		      std::format("hooks (player): player_on_gain_experience runs world, map, worn item and grants their sum "
		                  "(gained {} at level {})",
		                  player.experience - before, player.stats.level));
		// end_chain at the map skips only the worn item: the grant stands as the map left it.
		sc::probe_config halt = with_add(gaining, map_add);
		halt.flow = sc::hook_flow::end_chain;
		install(std::nullopt, halt, with_add(gaining, item_add), armor_id);
		const std::uint64_t held = player.experience;
		sim.grant_experience(player, small_grant, experience_source::other);
		check(player.experience == held + small_grant + map_add && calls_of(journal, gaining).size() == 1,
		      "hooks (player): an end_chain at the map skips the worn item and grants what the map left");
		// Cut to 0, nothing is granted.
		sc::probe_config nothing_granted = with_add(gaining, 0);
		nothing_granted.amount_to = 0;
		install(nothing_granted, std::nullopt, std::nullopt, 0);
		const std::uint64_t unchanged = player.experience;
		sim.grant_experience(player, small_grant, experience_source::other);
		check(player.experience == unchanged, "hooks (player): player_on_gain_experience cut to 0 grants nothing");

		// player_on_gain_gold through grant_gold: raised, and refused.
		install(with_add(sc::hook_id::player_on_gain_gold, gold_add), std::nullopt, std::nullopt, 0);
		write_unit gold_unit = atomic_unit(unit_shop_sell);
		const std::int64_t raised = sim.grant_gold(player, gold_paid, gold_source::sale, gold_unit);
		const std::vector<sc::probe_call> golds = calls_of(journal, sc::hook_id::player_on_gain_gold);
		check(raised == gold_paid + gold_add && golds.size() == 1 && golds.front().base == gold_paid &&
		          golds.front().cause == static_cast<std::int64_t>(sc::gold_from::sale),
		      "hooks (player): player_on_gain_gold's gold is what grant_gold grants");
		sc::probe_config no_gold = probe_on(journal, sc::hook_bit(sc::hook_id::player_on_gain_gold));
		no_gold.amount_to = 0;
		install(no_gold, std::nullopt, std::nullopt, 0);
		write_unit refused_unit = atomic_unit(unit_shop_sell);
		check(sim.grant_gold(player, gold_paid, gold_source::pickup, refused_unit) == 0,
		      "hooks (player): player_on_gain_gold cut to 0 refuses the gold");
		// A raise past what the purse holds is refused and counted: the asked amount stands.
		sc::probe_config greedy = probe_on(journal, sc::hook_bit(sc::hook_id::player_on_gain_gold));
		greedy.amount_to = static_cast<std::int64_t>(unlimited_stack_cap) + 1;
		install(greedy, std::nullopt, std::nullopt, 0);
		write_unit capped_unit = atomic_unit(unit_shop_sell);
		const std::int64_t capped = sim.grant_gold(player, gold_paid, gold_source::sale, capped_unit);
		check(capped == gold_paid && sim.m_scripts.refused_answers(sc::hook_id::player_on_gain_gold) == 1,
		      std::format("hooks (player): a gold raise past the purse is refused and counted (granted {})", capped));

		// player_on_cast at the arm: the cost it leaves is what the cast will charge.
		sc::probe_config free_cast = probe_on(journal, sc::hook_bit(sc::hook_id::player_on_cast));
		free_cast.amount_to = cost_edit;
		install(free_cast, std::nullopt, std::nullopt, 0);
		player.inventory.clear(); // free hands
		player.stats.intelligence = ample_stat;
		player.stats.level = ample_stat;
		player.stats.spirit = ample_stat;
		player.max_mp = pool;
		player.current_mp = pool;
		player.known_spells = {spell->id};
		net::spell_arm_request arm;
		arm.spell_id = static_cast<std::uint16_t>(spell->id);
		sim.handle_spell_arm(player, arm, now);
		const std::vector<sc::probe_call> costs = calls_of(journal, sc::hook_id::player_on_cast);
		check(player.cast_armed && player.cast_mana_cost == cost_edit && costs.size() == 1 &&
		          costs.front().spell == spell->id && costs.front().base == sim.cast_mana_cost(player, *spell),
		      "hooks (player): player_on_cast fires once at the arm and its cost is the one stored");
		sim.handle_spell_cancel(player, net::spell_cancel_request{}, now);

		// player_on_regen at the gain.
		sc::probe_config trickle = probe_on(journal, sc::hook_bit(sc::hook_id::player_on_regen));
		trickle.amount_to = regen_edit;
		install(trickle, std::nullopt, std::nullopt, 0);
		player.current_mp = 0;
		player.mp_regen = {};
		static_cast<void>(sim.regen_pool(player, game::stat_pool::mp, now)); // seeds the clock
		const bool gained = sim.regen_pool(player, game::stat_pool::mp, now + regen_wait);
		const std::vector<sc::probe_call> regens = calls_of(journal, sc::hook_id::player_on_regen);
		check(sim.m_combat.regen_mp.interval_ms <= 0 ||
		          (gained && player.current_mp == regen_edit && regens.size() == 1 &&
		           regens.front().cause == static_cast<std::int64_t>(sc::pool_kind::mp) && regens.front().base > 0),
		      std::format("hooks (player): player_on_regen's amount is the gain (mp {})", player.current_mp));

		// HB-0846: recovery gear lifts the base the hook is told - the tick's adjusted points, not the plain ones
		constexpr int recovery_gear_pct = 400;
		constexpr double no_variety = 0.0;
		const double variety_before = sim.m_combat.regen_mp.tick_variety_percent;
		sim.m_combat.regen_mp.tick_variety_percent = no_variety;
		sc::probe_config observe = probe_on(journal, sc::hook_bit(sc::hook_id::player_on_regen));
		install(observe, std::nullopt, std::nullopt, 0);
		const auto base_with = [&](int recovery_pct)
		{
			player.combat_profile.recovery_pct[recovery_mp_index] = recovery_pct;
			player.combat_profile_stale = false;
			player.max_mp = pool;
			player.current_mp = 0;
			player.mp_regen = {};
			static_cast<void>(sim.regen_pool(player, game::stat_pool::mp, now));
			static_cast<void>(sim.regen_pool(player, game::stat_pool::mp, now + regen_wait));
			const std::vector<sc::probe_call> heard = calls_of(journal, sc::hook_id::player_on_regen);
			return heard.empty() ? std::int64_t{-1} : heard.back().base;
		};
		const double average_share = sim.regen_average_share(sim.m_combat.regen_mp, sim.stat_ramp(player.stats.spirit));
		const std::int64_t plain_base = base_with(0);
		const std::int64_t geared_base = base_with(recovery_gear_pct);
		check(sim.m_combat.regen_mp.interval_ms <= 0 ||
		          (plain_base == static_cast<std::int64_t>(world_runtime::regen_tick_points(pool, average_share, 0.0)) &&
		           geared_base == static_cast<std::int64_t>(
		                              world_runtime::regen_tick_points(pool, average_share, recovery_gear_pct)) &&
		           geared_base > plain_base),
		      std::format("hooks (player): player_on_regen's base_amount is the gear-adjusted tick ({} plain, {} at +400%)",
		                  plain_base, geared_base));
		sim.m_combat.regen_mp.tick_variety_percent = variety_before;
		player.combat_profile_stale = true;

		// THE ITEM HOOKS, on the instance's own table.
		player.inventory.clear();
		hold(armor_row_id, armor_id, 1, false);
		hold(potion_row_id, potion_id, 1, false);
		// HB-0898: a probe names an item by its script key (a whole item's uiid, a stack's tagged row id)
		const auto key_of = [&sim, &player](std::uint64_t row_id)
		{
			const auto found = sim.find_inventory_item(player, row_id);
			return found != player.inventory.end() ? script_key_of(*found) : std::uint64_t{0};
		};
		// item_before_equip: cancel refuses the equip.
		sc::probe_config refuse = probe_on(journal, sc::hook_bit(sc::hook_id::item_before_equip));
		refuse.cancel_to = true;
		install(std::nullopt, std::nullopt, refuse, armor_id);
		sim.handle_equip(player, net::equip_request{.row_id = armor_row_id});
		const std::vector<sc::probe_call> equips = calls_of(journal, sc::hook_id::item_before_equip);
		check(sim.find_inventory_item(player, armor_row_id)->location == location_inventory && equips.size() == 1 &&
		          equips.front().subject == key_of(armor_row_id) && equips.front().kind == armor_id,
		      "hooks (items): item_before_equip fires on the item and its cancel refuses the equip");
		// An end_chain with no cancel refuses nothing: the equip goes.
		sc::probe_config ended = probe_on(journal, sc::hook_bit(sc::hook_id::item_before_equip));
		ended.flow = sc::hook_flow::end_chain;
		install(std::nullopt, std::nullopt, ended, armor_id);
		sim.handle_equip(player, net::equip_request{.row_id = armor_row_id});
		check(sim.find_inventory_item(player, armor_row_id)->location == location_equipped,
		      "hooks (items): an end_chain on item_before_equip changes nothing: the equip goes");
		sim.handle_unequip(player, net::unequip_request{.row_id = armor_row_id});
		// item_after_unequip through the funnel, with its reason.
		install(std::nullopt, std::nullopt, probe_on(journal, sc::hook_bit(sc::hook_id::item_after_unequip)), armor_id);
		sim.handle_equip(player, net::equip_request{.row_id = armor_row_id});
		sim.handle_unequip(player, net::unequip_request{.row_id = armor_row_id});
		const std::vector<sc::probe_call> offs = calls_of(journal, sc::hook_id::item_after_unequip);
		check(offs.size() == 1 && offs.front().cause == static_cast<std::int64_t>(sc::unequip_reason::taken_off),
		      "hooks (items): item_after_unequip fires through the one unequip funnel with its reason");
		// item_on_lose_durability: the wear set is what wears; 0 wears nothing.
		sc::probe_config light = probe_on(journal, sc::hook_bit(sc::hook_id::item_on_lose_durability));
		light.amount_to = wear_edit;
		install(std::nullopt, std::nullopt, light, armor_id);
		sim.handle_equip(player, net::equip_request{.row_id = armor_row_id});
		sim.wear_item(player, *sim.find_inventory_item(player, armor_row_id), wear);
		const std::vector<sc::probe_call> wears = calls_of(journal, sc::hook_id::item_on_lose_durability);
		check(sim.find_inventory_item(player, armor_row_id)->current_durability == armor_durability - wear_edit &&
		          wears.size() == 1 && wears.front().base == wear,
		      "hooks (items): item_on_lose_durability's wear is what wears");
		sc::probe_config tough = probe_on(journal, sc::hook_bit(sc::hook_id::item_on_lose_durability));
		tough.amount_to = 0;
		install(std::nullopt, std::nullopt, tough, armor_id);
		sim.wear_item(player, *sim.find_inventory_item(player, armor_row_id), wear);
		check(sim.find_inventory_item(player, armor_row_id)->current_durability == armor_durability - wear_edit,
		      "hooks (items): item_on_lose_durability at 0 wears nothing");
		// item_broken as it reaches 0, before it is taken off as broken.
		install(std::nullopt, std::nullopt,
		        probe_on(journal, sc::hook_bit(sc::hook_id::item_after_break) | sc::hook_bit(sc::hook_id::item_after_unequip)),
		        armor_id);
		sim.wear_item(player, *sim.find_inventory_item(player, armor_row_id), armor_durability);
		check(journal.calls.size() == 2 && journal.calls[0].hook == sc::hook_id::item_after_break &&
		          journal.calls[1].hook == sc::hook_id::item_after_unequip &&
		          journal.calls[1].cause == static_cast<std::int64_t>(sc::unequip_reason::broken),
		      "hooks (items): item_after_break fires as it reaches 0, then it is unequipped as broken");
		// item_before_use: use_up false keeps the potion; apply_effect false skips the heal but it is still spent.
		sc::probe_config keep = probe_on(journal, sc::hook_bit(sc::hook_id::item_before_use));
		keep.flag_to = false;
		keep.amount_to = 0; // no cooldown
		install(std::nullopt, std::nullopt, keep, potion_id);
		player.max_hp = pool;
		player.current_hp = wounded;
		sim.handle_use_item(player, net::use_item_request{.row_id = potion_row_id}, now);
		const std::vector<sc::probe_call> uses = calls_of(journal, sc::hook_id::item_before_use);
		const bool kept = sim.find_inventory_item(player, potion_row_id) != player.inventory.end();
		check(player.current_hp == wounded + heal_points && kept && uses.size() == 1 && uses.front().flag &&
		          uses.front().subject == key_of(potion_row_id) && uses.front().kind == potion_id,
		      std::format("hooks (items): item_before_use fires before the effect, and use_up false keeps the potion (hp {} "
		                  "from {}, kept {}, {} calls)",
		                  player.current_hp, wounded, kept, uses.size()));
		sc::probe_config skip = probe_on(journal, sc::hook_bit(sc::hook_id::item_before_use));
		skip.apply_effect_to = false;
		skip.amount_to = 0;
		install(std::nullopt, std::nullopt, skip, potion_id);
		player.current_hp = wounded;
		sim.handle_use_item(player, net::use_item_request{.row_id = potion_row_id}, now);
		check(kept && calls_of(journal, sc::hook_id::item_before_use).size() == 1 && player.current_hp == wounded &&
		          sim.find_inventory_item(player, potion_row_id) == player.inventory.end(),
		      "hooks (items): apply_effect false skips the effect, and the potion is spent as use_up stood");

		// THE MAP HOOKS: world, then the map's, with the player, the map and the reason.
		const sc::hook_mask map_hooks =
			sc::hook_bit(sc::hook_id::map_after_player_enter) | sc::hook_bit(sc::hook_id::map_after_player_leave);
		install(probe_on(journal, map_hooks), probe_on(journal, map_hooks), std::nullopt, 0);
		sim.on_map_entered(player, map_change_reason::warp);
		sim.on_map_left(player, map_change_reason::logout);
		const bool entered = journal.calls.size() == 4 && journal.calls[0].script == "probe_world" &&
		                     journal.calls[1].script == "probe_map" &&
		                     journal.calls[0].hook == sc::hook_id::map_after_player_enter &&
		                     journal.calls[0].other == map_id && journal.calls[0].subject == player_id &&
		                     journal.calls[0].cause == static_cast<std::int64_t>(sc::map_change_reason::warp);
		const bool left = journal.calls.size() == 4 && journal.calls[2].hook == sc::hook_id::map_after_player_leave &&
		                  journal.calls[3].script == "probe_map" &&
		                  journal.calls[2].cause == static_cast<std::int64_t>(sc::map_change_reason::logout);
		check(entered && left,
		      "hooks (maps): map_after_player_enter and map_after_player_leave run world then the map's, with the "
		      "reason");

		// THE GLOBAL HOOKS: boot done, shutdown, and the tick once a second.
		const sc::hook_mask world_hooks = sc::hook_bit(sc::hook_id::world_after_boot) |
		                                   sc::hook_bit(sc::hook_id::world_before_shutdown) |
		                                   sc::hook_bit(sc::hook_id::world_every_second);
		install(probe_on(journal, world_hooks), std::nullopt, std::nullopt, 0);
		sim.on_boot_done(now);
		sim.m_last_world_second_seconds = now;
		sim.step_world_second(now + world_second_interval_seconds);
		sim.step_world_second(now + world_second_interval_seconds); // not a second later: no tick
		sim.on_shutdown();
		check(calls_of(journal, sc::hook_id::world_after_boot).size() == 1 &&
		          calls_of(journal, sc::hook_id::world_every_second).size() == 1 &&
		          calls_of(journal, sc::hook_id::world_before_shutdown).size() == 1,
		      "hooks (world): world_after_boot, world_before_shutdown and world_every_second (once a second) fire");
		return check.ok();
	}

	bool world_runtime::self_test_script_hooks_inert_and_gaps(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 4;
		constexpr int slime_id = 1;
		constexpr std::uint32_t inert_ucid = creature_ucid_base + 39'951;
		constexpr std::uint32_t plain_ucid = creature_ucid_base + 39'952;
		constexpr std::uint32_t lined_ucid = creature_ucid_base + 39'953;
		constexpr std::uint32_t player_id = 3995;
		constexpr std::int64_t player_character = 39'951;
		constexpr std::uint64_t held_row_id = 399'501;
		constexpr int pool = 1000;
		constexpr int blow = 25;
		constexpr int swing_low = 5; // a spread, so the seeded roll decides the swing
		constexpr int swing_high = 15;
		constexpr std::uint64_t seed = 395;
		constexpr std::uint64_t experience_grant = 3;
		constexpr std::int64_t gold_grant = 40;
		constexpr int spot_offset = 2;
		constexpr double now = 110.0;
		constexpr double mana_interval = 5.0;
		const std::string_view subtitle = "probe line";

		sc::probe_journal journal;
		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const spell_definition* any_spell = nullptr;
		if (rig.loaded)
		{
			for (const auto& [id, spell] : rig.spells.definitions())
			{
				any_spell = any_spell == nullptr || id < any_spell->id ? &spell : any_spell;
			}
		}
		const bool ready = rig.loaded && field.has_value() && rig.creatures.template_of(slime_id) != nullptr &&
		                   any_spell != nullptr && !rig.items.definitions().empty() &&
		                   maps.damage_allowed(field->identity.id);
		check(ready, "hooks (inert and gaps): the catalogs load, a map has clear ground, slime, a spell and items exist");
		if (!ready)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const std::int64_t map_id = field->identity.id;
		const game::tile_coord centre = field->centre;
		sim.m_now_seconds = now;
		sim.m_npcs.reserve(3);
		sim.m_clients.reserve(1);
		int item_id = std::numeric_limits<int>::max();
		for (const auto& [id, definition] : rig.items.definitions())
		{
			item_id = std::min(item_id, id);
		}

		// 1. AN INERT SUBSCRIBER CHANGES NOTHING: a probe on every hook, editing nothing and continuing, against a
		// creature and a player with no script, on the same seeds.
		sc::probe_config inert = probe_on(journal, sc::every_hook);
		inert.creature_ids = {slime_id};
		inert.map_ids = {map_id};
		sc::script_registry registry;
		registry.add(sc::make_probe(sc::entity_script_id::probe_first, "probe_inert_creature", inert));
		registry.add(sc::make_probe(sc::world_script_id::probe_first, "probe_inert_world", inert));
		registry.add(sc::make_probe(sc::map_script_id::probe_first, "probe_inert_map", inert));
		sim.m_scripts.self_test_replace_registry(std::move(registry));
		npc& inert_creature =
			sim.add_npc(self_test_creature(inert_ucid, map_id, centre.x, centre.y), now, spawn_kind::respawn);
		npc plain_row = self_test_creature(plain_ucid, map_id, centre.x + spot_offset, centre.y);
		plain_row.creature_id = rig.creatures.template_of(slime_id)->id + 1; // no script names it
		npc& plain_creature = sim.add_npc(std::move(plain_row), now, spawn_kind::respawn);
		plain_creature.creature_id = slime_id; // the same template from here on, with no table
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, field->identity, centre.x + 1, centre.y);
		check(inert_creature.scripted && !plain_creature.scripted,
		      "hooks (inert): the inert creature runs the probe and its twin runs none");

		struct outcome_image
		{
			int creature_hp = 0;
			int creature_mp = 0;
			int dealt = 0;
			int player_hp = 0;
			std::uint64_t experience = 0;
			std::int64_t gold = 0;
			bool operator==(const outcome_image&) const = default;
		};
		const auto run = [&](npc& subject, bool scripted_world)
		{
			if (!scripted_world)
			{
				sim.m_scripts.self_test_replace_registry(sc::script_registry{});
			}
			outcome_image image;
			subject.max_hp = pool;
			subject.current_hp = pool;
			subject.max_mp = pool;
			subject.current_mp = 0;
			subject.dead = false;
			subject.target_id = 0;
			subject.entity.set_faction(game::faction::enemy);
			subject.damage_min = swing_low;
			subject.damage_max = swing_high;
			player.max_hp = pool;
			player.current_hp = pool;
			player.experience = 0;
			player.dead = false;
			sim.m_roll.seed(seed);
			sim.m_mana_roll.seed(seed);
			// A creature's blow on the player, the player's blow on it, its mana regen, a grant of each kind.
			sim.creature_attack(subject, player, now);
			image.dealt = sim.apply_health_delta(subject, -blow, struck_by(player), nullptr, now, damage_delivery::melee)
			                  .damage;
			subject.mana_regen_interval_seconds = mana_interval;
			subject.mana_regen_stepped_seconds = now;
			subject.next_mana_regen_seconds = now;
			sim.step_creature_mana_regen(subject, now);
			sim.grant_experience(player, experience_grant, experience_source::other);
			write_unit unit = atomic_unit(unit_shop_sell);
			image.gold = sim.grant_gold(player, gold_grant, gold_source::sale, unit);
			image.creature_hp = subject.current_hp;
			image.creature_mp = subject.current_mp;
			image.player_hp = player.current_hp;
			image.experience = player.experience;
			return image;
		};
		journal.calls.clear();
		const outcome_image heard = run(inert_creature, true);
		const std::size_t inert_calls = journal.calls.size();
		const outcome_image unheard = run(plain_creature, false);
		check(inert_calls > 0 && heard == unheard,
		      std::format("hooks (inert): with every hook heard and nothing edited the outcome is the unscripted one "
		                  "({} calls; hp {} / {}, mp {} / {}, player hp {} / {}, xp {} / {}, gold {} / {})",
		                  inert_calls, heard.creature_hp, unheard.creature_hp, heard.creature_mp, unheard.creature_mp,
		                  heard.player_hp, unheard.player_hp, heard.experience, unheard.experience, heard.gold,
		                  unheard.gold));

		// 2. A RELINK THAT DROPS A SCRIPT CLEARS ITS SUBTITLE LINE.
		sc::probe_config lined = probe_on(journal, sc::hook_bit(sc::hook_id::creature_after_spawn));
		lined.creature_ids = {slime_id};
		lined.subtitle_key = std::string(subtitle);
		sc::script_registry titled;
		titled.add(sc::make_probe(sc::entity_script_id::probe_first, "probe_lined", std::move(lined)));
		sim.m_scripts.self_test_replace_registry(std::move(titled));
		const npc& line_carrier =
			sim.add_npc(self_test_creature(lined_ucid, map_id, centre.x, centre.y + spot_offset), now);
		const bool line_set =
			sim.m_script_text.line_of(line_carrier.entity.id(), net::subtitle_slot::entity).subtitle_id != 0;
		sim.m_scripts.registry().find(sc::entity_script_id::probe_first)->record_fault("dropped by the self-test");
		static_cast<void>(sim.m_scripts.relink_creatures(sim.m_npcs));
		const bool line_cleared =
			sim.m_script_text.line_of(line_carrier.entity.id(), net::subtitle_slot::entity).subtitle_id == 0;
		check(line_set && line_cleared && !line_carrier.scripted,
		      "hooks (gaps): a relink that drops a creature's script clears that script's subtitle line");

		// 3. AN ITEMS RELOAD RELINKS ITEM SCRIPTS: a held item gains its table, and loses it with its script.
		sc::probe_config item_probe = probe_on(journal, sc::hook_bit(sc::hook_id::item_before_use));
		item_probe.item_ids = {item_id};
		sc::script_registry items_registry;
		items_registry.add(sc::make_probe(sc::item_script_id::probe_first, "probe_held", std::move(item_probe)));
		sim.m_scripts.self_test_replace_registry(std::move(items_registry));
		player.item_scripts = &sim.m_scripts;
		net::inventory_item held;
		held.id = held_row_id;
		held.item_id = static_cast<std::uint32_t>(item_id);
		held.quantity = 1;
		player.inventory = {held};
		const std::uint64_t held_key = script_key_of(held);
		const bool none_before = sim.m_scripts.item_table(held_key) == nullptr;
		sim.on_content_reloaded(content_group::items);
		const bool built = sim.m_scripts.item_table(held_key) != nullptr;
		sim.m_scripts.registry().find(sc::item_script_id::probe_first)->record_fault("dropped by the self-test");
		sim.on_content_reloaded(content_group::items);
		check(none_before && built && sim.m_scripts.item_table(held_key) == nullptr,
		      "hooks (gaps): an items reload builds a held item's script instance, and tears down a dropped one");

		// 4. A SPELL A SCRIPT NAMES IS CHECKED AT BOOT: a wrong name or a missing id faults that script alone.
		sc::script_registry spells_registry;
		sc::probe_config named_right = probe_on(journal, sc::hook_bit(sc::hook_id::creature_after_spawn));
		named_right.references = {sc::spell_ref{.id = any_spell->id, .internal_name = any_spell->spell_name}};
		spells_registry.add(sc::make_probe(sc::world_script_id::probe_first, "probe_spell_right", named_right));
		sc::probe_config misnamed = probe_on(journal, sc::hook_bit(sc::hook_id::creature_after_spawn));
		misnamed.references = {sc::spell_ref{.id = any_spell->id, .internal_name = "not_this_spell"}};
		spells_registry.add(sc::make_probe(sc::world_script_id::probe_second, "probe_spell_misnamed", misnamed));
		sc::probe_config missing = probe_on(journal, sc::hook_bit(sc::hook_id::creature_after_spawn));
		missing.creature_ids = {slime_id};
		missing.references = {sc::spell_ref{.id = unknown_spell_id(rig.spells), .internal_name = "gone"}};
		spells_registry.add(sc::make_probe(sc::entity_script_id::probe_first, "probe_spell_missing", missing));
		sim.m_scripts.self_test_replace_registry(std::move(spells_registry));
		const sc::script_registry& linked = sim.m_scripts.registry();
		check(!linked.find(sc::world_script_id::probe_first)->faulted() &&
		          linked.find(sc::world_script_id::probe_second)->faulted() &&
		          linked.find(sc::entity_script_id::probe_first)->faulted(),
		      "hooks (gaps): a spell a script names is checked at link - a wrong name or a missing id faults it");
		return check.ok();
	}

} // namespace hb::server

#endif // DEF_CLAUDE_TESTING
