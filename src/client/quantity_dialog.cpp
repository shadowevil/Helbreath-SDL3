#include "quantity_dialog.h"

#include "asset_ids.h"
#include "sound_manager.h"
#include "content_box.h" // draw_kit_button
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
		  m_field(rect{}, field_font, false, field_max_digits)
	{
		m_field.set_digits_only(true);
		m_boxes.add(m_field);
		set_size(placeholder_width, placeholder_height);
		center_in(dialog_classic_view_width, dialog_view_height); // re-centred to the live window in on_open
	}

	void quantity_dialog::configure(std::string prompt, int max, std::string confirm_label)
	{
		m_prompt = std::move(prompt);
		m_confirm_label = std::move(confirm_label);
		m_max = std::max(1, max);
		set_value(m_max); // default to the whole stack (a single Drop click drops it all; step down to split)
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
		m_content_h = pad_y + prompt_h + gap_prompt_field + field_h + gap_field_hint + hint_h + gap_hint_buttons +
		              btn_h + pad_y;
		set_content_size(btn_w * 2 + btn_gap, m_content_h, ctx);
		center_in(ctx.target.ui_width(), dialog_view_height);
		m_boxes.activate(0); // focus the field so typing lands immediately
	}

	void quantity_dialog::update(double step_seconds)
	{
		dialog::update(step_seconds);
		m_boxes.update(step_seconds); // caret blink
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
		const int field_x = area.x + (area.width - field_w) / 2;
		m_field_rect = rect{field_x, y, field_w, field_h};
		m_field.set_bounds(m_field_rect);
		const int stepper_y = y + (field_h - stepper_size) / 2;
		m_minus_rect = rect{field_x - stepper_gap - stepper_size, stepper_y, stepper_size, stepper_size};
		m_plus_rect = rect{field_x + field_w + stepper_gap, stepper_y, stepper_size, stepper_size};
		y += field_h + gap_field_hint;
		y += ctx.dialog_font_label.get_line_height() + gap_hint_buttons; // past the range hint

		// the confirm / Cancel buttons, centred as a pair
		const int bx = area.x + (area.width - (btn_w * 2 + btn_gap)) / 2;
		m_confirm_rect = rect{bx, y, btn_w, btn_h};
		m_cancel_rect = rect{bx + btn_w + btn_gap, y, btn_w, btn_h};
	}

	void quantity_dialog::render_contents(renderer& target, int /*page*/, const rect& area, screen_context& ctx)
	{
		font& body = ctx.dialog_font_regular;
		int y = area.y + pad_y;
		for (const std::string& line : body.wrap_text(m_prompt, area.width))
		{
			body.draw_text_centered(target, line, area.x, area.width, y, ui_colors::panel_body);
			y += body.get_line_height() + prompt_line_gap;
		}

		// the -/+ steppers (ui_kit frames, hover-lit) either side of the numeric field
		sprite& steppers = ctx.ui_widgets[ui_widgets::steppers];
		steppers.draw_scaled(target, m_minus_hover ? ui_widgets::step_minus_h : ui_widgets::step_minus_n,
		                     m_minus_rect);
		steppers.draw_scaled(target, m_plus_hover ? ui_widgets::step_plus_h : ui_widgets::step_plus_n, m_plus_rect);
		m_boxes.render(target); // the numeric field (its own fill + border + text + caret)

		// the range hint, centred just under the field: "1 - <max>"
		const std::string range = "1 - " + std::to_string(m_max);
		ctx.dialog_font_label.draw_text_centered(target, range, area.x, area.width,
		                                         m_field_rect.y + field_h + gap_field_hint, ui_colors::panel_hint);

		// the confirm / Cancel buttons: confirm is the action asked for (bold)
		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		draw_kit_button(target, buttons, ctx.dialog_button_faces(), m_confirm_rect, m_confirm_label,
		                ui_widgets::kit_btn_l_normal, m_confirm_hover, false, kit_button_role::primary);
		draw_kit_button(target, buttons, ctx.dialog_button_faces(), m_cancel_rect, lang::get("world.drop_confirm_no"),
		                ui_widgets::kit_btn_l_normal, m_cancel_hover, false, kit_button_role::secondary);
	}

	int quantity_dialog::current_value() const
	{
		// parse the digits, clamping as we go so an over-long entry can never overflow; empty -> 1
		int value = 0;
		for (const char character : m_field.get_value())
		{
			if (character < '0' || character > '9')
			{
				continue;
			}
			value = value * decimal_radix + (character - '0');
			if (value >= m_max)
			{
				return m_max;
			}
		}
		return value < 1 ? 1 : value;
	}

	void quantity_dialog::set_value(int value)
	{
		value = std::clamp(value, 1, std::max(1, m_max));
		m_field.set_value(std::to_string(value));
	}

	void quantity_dialog::finish(bool confirmed, int quantity)
	{
		if (m_on_result)
		{
			m_on_result(confirmed, quantity);
		}
		request_close();
	}

	bool quantity_dialog::handle_mouse_down(const event& incoming, screen_context& ctx)
	{
		if (incoming.button != mouse_button::left)
		{
			return false;
		}
		if (m_minus_rect.contains(incoming.x, incoming.y))
		{
			set_value(current_value() - 1);
			return true;
		}
		if (m_plus_rect.contains(incoming.x, incoming.y))
		{
			set_value(current_value() + 1);
			return true;
		}
		if (m_confirm_rect.contains(incoming.x, incoming.y))
		{
			ctx.audio.play_ui_click();
			finish(true, current_value());
			return true;
		}
		if (m_cancel_rect.contains(incoming.x, incoming.y))
		{
			ctx.audio.play_ui_click();
			finish(false, 0);
			return true;
		}
		return m_boxes.handle_event(incoming); // otherwise a click in the field focuses it / places the caret
	}

	bool quantity_dialog::handle_key_down(const event& incoming)
	{
		if (incoming.key == key_code::enter)
		{
			finish(true, current_value());
			return true;
		}
		if (incoming.key == key_code::escape)
		{
			finish(false, 0); // Escape is Cancel
			return true;
		}
		return m_boxes.handle_event(incoming); // backspace / arrows / etc.
	}

	bool quantity_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& ctx)
	{
		switch (incoming.type)
		{
		case event_type::mouse_move:
			m_confirm_hover = m_confirm_rect.contains(incoming.x, incoming.y);
			m_cancel_hover = m_cancel_rect.contains(incoming.x, incoming.y);
			m_minus_hover = m_minus_rect.contains(incoming.x, incoming.y);
			m_plus_hover = m_plus_rect.contains(incoming.x, incoming.y);
			m_boxes.handle_event(incoming); // let the field extend a drag-selection
			return false;
		case event_type::mouse_button_down:
			return handle_mouse_down(incoming, ctx);
		case event_type::mouse_button_up:
			return m_boxes.handle_event(incoming);
		case event_type::key_down:
			return handle_key_down(incoming);
		case event_type::text_input:
			return m_boxes.handle_event(incoming); // typed digits (filtered to 0-9 by the field)
		default:
			return false;
		}
	}

#ifdef DEF_CLAUDE_TESTING
	void quantity_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		static_cast<void>(ctx);
		// the field carries the amount a stepper click changed; the steppers report inert at the range ends
		const int value = current_value();
		add_widget_value(out, "amount", widget_kind::text_field, m_prompt, m_field_rect,
		                 field_value(m_field.get_value(), m_field.is_masked()));
		add_widget(out, "minus", widget_kind::button, {}, m_minus_rect, value > 1);
		add_widget(out, "plus", widget_kind::button, {}, m_plus_rect, value < m_max);
		add_widget(out, "confirm", widget_kind::button, m_confirm_label, m_confirm_rect);
		add_widget(out, "cancel", widget_kind::button, lang::get("world.drop_confirm_no"), m_cancel_rect);
	}
#endif

} // namespace hb::client
