#pragma once

#include "shared/game/animation_table.h"
#include "shared/game/entity.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace hb::shared::game
{

	// A generic world creature (monster / npc) with a stable display_id for its art; one needing its own logic
	// derives from creature or entity.
	class creature : public entity
	{
	public:
		creature() = default;
		explicit creature(std::uint16_t display_id)
		{
			set_display_id(display_id);
		}

		// keep the generic index overload visible alongside the typed one
		using entity::start_action;
		bool start_action(creature_action next)
		{
			return entity::start_action(static_cast<std::uint8_t>(next));
		}

		// Retime the attack so one full swing lasts `seconds` (the streamed attack_delay_ms). Call AFTER
		// set_sheet_frame_counts, whose real frame count it uses.
		void set_attack_swing_seconds(double seconds)
		{
			retime_action(creature_action::attack, seconds);
		}

		// Retime the walk so one full cycle - one tile's glide - lasts `seconds` (creatures.walk_ms, HB-0394), keeping
		// the frame count: the slide and the leg cycle share this one clock. <= 0 keeps the default. The client calls it
		// AFTER set_sheet_frame_counts, which re-keys from the default table and would undo it.
		void set_walk_seconds(double seconds)
		{
			retime_action(creature_action::walk, seconds);
		}

		// Re-key this instance's timing to the art's REAL per-direction frame counts, keeping each action's authored
		// DURATION, so frames never stride into a neighbouring direction and the server's pacing still matches.
		void set_sheet_frame_counts(const std::vector<std::uint8_t>& frames_per_direction) override
		{
			const std::size_t n = std::min(frames_per_direction.size(), creature_action_count);
			for (std::size_t a = 0; a < n; ++a)
			{
				const std::uint8_t real_frames = frames_per_direction[a];
				if (real_frames == 0)
				{
					continue; // a missing/empty sheet for this action: keep its default
				}
				const action_timing& base = animations().creature[a];
				const int total_ms =
					base.frame_period_ms * static_cast<int>(base.frames_per_direction);
				m_timings[a].frames_per_direction = real_frames;
				// round to nearest; never let a period collapse to zero
				m_timings[a].frame_period_ms =
					std::max(1, (total_ms + real_frames / round_half_divisor) / real_frames);
				m_timings[a].loops = base.loops;
			}
		}

	protected:
		[[nodiscard]] std::uint8_t action_count() const override
		{
			return static_cast<std::uint8_t>(creature_action_count);
		}

		[[nodiscard]] const action_timing& action_timing_at(std::uint8_t action) const override
		{
			return m_timings[action];
		}

		[[nodiscard]] std::uint8_t rest_action() const override
		{
			return static_cast<std::uint8_t>(creature_action::stand);
		}

		[[nodiscard]] std::uint8_t walk_action() const override
		{
			return static_cast<std::uint8_t>(creature_action::walk);
		}

		// creatures have no separate run gait: run_action() defaults to walk_action()

		// every step restarts the leg cycle at frame 0, as 1999 did for every motion (HB-0394): a step that lands
		// mid-walk (a cadence shorter than the walk) starts its own cycle rather than continuing the last one
		[[nodiscard]] bool restarts_walk_per_step() const override { return true; }

		[[nodiscard]] bool can_start(std::uint8_t next) const override
		{
			static_cast<void>(next);
			return action() != static_cast<std::uint8_t>(creature_action::dying) || action_finished();
		}

	private:
		// One full cycle of `action` lasts `seconds` over its current frame count; <= 0 keeps the timing. Timing is
		// authored in ms-per-frame (units::milliseconds_per_second, shared by every kind).
		void retime_action(creature_action action, double seconds)
		{
			if (seconds <= 0.0)
			{
				return;
			}
			action_timing& timing = m_timings[static_cast<std::size_t>(action)];
			const int frames = std::max(1, static_cast<int>(timing.frames_per_direction));
			timing.frame_period_ms = std::max(
				1, static_cast<int>(seconds * units::milliseconds_per_second / frames + round_to_nearest_ms));
		}

		// adding half the divisor before dividing rounds to nearest instead of down
		static constexpr int round_half_divisor = 2;
		// adding half a millisecond before truncating rounds a period to the nearest ms
		static constexpr double round_to_nearest_ms = 0.5;

		// per-INSTANCE timing: the process table (animations()), re-keyed by set_sheet_frame_counts() to this display_id's own sheets
		std::array<action_timing, creature_action_count> m_timings = animations().creature;
	};

} // namespace hb::shared::game
