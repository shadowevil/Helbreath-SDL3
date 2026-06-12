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

// Modal activity/response overlay: dims the screen and shows the original's stone
// message panel with either ongoing activity ("Creating account" with animated dots,
// not dismissable) or a server/system response message (dismissed by click, Enter or
// Escape). The optional title renders in the original's medieval sprite font, like
// the classic "Connection Lost!" headlines. One overlay per screen; while active it
// consumes all input.
class overlay
{
public:
	// panel_art: the original message panel (ui_widgets::overlay_panel); an empty
	// sprite falls back to the drawn panel style
	overlay(font& body_font, font& title_font, sprite& panel_art);

	void show_busy(std::string_view title, std::string_view text);
	void show_message(std::string_view title, std::string_view text,
	                  std::function<void()> on_dismiss = {});
	void hide();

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

	[[nodiscard]] int panel_width() const;
	[[nodiscard]] int panel_height() const;
	void show(state new_state, std::string_view title, std::string_view text,
	          std::function<void()> on_dismiss);

	font& m_body_font;
	font& m_title_font;
	sprite& m_panel_art;
	state m_state = state::hidden;
	std::string m_title;
	std::vector<std::string> m_lines; // the body, wrapped once when shown
	std::function<void()> m_on_dismiss;
	double m_elapsed = 0.0;
};

} // namespace hb::client
