#include "ui_message_popup.h"

#include "font.h"

#include <algorithm>

namespace hb::client
{

	rich_text::faces message_popup_body::faces_of(font& face)
	{
		return rich_text::faces{face, nullptr, nullptr, nullptr, 1.0f, line_gap};
	}

	int message_popup_body::fit(std::string_view text, std::span<const std::string> arguments, font& face, int width,
	                            int floor_lines, rich_text::argument_inks inks)
	{
		const rich_text::block& laid =
			m_paragraph.layout(text, arguments, rich_text::all_syntax, faces_of(face), width, inks);
		m_block_h = laid.rows.empty() ? 0 : laid.height - line_gap;
		m_band_h = std::max(m_block_h, floor_lines * face.get_line_height() + (floor_lines - 1) * line_gap);
		return m_band_h;
	}

	int message_popup_body::draw(renderer& target, std::string_view text, std::span<const std::string> arguments,
	                             font& face, const rect& area, const color& ink, rich_text::argument_inks inks)
	{
		const int band_top = area.y + top_pad;
		rich_text::draw_centred(target, m_paragraph, text, arguments, rich_text::all_syntax, face, line_gap, area.x,
		                        area.width, band_top + (m_band_h - m_block_h) / 2, ink, ui_colors::no_shadow, inks);
		return band_top + m_band_h;
	}

} // namespace hb::client
