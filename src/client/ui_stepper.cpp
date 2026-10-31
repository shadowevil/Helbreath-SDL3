#include "ui_stepper.h"

#include "ui_slots.h"
#include "lang.h"
#include "sound_manager.h"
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

	void kit_stepper::place_max()
	{
		if (!m_max_on || m_increment.box.width <= 0) // off, or a stepper placed empty (no studs to follow)
		{
			m_max.unplace();
			return;
		}
		const rect& stud = m_increment.box;
		const rect size = m_max.frame_size();
		m_max.place(stud.x + stud.width + max_gap, stud.y + (stud.height - size.height) / 2);
	}

	bool kit_stepper::handle_max(const event& incoming, sound_manager& audio, bool& activated)
	{
		activated = false;
		return m_max_on && m_max.handle_event(incoming, audio, activated);
	}

	void kit_stepper::render_max(renderer& target, sprite& buttons, const kit_button_faces& faces) const
	{
		if (m_max_on)
		{
			m_max.render(target, buttons, faces, lang::get("world.quantity_max"));
		}
	}

	bool kit_stepper::handle_stud(stud& target, const event& incoming, int direction, stepper_step& fired,
	                              int click_amount)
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
				fired = stepper_step{direction, true, step_plain};
			}
			return true;
		}
		bool activated = false;
		const bool consumed = target.pointer.handle(incoming, inside, target.enabled, activated);
		if (activated)
		{
			fired = stepper_step{direction, false, click_amount};
		}
		return consumed;
	}

	bool kit_stepper::handle_event(const event& incoming, stepper_step& fired, const input_modifiers& held)
	{
		const int amount = click_amount(held);
		fired = stepper_step{};
		// the hold ends on the middle release wherever it lands
		if (incoming.type == event_type::mouse_button_up && incoming.button == mouse_button::middle && holding())
		{
			m_hold_direction = 0;
			return true;
		}
		// both studs hear every event (a release lets go of the other's stale press); either may consume
		const bool decrement = handle_stud(m_decrement, incoming, -1, fired, amount);
		const bool increment = handle_stud(m_increment, incoming, 1, fired, amount);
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
		m_max.cancel_press();
		m_hold_direction = 0;
	}

	void kit_stepper::clear_hover()
	{
		m_decrement.pointer.clear();
		m_increment.pointer.clear();
		m_max.clear_hover();
	}

	void kit_stepper::render_stud(renderer& target, sprite& steppers, const stud& which,
	                              ui_widgets::stepper_kind kind) const
	{
		if (which.box.width <= 0)
		{
			return; // placed empty: a stud its owner hides (the tab strip's arrow at the end of its row)
		}
		ui_widgets::widget_state state = ui_widgets::widget_state::normal;
		if (which.enabled)
		{
			const bool held = holding() && ((&which == &m_decrement) == (m_hold_direction < 0));
			if (which.pointer.pressed() || held)
			{
				state = ui_widgets::widget_state::pressed;
			}
			else if (which.pointer.hot())
			{
				state = ui_widgets::widget_state::hover;
			}
		}
		steppers.draw_scaled(target, ui_widgets::stepper_frame(kind, state), which.box);
	}

	void kit_stepper::render(renderer& target, sprite& steppers) const
	{
		const bool arrows = m_glyphs == stepper_glyphs::arrows;
		render_stud(target, steppers, m_decrement,
		            arrows ? ui_widgets::stepper_kind::arrow_left : ui_widgets::stepper_kind::minus);
		render_stud(target, steppers, m_increment,
		            arrows ? ui_widgets::stepper_kind::arrow_right : ui_widgets::stepper_kind::plus);
	}

} // namespace hb::client
