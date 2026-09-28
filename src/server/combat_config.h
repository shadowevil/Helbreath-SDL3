#pragma once

#include "shared/game/relationship.h"
#include "shared/game/spell_magnitude.h"

#include <nlohmann/json.hpp>

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace hb::server
{

	// The player's seven primary stats + level - the inputs to the derived-pool formulas. Mirrors the
	// characters table columns (strength/vitality/dexterity/intelligence/magic/spirit/agility) plus level.
	// (Charisma from the 1999 lineup was dropped as a dump stat; Spirit and Agility replace it - see
	// .claude/design/decisions/progression-and-stats.md.)
	struct stat_block
	{
		int strength = 0;
		int vitality = 0;
		int dexterity = 0;
		int intelligence = 0;
		int magic = 0;
		int spirit = 0;
		int agility = 0;
		int level = 1;
	};

	// THE SEVEN PRIMARY STATS IN CANONICAL ORDER - str, vit, dex, int, mag, spi, agi - and the ONE place a stat_block
	// is laid out as that array. The wire's seven-stat array is built from it (world_runtime.cpp, to_wire_stats), and
	// so is the stat every spell outcome scales on (world_runtime::scaled_outcome_roll) - which is what makes the
	// stats a client computes a tooltip band from the same stats the server rolls with (.claude/design/plans/spells.md 4.74).
	[[nodiscard]] inline std::array<int, hb::shared::game::primary_stat_count> primary_stats_of(const stat_block& stats)
	{
		return {stats.strength, stats.vitality, stats.dexterity, stats.intelligence,
		        stats.magic,    stats.spirit,   stats.agility};
	}

	// THE FORMULA VOCABULARY, IN ONE PLACE: which stat_block field a term key names, or nullopt when nothing
	// recognizes the key. `str vit dex int mag spi agi level` - the eight keys every data-driven formula in
	// worldserver.json is written in.
	//
	// It exists because the list used to be written out THREE times - the parser's known-term array, the pool
	// formula's evaluator, and the regen weight ramp in world_runtime - each an independent if-chain over the
	// same eight names. Three copies of a vocabulary is three chances for a term to be accepted at boot and
	// then contribute nothing at runtime, which is a config that validates and does not work.
	//
	// nullopt is "contributes nothing", never an error: the parser has already warned about an unknown key
	// once, at boot, and an evaluator that met one has nothing useful to say a second time.
	[[nodiscard]] std::optional<int> stat_term_value(std::string_view term, const stat_block& stats);

	// A derived-pool formula (max HP / MP / SP): a sum of (stat-or-level) * multiplier, floored, clamped to
	// at least 1. Terms are OPTIONAL and FLOAT-weighted, so the whole formula is data-driven from
	// worldserver.json - tweak which stats contribute and by how much without touching code. Recognized
	// term keys: str, vit, dex, int, mag, spi, agi, level.
	struct pool_formula
	{
		std::unordered_map<std::string, double> terms;

		[[nodiscard]] int evaluate(const stat_block& stats) const;
	};

	// WHO DRIVES ONE AXIS OF A POOL'S REGEN, as a {stat: share} map. Deliberately the same shape as
	// pool_formula above - and read by the same parser - so a reader who understands combat.max_mp already
	// understands this. The difference is what a number MEANS: a pool_formula multiplies the RAW stat and sums
	// to a pool size, while these shares multiply the stat's 0..1 RAMP (base floor -> per-stat cap; level ramps
	// 1 -> max_level instead) and sum to 1.0. Each share is therefore a PERCENTAGE OF THE AXIS'S CAP:
	// {"mag": 0.65, "spi": 0.25} says MAG is 65% of what the amount cap can give and Spirit 25%. Shares that
	// sum to 1.0 are what keeps amount_bonus_max / interval_cut_max honest as ceilings, so parse warns when
	// they do not and evaluation clamps the total to 1.0 regardless.
	struct regen_weights
	{
		std::unordered_map<std::string, double> terms;
	};

	// Per-pool passive regen. A tick fires on a randomized interval (base +/- jitter) and restores a rolled
	// amount in [amount_min, amount_max]. Two weight maps say who drives each axis - `amount` for HOW MUCH a
	// tick restores and `interval` for HOW OFTEN one fires - and the stats named there SHARE the axis's cap
	// rather than any one of them claiming the whole of it. All values are defined at the 10-pt stat baseline
	// and are data-driven from worldserver.json.
	struct regen_config
	{
		int interval_min_ms = 11000;   // the wait before a tick is rolled in [min, max] each time (the random timer),
		int interval_max_ms = 19000;   // then shortened by the interval weights (interval_cut_max)
		int amount_min = 1;            // rolled tick amount at the baseline
		int amount_max = 3;
		// The two CEILINGS the weight maps scale. Each is the most its axis can move, reached only by a character
		// at the cap in EVERY stat its map names. (interval_cut_max was formerly applied once PER regen stat, so
		// two capped stats reached twice it; the seeded values doubled when the maps landed, which is what keeps
		// a character capped in every named stat regenerating exactly as before.)
		double amount_bonus_max = 2.0;  // the amount weights scale a tick up by up to +this (2.0 = +200%)
		double interval_cut_max = 0.40; // the interval weights shorten the wait by up to this (0.40 = -40%)
		// WHO DRIVES EACH AXIS. Seeded per pool in parse_combat_config; MP is the lopsided one (MAG leads the
		// amount, Spirit leads the frequency), HP and SP are seeded to reproduce their pre-map behaviour exactly.
		// A single-stat pool is just a one-entry map - there is no secondary-stat special case to get wrong.
		regen_weights amount;
		regen_weights interval;
	};

	// The CRIMINAL BRAND rules (.claude/design/combat_design.md section 1 "criminal" + Resolved fork 1). Server-only
	// on purpose: the client never judges a brand, it only renders the criminal_count the server streams to
	// it. Every default below is sourced, and the source is named - so a number nobody can trace can never
	// masquerade as canon.
	struct criminal_config
	{
		// How long a PvP aggression mark lives. When A damages player B, B remembers A for this long; while the
		// mark stands, B may strike or KILL A back with no brand, and every further blow from A refreshes it.
		// 5 minutes is OUR number, from .claude/design/combat_design.md "Resolved forks" 1, not the original's - the
		// 1999 server has no aggression record of any kind (working/reference/original/HGServer/Client.h carries no
		// attacker field, and ApplyPKpenalty at Game.cpp:24877 never asks who swung first).
		double mutual_combat_window_seconds = 300.0;
		// How much the killer's counter moves per branded kill. The original increments by exactly one:
		// `m_pClientList[sAttackerH]->m_iPKCount++` (working/reference/original/HGServer/Game.cpp:24891).
		int brand_per_kill = 1;
		// The counter's ONLY decay in the original: a criminal sheds exactly one count each time they die, by
		// a player's hand or a creature's (working/reference/original/HGServer/Game.cpp:25223-25224 in Crusade mode and
		// 25234-25235 otherwise, both inside ApplyCombatKilledPenalty, which ClientKilledHandler calls on both
		// death paths at Game.cpp:16156-16224). There is NO decay with time and none with play: the only other
		// writes to m_iPKCount in the whole server are the increment above, the zero at character creation
		// (Client.cpp:49) and the load from the character file (Game.cpp:6662).
		bool decay_on_death = true;
	};

	// SPELL-OUTCOME BALANCE DIALS the spell catalog has no column for (worldserver.json combat.spells).
	//
	// WHY THEY LIVE HERE AND NOT IN world.db: each one is a FALLBACK or a RULE that spans every spell, not a
	// property of one spell's row. A summon's own lifetime IS a column (spell_outcomes.duration_ms) and stays
	// there; what is authored here is what a row that says nothing gets. The same for resurrection: there is
	// one Resurrection, and half-hp-where-you-fell is the spell's rule rather than a number a second row would
	// ever want to differ on.
	//
	// EVERY VALUE HERE ANSWERED "COULD THIS BE A BALANCE DIAL?" WITH YES (the user's test, 2026-09-08). The
	// ones that answered no stayed constants and say why where they are declared - max_field_cells in
	// spell_service.h is the clearest, being a bound on the WIRE rather than on play.
	struct spell_tuning
	{
		// HOW MANY CONJURED CREATURES ONE CASTER MAY HOLD ALIVE AT ONCE. It is a bound on the world AND a
		// balance dial, and the second is why it is data: 1999 capped followers at Magery/20
		// (working/reference/original/HGServer/Game.cpp:19214), which is a SKILL-derived number - so how many a caster
		// gets is a POWER question, and only "not unbounded" is the safety one. This is the single value that
		// becomes a lookup on the day skills land. 0 disables summoning outright, which is a legitimate setting.
		int summon_max_per_caster = 3;
		// A summon whose spell_outcomes row authors no duration_ms lasts THIS long. 0 on the row means "the
		// author did not say", never "forever": a permanent conjured monster is the accumulation the cap above
		// exists to prevent. Generous on purpose - long enough to fight beside, short enough that a logged-out
		// player leaves nothing behind for more than a minute. Must be positive.
		int summon_default_lifetime_ms = 60000;
		// HOW FAR FROM THE SUMMONER THE PLACEMENT SEARCH LOOKS FOR A FREE TILE, in tiles (Chebyshev), when a
		// summon is conjured (user, 2026-09-08: *"It should spawn on a free tile near the summoner"*). The
		// search walks outward ring by ring and takes the first free tile, so this is the distance at which it
		// GIVES UP rather than a distance it aims for - on open ground a summon always appears adjacent.
		//
		// IT IS THE DIAL AND NOTHING ELSE HERE IS. What counts as free - passable ground, one body per tile -
		// is CORRECTNESS and stays in code with its reason stated at the search; how far a conjuring reaches
		// is a feel and balance question ("can I put a wolf on the other side of that wall?"), and 3 is chosen
		// as roughly a doorway plus its approach. Must be positive: a radius of 0 searches nothing at all and
		// would refuse every summon on open ground, which is a disabled spell rather than a tight one (the way
		// to switch summoning off is summon_max_per_caster 0, which says so).
		int summon_placement_radius_tiles = 3;
		// --- THE THREE PET DIALS (user, 2026-09-08: *"should follow the summoner at least 2 tiles in toe"*) ---
		//
		// HOW CLOSE A SUMMON HEELS, in tiles (Chebyshev). It closes the gap only while it stands FURTHER than
		// this from its summoner, so this is both the trailing distance and the stopping distance. The user's
		// "at least 2 tiles" is the SEED, not the rule - 1999 closed at a gap of 3 or more
		// (working/reference/original/HGServer/Game.cpp:10366), which is the same 2-tile heel read from the other end.
		// It is a feel number before it is a balance one: too small and the pet treads on its owner's heels in
		// every doorway, too large and it arrives after the fight. 0 is legal and means "stand on top of me"
		// (it still cannot share the tile - see the yield rule in handle_move); negative is not.
		int summon_follow_distance_tiles = 2;
		// HOW FAR FROM ITS SUMMONER A SUMMON WILL CHASE before it breaks off and heels again. This is the
		// summon's leash, and it deliberately REPLACES the creature leash for a summon: an ordinary creature
		// is anchored to its spawn tile, and a pet anchored to the tile it was conjured on would run home
		// while its owner walked away - which is the opposite of a pet. Seeded at the default creature
		// chase_distance so a summon ranges no further than the monster it was rolled from. Must be positive:
		// 0 would break the chase off on the tick it started.
		int summon_leash_tiles = 12;
		// THE FLOOR BETWEEN TWO INHERITED TARGETS, in milliseconds. A summoner attacking two things in turn
		// would otherwise flip their pet's target on every swing and it would close on neither. It gates
		// inheritance ONLY - the summon's own aggro and its retaliation are untouched. 0 is legal and means
		// "always take the newest thing my owner touched", which is a legitimate (twitchier) setting.
		int summon_retarget_delay_ms = 1500;
		// DOES A SUMMON DEFEND ITS SUMMONER? The user asked for *"should attack what the summoner attacks"*
		// and did NOT name the other half - something attacking the SUMMONER. Shipped ON, because a bodyguard
		// that watches its owner get hit is not a bodyguard, but shipped as a SWITCH rather than as a rule
		// precisely because it is the half nobody asked for: if it turns out to make summons feel like they
		// have a mind of their own, it goes off in worldserver.json rather than in a rebuild. Off leaves
		// inheritance purely offensive (the summon takes what its owner attacks and nothing else).
		bool summon_defends_summoner = true;
		// THE HP A RESURRECTED PLAYER STANDS UP WITH, as a fraction of their maximum. HALF is 1999's number on
		// both of its resurrection paths (Game.cpp:19981 for the spell, 46886 for the wand) and is the whole of
		// what makes the spell weaker than walking home: the Revive button gives FULL hp at the town spawn,
		// this gives half where you fell, and what you buy with the difference is not losing your position.
		// A FRACTION rather than the divisor it replaced, so a tuner can author 0.75; in (0, 1].
		double resurrect_hp_fraction = 0.5;
		// HOW LONG A RESURRECTION OFFER STANDS BEFORE IT LAPSES, and the value the server puts in
		// resurrect_offer.expires_ms - so the WIRE does not change when this is retuned, only the source of the
		// number. The spell is *"a request revive not a forced revive"* (the user), and a question with no
		// expiry is a prompt still on screen ten minutes after the caster walked away. Must be positive.
		int resurrect_offer_ms = 30000;
	};

	// Tunable combat numbers, loaded from the worldserver.json "combat" block (so non-technical edits need
	// no DB tool). Defaults mirror the verified original formulas, applied when a key is missing.
	struct combat_config
	{
		int hand_damage_min = 1; // bare-hand attack roll (no items yet)
		int hand_damage_max = 5;
		int attack_swing_ms = 600; // authoritative full-swing duration: the time ONE melee swing takes and the
		                           // minimum interval between swings. The client times its swing animation to
		                           // this and paces by it, so it can never swing faster than a hit can land.
		                           // One value today; later it scales with the equipped weapon / strength.
		// FLAT damage added on top of the rolled hand damage (not a percentage). The original did NOT scale
		// dash/critical by weapon skill: weapon skill fed the HIT RATIO (one point of skill = one point of
		// attacker hit ratio), and the critical's damage bonus was +level% plus a fixed percentage keyed on
		// WHICH weapon skill was used. We have neither skills nor a hit roll yet, so a flat bonus reads better
		// on low bare-hand damage; revisit when items + skills land (the hit roll belongs to the skills effort).
		int dash_flat_bonus = 0;     // dash (attack_type 1)
		int critical_flat_bonus = 0; // critical (attack_type 2)
		// the CRITICAL strike's reach, in tiles (Chebyshev). Bare-hand basic attacks are always 1 tile (a
		// constant, never configured); the critical is the only attack that OVERRIDES the melee range, reaching
		// this far. Authored in worldserver.json combat.crit_attack_range, streamed to the client. (Per-weapon
		// ranges arrive with the item system.)
		int crit_attack_range = 2;

		// STR melee-damage scaling: the rolled melee damage (weapon or bare hand) is multiplied by (1 + str_frac),
		// where str_frac ramps LINEARLY from 0 at the base stat floor to str_damage_bonus_max at the per-stat cap.
		// 1.0 = +100% at max STR - i.e. STR is one of the three equal damage thirds (base weapon / STR / future
		// modifications). Data-driven so the whole curve retunes without a rebuild.
		double str_damage_bonus_max = 1.0;
		// PERCENTAGE damage mitigation from defense: mitigation = min(defense_cap, defense / (defense + defense_k)),
		// so defense removes a FRACTION of a hit (never a flat wall - it can no longer pin damage to the floor) and
		// never exceeds the cap. Universal to players and NPCs; a hit always deals at least 1. Larger defense_k =
		// each point of defense matters less.
		int defense_k = 60;
		double defense_cap = 0.80; // hard cap: nobody (player or NPC) ever takes less than (1 - cap) of a hit

		pool_formula max_hp; // VIT*3 + Level*2 + STR/2 (original)
		pool_formula max_mp; // MAG*2 + Level*2 + INT/2
		pool_formula max_sp; // STR*2 + Level*2

		int hunger_max = 100; // full hunger; the regen penalty when low is a later slice
		// stamina + hunger drain from running (data-driven so the economy retunes without a rebuild). Running (not
		// walking) spends run_stamina_per_tile SP per tile stepped (0.5 = 1 SP per 2 tiles). Every SP actually
		// spent drains hunger_percent_per_stamina hunger points (0.05 = 1 hunger% per 20 SP). Halved from the old
		// 10-SP rate because passive regen now also charges hunger (see regen_hunger_percent), so the two together
		// keep the overall hunger burn in the same ballpark. Fractional debt is carried per session so the costs
		// accumulate smoothly across steps.
		double run_stamina_per_tile = 0.5;
		double hunger_percent_per_stamina = 0.05;
		// every passive-regen tick that actually restores a stat (HP, MP, or SP) also spends this much hunger,
		// charged ONCE per tick regardless of how many pools it refilled (the gentlest reading of "recovering
		// anything costs hunger" - regen is fuelled by food). 1.0 = 1% of max hunger. Bounded at the hunger floor.
		double regen_hunger_percent = 1.0;
		// SP regen pauses for this long after a running step (SP only refills "while not running"); kept here with
		// the rest of the run/stamina economy so the whole thing tunes from worldserver.json without a rebuild.
		double run_regen_pause_seconds = 1.5;

		// per-pool passive regen (see regen_config): a tick fires on a randomized interval and restores a rolled
		// amount; the pool's primary stat scales the amount up + shortens the interval, and Spirit also shortens the
		// HP/MP intervals. SP regenerates only while the player is not running.
		regen_config regen_hp;
		regen_config regen_mp;
		regen_config regen_sp;

		int stat_cap_per = 200;   // per-stat hard cap (anti-cheat), also the level-up allocation ceiling
		int stat_cap_total = 560; // total-stat hard cap = stat_count*base(7*10) + creation(10) + max_level*per_level(160*3)

		// the two player-vs-player damage gates (shared/game/relationship.h). Both symmetric, both default ON,
		// and neither touches creature combat. Authored in worldserver.json combat.pvp so the rules retune
		// without a rebuild - they are house rules, not physics.
		hb::shared::game::pvp_rules pvp;

		// the criminal brand: the mutual-combat window, the per-kill increment, and the death decay. Authored
		// in worldserver.json combat.criminal. Server-only (see criminal_config).
		criminal_config criminal;

		// the spell-outcome dials the catalog has no column for: the summon cap + its lifetime fallback, and
		// resurrection's revive fraction + offer window. Authored in worldserver.json combat.spells.
		spell_tuning spells;

		double corpse_linger_seconds = 1.5; // how long a slain creature's body stays before the server retires
		                                    // it (the client then fades it out); the dying animation plays
		                                    // within this window, the corpse holds its final frame for the rest
	};

	// Builds a combat_config from the worldserver.json "combat" object. Never throws: missing/invalid keys
	// keep the verified-original defaults, and bad data is logged + skipped (unknown stat terms, negative
	// multipliers). Pass an empty/absent object to get the pure defaults.
	[[nodiscard]] combat_config parse_combat_config(const nlohmann::json& combat);

} // namespace hb::server
