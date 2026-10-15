#pragma once

#include "shared/util/units.h"

#include <cstddef>

namespace hb::shared::game
{

	// Generic animation primitives with NO per-kind action vocabulary (entity_action.h, creature.h own those), so
	// the base entity bakes in no kind's table.

	// Number of facing directions, 0-7 clockwise from north (see direction.h). 4 = south faces the
	// camera. The direction-major sprite layout (frame_index) keys off this.
	constexpr std::size_t direction_count = 8;

	// One action's sprite-frame timing. Each entity kind owns a table of these, one per action.
	struct action_timing
	{
		int frame_period_ms = 0;              // time one sprite frame stays on screen
		std::size_t frames_per_direction = 0; // animation length per facing direction
		bool loops = false;                   // looping actions repeat; one-shot actions finish and hold

		[[nodiscard]] constexpr bool operator==(const action_timing&) const = default;
	};

	// Full duration of one animation cycle (a one-shot action finishes after this).
	constexpr double action_duration_seconds(const action_timing& timing)
	{
		return timing.frame_period_ms * static_cast<double>(timing.frames_per_direction) /
		       units::milliseconds_per_second;
	}

	// Every action sheet is direction-major (all of direction 0's frames, then direction 1's ...), as the shared
	// converter packs them, so one index function serves every kind.
	constexpr std::size_t frame_index(std::size_t direction, std::size_t step,
	                                  std::size_t frames_per_direction)
	{
		return direction * frames_per_direction + step;
	}

} // namespace hb::shared::game
