#include "path_choice_dialog.h"

#include "ui_slots.h" // ui_widgets frames (kit buttons)
#include "font.h"
#include "item_text.h" // grouped_number
#include "lang.h"
#include "screen.h" // screen_context
#include "sound_manager.h"
#include "sprite.h"
#include "ui_colors.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

namespace hb::client
{

	path_choice_dialog::path_choice_dialog(std::string heading, std::vector<path_choice_entry> paths,
	                                       std::size_t default_index, int wearer_sex,
	                                       std::function<bool(std::uint8_t)> on_confirm,
	                                       std::function<void()> on_timeout)
		: closable_dialog(dialog_id::path_choice, std::move(heading), dialog_tier::normal),
		  m_paths(std::move(paths)), m_on_confirm(std::move(on_confirm)), m_on_timeout(std::move(on_timeout)),
		  m_wearer_sex(wearer_sex),
		  m_focus(default_index < m_paths.size() ? default_index : 0),
		  m_path_buttons(m_paths.size(), kit_button{ui_widgets::button_width::l})
	{
		set_size(content_width, max_content_height);
		// the counts are fixed for the window's life: built once, never per frame
		for (path_choice_entry& entry : m_paths)
		{
			entry.counts.clear();
			for (const panel_item& item : entry.items)
			{
				entry.counts.push_back(item.quantity > 1
				                           ? lang::format("path.item_count", {item_text::grouped_number(item.quantity)})
				                           : std::string());
			}
		}
	}

	void path_choice_dialog::on_open(screen_context& ctx)
	{
		m_ctx = &ctx;
		fit(ctx);
		center_in_window(ctx);
	}

	void path_choice_dialog::update(double step_seconds)
	{
		closable_dialog::update(step_seconds);
		if (!m_waiting)
		{
			return;
		}
		m_wait_left -= step_seconds;
		if (m_wait_left <= 0.0)
		{
			m_waiting = false; // the buttons work again; the owner names the failure
			if (m_on_timeout)
			{
				m_on_timeout();
			}
		}
	}

	void path_choice_dialog::fit(screen_context& ctx)
	{
		if (on_list())
		{
			const int button_h = kit_button::frame_size(ui_widgets::button_width::l).height;
			const int count = static_cast<int>(m_paths.size());
			m_content_h = content_pad + count * button_h + std::max(0, count - 1) * path_button_gap + content_pad;
			m_footer_h = 0;
		}
		else
		{
			const path_choice_entry& entry = open_entry();
			int h = content_pad + ctx.dialog_font_bold.get_line_height() + name_gap;
			if (!entry.items.empty())
			{
				h += sections.heading_h + static_cast<int>(entry.items.size()) * row_h;
			}
			if (!entry.spells.empty())
			{
				const int line = ctx.dialog_font_regular.get_line_height() + spell_line_gap;
				h += sections.gap_above + sections.heading_h + static_cast<int>(entry.spells.size()) * line;
			}
			m_content_h = h + content_pad;
			m_footer_h = footer_band_height(m_confirm.frame_size().height);
		}
		m_view_dirty = false;
		set_content_size(content_width, std::min(m_content_h, max_content_height) + m_footer_h, ctx);
		center_in_window(ctx);
	}

	void path_choice_dialog::open_path(std::size_t index, screen_context& ctx)
	{
		if (index >= m_paths.size())
		{
			return;
		}
		m_focus = index;
		m_open_path = index; // the page's first layout hovers the card under the cursor (row_list keeps the pointer)
		for (kit_button& button : m_path_buttons)
		{
			button.unplace(); // the list's buttons take no press on the page
		}
		shift_page_scroll(0, -page_scroll_target(0)); // the page starts at its top
		fit(ctx);
	}

	void path_choice_dialog::back_to_list()
	{
		m_open_path = no_path;
		m_item_rows.clear();
		m_back.unplace();
		m_confirm.unplace();
		m_waiting = false; // leaving the page drops the wait; a late result still lands in the owner
		shift_page_scroll(0, -page_scroll_target(0));
		if (m_ctx != nullptr)
		{
			fit(*m_ctx); // the list's size now, not a frame late
		}
		else
		{
			m_view_dirty = true;
		}
	}

	void path_choice_dialog::dismiss()
	{
		if (!on_list())
		{
			back_to_list(); // works while waiting too: Escape is never stuck
			return;
		}
		request_close();
	}

	void path_choice_dialog::move_focus(int step)
	{
		if (m_paths.empty())
		{
			return;
		}
		const int count = static_cast<int>(m_paths.size());
		m_focus = static_cast<std::size_t>((static_cast<int>(m_focus) + step + count) % count);
	}

	int path_choice_dialog::page_content_height(int /*page*/) const
	{
		return m_content_h;
	}

	int path_choice_dialog::page_footer_height(int /*page*/) const
	{
		return m_footer_h;
	}

