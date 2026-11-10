#include "world_runtime.h"

#include "chat_commands/cmd_god.h"
#include "shared/game/chat_command_parse.h"
#include "shared/util/self_test.h"

#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// HB-0724: god mode (/god for a GM, agent_flag_god for a bot) - no harm lands and no creature hunts the player.
// Debug builds only. Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	bool world_runtime::self_test_god_mode(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 4;
		constexpr std::uint32_t god_id = 0x7F000171;
		constexpr std::int64_t god_character = 9171;
		constexpr std::uint32_t shooter_id = 0x7F000172;
		constexpr std::int64_t shooter_character = 9172;
		constexpr std::uint32_t foe_ucid = creature_ucid_base + 171;
		constexpr std::uint32_t summon_ucid = creature_ucid_base + 172;
		constexpr std::uint32_t absent_caster = creature_ucid_base + 173; // no such creature: a caster already reaped
		constexpr std::uint32_t beat_cast_id = 9701;
		constexpr std::uint32_t test_field_id = 9702;
		constexpr int shooter_east = 2; // the shooter two tiles east, the foe one tile south, the summon one north
		constexpr int pool_hp = 100000; // outlasts every blow until the last scene kills on purpose
		constexpr int blow = 7;
		constexpr int arrow_raw = 9;
		constexpr int poison_magnitude = 5;
		constexpr double poison_seconds = 30.0;
		constexpr int poison_ms = 30000;
		constexpr double just_after = 0.001;
		constexpr double settle_seconds = 5.0; // past every beat of a swing's impact
		constexpr int melee_reach = 1;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		check(rig.loaded && found_field.has_value(), "god mode: the catalogs load and a map has clear ground");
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
		check(ready, "god mode: hb_world holds a periodic poison and the test ground allows damage");
		if (!ready)
		{
			return check.ok();
		}

		world_runtime& sim = *rig.sim;
		sim.m_clients.reserve(2); // both sessions are held by reference below
		client_session& god = sim.self_test_enter_player(god_id, god_character, found_field->identity, centre.x,
		                                                 centre.y);
		client_session& shooter = sim.self_test_enter_player(shooter_id, shooter_character, found_field->identity,
		                                                     centre.x + shooter_east, centre.y);
		god.max_hp = pool_hp;
		god.current_hp = pool_hp;
		shooter.max_hp = pool_hp;
		shooter.current_hp = pool_hp;
		npc foe_row = self_test_creature(foe_ucid, map_id, centre.x, centre.y + 1);
		foe_row.entity.set_faction(game::faction::enemy);
		foe_row.is_aggressive = true;
		foe_row.max_hp = pool_hp;
		foe_row.current_hp = pool_hp;
		foe_row.damage_min = blow;
		foe_row.damage_max = blow;
		npc summon_row = self_test_creature(summon_ucid, map_id, centre.x, centre.y - 1);
		summon_row.entity.set_faction(game::faction::enemy);
		summon_row.summoner_character_id = shooter_character; // the shooter's summon, defending it
		summon_row.max_hp = pool_hp;
		summon_row.current_hp = pool_hp;
		double at = 1000.0;
		sim.add_npc(std::move(foe_row), at);
		sim.add_npc(std::move(summon_row), at);
		npc& foe = *sim.find_npc(foe_ucid); // looked up after every add: add_npc may move the roster
		npc& summon = *sim.find_npc(summon_ucid);

		// Every damage path, each returning the hp the god player lost.
		spell_outcome_def burst;
		burst.ordinal = 1;
		burst.kind = static_cast<int>(game::outcome_kind::damage);
		burst.magnitude_min = blow;
		burst.magnitude_max = blow;
		pending_cast beat_cast;
		beat_cast.cast_id = beat_cast_id;
		beat_cast.caster_id = absent_caster;
		beat_cast.kind = caster_kind::creature;
		beat_cast.target_rule = cast_target_rule::everyone;
		beat_cast.map_id = map_id;
		beat_cast.spell.category = static_cast<int>(game::spell_category::offensive);
		beat_cast.spell.outcomes.push_back(burst);
		scheduled_application on_god;
		on_god.tile_x = god.entity.tile_x();
		on_god.tile_y = god.entity.tile_y();
		pending_arrow arrow;
		arrow.attacker_id = shooter_id;
		arrow.target_id = god_id;
		arrow.map_id = map_id;
		arrow.raw_damage = arrow_raw;
		ground_field field;
		field.field_id = test_field_id;
		field.caster_id = absent_caster;
		field.map_id = map_id;
		std::string field_notes;
		int notes_kept = 0;
		int notes_dropped = 0;
		const std::string field_label = "god mode field";
		const double poison_tick = status_tick_seconds_of(poison->default_tick_ms);

		struct taken_by_path
		{
			int funnel = 0;
			int spell = 0;
			int arrow = 0;
			int field = 0;
			int tick = 0;
			int creature = 0;
		};
		const auto strike_every_path = [&]()
		{
			taken_by_path taken;
			const auto lost = [&](auto&& strike)
			{
				const int before = god.current_hp;
				strike();
				return before - god.current_hp;
			};
			taken.funnel = lost([&]()
			{
				static_cast<void>(
					sim.apply_health_delta(god, -blow, health_source{}, nullptr, at, damage_delivery::melee));
			});
			taken.spell = lost([&]() { sim.apply_spell_beat(beat_cast, on_god, nullptr, at); });
			taken.arrow = lost([&]() { sim.land_arrow(arrow, at); });
			taken.field = lost([&]()
			{
				sim.resolve_field_damage_outcome(field, nullptr, &god, nullptr, god_id, true, field_label, burst, false,
				                                 at, field_notes, notes_kept, notes_dropped);
			});
			taken.tick = lost([&]()
			{
				god.statuses.clear();
				god.statuses.push_back(fresh_active_status(poison->id, poison_magnitude, at + poison_seconds,
				                                           poison_tick, status_source{}, at));
				at += poison_tick + just_after;
				sim.tick_status_effects(at);
			});
			taken.creature = lost([&]()
			{
				at += settle_seconds;
				creature_victim struck;
				struck.player = &god;
				sim.creature_strike(foe, struck, at, melee_reach, attack_type_basic, false);
				sim.resolve_pending_swings(at + settle_seconds);
			});
			god.statuses.clear();
			return taken;
		};
		const auto describe = [](const taken_by_path& taken)
		{
			return std::format("funnel {}, spell {}, arrow {}, field {}, tick {}, creature {}", taken.funnel, taken.spell,
			                   taken.arrow, taken.field, taken.tick, taken.creature);
		};

		// 1. THE COMMAND: off at enter; /god --on, /god --off and a bare toggle, any other word refused, an absent caller
		// failed. /god [state:boolean] as hb_world defines it (0129); the shared parser judges the word, as dispatch does.
		check(sim.gm_god_of(god_character) == std::optional<bool>{false} && !in_god_mode(god),
		      "god mode: off at world enter");
		chat_commands::cmd_god command;
		chat_commands::chat_command_context god_context{sim, god_character, 0, game::gm_role_level, "god"};
		game::chat_command_def god_def;
		god_def.id = static_cast<std::uint16_t>(chat_commands::chat_command_id::god);
		god_def.invoker = "god";
		god_def.role_level = game::gm_role_level;
		god_def.parameters.push_back(game::chat_command_parameter_def{
			0, game::chat_value_kind::boolean, true, game::gm_role_level, "chatcmd.god.param.state", ""});
		const auto run = [&command, &god_def](chat_commands::chat_command_context& context,
		                                      std::vector<std::string> words)
		{
			std::vector<game::parsed_argument> args;
			const game::chat_command_parse_result parsed =
				game::validate_chat_command(words, god_def, game::gm_role_level, args);
			if (parsed.code != net::chat_command_notice::ok)
			{
				chat_commands::chat_command_result refused;
				refused.code = parsed.code;
				refused.args = parsed.notice_arguments;
				return refused;
			}
			return command.execute(context, args);
		};
		const auto replied = [](const chat_commands::chat_command_result& result, std::string_view key)
		{
			return result.code == net::chat_command_notice::ok &&
			       result.args == std::vector<std::string>{std::string(key)};
		};
		constexpr std::string_view on_key = "chatcmd.god.on";
		constexpr std::string_view off_key = "chatcmd.god.off";
		const chat_commands::chat_command_result said_on = run(god_context, {"--On"});
		const bool on_held = in_god_mode(god);
		const chat_commands::chat_command_result said_off = run(god_context, {"--OFF"});
		const bool off_held = !in_god_mode(god);
		const chat_commands::chat_command_result toggled = run(god_context, {});
		const bool toggled_on = in_god_mode(god);
		const chat_commands::chat_command_result toggled_back = run(god_context, {});
		const bool toggled_off = !in_god_mode(god);
		const chat_commands::chat_command_result bad = run(god_context, {"--maybe"});
		check(replied(said_on, on_key) && on_held && replied(said_off, off_key) && off_held &&
		          replied(toggled, on_key) && toggled_on && replied(toggled_back, off_key) && toggled_off &&
		          bad.code == net::chat_command_notice::bad_value && !in_god_mode(god),
		      "god mode: /god --On and /god --OFF set it, a bare /god toggles, an unknown flag is bad_value and "
		      "changes nothing");
		chat_commands::chat_command_context absent{sim, 0, 0, game::gm_role_level, "nobody"};
		check(command.execute(absent, {}).code == net::chat_command_notice::command_failed &&
		          !sim.set_gm_god(0, true).has_value(),
		      "god mode: a caller no longer in the world fails without a change");
		check(replied(run(god_context, {"--on"}), on_key) && in_god_mode(god),
		      "god mode: /god --on again for the scenes below");

		// 2. EVERY DAMAGE PATH lands as zero.
		const taken_by_path godly = strike_every_path();
		check(godly.funnel == 0 && godly.spell == 0 && godly.arrow == 0 && godly.field == 0 && godly.tick == 0 &&
		          godly.creature == 0 && god.current_hp == pool_hp && !god.dead,
		      std::format("god mode: every damage path takes nothing ({})", describe(godly)));

		// 3. AN AFFLICTION still lands; only its damage is refused.
		const bool afflicted = sim.apply_status(carrier_of(god), god.statuses, *poison, poison_magnitude, poison_ms,
		                                        poison->default_tick_ms, status_source{}, at);
		check(afflicted && !god.statuses.empty(), "god mode: a harmful status still lands on the god player");
		god.statuses.clear();

		// 4. NO CREATURE HUNTS IT: no prey pick even as the aggressor, no strike readiness, no retaliation, no summon.
		prey_terms terms = sim.prey_terms_of(foe, nullptr, at);
		terms.leash_tiles = creature_template::chase_unlimited;
		terms.aggressor_id = god_id;
		take_target(foe, god_id);
		const bool strike_ready = sim.creature_victim_of(foe, at).ready;
		foe.target_id = 0;
		foe.state = npc::ai_state::wander;
		static_cast<void>(sim.apply_health_delta(foe, -blow, struck_by(god), nullptr, at, damage_delivery::melee));
		const bool retaliated = foe.target_id == god_id;
		foe.target_id = 0;
		foe.state = npc::ai_state::wander;
		sim.summons_engage(shooter, god_id, true, at);
		const bool summon_set = summon.target_id == god_id;
		check(!sim.player_is_prey(foe, god, terms) && !strike_ready && !retaliated && !summon_set,
		      std::format("god mode: no prey pick, strike, retaliation or summon defence (prey {}, strike {}, "
		                  "retaliate {}, summon {})",
		                  sim.player_is_prey(foe, god, terms), strike_ready, retaliated, summon_set));

		// 5. TURNING IT ON DROPS A CHASE already under way, through the chase-drop on its next decision.
		check(sim.set_gm_god(god_character, false) == std::optional<bool>{false}, "god mode: /god --off clears it");
		take_target(foe, god_id);
		foe.next_decision_time = at + settle_seconds;
		sim.m_now_seconds = at;
		static_cast<void>(sim.set_gm_god(god_character, true));
		const bool decision_due = foe.next_decision_time <= at;
		sim.decide_npc(foe, *field_map, at);
		// Let go of the god player; the same decision may take other prey (the shooter beside it), which is fine.
		check(decision_due && foe.target_id != god_id,
		      std::format("god mode: on makes a chasing creature decide at once ({}) and let go (target now {})",
		                  decision_due, foe.target_id));
		foe.target_id = 0;
		foe.state = npc::ai_state::wander;

		// 6. THE BACKSTOP: a death that reaches kill_player around the funnel (here at 0 hp) is refused, at 1 hp.
		constexpr int backstop_floor_hp = 1;
		god.current_hp = 0;
		sim.kill_player(god, at);
		check(!god.dead && god.current_hp == backstop_floor_hp,
		      std::format("god mode: kill_player refuses a god player at 0 hp and leaves {} (the backstop)",
		                  god.current_hp));
		// An existing corpse is left as it is: no hp raised, still dead.
		god.dead = true;
		god.current_hp = 0;
		sim.kill_player(god, at);
		check(god.dead && god.current_hp == 0, "god mode: kill_player on a god player already dead changes nothing");
		god.dead = false;
		god.current_hp = pool_hp;

		// 7. A LETHAL REQUEST through the debug kill takes nothing.
		sim.handle_debug_kill(god, net::debug_kill_request{}, at);
		check(!god.dead && god.current_hp == pool_hp, "god mode: a lethal debug kill takes nothing");

		// 8. OFF RESTORES: every path takes hp again, and the creature rules hunt it again.
		static_cast<void>(sim.set_gm_god(god_character, false));
		god.current_hp = pool_hp;
		const taken_by_path mortal = strike_every_path();
		check(mortal.funnel > 0 && mortal.spell > 0 && mortal.arrow > 0 && mortal.field > 0 && mortal.tick > 0 &&
		          mortal.creature > 0,
		      std::format("god mode: off, every damage path takes hp again ({})", describe(mortal)));
		take_target(foe, god_id);
		const bool strike_ready_again = sim.creature_victim_of(foe, at).ready;
		foe.target_id = 0;
		foe.state = npc::ai_state::wander;
		static_cast<void>(sim.apply_health_delta(foe, -blow, struck_by(god), nullptr, at, damage_delivery::melee));
		const bool retaliates_again = foe.target_id == god_id;
		sim.summons_engage(shooter, god_id, true, at);
		const bool summon_again = summon.target_id == god_id;
		check(sim.player_is_prey(foe, god, terms) && strike_ready_again && retaliates_again && summon_again,
		      std::format("god mode: off, it is prey, struck, retaliated on and defended against again (prey {}, "
		                  "strike {}, retaliate {}, summon {})",
		                  sim.player_is_prey(foe, god, terms), strike_ready_again, retaliates_again, summon_again));

		// 9. THE BOT BIT: honoured only with bit 0, cleared with it; and the bot's god mode is the same gate.
		sim.handle_agent_flags(shooter, net::agent_flags{net::agent_flag_god});
		const bool god_without_bot = in_god_mode(shooter);
		constexpr std::uint8_t bot_and_god = net::agent_flag_bot | net::agent_flag_god;
		sim.handle_agent_flags(shooter, net::agent_flags{bot_and_god});
		const bool bot_god = shooter.bot && in_god_mode(shooter) && !shooter.gm_god;
		const int shooter_before = shooter.current_hp;
		static_cast<void>(
			sim.apply_health_delta(shooter, -blow, health_source{}, nullptr, at, damage_delivery::melee));
		const bool bot_spared = shooter.current_hp == shooter_before;
		// /god --off on a session the bot bit holds in god mode answers what is in force: still on.
		chat_commands::chat_command_context bot_context{sim, shooter_character, 0, game::gm_role_level, "bot"};
		const bool off_told_on = replied(run(bot_context, {"--off"}), on_key) && in_god_mode(shooter);
		check(off_told_on, "god mode: /god --off while the bot bit holds god mode replies that it is still on");
		sim.handle_agent_flags(shooter, net::agent_flags{net::agent_flag_god});
		const bool cleared_with_bot = !shooter.bot && !in_god_mode(shooter);
		check(!god_without_bot && bot_god && bot_spared && cleared_with_bot,
		      std::format("god mode: the bot bit needs bit 0 ({}), holds with it ({}, spared {}), clears with it ({})",
		                  !god_without_bot, bot_god, bot_spared, cleared_with_bot));

		// 10. OFF, the lethal debug kill kills.
		sim.handle_debug_kill(god, net::debug_kill_request{}, at);
		check(god.dead, "god mode: off, a lethal debug kill kills");
		return check.ok();
	}

} // namespace hb::server

#endif // DEF_CLAUDE_TESTING
