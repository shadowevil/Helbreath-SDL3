#include "ui_layout.h"

#include "content_box.h" // fill_rounded_rect, stroke_rounded_rect
#include "font.h"
#include "panel.h" // draw_outline
#include "ui_colors.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <string>
#include <utility>

namespace hb::client
{

	void draw_item_slot(renderer& target, const rect& box, item_slot_state state, bool accent)
	{
		const color fill = state == item_slot_state::locked ? ui_colors::item_slot_locked_fill
		                                                    : ui_colors::item_slot_fill;
		const color rim = state == item_slot_state::hot ? ui_colors::item_slot_border_hot
		                  : accent                     ? ui_colors::item_slot_border_accent
		                                               : ui_colors::item_slot_border;
		draw_pane_box(target, box, fill, rim);
	}

	void draw_pane_box(renderer& target, const rect& area, const color& fill, const color& border)
	{
		target.fill_rect(area, fill);
		draw_outline(target, area, border);
	}

	void draw_footer_rule(renderer& target, const rect& footer)
	{
		target.fill_rect(rect{footer.x, footer.y, footer.width, footer_rule_thickness}, ui_colors::footer_rule);
	}

	// ---------------------------------------------------------------- section headings

	void draw_section_header(renderer& target, font& face, std::string_view text, int x, int y, int width,
	                         const section_metrics& metrics, section_ink ink)
	{
		if (ink == section_ink::shadowed)
		{
			face.draw_text_shadowed(target, text, x, y, ui_colors::section_heading, ui_colors::text_shadow);
		}
		else
		{
			face.draw_text(target, text, x, y, ui_colors::section_heading);
		}
		const int rule_y = y + face.get_line_height() + metrics.rule_gap;
		target.fill_rect(rect{x, rule_y, width, section_rule_thickness}, ui_colors::section_rule);
	}

	void draw_titled_section(renderer& target, font& face, std::string_view title, const rect& box, const rect& band,
	                         int title_inset)
	{
		draw_pane_box(target, box, ui_colors::pane_fill_faint);
		target.fill_rect(band, ui_colors::pane_fill);
		target.fill_rect(rect{band.x, band.y + band.height, band.width, section_rule_thickness}, ui_colors::section_rule);
		face.draw_text_shadowed(target, title, band.x + title_inset, band.y + (band.height - face.get_line_height()) / 2,
		                        ui_colors::section_heading, ui_colors::text_shadow);
	}

	section_band_walk::placement section_band_walk::next(std::string_view section)
	{
		placement where;
		if (!section.empty() && section != m_section)
		{
			m_section = section;
			// air above a heading that is not the first thing on the page, then the band the heading occupies
			m_y += m_first_section ? 0 : m_bands.gap_above;
			where.opens_section = true;
			where.heading_y = m_y;
			m_y += m_bands.heading_h;
		}
		// rows sit indented under their heading; a stack with no headings keeps the full width
		where.indent = m_section.empty() ? 0 : m_bands.indent;
		where.row_y = m_y;
		m_y += m_row_h;
		m_first_section = false; // a heading after rows gets its air (front-end Sound: volume rows, then a heading)
		return where;
	}

	// ---------------------------------------------------------------- selectable rows

	void draw_row_wash(renderer& target, const rect& row, row_state state)
	{
		if (state == row_state::selected)
		{
			target.fill_rect(row, ui_colors::row_selected);
		}
		else if (state == row_state::hovered)
		{
			target.fill_rect(row, ui_colors::row_hover);
		}
	}

	void row_list::set_item_height(int item_height, int item_gap)
	{
		m_item_height = item_height;
		m_item_gap = item_gap;
	}

	void row_list::clear()
	{
		m_entries.clear();
		m_items.clear();
		m_item_count = 0;
		m_content_height = 0;
	}

	void row_list::add_item()
	{
		add_item(m_item_height);
	}

	void row_list::add_item(int item_height)
	{
		m_items.push_back(m_entries.size());
		m_entries.push_back(entry{false, m_content_height, item_height, {}});
		m_content_height += item_height;
		m_item_count = static_cast<int>(m_items.size());
	}

	void row_list::add_header(std::string text)
	{
		// air above a heading that is not the first row
		const int above = m_entries.empty() ? 0 : m_header_metrics.gap_above;
		m_entries.push_back(entry{true, m_content_height + above, m_header_metrics.heading_h, std::move(text)});
		m_content_height += above + m_header_metrics.heading_h;
	}

