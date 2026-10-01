#pragma once

#include "shared/game/entity.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace hb::shared::game
{

	// The canonical entity ACTION ID the server sends; every entity pak stores its sheets in this order, an absent
	// action keeping an empty sheet (the 1999 mob slots: stand / walk / attack / damage / dying).
	enum class creature_action : std::uint8_t
	{
		stand,
		walk,
		attack,
		hit,
		dying,
		count,
	};

	constexpr std::size_t creature_action_count = static_cast<std::size_t>(creature_action::count);

	// Default monster timing (4 frames per direction, our own periods): stand/walk loop, the one-shots hold their
	// final frame. A kind with other needs overrides action_timing_at / action_count.
	constexpr std::array<action_timing, creature_action_count> creature_action_timings{{
		{150, 4, true},  // stand
		{80, 4, true},   // walk: a QUICK tile-slide (~320ms); the creature then rests until its ATime cadence
		                 // (move_delay_ms), so even the fastest (ATime 400) keeps pace
		{90, 4, false},  // attack
		{110, 4, false}, // hit
		{140, 4, false}, // dying (holds its final frame)
	}};

	// A generic world creature (monster / npc) with a stable display_id for its art; one needing its own logic
	// derives from creature (see amphis.h) or entity.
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
			if (seconds <= 0.0)
			{
				return;
			}
			// the swing is authored in ms-per-frame (units::milliseconds_per_second, shared by every kind)
			action_timing& timing = m_timings[static_cast<std::size_t>(creature_action::attack)];
			const int frames = std::max(1, static_cast<int>(timing.frames_per_direction));
			timing.frame_period_ms =
				std::max(1, static_cast<int>(seconds * units::milliseconds_per_second / frames + 0.5));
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
				const action_timing& base = creature_action_timings[a];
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

		[[nodiscard]] bool can_start(std::uint8_t next) const override
		{
			static_cast<void>(next);
			return action() != static_cast<std::uint8_t>(creature_action::dying) || action_finished();
		}

	private:
		// adding half the divisor before dividing rounds to nearest instead of down
		static constexpr int round_half_divisor = 2;

		// per-INSTANCE timing: the default table, re-keyed by set_sheet_frame_counts() to this display_id's own sheets
		std::array<action_timing, creature_action_count> m_timings = creature_action_timings;
	};

} // namespace hb::shared::game
