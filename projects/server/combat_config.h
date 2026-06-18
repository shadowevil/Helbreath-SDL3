#pragma once

#include <nlohmann/json.hpp>

#include <string>
#include <unordered_map>

namespace hb::server
{

// The player's six primary stats + level - the inputs to the derived-pool formulas. Mirrors the
// characters table columns (strength/vitality/dexterity/intelligence/magic/charisma) plus level.
struct stat_block
{
	int strength = 0;
	int vitality = 0;
	int dexterity = 0;
	int intelligence = 0;
	int magic = 0;
	int charisma = 0;
	int level = 1;
};

// A derived-pool formula (max HP / MP / SP): a sum of (stat-or-level) * multiplier, floored, clamped to
// at least 1. Terms are OPTIONAL and FLOAT-weighted, so the whole formula is data-driven from
// worldserver.json - tweak which stats contribute and by how much without touching code. Recognized
// term keys: str, vit, dex, int, mag, chr, level.
struct pool_formula
{
	std::unordered_map<std::string, double> terms;

	[[nodiscard]] int evaluate(const stat_block& stats) const;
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

	pool_formula max_hp; // VIT*3 + Level*2 + STR/2 (original)
	pool_formula max_mp; // MAG*2 + Level*2 + INT/2
	pool_formula max_sp; // STR*2 + Level*2

	int hunger_max = 100; // full hunger; the regen penalty when low is a later slice

	int regen_hp_interval_ms = 15000; // base regen cadence (the dice amount is applied per tick)
	int regen_mp_interval_ms = 20000;
	int regen_sp_interval_ms = 10000;

	int stat_cap_per = 200;   // per-stat hard cap (anti-cheat)
	int stat_cap_total = 610; // total-stat hard cap = max_level*per_level_gain + stat_count*base + starting

	double corpse_linger_seconds = 1.5; // how long a slain creature's body stays before the server retires
	                                    // it (the client then fades it out); the dying animation plays
	                                    // within this window, the corpse holds its final frame for the rest
};

// Builds a combat_config from the worldserver.json "combat" object. Never throws: missing/invalid keys
// keep the verified-original defaults, and bad data is logged + skipped (unknown stat terms, negative
// multipliers). Pass an empty/absent object to get the pure defaults.
[[nodiscard]] combat_config parse_combat_config(const nlohmann::json& combat);

} // namespace hb::server
