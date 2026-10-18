#pragma once

#include "screen.h"
#include "ui_colors.h"

#include <cstdint>

namespace hb::client
{

	// The boot splash: the logo fades in quickly, holds, then fades out slower (user spec) into the loading
	// screen. It choreographs its own fades, so the standard screen fade is off.
	class splash_screen final : public screen
	{
	public:
		using screen::screen;

		void update(double step_seconds) override;
		void render(renderer& target) override;

		[[nodiscard]] double fade_in_duration() const override
		{
			return 0.0;
		}

		[[nodiscard]] double fade_out_duration() const override
		{
			return 0.0;
		}

		[[nodiscard]] bool shows_cursor() const override
		{
			return false;
		}

	private:
		static constexpr color background_color = ui_colors::screen_backdrop;

		// The logo's timing (user spec; a specified exception to the standard screen fade).
		static constexpr double fade_in_seconds = 0.45;
		static constexpr double hold_seconds = 0.7;
		static constexpr double fade_out_seconds = 1.1;
		static constexpr double total_seconds = fade_in_seconds + hold_seconds + fade_out_seconds;
		static constexpr double full_alpha = 255.0;

		[[nodiscard]] static std::uint8_t logo_alpha(double elapsed);

		double m_elapsed = 0.0;
		bool m_finished = false;
	};

} // namespace hb::client
