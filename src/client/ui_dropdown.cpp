#include "ui_dropdown.h"

#include "content_box.h" // fill_rounded_rect / stroke_rounded_rect_crisp and the kit radii
#include "ui_colors.h"

#include <algorithm>
#include <cmath>

namespace hb::client
{

	namespace
	{
		// an upward panel rounds its top corners (rounded_corners names no "top" pair)
		constexpr rounded_corners rounded_top = static_cast<rounded_corners>(
			static_cast<std::uint8_t>(rounded_corners::top_left) | static_cast<std::uint8_t>(rounded_corners::top_right));

		int scaled_length(int length, float factor)
		{
			if (length <= 0)
			{
				return length;
			}
			return std::max(1, static_cast<int>(std::lround(static_cast<float>(length) * factor)));
		}
	} // namespace

	dropdown_metrics scaled_dropdown_metrics(const dropdown_metrics& base, float factor)
	{
		dropdown_metrics out = base;
		out.pad_y = scaled_length(base.pad_y, factor);
		out.pad_left = scaled_length(base.pad_left, factor);
		out.row_inset = scaled_length(base.row_inset, factor);
		out.bar_inset = scaled_length(base.bar_inset, factor);
		out.track_width = scaled_length(base.track_width, factor);
		out.scroll_clear = scaled_length(base.scroll_clear, factor);
		out.scrubber_width = scaled_length(base.scrubber_width, factor);
		out.min_scrubber = scaled_length(base.min_scrubber, factor);
		out.row_height = scaled_length(base.row_height, factor);
		out.wheel_pixels = scaled_length(base.wheel_pixels, factor);
		out.row_pad_y = scaled_length(base.row_pad_y, factor);
		out.description_indent = scaled_length(base.description_indent, factor);
		out.glyph_column = scaled_length(base.glyph_column, factor);
		out.glyph_gap = scaled_length(base.glyph_gap, factor);
		return out; // visible_rows and wheel_rows are counts, not lengths
	}

	int dropdown_fit(const dropdown_anchor& anchor, const dropdown_metrics& metrics, int wanted, int offset)
	{
		if (!anchor.room.has_value())
		{
			return wanted;
		}
		return std::clamp(*anchor.room - offset - metrics.pad_y * 2, 0, wanted);
	}

	bool dropdown_fits(const dropdown_anchor& anchor, const dropdown_metrics& metrics, int content_height, int offset)
	{
		return dropdown_fit(anchor, metrics, content_height, offset) >= content_height;
	}

	rect dropdown_panel_rect(const dropdown_anchor& anchor, const dropdown_metrics& metrics, int content_height,
	                         int offset)
	{
		const int height = content_height + metrics.pad_y * 2;
		const int y = anchor.direction == dropdown_direction::down ? anchor.edge_y + offset
		                                                           : anchor.edge_y - offset - height;
		return rect{anchor.x, y, anchor.width, height};
	}

	void draw_dropdown_panel(renderer& target, const rect& panel, dropdown_direction direction)
	{
		// the panel SHRINKS to fit its rows and meets the input with no gap: square on that side, rounded beyond (HB-0494)
		const rounded_corners corners = direction == dropdown_direction::down ? rounded_corners::bottom : rounded_top;
		fill_rounded_rect(target, panel, ui_corner_radius_tooltip, ui_colors::chat_picker_fill, corners);
		stroke_rounded_rect_crisp(target, panel, ui_corner_radius_tooltip, ui_colors::chat_picker_border, kit_border_px,
		                          corners);
	}

	void draw_dropdown_selection(renderer& target, const dropdown_metrics& metrics, const rect& panel, int row_y,
	                             int row_height)
	{
		target.fill_rect(rect{panel.x + metrics.row_inset, row_y, panel.width - metrics.row_inset * 2, row_height},
		                 ui_colors::chat_picker_selection);
	}

	rect dropdown_track(const dropdown_metrics& metrics, const rect& panel, int height)
	{
		return rect{panel.x + panel.width - metrics.track_width - metrics.bar_inset, panel.y + metrics.pad_y,
		            metrics.track_width, height};
	}

	int scrubber_length(int track_height, int visible, int total, int min_length)
	{
		return std::max(min_length, static_cast<int>(std::lround(static_cast<double>(track_height) *
		                                                         static_cast<double>(visible) /
		                                                         static_cast<double>(std::max(1, total)))));
	}

	void draw_dropdown_scrollbar(renderer& target, const dropdown_metrics& metrics, const rect& track, int visible,
	                             int total, int offset)
	{
		// always visible: the panel is transient, so "more below" must read the moment it opens
		target.fill_rect(track, ui_colors::chat_picker_scroll_track);
		const int scrubber_h = scrubber_length(track.height, visible, total, metrics.min_scrubber);
		const int travel = std::max(0, track.height - scrubber_h);
		const int scrollable = std::max(0, total - visible);
		const int scrubber_y =
			track.y + (scrollable > 0 ? static_cast<int>(std::lround(static_cast<double>(travel) *
			                                                         static_cast<double>(offset) /
			                                                         static_cast<double>(scrollable)))
			                          : 0);
		target.fill_rect(rect{track.x + metrics.scroll_clear, scrubber_y, metrics.scrubber_width,
		                      std::min(scrubber_h, track.height)},
		                 ui_colors::chat_picker_scroll_scrubber);
	}

} // namespace hb::client