	void row_list::set_items(int count)
	{
		clear();
		m_entries.reserve(static_cast<std::size_t>(std::max(0, count)));
		m_items.reserve(static_cast<std::size_t>(std::max(0, count)));
		for (int i = 0; i < count; ++i)
		{
			add_item();
		}
		// clamped once the refill is whole (per add_item it snapped every hover to row 0, HB-0485): a refill
		// that came up shorter drops the hover / selection it no longer has
		if (m_hovered >= m_item_count)
		{
			m_hovered = -1;
		}
		if (m_selected >= m_item_count)
		{
			m_selected = -1;
		}
	}

	void row_list::layout(const rect& viewport, int top_y, int item_width)
	{
		m_viewport = viewport;
		m_top_y = top_y;
		m_item_width = item_width > 0 ? item_width : viewport.width;
	}

	const row_list::entry* row_list::item_entry(int item) const
	{
		if (item < 0 || item >= m_item_count)
		{
			return nullptr;
		}
		return &m_entries[m_items[static_cast<std::size_t>(item)]];
	}

	rect row_list::entry_rect(const entry& row) const
	{
		if (row.header)
		{
			return rect{m_viewport.x, m_top_y + row.offset, m_viewport.width, row.height};
		}
		// an item's gap sits above it and belongs to no row
		return rect{m_viewport.x, m_top_y + row.offset + m_item_gap, m_item_width, row.height - m_item_gap};
	}

	bool row_list::rect_visible(const rect& area) const
	{
		return !(area.y + area.height < m_viewport.y || area.y > m_viewport.y + m_viewport.height);
	}

	rect row_list::item_rect(int item) const
	{
		const entry* row = item_entry(item);
		return row != nullptr ? entry_rect(*row) : rect{};
	}

	bool row_list::item_visible(int item) const
	{
		const entry* row = item_entry(item);
		return row != nullptr && rect_visible(entry_rect(*row));
	}

	int row_list::item_at(int x, int y) const
	{
		if (!m_viewport.contains(x, y))
		{
			return -1;
		}
		for (int i = 0; i < m_item_count; ++i)
		{
			const rect area = item_rect(i);
			// half-open in y, so the shared edge of two adjacent rows belongs to the lower one
			if (x >= area.x && x <= area.x + area.width && y >= area.y && y < area.y + area.height)
			{
				return i;
			}
		}
		return -1;
	}

	void row_list::set_selected(int item)
	{
		m_selected = (item >= 0 && item < m_item_count) ? item : -1;
	}

	row_state row_list::state_of(int item) const
	{
		if (item == m_selected && item >= 0)
		{
			return row_state::selected;
		}
		if (item == m_hovered && item >= 0)
		{
			return row_state::hovered;
		}
		return row_state::normal;
	}

	void row_list::track_hover(const event& incoming)
	{
		if (incoming.type == event_type::mouse_move)
		{
			m_hovered = item_at(incoming.x, incoming.y);
		}
	}

	int row_list::pressed_item(const event& incoming) const
	{
		if (incoming.type != event_type::mouse_button_down || incoming.button != mouse_button::left)
		{
			return -1;
		}
		return item_at(incoming.x, incoming.y);
	}

	bool row_list::handle_key(const event& incoming)
	{
		if (incoming.type != event_type::key_down || m_item_count <= 0)
		{
			return false;
		}
		int next = m_selected;
		switch (incoming.key)
		{
		case key_code::up:
			next = m_selected < 0 ? m_item_count - 1 : std::max(0, m_selected - 1);
			break;
		case key_code::down:
			next = std::min(m_item_count - 1, m_selected + 1);
			break;
		case key_code::home:
			next = 0;
			break;
		case key_code::end:
			next = m_item_count - 1;
			break;
		default:
			return false;
		}
		if (next == m_selected)
		{
			return false;
		}
		m_selected = next;
		return true;
	}

	void row_list::draw_washes(renderer& target) const
	{
		for (int i = 0; i < m_item_count; ++i)
		{
			const rect area = item_rect(i);
			if (rect_visible(area))
			{
				draw_row_wash(target, area, state_of(i));
			}
		}
	}

	void row_list::draw_dividers(renderer& target) const
	{
		for (int i = 0; i < m_item_count; ++i)
		{
			const rect area = item_rect(i);
			if (rect_visible(area))
			{
				target.fill_rect(rect{area.x, area.y + area.height - section_rule_thickness, area.width,
				                      section_rule_thickness},
				                 ui_colors::section_rule);
			}
		}
	}