	void path_choice_dialog::layout_page(int /*page*/, const rect& area, int top_y, screen_context& ctx)
	{
		if (m_view_dirty)
		{
			fit(ctx);
		}
		if (on_list())
		{
			int y = top_y + content_pad;
			for (std::size_t i = 0; i < m_path_buttons.size(); ++i)
			{
				kit_button& button = m_path_buttons[i];
				const rect size = button.frame_size();
				button.place(area.x + (area.width - size.width) / 2, y);
				button.set_latched(i == m_focus); // the default (or keyboard) pick holds the kit's selected frame
				y += size.height + path_button_gap;
			}
			return;
		}
		const path_choice_entry& entry = open_entry();
		m_page_top = top_y;
		int y = top_y + content_pad + ctx.dialog_font_bold.get_line_height() + name_gap;
		if (!entry.items.empty())
		{
			y += sections.heading_h;
		}
		const int count = static_cast<int>(entry.items.size());
		if (m_item_rows.item_count() != count)
		{
			m_item_rows.set_item_height(row_h, row_gap);
			m_item_rows.set_items(count);
		}
		// the list's gap sits above each card, the page's air under it: start one gap early so the cards keep their y
		m_item_rows.layout(rect{area.x + content_pad, area.y, area.width - 2 * content_pad, area.height}, y - row_gap);
	}

	void path_choice_dialog::render_contents(renderer& target, int /*page*/, const rect& area, screen_context& ctx)
	{
		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		if (on_list())
		{
			for (std::size_t i = 0; i < m_paths.size(); ++i)
			{
				m_path_buttons[i].render(target, buttons, ctx.dialog_button_faces(), m_paths[i].name);
			}
			return;
		}
		const path_choice_entry& entry = open_entry();
		font& bold = ctx.dialog_font_bold;
		font& label = ctx.dialog_font_label;
		font& body = ctx.dialog_font_regular;
		// the same walk layout_page placed the rows with, from the scrolled top
		int y = m_page_top + content_pad;
		bold.draw_text_centered(target, entry.name, area.x, area.width, y, ui_colors::gold_label);
		y += bold.get_line_height() + name_gap;

		// the hovered card (row_list: a card scrolled out of the viewport is never hovered) drives the tooltip
		if (!entry.items.empty())
		{
			draw_section_header(target, label, lang::get("path.items"), area.x + content_pad, y,
			                    area.width - 2 * content_pad, sections, section_ink::plain);
			for (int item = 0; item < m_item_rows.item_count(); ++item)
			{
				if (!m_item_rows.item_visible(item))
				{
					continue;
				}
				const std::size_t i = static_cast<std::size_t>(item);
				const rect card = m_item_rows.item_rect(item);
				const std::string& count = entry.counts[i];
				const int count_w =
					count.empty() ? 0 : m_count_width.get(label, 0, count, [&] { return label.measure_text(count); });
				const int name_right = item_row::inner_right(card) - (count.empty() ? 0 : count_w + count_gap);
				m_item_row.draw(target, ctx, card, entry.items[i], m_wearer_sex, m_item_rows.hovered() == item,
				                name_right, m_item_rows.state_of(item));
				if (!count.empty())
				{
					label.draw_text_shadowed(target, count, item_row::inner_right(card) - count_w,
					                         item_row::text_top(card), ui_colors::gold_label, ui_colors::text_shadow);
				}
			}
			y += sections.heading_h + static_cast<int>(entry.items.size()) * row_h;
		}
		if (!entry.spells.empty())
		{
			y += sections.gap_above;
			draw_section_header(target, label, lang::get("path.spells"), area.x + content_pad, y,
			                    area.width - 2 * content_pad, sections, section_ink::plain);
			y += sections.heading_h;
			for (const std::string& spell : entry.spells)
			{
				body.draw_text(target, spell, area.x + content_pad, y, ui_colors::panel_body);
				y += body.get_line_height() + spell_line_gap;
			}
		}
	}

	void path_choice_dialog::render_page_footer(renderer& target, int /*page*/, const rect& footer, screen_context& ctx)
	{
		if (on_list())
		{
			return;
		}
		draw_footer_rule(target, footer);
		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		kit_button::place_centred_pair(m_back, m_confirm, footer, footer.y + footer_band_pad);
		m_back.set_enabled(!m_waiting);
		m_confirm.set_enabled(!m_waiting);
		const rect& back = m_back.bounds();
		const rect& confirm = m_confirm.bounds();
		m_footer_buttons = rect{back.x, back.y, confirm.x + confirm.width - back.x, back.height};
		m_back.render(target, buttons, ctx.dialog_button_faces(), lang::get("path.back"));
		m_confirm.render(target, buttons, ctx.dialog_button_faces(), lang::get("path.confirm"));
	}

