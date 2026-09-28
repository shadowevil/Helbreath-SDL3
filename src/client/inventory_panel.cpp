#include "inventory_panel.h"

#include "content_box.h" // fill_rounded_rect / stroke_rounded_rect (the shared tooltip chrome)
#include "content_cache.h"
#include "font.h"
#include "font_cache.h"
#include "item_text.h"
#include "screen.h"
#include "tooltip_style.h"

#include "shared/game/item.h" // sex_can_wear (red restriction line)

#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

namespace hb::client
{
	namespace
	{

		constexpr int view_height = 480; // the in-game UI view is 480 tall; its width fills the window

		// The item tooltip's LOOK is the shared one - tooltip_style.h owns every colour, padding, radius and
		// post-scale, because the spell book draws the same strip at the same numbers (.claude/design/plans/spells.md
		// 4.28). What stays here is what is ITEM-specific: which rows exist, in what order, and what they say.

		// the rounded chrome (fill_rounded_rect / stroke_rounded_rect) is the SHARED kit helper in content_box.h -
		// the settings hint tooltip draws the same backing, so it lives in one place rather than per surface

		// Draws the held item's tooltip - a minimal rounded strip (90% backing + 1px border, no panel chrome) - at
		// the cursor, clamped to the UI view. The manager draws this pass inside the owning window's UI scale about
		// the cursor, so the tooltip matches the window it came from. The layout, top to bottom: the white name; a
		// stats row with the type-subtype on the left and the material on the right; the equip slot; a thin divider;
		// then the smaller, greyed description. Empty fields are skipped.
		void draw_item_tooltip(renderer& target, screen_context& ctx, const panel_item& item)
		{
			const float overlay_scale = target.active_ui_scale();
			// the item's ONE deviation from the spell tooltip's binding: the name is the bold BODY face, which
			// has a real weight to carry the hierarchy (tooltip_style.h)
			const tooltip_style::fonts faces =
				tooltip_style::bind_fonts(ctx, overlay_scale, font_face::body_bold, tooltip_style::item_name_scale,
			                              tooltip_style::item_stat_scale, tooltip_style::item_desc_scale);
			font& name_font = faces.name;
			font& stat_font = faces.stat;
			font& body_font = faces.desc;
			const auto scaled_w = [](font& f, std::string_view text, float scale)
			{ return tooltip_style::scaled_width(f, text, scale); };
			const auto scaled_h = [](font& f, float scale) { return tooltip_style::scaled_height(f, scale); };

			// localized stat strings (empty when the code is none/unknown); "type - subtype" collapses to whichever
			// it has
			const std::string type_str = item_text::type_name(item.item_type);
			const std::string sub_str = item_text::sub_type_name(item.item_sub_type);
			const std::string material_str = item_text::material_name(item.material_type);
			const std::string equip_str = item_text::equip_position_name(item.equip_position);
			// server-authored text resolved through the content cache (.claude/design/plans/partial/cache-system.md): the item NAME and
			// DESCRIPTION by key 'item.<internal>.name' / '.description', and the effect's localized template by
			// 'effect.<internal>.description'. Each falls back to the raw internal name / interim placeholder when the
			// cache has not delivered it, so un-localized content stays visibly raw. Resolved every render, so a live
			// cache push (cache_update) re-localizes the tooltip on the next frame with no inventory re-send.
			namespace loc = hb::shared::game::localization;
			const content_localization& strings = ctx.content.localization();
			const std::string display_name = strings.resolve(loc::ns_item, item.name, loc::field_name, item.name);
			const std::string display_desc =
				strings.resolve(loc::ns_item, item.name, loc::field_description, item.description);
			const std::string effect_template =
				item.effect_name.empty()
					? std::string{}
					: strings.resolve(loc::ns_effect, item.effect_name, loc::field_description, std::string_view{});
			// the use-effect line: "<trigger>: <description>" - the localized template with {v1}/{v2} injected when the
			// cache has it, else the raw internal effect name (item_text handles the fallback).
			const std::string effect_str = item_text::effect_use_line(item.effect_type, item.effect_name, effect_template,
			                                                          item.effect_value1, item.effect_value2);
			// the weapon-damage / armor-defense lines (empty for the wrong item type); shown in the stat section
			const std::string damage_str = item_text::damage_line(item.damage_min, item.damage_max);
			const std::string defense_str = item_text::defense_line(item.defense);
			// the per-instance wear read-out (empty for an indestructible item); red when broken (0 durability)
			const std::string durability_str = item_text::durability_line(item.current_durability, item.max_durability);
			const bool item_broken = item.max_durability > 0 && item.current_durability == 0;
			// the gender-restriction line for a sex-locked garment (empty when unrestricted); shown in the stat section
			const std::string gender_str = item_text::sex_restriction_line(item.sex_restriction);
			// the stack-size line (empty for a single); drawn right-aligned at the very bottom, below the description
			const std::string qty_str = item_text::quantity_line(item.quantity);
			std::string type_line;
			if (!type_str.empty() && !sub_str.empty())
			{
				type_line = type_str + " - " + sub_str;
			}
			else
			{
				type_line = type_str.empty() ? sub_str : type_str;
			}

			// the description, wrapped to its display column + trimmed so every line shares the name's left edge
			const int desc_wrap_width = static_cast<int>(static_cast<float>(tooltip_style::desc_wrap) / tooltip_style::item_desc_scale);
			std::vector<std::string> lines =
				display_desc.empty() ? std::vector<std::string>{} : body_font.wrap_text(display_desc, desc_wrap_width);
			for (std::string& line : lines)
			{
				const std::size_t first = line.find_first_not_of(' ');
				line = (first == std::string::npos) ? std::string{} : line.substr(first);
			}

			const bool has_name = !display_name.empty();
			const bool has_stat_row = !type_line.empty() || !material_str.empty();
			const bool has_equip = !equip_str.empty();
			const bool has_damage = !damage_str.empty();
			const bool has_defense = !defense_str.empty();
			const bool has_durability = !durability_str.empty();
			const bool has_gender = !gender_str.empty();
			const bool has_effect = !effect_str.empty();
			const bool has_stats =
				has_stat_row || has_equip || has_damage || has_defense || has_durability || has_gender || has_effect;
			const bool has_desc = !lines.empty();
			const bool has_qty = !qty_str.empty();
			if (!has_name && !has_stats && !has_desc && !has_qty)
			{
				return;
			}

			// measure each row's display width and find the content column
			const int name_w = has_name ? scaled_w(name_font, display_name, tooltip_style::item_name_scale) : 0;
			const int type_line_w = scaled_w(stat_font, type_line, tooltip_style::item_stat_scale);
			const int material_w = scaled_w(stat_font, material_str, tooltip_style::item_stat_scale);
			int stat_row_w = type_line.empty() ? material_w : type_line_w;
			if (!type_line.empty() && !material_str.empty())
			{
				stat_row_w = type_line_w + tooltip_style::stat_gap + material_w;
			}
			const int equip_w = scaled_w(stat_font, equip_str, tooltip_style::item_stat_scale);
			const int effect_w = scaled_w(stat_font, effect_str, tooltip_style::item_stat_scale);
			const int damage_w = scaled_w(stat_font, damage_str, tooltip_style::item_stat_scale);
			const int defense_w = scaled_w(stat_font, defense_str, tooltip_style::item_stat_scale);
			const int durability_w = scaled_w(stat_font, durability_str, tooltip_style::item_stat_scale);
			const int gender_w = scaled_w(stat_font, gender_str, tooltip_style::item_stat_scale);
			const int qty_w = scaled_w(stat_font, qty_str, tooltip_style::item_stat_scale);
			int desc_w = 0;
			for (const std::string& line : lines)
			{
				desc_w = std::max(desc_w, scaled_w(body_font, line, tooltip_style::item_desc_scale));
			}
			const int content_w = std::min(std::max({name_w, stat_row_w, equip_w, effect_w, damage_w, defense_w,
			                                         durability_w, gender_w, desc_w, qty_w}),
			                               tooltip_style::max_content_width);

			const int name_h = scaled_h(name_font, tooltip_style::item_name_scale);
			const int stat_h = scaled_h(stat_font, tooltip_style::item_stat_scale);
			const int line_h = scaled_h(body_font, tooltip_style::item_desc_scale);

			int box_h = tooltip_style::pad_y;
			if (has_name)
			{
				box_h += name_h;
			}
			if (has_stats)
			{
				box_h += (has_name ? tooltip_style::section_gap : 0) + (has_stat_row ? stat_h : 0) + (has_equip ? stat_h : 0) +
				         (has_damage ? stat_h : 0) + (has_defense ? stat_h : 0) + (has_durability ? stat_h : 0) +
				         (has_gender ? stat_h : 0) + (has_effect ? stat_h : 0);
			}
			if (has_desc)
			{
				box_h += 2 * tooltip_style::section_gap + 1 + static_cast<int>(lines.size()) * line_h; // gap + divider + gap
			}
			if (has_qty)
			{
				box_h += tooltip_style::section_gap + stat_h; // a gap, then the right-aligned stack-size line
			}
			box_h += tooltip_style::pad_y;
			const int box_w = content_w + 2 * tooltip_style::pad_x;

			// anchor near the cursor, clamped to the UI view. The bounds are the pre-image of the view under the
			// active scale-about-cursor scope (see cursor_overlay_bounds), so the box reaches the real screen edge
			// instead of stopping (1 - scale) x (distance from the cursor) short of it.
			const overlay_bounds x_range =
				cursor_overlay_bounds(overlay_scale, ctx.mouse_x, box_w, ctx.target.ui_width());
			const overlay_bounds y_range = cursor_overlay_bounds(overlay_scale, ctx.mouse_y, box_h, view_height);
			const int box_x = std::clamp(ctx.mouse_x + tooltip_style::cursor_offset, x_range.low, x_range.high);
			const int box_y = std::clamp(ctx.mouse_y + tooltip_style::cursor_offset, y_range.low, y_range.high);

			// minimal rounded chrome: a 90%-opaque backing under a 1px rounded border (no content-box panel)
			const rect box{box_x, box_y, box_w, box_h};
			fill_rounded_rect(target, box, tooltip_style::corner_radius, tooltip_style::fill_color);
			stroke_rounded_rect(target, box, tooltip_style::corner_radius, tooltip_style::border_color);

			const int text_x = box_x + tooltip_style::pad_x; // the shared left edge for the name and every left-aligned row
			int y = box_y + tooltip_style::pad_y;
			if (has_name)
			{
				name_font.draw_text_scaled(target, display_name, static_cast<float>(text_x), static_cast<float>(y),
				                           tooltip_style::item_name_scale, tooltip_style::name_color);
				y += name_h;
			}
			if (has_stats)
			{
				y += has_name ? tooltip_style::section_gap : 0;
				if (has_stat_row)
				{
					if (!type_line.empty())
					{
						stat_font.draw_text_scaled(target, type_line, static_cast<float>(text_x), static_cast<float>(y),
						                           tooltip_style::item_stat_scale, tooltip_style::stat_color);
					}
					if (!material_str.empty())
					{
						const int material_x = box_x + box_w - tooltip_style::pad_x - material_w; // right-aligned
						stat_font.draw_text_scaled(target, material_str, static_cast<float>(material_x),
						                           static_cast<float>(y), tooltip_style::item_stat_scale, tooltip_style::stat_color);
					}
					y += stat_h;
				}
				if (has_equip)
				{
					stat_font.draw_text_scaled(target, equip_str, static_cast<float>(text_x), static_cast<float>(y),
					                           tooltip_style::item_stat_scale, tooltip_style::stat_color);
					y += stat_h;
				}
				if (has_damage)
				{
					stat_font.draw_text_scaled(target, damage_str, static_cast<float>(text_x), static_cast<float>(y),
					                           tooltip_style::item_stat_scale, tooltip_style::stat_color);
					y += stat_h;
				}
				if (has_defense)
				{
					stat_font.draw_text_scaled(target, defense_str, static_cast<float>(text_x), static_cast<float>(y),
					                           tooltip_style::item_stat_scale, tooltip_style::stat_color);
					y += stat_h;
				}
				if (has_durability)
				{
					// red when broken (0): the item is unusable until repaired at a blacksmith
					stat_font.draw_text_scaled(target, durability_str, static_cast<float>(text_x), static_cast<float>(y),
					                           tooltip_style::item_stat_scale,
					                           item_broken ? tooltip_style::restriction_color : tooltip_style::stat_color);
					y += stat_h;
				}
				if (has_gender)
				{
					// draw the restriction RED when the current player cannot wear it (a sex the player is not), so an
					// un-equippable garment reads as blocked; normal stat color when the player matches (or sex unknown).
					const bool blocked = ctx.wearer_sex >= 0 &&
					                     !hb::shared::game::sex_can_wear(item.sex_restriction, ctx.wearer_sex);
					stat_font.draw_text_scaled(target, gender_str, static_cast<float>(text_x), static_cast<float>(y),
					                           tooltip_style::item_stat_scale, blocked ? tooltip_style::restriction_color : tooltip_style::stat_color);
					y += stat_h;
				}
				if (has_effect)
				{
					stat_font.draw_text_scaled(target, effect_str, static_cast<float>(text_x), static_cast<float>(y),
					                           tooltip_style::item_stat_scale, tooltip_style::effect_color);
					y += stat_h;
				}
			}
			if (has_desc)
			{
				y += tooltip_style::section_gap;
				target.fill_rect(rect{text_x, y, box_w - 2 * tooltip_style::pad_x, 1}, tooltip_style::divider_color);
				y += 1 + tooltip_style::section_gap;
				for (const std::string& line : lines)
				{
					body_font.draw_text_scaled(target, line, static_cast<float>(text_x), static_cast<float>(y),
					                           tooltip_style::item_desc_scale, tooltip_style::desc_color);
					y += line_h;
				}
			}
			if (has_qty)
			{
				// the stack size, right-aligned at the very bottom (below the description), like the material stat
				y += tooltip_style::section_gap;
				const int qty_x = box_x + box_w - tooltip_style::pad_x - qty_w;
				stat_font.draw_text_scaled(target, qty_str, static_cast<float>(qty_x), static_cast<float>(y),
				                           tooltip_style::item_stat_scale, tooltip_style::stat_color);
				y += stat_h;
			}
		}

	} // namespace

	void inventory_panel::render_item_tooltip(renderer& target, screen_context& ctx, const panel_item& item)
	{
		draw_item_tooltip(target, ctx, item); // the shared tooltip look, reused by the Character window
	}

	void inventory_panel::render_held_tooltip(renderer& target, screen_context& ctx,
	                                          std::span<const panel_item> items, std::uint64_t held_guid)
	{
		if (held_guid == 0)
		{
			return;
		}
		for (const panel_item& item : items)
		{
			if (item.guid == held_guid)
			{
				draw_item_tooltip(target, ctx, item);
				return;
			}
		}
	}

} // namespace hb::client
