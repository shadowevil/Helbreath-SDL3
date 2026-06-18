#include "shared/game/entity.h"

namespace hb::shared::game
{

namespace
{

constexpr double milliseconds_per_second = 1000.0;

}

void entity::turn(int delta)
{
	const int count = static_cast<int>(direction_count);
	m_direction = static_cast<std::uint8_t>(((m_direction + delta) % count + count) % count);
}

void entity::start_move(direction dir, bool running)
{
	const tile_delta delta = direction_delta(dir);
	// logical tile jumps to the destination now (tile-true); the render slide runs from the old tile
	m_from_tile_x = m_tile_x;
	m_from_tile_y = m_tile_y;
	m_tile_x = static_cast<std::int16_t>(m_tile_x + delta.dx);
	m_tile_y = static_cast<std::int16_t>(m_tile_y + delta.dy);
	set_direction(static_cast<std::uint8_t>(dir));
	start_action(running ? run_action() : walk_action());
}

void entity::slide_to(std::int16_t to_x, std::int16_t to_y, direction dir, bool running)
{
	m_from_tile_x = m_tile_x;
	m_from_tile_y = m_tile_y;
	m_tile_x = to_x;
	m_tile_y = to_y;
	set_direction(static_cast<std::uint8_t>(dir));
	start_action(running ? run_action() : walk_action());
}

void entity::start_lunge(direction dir, std::uint8_t action)
{
	const tile_delta delta = direction_delta(dir);
	m_from_tile_x = m_tile_x;
	m_from_tile_y = m_tile_y;
	m_tile_x = static_cast<std::int16_t>(m_tile_x + delta.dx);
	m_tile_y = static_cast<std::int16_t>(m_tile_y + delta.dy);
	set_direction(static_cast<std::uint8_t>(dir));
	start_action(action);  // plays the attack (clears m_lunging), so set the flag AFTER it
	m_lunging = true;      // the renderer slides from_tile -> tile across this action's duration
}

double entity::action_duration(std::uint8_t action) const
{
	double seconds = action_duration_seconds(action_timing_at(action));
	// a frame hold on the CURRENT action lengthens it by the extra periods it dwells on the held frame
	if (m_hold_extra > 0 && action == m_action)
	{
		seconds += static_cast<double>(m_hold_extra) *
		           (action_timing_at(action).frame_period_ms / milliseconds_per_second);
	}
	return seconds;
}

double entity::animation_phase() const
{
	const action_timing& timing = action_timing_at(m_action);
	const double period_seconds = timing.frame_period_ms / milliseconds_per_second;
	return period_seconds > 0.0 ? m_anim_elapsed / period_seconds : 0.0;
}

double entity::move_progress(double extra_seconds) const
{
	const double duration = action_duration(m_action);
	if (duration <= 0.0)
	{
		return 1.0;
	}
	const double progress = (m_action_elapsed + extra_seconds) / duration;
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
	m_action_elapsed = 0.0; // the slide clock always restarts: each tile-step is its own [0,1] ramp
	m_action_finished = false;
	m_lunging = false;   // a normal action change ends any dash lunge (the lunge sets this again right after)
	m_hold_extra = 0;    // ...and clears any frame hold (the dash sets it again right after)
	return true;
}

void entity::advance(double step_seconds)
{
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
	const double period_seconds = timing.frame_period_ms / milliseconds_per_second;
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
