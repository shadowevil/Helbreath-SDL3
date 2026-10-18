#include "ui_icon_button.h"

#include "content_box.h"
#include "font.h"
#include "font_cache.h"
#include "sound_manager.h"
#include "ui_colors.h"

namespace hb::client
{

	font& icon_button_font(font_cache& fonts, float draw_scale)
	{
		return fonts.at(font_face::icons, icon_button_em, draw_scale);
	}

	font& icon_button_dialog_font(font_cache& fonts)
	{
		return fonts.pin(font_face::icons, icon_button_em, font_density::dialog);
	}

	void icon_button::render(renderer& target, font& icon_face) const
	{
		const bool lit = m_enabled && (m_pointer.hot() || m_pointer.armed());
		const color fill = (m_enabled && m_pointer.pressed()) ? ui_colors::icon_button_fill_pressed : ui_colors::icon_button_fill;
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

	bool icon_button::handle_event(const event& incoming, sound_manager& audio, bool& activated)
	{
		const bool inside = m_box.width > 0 && m_box.contains(incoming.x, incoming.y);
		const bool consumed = m_pointer.handle(incoming, inside, m_enabled, activated);
		if (activated)
		{
			audio.play_ui_click();
		}
		return consumed;
	}

} // namespace hb::client
