#include "exit_screen.h"

#include "asset_ids.h"
#include "panel.h"

#include <cstdint>

namespace hb::client
{
namespace
{

constexpr color background_color{0, 0, 0, 255};

// original geometry: overlay frame 1 at (255, 123) on the full page (Game.cpp:25530+)
constexpr int overlay_x = 255;
constexpr int overlay_y = 123;

// original timing: the overlay reveals over the shared 15..20 frame-count ramp
// (panel.h), the window destroys itself at count 100
constexpr double auto_quit_seconds = 100.0 / 60.0;

} // namespace

void exit_screen::quit_now()
{
	if (!m_quit_sent && m_context.request_quit)
	{
		m_quit_sent = true;
		m_context.request_quit();
	}
}

void exit_screen::handle_event(const event& incoming)
{
	// any key or click leaves immediately (original behavior)
	if (incoming.type == event_type::key_down ||
	    (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left))
	{
		quit_now();
	}
}

void exit_screen::update(double step_seconds)
{
	m_elapsed += step_seconds;
	if (m_elapsed >= auto_quit_seconds)
	{
		quit_now();
	}
}

void exit_screen::render(renderer& target)
{
	target.clear(background_color);
	sprite& page = m_context.ui_screens[ui_screens::quit];
	page.draw(target, ui_screens::quit_page, 0, 0);

	const std::uint8_t alpha = ramp_alpha(m_elapsed, original_overlay_fade_start_seconds,
	                                      original_overlay_fade_end_seconds);
	if (alpha > 0)
	{
		page.draw_tinted(target, ui_screens::quit_overlay, overlay_x, overlay_y,
		                 color{255, 255, 255, alpha});
	}
}

} // namespace hb::client
