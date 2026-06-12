#include "exit_screen.h"

#include "asset_ids.h"

#include <algorithm>
#include <cstdint>

namespace hb::client
{
namespace
{

constexpr color background_color{0, 0, 0, 255};

// original geometry: overlay frame 1 at (255, 123) on the full page (Game.cpp:25530+)
constexpr int overlay_x = 255;
constexpr int overlay_y = 123;

// original timings were frame counts at the nominal 60 fps: overlay ramps in over
// counts 15..20, the window destroys itself at count 100
constexpr double overlay_fade_start_seconds = 15.0 / 60.0;
constexpr double overlay_fade_end_seconds = 20.0 / 60.0;
constexpr double auto_quit_seconds = 100.0 / 60.0;

// the original ramped the overlay with its 25% additive blend (PutTransSprite25);
// an alpha ramp approximates that here until the renderer grows additive draws
std::uint8_t overlay_alpha(double elapsed)
{
	if (elapsed < overlay_fade_start_seconds)
	{
		return 0;
	}
	if (elapsed >= overlay_fade_end_seconds)
	{
		return 255;
	}
	const double progress = (elapsed - overlay_fade_start_seconds) /
	                        (overlay_fade_end_seconds - overlay_fade_start_seconds);
	return static_cast<std::uint8_t>(std::clamp(progress, 0.0, 1.0) * 255.0);
}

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

	const std::uint8_t alpha = overlay_alpha(m_elapsed);
	if (alpha > 0)
	{
		page.draw_tinted(target, ui_screens::quit_overlay, overlay_x, overlay_y,
		                 color{255, 255, 255, alpha});
	}
}

} // namespace hb::client
