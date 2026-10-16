#include "ui_list_popup.h"

#include "content_box.h" // fill_rounded_rect / stroke_rounded_rect_crisp and the kit radii
#include "ui_colors.h"
#include "ui_controls.h" // scroll_thumb_rect
#include "ui_math.h"

#include <algorithm>
#include <utility>

namespace hb::client
{

	namespace
	{
		// an upward panel rounds its top corners (rounded_corners names no "top" pair)
		constexpr rounded_corners rounded_top = static_cast<rounded_corners>(
			static_cast<std::uint8_t>(rounded_corners::top_left) | static_cast<std::uint8_t>(rounded_corners::top_right));
	} // namespace

	list_popup_metrics scaled_list_popup_metrics(const list_popup_metrics& base, float factor)
	{
		list_popup_metrics out = base;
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

	int list_popup_fit(const list_popup_anchor& anchor, const list_popup_metrics& metrics, int wanted, int offset)
	{
		if (!anchor.room.has_value())
		{
			return wanted;
		}
		return std::clamp(*anchor.room - offset - metrics.pad_y * 2, 0, wanted);
	}

	bool list_popup_fits(const list_popup_anchor& anchor, const list_popup_metrics& metrics, int content_height,
	                     int offset)
	{
		return list_popup_fit(anchor, metrics, content_height, offset) >= content_height;
	}

	rect list_popup_panel_rect(const list_popup_anchor& anchor, const list_popup_metrics& metrics, int content_height,
	                           int offset)
	{
		const int height = content_height + metrics.pad_y * 2;
		const int y = anchor.direction == list_popup_direction::down ? anchor.edge_y + offset
		                                                             : anchor.edge_y - offset - height;
		return rect{anchor.x, y, anchor.width, height};
	}

	void draw_list_popup_panel(renderer& target, const rect& panel, list_popup_direction direction, const color& fill)
	{
		// the panel SHRINKS to fit its rows and meets the field with no gap: square on that side, rounded beyond (HB-0494)
		const rounded_corners corners = direction == list_popup_direction::down ? rounded_corners::bottom : rounded_top;
		fill_rounded_rect(target, panel, ui_corner_radius_tooltip, fill, corners);
		stroke_rounded_rect_crisp(target, panel, ui_corner_radius_tooltip, ui_colors::list_popup_border, kit_border_px,
		                          corners);
	}

	void draw_list_popup_selection(renderer& target, const list_popup_metrics& metrics, const rect& panel, int row_y,
	                               int row_height)
	{
		target.fill_rect(rect{panel.x + metrics.row_inset, row_y, panel.width - metrics.row_inset * 2, row_height},
		                 ui_colors::list_popup_selection);
	}

	rect list_popup_track(const list_popup_metrics& metrics, const rect& panel, int height)
	{
		return rect{panel.x + panel.width - metrics.track_width - metrics.bar_inset, panel.y + metrics.pad_y,
		            metrics.track_width, height};
	}

	void draw_list_popup_scrollbar(renderer& target, const list_popup_metrics& metrics, const rect& track, int visible,
	                               int total, int offset)
	{
		// always visible: the panel is transient, so "more below" must read the moment it opens
		target.fill_rect(track, ui_colors::list_popup_scroll_track);
		const rect thumb = scroll_thumb_rect(track, visible, total, offset, metrics.min_scrubber);
		target.fill_rect(rect{track.x + metrics.scroll_clear, thumb.y, metrics.scrubber_width, thumb.height},
		                 ui_colors::list_popup_scroll_scrubber);
	}

	// ------------------------------------------------------------------ list_popup_rows

	void list_popup_rows::set_uniform(int count, int row_height)
	{
		m_spans.clear();
		m_uniform_count = std::max(0, count);
		m_uniform_height = std::max(0, row_height);
		select(m_selected);
		set_view_height(m_view_height);
	}

	void list_popup_rows::set_spans(std::vector<span> spans)
	{
		m_spans = std::move(spans);
		m_uniform_count = 0;
		m_uniform_height = 0;
		select(m_selected);
		set_view_height(m_view_height);
	}

	void list_popup_rows::clear()
	{
		m_spans.clear();
		m_uniform_count = 0;
		m_uniform_height = 0;
		m_selected = 0;
		m_scroll = 0;
		unplace();
	}

	int list_popup_rows::count() const
	{
		return m_spans.empty() ? m_uniform_count : static_cast<int>(m_spans.size());
	}

	list_popup_rows::span list_popup_rows::span_of(int index) const
	{
		if (index < 0 || index >= count())
		{
			return span{};
		}
		if (!m_spans.empty())
		{
			return m_spans[static_cast<std::size_t>(index)];
		}
		return span{index * m_uniform_height, m_uniform_height, true};
	}

	bool list_popup_rows::pickable(int index) const
	{
		return index >= 0 && index < count() && span_of(index).pickable;
	}

	int list_popup_rows::content_height() const
	{
		if (!m_spans.empty())
		{
			const span& last = m_spans.back();
			return last.top + last.height;
		}
		return m_uniform_count * m_uniform_height;
	}

	void list_popup_rows::select(int index)
	{
		m_selected = count() > 0 ? std::clamp(index, 0, count() - 1) : 0;
	}

	int list_popup_rows::max_scroll() const
	{
		return std::max(0, content_height() - m_view_height);
	}

	void list_popup_rows::set_view_height(int height)
	{
		m_view_height = std::max(0, height);
		m_scroll = std::clamp(m_scroll, 0, max_scroll());
	}

	void list_popup_rows::step(int direction)
	{
		const int last = count() - 1;
		int next = m_selected + direction;
		while (next >= 0 && next <= last && !pickable(next))
		{
			next += direction;
		}
		if (next >= 0 && next <= last)
		{
			m_selected = next;
		}
		reveal(m_selected);
	}

	bool list_popup_rows::handle_key(key_code key)
	{
		if (key == key_code::up)
		{
			step(-1);
			return true;
		}
		if (key == key_code::down)
		{
			step(1);
			return true;
		}
		return false;
	}

	void list_popup_rows::reveal(int index)
	{
		if (index < 0 || index >= count())
		{
			return;
		}
		const span row = span_of(index);
		if (row.top < m_scroll)
		{
			m_scroll = row.top;
		}
		else if (row.top + row.height > m_scroll + m_view_height)
		{
			m_scroll = row.top + row.height - m_view_height;
		}
		m_scroll = std::clamp(m_scroll, 0, max_scroll());
	}

	void list_popup_rows::scroll_to(int pixels)
	{
		m_scroll = std::clamp(pixels, 0, max_scroll());
	}

	bool list_popup_rows::wheel(int notches, int step_pixels, int pointer_x, int pointer_y)
	{
		if (!contains(pointer_x, pointer_y))
		{
			return false;
		}
		scroll_by(-notches * step_pixels);
		return true;
	}

	void list_popup_rows::place(const rect& panel, const rect& content)
	{
		m_panel = panel;
		m_content = content;
	}

	void list_popup_rows::unplace()
	{
		m_panel = rect{};
		m_content = rect{};
	}

	bool list_popup_rows::contains(int pointer_x, int pointer_y) const
	{
		return m_panel.width > 0 && m_panel.contains(pointer_x, pointer_y);
	}

	int list_popup_rows::row_at(int pointer_x, int pointer_y) const
	{
		// half-open on the content rect: the scrollbar beside it and the pads around it pick nothing
		if (m_content.width <= 0 || pointer_x < m_content.x || pointer_x >= m_content.x + m_content.width ||
		    pointer_y < m_content.y || pointer_y >= m_content.y + m_content.height)
		{
			return -1;
		}
		const int along = pointer_y - m_content.y + m_scroll;
		if (m_spans.empty())
		{
			const int row = m_uniform_height > 0 ? along / m_uniform_height : -1;
			return row >= 0 && row < m_uniform_count ? row : -1;
		}
		for (std::size_t index = 0; index < m_spans.size(); ++index)
		{
			const span& listed = m_spans[index];
			if (along >= listed.top && along < listed.top + listed.height)
			{
				return listed.pickable ? static_cast<int>(index) : -1;
			}
		}
		return -1;
	}

	bool list_popup_rows::row_in_view(int index) const
	{
		const span row = span_of(index);
		return row.height > 0 && row.top + row.height > m_scroll && row.top < m_scroll + m_view_height;
	}

} // namespace hb::client
