#include "ui_gold_price.h"

#include "content_cache.h" // the items cache (the currency's display id)
#include "font.h"
#include "item_art.h"
#include "item_catalog.h"
#include "item_text.h" // grouped_number
#include "lang.h"
#include "screen.h" // screen_context
#include "sprite.h"
#include "ui_colors.h"
#include "ui_text_memo.h"

#include <algorithm>
#include <cmath>

namespace hb::client
{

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

} // namespace hb::client
