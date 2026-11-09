#include "overlay.h"

#include "ui_slots.h"
#include "content_box.h"
#include "lang.h"
#include "screen.h" // screen_context, waiting_popup_cancel_delay_seconds
#include "sound_manager.h"
#include "sprite.h"
#include "ui_colors.h"

#include <cstddef>
#include <utility>

namespace hb::client
{
	overlay::overlay(screen_context& context)
		: m_context(context)
	{
		const rect frame = m_button.frame_size();
		m_button_width = frame.width;
		m_button_height = frame.height;
		sprite& box = m_context.ui_widgets[ui_widgets::content_box];
		m_border_height = box.get_frame(ui_widgets::content_border_frame(ui_widgets::border_weight::thick,
		                                                                 ui_widgets::eight_slice::bl))
		                      .logical_height();
		m_header_rise = content_box_header_rise(box, label_header_style);
	}

	rect overlay::panel_area() const
	{
		const int view_width = m_context.target.ui_width();
		const int view_height = m_context.target.ui_height();
		const int box_height = m_header_rise + panel_height;
		return rect{(view_width - panel_width) / 2, (view_height - box_height) / 2 + m_header_rise, panel_width,
		            panel_height};
	}

	rect overlay::button_rect() const
	{
		const rect area = panel_area();
		return rect{area.x + (area.width - m_button_width) / 2,
		            area.y + area.height - m_border_height - content_gap - m_button_height, m_button_width,
		            m_button_height};
	}

	void overlay::place_button()
	{
		if (!button_visible())
		{
			m_button.unplace();
			return;
		}
		const rect button = button_rect();
		m_button.place(button.x, button.y);
	}

	void overlay::place_choice_pair()
	{
		const rect area = panel_area();
		const int row_y = area.y + area.height - m_border_height - content_gap - m_choice_primary.frame_size().height;
		kit_button::place_centred_pair(m_choice_primary, m_choice_secondary, area, row_y);
	}

	void overlay::show(state new_state, std::string_view title, std::string_view text, std::function<void()> action,
	                   std::span<const std::string> arguments)
	{
		// a wait that only changes its stage (Connecting -> Waiting for response) is the same wait: its Cancel
		// delay keeps counting from the start
		if (new_state != state::busy || m_state != state::busy)
		{
			m_elapsed = 0.0;
		}
		m_state = new_state;
		m_title = title;
		// the panel never resizes while shown, so the wrap happens once here, not per frame
		m_body = rich_text::layout(rich_text::parse(text, arguments, rich_text::all_syntax), body_faces(),
		                           panel_width - text_side_margin * 2);
		m_action = std::move(action);
	}

	rich_text::faces overlay::body_faces() const
	{
		return rich_text::faces{m_context.font_general, nullptr, nullptr, nullptr, 1.0f, line_gap};
	}

	void overlay::show_busy(std::string_view title, std::string_view text, std::function<void()> on_cancel)
	{
		show(state::busy, title, text, std::move(on_cancel));
	}

	void overlay::show_message(std::string_view title, std::string_view text,
	                           std::function<void()> on_dismiss)
	{
		show(state::message, title, text, std::move(on_dismiss));
	}

	void overlay::show_choice(std::string_view title, std::string_view text, std::span<const std::string> arguments,
	                          std::string_view primary_label, std::string_view secondary_label,
	                          std::function<void()> on_primary, std::function<void()> on_secondary)
	{
		show(state::choice, title, text, std::move(on_primary), arguments);
		m_secondary_action = std::move(on_secondary);
		m_primary_label = primary_label;
		m_secondary_label = secondary_label;
		place_choice_pair();
	}

	void overlay::answer(bool primary)
	{
		// hide() before the callback: the callback may show a new overlay or switch screens
		const std::function<void()> action = primary ? std::move(m_action) : std::move(m_secondary_action);
		hide();
		if (action)
		{
			action();
		}
	}

	void overlay::hide()
	{
		m_state = state::hidden;
		m_title.clear();
		m_body = rich_text::block{};
		m_action = {};
		m_secondary_action = {};
		m_primary_label.clear();
		m_secondary_label.clear();
		m_button.unplace();
		m_choice_primary.unplace();
		m_choice_secondary.unplace();
	}

	bool overlay::button_visible() const
	{
		if (m_state == state::message)
		{
			return true;
		}
		return m_state == state::busy && m_action && m_elapsed >= waiting_popup_cancel_delay_seconds;
	}

	void overlay::activate()
	{
		// hide() before the callback: the callback may show a new overlay or switch screens
		const std::function<void()> action = std::move(m_action);
		hide();
		if (action)
		{
			action();
		}
	}

