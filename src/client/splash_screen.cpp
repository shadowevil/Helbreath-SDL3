#include "splash_screen.h"
#include "ui_colors.h"

#include "ui_slots.h"
#include "loading_screen.h"
#include "screen_manager.h"

#include <algorithm>
#include <cstdint>

namespace hb::client
{

	std::uint8_t splash_screen::logo_alpha(double elapsed)
	{
		double level = 0.0;
		if (elapsed < fade_in_seconds)
		{
			level = elapsed / fade_in_seconds;
		}
		else if (elapsed < fade_in_seconds + hold_seconds)
		{
			level = 1.0;
		}
		else
		{
			level = 1.0 - (elapsed - fade_in_seconds - hold_seconds) / fade_out_seconds;
		}
		return static_cast<std::uint8_t>(std::clamp(level, 0.0, 1.0) * full_alpha);
	}

	void splash_screen::update(double step_seconds)
	{
		m_elapsed += step_seconds;
		if (!m_finished && m_elapsed >= total_seconds)
		{
			m_finished = true;
			m_context.manager.set_screen<loading_screen>();
		}
	}

	void splash_screen::render(renderer& target)
	{
		target.clear(ui_colors::screen_backdrop);
		m_context.ui_screens[ui_screens::splash].draw_tinted(target, 0, 0, 0,
		                                                     ui_colors::at_alpha(untinted_color, logo_alpha(m_elapsed)));
	}

} // namespace hb::client
