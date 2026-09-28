#include "shop_dialog.h"

#include "asset_ids.h"  // ui_widgets frames (kit buttons, +/- steppers)
#include "sound_manager.h"
#include "content_box.h" // draw_kit_button
#include "content_cache.h" // the items cache (gold coin display id) + name localization at render
#include "font_cache.h"    // the glyph-atlas size cache: the doubled sell cue takes its atlas from here
#include "graphics_settings.h" // effective_ui_scale (the dialog scope the cue is drawn inside)
#include "item_catalog.h"
#include "item_text.h" // grouped_number / type_name / sub_type_name
#include "lang.h"
#include "panel.h" // draw_outline (card / box borders)
#include "screen.h" // screen_context
#include "shop_confirm_dialog.h"
#include "sprite.h"
#include "text_box.h"
#include "ui_colors.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <string>
#include <utility>

namespace hb::client
{
	namespace
	{

		constexpr int view_height = 480; // the in-game UI view is 480 tall; its width fills the window

		constexpr int row_h = 64;   // one entry card's row pitch
		constexpr int card_gap = 4; // an even gap above + between cards (each card is row_h - card_gap tall)
		constexpr int card_pad = 6; // padding inside a card
		constexpr int icon_dim = 40;
		constexpr int btn_w = 53;   // kit_btn_m
		constexpr int btn_h = 18;
		constexpr int step_size = 15;  // +/- stepper footprint
		constexpr int qty_box_w = 26;  // the numeric quantity box between the steppers
		constexpr int qty_box_h = 16;
		constexpr int footer_extra = 12; // separator + padding around the buy-back slot band
		constexpr int scroll_gutter = 10; // mirror the scroll_view rail reserve so the price clears the scrollbar

		// header (Buy tab): one compact row - the search field on the left, the Type + Sub-type dropdowns on the right
		constexpr int header_pad = 6;
		constexpr int header_ctrl_h = 18;
		constexpr int header_gap = 6;
		constexpr int buy_header_h = header_pad + header_ctrl_h + header_pad;
		constexpr int sell_header_h = 24; // one instruction line

		constexpr color card_fill{38, 35, 30, 215};
		constexpr color card_border{92, 82, 66, 255};
		constexpr color card_border_hover{210, 180, 120, 255};
		constexpr color name_color{238, 228, 205, 255};
		constexpr color subtitle_color{152, 144, 128, 255};
		constexpr color heading_color{206, 190, 150, 255};
		constexpr color hint_color{150, 142, 124, 255};
		constexpr color separator_color{90, 78, 60, 180};
		constexpr color qty_box_fill{22, 20, 18, 235};
		constexpr color qty_box_border{110, 100, 84, 255};
		constexpr color qty_text_color{232, 224, 206, 255};
		constexpr color insufficient_color{226, 96, 84, 255}; // red price when the player cannot afford it
		constexpr color drag_veil{6, 6, 8, 165};              // darken the Sell content while an item is dragged over
		constexpr color drag_text_color{212, 200, 180, 205};  // dim "Sell Item" overlay
		// the drop cue reads as a banner over the darkened list, so it is drawn at twice the body-bold size
		constexpr float sell_overlay_text_scale = 2.0f;
		constexpr color search_hint_color{120, 114, 100, 255};
		constexpr color durability_ok_color{176, 198, 150, 255}; // the durability read-out when not broken (broken = red)
		constexpr int repair_footer_h = 34;                      // the Repair All / Repair Item button band

		// case-insensitive substring test for the live name search
		bool contains_ci(std::string_view hay, std::string_view need)
		{
			if (need.empty())
			{
				return true;
			}
			if (need.size() > hay.size())
			{
				return false;
			}
			const auto low = [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); };
			for (std::size_t i = 0; i + need.size() <= hay.size(); ++i)
			{
				bool match = true;
				for (std::size_t j = 0; j < need.size(); ++j)
				{
					if (low(hay[i + j]) != low(need[j]))
					{
						match = false;
						break;
					}
				}
				if (match)
				{
					return true;
				}
			}
			return false;
		}

		// truncates `text` with a trailing "..." so it fits within max_width; returns it whole when it already fits
		std::string truncate_ellipsis(font& f, std::string_view text, int max_width)
		{
			if (max_width <= 0 || f.measure_text(text) <= max_width)
			{
				return std::string(text);
			}
			constexpr std::string_view ell = "...";
			const int ell_w = f.measure_text(ell);
			std::string out;
			for (const char c : text)
			{
				std::string trial = out;
				trial.push_back(c);
				if (f.measure_text(trial) + ell_w > max_width)
				{
					break;
				}
				out = std::move(trial);
			}
			out += ell;
			return out;
		}

		// "Weapon - Dagger" (type + sub-type), or just the type when there is no sub-type
		std::string entry_subtitle(const panel_item& item)
		{
			std::string type = item_text::type_name(item.item_type);
			std::string sub = item_text::sub_type_name(item.item_sub_type);
			if (type.empty())
			{
				return sub;
			}
			if (sub.empty())
			{
				return type;
			}
			return type + " - " + sub;
		}

		// The gold coin's live display id from the items cache (the currency is a plain item and its icon is
		// authored data); the phase-1 constant stays as the fallback for a cache-less run.
		int gold_coin_display_id(screen_context& ctx)
		{
			const hb::shared::net::item_cache_row* gold =
				ctx.content.item_of(static_cast<std::uint16_t>(hb::shared::game::gold_item_id));
			return gold != nullptr ? static_cast<int>(gold->display_id) : gold_display_id;
		}