	bool overlay::handle_event(const event& incoming)
	{
		if (m_state == state::hidden)
		{
			return false;
		}
		if (m_state == state::choice)
		{
			place_choice_pair();
			bool primary_activated = false;
			bool secondary_activated = false;
			if (m_choice_primary.handle_event(incoming, m_context.audio, primary_activated))
			{
				if (primary_activated)
				{
					answer(true);
				}
			}
			else if (m_choice_secondary.handle_event(incoming, m_context.audio, secondary_activated))
			{
				if (secondary_activated)
				{
					answer(false);
				}
			}
			else if (incoming.type == event_type::key_down && incoming.key == key_code::escape)
			{
				answer(false);
			}
			return true; // modal: only a button (or Escape = Cancel) answers
		}
		const bool shown = button_visible();
		place_button();
		bool activated = false;
		if (shown && m_button.handle_event(incoming, m_context.audio, activated))
		{
			if (activated)
			{
				activate();
			}
			return true;
		}
		const bool left_down = incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left;
		const bool escape = incoming.type == event_type::key_down && incoming.key == key_code::escape;
		if (m_state == state::message)
		{
			// a message is one action, so its OK, a click anywhere else, Enter and Escape all dismiss it (the bridge
			// flows dismiss with a click on a point no widget covers)
			const bool enter = incoming.type == event_type::key_down && incoming.key == key_code::enter;
			if (left_down || enter || escape)
			{
				activate();
			}
			return true;
		}
		// a wait: only its Cancel gives it up, by click or Escape, and only once the shared delay has shown it
		if (escape && shown)
		{
			activate();
		}
		return true; // modal: active overlay consumes everything
	}

	void overlay::update(double step_seconds)
	{
		if (m_state != state::hidden)
		{
			m_elapsed += step_seconds;
		}
	}

	void overlay::render(renderer& target)
	{
		if (m_state == state::hidden)
		{
			return;
		}

		// the WHOLE window, side strips included, so the cover-fit backdrop is fully veiled
		target.fill_output(ui_colors::modal_veil);

		// the content-box panel (thick frame + header 2 label, no bottom ornament), centered
		sprite& box = m_context.ui_widgets[ui_widgets::content_box];
		font& title_font = m_context.font_title;
		font& body_font = m_context.font_general;
		const rect area = panel_area();
		// the plate stretches to the title it is about to carry (content_box.h), so a long one is never clipped
		const title_plate plate = content_box_title_plate(box, title_font, m_title, area.width);
		draw_content_box(target, box, area,
		                 content_box_style{.thick_frame = true, .header = label_header_style, .show_label = true,
		                                   .label_min_width = plate.plate_w, .label_extra_height = plate.extra_h,
		                                   .bottom_ornament = false});

		// the title on the header's label plate
		if (!m_title.empty())
		{
			draw_content_box_title(target, box, area, title_font, plate);
		}

		// nothing escapes the panel even if a message is absurdly long
		target.push_clip(area);

		// body: the pre-wrapped lines, each centered, the block centered between the title and the button row; the
		// row is reserved even before a wait's Cancel shows, so the text never jumps when it appears
		const int content_top = area.y + body_top_offset;
		const rect button = button_rect();
		const int content_bottom = button.y - button_body_gap;
		const int block_height = m_body.rows.empty() ? 0 : m_body.height - line_gap;
		const int block_top = content_top + (content_bottom - content_top - block_height) / 2;
		rich_text::draw(target, m_body, body_faces(), area.x, area.width, static_cast<float>(block_top),
		                rich_text::align::centre, ui_colors::panel_body, ui_colors::text_shadow, 1.0);
		if (m_state == state::busy && !m_body.rows.empty())
		{
			// animated dots ride the last row; centering measures without them (no wobble)
			const rich_text::row& last = m_body.rows.back();
			const int dots = 1 + static_cast<int>(m_elapsed / dot_interval_seconds) % dot_count;
			body_font.draw_text_shadowed(target, std::string(static_cast<std::size_t>(dots), busy_dot),
			                             area.x + (area.width - last.width) / 2 + last.width,
			                             block_top + m_body.line_height * static_cast<int>(m_body.rows.size() - 1),
			                             ui_colors::panel_body, ui_colors::text_shadow);
		}

		if (m_state == state::choice)
		{
			place_choice_pair();
			sprite& buttons = m_context.ui_widgets[ui_widgets::buttons];
			m_choice_primary.render(target, buttons, m_context.general_button_faces(), m_primary_label);
			m_choice_secondary.render(target, buttons, m_context.general_button_faces(), m_secondary_label);
		}
		else if (button_visible())
		{
			// a message's OK is the action it asks for (bold); a wait's Cancel is the way back (regular)
			const bool message = m_state == state::message;
			place_button();
			m_button.set_role(message ? kit_button_role::primary : kit_button_role::secondary);
			m_button.render(target, m_context.ui_widgets[ui_widgets::buttons], m_context.general_button_faces(),
			                lang::get(message ? "overlay.ok" : "overlay.cancel"));
		}

		target.pop_clip();
	}

#ifdef DEF_CLAUDE_TESTING
	void overlay::agent_widgets(std::vector<agent_widget>& out) const
	{
		std::vector<agent_widget> mine;
		if (m_state == state::choice)
		{
			add_widget(mine, "overlay.primary", widget_kind::button, m_primary_label, m_choice_primary.bounds());
			add_widget(mine, "overlay.secondary", widget_kind::button, m_secondary_label, m_choice_secondary.bounds());
		}
		else if (!button_visible())
		{
			return;
		}
		else if (m_state == state::message)
		{
			add_widget(mine, "overlay.ok", widget_kind::button, lang::get("overlay.ok"), button_rect());
		}
		else
		{
			add_widget(mine, "overlay.cancel", widget_kind::button, lang::get("overlay.cancel"), button_rect());
		}
		set_widget_owner(mine, 0, "overlay");
		// the report is front to back and the modal overlay is in front of the whole page, so it goes first
		out.insert(out.begin(), mine.begin(), mine.end());
	}
#endif

} // namespace hb::client
