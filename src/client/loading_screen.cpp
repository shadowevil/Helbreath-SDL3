#include "loading_screen.h"

#include "game_logo.h"
#include "ui_slots.h"
#include "font_cache.h"
#include "lang.h"
#include "main_menu_screen.h"
#include "screen_manager.h"
#include "version_stamp.h"

#include "shared/game/sprite_sheet.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	void loading_screen::update(double step_seconds)
	{
		const std::vector<loading_stage>& stages = m_context.loading_stages;
		if (m_stage >= stages.size())
		{
			return; // every phase has run; the switch to the main menu was already queued below
		}
		// present the phase's label for one frame (never a blank screen), hold it a readable beat, then run the
		// blocking load so the label stays up for the whole freeze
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
		target.clear(ui_colors::screen_backdrop);

		// the bar fills by COMPLETED phases: 0 at the start, one notch per finished stage, full when done
		const std::size_t total = m_context.loading_stages.size();
		const float fraction =
			total == 0 ? 1.0f : std::clamp(static_cast<float>(m_stage) / static_cast<float>(total), 0.0f, 1.0f);

		// the gate-menu backdrop, cover-fit to the window, then its bottom darkening across the full window width
		sprite& backdrop = m_context.ui_screens[ui_screens::menu_backdrop];
		const std::size_t darkening_frame =
			ui_screens::menu_backdrop_frame(ui_screens::menu_backdrop_layer::darkening);
		backdrop.draw_screen_cover(
			target, ui_screens::menu_backdrop_frame(ui_screens::menu_backdrop_layer::background));
		int out_w = 0;
		int out_h = 0;
		target.get_output_size(out_w, out_h);
		const hb::shared::sprite_sheet::sprite_frame darkening = backdrop.get_frame(darkening_frame);
		const int dark_h = static_cast<int>(static_cast<float>(darkening.logical_height())
		                                        * (static_cast<float>(out_h) / static_cast<float>(native_height))
		                                    + round_to_nearest);
		target.begin_overlay();
		backdrop.draw_scaled(target, darkening_frame, rect{0, out_h - dark_h, out_w, dark_h});
		target.end_overlay();

		draw_game_logo(target, m_context); // the shared logo placement, identical on the main menu

		// the bar: the empty frame, the width-clipped red fill, then the gloss on top
		sprite& bar = m_context.ui_widgets[ui_widgets::loading_bar];
		const hb::shared::sprite_sheet::sprite_frame empty = bar.get_frame(ui_widgets::loading_bar_frame(ui_widgets::loading_bar_layer::empty));
		const int bar_x = (target.ui_width() - empty.logical_width()) / 2;
		const int bar_y = native_height - bar_bottom_margin - empty.logical_height();
		bar.draw(target, ui_widgets::loading_bar_frame(ui_widgets::loading_bar_layer::empty), bar_x, bar_y);

		// the fill reveals red from its first pixel: no transparent padding, so no dead zone
		const hb::shared::sprite_sheet::sprite_frame fill = bar.get_frame(ui_widgets::loading_bar_frame(ui_widgets::loading_bar_layer::fill));
		const int fill_width = static_cast<int>(static_cast<float>(fill.logical_width()) * fraction + round_to_nearest);
		bar.draw_partial_width(target, ui_widgets::loading_bar_frame(ui_widgets::loading_bar_layer::fill), bar_x + bar_fill_offset_x,
		                       bar_y + bar_fill_offset_y, fill_width);

		bar.draw(target, ui_widgets::loading_bar_frame(ui_widgets::loading_bar_layer::gloss), bar_x, bar_y);

		// "Loading... <category>" above the bar: the phase running now, or the last one once all are done
		const std::size_t shown = total == 0 ? 0 : std::min(m_stage, total - 1);
		const std::string_view label_id = total == 0 ? fallback_label : m_context.loading_stages[shown].label_id;
		const std::string status = std::format("{} {}", lang::get("loading.title"), lang::get(label_id));
		const int text_x = (target.ui_width() - m_context.font_general.measure_text(status)) / 2;
		const int text_y = bar_y - text_gap - m_context.font_general.get_line_height();
		m_context.font_general.draw_text_shadowed(target, status, text_x, text_y, ui_colors::loading_text,
		                                          ui_colors::front_end_text_shadow);

		// the exact build, so a non-production build says so on sight (version_display.md)
		draw_version_stamp(target, m_context);
	}

} // namespace hb::client
