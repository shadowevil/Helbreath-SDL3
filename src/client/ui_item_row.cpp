#include "ui_item_row.h"

#include "font.h"
#include "item_art.h"
#include "item_catalog.h"
#include "item_text.h" // display_name / type_name / sub_type_name
#include "screen.h"    // screen_context
#include "sprite.h"
#include "ui_colors.h"
#include "ui_layout.h" // draw_pane_box

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

namespace hb::client
{

	namespace
	{
		const std::string empty_text;
	}

	void draw_stack_count(renderer& target, font& face, std::string_view count, float scaled_width, float right,
	                      float top, float scale)
	{
		face.draw_text_scaled_shadowed(target, count, right - scaled_width, top, scale, ui_colors::stack_count,
		                               ui_colors::text_shadow);
	}

	void draw_item_row_icon(renderer& target, screen_context& ctx, const rect& area, const panel_item& item,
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

	void item_row::draw(renderer& target, screen_context& ctx, const rect& card, const panel_item& item,
	                    int wearer_sex, bool hovered, int name_right, row_state wash,
	                    bool show_subtitle, const color& name_ink) const
	{
		const bool lit = hovered || wash != row_state::normal;
		draw_pane_box(target, card, ui_colors::card_fill, lit ? ui_colors::card_border_hover : ui_colors::card_border);
		if (wash != row_state::normal)
		{
			draw_row_wash(target, card, wash);
		}

		const rect icon_area{card.x + card_pad, card.y + (card.height - icon_dim) / 2, icon_dim, icon_dim};
		draw_item_row_icon(target, ctx, icon_area, item, wearer_sex);

		font& name_font = ctx.dialog_font_bold;
		font& small_font = ctx.dialog_font_label;
		const int left = text_x(card);
		// the name, localized like the tooltip and cut so it never runs under what the owner draws on the right
		const std::string& name =
			fitted(name_font, item_text::display_name(ctx.content, item.name), std::max(0, name_right - left));
		name_font.draw_text_shadowed(target, name, left, text_top(card), name_ink, ui_colors::text_shadow);
		if (const std::string& sub = show_subtitle ? cached_subtitle(item) : empty_text; !sub.empty())
		{
			const std::string& cut = fitted(small_font, sub, std::max(0, inner_right(card) - left));
			small_font.draw_text_shadowed(target, cut, left, second_line_top(card, name_font.get_line_height()),
			                              ui_colors::shop_subtitle, ui_colors::text_shadow);
		}
	}

	std::string item_row::subtitle(const panel_item& item)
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
		return type + std::string(subtitle_separator) + sub;
	}

	const std::string& item_row::cached_subtitle(const panel_item& item) const
	{
		const std::uint32_t key =
			(static_cast<std::uint32_t>(item.item_type) << subtitle_key_shift) | item.item_sub_type;
		if (const auto found = m_subtitles.find(key); found != m_subtitles.end())
		{
			return found->second;
		}
		return m_subtitles.emplace(key, subtitle(item)).first->second;
	}

	const std::string& item_row::fitted(font& face, std::string_view text, int max_width) const
	{
		return m_fitted.get(face, max_width, text, [&] { return truncate_ellipsis(face, text, max_width); });
	}

	std::string item_row::truncate_ellipsis(font& face, std::string_view text, int max_width)
	{
		if (max_width <= 0 || face.measure_text(text) <= max_width)
		{
			return std::string(text);
		}
		const int ell_w = face.measure_text(ellipsis);
		std::string out;
		for (const char c : text)
		{
			std::string trial = out;
			trial.push_back(c);
			if (face.measure_text(trial) + ell_w > max_width)
			{
				break;
			}
			out = std::move(trial);
		}
		out += ellipsis;
		return out;
	}

} // namespace hb::client
