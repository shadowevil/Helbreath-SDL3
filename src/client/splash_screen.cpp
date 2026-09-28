#include "splash_screen.h"

#include "asset_ids.h"
#include "loading_screen.h"
#include "screen_manager.h"

#include <algorithm>
#include <cstdint>

namespace hb::client
{
	namespace
	{

		constexpr color background_color{0, 0, 0, 255};

		// Fade in quickly, hold, fade out slightly slower (user spec; specified exception to
		// the standard screen fade).
		constexpr double fade_in_seconds = 0.45;
		constexpr double hold_seconds = 0.7;
		constexpr double fade_out_seconds = 1.1;
		constexpr double total_seconds = fade_in_seconds + hold_seconds + fade_out_seconds;

		std::uint8_t logo_alpha(double elapsed)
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
			return static_cast<std::uint8_t>(std::clamp(level, 0.0, 1.0) * 255.0);
		}

	} // namespace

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
		target.clear(background_color);
		m_context.ui_screens[ui_screens::splash].draw_tinted(target, 0, 0, 0,
		                                                     color{255, 255, 255, logo_alpha(m_elapsed)});
	}

} // namespace hb::client
