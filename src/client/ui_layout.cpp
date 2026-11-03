#include "ui_layout.h"

#include "content_box.h" // fill_rounded_rect, stroke_rounded_rect
#include "font.h"
#include "lang.h" // craft_progress's "n left"
#include "panel.h" // draw_outline
#include "screen.h" // screen_context - the empty notice's face
#include "ui_colors.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <string>
#include <utility>

namespace hb::client
{

	void draw_item_slot(renderer& target, const rect& box, item_slot_state state, bool accent, item_slot_shape shape)
	{
		const bool hot = state == item_slot_state::hot;
		const color fill = state == item_slot_state::locked ? ui_colors::item_slot_locked_fill
		                                                    : ui_colors::item_slot_fill;
		const color rim = hot      ? ui_colors::item_slot_border_hot
		                  : accent ? ui_colors::item_slot_border_accent
		                           : ui_colors::item_slot_border;
		if (shape == item_slot_shape::square)
		{
			draw_pane_box(target, box, fill, rim);
			return;
		}
		// round: a disc; hot, it is a translucent warm glow brightening toward its rim, as light caught on the point
		constexpr int glow_reach_divisor = 3; // the glow eases in over a third of the disc's width
		if (hot)
		{
			fill_rounded_rect(target, box, ui_corner_radius_round, ui_colors::item_slot_round_hot_fill);
			draw_inner_glow(target, box, ui_corner_radius_round, std::max(1, box.width / glow_reach_divisor),
			                ui_colors::item_slot_round_hot_glow);
			stroke_rounded_rect_crisp(target, box, ui_corner_radius_round, ui_colors::item_slot_round_hot_rim);
			return;
		}
		fill_rounded_rect(target, box, ui_corner_radius_round, fill);
		stroke_rounded_rect_crisp(target, box, ui_corner_radius_round, rim);
	}

	void draw_pane_box(renderer& target, const rect& area, const color& fill, const color& border)
	{
		target.fill_rect(area, fill);
		draw_outline(target, area, border);
	}

	int stat_tile_height(font& caption_face, font& value_face, font& sub_face)
	{
		return 2 * stat_tile_pad_y + caption_face.get_line_height() + value_face.get_line_height() +
		       sub_face.get_line_height();
	}

	void draw_stat_tile(renderer& target, const rect& tile, font& caption_face, std::string_view caption, font& value_face,
	                    std::string_view value, font& sub_face, std::string_view sub, const stat_tile_style& style)
	{
		draw_pane_box(target, tile, style.fill);
		const int x = tile.x + stat_tile_pad_x;
		int y = tile.y + stat_tile_pad_y;
		target.push_clip(tile);
		caption_face.draw_text_shadowed(target, caption, x, y, style.caption_ink, style.shadow);
		y += caption_face.get_line_height();
		value_face.draw_text_shadowed(target, value, x, y, style.value_ink, style.shadow);
		y += value_face.get_line_height();
		if (!sub.empty())
		{
			sub_face.draw_text_shadowed(target, sub, x, y, style.sub_ink, style.shadow);
		}
		target.pop_clip();
	}

	void draw_footer_rule(renderer& target, const rect& footer)
	{
		target.fill_rect(rect{footer.x, footer.y, footer.width, footer_rule_thickness}, ui_colors::footer_rule);
	}

	void label_value_row::draw(renderer& target, font& label_face, std::string_view label, font& value_face,
	                           std::string_view value, const rect& row, int value_edge, const label_value_style& style)
	{
		const bool shadowed = style.shadow.a > 0;
		const auto run = [&](font& face, std::string_view text, int x, const color& ink)
		{
			const int y = row.y + (row.height - face.get_line_height()) / 2;
			if (shadowed)
			{
				face.draw_text_shadowed(target, text, x, y, ink, style.shadow);
				return;
			}
			face.draw_text(target, text, x, y, ink);
		};
		run(label_face, label, row.x, style.label_ink);
		int value_x = value_edge;
		if (style.align == value_align::right)
		{
			value_x -= m_value_widths.get(value_face, 0, value,
			                              [&] { return value_face.measure_text_drawn(target, value); });
		}
		run(value_face, value, value_x, style.value_ink);
	}

	list_row_line::list_row_line(const rect& row, int left, int right, int line_top, int line_height)
		: m_row(row)
		, m_left(left)
		, m_right(right)
		, m_line_top(line_top)
		, m_line_height(line_height)
	{
	}

