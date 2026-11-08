#include "ui_item_row.h"

#include "font.h"
#include "item_art.h"
#include "item_catalog.h"
#include "item_text.h" // display_name / type_name / sub_type_name
#include "screen.h"    // screen_context
#include "sprite.h"
#include "ui_colors.h"
#include "ui_layout.h" // draw_pane_box
#include "ui_math.h"   // fit_inside

#include <algorithm>
#include <string>
#include <utility>

namespace hb::client
{

	namespace
	{
		const std::string empty_text;
	}

	void draw_stack_count(renderer& target, font& face, std::string_view count, float scaled_width, float right,
	                      float top, float scale, const color& ink)
	{
		face.draw_text_scaled_shadowed(target, count, right - scaled_width, top, scale, ink,
		                               ui_colors::text_shadow);
	}

	void draw_item_row_icon(renderer& target, screen_context& ctx, const rect& area, const panel_item& item,
	                        int wearer_sex, const icon_options& options)
	{
		const int frame = item_catalog::frame_for(item.display_id, wearer_sex, false);
		if (frame < 0 || options.opacity <= 0.0f)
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
			                  frame, item_art::color_of_copy(ctx.content, item.item_id, item.color_id, item.affix_id));
		if (options.fill || options.opacity < 1.0f)
		{
			// HB-0834: aspect-kept to the area's shorter side (up or down), centred, faded
			const int side = std::min(area.width, area.height);
			const int longest = std::max(iw, ih);
			const int width = std::max(1, iw * side / longest);
			const int height = std::max(1, ih * side / longest);
			// scale-ok: the user-approved slot floor (alchemy.md sect. 2); the item atlas's own sharp enlarge / reduce
			art.art->draw_tinted_scaled(
				target, art.frame,
				rect{area.x + (area.width - width) / 2, area.y + (area.height - height) / 2, width, height},
				with_alpha(untinted_color, options.opacity));
			return;
		}
		const rect fitted = fit_inside(iw, ih, area);
		if (fitted.width == iw && fitted.height == ih)
		{
			art.art->draw(target, art.frame, fitted.x - f.pivot_x, fitted.y - f.pivot_y);
		}
		else
		{
			art.art->draw_scaled(target, art.frame, fitted);
		}
	}

	int item_icon_longer_side(screen_context& ctx, const panel_item& item, int wearer_sex)
	{
		const int frame = item_catalog::frame_for(item.display_id, wearer_sex, false);
		if (frame < 0)
		{
			return 0;
		}
		const hb::shared::sprite_sheet::sprite_frame f =
			ctx.item_atlases[item_catalog::inventory_atlas_sprite].get_frame(static_cast<std::size_t>(frame));
		return static_cast<int>(std::max(f.logical_width(), f.logical_height()));
	}

	void item_row::draw(renderer& target, screen_context& ctx, const rect& card, const panel_item& item,
	                    int wearer_sex, bool hovered, int name_right, row_state wash,
	                    bool show_subtitle, const std::optional<color>& name_ink, bool show_stack_count) const
	{
		const bool lit = hovered || wash != row_state::normal;
		draw_pane_box(target, card, ui_colors::card_fill, lit ? ui_colors::card_border_hover : ui_colors::card_border);
		if (wash != row_state::normal)
		{
			draw_row_wash(target, card, wash);
		}

		if (m_density == item_row_density::compact)
		{
			const rect well{card.x + compact_card_pad, card.y + (card.height - compact_icon_dim) / 2, compact_icon_dim,
			                compact_icon_dim};
			draw_item_row_icon(target, ctx, well, item, wearer_sex);
			font& face = ctx.dialog_font_regular;
			const int left = text_x(card, m_density);
			const std::string& name = fitted(face, item_text::instance_name(ctx.content, item.name, item.affix_id),
			                                 std::max(0, name_right - left));
			const color ink = name_ink.value_or(
				item_text::copy_name_ink(ctx.content, item.item_id, item.color_id, item.affix_id, ui_colors::shop_name));
			face.draw_text_shadowed(target, name, left, card.y + (card.height - face.get_line_height()) / 2, ink,
			                        ui_colors::text_shadow);
			return;
		}
		const rect icon_area{card.x + card_pad, card.y + (card.height - icon_dim) / 2, icon_dim, icon_dim};
		draw_item_row_icon(target, ctx, icon_area, item, wearer_sex);

		font& name_font = ctx.dialog_font_bold;
		font& small_font = ctx.dialog_font_label;
		if (show_stack_count && item.quantity > 1)
		{
			// right-aligned to the icon box's foot, like the bag's and the mail slots' counts
			const count_label& count = m_counts.get(small_font, item.quantity, {},
			                                        [&]
			                                        {
				                                        std::string text = item_text::grouped_number(item.quantity);
				                                        const int width = small_font.measure_text(text);
				                                        return count_label{std::move(text), width};
			                                        });
			draw_stack_count(target, small_font, count.text, static_cast<float>(count.width),
			                 static_cast<float>(icon_area.x + icon_dim),
			                 static_cast<float>(icon_area.y + icon_dim - small_font.get_line_height()));
		}
		const int left = text_x(card);
		// the name, localized like the tooltip and cut so it never runs under what the owner draws on the right
		const std::string& name = fitted(name_font, item_text::instance_name(ctx.content, item.name, item.affix_id),
		                                 std::max(0, name_right - left));
		const color ink = name_ink.value_or(
			item_text::copy_name_ink(ctx.content, item.item_id, item.color_id, item.affix_id, ui_colors::shop_name));
		name_font.draw_text_shadowed(target, name, left, text_top(card), ink, ui_colors::text_shadow);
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
