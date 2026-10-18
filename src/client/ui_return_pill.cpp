#include "ui_return_pill.h"

#include "content_box.h"
#include "font.h"
#include "ui_math.h" // scaled_length, with_alpha
#include "ui_colors.h"

namespace hb::client
{

	void return_pill::set_text(std::string_view lang_template, std::span<const std::string> arguments)
	{
		m_spans = rich_text::parse(lang_template, arguments, rich_text::all_syntax);
	}

	void return_pill::measure(font& face, font* icon_face)
	{
		const return_pill_style& style = *m_style;
		m_label = rich_text::layout(m_spans, rich_text::faces{face}, rich_text::unwrapped_width);
		const int label_width = m_label.rows.empty() ? 0 : m_label.rows.front().width;
		int width = label_width + style.pad_x * 2;
		if (m_icon != 0 && icon_face != nullptr)
		{
			width += icon_face->measure_icon(m_icon) + style.icon_gap;
		}
		m_box.width = width;
		m_box.height = style.height;
	}

	void return_pill::hide()
	{
		m_box.width = 0;
		m_box.height = 0;
		m_pointer.clear();
	}

	void return_pill::render(renderer& target, font& face, font* icon_face, double alpha) const
	{
		const auto faded = [alpha](const color& base)
		{
			return with_alpha(base, alpha);
		};
		if (!shown())
		{
			return;
		}
		const return_pill_style& style = *m_style;
		// A BUTTON with the kit's three states: quiet at rest, an unmistakable step on hover (its only cue that it
		// can be clicked), gold while held.
		const bool hot = m_pointer.hot();
		const bool pressed = m_pointer.pressed();
		const color fill = faded(pressed ? style.fill_pressed : hot ? style.fill_hover : style.fill);
		const color border = faded(pressed ? style.border_pressed : hot ? style.border_hover : style.border);
		// the label lifts off its rest value on hover, not just the frame
		const color label = faded(hot ? style.ink_hover : style.ink);
		draw_pill_frame(target, m_box, fill, border, style.border_px);

		int x = m_box.x + style.pad_x;
		if (m_icon != 0 && icon_face != nullptr)
		{
			icon_face->draw_icon(target, m_icon, x, m_box.y + (m_box.height - icon_face->get_line_height()) / 2, label);
			x += icon_face->measure_icon(m_icon) + style.icon_gap;
		}
		// ...while a run the template coloured (the count) keeps its own colour in every state
		const int text_y = m_box.y + (m_box.height - face.get_line_height()) / 2;
		rich_text::draw(target, m_label, rich_text::faces{face}, x, m_label.wrap_width, static_cast<float>(text_y),
		                rich_text::align::left, hot ? style.ink_hover : style.ink, ui_colors::text_shadow, alpha);
	}

	void return_pill::update_hover(int pointer_x, int pointer_y)
	{
		m_pointer.track(shown() && m_box.contains(pointer_x, pointer_y));
		if (!shown())
		{
			m_pointer.disarm(); // the pill went away mid-press: there is nothing left to release onto
		}
	}

	bool return_pill::press(int pointer_x, int pointer_y)
	{
		// armed, not activated: the release acts, so the held look gets its frames; a press elsewhere cancels
		return m_pointer.press(shown() && m_box.contains(pointer_x, pointer_y));
	}

	bool return_pill::release(int pointer_x, int pointer_y, bool& activated)
	{
		// a release dragged off cancels
		return m_pointer.release(shown() && m_box.contains(pointer_x, pointer_y), activated);
	}

	bool return_pill::handle_event(const event& incoming, bool& activated)
	{
		activated = false;
		if (incoming.type == event_type::mouse_move)
		{
			update_hover(incoming.x, incoming.y);
			return false; // the page's other hover hints need the same stream
		}
		if (incoming.button != mouse_button::left)
		{
			return false;
		}
		if (incoming.type == event_type::mouse_button_down)
		{
			return press(incoming.x, incoming.y);
		}
		if (incoming.type == event_type::mouse_button_up)
		{
			return release(incoming.x, incoming.y, activated);
		}
		return false;
	}

} // namespace hb::client