	void row_list::draw_headers(renderer& target, font& face, section_ink ink, int text_inset) const
	{
		for (const entry& row : m_entries)
		{
			const rect area = entry_rect(row);
			if (row.header && rect_visible(area))
			{
				draw_section_header(target, face, row.text, area.x + text_inset, area.y, area.width - text_inset,
				                    m_header_metrics, ink);
			}
		}
	}

	int row_list::header_count() const
	{
		return static_cast<int>(m_entries.size()) - m_item_count;
	}

	rect row_list::header_rect(int header) const
	{
		int seen = 0;
		for (const entry& row : m_entries)
		{
			if (!row.header)
			{
				continue;
			}
			if (seen == header)
			{
				return entry_rect(row);
			}
			++seen;
		}
		return rect{};
	}

	// ---------------------------------------------------------------- two_pane

	void two_pane::set_scrollable(pane_side side, bool scrollable)
	{
		m_panes[index(side)].scrollable = scrollable;
	}

	void two_pane::layout(const rect& area)
	{
		// each pane takes its share of what the gutter leaves, rounded down, so an even split is exactly even
		const int shared = std::max(0, area.width - m_style.gutter);
		const bool fixed = m_style.left_width > 0;
		const int left_w = fixed ? std::min(m_style.left_width, shared) : shared * m_style.split_percent / percent_whole;
		const int right_w = fixed ? shared - left_w : shared * (percent_whole - m_style.split_percent) / percent_whole;
		m_panes[index(pane_side::left)].box = rect{area.x, area.y, left_w, area.height};
		m_panes[index(pane_side::right)].box = rect{area.x + left_w + m_style.gutter, area.y, right_w, area.height};
		const int inset = m_style.viewport_inset;
		for (pane& each : m_panes)
		{
			if (each.scrollable)
			{
				each.scroll.set_viewport(rect{each.box.x + inset, each.box.y + inset, each.box.width - 2 * inset,
				                              each.box.height - 2 * inset - each.footer_height});
			}
		}
	}

	void two_pane::set_footer_height(pane_side side, int height)
	{
		m_panes[index(side)].footer_height = std::max(0, height);
	}

	rect two_pane::footer_rect(pane_side side) const
	{
		const pane& which = m_panes[index(side)];
		const int inset = m_style.viewport_inset;
		return rect{which.box.x + inset, which.box.y + which.box.height - inset - which.footer_height,
		            which.box.width - 2 * inset, which.footer_height};
	}

	rect two_pane::content_rect(pane_side side) const
	{
		const pane& which = m_panes[index(side)];
		if (which.scrollable)
		{
			return which.scroll.content_rect();
		}
		const int inset = m_style.viewport_inset;
		return rect{which.box.x + inset, which.box.y + inset, which.box.width - 2 * inset,
		            which.box.height - 2 * inset - which.footer_height};
	}

	void two_pane::set_content_height(pane_side side, int height)
	{
		m_panes[index(side)].scroll.set_content_height(height);
	}

	void two_pane::draw_box(renderer& target, pane_side side) const
	{
		draw_pane_box(target, m_panes[index(side)].box);
	}

	void two_pane::draw_divider(renderer& target) const
	{
		const rect& left = m_panes[index(pane_side::left)].box;
		target.fill_rect(rect{left.x + left.width + m_style.gutter / 2, left.y, section_rule_thickness, left.height},
		                 ui_colors::section_rule);
	}

	void two_pane::begin(renderer& target, pane_side side) const
	{
		const pane& which = m_panes[index(side)];
		if (which.scrollable)
		{
			which.scroll.begin(target);
		}
	}

	void two_pane::end(renderer& target, pane_side side, sprite& scrollbar_sheet) const
	{
		const pane& which = m_panes[index(side)];
		if (which.scrollable)
		{
			which.scroll.end(target, scrollbar_sheet);
		}
	}

	bool two_pane::handle_event(const event& incoming)
	{
		for (pane& each : m_panes)
		{
			if (each.scrollable && each.scroll.handle_event(incoming))
			{
				return true;
			}
		}
		return false;
	}

	void two_pane::update(double step_seconds)
	{
		for (pane& each : m_panes)
		{
			if (each.scrollable)
			{
				each.scroll.update(step_seconds);
			}
		}
	}

	// ---------------------------------------------------------------- the progress bar

