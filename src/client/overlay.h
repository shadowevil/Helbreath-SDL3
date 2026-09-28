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

	// Modal activity/response overlay: dims the screen and shows a content-box panel with either ongoing
	// activity ("Creating account" with animated dots, not dismissable) or a server/system response
	// message (dismissed by click, Enter or Escape). The title rides the panel's header label plate. One
	// overlay per screen; while active it consumes all input.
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

		// Whether the overlay is up and therefore swallowing every event. A screen reporting its widgets to
		// the agent bridge marks them all disabled while this is true: they are still drawn, but a click
		// reaches the overlay instead - which is exactly the "I clicked it and nothing happened" case the
		// widget report exists to remove.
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
