#pragma once

#include "shared/game/spell.h" // stat_code

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <span>

namespace hb::shared::game
{

	// --- WHAT A STAT-SCALED OUTCOME PAYS, AND THE ONE PLACE THAT ARITHMETIC LIVES (.claude/design/plans/spells.md 4.74) ---
	//
	// THE SERVER ROLLS WITH IT AND THE CLIENT'S TOOLTIP QUOTES WITH IT. A tooltip holding its own copy would
	// disagree with the roll by construction the first time either one was edited - and a tooltip that disagreed
	// with the roll is the exact lie 4.74 ends: Great Heal's book row read 12-32 while a Spirit-200 caster healed
	// 109-291. world_runtime::roll_outcome_magnitude calls scaled_magnitude on every roll, and the client binds
	// every stat-scaled tooltip token through scaled_band / status_tick_range, so no second copy exists to drift.

	// The seven primary stats in their canonical order - str, vit, dex, int, mag, spi, agi. It is the order
	// stat_code numbers them from 1, and the order the seven-stat array rides the wire in
	// (protocol.h character_stat_count, which the world server asserts is this same number).
	inline constexpr std::size_t primary_stat_count = 7;

	// scale_percent_per is a PERCENT of the roll per point, so the arithmetic divides by this.
	inline constexpr double magnitude_percent_divisor = 100.0;

	// THE LOWEST AMOUNT A PERIODIC STATUS TICK CAN ROLL. A tick rolls [this, magnitude] in the world server's status
	// sweep, so it is the bottom of every per-tick band a tooltip quotes as well as the bottom of the roll itself.
	inline constexpr int status_tick_roll_min = 1;

	// ONE STAT-SCALED MAGNITUDE AS AUTHORED: a spell_outcomes row's range, bonus and scaling - UNSCALED, and with
	// the bonus NOT folded into the range. It is the unit the spell cache row carries per tooltip band (protocol.h,
	// spell_cache_row), and it only becomes numbers against somebody's stats.
	struct magnitude_band
	{
		int magnitude_min = 0;
		int magnitude_max = 0;
		int magnitude_bonus = 0; // added AFTER the scaling: a guaranteed floor the stat must not multiply
		stat_code scale_stat = stat_code::none;
		int scale_floor = 0;            // points at or below this contribute nothing
		double scale_percent_per = 0.0; // + this % of the ROLL per point above the floor
	};

	// a band once it has been computed for one reader
	struct magnitude_range
	{
		int min = 0;
		int max = 0;
	};

	// The value of the stat `code` names, out of a seven-stat array in canonical order. `none` - and any code this
	// build does not know - contributes 0, which scales nothing: the answer the server's roll has always given it.
	[[nodiscard]] constexpr int primary_stat_of(stat_code code, std::span<const int, primary_stat_count> stats)
	{
		const auto ordinal = static_cast<std::size_t>(code);
		if (ordinal == 0 || ordinal > primary_stat_count)
		{
			return 0;
		}
		return stats[ordinal - 1];
	}

	// THE FORMULA. The roll, scaled by the stat above the floor and rounded half away from zero, then the bonus,
	// never below 0:
	//
	//     lround(rolled * (1 + max(0, stat - scale_floor) * scale_percent_per / 100)) + magnitude_bonus
	//
	// THE ORDER IS WHY THE BONUS IS ITS OWN COLUMN. And the expression is evaluated in exactly the order the
	// server's roll always evaluated it, so a double that rounds one way in the roll cannot round the other way in
	// a tooltip. Seeded to reproduce the 1999 MAG/3.3 percent exactly, so no 1999 constant is read at runtime.
	[[nodiscard]] inline int scaled_magnitude(int rolled, const magnitude_band& band, int stat_value)
	{
		const int above_floor = std::max(0, stat_value - band.scale_floor);
		if (above_floor > 0 && band.scale_percent_per > 0.0)
		{
			rolled = static_cast<int>(
				std::lround(rolled * (1.0 + above_floor * band.scale_percent_per / magnitude_percent_divisor)));
		}
		return std::max(0, rolled + band.magnitude_bonus);
	}

	// WHAT A READER WITH THIS STAT GETS FROM ONE ROLL OF THE BAND: its two ends, scaled. The formula never falls as
	// the roll rises - a non-negative rate multiplies by at least 1 - so the ends of the roll are the ends of the
	// payout, and every roll in between lands inside them.
	[[nodiscard]] inline magnitude_range scaled_band(const magnitude_band& band, int stat_value)
	{
		return {scaled_magnitude(band.magnitude_min, band, stat_value),
		        scaled_magnitude(band.magnitude_max, band, stat_value)};
	}

	// WHAT ONE TICK OF A PERIODIC STATUS CAN TAKE when this band is the status's magnitude. The magnitude is rolled
	// and scaled ONCE, when the status lands, and every tick then rolls [status_tick_roll_min, magnitude] - so the
	// ceiling is the band's scaled top and the bottom is the tick floor.
	//
	// {0, 0} WHEN NOTHING TICKS, in both of the ways that happens: a row authoring no magnitude_max lands its status
	// with magnitude 0 (both resolvers gate on magnitude_max before they roll), and a magnitude that scales to 0 is
	// skipped by the sweep. PERIODICITY IS NOT IN THE BAND - a band for a status that never ticks is zeroed by
	// whoever builds it (cache_service does), because this function cannot see a tick interval.
	[[nodiscard]] inline magnitude_range status_tick_range(const magnitude_band& band, int stat_value)
	{
		if (band.magnitude_max <= 0)
		{
			return {};
		}
		const int ceiling = scaled_magnitude(band.magnitude_max, band, stat_value);
		if (ceiling <= 0)
		{
			return {};
		}
		return {std::min(status_tick_roll_min, ceiling), ceiling};
	}

} // namespace hb::shared::game
