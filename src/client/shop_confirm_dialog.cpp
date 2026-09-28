#include "shop_confirm_dialog.h"

#include "asset_ids.h"  // ui_widgets frames (checkbox, buttons)
#include "sound_manager.h"
#include "content_box.h" // draw_kit_button
#include "lang.h"
#include "panel.h" // draw_outline (the price-box border)
#include "screen.h" // screen_context
#include "shop_dialog.h" // draw_shop_item_icon / draw_gold_price / gold_price_width / shop_item_box
#include "sprite.h"
#include "ui_colors.h"

#include <string>
#include <utility>
#include <vector>

namespace hb::client
{
	namespace
	{

		constexpr int pad = 6;
		constexpr int gap = 6;
		constexpr int price_pad = 4;
		constexpr int checkbox_h = 18;
		constexpr int btn_w = 74; // kit_btn_l baked width
		constexpr int btn_h = 17;
		constexpr int btn_gap = 12;
		constexpr int content_w = 210;

		constexpr color price_box_fill{24, 22, 20, 235};
		constexpr color price_box_border{116, 106, 88, 255};
		constexpr color name_color{224, 214, 190, 255};

	} // namespace

	shop_confirm_dialog::shop_confirm_dialog(shop_confirm_spec spec, std::function<void(bool, bool)> on_result)
		: notification_dialog(dialog_id::shop_confirm, spec.title), m_spec(std::move(spec)),
		  m_on_result(std::move(on_result))
	{
		set_size(content_w, m_content_h); // a placeholder; on_open fits the panel to its content
		center_in(640, 480);              // re-centred to the live window in on_open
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
			h += shop_item_box + gap;      // item box
		}
		h += label_h + gap;                // item name
		h += (label_h + 2 * price_pad) + gap; // the price box
		if (m_spec.show_skip)
		{
			h += checkbox_h + gap;
		}
		h += btn_h + pad; // the button row + bottom pad
		m_content_h = h;
		set_content_size(content_w, m_content_h, ctx);
		center_in(ctx.target.ui_width(), 480);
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
			m_item_box = rect{area.x + (area.width - shop_item_box) / 2, y, shop_item_box, shop_item_box};
			y += shop_item_box + gap;                // below the item box (name draws here)
		}
		else
		{
			m_item_box = rect{area.x, y, 0, 0};      // no art: the name draws straight below the prompt
		}
		y += label_h + gap;                          // below the name (price box draws here)
		y += (label_h + 2 * price_pad) + gap;        // below the price box
		if (m_spec.show_skip)
		{
			m_checkbox_rect = rect{area.x + pad, y, area.width - 2 * pad, checkbox_h};
			y += checkbox_h + gap;
		}
		const int bx = area.x + (area.width - (btn_w * 2 + btn_gap)) / 2;
		m_yes_rect = rect{bx, y, btn_w, btn_h};
		m_no_rect = rect{bx + btn_w + btn_gap, y, btn_w, btn_h};
	}

	void shop_confirm_dialog::render_contents(renderer& target, int /*page*/, const rect& area, screen_context& ctx)
	{
		font& body = ctx.dialog_font_regular;
		font& label = ctx.dialog_font_label;

		body.draw_text_centered(target, m_spec.prompt, area.x, area.width, area.y + pad, ui_colors::panel_body);

		const bool boxed = has_item_box();
		if (boxed)
		{
			draw_shop_item_icon(target, ctx, m_item_box, m_spec.item, m_spec.wearer_sex);
		}

		const int name_y = boxed ? m_item_box.y + m_item_box.height + gap : m_item_box.y;
		if (!boxed)
		{
			label.draw_text_centered(target, m_spec.subject_name, area.x, area.width, name_y, name_color);
		}
		else if (!m_spec.item.name.empty())
		{
			label.draw_text_centered(target, item_display_name(ctx, m_spec.item), area.x, area.width, name_y,
			                         name_color);
		}

		// the price wrapped in a box (the gold coin + the amount), centred below the name
		const int price_y = name_y + label.get_line_height() + gap;
		const int box_w = gold_price_width(ctx, m_spec.price) + 2 * price_pad;
		const int box_h = label.get_line_height() + 2 * price_pad;
		const rect price_box{area.x + (area.width - box_w) / 2, price_y, box_w, box_h};
		target.fill_rect(price_box, price_box_fill);
		draw_outline(target, price_box, price_box_border);
		draw_gold_price(target, ctx, price_box.x + price_pad, price_box.y + price_pad, m_spec.price);

		if (m_spec.show_skip)
		{
			sprite& kit = ctx.ui_widgets[ui_widgets::content_box];
			const hb::shared::sprite_sheet::sprite_frame cb = kit.get_frame(ui_widgets::checkbox_box);
			const int cb_y = m_checkbox_rect.y + (m_checkbox_rect.height - cb.logical_height()) / 2;
			kit.draw(target, ui_widgets::checkbox_box, m_checkbox_rect.x, cb_y);
			if (m_skip)
			{
				kit.draw(target, ui_widgets::checkbox_check, m_checkbox_rect.x, cb_y);
			}
			label.draw_text_shadowed(target, lang::get("shop.skip_dialog"), m_checkbox_rect.x + cb.logical_width() + 8,
			                         m_checkbox_rect.y + (m_checkbox_rect.height - label.get_line_height()) / 2,
			                         ui_colors::panel_body, ui_colors::text_shadow);
		}

		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		draw_kit_button(target, buttons, label, m_yes_rect, lang::get("shop.confirm_yes"), ui_widgets::kit_btn_l_normal,
		                m_yes_hover, false);
		draw_kit_button(target, buttons, label, m_no_rect, lang::get("shop.confirm_no"), ui_widgets::kit_btn_l_normal,
		                m_no_hover, false);
	}

	bool shop_confirm_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& ctx)
	{
		if (incoming.type == event_type::mouse_move)
		{
			m_yes_hover = m_yes_rect.contains(incoming.x, incoming.y);
			m_no_hover = m_no_rect.contains(incoming.x, incoming.y);
			return false;
		}
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
		{
			if (m_spec.show_skip && m_checkbox_rect.contains(incoming.x, incoming.y))
			{
				m_skip = !m_skip;
				return true;
			}
			if (m_yes_rect.contains(incoming.x, incoming.y))
			{
				ctx.audio.play_ui_click();
				if (m_on_result)
				{
					m_on_result(true, m_skip);
				}
				request_close();
				return true;
			}
			if (m_no_rect.contains(incoming.x, incoming.y))
			{
				ctx.audio.play_ui_click();
				if (m_on_result)
				{
					m_on_result(false, false); // skip applies only to a confirmed sell, not a cancel
				}
				request_close();
				return true;
			}
		}
		return false;
	}

#ifdef DEF_CLAUDE_TESTING
	void shop_confirm_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		static_cast<void>(ctx);
		add_widget(out, "yes", widget_kind::button, lang::get("shop.confirm_yes"), m_yes_rect);
		add_widget(out, "no", widget_kind::button, lang::get("shop.confirm_no"), m_no_rect);
		if (m_spec.show_skip) // the buy-back path reuses this modal WITHOUT the checkbox
		{
			add_widget_value(out, "skip", widget_kind::checkbox, lang::get("shop.skip_dialog"), m_checkbox_rect,
			                 std::string(checkbox_value(m_skip)));
		}
	}
#endif

} // namespace hb::client
