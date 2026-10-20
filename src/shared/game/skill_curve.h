#pragma once

#include <algorithm>
#include <cstdint>

namespace hb::shared::game
{

	// THE SKILL GAIN CURVE (HB-0490 sect. 7.8, shared by masteries and professions since HB-0645). The step from
	// value n to n + 1 costs max(floor, ceil(top_step_cost * ((n + 1) / span)^3)) units: steep (cubed, user
	// 2026-10-13), so the step into `span` costs exactly top_step_cost. Pure integer math.

	// One curve's shape: where it tops out, the floor every step costs at least, and the progress units one curve
	// unit is stored as (masteries 1; professions 100, so a fractional gain accumulates deterministically).
	struct skill_curve
	{
		int span = 0;
		std::uint32_t step_cost_floor = 0;
		std::uint32_t progress_scale = 1;
	};

	// What one advance did: the new value and its carried-over progress (in progress units).
	struct skill_advance
	{
		int value = 0;
		std::uint32_t progress = 0;
	};

	// The curve units the step from `from_value` to from_value + 1 costs.
	[[nodiscard]] constexpr std::uint32_t skill_step_cost(const skill_curve& curve, int from_value, int top_step_cost)
	{
		const auto reach = static_cast<std::uint64_t>(std::max(0, from_value + 1));
		const auto top = static_cast<std::uint64_t>(std::max(0, top_step_cost));
		const auto span = static_cast<std::uint64_t>(std::max(1, curve.span));
		const std::uint64_t divisor = span * span * span;
		// integer ceiling: a double rounds some steps up by one
		const std::uint64_t cost = (top * reach * reach * reach + divisor - 1) / divisor;
		return static_cast<std::uint32_t>(std::max<std::uint64_t>(curve.step_cost_floor, cost));
	}

	// Adds `progress_units` (already in the curve's progress scale), stepping while the progress covers a step and
	// carrying the leftover; at curve.span the progress stops (held at 0).
	[[nodiscard]] constexpr skill_advance advance_skill(const skill_curve& curve, int value, std::uint32_t progress,
	                                                   std::uint32_t progress_units, int top_step_cost)
	{
		if (value >= curve.span)
		{
			return skill_advance{.value = curve.span, .progress = 0};
		}
		// 64-bit while summing, so a progress near the u32 top cannot wrap
		std::uint64_t pool = static_cast<std::uint64_t>(progress) + progress_units;
		while (value < curve.span)
		{
			const std::uint64_t cost =
				static_cast<std::uint64_t>(skill_step_cost(curve, value, top_step_cost)) * curve.progress_scale;
			if (pool < cost)
			{
				break;
			}
			pool -= cost;
			++value;
		}
		if (value >= curve.span)
		{
			pool = 0;
		}
		return skill_advance{.value = value, .progress = static_cast<std::uint32_t>(pool)};
	}

} // namespace hb::shared::game
