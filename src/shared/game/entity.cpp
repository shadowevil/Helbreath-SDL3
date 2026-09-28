#include "shared/game/entity.h"

#include <algorithm>
#include <cmath>

namespace hb::shared::game
{
	namespace
	{

		// A step covers exactly one tile, so a slide should never have much more than one tile to cover. Past
		// this the gap is not animation jitter - it is a burst of buffered steps, a teleport, or a genuine
		// desync - and gliding it would read as the sprite flying across the map, so it is snapped instead.
		// Measured as CHEBYSHEV distance (max of the two axes) from where the entity is currently drawn to the
		// destination, which makes one 8-way step exactly 1.0 whether it is straight or diagonal.
		//
		// 2.0 = the nominal tile plus one whole tile of accumulated lag. It doubles as the catch-up speed cap:
		// a slide keeps its nominal duration however far it has to travel, so the sprite covers `distance` tiles
		// in one step-time and can never move faster than 2x its gait before the snap takes over.
		constexpr double slide_snap_distance_tiles = 2.0;

	} // namespace

	void entity::turn(int delta)
	{
		const int count = static_cast<int>(direction_count);
		m_direction = static_cast<std::uint8_t>(((m_direction + delta) % count + count) % count);
	}

	void entity::start_move(direction dir, bool running)
	{
		// A STEP IS slide_to WITH THE DESTINATION DERIVED FROM THE FACING, and nothing else - the two used to
		// be two copies of the same seven lines, which is one edit away from a locally predicted step and a
		// streamed remote's step pacing their slides differently.
		const tile_delta delta = direction_delta(dir);
		slide_to(static_cast<std::int16_t>(m_tile_x + delta.dx), static_cast<std::int16_t>(m_tile_y + delta.dy),
		         dir, running);
	}

	void entity::slide_to(std::int16_t to_x, std::int16_t to_y, direction dir, bool running)
	{
		// Read where the entity is DRAWN before anything below moves the tile: the new slide continues from
		// that exact sub-tile position, so a step that starts before the previous one finished on screen does
		// not pop forward onto the logical tile first.
		const double origin_x = slide_position_x();
		const double origin_y = slide_position_y();
		// logical tile jumps to the destination now (tile-true); the render slide catches up behind it
		m_tile_x = to_x;
		m_tile_y = to_y;
		set_direction(static_cast<std::uint8_t>(dir));
		const std::uint8_t gait = running ? run_action() : walk_action();
		start_action(gait);
		// the gait's own duration, not the current action's: a refused action change (dying) still moved the
		// tile, so the slide must still be paced like the step it was
		begin_slide(origin_x, origin_y, action_duration(gait));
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
		const double gap_x = static_cast<double>(m_tile_x) - origin_x;
		const double gap_y = static_cast<double>(m_tile_y) - origin_y;
		const double distance = std::max(std::abs(gap_x), std::abs(gap_y));
		if (duration_seconds <= 0.0 || distance > slide_snap_distance_tiles)
		{
			end_slide(); // nothing to glide over, or a gap too big to be jitter: land on the tile now
			return;
		}
		// Catch-up: the slide keeps the step's NOMINAL duration whatever distance it has to cover, so an
		// entity that is behind travels proportionally faster and drains the backlog instead of accumulating
		// it. Steps arriving every f of a step-time settle at 1/f tiles of travel per slide (f = 1 is the
		// normal one tile), and the excess is absorbed by the first slide allowed to run its full duration.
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
			           (action_timing_at(action).frame_period_ms / ms_per_second);
		}
		return seconds;
	}

	double entity::animation_phase() const
	{
		const action_timing& timing = action_timing_at(m_action);
		const double period_seconds = timing.frame_period_ms / ms_per_second;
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
		// The animation phase restarts only for ONE-SHOT actions (attack / hit / dying each replay from frame
		// 0). Looping actions (stand / walk / run) keep a CONTINUOUS phase even across an action CHANGE, the
		// way the 1999 client's single global frame counter did: a creature that steps walk -> stand (the
		// deliberate on-tile rest) -> walk no longer snaps its legs back to frame 0 each tile, so the gait
		// flows unbroken across the tile-hops. The per-STEP slide clock (m_action_elapsed) still resets below,
		// so each tile is its own [0,1] slide - only the leg phase is made continuous.
		if (!action_timing_at(next).loops)
		{
			m_anim_elapsed = 0.0;
		}
		m_action = next;
		m_action_elapsed = 0.0;
		m_action_finished = false;
		// The RENDER SLIDE is deliberately left running: an action change mid-step (the flinch on being hit,
		// a stop commanded mid-tile) snaps the animation but must not snap the position - the sprite keeps
		// gliding into the tile it is logically already on. Only set_tile (warp / rejected step) snaps it.
		if (m_lunging && is_sliding())
		{
			// A dash is the exception: the renderer paces its slide off the swing's frames, so ending the swing
			// ends the dash. Resolve what it had left onto the destination tile rather than hand it to the
			// linear clock, which sits at a different point on that curve. start_lunge re-seeds right after, so
			// a dash beginning here still starts from where the entity was drawn.
			end_slide();
		}
		m_lunging = false;   // a normal action change ends any dash lunge (the lunge sets this again right after)
		m_hold_extra = 0;    // ...and clears any frame hold (the dash sets it again right after)
		return true;
	}

	void entity::advance(double step_seconds)
	{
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
		m_action_elapsed += step_seconds;
		m_anim_elapsed += step_seconds; // animation phase advances alongside (it just is not reset per step)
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
		const double period_seconds = timing.frame_period_ms / ms_per_second;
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

	bool entity::can_start(std::uint8_t next) const
	{
		static_cast<void>(next);
		// base allows everything; derived kinds tighten (e.g. lock dying) and the server's verdict wins
		return true;
	}

} // namespace hb::shared::game
