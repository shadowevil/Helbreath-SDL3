#include "ui_message_input.h"

#include "font.h"
#include "ui_colors.h"
#include "ui_icons.h"

#include <algorithm>
#include <utility>

namespace hb::client
{

	message_input::message_input(font& field_font, std::size_t max_length)
		: m_field(rect{}, field_font, false, max_length)
	{
		m_send.set_icon(ui_icons::send);
		m_send.set_enabled(false);
	}

	void message_input::set_bounds(const rect& whole)
	{
		m_bounds = whole;
		const int button = whole.height;
		const int field_width = std::max(0, whole.width - button - send_gap);
		m_field.set_bounds(rect{whole.x, whole.y, field_width, whole.height});
		m_send.set_bounds(rect{whole.x + whole.width - button, whole.y, button, button});
	}

	std::string message_input::take_value()
	{
		std::string typed = m_field.get_value();
		m_field.clear();
		return typed;
	}

	void message_input::update(double step_seconds)
	{
		m_field.update(step_seconds);
	}

	void message_input::render(renderer& target, font& placeholder_face, font& icon_face)
	{
		m_send.set_enabled(!empty());
		m_field.render(target);
		if (empty() && m_placeholder_visible && !m_placeholder.empty())
		{
			const rect& box = m_field.bounds();
			target.push_clip(box);
			placeholder_face.draw_text(target, m_placeholder, box.x + text_box::text_pad_x,
			                           box.y + (box.height - placeholder_face.get_line_height()) / 2,
			                           ui_colors::input_placeholder);
			target.pop_clip();
		}
		m_send.render(target, icon_face);
	}

	bool message_input::handle_event(const event& incoming, sound_manager& audio, bool& submitted)
	{
		submitted = false;
		m_send.set_enabled(!empty());

		bool sent = false;
		if (m_send.handle_event(incoming, audio, sent))
		{
			submitted = sent;
			return true;
		}

		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
		{
			if (m_field.contains(incoming.x, incoming.y))
			{
				m_field.set_active(true);
				m_field.begin_mouse_selection(incoming.x);
				return true;
			}
			m_field.set_active(false);
			return false;
		}
		if (!m_field.is_active())
		{
			return false;
		}
		if (incoming.type == event_type::key_down && incoming.key == key_code::enter)
		{
			submitted = !empty() && !incoming.repeat; // a held Enter sends once, never once per key repeat
			return true;
		}
		m_field.handle_event(incoming); // keys, typed text and the drag-selection moves and releases
		return incoming.type == event_type::text_input || incoming.type == event_type::key_down;
	}

	// ------------------------------------------------------------------ pane_input

	void pane_input::open(font& field_font, std::size_t max_length, std::function<void()> on_submit)
	{
		m_input = std::make_unique<message_input>(field_font, max_length);
		m_on_submit = std::move(on_submit);
	}

	void pane_input::place(const rect& footer)
	{
		if (m_input)
		{
			m_input->set_bounds(rect{footer.x + band_pad, footer.y + footer.height - band_pad - field_height,
			                         std::max(1, footer.width - 2 * band_pad), field_height});
		}
	}

	void pane_input::focus()
	{
		if (m_input)
		{
			m_input->set_active(true);
		}
	}

	void pane_input::blur()
	{
		if (m_input)
		{
			m_input->set_active(false);
		}
	}

	void pane_input::blur_unless_on(int x, int y)
	{
		if (active() && !m_input->bounds().contains(x, y))
		{
			m_input->set_active(false);
		}
	}

	bool pane_input::handle_event(const event& incoming, bool live, sound_manager& audio)
	{
		if (!m_input)
		{
			return false;
		}
		bool submitted = false;
		bool consumed = false;
		if (incoming.type == event_type::key_down || incoming.type == event_type::text_input)
		{
			if (m_input->is_active())
			{
				m_input->handle_event(incoming, audio, submitted);
				consumed = true; // a focused input takes every key
			}
			else if (live && incoming.type == event_type::key_down && incoming.key == key_code::enter)
			{
				m_input->set_active(true); // Enter focuses the input, as it opens the chat line
				return true;
			}
		}
		else if (live)
		{
			consumed = m_input->handle_event(incoming, audio, submitted);
		}
		if (submitted && m_on_submit)
		{
			m_on_submit();
		}
		return consumed;
	}

	void pane_input::update(double step_seconds, bool shown)
	{
		if (m_input)
		{
			m_input->update(step_seconds);
		}
		if (!shown)
		{
			blur();
		}
	}

} // namespace hb::client
