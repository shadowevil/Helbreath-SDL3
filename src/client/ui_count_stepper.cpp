#include "ui_count_stepper.h"

#include "ui_colors.h"
#include "ui_layout.h" // draw_pane_box

#include <algorithm>
#include <string>

namespace hb::client
{

	count_stepper::count_stepper(font& field_font)
		: m_field(rect{}, field_font, false, text_box::digit_capacity(1))
	{
		m_field.set_digits_only(true);
		m_boxes.add(m_field);
	}

	void count_stepper::set_range(int low, int high)
	{
		m_low = low;
		m_high = std::max(low, high);
		m_field.set_max_length(text_box::digit_capacity(m_high));
	}

	void count_stepper::set_value(int value)
	{
		m_field.set_value(std::to_string(std::clamp(value, m_low, m_high)));
	}

	void count_stepper::place(const rect& field)
	{
		m_field.set_bounds(field);
		m_stepper.place_around(field, stud_size, stud_gap);
		m_stepper.place_max();
	}

	void count_stepper::place_group(int group_x, int y, int field_width)
	{
		place(rect{group_x + stud_size + stud_gap, y, field_width, field_height});
	}

	void count_stepper::place_centred(const rect& area, int y, int field_width)
	{
		place_group(area.x + (area.width - group_width_with_max(field_width)) / 2, y, field_width);
	}

	void count_stepper::sync_studs()
	{
		m_stepper.set_enabled(can_decrement(), can_increment());
	}

	bool count_stepper::handle_event(const event& incoming, const input_modifiers& held, sound_manager& audio)
	{
		sync_studs();
		stepper_step step;
		bool stepper_took = m_stepper.handle_event(incoming, step, held);
		if (step.direction != 0)
		{
			set_value(value() + step.direction * step.amount);
		}
		bool max_activated = false;
		stepper_took = m_stepper.handle_max(incoming, audio, max_activated) || stepper_took;
		if (max_activated && !m_locked)
		{
			set_value(m_max_target > 0 ? m_max_target : m_high);
		}
		switch (incoming.type)
		{
		case event_type::mouse_move:
			m_boxes.handle_event(incoming); // the field extends a drag-selection
			return false;
		case event_type::mouse_button_down:
			// otherwise a click in the field focuses it / places the caret
			return stepper_took || (incoming.button == mouse_button::left && m_boxes.handle_event(incoming));
		case event_type::mouse_button_up:
			return m_boxes.handle_event(incoming) || stepper_took;
		default:
			return false;
		}
	}

	void count_stepper::render(renderer& target, sprite& stepper_sheet)
	{
		sync_studs();
		m_stepper.render(target, stepper_sheet);
		m_boxes.render(target);
	}

	void count_stepper::cancel_press()
	{
		m_stepper.cancel_press();
		m_field.cancel_press();
	}

	void draw_count_readout(renderer& target, font& face, const rect& box, int value)
	{
		draw_pane_box(target, box, ui_colors::count_readout_fill, ui_colors::count_readout_border);
		face.draw_text_centered(target, std::to_string(value), box.x, box.width,
		                        box.y + (box.height - face.get_line_height()) / 2, ui_colors::count_readout_text);
	}

} // namespace hb::client
