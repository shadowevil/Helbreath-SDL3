#include "ui_icon_button.h"

#include "content_box.h"
#include "font.h"
#include "font_cache.h"
#include "ui_colors.h"

namespace hb::client
{

	font& icon_button_font(font_cache& fonts, float draw_scale)
	{
		return fonts.at(font_face::icons, icon_button_em, draw_scale);
	}

	void icon_button::render(renderer& target, font& icon_face) const
	{
		const bool lit = m_enabled && (m_pointer.hot() || m_pointer.armed());
		const color fill = (m_enabled && m_pointer.pressed()) ? ui_colors::icon_button_fill_pressed : ui_colors::dropdown_field_fill;
		fill_rounded_rect(target, m_box, ui_corner_radius_tight, fill);
		stroke_rounded_rect_crisp(target, m_box, ui_corner_radius_tight,
		                          lit ? ui_colors::form_field_border_hot : ui_colors::form_field_border);

		color ink = ui_colors::icon_button_ink;
		if (!m_enabled)
		{
			ink = ui_colors::icon_button_ink_disabled;
		}
		else if (lit)
		{
			ink = ui_colors::icon_button_ink_hover;
		}
		// the glyph's line box is its em, so centre the advance and the line height in the square
		icon_face.draw_icon(target, m_icon, m_box.x + (m_box.width - icon_face.measure_icon(m_icon)) / 2,
		                    m_box.y + (m_box.height - icon_face.get_line_height()) / 2, ink);
	}

	bool icon_button::handle_event(const event& incoming, bool& activated)
	{
		activated = false;
		if (incoming.type == event_type::mouse_move)
		{
			m_pointer.track(m_enabled && m_box.contains(incoming.x, incoming.y));
			return false; // the page's other hover hints need the same stream
		}
		if (!m_enabled || incoming.button != mouse_button::left)
		{
			return false;
		}
		const bool inside = m_box.contains(incoming.x, incoming.y);
		if (incoming.type == event_type::mouse_button_down)
		{
			return m_pointer.press(inside); // a press anywhere else disarms
		}
		if (incoming.type == event_type::mouse_button_up)
		{
			m_pointer.release(inside, activated);
			return activated; // a release dragged off the button cancels, the way a button does
		}
		return false;
	}

} // namespace hb::client
