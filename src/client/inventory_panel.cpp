#include "inventory_panel.h"

#include "content_box.h" // fill_rounded_rect / stroke_rounded_rect (the shared tooltip chrome)
#include "content_cache.h"
#include "dialog.h" // dialog_view_height
#include "font.h"
#include "font_cache.h"
#include "item_text.h"
#include "lang.h"
#include "mastery_display.h" // loc_namespace: the Mastery row names the roster entry
#include "screen.h"
#include "tooltip_style.h"
#include "ui_colors.h"
#include "ui_icons.h" // check: the tick on a worn set piece

#include "shared/game/item.h" // sex_can_wear / faction_can_use (red requirement lines)
#include "shared/game/localization.h"
#include "shared/net/protocol.h" // mastery_not_applicable, the cache rows

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::client
{
	// the LOOK is tooltip_style.h's, shared with the spell book (plans/spells.md 4.28); only the item's rows live here
	// (see .claude/design/decisions/dialog-base-and-routing.md). Layout B: the approved mockup of HB-0493.

	rich_text::faces inventory_panel::faces_of(row_kind kind, const tooltip_style::item_fonts& faces)
	{
		switch (kind)
		{
		case row_kind::name:
		case row_kind::currency:
			return rich_text::faces{faces.name, &faces.name, nullptr, nullptr, tooltip_style::item_name_scale};
		case row_kind::description:
			return rich_text::faces{faces.desc, nullptr, nullptr, nullptr, tooltip_style::item_desc_scale};
		default:
			return rich_text::faces{faces.stat, &faces.stat_bold, nullptr, nullptr, tooltip_style::item_stat_scale};
		}
	}

	void inventory_panel::add_binding_rows(std::vector<row_spec>& rows, const panel_item& item)
	{
		// binding and uniqueness read first, straight under the band
		for (const std::string& line : {item_text::bind_line(item.bind_type, item.is_soulbound),
		                                item_text::unique_line(item.is_unique, item.unique_equipped_limit)})
		{
			if (!line.empty())
			{
				rows.push_back(row_spec{row_kind::line, rich_text::escape(line), {}, tooltip_style::name_color});
			}
		}
	}

	void inventory_panel::add_stat_rows(std::vector<row_spec>& rows, screen_context& ctx, const panel_item& item)
	{
		const auto grid = [&rows](std::string_view label_key, std::string value, const color& value_ink)
		{
			if (!value.empty())
			{
				rows.push_back(row_spec{row_kind::grid, lang::localized(label_key), std::move(value),
				                        tooltip_style::label_color, value_ink});
			}
		};
		grid("item.tooltip.label.damage", item_text::damage_value(item.damage_min, item.damage_max),
		     tooltip_style::name_color);
		grid("item.tooltip.label.defense", item_text::defense_value(item.defense), tooltip_style::name_color);
		// red when broken: unusable until repaired
		const bool broken = item.max_durability > 0 && item.current_durability == 0;
		grid("item.tooltip.label.durability", item_text::durability_value(item.current_durability, item.max_durability),
		     broken ? ui_colors::requirement_unmet : tooltip_style::name_color);
		if (item.mastery_id == hb::shared::net::mastery_not_applicable)
		{
			return;
		}
		for (const hb::shared::net::mastery_cache_row& mastery : ctx.content.masteries())
		{
			if (static_cast<int>(mastery.id) != item.mastery_id)
			{
				continue;
			}
			const std::string name = item_text::mastery_name(ctx.content, mastery.id);
			const std::size_t slot = static_cast<std::size_t>(mastery.id);
			const int held = slot < ctx.wearer_mastery_pct.size() ? ctx.wearer_mastery_pct[slot] : no_mastery_pct;
			grid("item.tooltip.label.mastery", item_text::mastery_value(name, std::max(0, held)),
			     tooltip_style::name_color);
		}
	}

	void inventory_panel::add_requirement_rows(std::vector<row_spec>& rows, screen_context& ctx,
	                                           const panel_item& item)
	{
		// Level and stat requirements join here, first, once items carry them; the faction line stays last
		std::vector<row_spec> lines;
		const std::string sex = item_text::sex_restriction_line(item.sex_restriction);
		if (!sex.empty())
		{
			const bool unmet =
				ctx.wearer_sex >= 0 && !hb::shared::game::sex_can_wear(item.sex_restriction, ctx.wearer_sex);
			lines.push_back(row_spec{row_kind::line, rich_text::escape(sex), {},
			                         unmet ? ui_colors::requirement_unmet : tooltip_style::stat_color});
		}
		const std::string faction = item_text::faction_restriction_line(item.faction_restriction);
		if (!faction.empty())
		{
			// GM mode wears either side's items (HB-0492), so nothing reads unmet there
			const bool unmet = !ctx.wearer_gm_mode && ctx.wearer_faction != unknown_wearer_faction &&
			                   !hb::shared::game::faction_can_use(item.faction_restriction, ctx.wearer_faction);
			lines.push_back(row_spec{row_kind::line, rich_text::escape(faction), {},
			                         unmet ? ui_colors::requirement_unmet : tooltip_style::stat_color});
		}
		if (lines.empty())
		{
			return;
		}
		rows.push_back(row_spec{row_kind::rule});
		rows.insert(rows.end(), lines.begin(), lines.end());
	}

	void inventory_panel::add_effect_rows(std::vector<row_spec>& rows, screen_context& ctx, const panel_item& item)
	{
		bool first = true;
		for (const std::uint16_t effect_id : item.effect_ids)
		{
			const hb::shared::net::item_effect_cache_row* effect =
				effect_id != hb::shared::game::no_item_effect ? ctx.content.item_effect_of(effect_id) : nullptr;
			if (effect == nullptr)
			{
				continue;
			}
			std::string line = item_text::effect_markup(ctx.content, *effect);
			if (line.empty())
			{
				continue;
			}
			if (first)
			{
				rows.push_back(row_spec{row_kind::rule});
				first = false;
			}
			// a penalty reads red with the same "<when>:" lead (user ruling, HB-0388)
			const bool penalty = item_text::effect_is_penalty(effect->kind);
			rows.push_back(row_spec{row_kind::line, std::move(line), {},
			                        penalty ? ui_colors::requirement_unmet : tooltip_style::effect_color});
			if (static_cast<hb::shared::game::item_effect>(effect->kind) == hb::shared::game::item_effect::dye_item)
			{
				rows.push_back(row_spec{row_kind::line, item_text::dye_color_markup(effect->value_min), {},
				                        tooltip_style::effect_color});
			}
		}
	}

	void inventory_panel::add_set_rows(std::vector<row_spec>& rows, screen_context& ctx, const panel_item& item)
	{
		for (const item_text::set_block& set : item_text::set_blocks(ctx.content, item.item_id, ctx.worn_item_ids))
		{
			rows.push_back(row_spec{row_kind::rule});
			rows.push_back(row_spec{row_kind::line, set.header, {}, tooltip_style::accent_color});
			for (const item_text::set_piece& piece : set.pieces)
			{
				const color& ink = piece.worn ? tooltip_style::stat_color : tooltip_style::dim_color;
				rows.push_back(row_spec{row_kind::piece, rich_text::escape(piece.name), {}, ink, ink, piece.worn});
			}
			for (const item_text::set_step& step : set.steps)
			{
				rows.push_back(row_spec{row_kind::line, step.text, {},
				                        step.active ? tooltip_style::effect_color : tooltip_style::dim_color});
			}
		}
	}

	inventory_panel::tooltip_key inventory_panel::key_of(screen_context& ctx, const panel_item& item,
	                                                    const font& stat_face)
	{
		using resource = hb::shared::net::cache_resource;
		tooltip_key key;
		key.guid = item.guid;
		key.item_id = item.item_id;
		key.current_durability = item.current_durability;
		key.quantity = item.quantity;
		key.is_soulbound = item.is_soulbound;
		key.stat_face = &stat_face;
		key.wearer_sex = ctx.wearer_sex;
		key.wearer_faction = ctx.wearer_faction;
		key.wearer_gm_mode = ctx.wearer_gm_mode;
		key.worn_item_ids = ctx.worn_item_ids;
		const std::size_t slot = static_cast<std::size_t>(std::max(0, item.mastery_id));
		key.mastery_pct = item.mastery_id >= 0 && slot < ctx.wearer_mastery_pct.size() ? ctx.wearer_mastery_pct[slot]
		                                                                                 : no_mastery_pct;
		key.content_generation = ctx.content.generation_of({resource::items, resource::loc_item, resource::loc_effect,
		                                                    resource::masteries, resource::loc_mastery});
		return key;
	}

	std::vector<inventory_panel::row_spec> inventory_panel::build_rows(screen_context& ctx, const panel_item& item)
	{
		std::vector<row_spec> rows;
		// server content (the name, the description) goes in escaped, so it is shown whole and never read as markup
		const std::string name = rich_text::escape(item_text::display_name(ctx.content, item.name, item.item_id));
		if (item.item_type == static_cast<std::uint16_t>(hb::shared::game::item_type::currency))
		{
			// currency is one line: the name, and the amount growing leftward from the right edge
			rows.push_back(row_spec{row_kind::currency, name, item_text::currency_amount(item.quantity),
			                        tooltip_style::name_color, tooltip_style::name_color});
			add_binding_rows(rows, item);
			return rows;
		}
		rows.push_back(row_spec{row_kind::name, name, {}, tooltip_style::name_color});
		const std::string sub = item_text::sub_line(item.item_sub_type, item.equip_position, item.quantity);
		if (!sub.empty())
		{
			rows.push_back(row_spec{row_kind::sub, sub, {}, tooltip_style::accent_color});
		}
		add_binding_rows(rows, item);
		add_stat_rows(rows, ctx, item);
		add_requirement_rows(rows, ctx, item);
		add_effect_rows(rows, ctx, item);
		add_set_rows(rows, ctx, item);
		// with no stat grid, the first section opens straight under the band, whose edge is already its rule
		const auto body = std::find_if(rows.begin(), rows.end(),
		                               [](const row_spec& row) { return row.kind != row_kind::name && row.kind != row_kind::sub; });
		if (body != rows.end() && body->kind == row_kind::rule)
		{
			rows.erase(body);
		}
		// with no body between the band and the footer, the band's own rule is the divider: the footer then reads as a
		// plain two-column line, so no empty band is left between two rules
		const bool has_body = std::any_of(rows.begin(), rows.end(), [](const row_spec& row)
		                                  { return row.kind != row_kind::name && row.kind != row_kind::sub; });
		rows.push_back(row_spec{has_body ? row_kind::footer : row_kind::grid, item_text::footer_material(item.material_type),
		                        footer_price_of(item), tooltip_style::label_color,
		                        tooltip_style::label_color});
		namespace loc = hb::shared::game::localization;
		const std::string description =
			ctx.content.localization().resolve(loc::ns_item, item.name, loc::field_description, item.description);
		if (!description.empty())
		{
			std::string text = lang::localized("item.tooltip.description");
			lang::inject(text, "{text}", rich_text::escape(description));
			rows.push_back(row_spec{row_kind::description, std::move(text), {}, tooltip_style::faint_color});
		}
		return rows;
	}

	std::string inventory_panel::footer_price_of(const panel_item& item)
	{
		if (item.shop_buy_price)
		{
			// a ware or buy-back row: the total the player pays (a gold-free ware shows its costs elsewhere)
			return *item.shop_buy_price > 0 ? item_text::footer_price(*item.shop_buy_price, 1) : std::string{};
		}
		return item.shop_offer ? item_text::footer_price(*item.shop_offer, item.quantity) : std::string{};
	}

	int inventory_panel::block_width(const rich_text::block& block)
	{
		int width = 0;
		for (const rich_text::row& each : block.rows)
		{
			width = std::max(width, each.width);
		}
		return width;
	}

	int inventory_panel::tick_width(const tooltip_style::item_fonts& faces)
	{
		return static_cast<int>(
			std::lround(static_cast<float>(faces.icons.measure_icon(ui_icons::check)) * tooltip_style::item_stat_scale));
	}

	void inventory_panel::lay_out(tooltip_layout& layout, const tooltip_style::item_fonts& faces)
	{
		layout.rows.clear();
		int widest = 0;
		for (const row_spec& spec : layout.specs)
		{
			const rich_text::faces face_set = faces_of(spec.kind, faces);
			const int wrap =
				spec.kind == row_kind::description ? tooltip_style::desc_wrap : tooltip_style::max_content_width;
			laid_row row;
			row.left = rich_text::make(spec.left, {}, face_set, wrap);
			int row_width = block_width(row.left);
			if (!spec.right.empty())
			{
				row.right = rich_text::make(spec.right, {}, face_set, tooltip_style::max_content_width);
				row_width += tooltip_style::stat_gap + block_width(row.right);
			}
			if (spec.kind == row_kind::piece)
			{
				row_width += tooltip_style::piece_indent + tooltip_style::stat_gap + tick_width(faces);
			}
			widest = std::max(widest, row_width);
			layout.rows.push_back(std::move(row));
		}
		layout.width = std::min(widest, tooltip_style::max_content_width) + 2 * tooltip_style::pad_x;

		// stack the rows: the band (name + sub, or the currency line) between its pads, then the body
		int y = tooltip_style::pad_y;
		layout.band_height = 0;
		for (std::size_t i = 0; i < layout.rows.size(); ++i)
		{
			const row_kind kind = layout.specs[i].kind;
			const bool band_row = kind == row_kind::name || kind == row_kind::sub || kind == row_kind::currency;
			if (layout.band_height == 0 && !band_row)
			{
				layout.band_height = y + tooltip_style::pad_y;
				y = layout.band_height + tooltip_style::pad_y;
			}
			laid_row& row = layout.rows[i];
			if (kind == row_kind::rule || kind == row_kind::footer)
			{
				// a rule sits in a gap above and below; the footer's text follows its own rule
				y += tooltip_style::section_gap;
				row.top = y;
				y += divider_thickness + tooltip_style::section_gap;
				if (kind == row_kind::footer)
				{
					y += std::max(row.left.height, row.right.height);
				}
				continue;
			}
			if (kind == row_kind::description)
			{
				y += tooltip_style::section_gap;
			}
			row.top = y;
			y += std::max(row.left.height, row.right.height);
		}
		if (layout.band_height == 0)
		{
			layout.band_height = y + tooltip_style::pad_y; // currency: the band is the whole tooltip
			layout.height = layout.band_height;
			return;
		}
		layout.height = y + tooltip_style::pad_y;
	}

	void inventory_panel::draw_layout(renderer& target, const tooltip_layout& layout,
	                                  const tooltip_style::item_fonts& faces, int box_x, int box_y)
	{
		constexpr double opaque_alpha = 1.0;

		// minimal rounded chrome: the backing, the header band inside its top corners, the line under the band and
		// the 1px border last, all smooth at the output pixels (HB-0493)
		const rect box{box_x, box_y, layout.width, layout.height};
		fill_rounded_rect(target, box, ui_corner_radius_tooltip, tooltip_style::fill_color);
		target.push_clip(rect{box_x, box_y, layout.width, layout.band_height});
		fill_rounded_rect(target, box, ui_corner_radius_tooltip, tooltip_style::band_color);
		target.pop_clip();
		if (layout.band_height < layout.height)
		{
			target.fill_rect(rect{box_x, box_y + layout.band_height - tooltip_style::band_rule_thickness, layout.width,
			                      tooltip_style::band_rule_thickness},
			                 tooltip_style::border_color);
		}
		stroke_rounded_rect(target, box, ui_corner_radius_tooltip, tooltip_style::border_color);

		const int left = box_x + tooltip_style::pad_x;
		const int right = box_x + layout.width - tooltip_style::pad_x;
		const int content_w = right - left;
		for (std::size_t i = 0; i < layout.rows.size(); ++i)
		{
			const row_spec& spec = layout.specs[i];
			const laid_row& row = layout.rows[i];
			int text_top = box_y + row.top;
			if (spec.kind == row_kind::rule || spec.kind == row_kind::footer)
			{
				target.fill_rect(rect{left, text_top, content_w, divider_thickness}, tooltip_style::divider_color);
				if (spec.kind == row_kind::rule)
				{
					continue;
				}
				text_top += divider_thickness + tooltip_style::section_gap;
			}
			const rich_text::faces face_set = faces_of(spec.kind, faces);
			const int text_x = spec.kind == row_kind::piece ? left + tooltip_style::piece_indent : left;
			rich_text::draw(target, row.left, face_set, text_x, content_w, static_cast<float>(text_top),
			                rich_text::align::left, spec.left_ink, rich_text::no_shadow, opaque_alpha);
			if (!row.right.rows.empty())
			{
				const int right_w = block_width(row.right); // a value is one line, right-aligned
				rich_text::draw(target, row.right, face_set, right - right_w, right_w, static_cast<float>(text_top),
				                rich_text::align::left, spec.right_ink, rich_text::no_shadow, opaque_alpha);
			}
			if (spec.kind == row_kind::piece && spec.ticked)
			{
				faces.icons.draw_icon_scaled(target, ui_icons::check, static_cast<float>(right - tick_width(faces)),
				                             static_cast<float>(text_top), tooltip_style::item_stat_scale,
				                             tooltip_style::effect_color);
			}
		}
	}

	void inventory_panel::render_item_tooltip(renderer& target, screen_context& ctx, const panel_item& item, bool held)
	{
		const float overlay_scale = target.active_ui_scale();
		const tooltip_style::item_fonts faces = tooltip_style::bind_item_fonts(ctx, overlay_scale);

		// rows and layout are rebuilt only when what they show changes (ui-kit.md sect. 14: measure once)
		static tooltip_layout layout;
		tooltip_key key = key_of(ctx, item, faces.stat);
		if (key != layout.key || layout.specs.empty())
		{
			layout.specs = build_rows(ctx, item);
			layout.key = std::move(key);
			lay_out(layout, faces);
		}

		// Anchored at the cursor tip: the top-left sits just past the cursor art (it hangs down-right from the tip),
		// flowing down and right; it flips up / left only at the view's edges, then clamps to the view's pre-image
		// under the scale-about-cursor scope (cursor_overlay_bounds). A held sprite is centred on the cursor, so it
		// needs its half-size clearance on every side. The cursor art is unscaled by the UI, hence the divide.
		const int art_w = static_cast<int>(std::lround(static_cast<float>(ctx.cursor_art_width) / overlay_scale));
		const int art_h = static_cast<int>(std::lround(static_cast<float>(ctx.cursor_art_height) / overlay_scale));
		const int held_room = held ? tooltip_style::held_item_clearance : 0;
		const int right_clear = std::max(art_w, held_room) + tooltip_style::cursor_art_gap;
		const int down_clear = std::max(art_h, held_room) + tooltip_style::cursor_art_gap;
		const int back_clear = held_room + tooltip_style::cursor_art_gap; // up / left of the tip: no cursor art there
		const overlay_bounds x_range =
			cursor_overlay_bounds(overlay_scale, ctx.mouse_x, layout.width, ctx.target.ui_width());
		const overlay_bounds y_range =
			cursor_overlay_bounds(overlay_scale, ctx.mouse_y, layout.height, dialog_view_height);
		int box_x = ctx.mouse_x + right_clear;
		int box_y = ctx.mouse_y + down_clear;
		if (box_x > x_range.high)
		{
			box_x = ctx.mouse_x - layout.width - back_clear;
		}
		if (box_y > y_range.high)
		{
			box_y = ctx.mouse_y - layout.height - back_clear;
		}
		box_x = std::clamp(box_x, x_range.low, x_range.high);
		box_y = std::clamp(box_y, y_range.low, y_range.high);
		draw_layout(target, layout, faces, box_x, box_y);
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
				render_item_tooltip(target, ctx, item, true);
				return;
			}
		}
	}

} // namespace hb::client
