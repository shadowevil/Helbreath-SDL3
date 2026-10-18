#include "shop_dialog.h"

#include "asset_ids.h"  // ui_widgets frames (kit buttons, +/- steppers)
#include "sound_manager.h"
#include "content_box.h" // kit_button
#include "content_cache.h" // the items cache (gold coin display id) + name localization at render
#include "font_cache.h"    // the glyph-atlas size cache: the doubled sell cue takes its atlas from here
#include "graphics_settings.h" // effective_ui_scale (the dialog scope the cue is drawn inside)
#include "item_art.h"
#include "item_catalog.h"
#include "item_text.h" // grouped_number / type_name / sub_type_name
#include "lang.h"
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
	// --------------------------------------------------------------- gold_price

	int gold_price::coin_display_id(screen_context& ctx, std::uint32_t currency_item_id)
	{
		// a currency is a plain item, so its icon is authored data in the items cache
		const hb::shared::net::item_cache_row* currency =
			ctx.content.item_of(static_cast<std::uint16_t>(currency_item_id));
		return currency != nullptr ? static_cast<int>(currency->display_id) : no_coin_display_id; // no row: no coin
	}

	std::pair<int, int> gold_price::coin_dims(screen_context& ctx, std::uint32_t currency_item_id)
	{
		const int sex = ctx.wearer_sex >= 0 ? ctx.wearer_sex : 0;
		const int display_id = coin_display_id(ctx, currency_item_id);
		if (display_id == no_coin_display_id)
		{
			return {0, 0};
		}
		const int frame = item_catalog::frame_for(display_id, sex, false);
		if (frame < 0)
		{
			return {0, 0};
		}
		const hb::shared::sprite_sheet::sprite_frame cf =
			ctx.item_atlases[item_catalog::inventory_atlas_sprite].get_frame(static_cast<std::size_t>(frame));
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

	void gold_price::draw(renderer& target, screen_context& ctx, int x, int y, int price, bool affordable)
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
		draw_currency(target, ctx, x, y, ctx.content.gold_item_id(), item_text::grouped_number(price),
		              affordable ? ui_colors::gold_label : ui_colors::requirement_unmet);
	}

	void gold_price::draw_currency(renderer& target, screen_context& ctx, int x, int y,
	                               std::uint32_t currency_item_id, std::string_view amount_text, const color& ink)
	{
		font& f = ctx.dialog_font_label;
		int cursor_x = x;
		// icon centre on the line's centre whatever its height, the amount on the shared text line y
		if (const auto [cw, ch] = coin_dims(ctx, currency_item_id); cw > 0)
		{
			const int sex = ctx.wearer_sex >= 0 ? ctx.wearer_sex : 0;
			const int display_id = coin_display_id(ctx, currency_item_id);
			const int frame = item_catalog::frame_for(display_id, sex, false);
			const int line = f.get_line_height();
			const item_art::frame_ref coin =
				item_art::resolve(target, ctx.item_atlases, item_catalog::inventory_atlas_sprite, display_id, frame,
				                  item_art::color_of_item(ctx.content, static_cast<int>(currency_item_id)));
			coin.art->draw_scaled(target, coin.frame, rect{cursor_x, y + (line - ch) / 2, cw, ch});
			cursor_x += cw + coin_gap;
		}
		f.draw_text_shadowed(target, amount_text, cursor_x, y, ink, ui_colors::text_shadow);
	}

	int gold_price::currency_width(screen_context& ctx, std::uint32_t currency_item_id, std::string_view amount_text)
	{
		int w = 0;
		if (const auto [cw, ch] = coin_dims(ctx, currency_item_id); cw > 0)
		{
			static_cast<void>(ch);
			w += cw + coin_gap;
		}
		return w + amount_width(ctx.dialog_font_label, amount_text);
	}

	int gold_price::amount_width(font& face, std::string_view amount_text)
	{
		static text_memo<int> widths{amount_width_cache_cap};
		return widths.get(face, 0, amount_text, [&] { return face.measure_text(amount_text); });
	}

	int gold_price::width(screen_context& ctx, int price)
	{
		if (price < 0)
		{
			return 0;
		}
		font& f = ctx.dialog_font_label;
		if (price == 0)
		{
			return amount_width(f, lang::get("shop.free"));
		}
		return currency_width(ctx, ctx.content.gold_item_id(), item_text::grouped_number(price));
	}

	// --------------------------------------------------------------- shared helpers

	void draw_shop_item_icon(renderer& target, screen_context& ctx, const rect& area, const panel_item& item,
	                         int wearer_sex)
	{
		const int frame = item_catalog::frame_for(item.display_id, wearer_sex, false);
		if (frame < 0)
		{
			return;
		}
		sprite& icons = ctx.item_atlases[item_catalog::inventory_atlas_sprite];
		const hb::shared::sprite_sheet::sprite_frame f = icons.get_frame(static_cast<std::size_t>(frame));
		const int iw = f.logical_width();
		const int ih = f.logical_height();
		if (iw <= 0 || ih <= 0)
		{
			return;
		}
		const item_art::frame_ref art =
			item_art::resolve(target, ctx.item_atlases, item_catalog::inventory_atlas_sprite, item.display_id,
			                  frame, item_art::color_of_item(ctx.content, item.item_id));
		const int cx = area.x + area.width / 2;
		const int cy = area.y + area.height / 2;
		const int fit = std::min(area.width, area.height);
		const double s = std::min(1.0, static_cast<double>(fit) / static_cast<double>(std::max(iw, ih)));
		if (s >= 1.0)
		{
			art.art->draw(target, art.frame, cx - iw / 2 - f.pivot_x, cy - ih / 2 - f.pivot_y);
		}
		else
		{
			const int dw = std::max(1, static_cast<int>(std::lround(iw * s)));
			const int dh = std::max(1, static_cast<int>(std::lround(ih * s)));
			art.art->draw_scaled(target, art.frame, rect{cx - dw / 2, cy - dh / 2, dw, dh});
		}
	}

	// ------------------------------------------------------------------ shop_dialog

	shop_dialog::shop_dialog(dialog_id id)
		: closable_dialog(id, std::string(lang::get("shop.title")), dialog_tier::normal)
	{
		set_size(panel_width, panel_height);
		allow_fit_down_to(fit_min_panel_height); // HB-0626: the card list scrolls what a short panel cannot show
	}

	shop_dialog::~shop_dialog() = default;

	// (see .claude/design/decisions/spell-book-and-shop-windows.md)
	void shop_dialog::set_stock(std::span<const shop_stock_entry> stock)
	{
		cancel_page_press(); // a held card button never fires on the ware a re-list moves under it
		m_stock.assign(stock.begin(), stock.end());
		m_stock_qty.resize(m_stock.size(), 1); // preserve existing quantities; new wares default to 1
		for (std::size_t i = 0; i < m_stock.size(); ++i)
		{
			// a ware's cap moves with the bag; a full stack still shows 1 (its Buy is disabled)
			m_stock_qty[i] = std::clamp(m_stock_qty[i], 1, std::max(1, m_stock[i].purchase_max));
		}
		rebuild_filter_options();              // the filter dropdowns list only the types/sub-types in stock
	}

	void shop_dialog::set_rates(const hb::shared::game::shop_rates& rates)
	{
		m_rates = rates;
	}

	void shop_dialog::set_sold(std::span<const shop_sold_entry> sold)
	{
		cancel_page_press(); // a held card button never fires on the ware a re-list moves under it
		m_sold.assign(sold.begin(), sold.end());
	}

	void shop_dialog::on_open(screen_context& ctx)
	{
		ensure_controls(ctx);
		// default placement: centred in the view (the manager restores the user's last position over this)
		center_in(ctx.target.ui_width(), dialog_view_height);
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
		m_search = std::make_unique<text_box>(rect{}, ctx.dialog_font_regular, false, search_max_chars);
		m_search->set_placeholder(std::string(lang::get("shop.search_hint")), placeholder_shows::while_empty_unfocused,
		                          &ctx.dialog_font_label, ui_colors::shop_search_hint);
		m_search->set_placeholder_look(true, search_hint_inset); // shadowed on the dark header, as it always read
		m_card_button_size = kit_button::frame_size(ctx.ui_widgets[ui_widgets::buttons], ui_widgets::kit_btn_m_normal);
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
		// rebuild (which resets the selection) only when the set changed: the harness re-feeds the same stock
		// every frame, and that must keep the player's selection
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
		// the search field takes the left share; the two filter dropdowns split the right
		const int search_w = (inner_w - 2 * header_gap) * search_width_percent / percent_whole;
		const int dd_w = (inner_w - search_w - 2 * header_gap) / 2;
		const int type_x = inner_x + search_w + header_gap;
		const int subtype_x = type_x + dd_w + header_gap;
		m_search->set_bounds(rect{inner_x, y, search_w, header_ctrl_h});
		m_type_filter.set_bounds(rect{type_x, y, dd_w, header_ctrl_h});
		m_subtype_filter.set_bounds(rect{subtype_x, y, inner_x + inner_w - subtype_x, header_ctrl_h});
	}

	bool shop_dialog::contains_ci(std::string_view haystack, std::string_view needle)
	{
		if (needle.empty())
		{
			return true;
		}
		if (needle.size() > haystack.size())
		{
			return false;
		}
		const auto low = [](char c)
		{
			return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		};
		for (std::size_t i = 0; i + needle.size() <= haystack.size(); ++i)
		{
			bool match = true;
			for (std::size_t j = 0; j < needle.size(); ++j)
			{
				if (low(haystack[i + j]) != low(needle[j]))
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
		cancel_page_press(); // a held card button never fires on the ware a re-list moves under it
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
			                     header.y + (header.height - f.get_line_height()) / 2, ui_colors::shop_hint);
			return;
		}
		if (page != page_buy)
		{
			return; // the Repair tab has no header
		}
		ensure_controls(ctx);
		layout_header_controls(header);
		m_search->render(target); // its placeholder while empty and unfocused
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
			return m_can_sell ? row_h + footer_extra : 0; // the stationary buy-back slot band (none in a buy-only shop)
		}
		if (page == page_repair)
		{
			return repair_footer_h; // the Repair All / Repair Item buttons
		}
		return 0;
	}

	rect shop_dialog::repair_slot_rect(const rect& area) const
	{
		return rect{area.x + (area.width - repair_box_size) / 2, area.y + repair_box_top, repair_box_size,
		            repair_box_size};
	}

	int shop_dialog::repair_cost() const
	{
		if (m_repair_item.guid == 0)
		{
			return 0;
		}
		// the shared client/server formula, priced from the item's own sell value (panel_item.sell_price rides
		// in with the repair resolver) - the read-out is exactly what the server will debit
		return hb::shared::game::shop_repair_cost(m_repair_cur, m_repair_max, m_repair_item.sell_price, m_rates);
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

	void shop_dialog::place_footer_controls(int page, const rect& footer, screen_context& ctx)
	{
		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		if (page == page_repair)
		{
			const int height = m_repair_all.frame_size(buttons).height;
			const int by = footer.y + repair_footer_top_pad + (footer.height - repair_footer_top_pad - height) / 2;
			m_repair_all.place(buttons, footer.x + card_pad, by);
			m_repair_one.place(buttons, footer.x + footer.width - card_pad - m_repair_one.frame_size(buttons).width, by);
			return;
		}
		m_buyback_slot = buyback_slot_rect(footer);
		const rect button = layout_card_controls(m_buyback_slot, false).button;
		m_buyback_button.place(buttons, button.x, button.y);
		m_buyback_button.set_enabled(!m_sold.empty());
	}

	rect shop_dialog::buyback_slot_rect(const rect& footer) const
	{
		// half the content width, right-most; align its right edge with the list cards (inset by the scroll gutter)
		const int half = footer.width / 2;
		const int right = footer.x + footer.width - scroll_gutter;
		return rect{right - half, footer.y + buyback_slot_top, half, row_h - card_gap};
	}

	shop_dialog::card_controls shop_dialog::layout_card_controls(const rect& card, bool with_stepper) const
	{
		card_controls c;
		const int by = card.y + card.height - card_pad - m_card_button_size.height;
		c.button = rect{card.x + card.width - card_pad - m_card_button_size.width, by, m_card_button_size.width,
		                m_card_button_size.height};
		if (with_stepper)
		{
			const int text_x = card.x + card_pad + icon_dim + icon_text_gap;
			const int qty_y = card.y + card.height - card_pad - qty_box_h;
			c.minus = rect{text_x, qty_y + (qty_box_h - step_size) / 2, step_size, step_size};
			c.qty = rect{text_x + step_size + stepper_gap, qty_y, qty_box_w, qty_box_h};
			c.plus = rect{c.qty.x + qty_box_w + stepper_gap, qty_y + (qty_box_h - step_size) / 2, step_size, step_size};
		}
		return c;
	}

	void shop_dialog::place_card_controls(std::size_t index, const rect& card, bool with_stepper, bool button_enabled,
	                                      sprite& buttons)
	{
		const card_controls c = layout_card_controls(card, with_stepper);
		m_card_buttons[index].place(buttons, c.button.x, c.button.y);
		m_card_buttons[index].set_enabled(button_enabled);
		if (with_stepper)
		{
			m_card_steppers[index].place(c.minus, c.plus);
		}
		else
		{
			m_card_steppers[index].place(rect{}, rect{}); // a ware bought one at a time has no stepper to hit
		}
	}

	std::string shop_dialog::truncate_ellipsis(font& f, std::string_view text, int max_width)
	{
		if (max_width <= 0 || f.measure_text(text) <= max_width)
		{
			return std::string(text);
		}
		const int ell_w = f.measure_text(ellipsis);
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
		out += ellipsis;
		return out;
	}

	const std::string& shop_dialog::fitted(font& f, std::string_view text, int max_width) const
	{
		return m_fitted.get(f, max_width, text, [&] { return truncate_ellipsis(f, text, max_width); });
	}

	std::string shop_dialog::entry_subtitle(const panel_item& item)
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

	std::string shop_dialog::cost_text(const shop_cost_entry& cost, int quantity)
	{
		return item_text::grouped_number(static_cast<std::int64_t>(cost.amount) * std::max(1, quantity));
	}

	bool shop_dialog::costs_affordable(const std::vector<shop_cost_entry>& costs, int quantity)
	{
		for (const shop_cost_entry& cost : costs)
		{
			if (cost.held < cost.amount * std::max(1, quantity))
			{
				return false;
			}
		}
		return true;
	}

	void shop_dialog::render_card(renderer& target, screen_context& ctx, const rect& card, const panel_item& item,
	                              int unit_price, int quantity, const kit_stepper* stepper, bool affordable,
	                              const kit_button& button, std::string_view button_label, bool card_hovered,
	                              const std::vector<shop_cost_entry>* costs)
	{
		draw_pane_box(target, card, ui_colors::card_fill,
		              card_hovered ? ui_colors::card_border_hover : ui_colors::card_border);

		const rect icon_area{card.x + card_pad, card.y + (card.height - icon_dim) / 2, icon_dim, icon_dim};
		draw_shop_item_icon(target, ctx, icon_area, item, m_wearer_sex);

		font& name_font = ctx.dialog_font_bold;
		font& small_font = ctx.dialog_font_label;
		const int text_x = icon_area.x + icon_area.width + icon_text_gap;

		// the price, top-right above the button; a Buy ware multiplies by the quantity (red when unaffordable)
		const int display_price = unit_price < 0 ? -1 : unit_price * std::max(1, quantity);
		const int price_w = gold_price::width(ctx, display_price);
		const int price_x = card.x + card.width - card_pad - price_w;
		gold_price::draw(target, ctx, price_x, card.y + card_text_top, display_price, affordable);
		// the item costs (HB-0506) run leftward from the gold price (or the card edge when there is none)
		int chips_left = price_w > 0 ? price_x - cost_chip_gap : card.x + card.width - card_pad;
		if (costs != nullptr)
		{
			int hover_x = 0;
			int hover_y = 0;
			cursor_local_point(ctx, hover_x, hover_y);
			for (auto it = costs->rbegin(); it != costs->rend(); ++it)
			{
				// every currency draws like gold: "<icon> <amount>", red when the bag cannot cover it
				const std::string amount_text = cost_text(*it, quantity);
				const std::uint32_t currency_id = static_cast<std::uint32_t>(it->currency.item_id);
				const int chip_w = gold_price::currency_width(ctx, currency_id, amount_text);
				chips_left -= chip_w;
				const int total = it->amount * std::max(1, quantity);
				gold_price::draw_currency(target, ctx, chips_left, card.y + card_text_top, currency_id, amount_text,
				                          it->held >= total ? ui_colors::gold_label : ui_colors::requirement_unmet);
				const rect chip{chips_left, card.y + card_text_top, chip_w, small_font.get_line_height()};
				if (chip.contains(hover_x, hover_y))
				{
					m_hover_cost = it->currency;
					m_hover_cost.quantity = total; // the tooltip names it and shows the amount
					m_hover_cost_valid = true;
				}
				chips_left -= cost_chip_gap;
			}
		}

		// the name (localized like the tooltip, ellipsised so it never runs under the price) + the
		// "type - sub-type" line a few px below it
		const int name_right = (price_w > 0 || (costs != nullptr && !costs->empty()))
		                           ? chips_left + cost_chip_gap - name_price_gap
		                           : card.x + card.width - card_pad;
		const std::string& name = fitted(name_font, item_text::display_name(ctx.content, item.name),
		                                 std::max(0, name_right - text_x));
		name_font.draw_text_shadowed(target, name, text_x, card.y + card_text_top, ui_colors::shop_name,
		                             ui_colors::text_shadow);
		if (const std::string subtitle = entry_subtitle(item); !subtitle.empty())
		{
			const std::string& sub =
				fitted(small_font, subtitle, std::max(0, (card.x + card.width - card_pad) - text_x));
			small_font.draw_text_shadowed(target, sub, text_x,
			                              card.y + card_text_top + name_font.get_line_height() + subtitle_gap,
			                              ui_colors::shop_subtitle, ui_colors::text_shadow);
		}

		if (stepper != nullptr)
		{
			stepper->render(target, ctx.ui_widgets[ui_widgets::steppers]);
			const rect qty = layout_card_controls(card, true).qty;
			draw_pane_box(target, qty, ui_colors::shop_qty_fill, ui_colors::shop_qty_border);
			small_font.draw_text_centered(target, std::to_string(quantity), qty.x, qty.width,
			                              qty.y + (qty.height - small_font.get_line_height()) / 2,
			                              ui_colors::shop_qty_text);
		}

		// a full stack disables Buy: the kit's own disabled face
		button.render(target, ctx.ui_widgets[ui_widgets::buttons], small_font, button_label);
	}

	void shop_dialog::render_page_footer(renderer& target, int page, const rect& footer, screen_context& ctx)
	{
		if (page == page_repair)
		{
			draw_footer_rule(target, footer);
			place_footer_controls(page, footer, ctx);
			sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
			font& f = ctx.dialog_font_label;
			m_repair_all.render(target, buttons, f, lang::get("shop.repair_all"));
			if (m_repair_all_cost > 0) // the total, to the right of Repair All
			{
				const rect& all = m_repair_all.bounds();
				gold_price::draw(target, ctx, all.x + all.width + repair_cost_gap,
				                 all.y + (all.height - f.get_line_height()) / 2, m_repair_all_cost,
				                 m_gold >= m_repair_all_cost);
			}
			m_repair_one.render(target, buttons, f, lang::get("shop.repair"));
			return;
		}
		if (page != page_buy || !m_can_sell)
		{
			return;
		}
		draw_footer_rule(target, footer);
		place_footer_controls(page, footer, ctx);
		font& heading = ctx.dialog_font_bold;
		const std::string_view label = lang::get("shop.buyback");
		heading.draw_text_shadowed(target, label, m_buyback_slot.x - buyback_label_gap - gold_price::amount_width(heading, label),
		                           m_buyback_slot.y + (m_buyback_slot.height - heading.get_line_height()) / 2,
		                           ui_colors::shop_heading, ui_colors::text_shadow);
		if (!m_sold.empty())
		{
			const shop_sold_entry& front = m_sold.front();
			const int price = hb::shared::game::shop_buyback_price(front.sale_value, m_rates);
			render_card(target, ctx, m_buyback_slot, front.item, price, 1, nullptr, m_gold >= price, m_buyback_button,
			            lang::get("shop.buyback"), m_buyback_hover);
			return;
		}
		draw_pane_box(target, m_buyback_slot, ui_colors::card_fill, ui_colors::card_border);
		font& f = ctx.dialog_font_label;
		f.draw_text_centered(target, lang::get("shop.no_item"), m_buyback_slot.x, m_buyback_slot.width,
		                     m_buyback_slot.y + (m_buyback_slot.height - f.get_line_height()) / 2,
		                     ui_colors::shop_hint);
	}

	bool shop_dialog::handle_page_footer_event(const event& incoming, int page, const rect& footer, screen_context& ctx)
	{
		bool activated = false;
		if (page == page_repair)
		{
			place_footer_controls(page, footer, ctx);
			if (m_repair_all.handle_event(incoming, ctx.audio, activated))
			{
				if (activated && m_on_repair_all)
				{
					m_on_repair_all();
				}
				return true;
			}
			if (m_repair_one.handle_event(incoming, ctx.audio, activated))
			{
				// an empty slot has nothing to repair: the press is the button's, the action a no-op
				if (activated && m_repair_item.guid != 0 && m_on_repair)
				{
					m_on_repair(m_repair_item.guid);
				}
				return true;
			}
			return false;
		}
		if (page != page_buy || !m_can_sell)
		{
			return false;
		}
		place_footer_controls(page, footer, ctx);
		if (incoming.type == event_type::mouse_move)
		{
			m_buyback_hover = !m_sold.empty() && m_buyback_slot.contains(incoming.x, incoming.y);
		}
		if (m_buyback_button.handle_event(incoming, ctx.audio, activated))
		{
			if (activated)
			{
				open_buyback_confirm(0); // the front / latest sold item
			}
			return true;
		}
		return false;
	}

	void shop_dialog::cancel_page_press()
	{
		for (kit_button& button : m_card_buttons)
		{
			button.cancel_press();
		}
		for (kit_stepper& stepper : m_card_steppers)
		{
			stepper.cancel_press();
		}
		m_buyback_button.cancel_press();
		m_repair_all.cancel_press();
		m_repair_one.cancel_press();
		if (m_search)
		{
			m_search->cancel_press(); // a drag-select in the search field lets go
		}
	}

	void shop_dialog::layout_page(int page, const rect& area, int top_y, screen_context& ctx)
	{
		if (page == page_repair)
		{
			m_repair_box = repair_slot_rect(area); // render + event share the box rect
			return;
		}
		row_list& rows = page == page_buy ? m_stock_rows : m_sold_rows;
		const std::size_t count = page == page_buy ? m_filtered_stock.size() : m_sold.size();
		const bool overflowing = page_content_height(page) > area.height;
		const int width = area.width - (overflowing ? 0 : scroll_gutter);
		rows.set_item_height(row_h, card_gap); // an even gap above each card
		rows.set_items(static_cast<int>(count));
		rows.layout(area, top_y, width);
		refresh_hover(rows, ctx);

		// each card's button and stepper ride its laid-out rect (a re-list re-mints them; a scroll only re-seats)
		ensure_controls(ctx);
		if (m_card_buttons.size() != count)
		{
			m_card_buttons.assign(count, kit_button{ui_widgets::kit_btn_m_normal});
			m_card_steppers.assign(count, kit_stepper{});
		}
		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		for (std::size_t i = 0; i < count; ++i)
		{
			const rect card = rows.item_rect(static_cast<int>(i));
			if (page != page_buy)
			{
				place_card_controls(i, card, false, true, buttons);
				continue;
			}
			const std::size_t ware = m_filtered_stock[i];
			const shop_stock_entry& entry = m_stock[ware];
			const bool with_stepper = ware_has_stepper(entry);
			place_card_controls(i, card, with_stepper, entry.purchase_max > 0, buttons);
			m_card_steppers[i].set_enabled(m_stock_qty[ware] > 1, m_stock_qty[ware] < entry.purchase_max);
		}
	}

	void shop_dialog::render_contents(renderer& target, int page, const rect& area, screen_context& ctx)
	{
		if (page == page_repair)
		{
			const rect& box = m_repair_box;
			draw_pane_box(target, box, ui_colors::card_fill,
			              m_repair_hover ? ui_colors::card_border_hover : ui_colors::card_border);
			font& small_font = ctx.dialog_font_label;
			if (m_repair_item.guid == 0)
			{
				small_font.draw_text_centered(target, lang::get("shop.repair_hint"), area.x, area.width,
				                              box.y + box.height + repair_hint_gap, ui_colors::shop_hint);
				return;
			}
			draw_shop_item_icon(target, ctx,
			                    rect{box.x + repair_icon_inset, box.y + repair_icon_inset,
			                         box.width - 2 * repair_icon_inset, box.height - 2 * repair_icon_inset},
			                    m_repair_item, m_wearer_sex);
			int y = box.y + box.height + repair_name_gap;
			ctx.dialog_font_bold.draw_text_centered(
				target, item_text::display_name(ctx.content, m_repair_item.name), area.x,
				area.width, y, ui_colors::shop_name);
			y += ctx.dialog_font_bold.get_line_height() + repair_line_gap;
			// durability, red when broken (0)
			const std::string dur = std::to_string(m_repair_cur) + " / " + std::to_string(m_repair_max);
			small_font.draw_text_centered(target, dur, area.x, area.width, y,
			                              m_repair_cur == 0 ? ui_colors::requirement_unmet
			                                                : ui_colors::shop_durability_ok);
			y += small_font.get_line_height() + repair_line_gap;
			// the repair cost, red when the player can't afford it
			const int cost = repair_cost();
			const int cw = gold_price::width(ctx, cost);
			gold_price::draw(target, ctx, area.x + (area.width - cw) / 2, y, cost, m_gold >= cost);
			return;
		}
		if (page == page_buy)
		{
			if (m_filtered_stock.empty())
			{
				ctx.dialog_font_label.draw_text_centered(target, lang::get("shop.wares"), area.x, area.width,
				                                         area.y + area.height / 2 - empty_hint_lift,
				                                         ui_colors::shop_hint);
				return;
			}
			m_hover_cost_valid = false;
			for (int i = 0; i < m_stock_rows.item_count() && i < static_cast<int>(m_filtered_stock.size()); ++i)
			{
				const std::size_t ware = m_filtered_stock[static_cast<std::size_t>(i)];
				const shop_stock_entry& e = m_stock[ware];
				const int qty = m_stock_qty[ware];
				const int total = e.buy_price < 0 ? -1 : e.buy_price * std::max(1, qty);
				const bool affordable = total < 0 || m_gold >= total;
				const auto card = static_cast<std::size_t>(i);
				render_card(target, ctx, m_stock_rows.item_rect(i), e.item, e.buy_price, qty,
				            ware_has_stepper(e) ? &m_card_steppers[card] : nullptr, affordable, m_card_buttons[card],
				            lang::get("shop.buy"), i == m_hover_index, &e.costs);
			}
			return;
		}

		// Sell tab
		if (m_sold.empty())
		{
			ctx.dialog_font_label.draw_text_centered(target, lang::get("shop.empty_sold"), area.x, area.width,
			                                         area.y + area.height / 2 - empty_hint_lift, ui_colors::shop_hint);
		}
		for (std::size_t i = 0; i < m_sold.size() && static_cast<int>(i) < m_sold_rows.item_count(); ++i)
		{
			const int price = hb::shared::game::shop_buyback_price(m_sold[i].sale_value, m_rates);
			const rect card = m_sold_rows.item_rect(static_cast<int>(i));
			render_card(target, ctx, card, m_sold[i].item, price, 1, nullptr, m_gold >= price, m_card_buttons[i],
			            lang::get("shop.buyback"), static_cast<int>(i) == m_hover_index);
		}

		// while an item is dragged over this Sell dialog, darken the list + name the drop clearly
		// (see .claude/design/decisions/spell-book-and-shop-windows.md)
		if (item_drag_active() && cursor_over_panel(ctx))
		{
			target.fill_rect(area, ui_colors::drop_veil);
			// the cue draws doubled INSIDE the dialog's scale scope, so its atlas is taken at both factors combined;
			// the logical height stays the pinned face's, so the measurements below are still logical units
			const std::string_view text = lang::get("shop.sell_overlay");
			font& big = ctx.fonts.at(font_face::general_bold, ctx.dialog_font_bold.get_pixel_height(),
			                         effective_ui_scale(ctx.graphics.ui_scale) * sell_overlay_text_scale);
			const int tw = static_cast<int>(static_cast<float>(big.measure_text(text)) * sell_overlay_text_scale);
			const int th = static_cast<int>(static_cast<float>(big.get_line_height()) * sell_overlay_text_scale);
			big.draw_text_scaled(target, text, static_cast<float>(area.x + (area.width - tw) / 2),
			                     static_cast<float>(area.y + (area.height - th) / 2), sell_overlay_text_scale,
			                     ui_colors::shop_drop_banner);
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
		row_list& rows = page == page_buy ? m_stock_rows : m_sold_rows;
		if (incoming.type == event_type::mouse_move)
		{
			rows.track_hover(incoming);
			m_hover_index = rows.hovered();
		}
		// only the buttons + steppers act (the card body is inert); every card's hear every event, so a release lets
		// go of whichever took the press
		bool consumed = false;
		const std::size_t count = std::min(m_card_buttons.size(), static_cast<std::size_t>(rows.item_count()));
		for (std::size_t i = 0; i < count; ++i)
		{
			bool activated = false;
			if (page == page_buy && i < m_filtered_stock.size())
			{
				const std::size_t stock_idx = m_filtered_stock[i];
				stepper_step step;
				consumed = m_card_steppers[i].handle_event(incoming, step) || consumed;
				if (step.direction != 0)
				{
					m_stock_qty[stock_idx] =
						std::clamp(m_stock_qty[stock_idx] + step.direction, 1, std::max(1, m_stock[stock_idx].purchase_max));
				}
				consumed = m_card_buttons[i].handle_event(incoming, ctx.audio, activated) || consumed;
				if (activated && m_on_buy)
				{
					m_on_buy(static_cast<int>(stock_idx), m_stock_qty[stock_idx]);
				}
				continue;
			}
			consumed = m_card_buttons[i].handle_event(incoming, ctx.audio, activated) || consumed;
			if (activated)
			{
				open_buyback_confirm(static_cast<int>(i)); // Sell is unfiltered: the card index IS the sold index
			}
		}
		return consumed;
	}

	void shop_dialog::refresh_hover(row_list& rows, screen_context& ctx)
	{
		// hover follows the cards, not only the mouse: a wheel scroll or a re-list moves a card off the cursor
		// without a mouse_move, and a drag owns the cursor while it lasts (its veil, never a card tooltip)
		if (item_drag_active())
		{
			rows.clear_hover();
			m_hover_index = -1;
			m_buyback_hover = false;
			return;
		}
		if (m_hover_index < 0 && !m_buyback_hover)
		{
			return; // only a hover already shown is re-checked; a new one starts with the next mouse move
		}
		int local_x = 0;
		int local_y = 0;
		cursor_local_point(ctx, local_x, local_y);
		if (m_hover_index >= 0)
		{
			m_hover_index = rows.item_at(local_x, local_y);
		}
		m_buyback_hover = m_buyback_hover && m_buyback_slot.contains(local_x, local_y);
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
		if (active_page() == page_buy && m_hover_cost_valid)
		{
			inventory_panel::render_item_tooltip(target, ctx, m_hover_cost); // a hovered currency names itself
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
		// an unsellable item is still accepted here: accept_drop refuses it with the status notice (HB-0521/0525)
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
			int max = 0; // the resolver fills it from the instance (items cache max_durability)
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
		int sale_value = default_sell_price;
		if (m_resolve_sell_item && m_resolve_sell_item(payload.guid, item, sale_value) &&
		    (!item.sellable || sale_value <= 0))
		{
			// worthless to the merchant (a hero item): no confirm reading "free", no sell packet - skip-confirm too
			if (m_on_sell_refused)
			{
				m_on_sell_refused();
			}
			return true;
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
		spec.price = hb::shared::game::shop_buyback_price(entry.sale_value, m_rates);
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
	std::string shop_dialog::shop_row_key(const panel_item& item, std::size_t fallback_index,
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

	void shop_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		const int page = active_page();
		ensure_controls(ctx); // the card button size is measured there

		// --- the Buy tab's fixed header: search + the two filters, placed here too for a window not drawn yet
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
			// the slot acts only when filled (a click returns the item); empty it is a drag target, reported disabled
			add_widget(out, "repair_slot", widget_kind::slot,
			           filled ? item_text::display_name(ctx.content, m_repair_item.name)
			                  : std::string{},
			           m_repair_box, filled);
			const rect footer = agent_footer_rect(ctx);
			if (footer.height > 0)
			{
				place_footer_controls(page, footer, ctx);
				add_widget(out, "repair_all", widget_kind::button, lang::get("shop.repair_all"), m_repair_all.bounds());
				add_widget(out, "repair_one", widget_kind::button, lang::get("shop.repair"), m_repair_one.bounds(), filled);
			}
			return;
		}

		// --- the list rows, only those INSIDE the viewport (render's own clip): scrolling reaches the rest
		const row_list& rows = page == page_buy ? m_stock_rows : m_sold_rows;
		std::vector<std::string> used_keys;
		used_keys.reserve(static_cast<std::size_t>(rows.item_count()));
		for (std::size_t i = 0; i < static_cast<std::size_t>(rows.item_count()); ++i)
		{
			if (!rows.item_visible(static_cast<int>(i)))
			{
				continue;
			}
			const rect row = rows.item_rect(static_cast<int>(i));
			const bool with_stepper =
				page == page_buy && i < m_filtered_stock.size() && ware_has_stepper(m_stock[m_filtered_stock[i]]);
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
				// the steppers carry no text, so the id is the handle; the inert qty box reports the count Buy charges
				if (with_stepper)
				{
					add_widget(out, "minus_" + key, widget_kind::button, {}, controls.minus);
					add_widget_value(out, "qty_" + key, widget_kind::text_field, {}, controls.qty,
					                 std::to_string(quantity), false);
					add_widget(out, "plus_" + key, widget_kind::button, {}, controls.plus);
				}
				// a full stack disables Buy (drawn disabled), so the bridge reports it disabled too
				add_widget(out, "buy_" + key, widget_kind::button, lang::get("shop.buy"), controls.button,
				           entry.purchase_max > 0);
				continue;
			}
			if (i >= m_sold.size())
			{
				break;
			}
			add_widget(out, "buyback_" + shop_row_key(m_sold[i].item, i, used_keys), widget_kind::button,
			           lang::get("shop.buyback"), controls.button);
		}

		// --- the Buy tab's buy-back slot: one button for the newest sold item, disabled while the pool is empty
		if (page == page_buy)
		{
			const rect footer = agent_footer_rect(ctx);
			if (footer.height > 0)
			{
				place_footer_controls(page, footer, ctx);
				add_widget(out, "buyback_front", widget_kind::button, lang::get("shop.buyback"), m_buyback_button.bounds(),
				           !m_sold.empty());
			}
		}
	}
#endif

} // namespace hb::client
