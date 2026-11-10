#include "world_runtime.h"

#include "scripts/probe_scripts.h"

#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

// HB-0395 wave 2: the script framework's self-tests, on probe scripts (scripts/probe_scripts.h) in a rig's own
// host. Debug builds only. Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	world_runtime::self_test_target_fire world_runtime::self_test_fire_before_engage(const npc& creature,
	                                                                                 std::uint32_t start)
	{
		const scripts::creature_view view(creature, m_creatures.template_of(creature.creature_id));
		const scripts::hook_context context(m_script_bridge, m_now_seconds, view);
		std::uint32_t target_id = start;
		bool cancel = false;
		scripts::hook_creature_before_engage hook{
			.context = context, .current_target_id = start, .target_id = target_id, .cancel = cancel};
		const scripts::hook_flow flow = m_scripts.fire_creature(creature, hook);
		return {.flow = flow, .target_id = target_id};
	}

	bool world_runtime::self_test_script_hook_chain(hb::shared::db::database& world, map_service& maps)
	{
		namespace sc = scripts;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 3;
		constexpr int slime_id = 1;
		constexpr int ant_id = 4;
		constexpr int orc_id = 6;
		constexpr std::uint32_t chain_ucid = creature_ucid_base + 39'801;
		constexpr std::uint32_t twin_ucid = creature_ucid_base + 39'802;
		constexpr std::uint32_t plain_ucid = creature_ucid_base + 39'803;
		constexpr std::uint32_t stopper_ucid = creature_ucid_base + 39'804;
		constexpr std::uint32_t thrower_ucid = creature_ucid_base + 39'805;
		constexpr std::uint32_t entity_target = 11;
		constexpr std::uint32_t modifier_target = 22;
		constexpr std::uint32_t behavior_target = 33;
		constexpr std::uint32_t stop_target = 44;
		constexpr std::uint32_t after_throw_target = 55;
		constexpr std::uint64_t world_bonus = 1;
		constexpr std::uint64_t map_bonus = 10;
		constexpr std::uint64_t item_bonus = 100;
		constexpr std::uint64_t probe_item_row_id = 398'001;
		constexpr std::int64_t no_such_map = -1;
		constexpr std::uint32_t player_id = 398;
		constexpr std::size_t three_slots = 3;
		constexpr int spot_offset = 2;
		constexpr double now = 30.0;

		// Before the rig: the probes count their teardown into it as the rig's runtime dies.
		sc::probe_journal journal;
		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const bool ready = rig.loaded && field.has_value() && rig.creatures.template_of(slime_id) != nullptr &&
		                   rig.creatures.template_of(ant_id) != nullptr && rig.creatures.template_of(orc_id) != nullptr &&
		                   !rig.items.definitions().empty();
		check(ready, "script chain: the catalogs load, a map has clear ground, slime, ant and orc exist");
		if (!ready)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const hb::shared::game::tile_coord centre = field->centre;
		const std::int64_t map_id = field->identity.id;
		int item_id = std::numeric_limits<int>::max();
		for (const auto& [id, definition] : rig.items.definitions())
		{
			item_id = std::min(item_id, id);
		}

		const auto probe = [&journal](std::vector<int> creature_ids)
		{
			sc::probe_config made;
			made.creature_ids = std::move(creature_ids);
			made.journal = &journal;
			return made;
		};
		sc::script_registry registry;
		sc::probe_config entity = probe({slime_id});
		entity.retarget_to = entity_target;
		registry.add(sc::make_probe(sc::entity_script_id::probe_first, "probe_entity", entity));
		sc::probe_config modifier = probe({slime_id});
		modifier.retarget_to = modifier_target;
		modifier.weight = 1;
		registry.add(sc::make_probe(sc::entity_modifier_id::probe_first, "probe_modifier", modifier));
		sc::probe_config behavior = probe({slime_id, ant_id});
		behavior.retarget_to = behavior_target;
		registry.add(sc::make_probe(sc::behavior_script_id::probe_first, "probe_behavior", behavior));
		sc::probe_config world_probe = probe({});
		world_probe.amount_add = static_cast<std::int64_t>(world_bonus);
		registry.add(sc::make_probe(sc::world_script_id::probe_first, "probe_world", world_probe));
		sc::probe_config map = probe({});
		map.map_ids = {map_id};
		map.amount_add = static_cast<std::int64_t>(map_bonus);
		registry.add(sc::make_probe(sc::map_script_id::probe_first, "probe_map", map));
		sc::probe_config item = probe({});
		item.item_ids = {item_id};
		item.amount_add = static_cast<std::int64_t>(item_bonus);
		registry.add(sc::make_probe(sc::item_script_id::probe_first, "probe_item", item));
		sim.m_scripts.self_test_replace_registry(std::move(registry));
		sim.m_now_seconds = now;

		npc chained = self_test_creature(chain_ucid, map_id, centre.x, centre.y);
		chained.modifier = sc::entity_modifier_id::probe_first;
		sim.add_npc(std::move(chained), now);
		sim.add_npc(self_test_creature(twin_ucid, map_id, centre.x + spot_offset, centre.y), now);
		npc unscripted = self_test_creature(plain_ucid, map_id, centre.x - spot_offset, centre.y);
		unscripted.creature_id = orc_id;
		sim.add_npc(std::move(unscripted), now);
		const npc& chain = *sim.find_npc(chain_ucid);
		const npc& twin = *sim.find_npc(twin_ucid);
		const npc& plain = *sim.find_npc(plain_ucid);
		const sc::hook_table* chain_table = sim.m_scripts.creature_table(chain);
		check(chain.scripted && chain_table != nullptr && chain_table->instances().size() == three_slots &&
		          twin.scripted && !plain.scripted,
		      "script chain: add_npc builds entity, modifier and behavior instances; a creature no script names gets none");

		// Order, and each edit seen by the next subscriber and by the caller.
		journal.calls.clear();
		const self_test_target_fire fired = sim.self_test_fire_before_engage(chain, 0);
		const std::vector<sc::probe_call>& calls = journal.calls;
		check(calls.size() == three_slots && calls[0].script == "probe_entity" && calls[1].script == "probe_modifier" &&
		          calls[2].script == "probe_behavior",
		      "script chain: a creature hook runs the entity script, then the modifier, then the behavior script");
		check(calls.size() == three_slots && calls[0].seen == 0 && calls[1].seen == entity_target &&
		          calls[2].seen == modifier_target && fired.target_id == behavior_target &&
		          fired.flow == sc::hook_flow::continue_chain,
		      "script chain: each subscriber sees the edit before it, and the caller sees the last one");

		// The fast path: no table, and a table with no subscriber for the hook.
		const std::size_t cost_before = sim.m_scripts.cost().calls;
		const self_test_target_fire plain_fired = sim.self_test_fire_before_engage(plain, 0);
		const sc::creature_view view(chain, rig.creatures.template_of(slime_id));
		const sc::hook_context context(sim.m_script_bridge, now, view);
		sc::hook_creature_after_spawn spawned{.context = context, .cause = sc::spawn_cause::placed_by_test};
		const sc::hook_flow unheard = sim.m_scripts.fire_creature(chain, spawned);
		check(sim.m_scripts.creature_table(plain) == nullptr && plain_fired.target_id == 0 &&
		          unheard == sc::hook_flow::continue_chain && sim.m_scripts.cost().calls == cost_before,
		      "script chain: no table and an unsubscribed hook call nothing");

		// A player hook: world, then the player's map, then the equipped items.
		sim.m_scripts.build_item(probe_item_row_id, item_id);
		const std::array equipped = {probe_item_row_id};
		const sc::hook_context world_context(sim.m_script_bridge, now);
		journal.calls.clear();
		std::uint64_t amount = 0;
		sc::hook_player_on_gain_experience gaining{.context = world_context,
		                                           .player_id = player_id,
		                                           .source = sc::experience_from::other,
		                                           .base_experience = 0,
		                                           .experience = amount};
		static_cast<void>(sim.m_scripts.fire_player(gaining, map_id, equipped));
		check(calls.size() == three_slots && calls[0].script == "probe_world" && calls[1].script == "probe_map" &&
		          calls[2].script == "probe_item" && calls[1].seen == world_bonus &&
		          calls[2].seen == world_bonus + map_bonus && amount == world_bonus + map_bonus + item_bonus,
		      "script chain: a player hook runs world, then map, then equipped item, each edit carried on");
		journal.calls.clear();
		amount = 0;
		static_cast<void>(sim.m_scripts.fire_player(gaining, no_such_map, equipped));
		check(calls.size() == 2 && amount == world_bonus + item_bonus,
		      "script chain: a map with no script is skipped by a player hook");

		// Separate instances: the twin's entity instance has heard nothing, the chain's one call.
		journal.calls.clear();
		static_cast<void>(sim.self_test_fire_before_engage(twin, 0));
		static_cast<void>(sim.self_test_fire_before_engage(chain, 0));
		check(calls.size() == 2 + three_slots && calls[0].instance_calls == 0 && calls[2].instance_calls == 1,
		      "script chain: two creatures on one script keep their own instance state");

		// Teardown with the entity.
		const std::size_t destroyed_before = journal.destroyed;
		const std::size_t tables_before = sim.m_scripts.self_test_creature_tables();
		sim.remove_npc(chain_ucid);
		sim.m_scripts.destroy_item(probe_item_row_id);
		check(journal.destroyed == destroyed_before + three_slots + 1 &&
		          sim.m_scripts.self_test_creature_tables() + 1 == tables_before &&
		          sim.m_scripts.item_table(probe_item_row_id) == nullptr,
		      "script chain: remove_npc and an item's departure destroy their instances");

		// end_chain ends the chain; a throw disables its script alone.
		sc::script_registry faulting;
		sc::probe_config stopper = probe({slime_id});
		stopper.retarget_to = stop_target;
		stopper.flow = sc::hook_flow::end_chain;
		faulting.add(sc::make_probe(sc::entity_script_id::probe_first, "probe_stopper", stopper));
		sc::probe_config thrower = probe({ant_id});
		thrower.throws = true;
		faulting.add(sc::make_probe(sc::entity_script_id::probe_second, "probe_thrower", thrower));
		sc::probe_config after = probe({slime_id, ant_id});
		after.retarget_to = after_throw_target;
		faulting.add(sc::make_probe(sc::behavior_script_id::probe_first, "probe_after", after));
		sim.m_scripts.self_test_replace_registry(std::move(faulting));
		sim.add_npc(self_test_creature(stopper_ucid, map_id, centre.x, centre.y + spot_offset), now);
		npc throwing = self_test_creature(thrower_ucid, map_id, centre.x, centre.y - spot_offset);
		throwing.creature_id = ant_id;
		sim.add_npc(std::move(throwing), now);
		const npc& stopped = *sim.find_npc(stopper_ucid);
		const npc& thrown = *sim.find_npc(thrower_ucid);

		journal.calls.clear();
		const self_test_target_fire stop_fired = sim.self_test_fire_before_engage(stopped, 0);
		check(stop_fired.flow == sc::hook_flow::end_chain && stop_fired.target_id == stop_target && calls.size() == 1,
		      "script chain: end_chain ends the chain, its edit final and the behavior script unheard");

		journal.calls.clear();
		const self_test_target_fire throw_fired = sim.self_test_fire_before_engage(thrown, 0);
		const sc::script_entry* thrower_entry =
			sim.m_scripts.registry().find(sc::entity_script_id::probe_second);
		check(thrower_entry != nullptr && thrower_entry->faulted() && !thrower_entry->fault().empty() &&
		          throw_fired.flow == sc::hook_flow::continue_chain && throw_fired.target_id == after_throw_target &&
		          calls.size() == 2,
		      "script chain: a throwing subscriber is disabled with its fault, and the next script still runs");
		journal.calls.clear();
		static_cast<void>(sim.self_test_fire_before_engage(thrown, 0));
		static_cast<void>(sim.self_test_fire_before_engage(stopped, 0));
		check(calls.size() == 2 && calls[0].script == "probe_after" && calls[1].script == "probe_stopper",
		      "script chain: the disabled script falls through everywhere; every other script runs on");
		return check.ok();
	}

	bool world_runtime::self_test_script_registry(hb::shared::db::database& world, map_service& maps)
	{
		namespace sc = scripts;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 3;
		constexpr int slime_id = 1;
		constexpr int ant_id = 4;
		constexpr int orc_id = 6;
		constexpr std::uint32_t carried_ucid = creature_ucid_base + 39'811;
		constexpr std::size_t expected_faults = 4;
		constexpr int bad_weight = -1;
		constexpr double now = 40.0;

		// Before the rig: the probes count their teardown into it as the rig's runtime dies.
		sc::probe_journal journal;
		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const creature_template* slime = rig.loaded ? rig.creatures.template_of(slime_id) : nullptr;
		const bool ready = rig.loaded && field.has_value() && slime != nullptr &&
		                   rig.creatures.template_of(ant_id) != nullptr && rig.creatures.template_of(orc_id) != nullptr;
		check(ready, "script registry: the catalogs load, a map has clear ground, slime, ant and orc exist");
		if (!ready)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const auto probe = [&journal](std::vector<int> creature_ids)
		{
			sc::probe_config made;
			made.creature_ids = std::move(creature_ids);
			made.journal = &journal;
			return made;
		};
		const auto refused = [](sc::script_registry& registry, std::unique_ptr<sc::script_entry> entry)
		{
			try
			{
				registry.add(std::move(entry));
			}
			catch (const std::runtime_error&)
			{
				return true;
			}
			return false;
		};

		// The shipped register lists: every filter matches what its kind must, with no conflict.
		sc::script_registry shipped;
		sc::register_all(shipped);
		shipped.link_maps(maps.loaded_maps());
		shipped.link_items(rig.items);
		shipped.link_creatures(rig.creatures);
		check(shipped.link_faults().empty(), "script registry: the shipped scripts link with no fault");

		// Ids and names are unique within a kind; id 0 is none.
		sc::script_registry dupes;
		dupes.add(sc::make_probe(sc::entity_script_id::probe_first, "probe_a", probe({slime_id})));
		check(refused(dupes, sc::make_probe(sc::entity_script_id::probe_first, "probe_b", probe({slime_id}))) &&
		          refused(dupes, sc::make_probe(sc::entity_script_id::probe_second, "probe_a", probe({slime_id}))) &&
		          refused(dupes, sc::make_probe(sc::entity_script_id::none, "probe_zero", probe({slime_id}))) &&
		          !refused(dupes, sc::make_probe(sc::behavior_script_id::probe_first, "probe_a", probe({slime_id}))),
		      "script registry: a duplicate id or name within a kind throws, id 0 throws, a name may repeat across kinds");

		// Cardinality.
		sc::script_registry contested;
		contested.add(sc::make_probe(sc::entity_script_id::probe_first, "probe_twin_a", probe({slime_id})));
		contested.add(sc::make_probe(sc::entity_script_id::probe_second, "probe_twin_b", probe({slime_id})));
		contested.add(sc::make_probe(sc::entity_script_id::probe_third, "probe_wide", probe({ant_id, orc_id})));
		contested.add(sc::make_probe(sc::behavior_script_id::probe_first, "probe_pack_a", probe({ant_id})));
		contested.add(sc::make_probe(sc::behavior_script_id::probe_second, "probe_pack_b", probe({ant_id})));
		contested.add(sc::make_probe(sc::behavior_script_id::probe_third, "probe_alone", probe({orc_id})));
		contested.add(sc::make_probe(sc::entity_modifier_id::probe_first, "probe_unused", probe({})));
		contested.link_creatures(rig.creatures);
		const std::vector<std::string> faults = contested.link_faults();
		const auto faulted = [&faults](std::string_view first, std::string_view second)
		{
			return std::any_of(faults.begin(), faults.end(),
			                   [first, second](const std::string& fault)
			                   { return fault.find(first) != std::string::npos && fault.find(second) != std::string::npos; });
		};
		const sc::creature_links* slime_links = contested.links_of(slime_id);
		const sc::creature_links* ant_links = contested.links_of(ant_id);
		const sc::creature_links* orc_links = contested.links_of(orc_id);
		check(faults.size() == expected_faults && faulted("entity_probe_twin_a", "entity_probe_twin_b") &&
		          faulted("entity_probe_wide", "2 creature types") &&
		          faulted("behavior_probe_pack_a", "behavior_probe_pack_b") &&
		          faulted("entity_modifier_probe_unused", "no creature type"),
		      "script registry: two entity or behavior scripts on one type, an entity script on two, and a modifier on "
		      "none are each a fault naming the scripts");
		check(slime_links == nullptr && ant_links == nullptr && orc_links != nullptr && orc_links->entity == nullptr &&
		          orc_links->behavior != nullptr && orc_links->behavior->name() == "probe_alone",
		      "script registry: a contested type runs without the contenders, an uncontested one keeps its script");

		// The named-id check.
		sc::script_registry named;
		sc::probe_config misnamed = probe({slime_id});
		misnamed.references = {sc::creature_ref{.id = slime_id, .internal_name = "not_a_slime"}};
		named.add(sc::make_probe(sc::entity_script_id::probe_first, "probe_misnamed", misnamed));
		sc::probe_config named_right = probe({ant_id});
		named_right.references = {sc::creature_ref{.id = slime_id, .internal_name = slime->internal_name}};
		named.add(sc::make_probe(sc::entity_script_id::probe_second, "probe_named", named_right));
		named.link_creatures(rig.creatures);
		check(named.find(sc::entity_script_id::probe_first)->faulted() &&
		          !named.find(sc::entity_script_id::probe_second)->faulted() &&
		          named.links_of(slime_id) == nullptr && named.links_of(ant_id) != nullptr,
		      "script registry: a named id the catalog holds under another name faults its script");

		// A bound script's settings.
		sc::script_registry bound;
		bound.add<sc::probe_tunable_modifier>(sc::entity_modifier_id::probe_tunable);
		sc::script_entry& tunable =
			*bound.find(sc::entity_modifier_id::probe_tunable);
		const auto& tunable_modifier = dynamic_cast<const sc::entity_modifier_entry&>(tunable);
		const nlohmann::ordered_json defaults = {{"weight", sc::probe_tunable_settings::default_weight},
		                                         {"creature_id", 0}};
		bound.link_creatures(rig.creatures);
		const bool unlinked_first = bound.modifiers_for(slime_id).empty();
		std::string fault;
		const bool read = tunable.read_settings({{"creature_id", slime_id}}, fault);
		bound.link_creatures(rig.creatures);
		const bool linked = bound.modifiers_for(slime_id).size() == 1;
		const bool refused_read = !tunable.read_settings({{"creature_id", ant_id}, {"weight", bad_weight}}, fault);
		bound.link_creatures(rig.creatures);
		const bool unchanged = bound.modifiers_for(slime_id).size() == 1 && bound.modifiers_for(ant_id).empty() &&
		                       tunable_modifier.weight() == sc::probe_tunable_settings::default_weight;
		tunable.reset_settings();
		bound.link_creatures(rig.creatures);
		check(tunable.file_stem() == "entity_modifier_probe_tunable" && tunable.default_settings() == defaults,
		      "script registry: a bound script's file stem is <script_type>_<name> and its defaults come from its code");
		check(unlinked_first && read && linked && refused_read && !fault.empty() && unchanged &&
		          bound.modifiers_for(slime_id).empty(),
		      "script registry: settings read all or nothing, a filter reads them, and a reset returns the defaults");

		// A relink rebuilds what changed and carries each kept instance's state.
		sc::script_registry relinked;
		relinked.add(sc::make_probe(sc::entity_script_id::probe_first, "probe_kept", probe({slime_id})));
		relinked.add<sc::probe_tunable_modifier>(sc::entity_modifier_id::probe_tunable);
		sc::script_entry& dropped =
			*relinked.find(sc::entity_modifier_id::probe_tunable);
		static_cast<void>(dropped.read_settings({{"creature_id", slime_id}}, fault));
		sim.m_scripts.self_test_replace_registry(std::move(relinked));
		npc carried = self_test_creature(carried_ucid, field->identity.id, field->centre.x, field->centre.y);
		carried.modifier = sc::entity_modifier_id::probe_tunable;
		sim.add_npc(std::move(carried), now);
		const npc& held = *sim.find_npc(carried_ucid);
		const std::size_t built_with = sim.m_scripts.creature_table(held)->instances().size();
		static_cast<void>(sim.self_test_fire_before_engage(held, 0));
		static_cast<void>(sim.self_test_fire_before_engage(held, 0));
		const std::size_t unchanged_relink = sim.m_scripts.relink_creatures(sim.m_npcs);
		dropped.reset_settings();
		const std::size_t rebuilt = sim.m_scripts.relink_creatures(sim.m_npcs);
		journal.calls.clear();
		static_cast<void>(sim.self_test_fire_before_engage(held, 0));
		check(built_with == 2 && unchanged_relink == 0 && rebuilt == 1 &&
		          held.modifier == sc::entity_modifier_id{} &&
		          sim.m_scripts.creature_table(held)->instances().size() == 1 && journal.calls.size() == 1 &&
		          journal.calls.front().instance_calls == 2,
		      "script registry: a relink rebuilds only a creature whose scripts changed, carrying the kept state");
		return check.ok();
	}

	bool world_runtime::self_test_script_modifiers(hb::shared::db::database& world, map_service& maps)
	{
		namespace sc = scripts;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 3;
		constexpr int slime_id = 1;
		constexpr int heavy_weight = 100;
		constexpr int light_weight = 25;
		constexpr double heavy_modifiers = 2.0;
		constexpr int chance_percent = 20;
		constexpr int always_percent = 100;
		constexpr int never_percent = 0;
		constexpr int seeded_spawns = 40'000;
		constexpr int short_run = 1'000;
		constexpr double share_tolerance = 0.01;
		constexpr double whole = 100.0;
		constexpr std::uint64_t seed = 395;
		constexpr std::uint32_t rolled_ucid = creature_ucid_base + 39'821;
		constexpr double now = 50.0;

		// Before the rig: the probes count their teardown into it as the rig's runtime dies.
		sc::probe_journal journal;
		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const creature_template* slime = rig.loaded ? rig.creatures.template_of(slime_id) : nullptr;
		check(rig.loaded && field.has_value() && slime != nullptr,
		      "script modifiers: the catalogs load, a map has clear ground and the slime exists");
		if (!rig.loaded || !field.has_value() || slime == nullptr)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const auto modifier = [&journal](int weight, bool accepts, bool summon_use)
		{
			sc::probe_config made;
			made.creature_ids = {slime_id};
			made.weight = weight;
			made.accepts = accepts;
			made.flags.summon_use = summon_use;
			made.journal = &journal;
			return made;
		};
		sc::script_registry registry;
		registry.add(sc::make_probe(sc::entity_modifier_id::probe_first, "probe_heavy_a",
		                            modifier(heavy_weight, true, false)));
		registry.add(sc::make_probe(sc::entity_modifier_id::probe_second, "probe_heavy_b",
		                            modifier(heavy_weight, true, false)));
		registry.add(sc::make_probe(sc::entity_modifier_id::probe_third, "probe_light",
		                            modifier(light_weight, true, false)));
		registry.add(sc::make_probe(sc::entity_modifier_id::probe_fourth, "probe_refuses",
		                            modifier(heavy_weight, false, false)));
		sim.m_scripts.self_test_replace_registry(std::move(registry));
		sim.m_scripts.self_test_seed(seed);

		// Chance 20, weights 100 / 100 / 25 (the refuser never eligible): 80% plain, 8.9 / 8.9 / 2.2%.
		const creature_template& tmpl = *slime;
		sim.m_scripts.set_modifier_chance_percent(chance_percent);
		const npc rolled = self_test_creature(rolled_ucid, field->identity.id, field->centre.x, field->centre.y);
		std::unordered_map<std::uint16_t, int> picks;
		for (int spawn = 0; spawn < seeded_spawns; ++spawn)
		{
			++picks[static_cast<std::uint16_t>(sim.m_scripts.pick_modifier(rolled, tmpl, false))];
		}
		const auto share = [&picks](sc::entity_modifier_id id)
		{ return static_cast<double>(picks[static_cast<std::uint16_t>(id)]) / seeded_spawns; };
		const double weights = heavy_modifiers * heavy_weight + light_weight;
		const double hit = chance_percent / whole;
		const auto near = [share_tolerance](double measured, double expected)
		{ return std::abs(measured - expected) <= share_tolerance; };
		const bool split = near(share(sc::entity_modifier_id{}), 1.0 - hit) &&
		                   near(share(sc::entity_modifier_id::probe_first), hit * heavy_weight / weights) &&
		                   near(share(sc::entity_modifier_id::probe_second), hit * heavy_weight / weights) &&
		                   near(share(sc::entity_modifier_id::probe_third), hit * light_weight / weights);
		log::info("script modifiers: {} seeded spawns at chance {}% - plain {:.4f}, heavy {:.4f} / {:.4f}, light "
		          "{:.4f}, refuser {:.4f}",
		          seeded_spawns, chance_percent, share(sc::entity_modifier_id{}),
		          share(sc::entity_modifier_id::probe_first), share(sc::entity_modifier_id::probe_second),
		          share(sc::entity_modifier_id::probe_third), share(sc::entity_modifier_id::probe_fourth));
		check(split && picks[static_cast<std::uint16_t>(sc::entity_modifier_id::probe_fourth)] == 0,
		      "script modifiers: the type's chance decides how many get one, the weights split them, a refuser never");

		sim.m_scripts.set_modifier_chance_percent(never_percent);
		int at_never = 0;
		for (int spawn = 0; spawn < short_run; ++spawn)
		{
			at_never += sim.m_scripts.pick_modifier(rolled, tmpl, false) != sc::entity_modifier_id{} ? 1 : 0;
		}
		sim.m_scripts.set_modifier_chance_percent(always_percent);
		int at_always = 0;
		for (int spawn = 0; spawn < short_run; ++spawn)
		{
			at_always += sim.m_scripts.pick_modifier(rolled, tmpl, false) != sc::entity_modifier_id{} ? 1 : 0;
		}
		check(at_never == 0 && at_always == short_run,
		      "script modifiers: chance 0 never rolls a modifier, chance 100 always gives one");

		// A summon considers only summon_use modifiers.
		sc::script_registry pets;
		pets.add(sc::make_probe(sc::entity_modifier_id::probe_first, "probe_wild", modifier(heavy_weight, true, false)));
		pets.add(sc::make_probe(sc::entity_modifier_id::probe_second, "probe_pet", modifier(heavy_weight, true, true)));
		sim.m_scripts.self_test_replace_registry(std::move(pets));
		int summon_wild = 0;
		int plain_wild = 0;
		for (int spawn = 0; spawn < short_run; ++spawn)
		{
			summon_wild += sim.m_scripts.pick_modifier(rolled, tmpl, true) == sc::entity_modifier_id::probe_first ? 1 : 0;
			plain_wild += sim.m_scripts.pick_modifier(rolled, tmpl, false) == sc::entity_modifier_id::probe_first ? 1 : 0;
		}
		check(summon_wild == 0 && plain_wild > 0,
		      "script modifiers: a summon takes only a summon_use modifier, a plain spawn either");

		// Through the spawn path (chance still always): rolled at roll_creature, built at add_npc, one instance.
		creature_spawn_def spawn;
		spawn.id = 0;
		spawn.creature_id = slime_id;
		spawn.map_id = field->identity.id;
		npc fresh = sim.roll_creature(spawn, *slime, field->centre.x, field->centre.y, spawn_kind::respawn);
		const sc::entity_modifier_id chosen = fresh.modifier;
		const std::uint32_t fresh_ucid = fresh.entity.id();
		sim.add_npc(std::move(fresh), now, spawn_kind::respawn);
		const npc& placed = *sim.find_npc(fresh_ucid);
		const sc::hook_table* table = sim.m_scripts.creature_table(placed);
		check(chosen != sc::entity_modifier_id{} && table != nullptr && table->instances().size() == 1 &&
		          table->instances().front().entry->id() == static_cast<std::uint16_t>(chosen),
		      "script modifiers: roll_creature picks the modifier and add_npc builds its one instance");
		return check.ok();
	}

	bool world_runtime::self_test_script_flags(hb::shared::db::database& world, map_service& maps)
	{
		namespace sc = scripts;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 3;
		constexpr int slime_id = 1;
		constexpr int ant_id = 4;
		constexpr std::int64_t summoner_character = 3981;
		constexpr std::uint32_t pet_ucid = creature_ucid_base + 39'831;
		constexpr std::uint32_t wild_ucid = creature_ucid_base + 39'832;
		constexpr std::uint32_t boss_pet_ucid = creature_ucid_base + 39'833;
		constexpr std::uint32_t boss_ucid = creature_ucid_base + 39'834;
		constexpr int spot_offset = 2;
		constexpr double now = 60.0;
		constexpr double past_grace = 1.0;

		// Before the rig: the probes count their teardown into it as the rig's runtime dies.
		sc::probe_journal journal;
		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const bool ready = rig.loaded && field.has_value() && rig.creatures.template_of(slime_id) != nullptr &&
		                   rig.creatures.template_of(ant_id) != nullptr;
		check(ready, "script flags: the catalogs load, a map has clear ground, slime and ant exist");
		if (!ready)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const std::int64_t map_id = field->identity.id;
		const hb::shared::game::tile_coord centre = field->centre;
		const auto flagged = [&journal](int creature_id, sc::script_flags flags)
		{
			sc::probe_config made;
			made.creature_ids = {creature_id};
			made.flags = flags;
			made.journal = &journal;
			return made;
		};
		sc::script_registry registry;
		registry.add(sc::make_probe(sc::entity_script_id::probe_first, "probe_entity", flagged(slime_id, {})));
		registry.add(sc::make_probe(sc::behavior_script_id::probe_first, "probe_behavior",
		                            flagged(slime_id, {.boss_mode = false, .summon_use = true})));
		registry.add(sc::make_probe(sc::entity_script_id::probe_second, "probe_boss",
		                            flagged(ant_id, {.boss_mode = true, .summon_use = false})));
		sim.m_scripts.self_test_replace_registry(std::move(registry));

		npc pet = self_test_creature(pet_ucid, map_id, centre.x, centre.y);
		pet.summoner_character_id = summoner_character;
		sim.add_npc(std::move(pet), now);
		sim.add_npc(self_test_creature(wild_ucid, map_id, centre.x + spot_offset, centre.y), now);
		npc boss_pet = self_test_creature(boss_pet_ucid, map_id, centre.x - spot_offset, centre.y);
		boss_pet.creature_id = ant_id;
		boss_pet.summoner_character_id = summoner_character;
		sim.add_npc(std::move(boss_pet), now);
		npc boss = self_test_creature(boss_ucid, map_id, centre.x, centre.y + spot_offset);
		boss.creature_id = ant_id;
		sim.add_npc(std::move(boss), now);

		const npc& summoned = *sim.find_npc(pet_ucid);
		const npc& wild = *sim.find_npc(wild_ucid);
		const npc& summoned_boss = *sim.find_npc(boss_pet_ucid);
		const sc::hook_table* pet_table = sim.m_scripts.creature_table(summoned);
		const sc::hook_table* wild_table = sim.m_scripts.creature_table(wild);
		check(pet_table != nullptr && pet_table->instances().size() == 2 && wild_table != nullptr &&
		          wild_table->instances().size() == 2 && summoned_boss.scripted && summoned_boss.boss_mode,
		      "script flags: a summon runs its type's scripts as a wild one does, summon_use or not (HB-0455)");

		npc& boss_placed = *sim.find_npc(boss_ucid);
		npc& wild_placed = *sim.find_npc(wild_ucid);
		static_cast<void>(sim.m_activity.wake(boss_placed, now));
		static_cast<void>(sim.m_activity.wake(wild_placed, now));
		const double later = now + sim.m_creature_tuning.sleep_grace_seconds + past_grace;
		const double grace = sim.m_creature_tuning.sleep_grace_seconds;
		check(boss_placed.boss_mode && !wild_placed.boss_mode &&
		          !creature_activity::may_sleep(boss_placed, later, grace) &&
		          creature_activity::may_sleep(wild_placed, later, grace),
		      "script flags: a woken boss_mode creature stays awake where a plain one may sleep");
		return check.ok();
	}

	bool world_runtime::self_test_summon_owner_side(hb::shared::db::database& world, map_service& maps)
	{
		namespace sc = scripts;
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 3;
		constexpr int slime_id = 1;
		constexpr std::int64_t owner_character = 3991;
		constexpr std::int64_t stranger_character = 3992;
		constexpr std::uint32_t owner_id = 39'910;
		constexpr std::uint32_t pet_ucid = creature_ucid_base + 39'911;
		constexpr std::uint32_t sibling_ucid = creature_ucid_base + 39'912;
		constexpr std::uint32_t stranger_pet_ucid = creature_ucid_base + 39'913;
		constexpr int owner_gap = 1;
		constexpr int spot_offset = 2;
		constexpr int pool_hp = 500;
		constexpr int graze = 1;
		constexpr int sight = 8;
		constexpr double never = 1.0e12;
		constexpr double now = 70.0;

		sc::probe_journal journal;
		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const game::map_data* map = field.has_value() ? maps.map_of(field->identity.id) : nullptr;
		const bool ready = rig.loaded && map != nullptr && rig.creatures.template_of(slime_id) != nullptr;
		check(ready, "summon owner side: the catalogs load, a map has clear ground, slime exists");
		if (!ready)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const game::tile_coord centre = field->centre;
		sim.m_now_seconds = now;
		sim.m_npcs.reserve(3);
		sim.m_clients.reserve(1); // held by reference below

		// A script that picks the owner and always hits back: the world alone must keep the summon off them.
		sc::probe_config turncoat;
		turncoat.creature_ids = {slime_id};
		turncoat.hooks = sc::hook_bit(sc::hook_id::creature_before_engage) |
		                 sc::hook_bit(sc::hook_id::creature_before_retaliate);
		turncoat.retarget_to = owner_id;
		turncoat.flag_to = true;
		turncoat.journal = &journal;
		sc::script_registry registry;
		registry.add(sc::make_probe(sc::entity_script_id::probe_first, "probe_turncoat", std::move(turncoat)));
		sim.m_scripts.self_test_replace_registry(std::move(registry));

		client_session& owner =
			sim.self_test_enter_player(owner_id, owner_character, field->identity, centre.x + owner_gap, centre.y);
		owner.max_hp = pool_hp;
		const auto summon_of = [&](std::uint32_t ucid, std::int64_t summoner, int x) -> npc&
		{
			npc row = self_test_creature(ucid, field->identity.id, x, centre.y);
			row.summoner_character_id = summoner;
			row.entity.set_faction(game::faction::enemy); // hostile to the owner by faction: only the owner rule spares them
			row.next_attack_time = never;
			npc& placed = sim.add_npc(std::move(row), now);
			placed.is_aggressive = true;
			placed.wander_radius = sight;
			placed.aggro_radius = sight;
			placed.max_hp = pool_hp;
			placed.current_hp = pool_hp;
			return placed;
		};
		npc& pet = summon_of(pet_ucid, owner_character, centre.x);
		const npc& sibling = summon_of(sibling_ucid, owner_character, centre.x - spot_offset);
		const npc& stranger_pet = summon_of(stranger_pet_ucid, stranger_character, centre.x + spot_offset);
		check(pet.scripted && sim.owner_side_of(pet, owner_id) && sim.owner_side_of(pet, sibling.entity.id()) &&
		          !sim.owner_side_of(pet, stranger_pet.entity.id()) && !sim.owner_side_of(stranger_pet, owner_id),
		      "summon owner side: the owner and the owner's other summons are its side, a stranger's summon is not");

		const auto reset = [&pet]()
		{
			pet.state = npc::ai_state::wander;
			pet.target_id = 0;
			pet.path.clear();
			pet.path_index = 0;
		};
		// A script-picked target: the owner is refused.
		reset();
		sim.decide_npc(pet, *map, now);
		check(pet.target_id != owner_id, "summon owner side: a script's pick of the owner is refused");

		// The owner's splash, field or status tick carries only the id: the summon does not turn on them.
		reset();
		static_cast<void>(sim.apply_health_delta(pet, -graze, health_source{nullptr, owner_id}, nullptr, now,
		                                         damage_delivery::spell));
		check(pet.target_id != owner_id, "summon owner side: struck by its owner's splash, it never turns on them");
		reset();
		static_cast<void>(sim.apply_health_delta(pet, -graze, struck_by(owner), nullptr, now, damage_delivery::melee));
		check(pet.target_id != owner_id, "summon owner side: struck by its owner directly, it never turns on them");

		// A target already held on the owner's side is dropped at its next decision.
		reset();
		take_target(pet, owner_id);
		sim.decide_npc(pet, *map, now);
		check(pet.target_id != owner_id, "summon owner side: a chase held on the owner is dropped");
		return check.ok();
	}

} // namespace hb::server

#endif // DEF_CLAUDE_TESTING
