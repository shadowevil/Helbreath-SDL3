#include "inventory_panel.h"

#include "content_box.h" // fill_rounded_rect / stroke_rounded_rect (the shared tooltip chrome)
#include "content_cache.h"
#include "dialog.h" // dialog_view_height
#include "font.h"
#include "font_cache.h"
#include "item_text.h"
#include "screen.h"
#include "tooltip_style.h"
#include "ui_colors.h"

#include "shared/game/item.h" // sex_can_wear (red restriction line)

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace hb::client
{
	void inventory_panel::draw_stat_line(renderer& target, font& stat_font, const std::string& text, int text_x, int& y,
	                                     int stat_h, const color& text_color)
	{
		stat_font.draw_text_scaled(target, text, static_cast<float>(text_x), static_cast<float>(y),
		                           tooltip_style::item_stat_scale, text_color);
		y += stat_h;
	}

	void inventory_panel::draw_template_line(renderer& target, font& stat_font, const std::string& text, int text_x,
	                                         int& y, int stat_h, const color& text_color)
	{
		tooltip_style::draw_template(target, stat_font, text, text_x, y, tooltip_style::item_stat_scale, text_color);
		y += stat_h;
	}

	// the LOOK is tooltip_style.h's, shared with the spell book (plans/spells.md 4.28); only the item's rows live here
	// (see .claude/design/decisions/dialog-base-and-routing.md)
	void inventory_panel::render_item_tooltip(renderer& target, screen_context& ctx, const panel_item& item)
	{
		const float overlay_scale = target.active_ui_scale();
		// the item's one deviation from the spell tooltip: the name is the bold BODY face (tooltip_style.h)
		const tooltip_style::fonts faces =
			tooltip_style::bind_fonts(ctx, overlay_scale, font_face::general_bold, tooltip_style::item_name_scale,
		                              tooltip_style::item_stat_scale, tooltip_style::item_desc_scale);
		font& name_font = faces.name;
		font& stat_font = faces.stat;
		font& body_font = faces.desc;

		// localized stat strings (empty when the code is none/unknown); "type - subtype" collapses to whichever it has
		const std::string type_str = item_text::type_name(item.item_type);
		const std::string sub_str = item_text::sub_type_name(item.item_sub_type);
		const std::string material_str = item_text::material_name(item.material_type);
		const std::string equip_str = item_text::equip_position_name(item.equip_position);
		// server-authored text through the content cache (plans/partial/cache-system.md), raw when not delivered;
		// resolved every render, so a live cache push re-localizes the next frame
		namespace loc = hb::shared::game::localization;
		const content_localization& strings = ctx.content.localization();
		const std::string display_name = item_text::display_name(ctx.content, item.name, item.item_id);
		const std::string display_desc =
			strings.resolve(loc::ns_item, item.name, loc::field_description, item.description);
		// one "<trigger>: <description>" line per filled effect slot, in slot order (HB-0388); a penalty reads red
		std::vector<effect_row> effect_lines;
		for (const std::uint16_t effect_id : item.effect_ids)
		{
			const hb::shared::net::item_effect_cache_row* effect =
				effect_id != hb::shared::game::no_item_effect ? ctx.content.item_effect_of(effect_id) : nullptr;
			if (effect == nullptr)
			{
				continue;
			}
			if (std::string line = item_text::effect_line(ctx.content, *effect); !line.empty())
			{
				effect_lines.push_back(effect_row{std::move(line), item_text::effect_is_penalty(effect->kind)});
			}
		}
		// the weapon-damage / armor-defense lines (empty for the wrong item type); shown in the stat section
		const std::string damage_str = item_text::damage_line(item.damage_min, item.damage_max);
		const std::string defense_str = item_text::defense_line(item.defense);
		// the per-instance wear read-out (empty for an indestructible item); red when broken (0 durability)
		const std::string durability_str = item_text::durability_line(item.current_durability, item.max_durability);
		const bool item_broken = item.max_durability > 0 && item.current_durability == 0;
		// the gender-restriction line for a sex-locked garment (empty when unrestricted); shown in the stat section
		const std::string gender_str = item_text::sex_restriction_line(item.sex_restriction);
		// the faction-lock line (HB-0463), red for the other side; and one line per set the piece belongs to
		const std::string faction_str = item_text::faction_restriction_line(item.faction_restriction);
		const bool faction_blocked = !ctx.wearer_gm_mode && ctx.wearer_faction != unknown_wearer_faction &&
		                             !hb::shared::game::faction_can_use(item.faction_restriction, ctx.wearer_faction);
		const std::vector<item_text::set_line> set_strs = item_text::set_lines(ctx.content, item.item_id, ctx.worn_item_ids);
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
		const bool has_faction = !faction_str.empty();
		const bool has_effect = !effect_lines.empty();
		const bool has_stats = has_stat_row || has_equip || has_damage || has_defense || has_durability || has_gender ||
		                       has_faction || has_effect || !set_strs.empty();
		const bool has_desc = !lines.empty();
		const bool has_qty = !qty_str.empty();
		if (!has_name && !has_stats && !has_desc && !has_qty)
		{
			return;
		}

		// measure each row's display width and find the content column
		const int name_w =
			has_name ? tooltip_style::scaled_width(name_font, display_name, tooltip_style::item_name_scale) : 0;
		const int type_line_w = tooltip_style::template_width(stat_font, type_line, tooltip_style::item_stat_scale);
		const int material_w = tooltip_style::template_width(stat_font, material_str, tooltip_style::item_stat_scale);
		int stat_row_w = type_line.empty() ? material_w : type_line_w;
		if (!type_line.empty() && !material_str.empty())
		{
			stat_row_w = type_line_w + tooltip_style::stat_gap + material_w;
		}
		const int equip_w = tooltip_style::template_width(stat_font, equip_str, tooltip_style::item_stat_scale);
		int effect_w = 0;
		for (const effect_row& line : effect_lines)
		{
			effect_w =
				std::max(effect_w, tooltip_style::scaled_width(stat_font, line.text, tooltip_style::item_stat_scale));
		}
		const int damage_w = tooltip_style::template_width(stat_font, damage_str, tooltip_style::item_stat_scale);
		const int defense_w = tooltip_style::template_width(stat_font, defense_str, tooltip_style::item_stat_scale);
		const int durability_w = tooltip_style::template_width(stat_font, durability_str, tooltip_style::item_stat_scale);
		const int gender_w = tooltip_style::template_width(stat_font, gender_str, tooltip_style::item_stat_scale);
		const int faction_w = tooltip_style::template_width(stat_font, faction_str, tooltip_style::item_stat_scale);
		for (const item_text::set_line& line : set_strs)
		{
			effect_w = std::max(effect_w, tooltip_style::scaled_width(stat_font, line.text, tooltip_style::item_stat_scale));
		}
		const int qty_w = tooltip_style::template_width(stat_font, qty_str, tooltip_style::item_stat_scale);
		int desc_w = 0;
		for (const std::string& line : lines)
		{
			desc_w = std::max(desc_w, tooltip_style::scaled_width(body_font, line, tooltip_style::item_desc_scale));
		}
		const int content_w = std::min(std::max({name_w, stat_row_w, equip_w, effect_w, damage_w, defense_w,
		                                         durability_w, gender_w, faction_w, desc_w, qty_w}),
		                               tooltip_style::max_content_width);

		const int name_h = tooltip_style::scaled_height(name_font, tooltip_style::item_name_scale);
		const int stat_h = tooltip_style::scaled_height(stat_font, tooltip_style::item_stat_scale);
		const int line_h = tooltip_style::scaled_height(body_font, tooltip_style::item_desc_scale);

		int box_h = tooltip_style::pad_y;
		if (has_name)
		{
			box_h += name_h;
		}
		if (has_stats)
		{
			box_h += (has_name ? tooltip_style::section_gap : 0) + (has_stat_row ? stat_h : 0) + (has_equip ? stat_h : 0) +
			         (has_damage ? stat_h : 0) + (has_defense ? stat_h : 0) + (has_durability ? stat_h : 0) +
			         (has_gender ? stat_h : 0) + (has_faction ? stat_h : 0) +
			         static_cast<int>(effect_lines.size() + set_strs.size()) * stat_h;
		}
		if (has_desc)
		{
			box_h += 2 * tooltip_style::section_gap + divider_thickness + static_cast<int>(lines.size()) * line_h;
		}
		if (has_qty)
		{
			box_h += tooltip_style::section_gap + stat_h; // a gap, then the right-aligned stack-size line
		}
		box_h += tooltip_style::pad_y;
		const int box_w = content_w + 2 * tooltip_style::pad_x;

		// near the cursor, clamped to the view's pre-image under the scale-about-cursor scope (cursor_overlay_bounds)
		const overlay_bounds x_range =
			cursor_overlay_bounds(overlay_scale, ctx.mouse_x, box_w, ctx.target.ui_width());
		const overlay_bounds y_range = cursor_overlay_bounds(overlay_scale, ctx.mouse_y, box_h, dialog_view_height);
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
					tooltip_style::draw_template(target, stat_font, type_line, text_x, y, tooltip_style::item_stat_scale,
					                             tooltip_style::stat_color);
				}
				if (!material_str.empty())
				{
					const int material_x = box_x + box_w - tooltip_style::pad_x - material_w; // right-aligned
					tooltip_style::draw_template(target, stat_font, material_str, material_x, y,
					                             tooltip_style::item_stat_scale, tooltip_style::stat_color);
				}
				y += stat_h;
			}
			if (has_equip)
			{
				draw_template_line(target, stat_font, equip_str, text_x, y, stat_h, tooltip_style::stat_color);
			}
			if (has_damage)
			{
				draw_template_line(target, stat_font, damage_str, text_x, y, stat_h, tooltip_style::stat_color);
			}
			if (has_defense)
			{
				draw_template_line(target, stat_font, defense_str, text_x, y, stat_h, tooltip_style::stat_color);
			}
			if (has_durability)
			{
				// red when broken: unusable until repaired
				draw_template_line(target, stat_font, durability_str, text_x, y, stat_h,
				               item_broken ? ui_colors::requirement_unmet : tooltip_style::stat_color);
			}
			if (has_gender)
			{
				// red when the player cannot wear it (normal when they can, or the sex is unknown)
				const bool blocked = ctx.wearer_sex >= 0 &&
				                     !hb::shared::game::sex_can_wear(item.sex_restriction, ctx.wearer_sex);
				draw_template_line(target, stat_font, gender_str, text_x, y, stat_h,
				               blocked ? ui_colors::requirement_unmet : tooltip_style::stat_color);
			}
			if (has_faction)
			{
				draw_template_line(target, stat_font, faction_str, text_x, y, stat_h,
				               faction_blocked ? ui_colors::requirement_unmet : tooltip_style::stat_color);
			}
			for (const item_text::set_line& line : set_strs)
			{
				const color set_color = !line.lit_when_active ? tooltip_style::stat_color
				                        : line.active ? ui_colors::set_bonus_active : ui_colors::set_bonus_inactive;
				draw_stat_line(target, stat_font, line.text, text_x, y, stat_h, set_color);
			}
			for (const effect_row& line : effect_lines)
			{
				draw_stat_line(target, stat_font, line.text, text_x, y, stat_h,
				               line.penalty ? ui_colors::requirement_unmet : tooltip_style::effect_color);
			}
		}
		if (has_desc)
		{
			y += tooltip_style::section_gap;
			target.fill_rect(rect{text_x, y, box_w - 2 * tooltip_style::pad_x, divider_thickness},
			                 tooltip_style::divider_color);
			y += divider_thickness + tooltip_style::section_gap;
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
			tooltip_style::draw_template(target, stat_font, qty_str, qty_x, y, tooltip_style::item_stat_scale,
			                             tooltip_style::stat_color);
			y += stat_h;
		}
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
				render_item_tooltip(target, ctx, item);
				return;
			}
		}
	}

} // namespace hb::client
