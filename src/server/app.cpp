#include "app.h"

#include "chat_log.h"
#include "combat_config.h"
#include "creature_service.h"
#include "dialogue_service.h"
#include "leveling.h"
#include "map_service.h"
#include "pending_entries.h"
#include "reference_sweep.h"
#include "shop_service.h"
#include "spell_service.h"
#include "spell_shop_service.h"
#include "sky_service.h"
#include "world_runtime.h"

#include "shared/db/database.h"
#include "shared/db/schemas.h"
#include "shared/game/spawn.h"
#include "shared/net/cache_service.h"
#include "shared/net/ports.h"
#include "shared/net/tcp_socket.h"
#include "shared/util/claude_testing.h"
#include "shared/util/config.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"
#include "shared/util/version.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::server
{
	namespace
	{

		nlohmann::json default_config()
		{
			return {
				{"bind_address", "0.0.0.0"},
				{"port", hb::shared::net::game_server_port},
				{"max_players", 500},
				// both servers run from one server folder and share data/ inside it
				{"databases",
				 {{"player", "data/player.db"},
				  {"gamedata", "data/gamedata.db"},
				  {"world", "data/world.db"}}},
				// internal login <-> world channel port (never client-facing)
				{"interserver_port", hb::shared::net::world_interserver_port},
				// assets root: the server's OWN run folder. The deploy gives bin/server its own db
				// migrations (<assets_dir>/db/<name>/) and its own maps copy (<assets_dir>/maps/, .map
				// only); "." resolves them from the working directory - never the client's asset tree.
				{"assets_dir", "."},
				// combat tunables (pool formulas, hand damage, regen cadence, stat caps) - see combat_config.h.
				// pool formulas are float-weighted optional terms; defaults mirror the verified original.
				{"combat",
				 // bare-hand damage roll + the critical's reach. THE NESTING IS THE PARSER'S: parse_combat_config
				 // reads combat.hand.base_damage.{min,max} and combat.hand.crit_attack_range. A flat
				 // `hand_damage: {min, max}` lived here until 2026-09-08 and was the SECOND dead key in this
				 // function (see attack_swing_ms below) - it validated, it looked configured, and nothing ever
				 // read it. Both values equal the C++ fallback, so correcting the shape moved nothing.
				 {{"hand", {{"base_damage", {{"min", 1}, {"max", 5}}}, {"crit_attack_range", 2}}},
				  // A DEAD KEY LIVED HERE: `attack_cooldown_ms`, 1000, which parse_combat_config never read - it
				  // reads `attack_swing_ms` and always has. A fresh worldserver.json therefore shipped a swing
				  // speed that looked configured and was not, and editing it did nothing at all. The value written
				  // here is the one the C++ fallback already produced (combat_config.h), so nothing moves; the key
				  // simply now means what it says. This is the bug 0018 pattern in a config file.
				  {"attack_swing_ms", 600},
				  // flat bonuses added on top of the rolled hand damage, and how long a slain body lingers before
				  // the server retires it. All three are read by parse_combat_config and none of them appeared in
				  // this block until 2026-09-08, so a fresh worldserver.json gave an operator no way to find them.
				  {"dash_flat_bonus", 0},
				  {"critical_flat_bonus", 0},
				  {"corpse_linger_seconds", 1.5},
				  // pool weights (HP is VIT-major, MP MAG-major, SP Spirit-major) + a per-Level bonus on top.
				  {"max_hp", {{"vit", 3.0}, {"str", 1.8}, {"spi", 1.2}, {"level", 2.0}}},
				  {"max_mp", {{"mag", 3.0}, {"int", 1.0}, {"spi", 1.0}, {"level", 2.0}}},
				  {"max_sp", {{"spi", 3.0}, {"str", 0.5}, {"vit", 1.0}, {"level", 2.0}}},
				  {"hunger_max", 100},
				  // running spends stamina (1 SP per 2 tiles) and each spent SP nibbles hunger (1% per 20 SP); a
				  // passive-regen tick that restores anything charges regen_hunger_percent once, and SP regen
				  // pauses regen_pause_seconds after a running step. Tune the whole run/hunger economy here.
				  //
				  // hunger_percent_per_stamina READ 0.1 HERE until 2026-09-08 while combat_config.h's fallback said
				  // 0.05 - halved when passive regen also began charging hunger. combat_config.h is canon (it is
				  // what the live worldserver.json carries and what has been played); this block was simply never
				  // updated, so a server started with NO config file burned hunger at twice the documented rate.
				  {"stamina",
				   {{"run_cost_per_tile", 0.5},
				    {"hunger_percent_per_stamina", 0.05},
				    {"regen_hunger_percent", 1.0},
				    {"regen_pause_seconds", 1.5}}},
				  // per-pool passive regen: a randomized interval + a rolled amount, each scaled by a {stat: share}
				  // weight map - "amount" says who drives HOW MUCH a tick restores, "interval" who drives HOW OFTEN
				  // one fires. Same vocabulary as max_hp/max_mp above, but the shares multiply each stat's 0..1 ramp
				  // (base floor -> stat cap; level ramps 1 -> max_level) and SUM TO 1.0, so each is a percentage of
				  // that axis's cap: MP's amount is MAG 65% / Spirit 25% / the rest INT and level, and its interval is
				  // that map with MAG and Spirit swapped - Spirit is the frequency stat. HP and SP carry the shares
				  // that reproduce their pre-map behaviour exactly (HP's cut cap is doubled because the cut used to be
				  // applied once per stat; SP has one stat, so its cap is not). SP regenerates only while not running.
				  {"regen",
				   {{"hp", {{"interval_min_ms", 11000}, {"interval_max_ms", 19000}, {"amount_min", 2}, {"amount_max", 5}, {"amount_bonus_max", 2.0}, {"interval_cut_max", 0.40},
				            {"amount", {{"vit", 1.0}}}, {"interval", {{"vit", 0.5}, {"spi", 0.5}}}}},
				    {"mp", {{"interval_min_ms", 15000}, {"interval_max_ms", 25000}, {"amount_min", 1}, {"amount_max", 3}, {"amount_bonus_max", 2.0}, {"interval_cut_max", 0.40},
				            {"amount", {{"mag", 0.65}, {"spi", 0.25}, {"int", 0.06}, {"level", 0.04}}},
				            {"interval", {{"spi", 0.65}, {"mag", 0.25}, {"int", 0.06}, {"level", 0.04}}}}},
				    {"sp", {{"interval_min_ms", 6000}, {"interval_max_ms", 10000}, {"amount_min", 5}, {"amount_max", 9}, {"amount_bonus_max", 2.0}, {"interval_cut_max", 0.20},
				            {"amount", {{"spi", 1.0}}}, {"interval", {{"spi", 1.0}}}}}}},
				  {"stat_caps", {{"per_stat", 200}, {"total", 560}}},
				  // STR melee-damage scaling (+100% of the roll at max STR) + percentage defense mitigation with an
				  // 80% hard cap: mitigation = min(cap, def/(def+k)); tweak the cap/k here without a rebuild.
				  {"str_damage_bonus_max", 1.0},
				  {"defense", {{"k", 60}, {"cap", 0.80}}},
				  // the two player-vs-player damage gates, both SYMMETRIC (see shared/game/relationship.h):
				  // a traveler neither attacks nor is attacked by a player, and a civilian neither deals nor
				  // takes damage from an enemy-faction player (a criminal is exempt - an open target is open
				  // to everyone). Creature combat is untouched by both.
				  {"pvp", {{"traveler_immunity", true}, {"civilian_immunity", true}}},
				  // the criminal brand (combat_config.h criminal_config, which already said "Authored in
				  // worldserver.json combat.criminal" while this block never wrote it): how long a PvP aggression
				  // mark exempts a retaliator, how far one branded kill moves the counter, and whether dying sheds
				  // a count. Every value here is the sourced default the parser already used.
				  {"criminal",
				   {{"mutual_combat_window_seconds", 300.0}, {"brand_per_kill", 1}, {"decay_on_death", true}}},
				  // spell-outcome dials the spell catalog has no column for (see combat_config.h spell_tuning):
				  // how many summons one caster may hold and how long an un-authored one lasts, and what fraction
				  // of max HP a resurrected player stands up with plus how long the consent prompt stands. Each was
				  // a C++ constant until 2026-09-08 and each answers "could this be a balance dial?" with yes.
				  // The three summon PET dials joined them on 2026-09-08: how closely a summon heels, how far from
				  // its summoner it will chase before breaking off, and the floor between two inherited targets -
				  // plus the one switch, whether it also defends the summoner (the half the user did not name).
				  // summon_placement_radius_tiles joined them the same day: how far the conjuring search looks for
				  // a free tile before it refuses. What counts as FREE is correctness and is not a key here.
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
				// leveling: a smooth power curve bracket(L) = base * L^exponent * curve_factor (per-level requirement)
				// + a separate reward multiplier. curve_factor scales the requirement, gained_factor the exp per kill -
				// both 1.0 = neutral. Per-creature exp is now DERIVED FROM STATS and authored in world.db (effort-to-kill,
				// sqrt-compressed; see migration 0019_stat_derived_experience), so the factors stay at 1.0; nudge them
				// only for a quick global grind tweak without re-authoring. The curve: level 1->2 ~100, 19->20 ~1000
				// (exponent log(10)/log(19) ~= 0.78). See leveling.h / working/reference/historical/docs/plans/leveling-and-experience.md.
				{"experience",
				 {{"max_level", 160},
				  {"points_per_level", 3},
				  {"base", 100.0},
				  {"exponent", 0.78},
				  {"curve_factor", 1.0},
				  {"gained_factor", 1.0}}},
				// ground items + inventory: per_tile_max caps a tile's item stack (a drop onto a full tile is
				// rejected, never destroyed); lifetime_ms is the despawn window; owner_protect_ms is the owner-only
				// pickup head-start after a drop; inventory_item_max is the bag capacity (the pickup cap).
				{"ground_items",
				 {{"per_tile_max", 12}, {"lifetime_ms", 300000}, {"owner_protect_ms", 15000}, {"inventory_item_max", 50}}},
				// the sky: one real-time hour per in-game day, split by the day/night percents (summing past
				// 100 keeps the higher and culls the lower; day wins ties). Weather rolls per-map goals from
				// the weighted bands (raise a weight for more of that sky) and slides toward them by up to
				// max_step_percent per sim tick, resting dwell_min..max seconds at each reached goal.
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
				// the chat moderation log (.claude/design/plans/completed/chat_system.md phase 8): one JSONL file per UTC day
				// under directory/, gzipped when the day rolls. NEVER read by the game and never sent to a
				// player. retention_days is the PRIVACY control and lives here, not in the code, so an operator
				// can move it without a rebuild; 0 or less keeps every file forever. enabled = false turns the
				// whole record off.
				{"chat_log",
				 {{"enabled", true},
				  {"directory", std::string(chat_log_default_directory)},
				  {"retention_days", chat_log_default_retention_days},
				  {"compress_rotated", true}}},
			};
		}

#ifdef DEF_CLAUDE_TESTING
		// In-process self-test of the spawn-validation and reservation logic (no networking, no
		// seeded characters needed). The DB-backed preload path is exercised end-to-end by the
		// handoff integration test instead.
		bool run_self_test(const map_service& maps, const spell_service& spells)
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

			// The spell beat's occupancy rule (spells.md 4.4b). It needs no world, no map and no session - it is
			// arithmetic over a step window - so it belongs in the no-networking self-test rather than in a play
			// session. It logs its own ok/FAIL lines in the same shape, so the verify script's grep covers it too.
			check(world_runtime::self_test_step_occupancy(), "spell beat occupancy rule");

			// The anti-speedhack movement budget. Pure - a budget, a floor and a list of arrival times - and the
			// one gate here that has already been observed refusing an honest player: it pulls in two directions
			// at once (hold a cheat to a rate, do not punish a client whose steps ARRIVED bunched) and both
			// failures are silent from inside the game. See self_test_move_rate_budget's own comment.
			check(world_runtime::self_test_move_rate_budget(), "anti-speedhack movement budget");

			// The weighted pick-one behind Create Food (spell_outcomes.roll_group / roll_weight). Also pure - a
			// ticket walked over a member list - and also a rule whose failure mode is a plausible-looking skew
			// rather than a crash, which is exactly what a boundary test catches and a play session does not.
			check(world_runtime::self_test_roll_group_pick(), "spell outcome roll_group weighted pick");

			// Multi-strike's footprint rules (spell_outcomes.strike_count / scatter_radius). Pure geometry over a
			// strike list, so it belongs here rather than in a play session - and its two failure modes are a spell
			// that damages a slightly wrong area and a volley worth less than it should be, neither of which looks
			// like a fault from inside the game.
			check(world_runtime::self_test_multi_strike_footprint(), "spell multi-strike footprint and clip");

			// The corridor's per-step footprint (spell_outcomes.radius on a line target). Pure geometry again, and
			// again the failures are ones a play session absorbs rather than reports: a splash of 0 that no longer
			// reproduces the old tiles in the old order moves every line spell at once, and a splash ADDED to the
			// 1999 plus instead of unioned with it doubles the damage on the corridor's spine - which reads in play
			// as a spell that hits slightly harder than expected, not as a bug.
			check(world_runtime::self_test_line_splash_footprint(), "spell corridor per-step splash footprint");

			// The direct-versus-splash arithmetic (spell_outcomes.splash_damage_pct). Pure, and it is the one rule
			// in this batch whose failures are invisible in BOTH directions: a 100 that stopped being the exact
			// identity would move every seeded spell at once and read as "the numbers feel different", while a
			// non-zero percentage rounding a small roll down to 0 would read as "there is no splash damage" -
			// which is the report this column was added to answer, arriving back wearing a smaller hat.
			check(world_runtime::self_test_splash_damage_share(), "spell direct-versus-splash damage share");

			// How several statuses compose into one pace (status_effects.speed_modifier_factor). Pure arithmetic,
			// and the only rule here that a play session cannot reach AT ALL: one status authors the column today
			// and the same status never applies twice, so every composed case needs a second authored status that
			// does not exist yet. Its failure modes are also the quietest in the batch - a slow that ties instead
			// of compounding, a haste silently clipped back to normal, or the 0.25 floor rounding ordinary
			// stacking up to itself: every one of those looks like a correctly working game from the inside.
			check(world_runtime::self_test_speed_composition(), "status speed factor composition");

			// The one-tile target tolerance (spells.md 4.56). Pure - four tiles and a range - and it is bounded
			// TRUST of the client, so an off-by-one here is not a bug the game reports: one tile too generous and
			// spells quietly follow a target who ran, one tile too mean and a nameplate click stops landing on
			// anyone walking. Both read as feel rather than as failure, which is why the four decisions and the
			// range re-check are pinned rather than played.
			check(world_runtime::self_test_aim_tolerance(), "spell aim one-tile target tolerance");

			// The passive-regen weight maps (combat.regen.<pool>.amount / .interval). Pure - weight maps, a stat block
			// and two caps - and it is the batch's clearest case of a rule whose failures are all just NUMBERS THAT
			// ARE MERELY CLOSE. "MAG is 65% of MP regen" is a percentage claim, and a bar that fills at 63% or 71% of
			// the intended rate looks exactly like one filling at the right rate; so does level's share doing nothing
			// at all for a character's first ten levels because it was ramped against the stat floor. It also pins the
			// half of the change that is a promise NOT to have done something: HP and SP must come out byte-for-byte
			// what they were before the maps, since neither was asked to move.
			check(world_runtime::self_test_regen_stat_weighting(), "passive regen stat weight maps");

			// Persistent ground fields (.claude/design/plans/ground_fields.md): the placement geometry, the stacking key,
			// the per-sweep straddle cap and the two new wire messages. Every rule here fails INVISIBLY in play,
			// which is the whole reason they are pinned rather than played:
			//
			//   a wall laid ALONG the cast instead of across it is still five tiles of fire that still burns
			//   people, and the client draws its half from the same direction - so the picture and the damage
			//   would describe two different lines with nothing on screen to say so;
			//   field_width read as a HALF-EXTENT makes a 3x3 cloud lay a 7x7, which still looks like a cloud;
			//   the "one per tile" key keyed by spell id instead of group draws ONE flame and ticks TWICE;
			//   the straddle cap keyed by cell instead of field prevents nothing at all;
			//   and age_ms / remaining_ms narrowed back to u16 would report a wrong countdown past ~65 s, which is
			//   the exact fault spells.md 4.41 already shipped once.
			//
			// It also pins the EMPTY beat schedule, which this feature makes a normal case for the first time -
			// and whose failure mode is a malformed message rather than a wrong number.
			check(world_runtime::self_test_ground_field_rules(), "persistent ground field rules");

			// A PERIODIC STATUS TICK'S DAMAGE READOUT. Poison is the first periodic status ever shipped and its
			// damage was invisible until 2026-09-07: broadcast_spell_hit was reachable only from the spell
			// resolver, so a poisoned player's HP fell with no number over their head and the honest conclusion
			// from playing it was that the damage only happened inside the cloud. That is the failure this pins -
			// MISSING FEEDBACK for a mechanic that is working - and it cannot be told apart from a broken mechanic
			// by playing, which is exactly when a self-test earns its place. It also pins the three fields a tick
			// has no natural answer for (cast_id, spell_id, element), each a deliberate zero that would otherwise
			// read to a later reader as something nobody had got round to filling in.
			check(world_runtime::self_test_status_tick_readout(), "periodic status tick damage readout");

			// THE ROLL AND THE TOOLTIP ARE ONE FORMULA (spells.md 4.74). A tooltip showing the reader's own range is only
			// honest if it computes that range with what the server rolls with, and the failure is invisible in play: a
			// book row that understates is believed, and the heal that lands higher reads as a lucky roll.
			check(world_runtime::self_test_outcome_magnitude_scaling(), "outcome magnitude scaling: the roll and the tooltip agree");

			// THE CHAIN OF COMMAND (spells.md 4.74): a status a field applies names the field's caster, its ticks name that
			// caster to the client, and the status records the field, the cast and the spell it came from.
			check(world_runtime::self_test_status_chain_of_command(), "status chain of command, from field to caster to tick");

			// THE STATUS SWEEP'S MISREADABLE RULES (spells.md 4.74): a chasing creature keeps ticking, and a tick at the
			// damage floor pays 0 and says nothing - the pair that made a working poison look as if it had stopped.
			check(world_runtime::self_test_status_tick_sweep_rules(), "status sweep: no movement gate, and the silent floor");

			// A HARMFUL STATUS IS AN ATTACK (spells.md 4.77): an affliction applied to a player records aggression exactly as
			// a blow does, on the cast path and the field path alike, so the victim may answer the caster without a brand.
			check(world_runtime::self_test_status_application_aggression(), "status aggression: a harmful status is an attack");

			// A TICKING STATUS'S STRENGTH RIDES THE WIRE (spells.md 4.78): the applied magnitude and the tick interval reach
			// active_status_entry from the live status, the interval's rounding recovers every authored millisecond, and the
			// message round-trips at nineteen bytes an entry. The client's wave binds {tick_min} / {tick_max} from these two.
			check(world_runtime::self_test_status_effects_wire(), "status wire: a ticking status carries its magnitude and cadence");

			// DEATH SHEDS EVERY STATUS NOT FLAGGED TO PERSIST (spells.md 4.79): through the function both kills call, on each
			// death path by name, with the broadcast that follows round-tripped to exactly the survivors, a corpse refusing
			// their ticks, and a body that stands up holding them.
			check(world_runtime::self_test_death_sheds_statuses(), "death sheds every status not flagged to persist through death");

			// A STATUS THAT AUTHORS A MAGNITUDE NEVER LANDS BELOW 1 (spells.md 4.78; found by the SQL agent writing 0115): a
			// sliver of a cast grazed a Burn to 0, which never ticks, binds no tooltip band, and - through the overwrite -
			// zeroed a poison or burn the target already carried.
			check(world_runtime::self_test_status_magnitude_floor(), "status magnitude floor: a sliver never lands a status at 0");

			// A RE-CAST KEEPS THE STRONGEST AND THE LONGEST (spells.md 4.81): a weaker or shorter re-cast of Poison or Burn no
			// longer lightens the live one, the source and cadence follow the magnitude kept, a re-cast never postpones a due
			// tick, overwrite is untouched, and no code the enum does not name runs as any policy.
			check(world_runtime::self_test_status_reapply_strongest(), "strongest reapply: a re-cast keeps the strongest and the longest");

			// THE FOUR ACTION GATES' COMPOSITION. Hold Person, Paralyze and Inhibition Casting (spells.md 4.50
			// items 15, 16, 19) are entirely DATA on gates that already existed, so the only thing code can get
			// wrong about them is the fold - and a fold that lost a gate would read in play as "paralyze lets you
			// swing sometimes", which a session rationalises as lag. It is also the only way to reach a two-status
			// case at all: none of the three shares an exclusive_group and no seeded pair overlaps.
			check(world_runtime::self_test_status_gate_composition(), "status action gate composition");

			// BREAKS-ON-DAMAGE (world.db 0096), which is the ONE column separating Hold Person from Paralyze - a
			// longer breakable hold from a shorter absolute one. Its harmful case is the one a session sees; the
			// two that go wrong are invisible. A heal that broke a hold would make every healer an accidental
			// Cancellation, and a ZERO delta that broke one would let a player mime a punch to free an ally, since
			// a peace-stance swing and a swing in a no-damage zone both take this path and land nothing.
			check(world_runtime::self_test_damage_break_rule(), "status breaks-on-damage rule");

			// THE TWO ACTION BREAKS (world.db 0104). Invisibility stopped being a 60-second buff and became
			// indefinite, ended only by what its carrier does - so the four break conditions ARE the spell now,
			// and two of them are new columns. Three causes against three near-identical booleans is the shape a
			// copy-paste wires to the wrong one; the result compiles and produces a concealment that ends on the
			// wrong action, which a session experiences as "invisibility is flaky" and rationalises rather than
			// reports. The 3x3 grid is the only thing that can tell the six wrong wirings apart.
			//
			// IT PINS THE WIRING AND NOT THE MOMENT, which is worth knowing before trusting a green line here.
			// When breaks_on_cast moved from the cast SPEND to the WIND-UP (user, 2026-09-08) this test passed
			// unchanged, correctly - status_breaks_on is a pure column-to-cause map and has no opinion about when
			// a cause is raised. The moment is a call-site fact (handle_spell_arm for cast, handle_attack for
			// attack, apply_health_delta for damage) and nothing automated guards it.
			check(world_runtime::self_test_action_break_rules(), "status breaks-on-cast / breaks-on-attack rules");

			// AN UNBOUNDED STATUS, which did not work at all before this change and failed SILENTLY in the worst
			// possible way: the sweep's inline `expires_at <= now` is true for the 0.0 sentinel, so an indefinite
			// status was applied, broadcast, and deleted within one 2 ms poll. Nothing on a client can tell that
			// apart from the spell never landing. The reverse failure is just as quiet - a guard that made every
			// status immortal reads as a generously buffed server - so both directions are pinned, along with the
			// reapply comparison, where the sentinel sorts below every deadline while meaning later than all.
			check(world_runtime::self_test_indefinite_status_lifetime(), "indefinite status lifetime and reapply");

			// WHERE A SUMMON'S BODY IS PLACED. It was conjured on the AIM tile, so casting it at your own feet -
			// the natural way to cast it - put the creature on top of you, which the user hit in live play. The
			// assertion that answers it is that the summoner's own tile is never chosen; the rest of the table is
			// unreachable in play (boxing a caster in needs terrain nobody has authored) and the nearest-first
			// ordering is the property that would degrade quietly rather than break - a wrong ring order still
			// finds a tile, just a needlessly distant one, which reads as a quirk of the spell.
			check(world_runtime::self_test_summon_placement_search(), "summon free-tile placement search");

			// TWO PLAYERS MUST NEVER OCCUPY THE SAME TILE (the user, 2026-09-15: measured against a burst of
			// logins - 1000 fresh characters landed on just 26 tiles of one row, ~38 to a tile, because the
			// starting map's single initial point is shared by every fresh character and nothing checked who was
			// already standing there). resolve_landing_tile is the rule every placement path now shares - world
			// entry, warp/teleport/revive/recall arrival, standing up in place - so this pins the shared search
			// rather than any one caller: land where asked if free, the nearest free tile within radius if not,
			// refuse only if the radius has nothing free either. The packed-row case is pinned against the
			// MEASURED shape of the incident, not a single occupied tile, because that is the case a search that
			// only checked the one destination tile would still fail.
			check(world_runtime::self_test_landing_tile_search(), "player landing-tile occupancy fallback search");

			// A SOCKET THAT NEVER ENTERS HAD NO TIMEOUT (found 2026-09-15): the pre-entry branch of service_clients
			// had no deadline at all, so an accepted world connection that never sent a valid world_enter_request
			// sat in m_clients forever - invisible to population() too, since that only counts entered sessions.
			// pre_entry_timed_out is the pure boundary check behind the fix; pinned here because it must refuse to
			// fire before the deadline (and exactly AT it), refuse to fire once a world_enter_request has landed no
			// matter how stale the accept stamp is left, and - reworked 2026-09-15 from an idle-reset design to this
			// FIXED one at the user's direction - refuse to let any OTHER traffic push the deadline out at all: a
			// socket trickling a byte every 19s stayed open forever under the idle-reset version, which is exactly
			// the gap this fix exists to close.
			check(world_runtime::self_test_pre_entry_timeout(), "pre-entry connection watchdog boundary");

			// SAFE ATTACK MODE'S SELF-SKIP, which shipped testing the wrong question. It asked whether the SPELL
			// was categorised offensive; the question that matters is whether the OUTCOME can hurt the caster.
			// Cancellation is offensive (stripping an enemy's wards must go through attack_permission_of) and its
			// outcomes are all remove_status, so with safe mode defaulting ON every self-cast was skipped
			// silently - the user reported it as "Cancellation still does not allow me to remove my own statuses".
			// A category test is one boolean off a row and cannot be pinned by anything; the per-kind rule can be,
			// and this is it.
			check(world_runtime::self_test_self_harm_rule(), "safe attack mode's self-harm rule");

			// CONFUSE LANGUAGE'S SCRAMBLER (spells.md 4.50 item 22). Pinned for its TRANSPORT properties - same
			// length, spaces in place, lowercase ASCII - because the line has already passed the byte cap and the
			// printable-ASCII gate when it is scrambled, so a jumble that broke either would put a message on the
			// wire that the receiving client's own validation could refuse. The "it actually changed" assertion is
			// the one that says the spell works at all.
			check(world_runtime::self_test_chat_jumble(), "confuse language chat scrambler");

			// BERSERK'S DAMAGE OUTPUT FACTOR, whose failure modes are all numbers that are merely close. The
			// identity at 1.0 is the acceptance test for the read having been added at all: every status seeded
			// today leaves the column at its default, so if a factor of exactly 1.0 is not byte-for-byte the input
			// then every swing and every spell in the game moved on the day this shipped.
			check(world_runtime::self_test_damage_output_composition(spells),
			      "status damage output factor composition");

			// THE 4.73b ACCEPTANCE IDENTITY, over the shipped statuses, every shipped spell and the REAL protection and
			// output walks: Magic Protection and Absolute Magic Protection still reduce every spell and a status tick by
			// exactly their authored share, once; Berserk still multiplies a swing (through `melee` -> `physical`) and
			// reaches no spell; Arrow Protection reaches nothing. The model re-keyed a ward, moved the swing's type and
			// retired the cast floor, and the promise was that no player-visible damage number moved - widening or
			// re-keying a match is exactly the change that breaks that silently.
			check(world_runtime::self_test_damage_type_model(spells), "damage type model acceptance identity");

			// THE NO-DAMAGE-ZONE GATE'S TRUTH TABLE, and specifically the row that never worked:
			// `spells.castable_in_no_damage_zone` was migrated in world.db 0081, seeded on eleven rows, and read
			// by nothing at all. Unreachable in play from both ends - all 79 maps allow damage and no compiled map
			// carries a nodamage tile - so nothing but a self-test can tell the two answers apart.
			check(world_runtime::self_test_no_damage_zone_gate(), "spell no-damage-zone gate and its exemption");

			// THE ONE POINT WHERE A WARD STOPS A STATUS RIDER (the poison-cloud bug, user 2026-09-08). Absolute
			// Magic Protection blocked a Poison Cloud's damage and let its poison rider land anyway, once a second,
			// for 102 hp - every damage line reading IMMUNE while the cloud re-applied the status often enough that
			// it could never expire. Both resolvers had the gap. It is pinned here because it fails in the direction
			// of a PASS: a rider landing on an immune target is indistinguishable from a rider working, and the two
			// halves of the rule - partial wards change NOTHING, a total ward changes everything - can only be told
			// apart by asserting both.
			check(world_runtime::self_test_status_immunity_gate(), "status rider immunity gate and ward composition");

			// RESURRECTION'S ELIGIBILITY RULE (spells.md 4.50 item 8). Every answer it gives is invisible from
			// both ends of the spell: the cast puts a question to somebody ELSE'S client, so a refusal and a
			// prompt that nobody answered look identical to the caster, and a term quietly dropped here would show
			// up as a player standing up somewhere they should not have with nothing anywhere saying why. It is
			// also the gate on the only state change in this server that raises the dead OFF a town spawn - and
			// its "living target" term is what stops the spell being a way to pop a dialog on any player near you.
			// The last assertion pins an ABSENCE: there is no faction term and there must not become one.
			check(world_runtime::self_test_resurrect_eligibility(), "resurrection eligibility rule");

			// THE DEATH ACTION LOCK AND THE CLOCK THAT RELEASES IT (user report 2026-09-09). A resurrected player
			// ran at run cadence while every observer watched a WALK, and only a relog cured it: the server never
			// ticked entity::advance(), so action_finished() was false for the life of the process, player::can_start
			// refused every action change after a death, and is_running() kept reading the dying action - one wire
			// byte, on somebody else's screen, with nothing wrong anywhere in the log. It is pinned here because
			// the failure IS the rule working: a gate that never opens and a gate that correctly refuses are the
			// same function call. The test drives the whole death/revive cycle on a bare `player`, once without the
			// clock and once with it, so the fix is fixed as the CLOCK rather than as a special case in revive.
			check(world_runtime::self_test_death_action_lock(), "death action lock and its animation-clock release");

			// THE CAST GATE'S STAT BACKSTOP AND THE ORDER IT REPORTS IN (2026-09-09). This is a self-test about a
			// SENTENCE, which is unusual here and is the point: the gate always refused the right casts, so the
			// server saw nothing wrong while it told players short on level or SPI that their intelligence was
			// insufficient. Resurrection (INT 100 / SPI 200) turned that from imprecise into absurd - INT 200 was
			// told 200 INT was not enough. The ORDER is pinned as hard as the verdicts because one code fits on
			// the wire: when a character fails two requirements, the order is the whole of what they are told.
			check(world_runtime::self_test_stat_gate_notice(), "spell cast stat gate notices and their order");

			// THE MAGIC SHOP'S LEARN GATE (.claude/design/plans/completed/magic-shop.md sect. 8). Like the cast gate above it is a
			// self-test about which sentence a player reads: the wire carries one spell_learn_result, so when a
			// learn fails several gates the ORDER is the message, and stats-before-gold is a decision. spirit_too_low
			// cannot be reached with today's data at all (Resurrection, the only spirit-gated spell, is not for sale
			// and stops at gate 3), so this is where that refusal is covered.
			check(world_runtime::self_test_spell_learn_gate(), "magic shop learn gate refusals and their order");
			check(world_runtime::self_test_spell_shop_wire(), "magic shop messages: sizes, round trips and the row cap");

			// THE SUMMON'S HEEL AND ITS LEASH ANCHOR (user, 2026-09-08). A pet that follows *approximately* right
			// is the worst failure mode there is: a heel off by one reads as "it follows a bit close", and a path
			// trimmed by the wrong number of steps leaves the follower trying to walk onto its owner's tile, where
			// the one-body-per-tile rule refuses the step and the summon simply stops - which looks exactly like a
			// pet that lost interest. The ORPHAN answer cannot be reached deliberately in play at all: it needs
			// the summoner to log out INSIDE the summon's own lifetime window.
			check(world_runtime::self_test_summon_follow_rule(), "summon follow distance, path trim and leash");

			// TARGET INHERITANCE'S TRUTH TABLE. Three of its verdicts are refusals guarding a specific bug and
			// none of the three is reachable on purpose from a play session: a summon turning on its OWN summoner
			// (the owner stands in their own field, so the damage funnel names them as both source and victim),
			// a summon turning on a LITTERMATE (an owner's splash catching their own other pet), and the retarget
			// floor. Each produces a pet that attacks the wrong thing occasionally - the sort of thing a session
			// rationalises as "the AI is a bit dumb" rather than reporting.
			check(world_runtime::self_test_summon_target_inheritance(),
			      "summon target inheritance rules and the defence dial");

			// WHY A CHASE ENDS (spells.md 4.67). Invisibility is a COMBAT ESCAPE by decision, and the whole of
			// that decision lives in one drop reason among five - a creature must let go of a target it can no
			// longer see. The behaviour it replaced (a slime tracking a concealed player across three tiles with
			// perfect live positioning) is indistinguishable in play from the spell not being cast at all, which
			// is exactly how it survived two reports. The PRECEDENCE is checked as hard as the verdicts, because
			// it decides what the log claims: a target that died while concealed must be reported as lost, or the
			// one line this change can be verified by becomes evidence for something that did not happen.
			check(world_runtime::self_test_chase_drop_reasons(), "npc chase drop reasons and their precedence");

			// THE OUTCOME BOOT VALIDATOR'S TABLE. It turns an authoring mistake into a boot warning instead of a
			// silent nothing at cast time, and nothing in a running game can tell "the row was dropped and logged"
			// from "the row was never authored" - so a rule that quietly stopped firing restores exactly the class
			// of bug the validator exists to catch. The `none` kind is now the one CONDITIONAL rule in it (a
			// cosmetic outcome that draws is legal; one that draws nothing is not), it was relaxed to unblock a
			// single spell, and an unconditional re-tightening would compile, pass every other check, and delete a
			// firework (spells.md 4.50 item 4).
			check(spell_service::self_test_outcome_validator(), "spell outcome boot validator table");

			// THE DAMAGE-TYPE MODEL'S PURE RULES (world.db 0112; spells.md 4.73b), driven with synthetic forests. Every
			// one fails toward a pass in a running game: that an element closes over the hidden `elemental` group
			// exactly once (the double-dip guard) and carries no `magic` it did not declare (the retired cast floor),
			// that `melee` and `magic` close to the code constants a swing and a status tick carry, that an 0111 forest
			// is detected as unseeded, and that a hostile `aspects.parent_id` chain TERMINATES rather than hanging the
			// boot loop.
			check(spell_service::self_test_aspect_closure(), "damage type model closure, rules and bounds");

			// AND THE SHIPPED ROWS, read from the catalog rather than restated: each contracted code asked of the
			// forest BY NAME (the one check that catches damage.h and world.db 0112 disagreeing), the thirteen spells
			// 4.73 reclassified to Magic, and no spell carrying anything Physical. The reclassified names matter most,
			// because `spells.element` still reads their old codes on purpose - a later tidy-up deriving the display
			// from the column would compile, pass every damage number, and put Magic Missile back under Lightning.
			// Below schema 112 it asserts the degraded fallback instead, and says so.
			check(spell_service::self_test_seeded_aspect_sets(spells), "seeded damage types and spell element sets");

			// DOES A SEEDED COLUMN REACH THE CLIENT AT ALL? The status cache row's projection, driven with
			// synthetic world.db records, end to end: record -> cache row -> canonical blob -> parsed row.
			//
			// This is the assertion nobody had for `roll_group`, `speed_scale_pct` or
			// `castable_in_no_damage_zone`, and it is the one the two ILLUSION FLAGS needed - both were declared
			// on the wire struct, written and read by the codec, migrated, seeded and consumed by the client,
			// with the single hop that copies them off the record never written, so they shipped as the struct
			// default 0 and all four Illusion spells landed inert. Nothing observable told the two states apart:
			// the migration applied, the acceptance diff passed, the boot log was clean, and the flag read 0
			// whether it was unseeded or unread. It is only decidable here.
			check(hb::shared::net::cache_service::self_test_status_effect_projection(),
			      "status cache row projection and blob round trip");

			// THE SPELL TOOLTIP NUMBERS, which are the one cache projection that is a DERIVATION rather than a
			// copy: which outcome in a set a description quotes, and - for the six ground-field spells - which SET
			// that outcome even lives on. Both halves are the kind of mistake that prints a confident wrong number
			// instead of nothing, so neither is decidable by looking at a running game. The field hop in
			// particular has numbers a careless read pairs up wrongly: a cloud's 30 s lifetime, the 8 s venom it leaves
			// and that venom's per-tick band, a wall's per-tick strike, and the placing row's own unread magnitude. The
			// bands ride as authored inputs the client scales by its own stats (spells.md 4.74), so the byte layout they
			// travel in is pinned here as well.
			check(hb::shared::net::cache_service::self_test_spell_tooltip_projection(),
			      "spell tooltip projection, the field payload hop and the blob round trip");

			// THE BOOT REFERENCE SWEEP'S POLICY TABLE (standards wave, 2026-09-16). The sweep itself ran just before
			// this, in dry-run, against the real databases - that proves it reads the schema. This proves it DECIDES
			// right, and its worst failures are silent: a player.db report that became a delete loses a character's
			// property with nothing on screen to say so.
			check(self_test_reference_sweep_classifier(), "boot reference sweep classifier table");

			// THE DELETE GUARD (standards wave): the two inter-server messages, the block a client may never send
			// into, and the in-world / entering / absent verdict.
			check(world_runtime::self_test_character_presence(), "character presence query: wire, id block and verdict");

			// THE WHOLE-SECOND GROUND WINDOWS (standards wave): floors, ceilings and the load-time clamp.
			check(world_runtime::self_test_ground_item_windows(), "ground item whole-second windows and load clamp");

			log::info("world self-test {}", check.ok() ? "PASSED" : "FAILED");
			return check.ok();
		}
#endif

	} // namespace

	int run(int argc, char** argv)
	{
		log::info("Helbreath World Server {}", hb::shared::version_string(hb::shared::component::server));
		log::info("source state: {} ({})", hb::shared::commit_sha(),
		          hb::shared::source_clean() ? "clean" : "dirty working tree, build id is a fingerprint");
		// The databases are versioned apart from the servers (.claude/docs/versioning/release_versioning.md),
		// so the release the shipped migrations belong to is worth stating alongside.
		log::info("database release {}", hb::shared::release_version(hb::shared::component::sql));

		// "--allow-destructive-schema": let THIS boot apply a schema change that can lose data, to the three
		// databases this process owns (standards wave, 2026-09-16). An OPERATOR flag, not a test hook, so it is
		// parsed in every build - and it is not a bypass: the facade honours it in the DEV environment only and
		// takes its own backup of each file before it applies anything (shared/db/database.h,
		// schema_change_policy). It combines with --self-test, which opens all three databases and exits, so the
		// one-time migration run is `worldserver.exe --allow-destructive-schema --self-test`. The login server
		// has no such flag and the dev supervisor never passes this one.
		bool allow_destructive_schema = false;
		for (int i = 1; i < argc; ++i)
		{
			if (std::string_view(argv[i]) == "--allow-destructive-schema")
			{
				allow_destructive_schema = true;
			}
		}

		// "--run-seconds <n>": exit after n seconds. "--self-test": run the in-process spawn /
		// reservation checks and exit. Both are test/automation only.
		double run_seconds = 0.0;
		bool self_test = false;
#ifdef DEF_CLAUDE_TESTING
		for (int i = 1; i < argc; ++i)
		{
			const std::string arg = argv[i];
			if (arg == "--self-test")
			{
				self_test = true;
			}
			else if (arg == "--run-seconds" && i + 1 < argc)
			{
				run_seconds = std::stod(argv[i + 1]);
			}
		}
#else
		static_cast<void>(self_test);
#endif

		const nlohmann::json config = hb::shared::config::load_or_create("worldserver.json", default_config());
		const nlohmann::json& databases = config.at("databases");
		const std::filesystem::path assets_dir = config.value("assets_dir", std::string("."));

		// THE WORLD SERVER IS THE MIGRATION AUTHORITY FOR ALL THREE DATABASES: every open below names a
		// schema_kind AND a non-empty data migrations directory, which together say "apply this kind's
		// ensure_schema, then run the data migrations in here". The C++ schema models are compiled into this
		// binary, so structure and server can no longer drift apart; the .sql files left are data only.
		//
		// TWO AUTHORITIES FOR player.db, AND THE COLD-START RACE IS SCHEMATA'S TO LOSE, NOT OURS. The login
		// server opens player.db as an authority too (loginserver/app.cpp), so a cold start of the pair has both
		// processes creating one schema at once. schemata handles it: on SQLite ensure_schema opens a BEGIN
		// IMMEDIATE BEFORE it reads anything and re-checks the fingerprint inside that lock, so the second
		// process reads a schema that already exists rather than computing a duplicate CREATE TABLE; migrate()
		// takes the same one-transaction-is-also-the-mutual-exclusion route. This supersedes the old
		// "warm up single-threaded before starting the pair" workaround for schema creation.
		//
		// WHAT IS LOAD-BEARING HERE IS THE WORK DISTRIBUTION, so do not change it casually: the loser of the
		// lock waits up to the schemata busy timeout (5000 ms by default) and then raises lock_timeout. That is
		// safe for player.db because player.db is the SMALL one - a handful of tables, no seed - and finishes far
		// inside the budget. world.db, which carries the 53k-row seed that could plausibly exceed it, has exactly
		// ONE authority: this process. Giving world.db a second authority means re-checking that timeout first.
		//
		// THE DESTRUCTIVE OPT-IN APPLIES TO ALL THREE OPENS, because all three are databases this process is the
		// authority for. It is still only a request: the facade refuses it outside DEV.
		const hb::shared::db::schema_change_policy schema_policy =
			allow_destructive_schema ? hb::shared::db::schema_change_policy::allow_destructive_dev_only
			                         : hb::shared::db::schema_change_policy::refuse_destructive;
		if (allow_destructive_schema)
		{
			log::warning("--allow-destructive-schema: this boot may apply schema changes that lose data "
			             "(DEV only; each database is backed up before any is applied)");
		}
		hb::shared::db::database player;
		hb::shared::db::database gamedata;
		hb::shared::db::database world;
		if (!player.open(databases.at("player").get<std::string>(), hb::shared::db::schema_kind::player,
		                 hb::shared::db::migrations_dir(assets_dir, "player"), schema_policy) ||
		    !gamedata.open(databases.at("gamedata").get<std::string>(), hb::shared::db::schema_kind::gamedata,
		                   hb::shared::db::migrations_dir(assets_dir, "gamedata"), schema_policy) ||
		    !world.open(databases.at("world").get<std::string>(), hb::shared::db::schema_kind::world,
		                hb::shared::db::migrations_dir(assets_dir, "world"), schema_policy))
		{
			return 1;
		}

		// Load the active maps the world admits players to, and confirm the starting map's
		// initial point is a valid spawn (the enter-game path uses this same resolution).
		map_service maps;
		if (!maps.load(assets_dir / "maps", world))
		{
			return 1;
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

		// Load the spell catalog, its outcome sets and the shared status catalog (world.db, migration 0055).
		// The boot validator inside drops any outcome row whose kind does not carry the reference it needs,
		// so a mis-authored spell is caught here rather than resolving something wrong at cast time.
		spell_service spells;
		if (!spells.load(world))
		{
			return 1;
		}

		// Load the spell shops (world.db 0118; .claude/design/plans/completed/magic-shop.md sect. 6). AFTER the spell catalog,
		// because a listing naming a spell the catalog lacks is dropped here rather than offered.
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

		// THE BOOT REFERENCE SWEEP (reference_sweep.h): every cross-database reference, resolved once, AFTER the
		// content services have loaded and BEFORE a socket opens, a creature is resumed or a ground item is
		// loaded - so nothing downstream meets a dangling row. A self-test boot runs it as a DRY RUN: it reads the
		// real schema and logs its cost, and writes nothing to the databases the self-test was pointed at.
#ifdef DEF_CLAUDE_TESTING
		if (self_test)
		{
			const bool swept = run_reference_sweep(player, gamedata, world, sweep_mode::dry_run);
			const bool passed = run_self_test(maps, spells);
			return swept && passed ? 0 : 1;
		}
#endif
		if (!run_reference_sweep(player, gamedata, world, sweep_mode::apply))
		{
			return 1;
		}

		if (!hb::shared::net::tcp_socket::startup())
		{
			log::error("socket startup failed");
			return 1;
		}

		const auto interserver_port =
			config.value("interserver_port", hb::shared::net::world_interserver_port);
		const auto game_port = config.at("port").get<std::uint16_t>();
		const auto max_players = config.at("max_players").get<std::size_t>();
		log::info("game server configured: {}:{}", config.at("bind_address").get<std::string>(), game_port);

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
		// from gamedata.db so restarts (and crashes, via the periodic checkpoint) keep the same sky
		const sky_config sky_settings = parse_sky_config(config.value("sky", nlohmann::json::object()));
		sky_service sky(sky_settings, gamedata);
		// Derive each building's outdoor reference map from the teleport graph: a map whose teleports lead to
		// exactly ONE distinct other map is a building (a single door out), and that map is its weather
		// reference. Zero or 2+ distinct dests == an outdoor map that sims its own weather. sky_service resolves
		// the chain transitively (building -> hall -> town) so a building hears its town's rain.
		std::unordered_map<std::string, std::string> references;
		for (const std::string& name : maps.map_names())
		{
			const std::vector<std::string> dests = maps.dest_maps_of(name);
			if (dests.size() == 1)
			{
				references.emplace(name, dests.front());
			}
		}
		log::info("sky: {} building map(s) inherit weather from a reference", references.size());
		sky.load(maps.map_names(), references);

		// the chat moderation record (.claude/design/plans/completed/chat_system.md phase 8): buffered JSONL to disk, one file
		// per UTC day, gzipped on the roll and swept past the retention window. Constructed HERE so it
		// outlives the runtime and its destructor gets the final flush even on an early return.
		chat_log chat(parse_chat_log_config(config.value("chat_log", nlohmann::json::object())));

		world_runtime runtime(player, gamedata, world, maps, creatures, items, dialogue, shops, spells, spell_shops,
		                      sky, chat, combat, leveling, ground, interserver_port, game_port, max_players);
		const int code = runtime.run(run_seconds);

		hb::shared::net::tcp_socket::shutdown();
		return code;
	}

} // namespace hb::server
