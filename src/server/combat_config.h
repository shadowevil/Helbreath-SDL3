#pragma once

#include "shared/game/item.h"
#include "shared/game/item_requirements.h"
#include "shared/game/relationship.h"
#include "shared/game/spell_magnitude.h"
#include "shared/util/claude_testing.h"

#include <nlohmann/json.hpp>

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::server
{

	// How far a regen weight map's shares may sum from 1.0 before the boot warns (evaluation clamps regardless).
	inline constexpr double regen_weight_sum_epsilon = 0.001;

	// The player's seven primary stats + level, mirroring the characters table columns
	// (decisions/progression-and-stats.md on why Charisma was dropped for Spirit and Agility).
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

	// The canonical stat order (str, vit, dex, int, mag, spi, agi) - the one place a stat_block is laid out as
	// an array, feeding both the wire's stat array and the outcome roll (spells.md 4.74).
	[[nodiscard]] inline std::array<int, hb::shared::game::primary_stat_count> primary_stats_of(const stat_block& stats)
	{
		return {stats.strength, stats.vitality, stats.dexterity, stats.intelligence,
		        stats.magic,    stats.spirit,   stats.agility};
	}

	// The formula vocabulary in one place (str vit dex int mag spi agi level). nullopt means 'contributes nothing',
	// never an error: the parser already warned about an unknown key once at boot. (see decisions/server-tuning.md)
	[[nodiscard]] std::optional<int> stat_term_value(std::string_view term, const stat_block& stats);

	// A derived-pool formula (max HP/MP/SP): sum of (stat-or-level) * multiplier, floored, clamped to at
	// least 1. Terms are optional and data-driven from worldserver.json.
	struct pool_formula
	{
		std::unordered_map<std::string, double> terms;

		[[nodiscard]] int evaluate(const stat_block& stats) const;
		// The floored sum with no "at least 1" (HB-0770 dodge: only its total, gear included, is floored at 1).
		[[nodiscard]] int evaluate_unclamped(const stat_block& stats) const;
		[[nodiscard]] bool operator==(const pool_formula&) const = default;
	};

	// Who drives one axis of a pool's regen, as a {stat: share} map summing to 1.0; each share is a percentage of the
	// axis's cap ({"mag": 0.65} = MAG drives 65% of it), unlike pool_formula's raw stat multiply.
	struct regen_weights
	{
		std::unordered_map<std::string, double> terms;

		[[nodiscard]] bool operator==(const regen_weights&) const = default;
	};

	// Per-pool passive regen: a tick fires on a randomized interval and restores a rolled amount, each axis driven by
	// its own {stat: share} weight map at the 10-pt stat baseline (see decisions/server-tuning.md).
	struct regen_config
	{
		int interval_min_ms = 11000;    // ms, the random-timer wait floor before a tick is rolled
		int interval_max_ms = 19000;    // ms, the random-timer wait ceiling
		int amount_min = 1;             // rolled tick amount at the baseline, floor
		int amount_max = 3;             // rolled tick amount at the baseline, ceiling
		double amount_bonus_max = 2.0;  // ceiling the amount weights scale a tick up by (2.0 = +200%)
		double interval_cut_max = 0.40; // ceiling the interval weights shorten the wait by (0.40 = -40%)
		regen_weights amount;           // who drives how much a tick restores
		regen_weights interval;         // who drives how often a tick fires

		[[nodiscard]] bool operator==(const regen_config&) const = default;
	};

	// The criminal brand rules (combat_design.md section 1 "criminal" + Resolved fork 1). Server-only - the
	// client only renders the criminal_count the server streams to it. (see decisions/server-tuning.md)
	struct criminal_config
	{
		// Seconds a PvP aggression mark lives; while it stands the victim may strike or kill back with no
		// brand (combat_design.md "Resolved forks" 1 - our number, not the original's).
		double mutual_combat_window_seconds = 300.0;
		// How much the killer's counter moves per branded kill.
		int brand_per_kill = 1;
		// Whether a criminal sheds one count each time they die, by a player's hand or a creature's.
		bool decay_on_death = true;

		[[nodiscard]] bool operator==(const criminal_config&) const = default;
	};

	// Spell-outcome balance dials the catalog has no column for (worldserver.json combat.spells): fallbacks and rules
	// spanning every spell; each passed the user's "balance dial?" test, 2026-09-08. (see decisions/server-tuning.md)
	struct spell_tuning
	{
		int summon_max_per_caster = 3;           // creatures one caster may keep alive at once; 0 disables summoning
		int summon_placement_radius_tiles = 3;   // tiles (Chebyshev) the free-tile placement search gives up at
		int summon_follow_distance_tiles = 2;    // tiles (Chebyshev) a summon heels within of its summoner
		int summon_leash_tiles = 12;             // tiles from its summoner a summon chases before breaking off
		int summon_retarget_delay_ms = 1500;     // ms floor between two inherited summon targets
		bool summon_defends_summoner = true;     // whether a summon also attacks what attacks its summoner
		double resurrect_hp_fraction = 0.5;      // fraction of max HP a resurrected player stands up with, in (0, 1]
		int resurrect_offer_ms = 30000;          // ms a resurrection offer stands before it lapses
		bool ignore_int_requirement = false;     // HB-0568: true = no spell's INT requirement gates learning or casting
		bool unlimited_mana = false;             // HB-0568: true = casting spends no MP and MP is held at max

		[[nodiscard]] bool operator==(const spell_tuning&) const = default;
	};

	// A bow shot's reach and damage falloff (worldserver.json combat.ranged; HB-0375, plans/completed/bows_and_arrows.md
	// sect. 2): a shot keeps all of the bow's roll at the bow and min_damage_pct of it at max_range_tiles, on a curve.
	struct ranged_config
	{
		int min_damage_pct = 50;       // % of the bow's roll kept at max_range_tiles; the arrow's roll never falls
		int max_range_tiles = 15;      // tiles (Euclidean) a shot reaches, inside the shared attack circle
		double falloff_exponent = 1.5; // the curve's strength: 1 = a straight line, higher = holds, then drops

		[[nodiscard]] bool operator==(const ranged_config&) const = default;
	};

	// HB-0770: the physical blow rules (worldserver.json combat.hit / .location / .absorb / .block / .critical;
	// combat_stats_contract.md sect. 2.2). Defaults are the 1999 numbers unless the contract says otherwise.
	struct physical_rules
	{
		int chance_min_pct = 15;   // floor of the hit chance (1999 DEF_MINIMUMHITRATIO)
		int chance_max_pct = 99;   // ceiling (DEF_MAXIMUMHITRATIO); 100 or more draws no hit roll
		int ratio_scale = 50;      // chance = hit ratio / dodge x this
		int base_hit_ratio = 20;   // flat player hit ratio
		int dex_bonus_above = 50;  // DEX above this adds to hit ratio
		double dex_bonus_per_point = 1.0;
		pool_formula dodge;        // player dodge from stats ({"agi": 2.0}), floored at 1
		int dash_hit_ratio_bonus = 20;
		int critical_hit_ratio_bonus = 100;   // a melee critical
		int bow_critical_hit_ratio_bonus = 0; // a bow critical (user, 2026-10-28)
		int behind_dodge_divisor = 2;         // a blow from behind divides dodge by this
		// hit location weights in game::hit_location order (body, legs, arms, head, shield)
		std::array<int, hb::shared::game::hit_location_count> location_weights{35, 20, 15, 10, 20};
		int shield_off_location_pct = 50; // the share of the shield's defense when another location is struck
		int absorb_cap_pct = 80;          // the one cap on item + status absorb, and on that plus a location's (G.7)
		int block_skill_bonus_pct = 50;   // full Shield skill raises a shield's own block by this % of itself
		int block_hard_cap_pct = 50;      // the most block chance ever reaches, bonuses included
		bool block_from_behind = false;   // whether a blow from behind may be blocked
		int defense_roll_min_pct = 33;    // the flat cut rolls between this % of itself and itself (user, 2026-10-29)
		int defense_flat_cap_pct = 75;    // the flat cut takes at most this % of the blow's damage
		int critical_flat_min = 10;       // a player critical's flat damage floor
		int critical_flat_level_divisor = 10; // flat = max(min, level / this)

		[[nodiscard]] bool operator==(const physical_rules&) const = default;
	};

	// Tunable combat numbers, loaded from the worldserver.json "combat" block (so non-technical edits need
	// no DB tool). Defaults mirror the verified original formulas, applied when a key is missing.
	struct combat_config
	{
		int hand_damage_min = 1;          // bare-hand attack roll floor (no items yet)
		int hand_damage_max = 5;          // bare-hand attack roll ceiling
		int attack_swing_ms = 600;        // ms per melee swing and the minimum interval between swings
		// HB-0840: the shortest full swing or bow shot Agile's haste reaches (game::hasted_swing_ms)
		int attack_swing_floor_ms = 300;
		// HB-0840 G.5: a weapon poison's tick interval, as 1999 (12 s), whatever the status row's own tick
		int weapon_poison_tick_ms = 12000;
		// HB-0775: how much slower a melee swing is at its weapon's equip minimum (half its STR requirement), in
		// percent of a full swing; linear back to a full swing at the requirement. The extra is all wind-up.
		int full_swing_slowest_pct = hb::shared::game::full_swing_slowest_pct_default;
		int dash_flat_bonus = 0;          // flat damage on a dash (attack_type 1) (see decisions/server-tuning.md)
		int crit_attack_range = 3;        // tiles (Chebyshev) a critical's reach overrides the 1-tile melee range with

		double str_damage_bonus_max = 1.0; // melee damage multiplier at max STR (1.0 = +100%), linear from the floor
		// HB-0775 (user, 2026-10-29: "200 AGI should offer 50% more weapon damage"): bow damage at the AGI cap
		double agi_damage_bonus_max = 0.5;
		physical_rules physical;           // HB-0770: hit, block, location, absorb and critical rules

		pool_formula max_hp; // VIT*3 + Level*2 + STR/2 (original)
		pool_formula max_mp; // MAG*2 + Level*2 + INT/2
		pool_formula max_sp; // STR*2 + Level*2

		// Run cost and hunger (see decisions/server-tuning.md).
		int hunger_max = 100;                    // full hunger; the regen penalty when low is a later slice
		double run_stamina_per_tile = 0.5;       // SP spent per tile run (0.5 = 1 SP per 2 tiles)
		double hunger_percent_per_stamina = 0.05; // hunger % drained per SP spent running (0.05 = 1% per 20 SP)
		double regen_hunger_percent = 1.0;       // hunger % spent once per passive-regen tick that restores anything
		double run_regen_pause_seconds = 1.5;    // seconds SP regen pauses after a running step

		regen_config regen_hp; // per-pool passive regen (see regen_config)
		regen_config regen_mp;
		regen_config regen_sp;

		// per-stat hard cap, also the level-up allocation ceiling. There is no total cap: what the seven stats can
		// sum to follows from the creation points, the level cap and points per level (stat_total_max).
		int stat_cap_per = 200;

		hb::shared::game::pvp_rules pvp; // the two PvP damage gates (shared/game/relationship.h), both symmetric
		criminal_config criminal;        // the criminal brand: mutual-combat window, per-kill increment, death decay
		spell_tuning spells;             // spell-outcome dials the catalog has no column for
		ranged_config ranged;            // a bow shot's reach and falloff

		double corpse_linger_seconds = 1.5; // seconds a slain creature's body stays before the server retires it
		// Tiles: the least aggro radius an aggressive creature gets, whatever sight_range its template authors
		// (user, 2026-10-01; see decisions/server-tuning.md). 0 = no floor.
		int creature_min_sight_range_tiles = 4;
		// Seconds between the tries a posted creature makes at a post another body holds, standing beside it
		// meanwhile (user, 2026-10-01, HB-0274; see decisions/server-tuning.md). Must be positive.
		double creature_post_retry_seconds = 30.0;
		// Seconds a chase the terrain offers no path for may go with no progress - no nearer to its target, no
		// strike attempted - before the creature gives up (user, 2026-10-01, HB-0278; see
		// decisions/server-tuning.md). Must be positive.
		double creature_chase_give_up_seconds = 10.0;
		// The most seconds a creature will not acquire again the target it gave up on; given up outside its wander
		// range, arriving home ends it sooner (user, 2026-10-01, HB-0278; see decisions/server-tuning.md). Must
		// be positive.
		double creature_give_up_ignore_seconds = 30.0;

		int weapon_wear_per_hit = 1; // durability a landed hit takes off the attacker's weapon
		int armor_wear_per_hit = 1;  // durability a hit taken takes off one random worn piece
		int bow_shots_per_wear = 3;  // HB-0779: a bow takes weapon_wear_per_hit once per this many shots
		// The share of max HP the Revive button stands a player up with; MP and SP are left as they were.
		double revive_hp_fraction = 1.0;
		// Critical strikes (HB-0568). 0 = the cap is level / 10 as ever; above 0 it is this for every level.
		int critical_strike_cap_override = 0;
		// True = a critical never spends a strike and the count is held at the cap.
		bool critical_strikes_unlimited = false;

		[[nodiscard]] bool operator==(const combat_config&) const = default;
	};

	// A bow wears at least once per shot: fewer than one shot per wear would never come round.
	inline constexpr int min_bow_shots_per_wear = 1;

	// Builds a combat_config from the worldserver.json "combat" object, already checked against the key table
	// (world_config.h: types, ranges, unknown keys). A missing key keeps its seeded default; an empty object gives
	// the defaults, which the key table reads from here.
	[[nodiscard]] combat_config parse_combat_config(const nlohmann::json& combat);

	// The combat.location.weights key naming a hit location ("body", "legs", "arms", "head", "shield").
	[[nodiscard]] std::string_view hit_location_name(hb::shared::game::hit_location location);

#ifdef DEF_CLAUDE_TESTING
	// `default_combat` is the "combat" block a fresh worldserver.json is written with (the key table's defaults):
	// it must parse to the seeded defaults (HB-0147, HB-0148).
	[[nodiscard]] bool self_test_combat_config(const nlohmann::json& default_combat);
#endif

} // namespace hb::server
