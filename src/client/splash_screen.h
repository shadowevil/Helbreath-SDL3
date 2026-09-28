#pragma once

#include "screen.h"

namespace hb::client
{

	// The boot splash: the Helbreath logo over black, fading in quickly, holding, and
	// fading out slightly slower (user spec), then handing off to the loading screen.
	// Choreographs its own fades, so the standard screen fade is disabled for it.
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
		double m_elapsed = 0.0;
		bool m_finished = false;
	};

} // namespace hb::client
