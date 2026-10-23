#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace hb::server::fishing
{

	// HB-0715 FISHING RULES: the pure numbers of the authoritative loop (plan fishing_profession.md sect. 2). Every
	// value is a tuning knob from the 2026-10-21 browser simulation, unverified in game.

	// hb_world drop_tables.id of the one catch table every map shares (migration 0128). Stored, so never renumbered.
	inline constexpr std::int64_t catch_table_id = 8;

	// The hidden catch chance climbs on the 1999 cadence: once per this many seconds, capped below a certainty.
	inline constexpr double chance_tick_seconds = 0.5;
	inline constexpr double chance_cap_percent = 99.0;
	// Per tick the chance gains (gain_base + rand * gain_spread) * skill / gain_divisor, the 1999 shape.
	inline constexpr double chance_gain_base = 4.0;
	inline constexpr double chance_gain_spread = 6.0;
	// 200, not the 1999 40 (user, 2026-10-22, HB-0730): a wait of 10-30 s needs a slow climb, so a far-above-you fish
	// mostly runs to the forced pull below while a well-mastered one commits within a few dips of the minimum.
	inline constexpr double chance_gain_divisor = 200.0;
	// The gain's uniform draw runs over [unit_draw_min, unit_draw_max); the pull roll over [pull_roll_min, scale_max).
	inline constexpr double unit_draw_min = 0.0;
	inline constexpr double unit_draw_max = 1.0;
	inline constexpr double pull_roll_min = 0.0;
	// skill = clamp(mastery - difficulty + skill_offset, skill_floor, skill_ceiling): a fish far above you still bites.
	inline constexpr int skill_offset = 40;
	inline constexpr int skill_floor = 5;
	inline constexpr int skill_ceiling = 100;

	// The first nibble comes this long after the cast (an unseen fish swimming over), later ones this far apart. The
	// minimum is the minimum wait (user, 2026-10-22, HB-0730: "10-30 seconds"): no dip, so no pull, comes before it.
	inline constexpr double first_bite_min_seconds = 10.0;
	inline constexpr double first_bite_max_seconds = 12.0;
	// Hard cap: the first dip at or past this long after the cast ends the line, so no line waits longer. It is the
	// pull with cap_bite_chance_percent, else the fish is lost (user, 2026-10-22: "Cap is a 50/50 if the fish bites").
	inline constexpr double forced_pull_seconds = 30.0;
	inline constexpr double cap_bite_chance_percent = 50.0;
	inline constexpr double nibble_gap_min_seconds = 0.5;
	inline constexpr double nibble_gap_max_seconds = 1.4;

	// The strike window: window_min + window_span * clamp(mastery - difficulty + skill_offset, 0, window_steps) /
	// window_steps seconds, so 450 ms against a fish far above you up to 1050 ms against an easy one.
	inline constexpr double window_min_seconds = 0.45;
	inline constexpr double window_span_seconds = 0.6;
	inline constexpr int window_steps = 80;
	// The server cannot measure the round trip today: a strike this late past the window still counts (user, 2026-10-22).
	inline constexpr double latency_allowance_seconds = 0.25;

	// A catch raises mastery only when the fish is not far below it: difficulty >= mastery - this.
	inline constexpr int gain_qualifying_gap = 20;

	// Anti-spam only (user, 2026-10-22): a cast this soon after the last attempt (refused ones too) is dropped
	// silently; a catch or a loss clears it.
	inline constexpr double cast_flood_guard_seconds = 0.5;

	// A strike's seq was issued when it is non-zero and less than this far behind the newest, mod 2^16: wide enough for
	// any line's events, narrow enough that a seq "ahead" of the newest reads as never issued across a wrap.
	inline constexpr std::uint16_t issued_seq_window = 0x8000;

	// Difficulty and mastery both run on a 0..100 scale.
	inline constexpr int scale_max = 100;

	inline constexpr double milliseconds_per_second = 1000.0;

	// Mastery as a percent of the profession's skill_max (Fishing tops out at 100, so it is the skill itself).
	[[nodiscard]] constexpr int mastery_percent(int skill, int skill_max)
	{
		if (skill_max <= 0)
		{
			return 0;
		}
		return std::clamp(skill * scale_max / skill_max, 0, scale_max);
	}

	// A fish's difficulty from its value over the catch table: 0 for the cheapest, 100 for the dearest, log-spaced.
	// One value (or a degenerate table) is 0.
	[[nodiscard]] inline int difficulty_of(int value, int value_min, int value_max)
	{
		if (value_min <= 0 || value_max <= value_min || value <= value_min)
		{
			return 0;
		}
		const double span = std::log(static_cast<double>(value_max) / static_cast<double>(value_min));
		const double at = std::log(static_cast<double>(value) / static_cast<double>(value_min));
		return std::clamp(static_cast<int>(std::lround(scale_max * at / span)), 0, scale_max);
	}

	// The 1999 skill term the chance and the window read.
	[[nodiscard]] constexpr int chance_skill(int mastery, int difficulty)
	{
		return std::clamp(mastery - difficulty + skill_offset, skill_floor, skill_ceiling);
	}

	// One tick's gain for a uniform draw `unit` in [0, 1).
	[[nodiscard]] constexpr double chance_gain(int mastery, int difficulty, double unit)
	{
		return (chance_gain_base + unit * chance_gain_spread) * static_cast<double>(chance_skill(mastery, difficulty)) /
		       chance_gain_divisor;
	}

	// The strike window in seconds.
	[[nodiscard]] constexpr double window_seconds(int mastery, int difficulty)
	{
		const int steps = std::clamp(mastery - difficulty + skill_offset, 0, window_steps);
		return window_min_seconds + window_span_seconds * static_cast<double>(steps) / static_cast<double>(window_steps);
	}

	// The window as the wire's u16 milliseconds.
	[[nodiscard]] inline std::uint16_t window_ms(int mastery, int difficulty)
	{
		return static_cast<std::uint16_t>(std::lround(window_seconds(mastery, difficulty) * milliseconds_per_second));
	}

	// Whether a catch of this difficulty raises mastery.
	[[nodiscard]] constexpr bool catch_raises_mastery(int mastery, int difficulty)
	{
		return difficulty >= mastery - gain_qualifying_gap;
	}

} // namespace hb::server::fishing
