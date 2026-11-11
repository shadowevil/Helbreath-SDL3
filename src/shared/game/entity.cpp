#include "shared/game/entity.h"

#include <algorithm>
#include <cmath>

namespace hb::shared::game
{

	void entity::turn(int delta)
	{
		const int count = static_cast<int>(direction_count);
		m_direction = static_cast<std::uint8_t>(((m_direction + delta) % count + count) % count);
	}

	void entity::start_move(direction dir, bool running)
	{
		// a step is slide_to with the destination derived from the facing, so predicted and streamed steps pace alike
		const tile_delta delta = direction_delta(dir);
		slide_to(static_cast<std::int16_t>(m_tile_x + delta.dx), static_cast<std::int16_t>(m_tile_y + delta.dy),
		         dir, running, true);
	}

	void entity::slide_to(std::int16_t to_x, std::int16_t to_y, direction dir, bool running, bool chain_overshoot)
	{
		// a step chained straight off a slide that just completed inherits the time the clock ran past that slide's end
		// (HB-0728): the 1/60 s tick rounds a step up, and discarding the remainder froze the entity at every tile seam.
		// Only an overshoot within the last tick counts - a longer rest is a real pause and starts from 0.
		const double overshoot = m_slide_elapsed - m_slide_duration;
		const bool chained = chain_overshoot && m_slide_duration > 0.0 && overshoot >= 0.0 &&
		                     overshoot <= m_last_advance_seconds;
		const double carried = chained ? overshoot : 0.0;
		// read where the entity is DRAWN before the tile moves, so the new slide continues from that sub-tile position
		const double origin_x = slide_position_x();
		const double origin_y = slide_position_y();
		// logical tile jumps to the destination now (tile-true); the render slide catches up behind it
		m_tile_x = to_x;
		m_tile_y = to_y;
		set_direction(static_cast<std::uint8_t>(dir));
		const std::uint8_t gait = running ? run_action() : walk_action();
		// 1999 restarted the leg cycle at frame 0 on every motion (MapData.cpp bSetOwner, HB-0394): a walk begun from
		// rest does too, and so does every step of a kind that restarts per step; a held walk keeps its phase
		const bool continues_walk = is_moving_action(m_action);
		if (start_action(gait) && (!continues_walk || restarts_walk_per_step()))
		{
			m_anim_elapsed = 0.0; // the phase only: the action and slide clocks run exactly as before
		}
		// the gait's own duration, not the current action's: a refused action change (dying) still moved the
		// tile, so the slide must still be paced like the step it was
		begin_slide(origin_x, origin_y, action_duration(gait));
		if (m_slide_duration > 0.0)
		{
			m_slide_elapsed = carried; // begin_slide zeroed it; a snapped slide (duration 0) has no clock to seed
		}
	}

	void entity::start_lunge(direction dir, std::uint8_t action)
	{
		const tile_delta delta = direction_delta(dir);
		const double origin_x = slide_position_x();
		const double origin_y = slide_position_y();
		m_tile_x = static_cast<std::int16_t>(m_tile_x + delta.dx);
		m_tile_y = static_cast<std::int16_t>(m_tile_y + delta.dy);
		set_direction(static_cast<std::uint8_t>(dir));
		start_action(action);  // plays the attack (clears m_lunging), so set the flag AFTER it
		m_lunging = true;      // the renderer paces the slide off the swing's frames
		// begins AFTER start_action, which resolves any slide the cleared lunge still had left; the origin was
		// captured above, so this dash still continues from where the entity was drawn
		begin_slide(origin_x, origin_y, action_duration(action));
	}

	double entity::slide_position_x() const
	{
		return m_slide_from_x + (static_cast<double>(m_tile_x) - m_slide_from_x) * move_progress();
	}

	double entity::slide_position_y() const
	{
		return m_slide_from_y + (static_cast<double>(m_tile_y) - m_slide_from_y) * move_progress();
	}

	void entity::begin_slide(double origin_x, double origin_y, double duration_seconds)
	{
		// A slide should never cover much more than one tile (Chebyshev, from where the entity is drawn); past this it
		// is a backlog or a warp and snaps. 2.0 also caps catch-up at twice the gait.
		constexpr double slide_snap_distance_tiles = 2.0;

		const double gap_x = static_cast<double>(m_tile_x) - origin_x;
		const double gap_y = static_cast<double>(m_tile_y) - origin_y;
		const double distance = std::max(std::abs(gap_x), std::abs(gap_y));
		if (duration_seconds <= 0.0 || distance > slide_snap_distance_tiles)
		{
			end_slide(); // nothing to glide over, or a gap too big to be jitter: land on the tile now
			return;
		}
		// catch-up: the slide keeps the step's NOMINAL duration whatever the distance, so a lagging entity drains its
		// backlog instead of accumulating it
		m_slide_from_x = origin_x;
		m_slide_from_y = origin_y;
		m_slide_elapsed = 0.0;
		m_slide_duration = duration_seconds;
	}

	double entity::action_duration(std::uint8_t action) const
	{
		double seconds = action_duration_seconds(action_timing_at(action));
		// a frame hold on the CURRENT action lengthens it by the extra periods it dwells on the held frame
		if (m_hold_extra > 0 && action == m_action)
		{
			seconds += static_cast<double>(m_hold_extra) *
			           (action_timing_at(action).frame_period_ms / units::milliseconds_per_second);
		}
		return seconds;
	}

