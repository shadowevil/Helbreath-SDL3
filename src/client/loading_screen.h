#pragma once

#include "screen.h"

#include <cstddef>

namespace hb::client
{

	// The original loading page with its width-clipped "Loading Data ..." reveal.
	// Currently a demo sweep; becomes the real streamed-asset loading state machine
	// (the original's ONLOADING) when bulk assets arrive.
	class loading_screen final : public screen
	{
	public:
		using screen::screen;

		void update(double step_seconds) override;
		void render(renderer& target) override;

		[[nodiscard]] bool shows_cursor() const override
		{
			return false;
		}

		// fill the window: the bar/text centre in ui_width and the version stamp sits in the true window
		// corner (not the centred 4:3 view)
		[[nodiscard]] bool fills_ui() const override
		{
			return true;
		}

	private:
		std::size_t m_stage = 0;      // index of the next bulk-load phase to run (m_context.loading_stages)
		bool m_first_frame = true;    // draw the first label + empty bar once before any blocking load runs
		double m_label_seconds = 0.0; // how long the current phase's label has been on screen
	};

} // namespace hb::client
