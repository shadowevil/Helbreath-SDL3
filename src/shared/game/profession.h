#pragma once

#include "shared/game/skill_curve.h"

#include <algorithm>
#include <cstdint>

namespace hb::shared::game
{

	// PROFESSIONS (HB-0645): a gathering skill learned at a trainer (Mining first), NOT a mastery. hb_world
	// professions is the roster, hb_player character_professions the learned rows. Rulings 2026-10-19.

	// hb_world professions.id values the code names. Stored, so never renumbered.
	inline constexpr std::int64_t profession_mining_id = 1;
	inline constexpr std::int64_t profession_cooking_id = 2;
	inline constexpr std::int64_t profession_fishing_id = 3; // HB-0715
	inline constexpr std::int64_t profession_wood_gathering_id = 4; // HB-0750
	inline constexpr std::int64_t profession_herbalism_id = 5;      // HB-0815
	inline constexpr std::int64_t profession_alchemy_id = 6;        // HB-0834

	// hb_world recipes.learn_mode (HB-0834): how a player comes to know a recipe. Stored, so never renumbered.
	enum class recipe_learn_mode : std::uint8_t
	{
		with_profession = 1, // known to everyone with the profession; PUBLIC (the recipes cache); never recorded
		starter = 2,         // granted into character_recipes when the profession is learned; PRIVATE
		discover = 3,        // found by brewing it or read from a note; PRIVATE
		note = 4,            // read from a note only; an experiment never finds it; PRIVATE
	};

	inline constexpr std::int64_t recipe_learn_mode_first = static_cast<std::int64_t>(recipe_learn_mode::with_profession);
	inline constexpr std::int64_t recipe_learn_mode_last = static_cast<std::int64_t>(recipe_learn_mode::note);

	// The least time between two brew_probe_result answers to one player; the latest request wins.
	inline constexpr int brew_probe_interval_ms = 250;

	// hb_world professions.kind (HB-0661): primary professions are taught by a path trainer, secondary ones are cheap
	// extras (fishing, cooking). Stored, so never renumbered.
	enum class profession_kind : std::uint8_t
	{
		primary = 1,
		secondary = 2,
	};

	inline constexpr std::int64_t profession_kind_first = static_cast<std::int64_t>(profession_kind::primary);
	inline constexpr std::int64_t profession_kind_last = static_cast<std::int64_t>(profession_kind::secondary);

	// hb_world recipes (HB-0661): the time one craft takes and how much of a strike's skill gain it earns.
	inline constexpr int recipe_cook_ms_min = 250;
	inline constexpr int recipe_cook_ms_max = 60000;
	inline constexpr int recipe_cook_ms_default = 2000;
	inline constexpr int recipe_skill_gain_percent_max = 100;

	// The skill range. A learn starts at 1 (WoW-like); the curve tops out at 400.
	inline constexpr int profession_skill_start = 1;
	inline constexpr int profession_skill_max = 400;

	// The gain curve: the mastery curve over 400 points instead of 100, the same floor; progress in hundredths of a
	// unit so a strike's fractional weight accumulates deterministically. top_step_cost is per profession
	// (professions.top_step_cost; mining 2500 = a quarter of a weapon mastery's 10000, user 2026-10-19).
	inline constexpr std::uint32_t profession_step_cost_floor = 5;
	inline constexpr std::uint32_t profession_progress_scale = 100;
	inline constexpr skill_curve profession_curve{.span = profession_skill_max,
	                                              .step_cost_floor = profession_step_cost_floor,
	                                              .progress_scale = profession_progress_scale};

	// One profession's own curve: its span is its skill_max (Cooking tops out at 100, Mining at 400), the rest is shared.
	[[nodiscard]] constexpr skill_curve profession_curve_of(int skill_max)
	{
		return skill_curve{.span = skill_max,
		                   .step_cost_floor = profession_step_cost_floor,
		                   .progress_scale = profession_progress_scale};
	}

	// Gain per landed strike, by gap = skill - required_skill: a full unit at gap 0, falling linearly to the floor at
	// profession_gain_falloff_gap and above. The floor is a tunable placeholder (user 2026-10-19).
	inline constexpr int profession_gain_full_percent = 100;
	inline constexpr int profession_gain_floor_percent = 10;
	inline constexpr int profession_gain_falloff_gap = 50;

	// Harvest chance per landed strike: 10% at required_skill, 100% at min(required_skill + 50, skill max), linear
	// between; below required_skill the strike is refused (user 2026-10-19). At required_skill 400 every strike lands.
	inline constexpr int profession_harvest_chance_at_min = 10;
	inline constexpr int profession_harvest_chance_full = 100;
	inline constexpr int profession_harvest_chance_full_gap = 50;

