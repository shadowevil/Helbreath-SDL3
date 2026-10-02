#include "app.h"

#include "chat_log.h"
#include "combat_config.h"
#include "leveling.h"
#include "pending_entries.h"
#include "persistence.h"
#include "schema_identity.h"
#include "server_services.h"
#include "world_runtime.h"

#include "schema/schema.h"
#include "shared/db/connection.h"
#include "shared/db/database.h"
#include "shared/db/schemas.h"
#include "shared/game/spawn.h"
#include "shared/net/cache_service.h"
#include "shared/net/ports.h"
#include "shared/net/tcp_socket.h"
#include "shared/util/claude_testing.h"
#include "shared/util/config.h"
#include "shared/util/database_config.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"
#include "shared/util/version.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::server
{

	// run()'s helpers: free functions no other file calls, so app.h declares run() alone.
	namespace
	{

		nlohmann::json default_config()
		{
			return {
				{"bind_address", "0.0.0.0"},
				{"port", hb::shared::net::game_server_port},
				{"max_players", 500},
				// the MySQL server and the three schema names; credentials are written on a DEV build only
				{hb::shared::config::database_block_key, hb::shared::config::default_database_block(hb::shared::channel())},
				// internal login <-> world channel port (never client-facing)
				{"interserver_port", hb::shared::net::world_interserver_port},
				// Assets root, the server's own run folder ("." resolves migrations/maps from the working
				// directory - never the client's asset tree).
				{"assets_dir", "."},
				// Combat tunables (pool formulas, hand damage, regen cadence, stat caps) - see combat_config.h.
				{"combat",
				 // Nesting is the parser's: parse_combat_config reads combat.hand.base_damage.{min,max} and
				 // combat.hand.crit_attack_range (plans/cleanup_backlog.md 2a: the dead keys).
				 {{"hand", {{"base_damage", {{"min", 1}, {"max", 5}}}, {"crit_attack_range", 2}}},
				  {"attack_swing_ms", 600},
				  // Flat bonuses on top of rolled hand damage, and how long a slain body lingers.
				  {"dash_flat_bonus", 0},
				  {"critical_flat_bonus", 0},
				  {"corpse_linger_seconds", 1.5},
				  // The least aggro radius, in tiles, an aggressive creature gets whatever its template authors.
				  {"creature_min_sight_range_tiles", 4},
				  // Seconds between a posted creature's tries at a post another body holds.
				  {"creature_post_retry_seconds", 30.0},
				  // Seconds a chase may go without progress before the creature gives up.
				  {"creature_chase_give_up_seconds", 10.0},
				  // Seconds the target it gave up on is not acquired again.
				  {"creature_give_up_ignore_seconds", 30.0},
				  // Pool weights (HP is VIT-major, MP MAG-major, SP Spirit-major) + a per-Level bonus on top.
				  {"max_hp", {{"vit", 3.0}, {"str", 1.8}, {"spi", 1.2}, {"level", 2.0}}},
				  {"max_mp", {{"mag", 3.0}, {"int", 1.0}, {"spi", 1.0}, {"level", 2.0}}},
				  {"max_sp", {{"spi", 3.0}, {"str", 0.5}, {"vit", 1.0}, {"level", 2.0}}},
				  {"hunger_max", 100},
				  // Running spends stamina (1 SP per 2 tiles) and nibbles hunger; a regen tick that restores anything
				  // charges regen_hunger_percent once (plans/cleanup_backlog.md 2a).
				  {"stamina",
				   {{"run_cost_per_tile", 0.5},
				    {"hunger_percent_per_stamina", 0.05},
				    {"regen_hunger_percent", 1.0},
				    {"regen_pause_seconds", 1.5}}},
				  // Per-pool passive regen: a randomized interval + a rolled amount, each scaled by a {stat: share}
				  // weight map summing to 1.0 - "amount" drives how much a tick restores, "interval" how often.
				  {"regen",
				   {{"hp", {{"interval_min_ms", 11000}, {"interval_max_ms", 19000}, {"amount_min", 2}, {"amount_max", 5}, {"amount_bonus_max", 2.0}, {"interval_cut_max", 0.40},
				            {"amount", {{"vit", 1.0}}}, {"interval", {{"vit", 0.5}, {"spi", 0.5}}}}},
				    {"mp", {{"interval_min_ms", 15000}, {"interval_max_ms", 25000}, {"amount_min", 1}, {"amount_max", 3}, {"amount_bonus_max", 2.0}, {"interval_cut_max", 0.40},
				            {"amount", {{"mag", 0.65}, {"spi", 0.25}, {"int", 0.06}, {"level", 0.04}}},
				            {"interval", {{"spi", 0.65}, {"mag", 0.25}, {"int", 0.06}, {"level", 0.04}}}}},
				    {"sp", {{"interval_min_ms", 6000}, {"interval_max_ms", 10000}, {"amount_min", 5}, {"amount_max", 9}, {"amount_bonus_max", 2.0}, {"interval_cut_max", 0.20},
				            {"amount", {{"spi", 1.0}}}, {"interval", {{"spi", 1.0}}}}}}},
				  {"stat_caps", {{"per_stat", 200}, {"total", 560}}},
				  // STR melee-damage scaling + percentage defense mitigation with an 80% hard cap:
				  // mitigation = min(cap, def/(def+k)).
				  {"str_damage_bonus_max", 1.0},
				  {"defense", {{"k", 60}, {"cap", 0.80}}},
				  // The two PvP damage gates, both symmetric (shared/game/relationship.h); creature combat is
				  // untouched by both.
				  {"pvp", {{"traveler_immunity", true}, {"civilian_immunity", true}}},
				  // The criminal brand (combat_config.h criminal_config): retaliation exemption window, brand
				  // gain per kill, whether dying sheds a count.
				  {"criminal",
				   {{"mutual_combat_window_seconds", 300.0}, {"brand_per_kill", 1}, {"decay_on_death", true}}},
				  // Spell-outcome dials the spell catalog has no column for (combat_config.h spell_tuning):
				  // summon caps/lifetime/leash, resurrect HP fraction and consent window.
				  {"spells",
				   {{"summon_max_per_caster", 3},
				    {"summon_default_lifetime_ms", 60000},
				    {"summon_placement_radius_tiles", 3},
				    {"summon_follow_distance_tiles", 2},
				    {"summon_leash_tiles", 12},
				    {"summon_retarget_delay_ms", 1500},
				    {"summon_defends_summoner", true},
				    {"resurrect_hp_fraction", 0.5},
				    {"resurrect_offer_ms", 30000}}}}},
				// Leveling: bracket(L) = base * L^exponent * curve_factor; gained_factor scales exp per kill (1.0 =
				// neutral). Creature exp is stat-derived (migration 0019); see leveling.h.
				{"experience",
				 {{"max_level", 160},
				  {"points_per_level", 3},
				  {"base", 100.0},
				  {"exponent", 0.78},
				  {"curve_factor", 1.0},
				  {"gained_factor", 1.0}}},
				// per_tile_max caps a tile's item stack (a full-tile drop is rejected, never destroyed);
				// owner_protect_ms is the owner-only pickup head-start after a drop.
				{"ground_items",
				 {{"per_tile_max", 12}, {"lifetime_ms", 300000}, {"owner_protect_ms", 15000}, {"inventory_item_max", 50}}},
				// One real-time hour per in-game day, split by day/night percents. Weather rolls per-map goals
				// from the weighted bands and slides toward them by up to max_step_percent per sim tick.
				{"sky",
				 {{"day_cycle_seconds", 3600.0},
				  {"day_percent", 50.0},
				  {"night_percent", 50.0},
				  {"sim_tick_seconds", 5.0},
				  {"max_step_percent", 2.0},
				  {"dwell_min_seconds", 180.0},
				  {"dwell_max_seconds", 600.0},
				  {"clock_push_seconds", 2.0},
				  {"checkpoint_seconds", 30.0},
				  {"cloud_weights", {30.0, 30.0, 25.0, 15.0}},
				  {"weather_weights", {45.0, 20.0, 18.0, 10.0, 7.0}}}},
				// Chat moderation log (plans/completed/chat_system.md phase 8): one JSONL file per UTC day, never
				// read by the game or sent to a player. retention_days <= 0 keeps every file forever.
				{"chat_log",
				 {{"enabled", true},
				  {"directory", std::string(chat_log_default_directory)},
				  {"retention_days", chat_log_default_retention_days},
				  {"compress_rotated", true}}},
			};
		}

#ifdef DEF_CLAUDE_TESTING
		// In-process self-test of spawn validation and reservation (no networking or seeded characters); the
		// preload's read runs against a scripted store here, and against MySQL in the handoff integration test.
		bool run_self_test(map_service& maps, const spell_service& spells, hb::shared::db::database& world,
		                   hb::shared::db::connection& database_connection)
		{
			hb::shared::util::self_test_checks check;

			using namespace hb::shared::game;

			const auto valid = maps.resolve_spawn(starting_map_name, position_use_initial_point,
			                                      position_use_initial_point, default_spawn_direction);
			check(valid.has_value(), "initial-point spawn resolves");
			const map_data* map = maps.map_of(starting_map_name);
			check(map != nullptr, "starting map loaded");
			if (valid.has_value() && map != nullptr)
			{
				check(map->is_walkable(valid->x, valid->y), "resolved spawn is walkable");
			}

			check(!maps.resolve_spawn("nosuchmap", position_use_initial_point, position_use_initial_point,
			                          default_spawn_direction).has_value(),
			      "unknown map rejected");
			check(!maps.resolve_spawn(starting_map_name, 100000, 100000, default_spawn_direction).has_value(),
			      "out-of-bounds spawn rejected");

			if (map != nullptr)
			{
				bool tested_blocked = false;
				for (int y = 0; y < map->height && !tested_blocked; ++y)
				{
					for (int x = 0; x < map->width && !tested_blocked; ++x)
					{
						if (map->is_blocked(x, y))
						{
							check(!maps.resolve_spawn(starting_map_name, x, y, default_spawn_direction).has_value(),
							      "blocked tile spawn rejected");
							tested_blocked = true;
						}
					}
				}
				check(tested_blocked, "found a blocked tile to test");
			}

			// Reservation table.
			pending_entries pending;
			pending_entry first;
			first.ticket = "aaaa";
			first.account_id = 1;
			first.deadline_seconds = 100.0;
			pending_entry second;
			second.ticket = "bbbb";
			second.account_id = 2;
			second.deadline_seconds = 100.0;
			pending.reserve(first);
			pending.reserve(second);
			check(pending.size() == 2 && pending.has_account(1), "two reservations held");

			pending_entry replacement;
			replacement.ticket = "cccc";
			replacement.account_id = 1;
			replacement.deadline_seconds = 100.0;
			pending.reserve(replacement);
			check(pending.size() == 2 && pending.find("aaaa") == nullptr && pending.find("cccc") != nullptr,
			      "re-reserve supersedes same account");

			check(pending.claim("cccc").has_value() && pending.find("cccc") == nullptr && pending.size() == 1,
			      "claim is single-use");
			pending.cancel("bbbb");
			check(pending.size() == 0, "cancel frees a reservation");

			pending_entry expiring;
			expiring.ticket = "dddd";
			expiring.deadline_seconds = 50.0;
			pending.reserve(expiring);
			check(pending.sweep(49.0) == 0 && pending.size() == 1, "sweep keeps unexpired reservations");
			check(pending.sweep(50.0) == 1 && pending.size() == 0, "sweep drops expired reservations");

			// Each check below is pure (no world/map/session needed) and pins a rule whose failure is invisible
			// or misleading in an ordinary play session - see the check's own message for what it verifies.
			check(self_test_combat_config(default_config()["combat"]),
			      "combat config: the default block round-trips and carries no unknown key");
			check(world_runtime::self_test_step_occupancy(), "spell beat occupancy rule");
			check(world_runtime::self_test_move_rate_budget(), "anti-speedhack movement budget");
			check(world_runtime::self_test_roll_group_pick(), "spell outcome roll_group weighted pick");
			check(world_runtime::self_test_multi_strike_footprint(), "spell multi-strike footprint and clip");
			check(world_runtime::self_test_line_splash_footprint(), "spell corridor per-step splash footprint");
			check(world_runtime::self_test_splash_damage_share(), "spell direct-versus-splash damage share");
			check(world_runtime::self_test_speed_composition(), "status speed factor composition");
			// spells.md 4.56.
			check(world_runtime::self_test_aim_tolerance(), "spell aim one-tile target tolerance");
			check(world_runtime::self_test_regen_stat_weighting(), "passive regen stat weight maps");
			// plans/ground_fields.md; the straddle cap and u16 countdown cases repeat a fault spells.md 4.41
			// already shipped once.
			check(world_runtime::self_test_ground_field_rules(), "persistent ground field rules");
			// Poison's damage was invisible until 2026-09-07: broadcast_spell_hit was reachable only from the spell
			// resolver, so a poisoned player's HP fell without a number (see decisions/world-self-test.md).
			check(world_runtime::self_test_status_tick_readout(), "periodic status tick damage readout");
			// spells.md 4.74.
			check(world_runtime::self_test_outcome_magnitude_scaling(), "outcome magnitude scaling: the roll and the tooltip agree");
			check(world_runtime::self_test_status_chain_of_command(), "status chain of command, from field to caster to tick");
			check(world_runtime::self_test_status_tick_sweep_rules(), "status sweep: no movement gate, and the silent floor");
			// spells.md 4.77.
			check(world_runtime::self_test_status_application_aggression(), "status aggression: a harmful status is an attack");
			// spells.md 4.78.
			check(world_runtime::self_test_status_effects_wire(), "status wire: a ticking status carries its magnitude and cadence");
			// spells.md 4.79.
			check(world_runtime::self_test_death_sheds_statuses(), "death sheds every status not flagged to persist through death");
			// spells.md 4.78; found by the SQL agent writing migration 0115 (a sliver of a cast grazed a Burn to 0).
			// (see decisions/world-self-test.md)
			check(world_runtime::self_test_status_magnitude_floor(), "status magnitude floor: a sliver never lands a status at 0");
			// spells.md 4.81.
			check(world_runtime::self_test_status_reapply_strongest(), "strongest reapply: a re-cast keeps the strongest and the longest");
			// spells.md 4.50 items 15, 16, 19.
			check(world_runtime::self_test_status_gate_composition(), "status action gate composition");
			// legacy world 0096, the column separating Hold Person from Paralyze.
			check(world_runtime::self_test_damage_break_rule(), "status breaks-on-damage rule");
			// legacy world 0104. Pins the column-to-cause wiring, not when a cause is raised (a call-site fact nothing
			// guards); breaks_on_cast moved to wind-up 2026-09-08 (decisions/world-self-test.md).
			check(world_runtime::self_test_action_break_rules(), "status breaks-on-cast / breaks-on-attack rules");
			check(world_runtime::self_test_indefinite_status_lifetime(), "indefinite status lifetime and reapply");
			// A summon used to be conjured on the caster's own tile when cast at their own feet.
			// (see decisions/world-self-test.md)
			check(world_runtime::self_test_summon_placement_search(), "summon free-tile placement search");
			// resolve_landing_tile serves every placement path; pinned against the measured incident (user,
			// 2026-09-15): 1000 fresh characters landed on ~26 tiles of one row (decisions/server-tuning.md).
			check(world_runtime::self_test_landing_tile_search(), "player landing-tile occupancy fallback search");
			// service_clients' pre-entry branch had no deadline (found 2026-09-15): a connection that never sent
			// world_enter_request sat in m_clients forever (see decisions/world-self-test.md).
			check(world_runtime::self_test_pre_entry_timeout(), "pre-entry connection watchdog boundary");
			// HB-0151: wyverns killed a level-1 arrival 219 ms after Start, before its client had drawn a frame.
			check(world_runtime::self_test_arrival_grace(), "arrival grace: the window, what ends it, and what never has it");

			// Tested the SPELL's category, not whether the OUTCOME can hurt the caster, so Cancellation's self-cast
			// was skipped under safe mode (user report). (see decisions/world-self-test.md)
			check(world_runtime::self_test_self_harm_rule(), "safe attack mode's self-harm rule");
			// spells.md 4.50 item 22; pinned for TRANSPORT (length, spaces, lowercase ASCII) since a broken
			// jumble could fail the receiving client's own validation.
			check(world_runtime::self_test_chat_jumble(), "confuse language chat scrambler");
			check(world_runtime::self_test_damage_output_composition(spells),
			      "status damage output factor composition");
			// spells.md 4.73b acceptance identity: the model re-keyed a ward and moved a swing's type, and this
			// pins that no player-visible damage number moved.
			check(world_runtime::self_test_damage_type_model(spells), "damage type model acceptance identity");
			// spells.castable_in_no_damage_zone (legacy world 0081) is unreachable in play: no compiled map carries
			// a nodamage tile.
			check(world_runtime::self_test_no_damage_zone_gate(), "spell no-damage-zone gate and its exemption");
			// The poison-cloud bug (spells.md; a ward blocked the damage but let the rider land anyway).
			check(world_runtime::self_test_status_immunity_gate(), "status rider immunity gate and ward composition");
			// spells.md 4.50 item 8; the only state change here that raises the dead off a town spawn.
			check(world_runtime::self_test_resurrect_eligibility(), "resurrection eligibility rule");
			// A resurrected player ran while observers saw a walk: entity::advance() never ticked, so
			// player::can_start refused action changes after death (user, 2026-09-09; decisions/world-self-test.md).
			check(world_runtime::self_test_death_action_lock(), "death action lock and its animation-clock release");
			// The gate refused the right casts but named the wrong stat: Resurrection (INT 100/SPI 200) told an
			// INT-200 character their intelligence was insufficient (found 2026-09-09; decisions/world-self-test.md).
			check(world_runtime::self_test_stat_gate_notice(), "spell cast stat gate notices and their order");
			// plans/completed/magic-shop.md sect. 8: the wire carries one verdict, so a multi-gate refusal's
			// order is the message.
			check(world_runtime::self_test_spell_learn_gate(), "magic shop learn gate refusals and their order");
			check(world_runtime::self_test_spell_shop_wire(), "magic shop messages: sizes, round trips and the row cap");
			// A pet that follows approximately right is the worst failure: an off-by-one heel or a wrongly-trimmed
			// path reads as disinterest, not a bug (user, 2026-09-08; decisions/world-self-test.md).
			check(world_runtime::self_test_summon_follow_rule(), "summon follow distance, path trim and leash");
			check(world_runtime::self_test_summon_target_inheritance(),
			      "summon target inheritance rules and the defence dial");
			// spells.md 4.67: invisibility is a combat escape, so a creature must let go of a target it can no
			// longer see - the bug it replaced survived two reports as "the AI is a bit dumb".
			check(world_runtime::self_test_chase_drop_reasons(), "npc chase drop reasons and their precedence");
			// spells.md 4.50 item 4; the `none` outcome kind was relaxed to unblock one spell and must stay
			// conditional, not re-tightened away.
			check(spell_service::self_test_outcome_validator(), "spell outcome boot validator table");
			// legacy world 0112; spells.md 4.73b, driven with synthetic forests.
			check(spell_service::self_test_aspect_closure(), "damage type model closure, rules and bounds");
			// `spells.element` still reads pre-4.73 codes on purpose - a naive tidy-up deriving display from the
			// column would put Magic Missile back under Lightning.
			check(spell_service::self_test_seeded_aspect_sets(spells), "seeded damage types and spell element sets");
			// The two Illusion wire flags were declared, written and seeded but never copied off the record, so
			// all four Illusion spells landed inert with a clean boot log (nothing observable told the states apart).
			check(hb::shared::net::cache_service::self_test_status_effect_projection(),
			      "status cache row projection and blob round trip");
			// The one cache projection that is a derivation, not a copy - which outcome a description quotes, and
			// (spells.md 4.74) which set a ground-field spell's outcome lives on.
			check(hb::shared::net::cache_service::self_test_spell_tooltip_projection(),
			      "spell tooltip projection, the field payload hop and the blob round trip");
			check(item_service::self_test_unresolved_effects(), "item effect references: 0, known, unknown and negative ids");
			check(world_runtime::self_test_character_presence(), "character presence query: wire, id block and verdict");
			check(world_runtime::self_test_interserver_hello(), "inter-server hb_schema hello: wire, ids and both verdicts");
			check(hb::shared::config::self_test_database_config(), "database config: channel and credential rules");
			check(hb::shared::schema::self_test_failed_begin(database_connection),
			      "database transaction guard: statements refused after a failed begin");
			check(hb::shared::schema::self_test_facade(database_connection),
			      "database facade: writes, reads and multi-row writes by name");
			check(world_runtime::self_test_ground_item_windows(), "ground item whole-second windows and load clamp");
			// db_off_tick P2: the write-behind worker's ordering, batching, replay, refusal and drain rules.
			check(persistence_worker::self_test_queue(), "persistence worker queue, batching and failure policy");
			// HB-0259: the checkpoint is the clock plus one multi-row write of the maps that changed.
			check(sky_service::self_test_checkpoint(), "sky checkpoint: changed maps only, atomic, and a lost map");
			check(world_runtime::self_test_player_write_units(),
			      "write-behind player units: ids, atomic money units, replay, barrier, dirty snapshots");
			// db_off_tick P4: the preload reads the whole character on the writer, in order, for the claim.
			check(world_runtime::self_test_creature_activity(), "creature activity: wake, stay awake, settle, grace, sleep");
			check(world_runtime::self_test_creature_swing_rest(), "creature swing rest: delay less variance, floored, scaled");
			// HB-0265: the sight floor, and a runtime's own decisions - acquiring mid-wander, no walk home.
			check(world_runtime::self_test_creature_sight_floor(),
			      "creature sight floor: aggressive creatures only, at spawn and on reload");
			check(world_runtime::self_test_creature_targeting(world, maps),
			      "creature targeting: acquire mid-wander, the contact-point leash, the leash pull, evade, the walk back");
			// HB-0272: the slow kiter, measured, and a summon's leash to its owner.
			check(world_runtime::self_test_leash_pull(world, maps),
			      "leash pull: a retreating target is not followed in hops; summons unchanged");
			// HB-0273: the leash measures the creature's own travel - what a ranged striker and a walled-off
			// target get.
			check(world_runtime::self_test_leash_reach(world, maps),
			      "leash reach: struck from range, outside and inside the spawn leash");
			// HB-0278: no progress for the give-up window ends a chase as a leash pull.
			check(world_runtime::self_test_chase_give_up(world, maps),
			      "chase give-up: a stuck creature gives up, is pulled and ignores that target; in reach, rooted or a pet it does not");
			// HB-0268: a boot spawns every saved creature again, on a fresh tile of its spawner's area.
			check(world_runtime::self_test_boot_placement(world, maps),
			      "boot placement: a saved creature is rolled onto a fresh tile of its spawn area, its row left to the save cycle");
			// HB-0267: the nearest candidate that passes every filter.
			check(world_runtime::self_test_acquisition_filters(world, maps),
			      "acquisition: a refused nearer candidate does not hide a valid farther one");
			// HB-0274: a posted creature beside its held post.
			check(world_runtime::self_test_posted_creature(world, maps),
			      "posted creature: beside a held post counts as back, with a retry on a timer");
			// HB-0266: fewer searches and cheaper ones, with the same answers.
			check(world_runtime::self_test_chase_replan_rule(), "chase replan: only on a change, a run-out or a block");
			check(world_runtime::self_test_path_search_identity(maps),
			      "path search identity: reused scratch equals the plain search; regions equal reachability");
			// HB-0266: the Debug instrument - read its `creature ai bench` line.
			// middleland is a hunting field (32 spawns, 377 creatures); icebound has ground a chase cannot reach.
			check(world_runtime::self_test_creature_ai_bench(world, maps, "middleland"),
			      "creature ai bench: a hunting field's population hunting seeded players");
			check(world_runtime::self_test_creature_ai_bench(world, maps, "icebound"),
			      "creature ai bench: a map with unreachable ground");
			check(world_runtime::self_test_creature_save_cycle(),
			      "creature save cycle: one gate, map order, skip, the writer's cap and shutdown");
			// HB-0253: the server reloads a changed catalog before any client is sent the new blob.
			check(world_runtime::self_test_content_refresh(),
			      "content reload: a live creature and a held item take the new definition, pools clamped");
			check(world_runtime::self_test_content_reload(world),
			      "content reload: swap before push, a refused reload keeps both sides, an unchanged check is idle");
			check(world_runtime::self_test_async_preload(),
			      "async preload: ordered read, ownership, nothing partial, the claim carries the character");

			// The three models must stay MySQL-ready (plan P3): each message is one reason validate(mysql) refused.
			const std::vector<std::string> mysql_problems = hb::shared::schema::mysql_model_problems();
			for (const std::string& problem : mysql_problems)
			{
				log::error("mysql model problem: {}", problem);
			}
			check(mysql_problems.empty(), "database models validate for the MySQL dialect");

			log::info("world self-test {}", check.ok() ? "PASSED" : "FAILED");
			return check.ok();
		}
#endif

	} // namespace

	int run(const std::vector<std::string_view>& arguments)
	{
		log::info("Helbreath World Server {}", hb::shared::version_string(hb::shared::component::server));
		log::info("source state: {} ({})", hb::shared::commit_sha(),
		          hb::shared::source_clean() ? "clean" : "dirty working tree, build id is a fingerprint");
		// The databases are versioned apart from the servers (.claude/docs/versioning/release_versioning.md),
		// so the release the shipped migrations belong to is worth stating alongside.
		log::info("database release {}", hb::shared::release_version(hb::shared::component::sql));
		// The login server must run the same hb_schema build; the inter-server hello compares this.
		log::info("hb_schema {}", schema_library_hash());

		// An OPERATOR flag (parsed in every build, not a test hook): honoured in DEV only, and hb_schema copies
		// each schema before applying anything (schema/schema.h, destructive_policy).
		bool allow_destructive_schema = false;
		for (std::size_t i = 1; i < arguments.size(); ++i)
		{
			if (arguments[i] == "--allow-destructive-schema")
			{
				allow_destructive_schema = true;
			}
		}

		// "--run-seconds <n>": exit after n seconds. "--self-test": run the in-process checks and exit.
		double run_seconds = 0.0;
		bool self_test = false;
#ifdef DEF_CLAUDE_TESTING
		// "--resave-creatures": every world save writes every creature (the save's full cost, measured).
		bool resave_creatures = false;
		// "--npc-activation-radius <tiles>": measure the tick at another activation radius (0 = the shipped one).
		int npc_activation_radius = 0;
		for (std::size_t i = 1; i < arguments.size(); ++i)
		{
			const std::string_view arg = arguments[i];
			if (arg == "--self-test")
			{
				self_test = true;
			}
			else if (arg == "--run-seconds" && i + 1 < arguments.size())
			{
				run_seconds = std::stod(std::string(arguments[i + 1]));
			}
			else if (arg == "--resave-creatures")
			{
				resave_creatures = true;
			}
			else if (arg == "--npc-activation-radius" && i + 1 < arguments.size())
			{
				npc_activation_radius = std::stoi(std::string(arguments[i + 1]));
			}
		}
#else
		static_cast<void>(self_test);
#endif

		const nlohmann::json config = hb::shared::config::load_or_create(world_config_file_name, default_config());
		const std::filesystem::path assets_dir = config.value("assets_dir", std::string("."));
		const std::optional<hb::shared::db::database_config> database_settings =
			hb::shared::config::load_database_config(config, world_config_file_name);
		if (!database_settings.has_value())
		{
			return 1;
		}

		// The world server ensures world, waits for the login server's player, then ensures gamedata (P4). A
		// self-test boot ensures world alone, so it never waits on a login server.
		hb::shared::schema::side_options schema_options;
		schema_options.assets_dir = assets_dir;
		schema_options.policy = allow_destructive_schema ? hb::shared::schema::destructive_policy::allow_dev_only
		                                                 : hb::shared::schema::destructive_policy::refuse;
		schema_options.world_only = self_test;
		if (allow_destructive_schema)
		{
			log::warning("--allow-destructive-schema: this boot may apply schema changes that lose data "
			             "(DEV only; each schema is copied before any is applied)");
		}
		hb::shared::db::connection database_connection;
		if (!database_connection.open(*database_settings) ||
		    !hb::shared::schema::ensure_world_side(database_connection, schema_options))
		{
			return 1;
		}
		hb::shared::db::database& world = database_connection.view(hb::shared::db::schema_kind::world);

		// Load the active maps the world admits players to, and confirm the starting map's
		// initial point is a valid spawn (the enter-game path uses this same resolution).
		map_service maps;
		if (!maps.load(assets_dir / "maps", world))
		{
			return 1;
		}

		// Each catalog's rows hashed BEFORE it is loaded (HB-0253): the cache check reloads a catalog whose hash
		// has moved since, so an edit landing between the two is picked up by the first check, never missed.
		content_fingerprints loaded_at{};
		std::size_t fingerprint_statements = 0;
		for (const content_group group : all_content_groups)
		{
			loaded_at[content_group_index(group)] = content_reload::fingerprint(world, group, fingerprint_statements);
		}

		// Load the creature templates + their map spawns (the live population is built from these at boot).
		creature_service creatures;
		if (!creatures.load(world))
		{
			return 1;
		}

		// Load the base item definitions + their localized text (the static item catalog a player's owned
		// instances reference by item_id; resolved to a display_id when an inventory is sent to a client).
		item_service items;
		if (!items.load(world))
		{
			return 1;
		}

		// Load the NPC dialogue authoring tables (offerings / greetings / talk tree) - the server's
		// validation copy of what the client receives through the content cache.
		dialogue_service dialogue;
		if (!dialogue.load(world))
		{
			return 1;
		}

		// Load the shop authoring tables (capability flags + buyable listings); an NPC's Shop offering
		// resolves into these at open time (.claude/design/plans/completed/shop-dialog.md).
		shop_service shops;
		if (!shops.load(world))
		{
			return 1;
		}

		// legacy world 0055. The boot validator drops any outcome row missing a reference its kind
		// needs, so a mis-authored spell is caught here rather than at cast time.
		spell_service spells;
		if (!spells.load(world))
		{
			return 1;
		}

		// Load the spell shops (legacy world 0118; .claude/design/plans/completed/magic-shop.md sect. 6). AFTER the spell
		// catalog, because a listing naming a spell the catalog lacks is dropped here rather than offered.
		spell_shop_service spell_shops;
		if (!spell_shops.load(world, spells))
		{
			return 1;
		}
		const auto spawn = maps.resolve_spawn(hb::shared::game::starting_map_name,
		                                      hb::shared::game::position_use_initial_point,
		                                      hb::shared::game::position_use_initial_point,
		                                      hb::shared::game::default_spawn_direction);
		if (spawn.has_value())
		{
			log::info("starting map '{}' initial spawn ({},{}) dir {} is valid",
			          hb::shared::game::starting_map_name, spawn->x, spawn->y, spawn->direction);
		}
		else
		{
			log::warning("starting map '{}' has no valid initial spawn", hb::shared::game::starting_map_name);
		}

		// A self-test boot attached world alone (world_only), so it stops before anything needs player or gamedata.
#ifdef DEF_CLAUDE_TESTING
		if (self_test)
		{
			return run_self_test(maps, spells, world, database_connection) ? 0 : 1;
		}
#endif
		hb::shared::db::database& player = database_connection.view(hb::shared::db::schema_kind::player);
		hb::shared::db::database& gamedata = database_connection.view(hb::shared::db::schema_kind::gamedata);

		// The write-behind worker (db_off_tick P2): its own connection, opened on its own thread once the main
		// connection has ensured all three schemas. Declared before the runtime so it outlives it.
		persistence_settings worker_settings{};
		// The cache recheck's reader (db_off_tick sect. 7): its own connection and thread; hb_world is read-only
		// after boot, so it needs no place in the write order, and no linger.
		persistence_settings reader_settings{};
		reader_settings.name = std::string(persistence_reader_name);
		reader_settings.flush_linger = std::chrono::milliseconds::zero();
		bool recheck_on_writer = false;
#ifdef DEF_CLAUDE_TESTING
		// Measurement only: a Debug world may override the batching knobs to time the crash window, and put the
		// recheck back on the writer to measure what the reader removed.
		if (const auto tuning = config.find("claude_testing_persistence"); tuning != config.end())
		{
			worker_settings.flush_linger = std::chrono::milliseconds{
				tuning->value("flush_linger_ms", static_cast<std::int64_t>(worker_settings.flush_linger.count()))};
			worker_settings.max_ops_per_transaction =
				tuning->value("max_ops_per_transaction", worker_settings.max_ops_per_transaction);
			const std::string anchor =
				tuning->value("linger_anchor", std::string(linger_anchor_name(worker_settings.anchor)));
			const std::optional<linger_anchor> parsed_anchor = linger_anchor_from_name(anchor);
			if (!parsed_anchor.has_value())
			{
				log::error("persistence: TESTING override - unknown linger_anchor '{}' (worker_wake or oldest_unit)",
				           anchor);
				return 1;
			}
			worker_settings.anchor = *parsed_anchor;
			recheck_on_writer = tuning->value("cache_recheck_on_writer", recheck_on_writer);
			log::warning("persistence: TESTING override - linger {} ms, anchor {}, up to {} statement(s) per "
			             "transaction, cache recheck on the {}",
			             worker_settings.flush_linger.count(), linger_anchor_name(worker_settings.anchor),
			             worker_settings.max_ops_per_transaction, recheck_on_writer ? "writer" : "reader");
		}
#endif
		persistence_worker persistence(
			std::make_unique<mysql_persistence_backend>(*database_settings, persistence_writer_name), worker_settings);
		if (!persistence.start())
		{
			return 1;
		}
		persistence_worker cache_reader(
			std::make_unique<mysql_persistence_backend>(*database_settings, persistence_reader_name), reader_settings);
		if (!recheck_on_writer && !cache_reader.start())
		{
			return 1;
		}
		persistence_worker& recheck_worker = recheck_on_writer ? persistence : cache_reader;

		if (!hb::shared::net::tcp_socket::startup())
		{
			log::error("socket startup failed");
			return 1;
		}

		const auto interserver_port =
			config.value("interserver_port", hb::shared::net::world_interserver_port);
		const auto game_port = config.at("port").get<std::uint16_t>();
		const auto max_players = config.at("max_players").get<std::size_t>();
		const auto bind_address = config.at("bind_address").get<std::string>();
		log::info("game server configured: {}:{}", bind_address, game_port);

		const combat_config combat = parse_combat_config(config.value("combat", nlohmann::json::object()));
		const leveling_config leveling = parse_leveling_config(config.value("experience", nlohmann::json::object()));

		// ground-item + inventory tunables (per-tile cap, despawn window, owner head-start, bag cap). Missing
		// keys keep the struct defaults; an absent block yields pure defaults.
		ground_item_config ground;
		if (const auto found = config.find("ground_items"); found != config.end() && found->is_object())
		{
			ground.per_tile_max = found->value("per_tile_max", ground.per_tile_max);
			ground.lifetime_ms = found->value("lifetime_ms", ground.lifetime_ms);
			ground.owner_protect_ms = found->value("owner_protect_ms", ground.owner_protect_ms);
			ground.inventory_item_max = found->value("inventory_item_max", ground.inventory_item_max);
		}

		// the server-owned sky: the global day-night clock + a weather sim per loaded map, resumed
		// from hb_gamedata so restarts (and crashes, via the periodic checkpoint) keep the same sky
		const sky_config sky_settings = parse_sky_config(config.value("sky", nlohmann::json::object()));
		sky_service sky(sky_settings);
		// A map whose teleports lead to exactly one other map is a building, whose weather reference is that
		// map; sky_service resolves the chain transitively (building -> hall -> town).
		const std::vector<map_identity> loaded_maps = maps.loaded_maps();
		std::unordered_map<std::string, std::string> references;
		for (const map_identity& map : loaded_maps)
		{
			const std::vector<std::string> dests = maps.dest_maps_of(map.name);
			if (dests.size() == 1)
			{
				references.emplace(map.name, dests.front());
			}
		}
		log::info("sky: {} building map(s) inherit weather from a reference", references.size());
		sky.load(gamedata, loaded_maps, references);

		// plans/completed/chat_system.md phase 8. Constructed here so it outlives the runtime and its
		// destructor flushes even on an early return.
		chat_log chat(parse_chat_log_config(config.value("chat_log", nlohmann::json::object())));

		world_runtime runtime(world, maps, creatures, items, dialogue, shops, spells, spell_shops, sky, chat,
		                      persistence, recheck_worker, combat, leveling, ground, interserver_port, game_port,
		                      max_players, bind_address);
		runtime.set_content_fingerprints(loaded_at);
		// "sim_report_seconds": the sim report line's period; absent keeps the runtime's default.
		if (const auto report = config.find("sim_report_seconds"); report != config.end() && report->is_number())
		{
			runtime.set_sim_report_interval(report->get<double>());
		}
#ifdef DEF_CLAUDE_TESTING
		runtime.set_resave_every_creature(resave_creatures);
		if (npc_activation_radius > 0)
		{
			log::warning("world: TESTING override - creature activation radius {} tile(s)", npc_activation_radius);
			runtime.set_npc_activation_radius(npc_activation_radius);
		}
#endif
		const int code = runtime.run(player, gamedata, run_seconds);

		hb::shared::net::tcp_socket::shutdown();
		return code;
	}

} // namespace hb::server