	int progress_bar_height(progress_bar_size size)
	{
		switch (size)
		{
		case progress_bar_size::thin:
			return thin_bar_height;
		case progress_bar_size::thick:
		case progress_bar_size::labelled: // sized by its font instead (measure_labelled_progress_bar)
			return thick_bar_height;
		default:
			return normal_bar_height;
		}
	}

	progress_bar_layout measure_progress_bar(const rect& row, progress_bar_size size, font* readout_font)
	{
		progress_bar_layout bar;
		bar.size = size;
		const int height = progress_bar_height(size);
		int track_w = row.width;
		if (readout_font != nullptr)
		{
			bar.readout = true;
			bar.readout_right = row.x + row.width;
			bar.readout_y = row.y + (row.height - readout_font->get_line_height()) / 2;
			track_w = std::max(0, row.width - readout_font->measure_text(widest_readout) - readout_gap);
		}
		bar.track = rect{row.x, row.y + (row.height - height) / 2, track_w, height};
		return bar;
	}

	int labelled_progress_bar_height(font& label_font)
	{
		return label_font.get_line_height() + 2 * (labelled_bar_pad + bar_rim_thickness);
	}

	progress_bar_layout measure_labelled_progress_bar(const rect& row, font& label_font)
	{
		progress_bar_layout bar;
		bar.size = progress_bar_size::labelled;
		const int height = labelled_progress_bar_height(label_font);
		bar.track = rect{row.x, row.y + (row.height - height) / 2, row.width, height};
		return bar;
	}

	void draw_progress_bar(renderer& target, const progress_bar_layout& bar, double fraction,
	                       const progress_bar_palette& palette, font* readout_font, double sub_fraction,
	                       std::string_view centre_label)
	{
		const rect& track = bar.track;
		const int radius = ui_corner_radius_tight; // clamped to half the height by the helpers: a thin bar stays a pill
		fill_rounded_rect(target, track, radius, palette.track);
		const double clamped = std::clamp(fraction, 0.0, 1.0);
		const int fill_w = static_cast<int>(std::lround(clamped * track.width));
		if (fill_w > 0)
		{
			// The fill keeps a fully rounded leading end at any percent (HB-0493), from shapes whose size never
			// changes as the bar moves (so no new bitmap per frame): the full-track pill clipped to the body, and a
			// cap - a pill as long as the bar is tall - clipped to its own leading half. The two never overlap, so a
			// translucent fill blends once. A sliver shorter than the cap is the cap alone, clipped to the sliver.
			const int cap_w = std::min(track.width, track.height);
			const int cap_x = std::max(track.x, track.x + fill_w - cap_w);
			const int join_x = std::max(track.x, track.x + fill_w - cap_w / 2);
			const rect cap{cap_x, track.y, cap_w, track.height};
			const auto draw_fill = [&](const rect& shape, const rect& clip)
			{
				target.push_clip(clip);
				fill_rounded_rect_shaded(target, shape, radius, palette.fill_top, palette.fill_bottom);
				target.pop_clip();
				target.push_clip(rect{clip.x, clip.y, clip.width, bar_rim_thickness});
				fill_rounded_rect(target, shape, radius, palette.highlight);
				target.pop_clip();
			};
			if (join_x > track.x)
			{
				draw_fill(track, rect{track.x, track.y, join_x - track.x, track.height});
			}
			draw_fill(cap, rect{join_x, track.y, track.x + fill_w - join_x, track.height});
		}
		if (bar.size == progress_bar_size::thick && sub_fraction >= 0.0)
		{
			const int sub_w = static_cast<int>(std::lround(std::clamp(sub_fraction, 0.0, 1.0) *
			                                               (track.width - 2 * radius)));
			target.fill_rect(rect{track.x + radius, track.y + track.height - bar_rim_thickness - sub_progress_thickness,
			                      sub_w, sub_progress_thickness},
			                 palette.sub_progress);
		}
		stroke_rounded_rect(target, track, radius, palette.rim);
		if (!centre_label.empty() && readout_font != nullptr)
		{
			readout_font->draw_text_shadowed(target, centre_label,
			                                 track.x + (track.width - readout_font->measure_text(centre_label)) / 2,
			                                 track.y + (track.height - readout_font->get_line_height()) / 2,
			                                 palette.readout, ui_colors::text_shadow);
		}
		if (bar.readout && readout_font != nullptr)
		{
			const std::string text = std::format("{}%", std::lround(clamped * progress_percent_whole));
			readout_font->draw_text(target, text, bar.readout_right - readout_font->measure_text(text), bar.readout_y,
			                        palette.readout);
		}
	}

} // namespace hb::client
