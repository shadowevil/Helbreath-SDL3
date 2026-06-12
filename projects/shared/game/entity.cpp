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

bool entity::start_action(entity_action next)
{
	if (next >= entity_action::count || !can_start(next))
	{
		return false;
	}
	m_action = next;
	m_action_elapsed = 0.0;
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
	const auto raw_step = static_cast<std::size_t>(m_action_elapsed / period_seconds);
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