#pragma once

#include "screen.h"

#include <cstddef>
#include <string_view>

namespace hb::client
{

	// The loading page: runs the game's bulk-load phases one at a time under a progress bar, labelling each,
	// then hands off to the main menu.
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

		// fill the window: the bar and text centre on ui_width, the version stamp sits at the window's left edge
		[[nodiscard]] bool fills_ui() const override
		{
			return true;
		}

	private:
		static constexpr color background_color{0, 0, 0, 255};
		static constexpr int view_height = 480;
		static constexpr float round_to_nearest = 0.5f;

		// The progress bar: drawn at its true pixel size (never scaled), centred, a fixed margin off the bottom.
		static constexpr int bar_bottom_margin = 25;
		static constexpr int text_gap = 6; // between the "Loading..." line and the bar below it
		// The fill frame is cropped to its coloured pixels (recipe crop origin 35,10) and the bar art is baked at
		// 75%, so the fill seats at 0.75 * (35,10) ~= (26,8) inside the empty frame's well.
		static constexpr int bar_fill_offset_x = 26;
		static constexpr int bar_fill_offset_y = 8;

		// a phase's label stays up at least this long before its blocking load runs, so a fast phase is readable
		static constexpr double min_label_seconds = 0.15;

		static constexpr color loading_text_color{236, 226, 206, 255};
		static constexpr color loading_text_shadow{12, 10, 8, 255};
		static constexpr color version_color{140, 150, 165, 255};
		static constexpr int version_x = 8;
		static constexpr int version_y = 460;

		// the bar's label when there are no phases to run (a context that built no load list)
		static constexpr std::string_view fallback_label = "loading.step_ready";

		std::size_t m_stage = 0;      // index of the next bulk-load phase to run (m_context.loading_stages)
		bool m_first_frame = true;    // draw the first label + empty bar once before any blocking load runs
		double m_label_seconds = 0.0; // how long the current phase's label has been on screen
	};

} // namespace hb::client
