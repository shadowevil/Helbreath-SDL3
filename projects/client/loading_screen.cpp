#include "loading_screen.h"

#include "asset_ids.h"
#include "main_menu_screen.h"
#include "screen_manager.h"

#include "shared/game/version.h"

#include <algorithm>
#include <format>
#include <string>

namespace hb::client
{
namespace
{

constexpr color background_color{0, 0, 0, 255};

// Original loading-bar geometry: frame 1 drawn width-clipped at (472, 442) in 640x480
// space (Game.cpp:4115-4122; SCREENX/SCREENY normalized away per decisions.md).
constexpr int bar_x = 472;
constexpr int bar_y = 442;
constexpr int bar_full_width = 118;

// demo sweep speed until real loading progress drives the reveal
constexpr double sweep_pixels_per_second = 40.0;

} // namespace

void loading_screen::update(double step_seconds)
{
	m_elapsed += step_seconds;

	// demo: one full reveal stands in for real loading; the streamed-asset state
	// machine replaces this when bulk assets arrive
	if (!m_finished && m_elapsed * sweep_pixels_per_second >= bar_full_width)
	{
		m_finished = true;
		m_context.manager.set_screen<main_menu_screen>();
	}
}

void loading_screen::render(renderer& target)
{
	target.clear(background_color);
	m_context.ui_screens[ui_screens::loading].draw(target, 0, 0, 0);

	const int sweep = std::min(static_cast<int>(m_elapsed * sweep_pixels_per_second), bar_full_width);
	m_context.ui_widgets[ui_widgets::loading_bar].draw_partial_width(target, 0, bar_x, bar_y, sweep);

	// process-constant; formatted once instead of every frame
	static const std::string version_line = std::format("client {}", hb::shared::build_description());
	m_context.font_regular.draw_text(target, version_line, 8, 460, color{140, 150, 165, 255});
}

} // namespace hb::client
