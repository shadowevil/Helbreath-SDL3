#pragma once

#include "shared/game/entity.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace hb::shared::game
{

	// The canonical entity ACTION ID - the value the server sends ("show entity N doing action A").
	// Every entity pak stores its action sheets in this order; an entity that lacks an action keeps an
	// empty sheet so the index stays stable (uniform layout across all entities). Verified from the
	// original monster draw code: the 1999 mob action slots are stand / walk / attack / damage / dying.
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

	// Default monster animation timing (4 frames per direction, modern-feel periods - timing is ours to
	// author, not bound to 1999). stand/walk loop; the one-shot attack/hit/dying play once and hold the
	// final frame. An entity that needs different timing or frame counts derives from creature and
	// overrides action_timing_at / action_count.
	constexpr std::array<action_timing, creature_action_count> creature_action_timings{{
		{150, 4, true},  // stand
		{80, 4, true},   // walk: a QUICK tile-slide (~320ms) like the 1999 move animation. The creature then
		                 // rests on the tile until its per-creature ATime cadence (world.db move_delay_ms)
		                 // elapses - so total time per tile = ATime, with this as the slide portion. Keeping
		                 // the slide short lets even the fastest creatures (ATime 400) hit their cadence.
		{90, 4, false},  // attack
		{110, 4, false}, // hit
		{140, 4, false}, // dying (holds its final frame)
	}};

	// A generic world creature (monster / npc). Carries the stable display_id - its entity_registry
	// handle - used to resolve its art. Most entities use this default model as-is; one that needs its
	// own logic derives from creature (see amphis.h) or directly from entity.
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

		// Retime the attack animation so one full swing lasts `seconds` - the creature's server-authoritative
		// swing speed (its attack ATime). The client sets this from the streamed attack_delay_ms so a slow
		// creature visibly swings slowly and a fast one quickly, instead of every creature using one fixed
		// attack-animation speed. Call AFTER set_sheet_frame_counts (it uses the real per-direction frame count).
		void set_attack_swing_seconds(double seconds)
		{
			if (seconds <= 0.0)
			{
				return;
			}
			// the swing is authored in ms-per-frame (ms_per_second lives in animation.h, shared by every kind)
			action_timing& timing = m_timings[static_cast<std::size_t>(creature_action::attack)];
			const int frames = std::max(1, static_cast<int>(timing.frames_per_direction));
			timing.frame_period_ms =
				std::max(1, static_cast<int>(seconds * ms_per_second / frames + 0.5));
		}

		// Re-key this instance's timing to the art's REAL per-action frame counts (frames-per-direction
		// from the loaded pak, one entry per action). Each converted entity sheet has its own width
		// (e.g. 4 for amphis, 8 for bunny/cat, and several creatures vary per action), so the default
		// 4-wide table would index frame_index into a NEIGHBOURING direction block - the facing bug. We
		// keep each action's authored total DURATION (period x default_frames) and just re-spread it over
		// the real frame count (period = total / real_frames), so the walk glide stays one cycle per tile
		// and the server - which keeps the nominal table - computes the identical step pacing.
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
				m_timings[a].frame_period_ms = std::max(1, (total_ms + real_frames / 2) / real_frames);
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
		// per-INSTANCE timing: starts at the shared default table, then set_sheet_frame_counts() re-keys it
		// to this entity's actual art so frame_index strides by the real sheet width. Per-instance (not
		// static) because each display_id's sheets have their own frame counts.
		std::array<action_timing, creature_action_count> m_timings = creature_action_timings;
	};

} // namespace hb::shared::game