	bool path_choice_dialog::handle_page_footer_event(const event& incoming, int /*page*/, const rect& footer,
	                                                  screen_context& ctx)
	{
		if (on_list())
		{
			return false;
		}
		kit_button::place_centred_pair(m_back, m_confirm, footer,
		                               footer.y + footer_band_pad);
		bool activated = false;
		if (m_back.handle_event(incoming, ctx.audio, activated))
		{
			if (activated && !m_waiting)
			{
				back_to_list();
			}
			return true;
		}
		if (m_confirm.handle_event(incoming, ctx.audio, activated))
		{
			if (activated && !m_waiting)
			{
				// one request per press; the result (or the timeout) re-enables or closes the window
				m_waiting = m_on_confirm && m_on_confirm(open_entry().archetype_id);
				m_wait_left = result_timeout_seconds;
			}
			return true;
		}
		return false;
	}

	bool path_choice_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& ctx)
	{
		// the pointer is tracked on the list too, so a page opened under a still cursor hovers its card at once
		m_item_rows.track_hover(incoming);
		if (!on_list())
		{
			if (incoming.type == event_type::key_down && incoming.key == key_code::backspace && !m_waiting)
			{
				back_to_list();
				return true;
			}
			return false;
		}
		for (std::size_t i = 0; i < m_path_buttons.size(); ++i)
		{
			bool activated = false;
			if (m_path_buttons[i].handle_event(incoming, ctx.audio, activated))
			{
				if (activated)
				{
					open_path(i, ctx);
				}
				return true;
			}
		}
		if (incoming.type != event_type::key_down)
		{
			return false;
		}
		if (incoming.key == key_code::up || incoming.key == key_code::down)
		{
			move_focus(incoming.key == key_code::up ? -1 : 1);
			return true;
		}
		if (incoming.key == key_code::enter)
		{
			ctx.audio.play_ui_click();
			open_path(m_focus, ctx);
			return true;
		}
		return false;
	}

	void path_choice_dialog::render_cursor_overlay(renderer& target, screen_context& ctx,
	                                               const tooltip_style::scope& tip)
	{
		const int hovered = m_item_rows.hovered();
		if (on_list() || hovered < 0 || hovered >= static_cast<int>(open_entry().items.size()))
		{
			return;
		}
		// the box keeps off the footer's Back / Confirm: the footer band in logical screen space (the window draws
		// scaled about its panel centre)
		const float scale = window_scale(ctx);
		const float pivot_x = static_cast<float>(m_panel.x) + static_cast<float>(m_panel.width) / 2.0f;
		const float pivot_y = static_cast<float>(m_panel.y) + static_cast<float>(m_panel.height) / 2.0f;
		const rect& local = m_footer_buttons;
		const rect footer{static_cast<int>(std::lround(pivot_x + (static_cast<float>(local.x) - pivot_x) * scale)),
		                  static_cast<int>(std::lround(pivot_y + (static_cast<float>(local.y) - pivot_y) * scale)),
		                  static_cast<int>(std::lround(static_cast<float>(local.width) * scale)),
		                  static_cast<int>(std::lround(static_cast<float>(local.height) * scale))};
		inventory_panel::render_item_tooltip(target, ctx, tip, open_entry().items[static_cast<std::size_t>(hovered)],
		                                     false, &footer);
	}

	void path_choice_dialog::clear_hover()
	{
		m_item_rows.clear_hover();
		for (kit_button& button : m_path_buttons)
		{
			button.clear_hover();
		}
		m_back.clear_hover();
		m_confirm.clear_hover();
	}

	void path_choice_dialog::cancel_page_press()
	{
		for (kit_button& button : m_path_buttons)
		{
			button.cancel_press();
		}
		m_back.cancel_press();
		m_confirm.cancel_press();
	}

#ifdef DEF_CLAUDE_TESTING
	void path_choice_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		if (on_list())
		{
			for (std::size_t i = 0; i < m_paths.size(); ++i)
			{
				add_widget(out, "path." + m_paths[i].internal_name, widget_kind::button, m_paths[i].name,
				           m_path_buttons[i].bounds());
			}
			return;
		}
		const path_choice_entry& entry = open_entry();
		for (std::size_t i = 0; i < entry.items.size() && i < static_cast<std::size_t>(m_item_rows.item_count()); ++i)
		{
			add_widget(out, "item." + entry.items[i].name, widget_kind::button, entry.items[i].name,
			           m_item_rows.item_rect(static_cast<int>(i)));
		}
		const rect footer = agent_footer_rect(ctx);
		kit_button::place_centred_pair(m_back, m_confirm, footer,
		                               footer.y + footer_band_pad);
		add_widget(out, "back", widget_kind::button, lang::get("path.back"), m_back.bounds(), !m_waiting);
		add_widget(out, "confirm", widget_kind::button, lang::get("path.confirm"), m_confirm.bounds(), !m_waiting);
	}
#endif

} // namespace hb::client