	int list_row_line::lead(int width, int gap)
	{
		const int x = m_left;
		m_left += width + gap;
		return x;
	}

	int list_row_line::trail(int width, int gap)
	{
		m_right -= width;
		const int x = m_right;
		m_right -= gap;
		return x;
	}

	int list_row_line::trail_if_name_fits(int width, int gap, int name_width)
	{
		if (m_left + name_width + gap + width > m_right)
		{
			return not_placed;
		}
		return trail(width, gap);
	}

	void list_row_line::trail_from(int x, int gap)
	{
		m_right = std::min(m_right, x - gap);
	}

	rect list_row_line::name_clip() const
	{
		return rect{m_left, m_row.y, std::max(0, m_right - m_left), m_row.height};
	}

	void list_row_line::draw_name(renderer& target, font& face, std::string_view text, const color& ink,
	                              const color& shadow) const
	{
		target.push_clip(name_clip());
		face.draw_text_shadowed(target, text, m_left, centre_y(face.get_line_height()), ink, shadow);
		target.pop_clip();
	}

	void draw_drop_cue(renderer& target, rich_text::paragraph& cache, std::string_view text, screen_context& ctx,
	                   const rect& area)
	{
		target.fill_rect(area, ui_colors::drop_veil);
		rich_text::draw_centred_in(target, cache, text, rich_text::all_syntax, ctx.dialog_font_bold, area,
		                           empty_notice_inset, ui_colors::gold_title, ui_colors::text_shadow);
	}

	void draw_cooldown_text(renderer& target, font& face, std::string_view text, int x, int y, const color& ink,
	                        double cooldown)
	{
		if (cooldown <= 0.0)
		{
			face.draw_text(target, text, x, y, ink);
			return;
		}
		face.draw_text(target, text, x, y, ui_colors::spell_cooldown_shroud);
		// measured only while cooling: the plain path above is the common one
		const int text_width = face.measure_text(text);
		const int revealed = static_cast<int>(std::lround((1.0 - std::min(1.0, cooldown)) * text_width));
		if (revealed <= 0)
		{
			return;
		}
		target.push_clip(rect{x + text_width - revealed, y, revealed, face.get_line_height()});
		face.draw_text(target, text, x, y, ink);
		target.pop_clip();
	}

	rect placeholder_inner(const rect& row)
	{
		return rect{row.x + placeholder_inset, row.y + placeholder_inset, row.width - 2 * placeholder_inset,
		            row.height - 2 * placeholder_inset};
	}

	void draw_placeholder_frame(renderer& target, const rect& row)
	{
		draw_dashed_outline(target, placeholder_inner(row), ui_colors::placeholder_rim, placeholder_dash,
		                    placeholder_gap);
	}

	rect detail_header_icon(const rect& area, const detail_header_style& style)
	{
		return rect{area.x, area.y, style.icon_size, style.icon_size};
	}

	int detail_header_text_x(const rect& area, const detail_header_style& style)
	{
		return style.icon_size > 0 ? area.x + style.icon_size + style.icon_gap : area.x;
	}

	int draw_detail_header(renderer& target, const rect& area, std::span<const header_line> lines,
	                       const detail_header_style& style)
	{
		const int text_x = detail_header_text_x(area, style);
		int stacked = 0;
		for (const header_line& line : lines)
		{
			stacked += line.face.get_line_height();
		}
		target.push_clip(rect{text_x, area.y, std::max(1, area.x + area.width - text_x), stacked});
		int y = area.y;
		for (const header_line& line : lines)
		{
			line.face.draw_text_shadowed(target, line.text, text_x, y, line.ink, style.shadow);
			y += line.face.get_line_height();
		}
		target.pop_clip();
		return std::max(style.icon_size, stacked);
	}

	void draw_empty_notice(renderer& target, rich_text::paragraph& cache, std::string_view text, screen_context& ctx,
	                       const rect& box)
	{
		rich_text::draw_centred_in(target, cache, text, rich_text::all_syntax, ctx.dialog_font_regular, box,
		                           empty_notice_inset, ui_colors::empty_notice);
	}

	// ---------------------------------------------------------------- section headings