	// The alchemy brew roll (HB-0834, user 2026-11-02 "Easier at the start"): 50% at required_skill, rising linearly
	// to 95% at required_skill + 100 and capped there; 0 below required_skill. Rolled 1..brew_chance_roll_max.
	inline constexpr int brew_chance_at_requirement = 50;
	inline constexpr int brew_chance_cap = 95;
	inline constexpr int brew_chance_rise_gap = 100;
	inline constexpr int brew_chance_roll_max = 100;

	// The bounds of a resource rule's required_skill.
	inline constexpr int profession_required_skill_min = 1;
	inline constexpr int profession_required_skill_max = profession_skill_max;
	inline constexpr int drop_table_rolls_max = 100; // caps the weighted picks one roll makes so a mistyped value cannot stall the world tick

	// Tool wear: one durability per this many landed strikes (counted per session, never persisted).
	inline constexpr int profession_strikes_per_wear = 2;
	// and how much each such wear takes
	inline constexpr int profession_tool_wear = 1;

	// The gain weight of one landed strike, in progress units (hundredths of a curve unit). A gap below 0 (a refused
	// strike) gains nothing.
	[[nodiscard]] constexpr std::uint32_t profession_gain_hundredths(int skill, int required_skill)
	{
		const int gap = skill - required_skill;
		if (gap < 0)
		{
			return 0;
		}
		const int clamped = std::min(gap, profession_gain_falloff_gap);
		const int percent = profession_gain_full_percent -
		                    (profession_gain_full_percent - profession_gain_floor_percent) * clamped /
		                        profession_gain_falloff_gap;
		return static_cast<std::uint32_t>(percent) * profession_progress_scale / profession_gain_full_percent;
	}

	// The percent chance a landed strike harvests; 0 below required_skill.
	[[nodiscard]] constexpr int profession_harvest_chance_percent(int skill, int required_skill)
	{
		const int gap = skill - required_skill;
		if (gap < 0)
		{
			return 0;
		}
		const int span = std::min(profession_harvest_chance_full_gap, profession_skill_max - required_skill);
		if (span <= 0)
		{
			return profession_harvest_chance_full; // required_skill at the cap: the first strike is already full
		}
		const int clamped = std::min(gap, span);
		return profession_harvest_chance_at_min +
		       (profession_harvest_chance_full - profession_harvest_chance_at_min) * clamped / span;
	}

	// The percent chance one brew succeeds (HB-0834); 0 below required_skill.
	[[nodiscard]] constexpr int brew_success_chance_percent(int skill, int required_skill)
	{
		const int gap = skill - required_skill;
		if (gap < 0)
		{
			return 0;
		}
		const int clamped = std::min(gap, brew_chance_rise_gap);
		return brew_chance_at_requirement + (brew_chance_cap - brew_chance_at_requirement) * clamped / brew_chance_rise_gap;
	}

	// A rock's bonus-drop (gem) chance in permille, linear from its value at required_skill to its value at the skill
	// cap; a rule whose required_skill is the cap uses the cap value (HB-0662).
	[[nodiscard]] constexpr int profession_drop_chance_permille(int skill, int required_skill, int at_requirement,
	                                                            int at_max)
	{
		const int span = profession_skill_max - required_skill;
		if (span <= 0)
		{
			return at_max;
		}
		const int clamped = std::clamp(skill - required_skill, 0, span);
		return at_requirement + (at_max - at_requirement) * clamped / span;
	}

	// WOOD GATHERING (HB-0750, user 2026-10-27): a tree holds logs instead of a harvest chance. Each log takes a
	// random count of landed strikes, 10-20 at skill 1 and 5-10 at skill 400, both ends moving linearly between.
	// A tree's logs roll in [this, its rule's hits_to_deplete]: it always yields at least three.
	inline constexpr int wood_logs_min = 3;
	inline constexpr int wood_strikes_low_at_start = 10;
	inline constexpr int wood_strikes_high_at_start = 20;
	inline constexpr int wood_strikes_low_at_max = 5;
	inline constexpr int wood_strikes_high_at_max = 10;
	// A log's draw is uniform in [0, this): the fraction of its strike range it needs, so a tree shared by players of
	// different skill asks each of them for the same share of their own range.
	inline constexpr int wood_log_draw_scale = 1000;
	// A felled tree returns at its own spot this long after it fell (world clock seconds).
	inline constexpr double tree_respawn_seconds = 1800.0;

