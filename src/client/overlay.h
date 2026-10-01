#pragma once

#include "events.h"
#include "font.h"
#include "renderer.h"
#include "sprite.h"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	// Modal activity/response overlay: a dimmed screen and a content-box panel showing either ongoing activity
	// (animated dots, not dismissable) or a response message (click, Enter or Escape). Consumes all input.
	class overlay
	{
	public:
		// content_box_sprite: the ui_widgets::content_box slice sprite the panel is composed from.
		// title_font is the decorative title face; the body keeps the plain one, so the two differ here.
		overlay(font& body_font, font& title_font, sprite& content_box_sprite);

		void show_busy(std::string_view title, std::string_view text);
		void show_message(std::string_view title, std::string_view text,
		                  std::function<void()> on_dismiss = {});
		void hide();

		// Whether the overlay is up and swallowing every event; the agent bridge's widget report marks a
		// screen's widgets disabled while it is.
		[[nodiscard]] bool is_active() const { return m_state != state::hidden; }

		// returns true when the overlay consumed the event (always, while active)
		bool handle_event(const event& incoming);
		void update(double step_seconds);
		void render(renderer& target);

	private:
		enum class state : std::uint8_t
		{
			hidden,
			busy,
			message,
		};

		// The 4:3 logical view the panel centres in.
		static constexpr int ui_view_width = 640;
		static constexpr int ui_view_height = 480;

		static constexpr color veil_color{0, 0, 0, 140};

		// The content-box panel: fixed and centred (content_box derives its slice geometry from the area).
		static constexpr int panel_width = 320;
		static constexpr int panel_height = 160;
		static constexpr int text_side_margin = 28;   // body wrap inset from the panel sides
		static constexpr int body_top_offset = 28;    // body starts below the top border / header label
		static constexpr int hint_bottom_offset = 32; // the "click to continue" hint sits up from the bottom
		static constexpr int line_gap = 3;
		static constexpr int label_header_style = 2;  // content_box header 2: the label plate carrying the title

		// The busy state's animated dots.
		static constexpr double dot_interval_seconds = 0.35;
		static constexpr int dot_count = 3;
		static constexpr char busy_dot = '.';

		void show(state new_state, std::string_view title, std::string_view text,
		          std::function<void()> on_dismiss);

		font& m_body_font;
		font& m_title_font;
		sprite& m_content_box;
		state m_state = state::hidden;
		std::string m_title;
		std::vector<std::string> m_lines; // the body, wrapped once when shown
		std::function<void()> m_on_dismiss;
		double m_elapsed = 0.0;
	};

} // namespace hb::client
