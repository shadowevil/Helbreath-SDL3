#pragma once

#include <cstddef>

namespace hb::shared::game
{

	// Generic animation primitives shared by every entity kind. These carry NO per-kind action
	// vocabulary - the player's 12-action set lives in entity_action.h, a creature's 5-action set in
	// creature.h, etc. The base entity (entity.h) depends only on this header, so no entity kind's
	// action table is baked into the generic simulation.

	// Number of facing directions, 0-7 clockwise from north (see direction.h). 4 = south faces the
	// camera. The direction-major sprite layout (frame_index) keys off this.
	constexpr std::size_t direction_count = 8;

	// One action's sprite-frame timing. Each entity kind owns a table of these, one per action.
	struct action_timing
	{
		int frame_period_ms;              // time one sprite frame stays on screen
		std::size_t frames_per_direction; // animation length per facing direction
		bool loops;                       // looping actions repeat; one-shot actions finish and hold
	};

	// Milliseconds per second - the shared unit for the ms-based frame-timing conversions (frame periods and
	// swing durations are authored in ms; every entity kind divides by this instead of re-declaring 1000.0).
	constexpr double ms_per_second = 1000.0;

	// Full duration of one animation cycle (a one-shot action finishes after this).
	constexpr double action_duration_seconds(const action_timing& timing)
	{
		return timing.frame_period_ms * static_cast<double>(timing.frames_per_direction) / ms_per_second;
	}

	// Frame layout shared by every restructured action sheet: frames are direction-major - all frames
	// of direction 0, then direction 1, and so on. The shared converter (assetc recipes) packs entity
	// and player paks this way, so this single index function serves every kind.
	constexpr std::size_t frame_index(std::size_t direction, std::size_t step,
	                                  std::size_t frames_per_direction)
	{
		return direction * frames_per_direction + step;
	}

} // namespace hb::shared::game
