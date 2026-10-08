#include "world_runtime.h"

#include "scripts/probe_scripts.h"

#include "shared/game/item.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// HB-0395 wave 3: every catalogue hook fired at its own point, on probe scripts (scripts/probe_scripts.h) in a rig's
// own host - its inputs, a reference edit changing the outcome, stop where the catalogue allows it, the fire order,
// and an inert subscriber leaving every outcome as it is with none. Debug builds only. Members declared in
// world_runtime.h.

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
		constexpr std::uint32_t life_guid = creature_guid_base + 39'901;
		constexpr std::uint32_t pet_guid = creature_guid_base + 39'902;
		constexpr std::uint32_t corpse_guid = creature_guid_base + 39'903;
		constexpr std::uint32_t regen_guid = creature_guid_base + 39'904;
		constexpr std::int64_t summoner_character = 39'901;
		constexpr int spot_offset = 2;
		constexpr int regen_edit = 4;
		constexpr int mana_edit = 7;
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
		const auto last = [&journal](sc::hook_id hook)
		{
			const std::vector<sc::probe_call> heard = calls_of(journal, hook);
			return heard.empty() ? std::optional<sc::probe_call>() : std::optional<sc::probe_call>(heard.back());
		};

		// creature_spawned: add_npc, with the spawn kind.
		install(probe_on(journal, sc::hook_bit(sc::hook_id::creature_spawned)));
		npc& life = sim.add_npc(self_test_creature(life_guid, map_id, centre.x, centre.y), now, spawn_kind::respawn);
		const std::optional<sc::probe_call> spawned = last(sc::hook_id::creature_spawned);
		check(spawned.has_value() && spawned->subject == life_guid &&
		          spawned->cause == static_cast<std::int64_t>(sc::spawn_cause::respawn),
		      "hooks (creature life): creature_spawned fires in add_npc with its spawn kind");

		// creature_woke: start_awake, with the cause its waker passed.
		install(probe_on(journal, sc::hook_bit(sc::hook_id::creature_woke)));
		if (life.awake)
		{
			sim.m_activity.put_to_sleep(life);
		}
		sim.wake_creature(life, now, sc::wake_cause::struck);
		const std::optional<sc::probe_call> woke = last(sc::hook_id::creature_woke);
		check(woke.has_value() && woke->subject == life_guid &&
		          woke->cause == static_cast<std::int64_t>(sc::wake_cause::struck),
		      "hooks (creature life): creature_woke fires as it starts to simulate, with its cause");

		// creature_template_reloaded: a creatures reload, once per live scripted creature.
		install(probe_on(journal, sc::hook_bit(sc::hook_id::creature_template_reloaded)));
		sim.on_content_reloaded(content_group::creatures);
		check(calls_of(journal, sc::hook_id::creature_template_reloaded).size() == one_creature &&
		          last(sc::hook_id::creature_template_reloaded)->subject == life_guid,
		      "hooks (creature life): creature_template_reloaded fires for the live creature after a creatures reload");

		// creature_hp_regen at the heal line: the amount a script sets is what heals; a stop heals nothing.
		npc regen_row = self_test_creature(regen_guid, map_id, centre.x + spot_offset, centre.y);
		regen_row.regen_percent = regen_percent;
		regen_row.regen_tick_ms = regen_tick_ms;
		npc& healing = sim.add_npc(std::move(regen_row), now);
		sc::probe_config heal_edit = probe_on(journal, sc::hook_bit(sc::hook_id::creature_hp_regen));
		heal_edit.amount_to = regen_edit;
		install(heal_edit);
		healing.current_hp = wounded_hp;
		healing.regen_ready_time = now - past_due;
		sim.step_creature_regen(healing, now);
		const std::optional<sc::probe_call> healed = last(sc::hook_id::creature_hp_regen);
		check(!sim.m_creature_tuning.regen_enabled ||
		          (healed.has_value() && healed->base > 0 && healing.current_hp == wounded_hp + regen_edit),
		      std::format("hooks (creature life): creature_hp_regen's amount is what heals (hp {} from {})",
		                  healing.current_hp, wounded_hp));
		sc::probe_config heal_stop = probe_on(journal, sc::hook_bit(sc::hook_id::creature_hp_regen));
		heal_stop.flow = sc::hook_flow::stop;
		install(heal_stop);
		healing.current_hp = wounded_hp;
		healing.regen_ready_time = now - past_due;
		sim.step_creature_regen(healing, now);
		check(!sim.m_creature_tuning.regen_enabled || healing.current_hp == wounded_hp,
		      "hooks (creature life): a stop on creature_hp_regen heals nothing that tick");

		// creature_mana_regen on its own timer: the amount set is what it gains; a stop gains nothing.
		const auto due_mana = [&healing, now]()
		{
			healing.max_mp = pool;
			healing.current_mp = 0;
			healing.mana_regen_interval_seconds = mana_interval;
			healing.mana_regen_stepped_seconds = now;
			healing.next_mana_regen_seconds = now - past_due;
		};
		sc::probe_config mana_edit_config = probe_on(journal, sc::hook_bit(sc::hook_id::creature_mana_regen));
		mana_edit_config.amount_to = mana_edit;
		install(mana_edit_config);
		due_mana();
		sim.step_creature_mana_regen(healing, now);
		const std::optional<sc::probe_call> mana = last(sc::hook_id::creature_mana_regen);
		check(mana.has_value() && mana->base > 0 && healing.current_mp == mana_edit,
		      std::format("hooks (creature life): creature_mana_regen's amount is what it gains (mp {})",
		                  healing.current_mp));
		sc::probe_config mana_stop = probe_on(journal, sc::hook_bit(sc::hook_id::creature_mana_regen));
		mana_stop.flow = sc::hook_flow::stop;
		install(mana_stop);
		due_mana();
		sim.step_creature_mana_regen(healing, now);
		check(healing.current_mp == 0, "hooks (creature life): a stop on creature_mana_regen gains nothing");

		// creature_despawned: remove_npc with its reason, before the instances go.
		install(probe_on(journal, sc::hook_bit(sc::hook_id::creature_despawned)));
		const std::size_t destroyed_before = journal.destroyed;
		sim.remove_npc(life_guid, sc::despawn_reason::summon_expired);
		const std::optional<sc::probe_call> gone = last(sc::hook_id::creature_despawned);
		check(gone.has_value() && gone->subject == life_guid &&
		          gone->cause == static_cast<std::int64_t>(sc::despawn_reason::summon_expired) &&
		          journal.destroyed == destroyed_before + 1,
		      "hooks (creature life): creature_despawned fires in remove_npc with its reason, then the instance goes");

		// The reaping passes both reasons: a summon past its lifetime, and a corpse past its linger.
		npc pet = self_test_creature(pet_guid, map_id, centre.x - spot_offset, centre.y);
		pet.summoner_character_id = summoner_character;
		pet.expires_at_seconds = now - past_due;
		sim.add_npc(std::move(pet), now);
		npc corpse_row = self_test_creature(corpse_guid, map_id, centre.x, centre.y + spot_offset);
		corpse_row.random_spawn = true; // never persisted: the reaping writes no row
		npc& corpse = sim.add_npc(std::move(corpse_row), now);
		sim.kill_creature(corpse, now);
		journal.calls.clear();
		sim.reap_dead_creatures(now + sim.m_combat.corpse_linger_seconds + past_due);
		const std::vector<sc::probe_call> reaped = calls_of(journal, sc::hook_id::creature_despawned);
		const auto reason_of = [&reaped](std::uint64_t guid)
		{
			const auto found = std::find_if(reaped.begin(), reaped.end(),
			                                [guid](const sc::probe_call& call) { return call.subject == guid; });
			return found != reaped.end() ? found->cause : sc::probe_absent;
		};
		check(reason_of(pet_guid) == static_cast<std::int64_t>(sc::despawn_reason::summon_expired) &&
		          reason_of(corpse_guid) == static_cast<std::int64_t>(sc::despawn_reason::corpse_reaped),
		      "hooks (creature life): the reaping despawns an expired summon and a lingering corpse with their reasons");
		return check.ok();
	}

	bool world_runtime::self_test_script_hooks_creature_decisions(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 6;
		constexpr int slime_id = 1;
		constexpr std::uint32_t hunter_guid = creature_guid_base + 39'911;
		constexpr std::uint32_t near_id = 3991;
		constexpr std::uint32_t far_id = 3992;
		constexpr std::int64_t near_character = 39'911;
		constexpr std::int64_t far_character = 39'912;
		constexpr std::uint32_t no_such_id = 3999;
		constexpr int sight = 4;
		constexpr int chase = 8;
		constexpr int near_gap = 1;
		constexpr int pool_hp = 1000;
		constexpr int blow_edit = 2;
		constexpr int swing_damage = 10;
		constexpr int ample_mana = 1000;
		constexpr int cost_edit = 1;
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
		npc hunter_row = self_test_creature(hunter_guid, field->identity.id, centre.x, centre.y);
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
		const auto last = [&journal](sc::hook_id hook)
		{
			const std::vector<sc::probe_call> heard = calls_of(journal, hook);
			return heard.empty() ? std::optional<sc::probe_call>() : std::optional<sc::probe_call>(heard.back());
		};

		// creature_decide: a stop skips the acquisition.
		sc::probe_config decide_stop = probe_on(journal, sc::hook_bit(sc::hook_id::creature_decide));
		decide_stop.flow = sc::hook_flow::stop;
		install(decide_stop);
		const std::uint32_t stopped_choice = choice();
		check(stopped_choice == 0 && last(sc::hook_id::creature_decide).has_value(),
		      "hooks (creature decisions): creature_decide fires each decision and a stop skips the acquisition");
		install(probe_on(journal, sc::hook_bit(sc::hook_id::creature_decide)));
		check(choice() == near_id, "hooks (creature decisions): creature_decide proceeding leaves the acquisition as it was");

		// creature_choose_target: a chaser switched to another prey keeps its leash anchor; a stop skips the search;
		// a pick that is no prey is refused and counted.
		install(probe_on(journal, sc::hook_bit(sc::hook_id::creature_choose_target)));
		const std::uint32_t searched = choice(); // the nearest-first search takes the near player
		const game::tile_coord contact = hunter.chase_contact;
		sc::probe_config retarget = probe_on(journal, sc::hook_bit(sc::hook_id::creature_choose_target));
		retarget.retarget_to = far_id;
		install(retarget);
		sim.decide_npc(hunter, *map, now);
		const std::optional<sc::probe_call> picked = last(sc::hook_id::creature_choose_target);
		check(searched == near_id && hunter.target_id == far_id && hunter.state == npc::ai_state::chase &&
		          hunter.chase_contact == contact && picked.has_value() && picked->other == near_id &&
		          picked->seen == near_id,
		      std::format("hooks (creature decisions): creature_choose_target switches a chaser to its pick, keeping the "
		                  "anchor (searched {}, now {}, current seen {})",
		                  searched, hunter.target_id, picked.has_value() ? picked->other : sc::probe_absent));
		sc::probe_config pick_stop = probe_on(journal, sc::hook_bit(sc::hook_id::creature_choose_target));
		pick_stop.flow = sc::hook_flow::stop;
		install(pick_stop);
		check(choice() == 0, "hooks (creature decisions): a stop on creature_choose_target skips the nearest-first search");
		sc::probe_config bad_pick = probe_on(journal, sc::hook_bit(sc::hook_id::creature_choose_target));
		bad_pick.retarget_to = no_such_id;
		install(bad_pick);
		check(choice() == near_id &&
		          sim.m_scripts.refusals(sc::hook_id::creature_choose_target) == 1,
		      "hooks (creature decisions): a pick that is no prey is refused, counted, and the search runs");

		// creature_target_lost: the chase drop's reason and the target it lost.
		install(probe_on(journal, sc::hook_bit(sc::hook_id::creature_target_lost)));
		static_cast<void>(choice());
		near_player.dead = true;
		sim.sync_tile(near_player);
		sim.decide_npc(hunter, *map, now);
		near_player.dead = false;
		sim.sync_tile(near_player);
		const std::optional<sc::probe_call> lost = last(sc::hook_id::creature_target_lost);
		check(lost.has_value() && lost->other == near_id &&
		          lost->cause == static_cast<std::int64_t>(sc::target_lost_reason::target_lost),
		      "hooks (creature decisions): creature_target_lost fires at the chase drop with its reason and lost target");

		// The attack gate: both players adjacent, the hunter's own target the near one.
		hunter.next_step_time = 0.0;
		const auto gate = [&]()
		{
			near_player.current_hp = pool_hp;
			far_player.current_hp = pool_hp;
			take_target(hunter, near_id);
			sim.run_attack_gate(hunter, now);
		};

		// creature_choose_action: a swing at the script's target.
		sc::probe_config other_mark = probe_on(journal, sc::hook_bit(sc::hook_id::creature_choose_action));
		other_mark.retarget_to = far_id;
		install(other_mark);
		gate();
		const std::optional<sc::probe_call> action = last(sc::hook_id::creature_choose_action);
		check(far_player.current_hp < pool_hp && near_player.current_hp == pool_hp && action.has_value() &&
		          action->seen == near_id,
		      "hooks (creature decisions): creature_choose_action's target is the one struck");

		// creature_damage_outgoing: the damage set is what lands; a stop is no blow.
		sc::probe_config blow = probe_on(journal, sc::hook_bit(sc::hook_id::creature_damage_outgoing));
		blow.amount_to = blow_edit;
		install(blow);
		gate();
		const std::optional<sc::probe_call> outgoing = last(sc::hook_id::creature_damage_outgoing);
		check(near_player.current_hp == pool_hp - blow_edit && outgoing.has_value() && outgoing->base > 0 &&
		          outgoing->other == near_id && outgoing->victim == static_cast<std::int64_t>(sc::victim_kind::player),
		      std::format("hooks (creature decisions): creature_damage_outgoing's damage is the blow (took {})",
		                  pool_hp - near_player.current_hp));
		sc::probe_config no_blow = probe_on(journal, sc::hook_bit(sc::hook_id::creature_damage_outgoing));
		no_blow.flow = sc::hook_flow::stop;
		install(no_blow);
		gate();
		check(near_player.current_hp == pool_hp, "hooks (creature decisions): a stop on creature_damage_outgoing lands no blow");

		// A cast the script chose, charged what creature_spell_cost leaves it.
		sc::probe_config caster = probe_on(journal, sc::hook_bit(sc::hook_id::creature_choose_action) |
		                                                sc::hook_bit(sc::hook_id::creature_spell_cost));
		caster.spell_to = spell->id;
		caster.amount_to = cost_edit;
		install(caster);
		hunter.max_mp = ample_mana;
		hunter.current_mp = ample_mana;
		const std::size_t casts_before = sim.m_pending_casts.size();
		gate();
		const std::optional<sc::probe_call> cost = last(sc::hook_id::creature_spell_cost);
		check(hunter.current_mp == ample_mana - cost_edit && cost.has_value() && cost->spell == spell->id &&
		          cost->base == spell->mana_cost && sim.m_pending_casts.size() == casts_before + 1 &&
		          near_player.current_hp == pool_hp,
		      std::format("hooks (creature decisions): a chosen spell is cast instead of a swing, charged the cost "
		                  "creature_spell_cost left ({} of {})",
		                  ample_mana - hunter.current_mp, spell->mana_cost));

		// creature_cast_refused: an unknown spell, and one it cannot pay; the default swing runs instead.
		sc::probe_config unknown = probe_on(journal, sc::hook_bit(sc::hook_id::creature_choose_action) |
		                                                 sc::hook_bit(sc::hook_id::creature_cast_refused));
		unknown.spell_to = unknown_spell_id(rig.spells);
		install(unknown);
		gate();
		const std::optional<sc::probe_call> refused = last(sc::hook_id::creature_cast_refused);
		check(refused.has_value() && refused->cause == static_cast<std::int64_t>(sc::cast_refusal::unknown_spell) &&
		          near_player.current_hp < pool_hp &&
		          sim.m_scripts.refusals(sc::hook_id::creature_choose_action) == 1,
		      "hooks (creature decisions): an unknown spell fires creature_cast_refused and the default swing lands");
		sc::probe_config broke = probe_on(journal, sc::hook_bit(sc::hook_id::creature_choose_action) |
		                                               sc::hook_bit(sc::hook_id::creature_cast_refused));
		broke.spell_to = spell->id;
		install(broke);
		hunter.current_mp = 0;
		gate();
		const std::optional<sc::probe_call> unpaid = last(sc::hook_id::creature_cast_refused);
		check(unpaid.has_value() && unpaid->cause == static_cast<std::int64_t>(sc::cast_refusal::unaffordable) &&
		          unpaid->spell == spell->id,
		      "hooks (creature decisions): a spell it cannot pay is refused as unaffordable");
		return check.ok();
	}

	bool world_runtime::self_test_script_hooks_combat(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 3;
		constexpr int slime_id = 1;
		constexpr std::uint32_t victim_guid = creature_guid_base + 39'921;
		constexpr std::uint32_t second_guid = creature_guid_base + 39'922;
		constexpr std::uint32_t third_guid = creature_guid_base + 39'923;
		constexpr std::size_t victim_count = 3; // one creature per kill
		constexpr std::uint32_t player_id = 3993;
		constexpr std::int64_t player_character = 39'921;
		constexpr int pool_hp = 1000;
		constexpr int blow = 50;
		constexpr int incoming_edit = 3;
		constexpr int dealing_add = 5;
		constexpr int small_blow = 10;
		constexpr int taking_edit = 1;
		constexpr std::uint64_t credit_edit = 10;
		constexpr std::int64_t credit_add = 1;
		constexpr int ample_mana = 1000;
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
		sim.m_npcs.reserve(victim_count); // held by pointer below
		sim.m_clients.reserve(1);
		// A fresh victim on the centre tile (the last one's corpse holds none), hearing whatever is installed.
		npc* victim = nullptr;
		const auto fresh = [&sim, &victim, &field, centre, now](std::uint32_t guid)
		{
			victim = &sim.add_npc(self_test_creature(guid, field->identity.id, centre.x, centre.y), now);
			victim->entity.set_faction(game::faction::enemy);
		};
		fresh(victim_guid);
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, field->identity, centre.x + 1, centre.y);
		player.max_hp = pool_hp;
		player.current_hp = pool_hp;
		player.stats.level = roomy_level(sim.m_levels);
		player.experience = 0;
		// An entity probe on the slime and a global probe, as a scene names them.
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
				registry.add(sc::make_probe(sc::global_event_script_id::probe_first, "probe_world", std::move(*on_world)));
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

		// damage_taking on a creature (creature_damage_incoming): the amount set is what lands, and what is shown.
		sc::probe_config cut = probe_on(journal, sc::hook_bit(sc::hook_id::damage_taking));
		cut.amount_to = incoming_edit;
		install(cut, std::nullopt);
		refresh();
		const health_outcome cut_blow = strike(blow);
		const std::vector<sc::probe_call> incoming = calls_of(journal, sc::hook_id::damage_taking);
		check(cut_blow.damage == incoming_edit && victim->current_hp == pool_hp - incoming_edit && incoming.size() == 1 &&
		          incoming.front().base == blow && incoming.front().other == player_id &&
		          incoming.front().subject == victim_guid &&
		          incoming.front().cause == static_cast<std::int64_t>(sc::damage_kind::melee) &&
		          incoming.front().victim == static_cast<std::int64_t>(sc::victim_kind::creature),
		      "hooks (combat): creature_damage_incoming's amount is the damage landed and shown, with its inputs");

		// player_damage_dealing before the victim's: the attacker's buff, then the victim sees it as its base.
		sc::probe_config buff = probe_on(journal, sc::hook_bit(sc::hook_id::player_damage_dealing));
		buff.amount_add = dealing_add;
		install(probe_on(journal, sc::hook_bit(sc::hook_id::damage_taking)), buff);
		refresh();
		const health_outcome buffed = strike(blow);
		const bool order = journal.calls.size() == 2 && journal.calls[0].hook == sc::hook_id::player_damage_dealing &&
		                   journal.calls[1].hook == sc::hook_id::damage_taking &&
		                   journal.calls[0].subject == player_id && journal.calls[0].other == victim_guid &&
		                   journal.calls[1].base == blow + dealing_add;
		check(buffed.damage == blow + dealing_add && order,
		      "hooks (combat): player_damage_dealing buffs the blow, and the victim's damage_taking runs after it");

		// creature_hit: retaliate as the script leaves it.
		sc::probe_config calm = probe_on(journal, sc::hook_bit(sc::hook_id::creature_hit));
		calm.flag_to = false;
		install(calm, std::nullopt);
		refresh();
		victim->is_aggressive = true;
		static_cast<void>(strike(small_blow));
		const std::optional<sc::probe_call> hit = calls_of(journal, sc::hook_id::creature_hit).empty()
		                                              ? std::nullopt
		                                              : std::optional<sc::probe_call>(journal.calls.back());
		check(victim->target_id == 0 && hit.has_value() && hit->flag && hit->other == player_id &&
		          hit->cause == static_cast<std::int64_t>(sc::damage_kind::melee),
		      "hooks (creature combat): creature_hit fires after the blow lands, and retaliate false holds it back");
		sc::probe_config provoked = probe_on(journal, sc::hook_bit(sc::hook_id::creature_hit));
		provoked.flag_to = true;
		install(provoked, std::nullopt);
		refresh();
		victim->is_aggressive = false;
		victim->wander_radius = 0;
		static_cast<void>(strike(small_blow));
		check(victim->target_id == player_id, "hooks (combat): retaliate true turns a creature that would not on its attacker");

		// The kill: player_killed_creature on the creature's table, then the killer's; experience as they leave it.
		sc::probe_config credited = probe_on(journal, sc::hook_bit(sc::hook_id::player_killed_creature));
		credited.amount_to = static_cast<std::int64_t>(credit_edit);
		sc::probe_config extra = probe_on(journal, sc::hook_bit(sc::hook_id::player_killed_creature));
		extra.amount_add = credit_add;
		install(credited, extra);
		refresh();
		const std::uint64_t experience_before = player.experience;
		const std::uint64_t award = sim.creature_experience_award(*victim, *rig.creatures.template_of(slime_id));
		static_cast<void>(strike(pool_hp));
		const std::vector<sc::probe_call> credits = calls_of(journal, sc::hook_id::player_killed_creature);
		check(victim->dead && credits.size() == 2 && credits[0].script == "probe_creature" &&
		          credits[1].script == "probe_world" && credits[1].seen == credit_edit &&
		          credits[0].base == static_cast<std::int64_t>(award) && credits[0].subject == player_id &&
		          credits[0].other == victim_guid && credits[0].kind == slime_id &&
		          player.experience == experience_before + credit_edit + static_cast<std::uint64_t>(credit_add),
		      std::format("hooks (combat): the kill credit runs the creature's table, then the killer's, and grants "
		                  "what they leave (gained {})",
		                  player.experience - experience_before));
		sc::probe_config no_credit = probe_on(journal, sc::hook_bit(sc::hook_id::player_killed_creature));
		no_credit.flow = sc::hook_flow::stop;
		fresh(second_guid);
		install(no_credit, extra);
		refresh();
		const std::uint64_t experience_held = player.experience;
		static_cast<void>(strike(pool_hp));
		check(player.experience == experience_held && calls_of(journal, sc::hook_id::player_killed_creature).size() == 1,
		      "hooks (combat): a stop at the creature's table grants nothing and the killer's never hears it");

		// creature_death: a death spell casts on its own tile, under the rule it names.
		sc::probe_config blast = probe_on(journal, sc::hook_bit(sc::hook_id::creature_death));
		blast.spell_to = spell->id;
		blast.rule_to = sc::cast_target_rule::everyone;
		fresh(third_guid);
		install(blast, std::nullopt);
		refresh();
		victim->max_mp = ample_mana;
		victim->current_mp = ample_mana;
		const std::size_t casts_before = sim.m_pending_casts.size();
		static_cast<void>(strike(pool_hp));
		const std::optional<sc::probe_call> died = calls_of(journal, sc::hook_id::creature_death).empty()
		                                               ? std::nullopt
		                                               : std::optional<sc::probe_call>(journal.calls.back());
		const bool blasted = sim.m_pending_casts.size() == casts_before + 1 &&
		                     sim.m_pending_casts.back().caster_id == third_guid &&
		                     sim.m_pending_casts.back().target_rule == cast_target_rule::everyone;
		check(died.has_value() && died->other == player_id && blasted && victim->dead &&
		          victim->current_mp == ample_mana - spell->mana_cost,
		      "hooks (combat): creature_death fires before it is marked dead and its death spell casts as everyone");

		// player_damage_taking on the player, then player_died before kill_player.
		sc::probe_config shield = probe_on(journal, sc::hook_bit(sc::hook_id::damage_taking));
		shield.amount_to = taking_edit;
		install(std::nullopt, shield);
		player.current_hp = pool_hp;
		const health_outcome shielded =
			sim.apply_health_delta(player, -small_blow, struck_by(*victim), nullptr, now, damage_delivery::melee);
		const std::vector<sc::probe_call> taken = calls_of(journal, sc::hook_id::damage_taking);
		check(shielded.damage == taking_edit && player.current_hp == pool_hp - taking_edit && taken.size() == 1 &&
		          taken.front().subject == player_id && taken.front().other == third_guid &&
		          taken.front().victim == static_cast<std::int64_t>(sc::victim_kind::player),
		      "hooks (combat): player_damage_taking's amount is what the player loses");
		install(std::nullopt, probe_on(journal, sc::hook_bit(sc::hook_id::player_died)));
		static_cast<void>(
			sim.apply_health_delta(player, -pool_hp, struck_by(*victim), nullptr, now, damage_delivery::melee));
		const std::vector<sc::probe_call> deaths = calls_of(journal, sc::hook_id::player_died);
		check(player.dead && deaths.size() == 1 && deaths.front().subject == player_id &&
		          deaths.front().other == third_guid,
		      "hooks (combat): player_died fires once before kill_player with its killer");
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
		constexpr int armor_id = 990'401;
		constexpr int potion_id = 990'402;
		constexpr int heal_effect_id = 990'411;
		constexpr std::uint64_t armor_guid = 399'401;
		constexpr std::uint64_t potion_guid = 399'402;
		constexpr int heal_points = 5;
		constexpr int armor_durability = 10;
		constexpr int wear = 3;
		constexpr int wear_edit = 1;
		constexpr int potion_stack = 10;
		constexpr int pool = 1000;
		constexpr int wounded = 500;
		constexpr std::uint64_t small_grant = 2;
		constexpr std::int64_t global_add = 1;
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
		                   rig.items.definition_of(game::gold_item_id) != nullptr;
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
		const auto hold = [&player](std::uint64_t guid, int item_id, std::uint32_t quantity, bool worn)
		{
			net::inventory_item item;
			item.guid = guid;
			item.item_id = static_cast<std::uint32_t>(item_id);
			item.quantity = quantity;
			item.location = worn ? location_equipped : location_inventory;
			item.max_durability = item_id == armor_id ? static_cast<std::uint16_t>(armor_durability) : 0;
			item.current_durability = item.max_durability;
			player.inventory.push_back(item);
		};
		// A global, a map and an item probe as a scene names them; every held item's instance built again.
		const auto install = [&](std::optional<sc::probe_config> on_world, std::optional<sc::probe_config> on_map,
		                         std::optional<sc::probe_config> on_item, int item_id)
		{
			sc::script_registry registry;
			if (on_world.has_value())
			{
				registry.add(sc::make_probe(sc::global_event_script_id::probe_first, "probe_world", std::move(*on_world)));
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
				sim.m_scripts.build_item(item.guid, static_cast<int>(item.item_id));
			}
			journal.calls.clear();
		};
		const auto with_add = [&journal](sc::hook_id hook, std::int64_t add)
		{
			sc::probe_config made = probe_on(journal, sc::hook_bit(hook));
			made.amount_add = add;
			return made;
		};

		// player_experience_gaining through grant_experience: global, then map, then worn item, each edit carried.
		hold(armor_guid, armor_id, 1, true);
		const sc::hook_id gaining = sc::hook_id::player_experience_gaining;
		install(with_add(gaining, global_add), with_add(gaining, map_add), with_add(gaining, item_add), armor_id);
		const std::uint64_t before = player.experience;
		const int level_before = player.stats.level;
		sim.grant_experience(player, small_grant, experience_source::other);
		const std::vector<sc::probe_call> gains = calls_of(journal, gaining);
		check(gains.size() == 3 && gains[0].script == "probe_world" && gains[1].script == "probe_map" &&
		          gains[2].script == "probe_item" && gains[0].seen == small_grant &&
		          gains[2].seen == small_grant + global_add + map_add && gains[0].subject == player_id &&
		          gains[0].cause == static_cast<std::int64_t>(sc::experience_from::other) &&
		          player.experience == before + small_grant + global_add + map_add + item_add &&
		          player.stats.level == level_before,
		      std::format("hooks (player): player_experience_gaining runs global, map, worn item and grants their sum "
		                  "(gained {} at level {})",
		                  player.experience - before, player.stats.level));
		sc::probe_config halt = with_add(gaining, 0);
		halt.flow = sc::hook_flow::stop;
		install(std::nullopt, halt, with_add(gaining, item_add), armor_id);
		const std::uint64_t held = player.experience;
		sim.grant_experience(player, small_grant, experience_source::other);
		check(player.experience == held && calls_of(journal, gaining).size() == 1,
		      "hooks (player): a stop at the map grants nothing and the worn item never hears it");

		// player_gold_gaining through grant_gold: raised, and refused.
		install(with_add(sc::hook_id::player_gold_gaining, gold_add), std::nullopt, std::nullopt, 0);
		write_unit gold_unit = atomic_unit(unit_shop_sell);
		const std::int64_t raised = sim.grant_gold(player, gold_paid, gold_source::sale, gold_unit);
		const std::vector<sc::probe_call> golds = calls_of(journal, sc::hook_id::player_gold_gaining);
		check(raised == gold_paid + gold_add && golds.size() == 1 && golds.front().base == gold_paid &&
		          golds.front().cause == static_cast<std::int64_t>(sc::gold_from::sale),
		      "hooks (player): player_gold_gaining's amount is what grant_gold grants");
		sc::probe_config no_gold = probe_on(journal, sc::hook_bit(sc::hook_id::player_gold_gaining));
		no_gold.flow = sc::hook_flow::stop;
		install(no_gold, std::nullopt, std::nullopt, 0);
		write_unit refused_unit = atomic_unit(unit_shop_sell);
		check(sim.grant_gold(player, gold_paid, gold_source::pickup, refused_unit) == 0,
		      "hooks (player): a stop on player_gold_gaining refuses the gold");
		// A raise past what the purse holds is refused and counted: the asked amount stands.
		sc::probe_config greedy = probe_on(journal, sc::hook_bit(sc::hook_id::player_gold_gaining));
		greedy.amount_to = static_cast<std::int64_t>(unlimited_stack_cap) + 1;
		install(greedy, std::nullopt, std::nullopt, 0);
		write_unit capped_unit = atomic_unit(unit_shop_sell);
		const std::int64_t capped = sim.grant_gold(player, gold_paid, gold_source::sale, capped_unit);
		check(capped == gold_paid && sim.m_scripts.refusals(sc::hook_id::player_gold_gaining) == 1,
		      std::format("hooks (player): a gold raise past the purse is refused and counted (granted {})", capped));

		// player_spell_cost at the arm: the cost it leaves is what the cast will charge.
		sc::probe_config free_cast = probe_on(journal, sc::hook_bit(sc::hook_id::player_spell_cost));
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
		const std::vector<sc::probe_call> costs = calls_of(journal, sc::hook_id::player_spell_cost);
		check(player.cast_armed && player.cast_mana_cost == cost_edit && costs.size() == 1 &&
		          costs.front().spell == spell->id && costs.front().base == sim.cast_mana_cost(player, *spell),
		      "hooks (player): player_spell_cost fires once at the arm and its cost is the one stored");
		sim.handle_spell_cancel(player, net::spell_cancel_request{}, now);

		// player_regen at the gain.
		sc::probe_config trickle = probe_on(journal, sc::hook_bit(sc::hook_id::player_regen));
		trickle.amount_to = regen_edit;
		install(trickle, std::nullopt, std::nullopt, 0);
		player.current_mp = 0;
		player.last_mp_regen_seconds = 0.0;
		static_cast<void>(sim.regen_pool(player, game::stat_pool::mp, now)); // seeds the clock
		const bool gained = sim.regen_pool(player, game::stat_pool::mp, now + regen_wait);
		const std::vector<sc::probe_call> regens = calls_of(journal, sc::hook_id::player_regen);
		check(sim.m_combat.regen_mp.interval_max_ms <= 0 ||
		          (gained && player.current_mp == regen_edit && regens.size() == 1 &&
		           regens.front().cause == static_cast<std::int64_t>(sc::pool_kind::mp) && regens.front().base > 0),
		      std::format("hooks (player): player_regen's amount is the gain (mp {})", player.current_mp));

		// THE ITEM HOOKS, on the instance's own table.
		player.inventory.clear();
		hold(armor_guid, armor_id, 1, false);
		hold(potion_guid, potion_id, 1, false);
		// item_equipping: a stop refuses the equip.
		sc::probe_config refuse = probe_on(journal, sc::hook_bit(sc::hook_id::item_equipping));
		refuse.flow = sc::hook_flow::stop;
		install(std::nullopt, std::nullopt, refuse, armor_id);
		sim.handle_equip(player, net::equip_request{.guid = armor_guid});
		const std::vector<sc::probe_call> equips = calls_of(journal, sc::hook_id::item_equipping);
		check(sim.find_inventory_item(player, armor_guid)->location == location_inventory && equips.size() == 1 &&
		          equips.front().subject == armor_guid && equips.front().kind == armor_id,
		      "hooks (items): item_equipping fires on the item and a stop refuses the equip");
		// item_unequipped through the funnel, with its reason.
		install(std::nullopt, std::nullopt, probe_on(journal, sc::hook_bit(sc::hook_id::item_unequipped)), armor_id);
		sim.handle_equip(player, net::equip_request{.guid = armor_guid});
		sim.handle_unequip(player, net::unequip_request{.guid = armor_guid});
		const std::vector<sc::probe_call> offs = calls_of(journal, sc::hook_id::item_unequipped);
		check(offs.size() == 1 && offs.front().cause == static_cast<std::int64_t>(sc::unequip_reason::requested),
		      "hooks (items): item_unequipped fires through the one unequip funnel with its reason");
		// item_durability_loss: the wear set is what wears; a stop wears nothing.
		sc::probe_config light = probe_on(journal, sc::hook_bit(sc::hook_id::item_durability_loss));
		light.amount_to = wear_edit;
		install(std::nullopt, std::nullopt, light, armor_id);
		sim.handle_equip(player, net::equip_request{.guid = armor_guid});
		sim.wear_item(player, *sim.find_inventory_item(player, armor_guid), wear);
		const std::vector<sc::probe_call> wears = calls_of(journal, sc::hook_id::item_durability_loss);
		check(sim.find_inventory_item(player, armor_guid)->current_durability == armor_durability - wear_edit &&
		          wears.size() == 1 && wears.front().base == wear,
		      "hooks (items): item_durability_loss's amount is the wear");
		sc::probe_config tough = probe_on(journal, sc::hook_bit(sc::hook_id::item_durability_loss));
		tough.flow = sc::hook_flow::stop;
		install(std::nullopt, std::nullopt, tough, armor_id);
		sim.wear_item(player, *sim.find_inventory_item(player, armor_guid), wear);
		check(sim.find_inventory_item(player, armor_guid)->current_durability == armor_durability - wear_edit,
		      "hooks (items): a stop on item_durability_loss wears nothing");
		// item_broken as it reaches 0, before it is taken off as broken.
		install(std::nullopt, std::nullopt,
		        probe_on(journal, sc::hook_bit(sc::hook_id::item_broken) | sc::hook_bit(sc::hook_id::item_unequipped)),
		        armor_id);
		sim.wear_item(player, *sim.find_inventory_item(player, armor_guid), armor_durability);
		check(journal.calls.size() == 2 && journal.calls[0].hook == sc::hook_id::item_broken &&
		          journal.calls[1].hook == sc::hook_id::item_unequipped &&
		          journal.calls[1].cause == static_cast<std::int64_t>(sc::unequip_reason::broken),
		      "hooks (items): item_broken fires as it reaches 0, then it is unequipped as broken");
		// item_use: consume false keeps the potion; a stop skips the heal but it is still spent.
		sc::probe_config keep = probe_on(journal, sc::hook_bit(sc::hook_id::item_use));
		keep.flag_to = false;
		keep.amount_to = 0; // no cooldown
		install(std::nullopt, std::nullopt, keep, potion_id);
		player.max_hp = pool;
		player.current_hp = wounded;
		sim.handle_use_item(player, net::use_item_request{.guid = potion_guid}, now);
		const std::vector<sc::probe_call> uses = calls_of(journal, sc::hook_id::item_use);
		const bool kept = sim.find_inventory_item(player, potion_guid) != player.inventory.end();
		check(player.current_hp == wounded + heal_points && kept && uses.size() == 1 && uses.front().flag &&
		          uses.front().subject == potion_guid && uses.front().kind == potion_id,
		      std::format("hooks (items): item_use fires before the effect, and consume false keeps the potion (hp {} "
		                  "from {}, kept {}, {} calls)",
		                  player.current_hp, wounded, kept, uses.size()));
		sc::probe_config skip = probe_on(journal, sc::hook_bit(sc::hook_id::item_use));
		skip.flow = sc::hook_flow::stop;
		skip.amount_to = 0;
		install(std::nullopt, std::nullopt, skip, potion_id);
		player.current_hp = wounded;
		sim.handle_use_item(player, net::use_item_request{.guid = potion_guid}, now);
		check(kept && calls_of(journal, sc::hook_id::item_use).size() == 1 && player.current_hp == wounded &&
		          sim.find_inventory_item(player, potion_guid) == player.inventory.end(),
		      "hooks (items): a stop on item_use skips the effect, and the potion is spent as consume stood");

		// THE MAP HOOKS: global, then the map's, with the player, the map and the reason.
		const sc::hook_mask map_hooks =
			sc::hook_bit(sc::hook_id::map_player_entered) | sc::hook_bit(sc::hook_id::map_player_left);
		install(probe_on(journal, map_hooks), probe_on(journal, map_hooks), std::nullopt, 0);
		sim.on_map_entered(player, map_change_reason::warp);
		sim.on_map_left(player, map_change_reason::logout);
		const bool entered = journal.calls.size() == 4 && journal.calls[0].script == "probe_world" &&
		                     journal.calls[1].script == "probe_map" &&
		                     journal.calls[0].hook == sc::hook_id::map_player_entered &&
		                     journal.calls[0].other == map_id && journal.calls[0].subject == player_id &&
		                     journal.calls[0].cause == static_cast<std::int64_t>(sc::map_change::warp);
		const bool left = journal.calls.size() == 4 && journal.calls[2].hook == sc::hook_id::map_player_left &&
		                  journal.calls[3].script == "probe_map" &&
		                  journal.calls[2].cause == static_cast<std::int64_t>(sc::map_change::logout);
		check(entered && left,
		      "hooks (maps): map_player_entered and map_player_left run global then the map's, with the reason");

		// THE GLOBAL HOOKS: boot done, shutdown, and the tick once a second.
		const sc::hook_mask global_hooks = sc::hook_bit(sc::hook_id::global_boot_done) |
		                                   sc::hook_bit(sc::hook_id::global_shutdown) |
		                                   sc::hook_bit(sc::hook_id::global_tick);
		install(probe_on(journal, global_hooks), std::nullopt, std::nullopt, 0);
		sim.on_boot_done(now);
		sim.m_last_global_tick_seconds = now;
		sim.step_global_tick(now + global_tick_interval_seconds);
		sim.step_global_tick(now + global_tick_interval_seconds); // not a second later: no tick
		sim.on_shutdown();
		check(calls_of(journal, sc::hook_id::global_boot_done).size() == 1 &&
		          calls_of(journal, sc::hook_id::global_tick).size() == 1 &&
		          calls_of(journal, sc::hook_id::global_shutdown).size() == 1,
		      "hooks (global): global_boot_done, global_shutdown and global_tick (once a second) fire");
		return check.ok();
	}

	bool world_runtime::self_test_script_hooks_inert_and_gaps(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 4;
		constexpr int slime_id = 1;
		constexpr std::uint32_t inert_guid = creature_guid_base + 39'951;
		constexpr std::uint32_t plain_guid = creature_guid_base + 39'952;
		constexpr std::uint32_t lined_guid = creature_guid_base + 39'953;
		constexpr std::uint32_t player_id = 3995;
		constexpr std::int64_t player_character = 39'951;
		constexpr std::uint64_t held_guid = 399'501;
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

		// 1. AN INERT SUBSCRIBER CHANGES NOTHING: a probe on every hook, editing nothing and proceeding, against a
		// creature and a player with no script, on the same seeds.
		sc::probe_config inert = probe_on(journal, sc::every_hook);
		inert.creature_ids = {slime_id};
		inert.map_ids = {map_id};
		sc::script_registry registry;
		registry.add(sc::make_probe(sc::entity_script_id::probe_first, "probe_inert_creature", inert));
		registry.add(sc::make_probe(sc::global_event_script_id::probe_first, "probe_inert_world", inert));
		registry.add(sc::make_probe(sc::map_script_id::probe_first, "probe_inert_map", inert));
		sim.m_scripts.self_test_replace_registry(std::move(registry));
		npc& inert_creature =
			sim.add_npc(self_test_creature(inert_guid, map_id, centre.x, centre.y), now, spawn_kind::respawn);
		npc plain_row = self_test_creature(plain_guid, map_id, centre.x + spot_offset, centre.y);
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
		sc::probe_config lined = probe_on(journal, sc::hook_bit(sc::hook_id::creature_spawned));
		lined.creature_ids = {slime_id};
		lined.subtitle_key = std::string(subtitle);
		sc::script_registry titled;
		titled.add(sc::make_probe(sc::entity_script_id::probe_first, "probe_lined", std::move(lined)));
		sim.m_scripts.self_test_replace_registry(std::move(titled));
		const npc& line_carrier =
			sim.add_npc(self_test_creature(lined_guid, map_id, centre.x, centre.y + spot_offset), now);
		const bool line_set =
			sim.m_script_text.line_of(line_carrier.entity.id(), net::subtitle_slot::entity).subtitle_id != 0;
		sim.m_scripts.registry().find(sc::entity_script_id::probe_first)->record_fault("dropped by the self-test");
		static_cast<void>(sim.m_scripts.relink_creatures(sim.m_npcs));
		const bool line_cleared =
			sim.m_script_text.line_of(line_carrier.entity.id(), net::subtitle_slot::entity).subtitle_id == 0;
		check(line_set && line_cleared && !line_carrier.scripted,
		      "hooks (gaps): a relink that drops a creature's script clears that script's subtitle line");

		// 3. AN ITEMS RELOAD RELINKS ITEM SCRIPTS: a held item gains its table, and loses it with its script.
		sc::probe_config item_probe = probe_on(journal, sc::hook_bit(sc::hook_id::item_use));
		item_probe.item_ids = {item_id};
		sc::script_registry items_registry;
		items_registry.add(sc::make_probe(sc::item_script_id::probe_first, "probe_held", std::move(item_probe)));
		sim.m_scripts.self_test_replace_registry(std::move(items_registry));
		player.item_scripts = &sim.m_scripts;
		net::inventory_item held;
		held.guid = held_guid;
		held.item_id = static_cast<std::uint32_t>(item_id);
		held.quantity = 1;
		player.inventory = {held};
		const bool none_before = sim.m_scripts.item_table(held_guid) == nullptr;
		sim.on_content_reloaded(content_group::items);
		const bool built = sim.m_scripts.item_table(held_guid) != nullptr;
		sim.m_scripts.registry().find(sc::item_script_id::probe_first)->record_fault("dropped by the self-test");
		sim.on_content_reloaded(content_group::items);
		check(none_before && built && sim.m_scripts.item_table(held_guid) == nullptr,
		      "hooks (gaps): an items reload builds a held item's script instance, and tears down a dropped one");

		// 4. A SPELL A SCRIPT NAMES IS CHECKED AT BOOT: a wrong name or a missing id faults that script alone.
		sc::script_registry spells_registry;
		sc::probe_config named_right = probe_on(journal, sc::hook_bit(sc::hook_id::creature_spawned));
		named_right.references = {sc::spell_ref{.id = any_spell->id, .internal_name = any_spell->spell_name}};
		spells_registry.add(sc::make_probe(sc::global_event_script_id::probe_first, "probe_spell_right", named_right));
		sc::probe_config misnamed = probe_on(journal, sc::hook_bit(sc::hook_id::creature_spawned));
		misnamed.references = {sc::spell_ref{.id = any_spell->id, .internal_name = "not_this_spell"}};
		spells_registry.add(sc::make_probe(sc::global_event_script_id::probe_second, "probe_spell_misnamed", misnamed));
		sc::probe_config missing = probe_on(journal, sc::hook_bit(sc::hook_id::creature_spawned));
		missing.creature_ids = {slime_id};
		missing.references = {sc::spell_ref{.id = unknown_spell_id(rig.spells), .internal_name = "gone"}};
		spells_registry.add(sc::make_probe(sc::entity_script_id::probe_first, "probe_spell_missing", missing));
		sim.m_scripts.self_test_replace_registry(std::move(spells_registry));
		const sc::script_registry& linked = sim.m_scripts.registry();
		check(!linked.find(sc::global_event_script_id::probe_first)->faulted() &&
		          linked.find(sc::global_event_script_id::probe_second)->faulted() &&
		          linked.find(sc::entity_script_id::probe_first)->faulted(),
		      "hooks (gaps): a spell a script names is checked at link - a wrong name or a missing id faults it");
		return check.ok();
	}

} // namespace hb::server

#endif // DEF_CLAUDE_TESTING