	void entity::release_frame_hold()
	{
		if (m_hold_extra == 0)
		{
			return;
		}
		m_hold_released = true;
		// the hold ends at m_hold_frame + 1 + extra (animation_step): shrink it so it ends after the current period
		const std::size_t raw_step = static_cast<std::size_t>(animation_phase());
		const std::size_t dwelt = raw_step > m_hold_frame ? raw_step - m_hold_frame : 0;
		m_hold_extra = static_cast<std::uint8_t>(std::min<std::size_t>(dwelt, m_hold_extra));
	}

	double entity::hold_release_progress() const
	{
		const action_timing& timing = action_timing_at(m_action);
		if (!frame_hold_released() || m_hold_frame + 1u >= timing.frames_per_direction)
		{
			return 0.0;
		}
		// animation_step's hold shift, continuous: the held frame dwells until hold_end, later frames follow shifted back
		const double hold_end = static_cast<double>(m_hold_frame) + 1.0 + m_hold_extra;
		const double phase = animation_phase();
		const double first = static_cast<double>(m_hold_frame) + 1.0;
		const double position = phase < hold_end ? static_cast<double>(m_hold_frame) : phase - m_hold_extra;
		return std::clamp((position - first) / (static_cast<double>(timing.frames_per_direction) - first), 0.0, 1.0);
	}

	double entity::action_seconds_left() const
	{
		if (m_action_finished)
		{
			return 0.0;
		}
		return std::max(0.0, action_duration(m_action) - m_action_elapsed);
	}

	double entity::animation_phase() const
	{
		const action_timing& timing = action_timing_at(m_action);
		const double period_seconds = timing.frame_period_ms / units::milliseconds_per_second;
		return period_seconds > 0.0 ? m_anim_elapsed / period_seconds : 0.0;
	}

	double entity::move_progress(double extra_seconds) const
	{
		if (m_slide_duration <= 0.0)
		{
			return 1.0; // no slide in flight: the entity is on its logical tile
		}
		const double progress = (m_slide_elapsed + extra_seconds) / m_slide_duration;
		return progress < 0.0 ? 0.0 : (progress > 1.0 ? 1.0 : progress);
	}

	bool entity::start_action(std::uint8_t next)
	{
		if (next >= action_count() || !can_start(next))
		{
			return false;
		}
		// the animation phase restarts only for ONE-SHOT actions; looping ones keep a continuous leg phase across action
		// changes, like 1999's global frame counter (the per-step slide clock still resets)
		if (!action_timing_at(next).loops)
		{
			m_anim_elapsed = 0.0;
		}
		m_action = next;
		m_action_elapsed = 0.0;
		m_action_finished = false;
		// the RENDER SLIDE keeps running: an action change mid-step snaps the animation, never the position
		if (m_lunging && is_sliding())
		{
			// except a dash, whose slide is paced off the swing: ending the swing ends the dash onto its destination tile
			end_slide();
		}
		m_lunging = false;   // a normal action change ends any dash lunge (the lunge sets this again right after)
		m_hold_extra = 0;    // ...and clears any frame hold (the dash sets it again right after)
		return true;
	}

	void entity::advance(double step_seconds, double action_time_scale)
	{
		m_last_advance_seconds = step_seconds;
		// the render slide runs on its own clock, ahead of the action gate below: a slide that outlives the
		// one-shot which interrupted it (a flinch during a step) must still finish gliding into its tile
		if (m_slide_duration > 0.0)
		{
			m_slide_elapsed += step_seconds;
		}
		const action_timing& timing = action_timing_at(m_action);
		if (m_action_finished && !timing.loops)
		{
			return;
		}
		// HB-0775: only the action and animation clocks take the scale (a slow swing's wind-up); 1.0 is exact
		const double action_step = step_seconds * action_time_scale;
		m_action_elapsed += action_step;
		m_anim_elapsed += action_step; // animation phase advances alongside (it just is not reset per step)
		// finish at the (possibly hold-extended) duration so a held frame plays out before the one-shot ends
		if (!timing.loops && !m_action_finished && m_action_elapsed >= action_duration(m_action))
		{
			m_action_finished = true;
			on_action_finished();
		}
	}

	std::size_t entity::animation_step() const
	{
		const action_timing& timing = action_timing_at(m_action);
		const double period_seconds = timing.frame_period_ms / units::milliseconds_per_second;
		// the displayed frame derives from the CONTINUOUS animation clock, not the per-step slide clock
		std::size_t raw_step = static_cast<std::size_t>(m_anim_elapsed / period_seconds);
		// a frame hold (the dash) dwells on m_hold_frame for extra periods, shifting later frames back by that
		// many slots so the held frame lingers (the down-strike impact)
		if (m_hold_extra > 0 && m_hold_frame < timing.frames_per_direction && raw_step >= m_hold_frame)
		{
			const std::size_t hold_end = static_cast<std::size_t>(m_hold_frame) + 1u + m_hold_extra;
			raw_step = raw_step < hold_end ? m_hold_frame : raw_step - m_hold_extra;
		}
		if (timing.loops)
		{
			return raw_step % timing.frames_per_direction;
		}
		return raw_step < timing.frames_per_direction ? raw_step : timing.frames_per_direction - 1;
	}

	std::size_t entity::animation_frame() const
	{
		return frame_index(m_direction, animation_step(), action_timing_at(m_action).frames_per_direction);
	}

	std::size_t entity::rest_frame() const
	{
		constexpr std::size_t first_step = 0;
		return frame_index(m_direction, first_step, action_timing_at(rest_action()).frames_per_direction);
	}

	bool entity::can_start(std::uint8_t next) const
	{
		static_cast<void>(next);
		// base allows everything; derived kinds tighten (e.g. lock dying) and the server's verdict wins
		return true;
	}

} // namespace hb::shared::game
