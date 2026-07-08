#pragma once

#include <nlohmann/json.hpp>

#include <string>
#include <unordered_map>

namespace hb::server
{

// The player's seven primary stats + level - the inputs to the derived-pool formulas. Mirrors the
// characters table columns (strength/vitality/dexterity/intelligence/magic/spirit/agility) plus level.
// (Charisma from the 1999 lineup was dropped as a dump stat; Spirit and Agility replace it - see
// design/plans/progression-and-stats.md.)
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

// A derived-pool formula (max HP / MP / SP): a sum of (stat-or-level) * multiplier, floored, clamped to
// at least 1. Terms are OPTIONAL and FLOAT-weighted, so the whole formula is data-driven from
// worldserver.json - tweak which stats contribute and by how much without touching code. Recognized
// term keys: str, vit, dex, int, mag, spi, agi, level.
struct pool_formula
{
	std::unordered_map<std::string, double> terms;

	[[nodiscard]] int evaluate(const stat_block& stats) const;
};

// Per-pool passive regen. A tick fires on a randomized interval (base +/- jitter) and restores a rolled amount
// in [amount_min, amount_max]. The pool's PRIMARY stat (VIT for HP, MAG for MP, Spirit for SP) scales the amount
// up (up to +amount_bonus_max at the per-stat cap) and shortens the interval; Spirit additionally shortens the
// HP/MP intervals. All values are defined at the 10-pt stat baseline and are data-driven from worldserver.json.
struct regen_config
{
	int interval_min_ms = 11000;    // the wait before a tick is rolled in [min, max] each time (the random timer),
	int interval_max_ms = 19000;    // then shortened by the regen stats (interval_cut_max)
	int amount_min = 1;             // rolled tick amount at the baseline
	int amount_max = 3;
	double amount_bonus_max = 2.0;  // primary stat scales the amount by up to +this at the cap (2.0 = +200%)
	double interval_cut_max = 0.20; // each regen stat shortens the interval by up to this at the cap (0.20 = -20%)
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
	// FLAT damage added on top of the rolled hand damage (not a percentage). The original scaled dash/crit
	// by weapon-skill / level percentages, but with low bare-hand damage a flat bonus reads better and needs
	// no skill/level system yet; revisit when items + skills land.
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

	double corpse_linger_seconds = 1.5; // how long a slain creature's body stays before the server retires
	                                    // it (the client then fades it out); the dying animation plays
	                                    // within this window, the corpse holds its final frame for the rest
};

// Builds a combat_config from the worldserver.json "combat" object. Never throws: missing/invalid keys
// keep the verified-original defaults, and bad data is logged + skipped (unknown stat terms, negative
// multipliers). Pass an empty/absent object to get the pure defaults.
[[nodiscard]] combat_config parse_combat_config(const nlohmann::json& combat);

} // namespace hb::server
