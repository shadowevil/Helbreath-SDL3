#include "ui_cooldown_slot.h"

#include "content_box.h" // fill_pie_sweep, ui_corner_radius_tight
#include "font.h"
#include "screen.h" // screen_context
#include "ui_colors.h"
#include "ui_item_row.h" // draw_item_row_icon
#include "ui_layout.h"   // draw_item_slot, the progress bar

#include <algorithm>

namespace hb::client
{

	namespace
	{
		constexpr int rim_inset_px = 1; // the well's rim is one pixel; the bar stays inside it
		constexpr int icon_inset = 3; // the icon sits this far inside the well, clear of the rim and the bar

		// the countdown, centred on the slot over the icon and the veil, shadowed to stay readable on any art
		void draw_countdown(renderer& target, screen_context& ctx, const rect& box, std::string_view countdown)
		{
			if (countdown.empty())
			{
				return;
			}
			font& face = ctx.font_general_label;
			const int x = box.x + (box.width - face.measure_text(countdown)) / 2;
			const int y = box.y + (box.height - face.get_line_height()) / 2;
			face.draw_text_shadowed(target, countdown, x, y, ui_colors::stack_count, ui_colors::text_shadow);
		}
	}

	void draw_cooldown_slot(renderer& target, screen_context& ctx, const rect& box, const panel_item& item,
	                        int wearer_sex, cooldown_slot_phase phase, double remaining_fraction,
	                        std::string_view countdown)
	{
		const bool ready = phase == cooldown_slot_phase::ready;
		draw_item_slot(target, box, ready ? item_slot_state::hot : item_slot_state::filled, phase == cooldown_slot_phase::active);
		const rect inner{box.x + icon_inset, box.y + icon_inset, box.width - 2 * icon_inset, box.height - 2 * icon_inset};
		draw_item_row_icon(target, ctx, inner, item, wearer_sex);
		const double remaining = std::clamp(remaining_fraction, 0.0, 1.0);
		if (phase == cooldown_slot_phase::cooling)
		{
			// the veil recedes clockwise: the wedge is swept counter-clockwise from 12 (HB-0869, user 2026-11-04)
			fill_pie_sweep(target, box, remaining, ui_corner_radius_tight, ui_colors::status_pie_veil,
			               pie_direction::counter_clockwise);
		}
		else if (phase == cooldown_slot_phase::active)
		{
			// the bar along the foot of the well, inside the rim
			const int bar_height = progress_bar_height(progress_bar_size::normal);
			const rect foot{box.x + rim_inset_px, box.y + box.height - rim_inset_px - bar_height,
			                box.width - 2 * rim_inset_px, bar_height};
			draw_progress_bar(target, measure_progress_bar(foot, progress_bar_size::normal), remaining,
			                  mastery_bar_palette);
		}
		draw_countdown(target, ctx, box, countdown);
	}

} // namespace hb::client