		// the gold coin scaled to the label line height, so a price reads inline with its amount. {0,0} when the coin
		// display can't resolve (no items cache yet / unknown display_id).
		std::pair<int, int> gold_coin_dims(screen_context& ctx)
		{
			const int sex = ctx.wearer_sex >= 0 ? ctx.wearer_sex : 0;
			const int frame = item_catalog::frame_for(gold_coin_display_id(ctx), sex, false);
			if (frame < 0)
			{
				return {0, 0};
			}
			const hb::shared::sprite_sheet::sprite_frame cf =
				ctx.item_atlases[item_catalog::pack_atlas_sprite].get_frame(static_cast<std::size_t>(frame));
			const int iw = cf.logical_width();
			const int ih = cf.logical_height();
			if (iw <= 0 || ih <= 0)
			{
				return {0, 0};
			}
			const int line = ctx.dialog_font_label.get_line_height();
			const double s = static_cast<double>(line) / static_cast<double>(std::max(iw, ih));
			return {std::max(1, static_cast<int>(std::lround(iw * s))), std::max(1, static_cast<int>(std::lround(ih * s)))};
		}

	} // namespace

	// --------------------------------------------------------------- shared helpers

	std::string item_display_name(screen_context& ctx, const panel_item& item)
	{
		// un-localized server content falls back to the raw internal name, so it stays visibly raw (the
		// project-wide interim rule) - the exact resolve the item tooltip performs
		namespace loc = hb::shared::game::localization;
		return ctx.content.localization().resolve(loc::ns_item, item.name, loc::field_name, item.name);
	}

	void draw_gold_price(renderer& target, screen_context& ctx, int x, int y, int price, bool affordable)
	{
		if (price < 0)
		{
			return; // not for sale: nothing drawn
		}
		font& f = ctx.dialog_font_label;
		if (price == 0)
		{
			f.draw_text_shadowed(target, lang::get("shop.free"), x, y, ui_colors::gold_label, ui_colors::text_shadow);
			return;
		}
		int cursor_x = x;
		if (const auto [cw, ch] = gold_coin_dims(ctx); cw > 0)
		{
			const int sex = ctx.wearer_sex >= 0 ? ctx.wearer_sex : 0;
			const int frame = item_catalog::frame_for(gold_coin_display_id(ctx), sex, false);
			const int line = f.get_line_height();
			ctx.item_atlases[item_catalog::pack_atlas_sprite].draw_scaled(
				target, static_cast<std::size_t>(frame), rect{cursor_x, y + (line - ch) / 2, cw, ch});
			cursor_x += cw + 3;
		}
		const color amount = affordable ? ui_colors::gold_label : insufficient_color;
		f.draw_text_shadowed(target, item_text::grouped_number(price), cursor_x, y, amount, ui_colors::text_shadow);
	}

	int gold_price_width(screen_context& ctx, int price)
	{
		if (price < 0)
		{
			return 0;
		}
		font& f = ctx.dialog_font_label;
		if (price == 0)
		{
			return f.measure_text(lang::get("shop.free"));
		}
		int w = 0;
		if (const auto [cw, ch] = gold_coin_dims(ctx); cw > 0)
		{
			static_cast<void>(ch);
			w += cw + 3;
		}
		return w + f.measure_text(item_text::grouped_number(price));
	}

	void draw_shop_item_icon(renderer& target, screen_context& ctx, const rect& area, const panel_item& item,
	                         int wearer_sex)
	{
		const int frame = item_catalog::frame_for(item.display_id, wearer_sex, false);
		if (frame < 0)
		{
			return;
		}
		sprite& icons = ctx.item_atlases[item_catalog::pack_atlas_sprite];
		const hb::shared::sprite_sheet::sprite_frame f = icons.get_frame(static_cast<std::size_t>(frame));
		const int iw = f.logical_width();
		const int ih = f.logical_height();
		if (iw <= 0 || ih <= 0)
		{
			return;
		}
		const int cx = area.x + area.width / 2;
		const int cy = area.y + area.height / 2;
		const int fit = std::min(area.width, area.height);
		const double s = std::min(1.0, static_cast<double>(fit) / static_cast<double>(std::max(iw, ih)));
		if (s >= 1.0)
		{
			icons.draw(target, static_cast<std::size_t>(frame), cx - iw / 2 - f.pivot_x, cy - ih / 2 - f.pivot_y);
		}
		else
		{
			const int dw = std::max(1, static_cast<int>(std::lround(iw * s)));
			const int dh = std::max(1, static_cast<int>(std::lround(ih * s)));
			icons.draw_scaled(target, static_cast<std::size_t>(frame), rect{cx - dw / 2, cy - dh / 2, dw, dh});
		}
	}

	// ------------------------------------------------------------------ shop_dialog

	shop_dialog::shop_dialog(dialog_id id)
		: closable_dialog(id, std::string(lang::get("shop.title")), dialog_tier::normal)
	{
		set_size(420, 392); // 25% wider than the Character sheet so entry item names have room
	}

	shop_dialog::~shop_dialog() = default;

	void shop_dialog::set_stock(std::span<const shop_stock_entry> stock)
	{
		m_stock.assign(stock.begin(), stock.end());
		m_stock_qty.resize(m_stock.size(), 1); // preserve existing quantities; new wares default to 1
		rebuild_filter_options();              // the filter dropdowns list only the types/sub-types in stock
	}

	void shop_dialog::set_sold(std::span<const shop_sold_entry> sold)
	{
		m_sold.assign(sold.begin(), sold.end());
	}

	void shop_dialog::on_open(screen_context& ctx)
	{
		ensure_controls(ctx);
		// default placement: centred in the view (the manager restores the user's last position over this)
		center_in(ctx.target.ui_width(), view_height);
	}

	void shop_dialog::update(double step_seconds)
	{
		closable_dialog::update(step_seconds);
		if (m_search)
		{
			m_search->update(step_seconds); // caret blink
		}
		// leaving the Repair tab (or closing the window) returns the slotted item to its origin
		if (m_repair_item.guid != 0 && (active_page() != page_repair || wants_close()))
		{
			clear_repair_slot();
		}
	}

	void shop_dialog::ensure_controls(screen_context& ctx)
	{
		if (m_controls_ready)
		{
			return;
		}
		m_search = std::make_unique<text_box>(rect{}, ctx.dialog_font_regular, false, 24);
		m_controls_ready = true;
		rebuild_filter_options(); // the Type / Sub-type options list only what THIS shop stocks, not every code
	}

	void shop_dialog::rebuild_filter_options()
	{
		// the distinct item types + sub-types present in the current stock, in enum order
		const auto add_distinct = [](std::vector<int>& codes, int code)
		{
			if (code > 0 && std::find(codes.begin(), codes.end(), code) == codes.end())
			{
				codes.push_back(code);
			}
		};
		std::vector<int> types;
		std::vector<int> subs;
		for (const shop_stock_entry& e : m_stock)
		{
			add_distinct(types, e.item.item_type);
			add_distinct(subs, e.item.item_sub_type);
		}
		std::sort(types.begin(), types.end());
		std::sort(subs.begin(), subs.end());
		// only rebuild (which resets the selection) when the option set actually changed: the harness re-feeds the
		// same stock every frame while a real shop feeds it once, so an unchanged set keeps the player's selection
		if (types != m_filter_type_codes || subs != m_filter_subtype_codes)
		{
			m_filter_type_codes = types;
			m_filter_subtype_codes = subs;
			std::vector<std::string> type_opts;
			type_opts.emplace_back(lang::get("shop.filter_all"));
			for (const int code : types)
			{
				type_opts.push_back(item_text::type_name(code));
			}
			std::vector<std::string> sub_opts;
			sub_opts.emplace_back(lang::get("shop.filter_all"));
			for (const int code : subs)
			{
				sub_opts.push_back(item_text::sub_type_name(code));
			}
			m_type_filter.set_options(std::move(type_opts));
			m_subtype_filter.set_options(std::move(sub_opts));
			m_type_filter.set_selected(0);
			m_subtype_filter.set_selected(0);
		}
		apply_filter();
	}

	void shop_dialog::layout_header_controls(const rect& header)
	{
		if (!m_search)
		{
			return;
		}
		const int inner_x = header.x + header_pad;
		const int inner_w = header.width - 2 * header_pad;
		const int y = header.y + header_pad;
		// the search field takes the left ~42%; the two filter dropdowns split the right
		const int search_w = (inner_w - 2 * header_gap) * 42 / 100;
		const int dd_w = (inner_w - search_w - 2 * header_gap) / 2;
		const int type_x = inner_x + search_w + header_gap;
		const int subtype_x = type_x + dd_w + header_gap;
		m_search->set_bounds(rect{inner_x, y, search_w, header_ctrl_h});
		m_type_filter.set_bounds(rect{type_x, y, dd_w, header_ctrl_h});
		m_subtype_filter.set_bounds(rect{subtype_x, y, inner_x + inner_w - subtype_x, header_ctrl_h});
	}

	bool shop_dialog::passes_filter(const panel_item& item) const
	{
		if (const int sel = m_type_filter.selected(); sel > 0 && sel <= static_cast<int>(m_filter_type_codes.size()) &&
		                                             item.item_type != m_filter_type_codes[sel - 1])
		{
			return false; // dropdown index 0 = All; index i = the i-th type present in THIS shop's stock
		}
		if (const int sel = m_subtype_filter.selected();
		    sel > 0 && sel <= static_cast<int>(m_filter_subtype_codes.size()) &&
		    item.item_sub_type != m_filter_subtype_codes[sel - 1])
		{
			return false; // dropdown index 0 = All; index i = the i-th sub-type present in stock
		}
		if (m_search && !m_search->get_value().empty() && !contains_ci(item.name, m_search->get_value()))
		{
			return false;
		}
		return true;
	}

	void shop_dialog::apply_filter()
	{
		m_filtered_stock.clear();
		for (std::size_t i = 0; i < m_stock.size(); ++i)
		{
			if (passes_filter(m_stock[i].item))
			{
				m_filtered_stock.push_back(i);
			}
		}
	}

	std::vector<std::string> shop_dialog::tab_labels() const
	{
		// Buy + Sell are assumed present (see page_* constants); Repair is the one optional tab
		std::vector<std::string> labels;
		if (m_can_buy)
		{
			labels.emplace_back(lang::get("shop.tab.buy"));
		}
		if (m_can_sell)
		{
			labels.emplace_back(lang::get("shop.tab.sell"));
		}
		if (m_can_repair)
		{
			labels.emplace_back(lang::get("shop.tab.repair"));
		}
		return labels;
	}

	int shop_dialog::page_content_height(int page) const
	{
		if (page == page_repair)
		{
			return 0; // the Repair tab holds a single slotted item - no scroll
		}
		const std::size_t count = page == page_buy ? m_filtered_stock.size() : m_sold.size();
		return static_cast<int>(count) * row_h;
	}

	int shop_dialog::page_header_height(int page) const
	{
		if (page == page_buy)
		{
			return buy_header_h;
		}
		if (page == page_sell)
		{
			return sell_header_h;
		}
		return 0; // the Repair tab has no header band
	}

	void shop_dialog::render_page_header(renderer& target, int page, const rect& header, screen_context& ctx)
	{
		if (page == page_sell)
		{
			// Sell tab: a fixed "drag to sell" instruction
			font& f = ctx.dialog_font_label;
			f.draw_text_centered(target, lang::get("shop.sell_hint"), header.x, header.width,
			                     header.y + (header.height - f.get_line_height()) / 2, hint_color);
			return;
		}
		if (page != page_buy)
		{
			return; // the Repair tab has no header
		}
		ensure_controls(ctx);
		layout_header_controls(header);
		m_search->render(target);
		if (m_search->get_value().empty() && !m_search->is_active())
		{
			font& f = ctx.dialog_font_label;
			f.draw_text_shadowed(target, lang::get("shop.search_hint"), header.x + header_pad + 6,
			                     header.y + header_pad + (header_ctrl_h - f.get_line_height()) / 2, search_hint_color,
			                     ui_colors::text_shadow);
		}
		sprite& kit = ctx.ui_widgets[ui_widgets::content_box];
		m_type_filter.render_closed(target, kit, ctx.dialog_font_label);
		m_subtype_filter.render_closed(target, kit, ctx.dialog_font_label);
	}

	bool shop_dialog::handle_page_header_event(const event& incoming, int page, const rect& header, screen_context& ctx)
	{
		if (page != page_buy)
		{
			return false; // the Sell header is a static instruction (the base clears a stale list hover for us)
		}
		ensure_controls(ctx);
		layout_header_controls(header);

		bool changed = false;
		if (m_type_filter.handle_event(incoming, changed))
		{
			if (m_type_filter.is_open())
			{
				m_subtype_filter.close();
			}
			if (changed)
			{
				apply_filter();
			}
			return true;
		}
		if (m_subtype_filter.handle_event(incoming, changed))
		{
			if (m_subtype_filter.is_open())
			{
				m_type_filter.close();
			}
			if (changed)
			{
				apply_filter();
			}
			return true;
		}

		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
		{
			if (m_search->contains(incoming.x, incoming.y))
			{
				m_search->set_active(true);
				m_search->begin_mouse_selection(incoming.x);
				return true;
			}
			m_search->set_active(false); // a press elsewhere in the header defocuses the field
		}
		if (m_search->is_active())
		{
			const std::string before = m_search->get_value();
			m_search->handle_event(incoming);
			if (m_search->get_value() != before)
			{
				apply_filter(); // live search
			}
			return is_mouse_event(incoming) || incoming.type == event_type::key_down ||
			       incoming.type == event_type::text_input;
		}
		return false;
	}

	void shop_dialog::render_page_overlay(renderer& target, int page, screen_context& ctx)
	{
		if (page != page_buy)
		{
			return;
		}
		sprite& kit = ctx.ui_widgets[ui_widgets::content_box];
		m_type_filter.render_popup(target, kit, ctx.dialog_font_label); // the open list, unclipped, over the content
		m_subtype_filter.render_popup(target, kit, ctx.dialog_font_label);
	}

	bool shop_dialog::page_has_open_popup(int page) const
	{
		return page == page_buy && (m_type_filter.is_open() || m_subtype_filter.is_open());
	}

	int shop_dialog::page_footer_height(int page) const
	{
		if (page == page_buy)
		{
			return row_h + footer_extra; // the stationary buy-back slot band
		}
		if (page == page_repair)
		{
			return repair_footer_h; // the Repair All / Repair Item buttons
		}
		return 0;
	}

	rect shop_dialog::repair_slot_rect(const rect& area) const
	{
		constexpr int box = 114; // 50% larger than the original 76; the sprite inside stays unscaled (icon draw is
		                         // down-only, so a normal item icon sits at native size, centred in the bigger box)
		return rect{area.x + (area.width - box) / 2, area.y + 22, box, box};
	}

	int shop_dialog::repair_cost() const
	{
		if (m_repair_item.guid == 0)
		{
			return 0;
		}
		// the shared client/server formula, priced from the item's own sell value (panel_item.sell_price rides
		// in with the repair resolver) - the read-out is exactly what the server will debit
		return hb::shared::game::shop_repair_cost(m_repair_cur, m_repair_max, m_repair_item.sell_price);
	}

	void shop_dialog::refresh_repair_slot()
	{
		if (m_repair_item.guid == 0 || !m_resolve_repair_item)
		{
			return;
		}
		panel_item item;
		int cur = 0;
		int max = 0;
		if (m_resolve_repair_item(m_repair_item.guid, item, cur, max))
		{
			m_repair_item = item;
			m_repair_cur = cur;
			m_repair_max = max;
		}
		else
		{
			clear_repair_slot(); // the item left the inventory (sold / dropped) - nothing left to repair
		}
	}

	void shop_dialog::clear_repair_slot()
	{
		m_repair_item = panel_item{};
		m_repair_cur = 0;
		m_repair_max = 0;
		m_repair_hover = false;
	}

	shop_dialog::repair_buttons shop_dialog::layout_repair_buttons(const rect& footer) const
	{
		constexpr int all_w = 74; // kit_btn_l ("Repair All" is the wider label)
		const int by = footer.y + 8 + (footer.height - 8 - btn_h) / 2;
		repair_buttons b;
		b.all = rect{footer.x + card_pad, by, all_w, btn_h};
		b.one = rect{footer.x + footer.width - card_pad - btn_w, by, btn_w, btn_h};
		return b;
	}

	rect shop_dialog::buyback_slot_rect(const rect& footer) const
	{
		// half the content width, right-most; align its right edge with the list cards (inset by the scroll gutter)
		const int half = footer.width / 2;
		const int right = footer.x + footer.width - scroll_gutter;
		return rect{right - half, footer.y + 6, half, row_h - card_gap};
	}

	shop_dialog::card_controls shop_dialog::layout_card_controls(const rect& card, bool with_stepper) const
	{
		card_controls c;
		const int by = card.y + card.height - card_pad - btn_h;
		c.button = rect{card.x + card.width - card_pad - btn_w, by, btn_w, btn_h};
		if (with_stepper)
		{
			const int text_x = card.x + card_pad + icon_dim + 8;
			const int qty_y = card.y + card.height - card_pad - qty_box_h;
			c.minus = rect{text_x, qty_y + (qty_box_h - step_size) / 2, step_size, step_size};
			c.qty = rect{text_x + step_size + 3, qty_y, qty_box_w, qty_box_h};
			c.plus = rect{c.qty.x + qty_box_w + 3, qty_y + (qty_box_h - step_size) / 2, step_size, step_size};
		}
		return c;
	}

	void shop_dialog::render_card(renderer& target, screen_context& ctx, const rect& card, const panel_item& item,
	                              int unit_price, int quantity, bool with_stepper, bool affordable,
	                              std::string_view button_label, bool card_hovered)
	{
		target.fill_rect(card, card_fill);
		draw_outline(target, card, card_hovered ? card_border_hover : card_border);

		const rect icon_area{card.x + card_pad, card.y + (card.height - icon_dim) / 2, icon_dim, icon_dim};
		draw_shop_item_icon(target, ctx, icon_area, item, m_wearer_sex);

		font& name_font = ctx.dialog_font_bold;
		font& small_font = ctx.dialog_font_label;
		const int text_x = icon_area.x + icon_area.width + 8;
		const card_controls c = layout_card_controls(card, with_stepper);

		// the price, top-right above the button; a Buy ware multiplies by the quantity (red when unaffordable)
		const int display_price = unit_price < 0 ? -1 : unit_price * std::max(1, quantity);
		const int price_w = gold_price_width(ctx, display_price);
		const int price_x = card.x + card.width - card_pad - price_w;
		draw_gold_price(target, ctx, price_x, card.y + 6, display_price, affordable);

		// the name (localized like the tooltip, ellipsised so it never runs under the price) + the
		// "type - sub-type" line a few px below it
		const int name_right = price_w > 0 ? price_x - 6 : card.x + card.width - card_pad;
		const std::string name =
			truncate_ellipsis(name_font, item_display_name(ctx, item), std::max(0, name_right - text_x));
		name_font.draw_text_shadowed(target, name, text_x, card.y + 6, name_color, ui_colors::text_shadow);
		if (const std::string subtitle = entry_subtitle(item); !subtitle.empty())
		{
			const std::string sub =
				truncate_ellipsis(small_font, subtitle, std::max(0, (card.x + card.width - card_pad) - text_x));
			small_font.draw_text_shadowed(target, sub, text_x, card.y + 6 + name_font.get_line_height() + 3,
			                              subtitle_color, ui_colors::text_shadow);
		}

		if (with_stepper)
		{
			sprite& kit = ctx.ui_widgets[ui_widgets::content_box]; // the +/- stepper frames live in the ui-kit sheet
			kit.draw_scaled(target, ui_widgets::step_minus_n, c.minus);
			kit.draw_scaled(target, ui_widgets::step_plus_n, c.plus);
			target.fill_rect(c.qty, qty_box_fill);
			draw_outline(target, c.qty, qty_box_border);
			small_font.draw_text_centered(target, std::to_string(quantity), c.qty.x, c.qty.width,
			                              c.qty.y + (c.qty.height - small_font.get_line_height()) / 2, qty_text_color);
		}

		draw_kit_button(target, ctx.ui_widgets[ui_widgets::buttons], small_font, c.button, button_label,
		                ui_widgets::kit_btn_m_normal, false, false);
	}

	void shop_dialog::render_page_footer(renderer& target, int page, const rect& footer, screen_context& ctx)
	{
		if (page == page_repair)
		{
			target.fill_rect(rect{footer.x, footer.y, footer.width, 1}, separator_color);
			const repair_buttons b = layout_repair_buttons(footer);
			sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
			font& f = ctx.dialog_font_label;
			draw_kit_button(target, buttons, f, b.all, lang::get("shop.repair_all"), ui_widgets::kit_btn_l_normal, false,
			                false);
			if (m_repair_all_cost > 0) // the total, to the right of Repair All
			{
				draw_gold_price(target, ctx, b.all.x + b.all.width + 8, b.all.y + (b.all.height - f.get_line_height()) / 2,
				                m_repair_all_cost, m_gold >= m_repair_all_cost);
			}
			draw_kit_button(target, buttons, f, b.one, lang::get("shop.repair"), ui_widgets::kit_btn_m_normal, false,
			                false);
			return;
		}
		if (page != page_buy)
		{
			return;
		}
		target.fill_rect(rect{footer.x, footer.y, footer.width, 1}, separator_color);
		m_buyback_slot = buyback_slot_rect(footer);
		font& heading = ctx.dialog_font_bold;
		const std::string_view label = lang::get("shop.buyback");
		heading.draw_text_shadowed(target, label, m_buyback_slot.x - 10 - heading.measure_text(label),
		                           m_buyback_slot.y + (m_buyback_slot.height - heading.get_line_height()) / 2,
		                           heading_color, ui_colors::text_shadow);
		if (!m_sold.empty())
		{
			const shop_sold_entry& front = m_sold.front();
			const int price = hb::shared::game::shop_buyback_price(front.sale_value);
			render_card(target, ctx, m_buyback_slot, front.item, price, 1, false, m_gold >= price,
			            lang::get("shop.buyback"), m_buyback_hover);
			return;
		}
		target.fill_rect(m_buyback_slot, card_fill);
		draw_outline(target, m_buyback_slot, card_border);
		font& f = ctx.dialog_font_label;
		f.draw_text_centered(target, lang::get("shop.no_item"), m_buyback_slot.x, m_buyback_slot.width,
		                     m_buyback_slot.y + (m_buyback_slot.height - f.get_line_height()) / 2, hint_color);
	}

	bool shop_dialog::handle_page_footer_event(const event& incoming, int page, const rect& footer, screen_context& ctx)
	{
		if (page == page_repair)
		{
			if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
			{
				const repair_buttons b = layout_repair_buttons(footer);
				if (b.all.contains(incoming.x, incoming.y))
				{
					ctx.audio.play_ui_click();
					if (m_on_repair_all)
					{
						m_on_repair_all();
					}
					return true;
				}
				if (b.one.contains(incoming.x, incoming.y) && m_repair_item.guid != 0)
				{
					ctx.audio.play_ui_click();
					if (m_on_repair)
					{
						m_on_repair(m_repair_item.guid);
					}
					return true;
				}
			}
			return false;
		}
		if (page != page_buy)
		{
			return false;
		}
		m_buyback_slot = buyback_slot_rect(footer);
		if (incoming.type == event_type::mouse_move)
		{
			m_buyback_hover = !m_sold.empty() && m_buyback_slot.contains(incoming.x, incoming.y);
			return false;
		}
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left && !m_sold.empty())
		{
			if (const card_controls c = layout_card_controls(m_buyback_slot, false); c.button.contains(incoming.x, incoming.y))
			{
				ctx.audio.play_ui_click();
				open_buyback_confirm(0); // the front / latest sold item
				return true;
			}
		}
		return false;
	}

	void shop_dialog::layout_page(int page, const rect& area, int top_y, screen_context&)
	{
		m_content_area = area; // the visible band, kept for the widget report's row clip
		if (page == page_repair)
		{
			m_repair_box = repair_slot_rect(area); // render + event share the box rect
			return;
		}
		std::vector<rect>& rows = page == page_buy ? m_stock_rows : m_sold_rows;
		const std::size_t count = page == page_buy ? m_filtered_stock.size() : m_sold.size();
		const bool overflowing = page_content_height(page) > area.height;
		const int width = area.width - (overflowing ? 0 : scroll_gutter);
		rows.clear();
		rows.reserve(count);
		int y = top_y;
		for (std::size_t i = 0; i < count; ++i)
		{
			rows.push_back(rect{area.x, y + card_gap, width, row_h - card_gap}); // even gap above each card
			y += row_h;
		}
	}

	void shop_dialog::render_contents(renderer& target, int page, const rect& area, screen_context& ctx)
	{
		if (page == page_repair)
		{
			const rect& box = m_repair_box;
			target.fill_rect(box, card_fill);
			draw_outline(target, box, m_repair_hover ? card_border_hover : card_border);
			font& small_font = ctx.dialog_font_label;
			if (m_repair_item.guid == 0)
			{
				small_font.draw_text_centered(target, lang::get("shop.repair_hint"), area.x, area.width,
				                              box.y + box.height + 12, hint_color);
				return;
			}
			draw_shop_item_icon(target, ctx, rect{box.x + 6, box.y + 6, box.width - 12, box.height - 12}, m_repair_item,
			                    m_wearer_sex);
			int y = box.y + box.height + 10;
			ctx.dialog_font_bold.draw_text_centered(target, item_display_name(ctx, m_repair_item), area.x,
			                                        area.width, y, name_color);
			y += ctx.dialog_font_bold.get_line_height() + 6;
			// durability, red when broken (0)
			const std::string dur = std::to_string(m_repair_cur) + " / " + std::to_string(m_repair_max);
			small_font.draw_text_centered(target, dur, area.x, area.width, y,
			                              m_repair_cur == 0 ? insufficient_color : durability_ok_color);
			y += small_font.get_line_height() + 6;
			// the repair cost, red when the player can't afford it
			const int cost = repair_cost();
			const int cw = gold_price_width(ctx, cost);
			draw_gold_price(target, ctx, area.x + (area.width - cw) / 2, y, cost, m_gold >= cost);
			return;
		}
		if (page == page_buy)
		{
			if (m_filtered_stock.empty())
			{
				ctx.dialog_font_label.draw_text_centered(target, lang::get("shop.wares"), area.x, area.width,
				                                         area.y + area.height / 2 - 6, hint_color);
				return;
			}
			for (std::size_t i = 0; i < m_stock_rows.size() && i < m_filtered_stock.size(); ++i)
			{
				const shop_stock_entry& e = m_stock[m_filtered_stock[i]];
				const int qty = m_stock_qty[m_filtered_stock[i]];
				const int total = e.buy_price < 0 ? -1 : e.buy_price * std::max(1, qty);
				const bool affordable = total < 0 || m_gold >= total;
				render_card(target, ctx, m_stock_rows[i], e.item, e.buy_price, qty, true, affordable,
				            lang::get("shop.buy"), static_cast<int>(i) == m_hover_index);
			}
			return;
		}

		// Sell tab
		if (m_sold.empty())
		{
			ctx.dialog_font_label.draw_text_centered(target, lang::get("shop.empty_sold"), area.x, area.width,
			                                         area.y + area.height / 2 - 6, hint_color);
		}
		for (std::size_t i = 0; i < m_sold_rows.size() && i < m_sold.size(); ++i)
		{
			const int price = hb::shared::game::shop_buyback_price(m_sold[i].sale_value);
			render_card(target, ctx, m_sold_rows[i], m_sold[i].item, price, 1, false, m_gold >= price,
			            lang::get("shop.buyback"), static_cast<int>(i) == m_hover_index);
		}

		// while an item is dragged over this Sell dialog, darken the list + name the drop clearly
		if ((item_drag_active() && cursor_over_panel(ctx)) || m_force_sell_cue)
		{
			target.fill_rect(area, drag_veil);
			// The cue is drawn INSIDE the dialog's UI-scale scope and then DOUBLED, so its true draw density is
			// that scope times the post-scale - twice what even the dialog-density face is baked at, and a
			// NEAREST-sampled atlas resamples the whole difference. Take the atlas at exactly that density (both
			// factors belong in the chain: the scope's, because this draws inside it, and the post-scale's). The
			// logical height stays the pinned face's own, so the two measurements below still read in LOGICAL
			// units and the centred box is unchanged. Used and dropped right here, per font_cache.h.
			const std::string_view text = lang::get("shop.sell_overlay");
			font& big = ctx.fonts.at(font_face::body_bold, ctx.dialog_font_bold.get_pixel_height(),
			                         effective_ui_scale(ctx.graphics.ui_scale) * sell_overlay_text_scale);
			const int tw = static_cast<int>(static_cast<float>(big.measure_text(text)) * sell_overlay_text_scale);
			const int th = static_cast<int>(static_cast<float>(big.get_line_height()) * sell_overlay_text_scale);
			big.draw_text_scaled(target, text, static_cast<float>(area.x + (area.width - tw) / 2),
			                     static_cast<float>(area.y + (area.height - th) / 2), sell_overlay_text_scale,
			                     drag_text_color);
		}
	}

	bool shop_dialog::handle_page_event(const event& incoming, int page, screen_context& ctx)
	{
		if (page == page_repair)
		{
			if (incoming.type == event_type::mouse_move)
			{
				m_repair_hover = m_repair_item.guid != 0 && m_repair_box.contains(incoming.x, incoming.y);
				return false;
			}
			if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left &&
			    m_repair_item.guid != 0 && m_repair_box.contains(incoming.x, incoming.y))
			{
				clear_repair_slot(); // click the slotted item to return it to its origin
				return true;
			}
			return false;
		}
		const std::vector<rect>& rows = page == page_buy ? m_stock_rows : m_sold_rows;
		if (incoming.type == event_type::mouse_move)
		{
			m_hover_index = -1;
			for (std::size_t i = 0; i < rows.size(); ++i)
			{
				if (rows[i].contains(incoming.x, incoming.y))
				{
					m_hover_index = static_cast<int>(i);
					break;
				}
			}
			return false;
		}
		if (incoming.type != event_type::mouse_button_down || incoming.button != mouse_button::left)
		{
			return false;
		}
		// only the buttons + steppers act; the card body is inert
		for (std::size_t i = 0; i < rows.size(); ++i)
		{
			const bool with_stepper = page == page_buy;
			const card_controls c = layout_card_controls(rows[i], with_stepper);
			if (page == page_buy)
			{
				if (i >= m_filtered_stock.size())
				{
					break;
				}
				const std::size_t stock_idx = m_filtered_stock[i];
				if (c.minus.contains(incoming.x, incoming.y))
				{
					m_stock_qty[stock_idx] = std::max(1, m_stock_qty[stock_idx] - 1);
					return true;
				}
				if (c.plus.contains(incoming.x, incoming.y))
				{
					m_stock_qty[stock_idx] = std::min(hb::shared::game::shop_max_buy_quantity, m_stock_qty[stock_idx] + 1);
					return true;
				}
				if (c.button.contains(incoming.x, incoming.y))
				{
					ctx.audio.play_ui_click();
					if (m_on_buy)
					{
						m_on_buy(static_cast<int>(stock_idx), m_stock_qty[stock_idx]);
					}
					return true;
				}
			}
			else if (c.button.contains(incoming.x, incoming.y))
			{
				ctx.audio.play_ui_click();
				open_buyback_confirm(static_cast<int>(i)); // Sell is unfiltered: the card index IS the sold index
				return true;
			}
		}
		return false;
	}

	void shop_dialog::render_cursor_overlay(renderer& target, screen_context& ctx)
	{
		if (active_page() == page_repair)
		{
			if (m_repair_hover && m_repair_item.guid != 0)
			{
				inventory_panel::render_item_tooltip(target, ctx, m_repair_item);
			}
			return;
		}
		if (m_buyback_hover && !m_sold.empty())
		{
			inventory_panel::render_item_tooltip(target, ctx, m_sold.front().item);
			return;
		}
		if (m_hover_index < 0)
		{
			return;
		}
		const int page = active_page();
		if (page == page_buy && m_hover_index < static_cast<int>(m_filtered_stock.size()))
		{
			inventory_panel::render_item_tooltip(target, ctx, m_stock[m_filtered_stock[static_cast<std::size_t>(m_hover_index)]].item);
		}
		else if (page == page_sell && m_hover_index < static_cast<int>(m_sold.size()))
		{
			inventory_panel::render_item_tooltip(target, ctx, m_sold[static_cast<std::size_t>(m_hover_index)].item);
		}
	}

	bool shop_dialog::can_accept_drop(const drag_payload& payload, int /*local_x*/, int /*local_y*/) const
	{
		if (active_page() == page_repair)
		{
			return true; // any item can be dropped to repair (a bag item, or one grabbed off the paper doll)
		}
		return active_page() == page_sell && payload.source_kind == drag_source_kind::bag_slot;
	}

	bool shop_dialog::accept_drop(const drag_payload& payload, int /*local_x*/, int /*local_y*/, screen_context&)
	{
		if (active_page() == page_repair)
		{
			panel_item item;
			item.guid = payload.guid;
			item.display_id = payload.display_id;
			int cur = 0;
			int max = 1000; // equippables carry 1000 durability for now
			if (m_resolve_repair_item)
			{
				m_resolve_repair_item(payload.guid, item, cur, max);
			}
			m_repair_item = item;
			m_repair_cur = cur;
			m_repair_max = max;
			return true;
		}
		panel_item item;
		item.guid = payload.guid;
		item.display_id = payload.display_id;
		int sale_value = shop_default_sell_price;
		if (m_resolve_sell_item)
		{
			m_resolve_sell_item(payload.guid, item, sale_value);
		}
		if (m_skip_sell_confirm)
		{
			if (m_on_sell)
			{
				m_on_sell(payload.guid);
			}
			return true;
		}
		open_sell_confirm(item, sale_value, payload.guid);
		return true;
	}

	void shop_dialog::open_sell_confirm(const panel_item& item, int sale_value, std::uint64_t guid)
	{
		shop_confirm_spec spec;
		spec.title = std::string(lang::get("shop.sell_title"));
		spec.prompt = std::string(lang::get("shop.sell_prompt"));
		spec.item = item;
		spec.wearer_sex = m_wearer_sex;
		spec.price = sale_value;
		spec.show_skip = true;
		spawn(std::make_unique<shop_confirm_dialog>(std::move(spec),
		                                            [this, guid](bool confirmed, bool skip)
		                                            {
			                                            if (confirmed && m_on_sell)
			                                            {
				                                            m_on_sell(guid);
			                                            }
			                                            if (skip)
			                                            {
				                                            m_skip_sell_confirm = true;
				                                            if (m_on_skip_change)
				                                            {
					                                            m_on_skip_change(true);
				                                            }
			                                            }
		                                            }));
	}

	void shop_dialog::open_buyback_confirm(int sold_index)
	{
		if (sold_index < 0 || sold_index >= static_cast<int>(m_sold.size()))
		{
			return;
		}
		const shop_sold_entry& entry = m_sold[static_cast<std::size_t>(sold_index)];
		shop_confirm_spec spec;
		spec.title = std::string(lang::get("shop.buyback_title"));
		spec.prompt = std::string(lang::get("shop.buyback_prompt"));
		spec.item = entry.item;
		spec.wearer_sex = m_wearer_sex;
		spec.price = hb::shared::game::shop_buyback_price(entry.sale_value);
		spec.show_skip = false;
		spawn(std::make_unique<shop_confirm_dialog>(std::move(spec),
		                                            [this, sold_index](bool confirmed, bool /*skip*/)
		                                            {
			                                            if (confirmed && m_on_buyback)
			                                            {
				                                            m_on_buyback(sold_index);
			                                            }
		                                            }));
	}

