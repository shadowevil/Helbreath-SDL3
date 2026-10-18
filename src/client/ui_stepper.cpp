#include "ui_stepper.h"

#include "asset_ids.h"
#include "sprite.h"

namespace hb::client
{

	void kit_stepper::set_enabled(bool can_decrement, bool can_increment)
	{
		m_decrement.enabled = can_decrement;
		m_increment.enabled = can_increment;
		if (!can_decrement)
		{
			m_decrement.pointer.disarm();
		}
		if (!can_increment)
		{
			m_increment.pointer.disarm();
		}
	}

	bool kit_stepper::handle_stud(stud& target, const event& incoming, int direction, stepper_step& fired)
	{
		const bool inside = target.hit.width > 0 && target.hit.contains(incoming.x, incoming.y);
		if (m_hold_repeat && incoming.button == mouse_button::middle &&
		    incoming.type == event_type::mouse_button_down)
		{
			if (!inside)
			{
				return false;
			}
			if (target.enabled)
			{
				m_hold_direction = direction;
				m_hold_accum = 0.0;
				fired = stepper_step{direction, true};
			}
			return true;
		}
		bool activated = false;
		const bool consumed = target.pointer.handle(incoming, inside, target.enabled, activated);
		if (activated)
		{
			fired = stepper_step{direction, false};
		}
		return consumed;
	}

	bool kit_stepper::handle_event(const event& incoming, stepper_step& fired)
	{
		fired = stepper_step{};
		// the hold ends on the middle release wherever it lands
		if (incoming.type == event_type::mouse_button_up && incoming.button == mouse_button::middle && holding())
		{
			m_hold_direction = 0;
			return true;
		}
		// both studs hear every event (a release lets go of the other's stale press); either may consume
		const bool decrement = handle_stud(m_decrement, incoming, -1, fired);
		const bool increment = handle_stud(m_increment, incoming, 1, fired);
		return decrement || increment;
	}

	int kit_stepper::update(double step_seconds)
	{
		if (!holding())
		{
			return 0;
		}
		int steps = 0;
		m_hold_accum += step_seconds;
		while (m_hold_accum >= repeat_interval)
		{
			m_hold_accum -= repeat_interval;
			steps += m_hold_direction;
		}
		return steps;
	}

	void kit_stepper::cancel_press()
	{
		m_decrement.pointer.disarm();
		m_increment.pointer.disarm();
		m_hold_direction = 0;
	}

	void kit_stepper::clear_hover()
	{
		m_decrement.pointer.clear();
		m_increment.pointer.clear();
	}

	void kit_stepper::render_stud(renderer& target, sprite& kit, const stud& which, std::size_t normal_frame) const
	{
		std::size_t frame = normal_frame;
		if (which.enabled)
		{
			const bool held = holding() && ((&which == &m_decrement) == (m_hold_direction < 0));
			if (which.pointer.pressed() || held)
			{
				frame = normal_frame + pressed_frame_offset;
			}
			else if (which.pointer.hot())
			{
				frame = normal_frame + hover_frame_offset;
			}
		}
		kit.draw_scaled(target, frame, which.box);
	}

	void kit_stepper::render(renderer& target, sprite& kit) const
	{
		const bool arrows = m_glyphs == stepper_glyphs::arrows;
		render_stud(target, kit, m_decrement, arrows ? ui_widgets::step_arrow_left_n : ui_widgets::step_minus_n);
		render_stud(target, kit, m_increment, arrows ? ui_widgets::step_arrow_right_n : ui_widgets::step_plus_n);
	}

} // namespace hb::client
