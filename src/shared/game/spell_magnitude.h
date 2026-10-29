#pragma once

#include "shared/game/spell.h" // stat_code

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <span>

namespace hb::shared::game
{

	// WHAT A STAT-SCALED OUTCOME PAYS - the ONE copy of that arithmetic (.claude/design/plans/partial/spells.md 4.74): the
	// server's roll and the client's tooltip both call it, so the two cannot drift.

	// The seven primary stats in canonical order (str, vit, dex, int, mag, spi, agi): stat_code's order from 1 and
	// the wire's (protocol.h character_stat_count).
	inline constexpr std::size_t primary_stat_count = 7;

	// scale_percent_per is a PERCENT of the roll per point, so the arithmetic divides by this.
	inline constexpr double magnitude_percent_divisor = 100.0;

	// THE LOWEST AMOUNT A PERIODIC STATUS TICK CAN ROLL. A tick rolls [this, magnitude] in the world server's status
	// sweep, so it is the bottom of every per-tick band a tooltip quotes as well as the bottom of the roll itself.
	inline constexpr int status_tick_roll_min = 1;

	// ONE STAT-SCALED MAGNITUDE AS AUTHORED: range, bonus and scaling, UNSCALED and with the bonus apart - the unit a
	// spell cache row carries per tooltip band.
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

	// THE FORMULA, in the server roll's own evaluation order (seeded to reproduce 1999's MAG/3.3 percent):
	// lround(rolled * (1 + max(0, stat - scale_floor) * scale_percent_per / 100)) + magnitude_bonus, never below 0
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

	// the two ends of one roll of the band for this stat; the formula never falls as the roll rises, so every roll
	// lands between them
	[[nodiscard]] inline magnitude_range scaled_band(const magnitude_band& band, int stat_value)
	{
		return {scaled_magnitude(band.magnitude_min, band, stat_value),
		        scaled_magnitude(band.magnitude_max, band, stat_value)};
	}

	// What one tick of a periodic status can take: [status_tick_roll_min, the band's scaled top], or {0, 0} when
	// nothing ticks. Periodicity is not in the band - its builder zeroes a non-ticking one (cache_service does).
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