	void draw_section_rule(renderer& target, int x, int y, int width)
	{
		target.fill_rect(rect{x, y, width, section_rule_thickness}, ui_colors::section_rule);
	}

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
		draw_section_rule(target, x, y + face.get_line_height() + metrics.rule_gap, width);
	}

	void draw_titled_section(renderer& target, font& face, std::string_view title, const rect& box, const rect& band,
	                         int title_inset)
	{
		draw_pane_box(target, box, ui_colors::pane_fill_faint);
		target.fill_rect(band, ui_colors::pane_fill);
		draw_section_rule(target, band.x, band.y + band.height, band.width);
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

	void row_list::set_columns(int columns, int column_gap)
	{
		m_columns = std::max(1, columns);
		m_column_gap = std::max(0, column_gap);
	}

	int row_list::columns_for(int width, int min_item_width, int column_gap)
	{
		if (min_item_width <= 0)
		{
			return 1;
		}
		return std::max(1, (width + column_gap) / (min_item_width + column_gap));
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
		// a grid band with room left takes the item beside the last one, at the band's offset and height
		if (m_columns > 1 && !m_entries.empty() && !m_entries.back().header && m_entries.back().column + 1 < m_columns)
		{
			const entry& left = m_entries.back();
			m_items.push_back(m_entries.size());
			m_entries.push_back(entry{false, left.offset, left.height, {}, left.column + 1});
			m_item_count = static_cast<int>(m_items.size());
			return;
		}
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
		if (m_pointer_known)
		{
			m_hovered = item_at(m_pointer_x, m_pointer_y); // the rows moved under a still cursor
		}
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
		if (m_columns <= 1)
		{
			return rect{m_viewport.x, m_top_y + row.offset + m_item_gap, m_item_width, row.height - m_item_gap};
		}
		const int cell_w = std::max(0, (m_item_width - m_column_gap * (m_columns - 1)) / m_columns);
		return rect{m_viewport.x + row.column * (cell_w + m_column_gap), m_top_y + row.offset + m_item_gap, cell_w,
		            row.height - m_item_gap};
	}

	row_list::item_range row_list::visible_items() const
	{
		// item offsets never decrease in item order, so the visible items are one run found by two searches
		const auto bottom_of = [this](std::size_t index)
		{
			const entry& row = m_entries[index];
			return m_top_y + row.offset + row.height;
		};
		const auto top_of = [this](std::size_t index) { return m_top_y + m_entries[index].offset + m_item_gap; };
		const int view_top = m_viewport.y;
		const int view_bottom = m_viewport.y + m_viewport.height;
		const auto first = std::partition_point(m_items.begin(), m_items.end(),
		                                        [&](std::size_t index) { return bottom_of(index) < view_top; });
		const auto end = std::partition_point(first, m_items.end(),
		                                      [&](std::size_t index) { return top_of(index) <= view_bottom; });
		return item_range{static_cast<int>(first - m_items.begin()), static_cast<int>(end - m_items.begin())};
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
		const item_range shown = visible_items(); // only the rows the viewport shows
		for (int i = shown.first; i < shown.end; ++i)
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
			m_pointer_x = incoming.x;
			m_pointer_y = incoming.y;
			m_pointer_known = true;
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
		const item_range shown = visible_items(); // only the rows the viewport shows
		for (int i = shown.first; i < shown.end; ++i)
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
		const item_range shown = visible_items(); // only the rows the viewport shows
		for (int i = shown.first; i < shown.end; ++i)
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

	void meter_row::set(int row_width, const progress_bar_layout& row_relative)
	{
		m_width = row_width;
		m_bar = row_relative;
	}

	progress_bar_layout meter_row::on_row(const rect& row) const
	{
		progress_bar_layout bar = m_bar;
		bar.track.x += row.x;
		bar.track.y += row.y;
		bar.readout_right += row.x;
		bar.readout_y += row.y;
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
		// a bar too thin for a rim and a fill inside it (the 2 px thin size) is all rim: skip the rim, keep the fill
		if (track.height > 2 * bar_rim_thickness)
		{
			stroke_rounded_rect(target, track, radius, palette.rim);
		}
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

	void craft_progress::draw(renderer& target, const progress_bar_layout& bar, font& label_font, bool running,
	                          int crafts_left, double elapsed_seconds, double total_seconds, std::string_view left_key)
	{
		const int key = running ? crafts_left : idle_key;
		if (key != m_key)
		{
			m_key = key;
			m_label = running ? lang::format(left_key, {std::to_string(crafts_left)}) : std::string();
		}
		const double fraction = running && total_seconds > 0.0 ? std::clamp(elapsed_seconds / total_seconds, 0.0, 1.0) : 0.0;
		draw_progress_bar(target, bar, fraction, craft_bar_palette, &label_font, no_sub_progress, m_label);
	}

} // namespace hb::client
