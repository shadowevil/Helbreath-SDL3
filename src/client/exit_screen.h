#pragma once

#include "screen.h"
#include "ui_colors.h"

#include <string_view>
#include <vector>

namespace hb::client
{

	// The farewell screen (original ONQUIT, Game.cpp:25524+): a darkened panel of farewell text over the
	// backdrop, then the game closes - on its own after a moment, or at once on any key or click.
	class exit_screen final : public screen
	{
	public:
		explicit exit_screen(screen_context& context);

		void handle_event(const event& incoming) override;
		void update(double step_seconds) override;
		void render(renderer& target) override;

		// the application closes from here; there is no successor to fade into
		[[nodiscard]] double fade_out_duration() const override
		{
			return 0.0;
		}

	private:
		static constexpr color background_color{0, 0, 0, 255};
		static constexpr int view_width = 640;
		static constexpr int view_height = 480;

		// A plain darkened panel (no header or ornaments), like the create/select screens, sized to the text.
		static constexpr float panel_fill_opacity = 0.75f; // 25% transparent, like create/select
		static constexpr float panel_fill_darken = 0.50f;  // then darkened 50%
		static constexpr int panel_frame = 16;             // the thick frame thickness
		static constexpr int panel_pad_x = 34;             // gap from the text to the frame, horizontally
		static constexpr int panel_pad_y = 26;             // and vertically
		static constexpr int line_gap = 8;                 // extra space between message lines
		static constexpr color text_color = ui_colors::panel_body;
		static constexpr color text_shadow = ui_colors::text_shadow;

		// original timing: the window destroys itself at frame count 100 (Game.cpp:25524+)
		static constexpr double original_quit_frame = 100.0;
		static constexpr double original_frames_per_second = 60.0;
		static constexpr double auto_quit_seconds = original_quit_frame / original_frames_per_second;

		// the farewell message split on '\n', one centred line each
		[[nodiscard]] static std::vector<std::string_view> message_lines(std::string_view text);
		void quit_now();

		// measured once at construction (the text never changes), so render() only draws
		std::vector<std::string_view> m_lines;
		rect m_panel{};
		int m_block_height = 0;

		double m_elapsed = 0.0;
		bool m_quit_sent = false;
	};

} // namespace hb::client
