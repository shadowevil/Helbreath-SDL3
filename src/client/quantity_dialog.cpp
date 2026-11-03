#include "quantity_dialog.h"

#include "ui_slots.h"
#include "sound_manager.h"
#include "lang.h"
#include "renderer.h"
#include "screen.h" // screen_context
#include "sprite.h"
#include "ui_colors.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace hb::client
{

	quantity_dialog::quantity_dialog(font& field_font)
		: notification_dialog(dialog_id::quantity, std::string(lang::get("world.quantity_title"))),
		  m_confirm_label(std::string(lang::get("world.drop_confirm_yes"))),
		  m_count(field_font)
	{
		set_size(placeholder_width, placeholder_height);
	}

	void quantity_dialog::configure(std::string prompt, int max, std::string confirm_label, int start)
	{
		m_prompt = std::move(prompt);
		m_confirm_label = std::move(confirm_label);
		m_max = std::max(1, max);
		m_range_text = lang::format("world.quantity_range", {std::to_string(m_max)});
		m_range_stamp.reset();
		m_count.set_range(1, m_max);
		m_count.enable_max(); // Max refills the whole stack after a step down
		// default to the whole stack (a single Drop click drops it all; step down to split), or to `start` (holds begin at 1)
		m_count.set_value(start > 0 ? std::min(start, m_max) : m_max);
	}

	void quantity_dialog::set_on_result(std::function<void(bool, int)> on_result)
	{
		m_on_result = std::move(on_result);
	}

	void quantity_dialog::on_open(screen_context& ctx)
	{
		// fit the panel to the content: the button row is the widest fixed element, and the rows stack tightly
		const int prompt_h = ctx.dialog_font_regular.get_line_height();
		const int hint_h = ctx.dialog_font_label.get_line_height();
		m_content_h = pad_y + prompt_h + gap_prompt_field + count_stepper::field_height + gap_field_hint + hint_h + gap_hint_buttons +
		              m_confirm.frame_size().height + pad_y;
		set_content_size(std::max(kit_button::pair_width(m_confirm, m_cancel), count_stepper::group_width_with_max(field_w)),
		                 m_content_h, ctx);
		m_count.focus(); // focus the field so typing lands immediately
	}

	void quantity_dialog::update(double step_seconds)
	{
		dialog::update(step_seconds);
		m_count.update(step_seconds); // caret blink
	}

	int quantity_dialog::page_content_height(int /*page*/) const
	{
		return m_content_h; // fitted in on_open; never scrolls
	}

	void quantity_dialog::layout_page(int /*page*/, const rect& area, int /*top_y*/, screen_context& ctx)
	{
		// rows stack top to bottom with the shared gaps (matching on_open's content-height sum)
		int y = area.y + pad_y;
		y += ctx.dialog_font_regular.get_line_height() + gap_prompt_field; // past the prompt line

		// the numeric field, centred, flanked by the -/+ steppers
		m_count.place_centred(area, y, field_w);
		y += count_stepper::field_height + gap_field_hint;
		y += ctx.dialog_font_label.get_line_height() + gap_hint_buttons; // past the range hint

		// the confirm / Cancel buttons, centred as a pair
		kit_button::place_centred_pair(m_confirm, m_cancel, area, y);
	}

	void quantity_dialog::render_contents(renderer& target, int /*page*/, const rect& area, screen_context& ctx)
	{
		font& body = ctx.dialog_font_regular;
		rich_text::draw_centred(target, m_body, m_prompt, {}, rich_text::all_syntax, body, prompt_line_gap, area.x,
		                        area.width, area.y + pad_y, ui_colors::panel_body);

		// the numeric field (its own fill + border + text + caret) and the -/+ steppers either side of it
		m_count.render(target, ctx.ui_widgets[ui_widgets::steppers]);
		m_count.render_max(target, ctx.ui_widgets[ui_widgets::buttons], ctx.dialog_button_faces());

		// the range hint, centred just under the field: "1 - <max>"
		if (!m_range_stamp.current(ctx.dialog_font_label))
		{
			m_range_width = ctx.dialog_font_label.measure_text(m_range_text);
			m_range_stamp.take(ctx.dialog_font_label);
		}
		ctx.dialog_font_label.draw_text(target, m_range_text, area.x + (area.width - m_range_width) / 2,
		                                m_count.field_bounds().y + count_stepper::field_height + gap_field_hint,
		                                ui_colors::panel_hint);

		// the confirm / Cancel buttons: confirm is the action asked for (bold)
		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		m_confirm.render(target, buttons, ctx.dialog_button_faces(), m_confirm_label);
		m_cancel.render(target, buttons, ctx.dialog_button_faces(), lang::get("world.drop_confirm_no"));
	}

	void quantity_dialog::finish(bool confirmed, int quantity)
	{
		if (m_on_result)
		{
			m_on_result(confirmed, quantity);
		}
		request_close();
	}

	bool quantity_dialog::handle_key_down(const event& incoming)
	{
		if (incoming.key == key_code::enter)
		{
			finish(true, m_count.value());
			return true;
		}
		if (incoming.key == key_code::escape)
		{
			finish(false, 0); // Escape is Cancel
			return true;
		}
		return m_count.handle_key(incoming); // backspace / arrows / etc.
	}

	bool quantity_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& ctx)
	{
		bool activated = false;
		if (m_confirm.handle_event(incoming, ctx.audio, activated))
		{
			if (activated)
			{
				finish(true, m_count.value());
			}
			return true;
		}
		if (m_cancel.handle_event(incoming, ctx.audio, activated))
		{
			if (activated)
			{
				finish(false, 0);
			}
			return true;
		}
		switch (incoming.type)
		{
		case event_type::key_down:
			return handle_key_down(incoming);
		case event_type::text_input:
			return m_count.handle_key(incoming); // typed digits (filtered to 0-9 by the field)
		default:
			return m_count.handle_event(incoming, input_modifiers{ctx.shift_down, ctx.ctrl_down, ctx.alt_down},
			                            ctx.audio); // the studs, Max and the field's pointer
		}
	}

#ifdef DEF_CLAUDE_TESTING
	void quantity_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		static_cast<void>(ctx);
		// the field carries the amount a stepper click changed; the steppers report inert at the range ends
		add_widget_value(out, "amount", widget_kind::text_field, m_prompt, m_count.field_bounds(),
		                 field_value(m_count.field().get_value(), m_count.field().is_masked()));
		add_widget(out, "minus", widget_kind::button, {}, m_count.decrement_bounds(), m_count.can_decrement());
		add_widget(out, "plus", widget_kind::button, {}, m_count.increment_bounds(), m_count.can_increment());
		add_widget(out, "max", widget_kind::button, lang::get("world.quantity_max"), m_count.max_bounds());
		add_widget(out, "confirm", widget_kind::button, m_confirm_label, m_confirm.bounds());
		add_widget(out, "cancel", widget_kind::button, lang::get("world.drop_confirm_no"), m_cancel.bounds());
	}
#endif

	void quantity_dialog::cancel_page_press()
	{
		m_confirm.cancel_press();
		m_cancel.cancel_press();
		m_count.cancel_press();
	}

} // namespace hb::client
