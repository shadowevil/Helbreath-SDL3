#include "shop_confirm_dialog.h"

#include "ui_slots.h"  // ui_widgets frames (checkbox, buttons)
#include "sound_manager.h"
#include "content_box.h" // kit_button
#include "lang.h"
#include "screen.h" // screen_context
#include "item_text.h"   // display_name
#include "ui_gold_price.h" // gold_price
#include "ui_item_row.h" // draw_item_row_icon
#include "sprite.h"
#include "ui_colors.h"
#include "ui_layout.h" // draw_item_slot (the price well)

#include <string>
#include <utility>
#include <vector>

namespace hb::client
{

	shop_confirm_dialog::shop_confirm_dialog(shop_confirm_spec spec, std::function<void(bool, bool)> on_result)
		: notification_dialog(dialog_id::shop_confirm, spec.title), m_spec(std::move(spec)),
		  m_on_result(std::move(on_result))
	{
		set_size(content_w, m_content_h); // a placeholder; on_open fits the panel to its content
	}

	bool shop_confirm_dialog::has_item_box() const
	{
		return m_spec.subject_name.empty(); // an item-less subject (a spell) has no art to box
	}

	void shop_confirm_dialog::on_open(screen_context& ctx)
	{
		const int prompt_h = ctx.dialog_font_regular.get_line_height();
		const int label_h = ctx.dialog_font_label.get_line_height();
		int h = pad + prompt_h + gap;      // top pad + prompt
		if (has_item_box())
		{
			h += item_box + gap;           // item box
		}
		h += label_h + gap;                // item name
		h += (label_h + 2 * price_pad) + gap; // the price box
		if (m_spec.show_skip)
		{
			h += checkbox_h + gap;
		}
		h += m_yes.frame_size().height + pad; // the button row + bottom pad
		m_content_h = h;
		set_content_size(content_w, m_content_h, ctx);
	}

	int shop_confirm_dialog::page_content_height(int /*page*/) const
	{
		return m_content_h; // fitted in on_open; never scrolls
	}

	void shop_confirm_dialog::layout_page(int /*page*/, const rect& area, int /*top_y*/, screen_context& ctx)
	{
		const int prompt_h = ctx.dialog_font_regular.get_line_height();
		const int label_h = ctx.dialog_font_label.get_line_height();
		int y = area.y + pad + prompt_h + gap; // below the prompt
		if (has_item_box())
		{
			m_item_box = rect{area.x + (area.width - item_box) / 2, y, item_box, item_box};
			y += item_box + gap;                     // below the item box (name draws here)
		}
		else
		{
			m_item_box = rect{area.x, y, 0, 0};      // no art: the name draws straight below the prompt
		}
		y += label_h + gap;                          // below the name (price box draws here)
		y += (label_h + 2 * price_pad) + gap;        // below the price box
		if (m_spec.show_skip)
		{
			m_skip.set_bounds(rect{area.x + pad, y, area.width - 2 * pad, checkbox_h});
			y += checkbox_h + gap;
		}
		kit_button::place_centred_pair(m_yes, m_no, area, y);
	}

	void shop_confirm_dialog::render_contents(renderer& target, int /*page*/, const rect& area, screen_context& ctx)
	{
		font& body = ctx.dialog_font_regular;
		font& label = ctx.dialog_font_label;

		// the prompt is a lang.json template (rich text, laid out once); the names below are server content, plain
		rich_text::draw_centred(target, m_prompt_text, m_spec.prompt, {}, rich_text::all_syntax, body, 0, area.x,
		                        area.width, area.y + pad, ui_colors::panel_body);

		const bool boxed = has_item_box();
		if (boxed)
		{
			draw_item_row_icon(target, ctx, m_item_box, m_spec.item, m_spec.wearer_sex);
		}

		const int name_y = boxed ? m_item_box.y + m_item_box.height + gap : m_item_box.y;
		if (!boxed)
		{
			label.draw_text_centered(target, m_spec.subject_name, area.x, area.width, name_y,
			                         ui_colors::shop_confirm_name);
		}
		else if (!m_spec.item.name.empty())
		{
			label.draw_text_centered(target,
			                         item_text::instance_name(ctx.content, m_spec.item.name, m_spec.item.affix_id),
			                         area.x, area.width, name_y,
			                         item_text::copy_name_ink(ctx.content, m_spec.item.item_id, m_spec.item.color_id,
			                                                  m_spec.item.affix_id, ui_colors::shop_confirm_name));
		}

		// the price wrapped in a box (the gold coin + the amount), centred below the name
		const int price_y = name_y + label.get_line_height() + gap;
		const int box_w = gold_price::width(ctx, m_spec.price) + 2 * price_pad;
		const int box_h = label.get_line_height() + 2 * price_pad;
		const rect price_box{area.x + (area.width - box_w) / 2, price_y, box_w, box_h};
		draw_item_slot(target, price_box, item_slot_state::filled); // the price sits in the kit well
		gold_price::draw(target, ctx, price_box.x + price_pad, price_box.y + price_pad, m_spec.price);

		if (m_spec.show_skip)
		{
			m_skip.render(target, checkbox_font(ctx.fonts, window_scale(ctx)), label, lang::get("shop.skip_dialog"));
		}

		// Yes is the action asked for (bold); No backs out
		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		m_yes.render(target, buttons, ctx.dialog_button_faces(), lang::get("shop.confirm_yes"));
		m_no.render(target, buttons, ctx.dialog_button_faces(), lang::get("shop.confirm_no"));
	}

	bool shop_confirm_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& ctx)
	{
		bool activated = false;
		if (m_yes.handle_event(incoming, ctx.audio, activated))
		{
			if (activated)
			{
				answer(true);
			}
			return true;
		}
		if (m_no.handle_event(incoming, ctx.audio, activated))
		{
			if (activated)
			{
				answer(false);
			}
			return true;
		}
		bool changed = false;
		if (m_spec.show_skip && m_skip.handle_event(incoming, changed))
		{
			return true;
		}
		if (incoming.type == event_type::key_down && incoming.key == key_code::escape)
		{
			ctx.audio.play_ui_click();
			answer(false); // Escape is No
			return true;
		}
		return false;
	}

	void shop_confirm_dialog::answer(bool confirmed)
	{
		if (m_on_result)
		{
			m_on_result(confirmed, confirmed && m_skip.value()); // skip applies only to a confirmed sell, not a cancel
		}
		request_close();
	}

#ifdef DEF_CLAUDE_TESTING
	void shop_confirm_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		static_cast<void>(ctx);
		add_widget(out, "yes", widget_kind::button, lang::get("shop.confirm_yes"), m_yes.bounds());
		add_widget(out, "no", widget_kind::button, lang::get("shop.confirm_no"), m_no.bounds());
		if (m_spec.show_skip) // the buy-back path reuses this modal WITHOUT the checkbox
		{
			add_widget_value(out, "skip", widget_kind::checkbox, lang::get("shop.skip_dialog"), m_skip.bounds(),
			                 std::string(checkbox_value(m_skip.value())));
		}
	}
#endif

	void shop_confirm_dialog::cancel_page_press()
	{
		m_yes.cancel_press();
		m_no.cancel_press();
		m_skip.cancel_press();
	}

} // namespace hb::client
