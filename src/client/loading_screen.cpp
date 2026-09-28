#include "loading_screen.h"

#include "asset_ids.h"
#include "lang.h"
#include "main_menu_screen.h"
#include "screen_manager.h"

#include "shared/game/sprite_sheet.h"
#include "shared/util/version.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{
	namespace
	{

		constexpr color background_color{0, 0, 0, 255};
		constexpr int view_height = 480;

		// the bar is drawn at its ACTUAL pixel size (never scaled - it is the moving progress bar), centered
		// horizontally, sitting a fixed margin above the screen bottom
		constexpr int bar_bottom_margin = 25;
		constexpr int text_gap = 6; // gap between the "Loading..." line and the bar above it

		// the red fill frame is cropped to its colored pixels in the recipe (loading_bar fill crop origin
		// 35,10), so the client draws it at this offset inside the empty frame to seat it in the inner well.
		// The bar art is baked at 75%, so the well offset is 0.75 * (35,10) ~= (26,8).
		constexpr int bar_fill_offset_x = 26;
		constexpr int bar_fill_offset_y = 8;

		// each phase's category label is held on screen for at least this long before its (blocking) load runs,
		// so a fast phase does not flash by unread; the label also stays up for the whole blocking load itself.
		constexpr double min_label_seconds = 0.15;

		constexpr color loading_text_color{236, 226, 206, 255};
		constexpr color loading_text_shadow{12, 10, 8, 255};
		constexpr color version_color{140, 150, 165, 255};
		constexpr int version_x = 8;
		constexpr int version_y = 460;

		// shown if there are no phases to run (a context that built no load list) so the bar still has a label
		constexpr std::string_view fallback_label = "loading.step_ready";

	} // namespace

	void loading_screen::update(double step_seconds)
	{
		const std::vector<loading_stage>& stages = m_context.loading_stages;
		if (m_stage >= stages.size())
		{
			return; // every phase has run; the switch to the main menu was already queued below
		}
		// The label for the phase we are about to run is already on screen (drawn last frame). Present it for
		// one frame first (so the screen is never blank during the load), then hold it a readable beat, then
		// run that phase - a blocking load - so its label stays up for the whole freeze, and advance the bar.
		if (m_first_frame)
		{
			m_first_frame = false;
			return;
		}
		m_label_seconds += step_seconds;
		if (m_label_seconds < min_label_seconds)
		{
			return;
		}
		stages[m_stage].run();
		++m_stage;
		m_label_seconds = 0.0;
		if (m_stage >= stages.size())
		{
			m_context.manager.set_screen<main_menu_screen>();
		}
	}

	void loading_screen::render(renderer& target)
	{
		target.clear(background_color);

		// the bar fills by COMPLETED phases: 0 at the start, one notch per finished stage, full when done
		const std::size_t total = m_context.loading_stages.size();
		const float fraction =
			total == 0 ? 1.0f : std::clamp(static_cast<float>(m_stage) / static_cast<float>(total), 0.0f, 1.0f);

		// backdrop: the gate-menu background, then the bottom darkening flush to the screen bottom (behind
		// the bar and the status text)
		sprite& backdrop = m_context.ui_screens[ui_screens::menu_backdrop];
		// 16:9 backdrop, cover-fit to fill the whole window (full image at 16:9, central 4:3 region at 4:3)
		backdrop.draw_screen_cover(target, ui_screens::menu_backdrop_background);
		// the bottom darkening stretched across the FULL window width, flush to the bottom (output space), so
		// it matches the widescreen backdrop rather than only darkening the centered 4:3 region
		int out_w = 0, out_h = 0;
		target.get_output_size(out_w, out_h);
		const hb::shared::sprite_sheet::sprite_frame darkening = backdrop.get_frame(ui_screens::menu_backdrop_darkening);
		const int dark_h = static_cast<int>(static_cast<float>(darkening.logical_height())
		                                        * (static_cast<float>(out_h) / static_cast<float>(view_height))
		                                    + 0.5f);
		target.begin_overlay();
		backdrop.draw_scaled(target, ui_screens::menu_backdrop_darkening, rect{0, out_h - dark_h, out_w, dark_h});
		target.end_overlay();

		// the loading bar at its true pixel size (never scaled), centered, a fixed margin off the bottom:
		// the empty frame, then the width-clipped red fill, then the gloss on top
		sprite& bar = m_context.ui_widgets[ui_widgets::loading_bar];
		const hb::shared::sprite_sheet::sprite_frame empty = bar.get_frame(ui_widgets::loading_bar_empty);
		const int bar_x = (target.ui_width() - empty.logical_width()) / 2; // centre on the window
		const int bar_y = view_height - bar_bottom_margin - empty.logical_height();
		bar.draw(target, ui_widgets::loading_bar_empty, bar_x, bar_y);

		// the fill is cropped to its colored pixels (transparent padding trimmed in the recipe), so it is
		// seated at the red well's offset inside the empty frame and width-clipped to progress - revealing
		// red from its first pixel with no dead zone
		const hb::shared::sprite_sheet::sprite_frame fill = bar.get_frame(ui_widgets::loading_bar_fill);
		const int fill_width = static_cast<int>(static_cast<float>(fill.logical_width()) * fraction + 0.5f);
		bar.draw_partial_width(target, ui_widgets::loading_bar_fill, bar_x + bar_fill_offset_x,
		                       bar_y + bar_fill_offset_y, fill_width);

		bar.draw(target, ui_widgets::loading_bar_gloss, bar_x, bar_y);

		// "Loading... <category>" centered just above the bar: the current phase's category label (the phase
		// about to run / running), or the last phase's label once every phase is done. All text from lang.json.
		const std::size_t shown = total == 0 ? 0 : std::min(m_stage, total - 1);
		const std::string_view label_id = total == 0 ? fallback_label : m_context.loading_stages[shown].label_id;
		const std::string status = std::format("{} {}", lang::get("loading.title"), lang::get(label_id));
		const int text_x = (target.ui_width() - m_context.font_regular.measure_text(status)) / 2; // centre on the window
		const int text_y = bar_y - text_gap - m_context.font_regular.get_line_height();
		m_context.font_regular.draw_text_shadowed(target, status, text_x, text_y, loading_text_color,
		                                          loading_text_shadow);

		// The menu footer is a sanctioned place for the exact build (version_display.md), and a
		// non-production build has to say so on sight. Process-constant, so it is formatted once.
		static const std::string version_line = std::format("client {}", hb::shared::version_string(hb::shared::component::client));
		m_context.font_regular.draw_text(target, version_line, version_x, version_y, version_color);
	}

} // namespace hb::client
