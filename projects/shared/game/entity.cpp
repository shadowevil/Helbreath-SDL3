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
	start_action(running ? entity_action::run : entity_action::walk_peace);
}

void entity::slide_to(std::int16_t to_x, std::int16_t to_y, direction dir, bool running)
{
	m_from_tile_x = m_tile_x;
	m_from_tile_y = m_tile_y;
	m_tile_x = to_x;
	m_tile_y = to_y;
	set_direction(static_cast<std::uint8_t>(dir));
	start_action(running ? entity_action::run : entity_action::walk_peace);
}

double entity::move_progress(double extra_seconds) const
{
	const double duration = action_duration_seconds(m_action);
	if (duration <= 0.0)
	{
		return 1.0;
	}
	const double progress = (m_action_elapsed + extra_seconds) / duration;
	return progress < 0.0 ? 0.0 : (progress > 1.0 ? 1.0 : progress);
}

bool entity::start_action(entity_action next)
{
	if (next >= entity_action::count || !can_start(next))
	{
		return false;
	}
	// Restart the animation phase only on a genuine action CHANGE, or for one-shot actions (each play
	// restarts). Re-issuing the SAME looping action - e.g. run -> run at every tile-step - leaves the
	// phase running, so the walk/run cycle is continuous across tiles rather than re-snapped to frame 0.
	if (next != m_action || !timing_of(next).loops)
	{
		m_anim_elapsed = 0.0;
	}
	m_action = next;
	m_action_elapsed = 0.0; // the slide clock always restarts: each tile-step is its own [0,1] ramp
	m_action_finished = false;
	return true;
}

void entity::advance(double step_seconds)
{
	const action_timing& timing = timing_of(m_action);
	if (m_action_finished && !timing.loops)
	{
		return;
	}
	m_action_elapsed += step_seconds;
	m_anim_elapsed += step_seconds; // animation phase advances alongside (it just is not reset per step)
	if (!timing.loops && !m_action_finished &&
	    m_action_elapsed >= action_duration_seconds(m_action))
	{
		m_action_finished = true;
		on_action_finished();
	}
}

std::size_t entity::animation_step() const
{
	const action_timing& timing = timing_of(m_action);
	const double period_seconds = timing.frame_period_ms / milliseconds_per_second;
	// the displayed frame derives from the CONTINUOUS animation clock, not the per-step slide clock
	const auto raw_step = static_cast<std::size_t>(m_anim_elapsed / period_seconds);
	if (timing.loops)
	{
		return raw_step % timing.frames_per_direction;
	}
	return raw_step < timing.frames_per_direction ? raw_step : timing.frames_per_direction - 1;
}

std::size_t entity::animation_frame() const
{
	return frame_index(m_direction, animation_step(), timing_of(m_action).frames_per_direction);
}

bool entity::can_start(entity_action next) const
{
	static_cast<void>(next);
	// nothing interrupts dying; everything else is allowed at the base level -
	// derived entities and the server tighten this (and the server's verdict wins)
	return m_action != entity_action::dying || m_action_finished;
}

} // namespace hb::shared::game