#ifdef DEF_CLAUDE_TESTING
	void shop_dialog::preview_confirm(bool sell)
	{
		if (sell)
		{
			panel_item placeholder;
			placeholder.display_id = 5; // sabre
			placeholder.item_type = 1;
			placeholder.item_sub_type = 0;
			placeholder.name = "Sabre";
			placeholder.description = "A curved cavalry sword.";
			open_sell_confirm(placeholder, shop_default_sell_price, 0);
		}
		else
		{
			open_buyback_confirm(0);
		}
	}

	void shop_dialog::preview_repair_item()
	{
		m_repair_item = panel_item{};
		m_repair_item.guid = 9001;
		m_repair_item.display_id = 149; // plate mail
		m_repair_item.item_type = 2;
		m_repair_item.name = "Plate Mail";
		m_repair_item.description = "Heavy field plate.";
		m_repair_item.sell_price = shop_default_sell_price; // the shared cost formula prices from the sell value
		m_repair_cur = 0; // broken -> red durability
		m_repair_max = 1000;
	}

	namespace
	{

		// The id suffix that names ONE ware / sold row. The item's raw INTERNAL name is used wherever it has
		// one, because that is what survives a re-filtered or re-ordered list - a row index survives neither,
		// and the Buy list is filtered by a live search field. `fallback_index` covers the two cases a name
		// cannot: a cache-miss item that arrived nameless, and a duplicate (the buy-back pool can genuinely
		// hold two of the same thing), so an id is never silently ambiguous inside one report.
		[[nodiscard]] std::string shop_row_key(const panel_item& item, std::size_t fallback_index,
		                                       std::vector<std::string>& used)
		{
			std::string key = item.name.empty() ? std::to_string(fallback_index) : item.name;
			if (std::ranges::find(used, key) != used.end())
			{
				key += "_" + std::to_string(fallback_index);
			}
			used.push_back(key);
			return key;
		}

	} // namespace

	void shop_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		const int page = active_page();

		// --- the Buy tab's fixed header: the search field + the two filter dropdowns.
		// layout_header_controls is re-run here for the same reason the base re-runs layout_page: a window
		// asked about before its first draw has never placed them, and a row of zero rects reads as
		// "the controls are gone" rather than "the window just opened".
		if (page == page_buy && page_header_height(page) > 0)
		{
			ensure_controls(ctx);
			layout_header_controls(agent_header_rect(ctx));
			if (m_search)
			{
				// the label is the field's own placeholder - the only text it ever shows of its own
				add_widget_value(out, "search", widget_kind::text_field, lang::get("shop.search_hint"),
				                 m_search->bounds(), field_value(m_search->get_value(), m_search->is_masked()));
			}
			add_widget_value(out, "filter_type", widget_kind::dropdown, m_type_filter.selected_text(),
			                 m_type_filter.bounds(), std::string(m_type_filter.selected_text()),
			                 m_type_filter.enabled());
			add_widget_value(out, "filter_subtype", widget_kind::dropdown, m_subtype_filter.selected_text(),
			                 m_subtype_filter.bounds(), std::string(m_subtype_filter.selected_text()),
			                 m_subtype_filter.enabled());
		}

		// --- the Repair tab: the centre drop slot plus the two footer buttons.
		if (page == page_repair)
		{
			const bool filled = m_repair_item.guid != 0;
			// the slot ACTS only when it holds something (a click returns the item to the bag); empty it is a
			// drop target, which is a drag, not a click - reported disabled rather than dropped
			add_widget(out, "repair_slot", widget_kind::slot,
			           filled ? item_display_name(ctx, m_repair_item) : std::string{}, m_repair_box, filled);
			const rect footer = agent_footer_rect(ctx);
			if (footer.height > 0)
			{
				const repair_buttons buttons = layout_repair_buttons(footer);
				add_widget(out, "repair_all", widget_kind::button, lang::get("shop.repair_all"), buttons.all);
				add_widget(out, "repair_one", widget_kind::button, lang::get("shop.repair"), buttons.one, filled);
			}
			return;
		}

		// --- the list rows. Only the rows INSIDE the viewport are reported - the same clip render_contents
		// draws through - so a long ware list cannot flood the report and scrolling is what reaches the rest,
		// exactly as it is for a player.
		const std::vector<rect>& rows = page == page_buy ? m_stock_rows : m_sold_rows;
		std::vector<std::string> used_keys;
		used_keys.reserve(rows.size());
		for (std::size_t i = 0; i < rows.size(); ++i)
		{
			const rect& row = rows[i];
			if (row.y + row.height < m_content_area.y || row.y > m_content_area.y + m_content_area.height)
			{
				continue;
			}
			const bool with_stepper = page == page_buy;
			const card_controls controls = layout_card_controls(row, with_stepper);
			if (page == page_buy)
			{
				if (i >= m_filtered_stock.size())
				{
					break;
				}
				const std::size_t stock_index = m_filtered_stock[i];
				const shop_stock_entry& entry = m_stock[stock_index];
				const std::string key = shop_row_key(entry.item, i, used_keys);
				const int quantity = m_stock_qty[stock_index];
				// the stepper glyphs are kit sprites and carry no text of their own, so the id is the handle;
				// the quantity read-out is inert (nothing routes a click to it) but carries the number a
				// caller needs to know how many the Buy button is about to charge for
				add_widget(out, "minus_" + key, widget_kind::button, {}, controls.minus);
				add_widget_value(out, "qty_" + key, widget_kind::text_field, {}, controls.qty,
				                 std::to_string(quantity), false);
				add_widget(out, "plus_" + key, widget_kind::button, {}, controls.plus);
				add_widget(out, "buy_" + key, widget_kind::button, lang::get("shop.buy"), controls.button);
				continue;
			}
			if (i >= m_sold.size())
			{
				break;
			}
			add_widget(out, "buyback_" + shop_row_key(m_sold[i].item, i, used_keys), widget_kind::button,
			           lang::get("shop.buyback"), controls.button);
		}

		// --- the Buy tab's stationary buy-back slot, in the footer: one button offering the newest sold item
		// back. Reported disabled when the pool is empty, which is exactly the state where the slot is drawn
		// and does nothing.
		if (page == page_buy)
		{
			const rect footer = agent_footer_rect(ctx);
			if (footer.height > 0)
			{
				const rect slot = buyback_slot_rect(footer);
				add_widget(out, "buyback_front", widget_kind::button, lang::get("shop.buyback"),
				           layout_card_controls(slot, false).button, !m_sold.empty());
			}
		}
	}
#endif

} // namespace hb::client