	// One end of the strike range at `skill`: linear from at_start (skill start) to at_max (skill max), rounded.
	[[nodiscard]] constexpr int wood_strikes_end(int skill, int at_start, int at_max)
	{
		constexpr int span = profession_skill_max - profession_skill_start;
		const int gap = std::clamp(skill, profession_skill_start, profession_skill_max) - profession_skill_start;
		const int drop = at_start - at_max;
		return at_start - (drop * gap * 2 + span) / (2 * span);
	}

	// The landed strikes a log needs at `skill` for its draw in [0, wood_log_draw_scale).
	[[nodiscard]] constexpr int wood_strikes_per_log(int skill, int draw)
	{
		const int low = wood_strikes_end(skill, wood_strikes_low_at_start, wood_strikes_low_at_max);
		const int high = wood_strikes_end(skill, wood_strikes_high_at_start, wood_strikes_high_at_max);
		const int clamped = std::clamp(draw, 0, wood_log_draw_scale - 1);
		return low + (high - low + 1) * clamped / wood_log_draw_scale;
	}

	static_assert(wood_strikes_per_log(1, 0) == 10 && wood_strikes_per_log(1, wood_log_draw_scale - 1) == 20 &&
	                  wood_strikes_per_log(400, 0) == 5 && wood_strikes_per_log(400, wood_log_draw_scale - 1) == 10 &&
	                  wood_strikes_per_log(200, 0) == 8 && wood_strikes_per_log(200, wood_log_draw_scale - 1) == 15,
	              "HB-0750: 10-20 strikes a log at skill 1, 5-10 at 400, linear between");

	// HERBALISM (HB-0815, user 2026-10-31): a wild plant picked by hand in a 2 s server-timed wait. The success chance
	// is linear in the player's skill (not the gap): 20% at skill 1, 80% at 400. A ruin uses the plant up too.
	inline constexpr int herb_success_permille_at_start = 200;
	inline constexpr int herb_success_permille_at_max = 800;
	// The per-mille roll's top: a chance of c succeeds when range(1, this) <= c.
	inline constexpr int herb_success_permille_scale = 1000;
	// The pick's wait, also sent to the client as herb_gather_state.gather_ms.
	inline constexpr int herb_gather_ms = 2000;
	// Chebyshev tiles from the player to the plant; plants never block, so standing on it (0) is allowed.
	inline constexpr int herb_gather_range_tiles = 1;
	// A used plant's slot returns uniformly within [min, max] seconds ("within 30 minutes").
	inline constexpr int herb_respawn_seconds_min = 900;
	inline constexpr int herb_respawn_seconds_max = 1800;

	// The per-mille success chance at `skill`: 200 + 600 * (skill - 1) / 399, clamped to the skill range.
	[[nodiscard]] constexpr int herb_success_permille(int skill)
	{
		constexpr int span = profession_skill_max - profession_skill_start;
		const int gap = std::clamp(skill, profession_skill_start, profession_skill_max) - profession_skill_start;
		return herb_success_permille_at_start + (herb_success_permille_at_max - herb_success_permille_at_start) * gap / span;
	}

	static_assert(herb_success_permille(1) == 200 && herb_success_permille(400) == 800 &&
	                  herb_success_permille(0) == 200 && herb_success_permille(500) == 800 &&
	                  herb_success_permille(200) == 499,
	              "HB-0815: 20% at skill 1, 80% at 400, linear in the skill");

	static_assert(profession_gain_hundredths(1, 1) == 100 && profession_gain_hundredths(26, 1) == 55 &&
	                  profession_gain_hundredths(51, 1) == 10 && profession_gain_hundredths(300, 1) == 10 &&
	                  profession_gain_hundredths(0, 1) == 0,
	              "the gain falloff of HB-0645: 100% at gap 0, linear to 10% at gap 50");
	static_assert(profession_harvest_chance_percent(1, 1) == 10 && profession_harvest_chance_percent(26, 1) == 55 &&
	                  profession_harvest_chance_percent(51, 1) == 100 && profession_harvest_chance_percent(0, 1) == 0,
	              "the harvest chance of HB-0645: 10% at the minimum, 100% at minimum + 50");
	static_assert(profession_harvest_chance_percent(400, 400) == 100 && profession_harvest_chance_percent(375, 350) == 55 &&
	                  profession_harvest_chance_percent(400, 350) == 100 && profession_harvest_chance_percent(350, 350) == 10,
	              "HB-0662: full chance at min(required_skill + 50, 400); a requirement of 400 always lands");
	static_assert(skill_step_cost(profession_curve, 1, 2500) == 5 && skill_step_cost(profession_curve, 399, 2500) == 2500,
	              "the profession curve: the floor at the bottom, top_step_cost into 400");

} // namespace hb::shared::game
