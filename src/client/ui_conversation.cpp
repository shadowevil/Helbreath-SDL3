#include "ui_conversation.h"

#include "content_box.h"
#include "font.h"
#include "ui_colors.h"

#include <algorithm>
#include <utility>

namespace hb::client
{

	void conversation_view::set_lines(std::vector<conversation_line> lines)
	{
		m_lines.clear();
		m_lines.reserve(lines.size());
		for (conversation_line& line : lines)
		{
			m_lines.push_back(bubble{std::move(line), {}, 0, 0, 0, 0});
		}
		m_stale = true;
	}

	void conversation_view::append(conversation_line line)
	{
		m_lines.push_back(bubble{std::move(line), {}, 0, 0, 0, 0});
		m_stale = true;
	}

	void conversation_view::measure(const conversation_faces& faces, int width)
	{
		if (!m_stale && width == m_width && &faces.body == m_body && faces.scale == m_scale)
		{
			return;
		}
		m_width = width;
		m_body = &faces.body;
		m_scale = faces.scale;
		m_stale = false;

		const int widest = std::max(1, width * bubble_max_percent / percent_whole);
		const int inner_max = std::max(1, widest - bubble_pad_x * 2);
		const rich_text::faces text_faces{faces.body, &faces.name, nullptr, faces.emoji, faces.scale};
		const int header_height = std::max(faces.name.get_line_height(), faces.time.get_line_height());

		int offset = 0;
		for (bubble& each : m_lines)
		{
			const std::vector<rich_text::span> spans =
				m_parse_text ? m_parse_text(each.line.text) : rich_text::parse(each.line.text, {}, rich_text::typed_syntax);
			each.text = rich_text::layout(spans, text_faces, inner_max);
			int text_width = 0;
			for (const rich_text::row& row : each.text.rows)
			{
				text_width = std::max(text_width, row.width);
			}
			each.sender_width = faces.name.measure_text(each.line.sender);
			const int header_width = each.sender_width + header_gap + faces.time.measure_text(each.line.time_text);
			each.width = std::max(text_width, header_width) + bubble_pad_x * 2;
			each.height = bubble_pad_y * 2 + header_height + header_text_gap + each.text.height;
			each.offset = offset;
			offset += each.height + bubble_gap;
		}
		m_content_height = m_lines.empty() ? 0 : offset - bubble_gap;
	}

	int conversation_view::top_in(const rect& area, int scroll_offset) const
	{
		if (m_content_height < area.height)
		{
			return area.y + area.height - m_content_height;
		}
		return area.y - scroll_offset;
	}

	void conversation_view::render(renderer& target, const conversation_faces& faces, const rect& area, int top_y) const
	{
		const rich_text::faces text_faces{faces.body, &faces.name, nullptr, faces.emoji, faces.scale};
		const int header_height = std::max(faces.name.get_line_height(), faces.time.get_line_height());
		target.push_clip(area); // a bubble partly scrolled out never draws over the controls beside the area
		for (const bubble& each : m_lines)
		{
			const int y = top_y + each.offset;
			if (y + each.height < area.y || y > area.y + area.height)
			{
				continue;
			}
			const int x = each.line.own ? area.x + area.width - each.width : area.x;
			const rect box{x, y, each.width, each.height};
			fill_rounded_rect(target, box, ui_corner_radius_tooltip, ui_colors::bubble_fill);
			stroke_rounded_rect_crisp(target, box, ui_corner_radius_tooltip,
			                          each.line.own ? ui_colors::bubble_border_own : ui_colors::bubble_border_other);

			const int text_x = x + bubble_pad_x;
			const int header_y = y + bubble_pad_y;
			faces.name.draw_text_shadowed(target, each.line.sender, text_x,
			                              header_y + (header_height - faces.name.get_line_height()) / 2,
			                              each.line.own ? ui_colors::bubble_name_own : ui_colors::bubble_name_other,
			                              ui_colors::text_shadow);
			faces.time.draw_text(target, each.line.time_text,
			                     text_x + each.sender_width + header_gap,
			                     header_y + (header_height - faces.time.get_line_height()) / 2, ui_colors::bubble_time);
			rich_text::draw(target, each.text, text_faces, text_x, each.width - bubble_pad_x * 2,
			                static_cast<float>(header_y + header_height + header_text_gap), rich_text::align::left,
			                ui_colors::bubble_text, ui_colors::text_shadow, 1.0);
		}
		target.pop_clip();
	}

} // namespace hb::client
