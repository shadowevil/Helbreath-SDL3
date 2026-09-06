#include "inventory_panel.h"

#include "content_box.h" // fill_rounded_rect / stroke_rounded_rect (the shared tooltip chrome)
#include "content_cache.h"
#include "font.h"
#include "font_cache.h"
#include "item_text.h"
#include "screen.h"

#include "shared/game/item.h" // sex_can_wear (red restriction line)

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

namespace hb::client
{
namespace
{

constexpr int view_height = 480; // the in-game UI view is 480 tall; its width fills the window

// the item tooltip is deliberately minimal: a thin-bordered dark strip (no full panel chrome) with compact
// text - the name, a stat block, and a smaller, lightly-greyed description. Sizes are in logical pixels; the
// text is drawn at a post-scale off the body fonts, each baked at exactly that density (bind_tooltip_fonts),
// so a post-scale above or below 1.0 is equally crisp - it is the atlas density that decides sharpness here,
// not the direction of the scale.

// The whole tooltip is enlarged by this factor: the original metrics were hard to read at 100% UI scale.
// EVERY metric that defines the content box moves together - the three text post-scales AND the paddings,
// gaps and column widths - so the block grows uniformly. Scaling only the text would leave the description
// wrapping in an unchanged column, which makes the tooltip taller and narrower rather than more readable.
// The two survivors are called out at their own lines below.
constexpr float tooltip_readability_scale = 1.25f;
constexpr float tooltip_metric_rounding = 0.5f; // round-to-nearest for the integer metrics below

// The integer metrics are enlarged at COMPILE time (every result below is a constant), so the enlargement
// costs nothing per frame and the base value each one came from stays readable in the source.
constexpr int enlarged_metric(int base)
{
	return static_cast<int>(static_cast<float>(base) * tooltip_readability_scale + tooltip_metric_rounding);
}

constexpr float tooltip_name_scale = 0.82f * tooltip_readability_scale; // the name (white, bold): 1.025
constexpr float tooltip_stat_scale = 0.74f * tooltip_readability_scale; // the stat rows: 0.925
constexpr float tooltip_desc_scale = 0.72f * tooltip_readability_scale; // the description, smallest: 0.90
constexpr int tooltip_pad_x = enlarged_metric(8);               // horizontal inner padding: 10
constexpr int tooltip_pad_y = enlarged_metric(6);               // vertical inner padding (top + bottom): 8
constexpr int tooltip_section_gap = enlarged_metric(4);         // gap between name / stats / description: 5
constexpr int tooltip_stat_gap = enlarged_metric(16);           // min gap type-subtype (left) to material (right): 20
constexpr int tooltip_desc_wrap = enlarged_metric(170);         // description column width (logical display px): 213
constexpr int tooltip_max_content_width = enlarged_metric(240); // overall content cap (logical display px): 300
// NOT enlarged: this is the clearance the CURSOR needs, not a property of the tooltip. Growing it would
// push the box further from the pointer for no reason and clamp it against the view edge sooner.
constexpr int tooltip_cursor_offset = 16; // offset from the cursor so the pointer never covers the text
// NOT enlarged: the radius is chrome, so moving it changes the LOOK rather than the size, and it is the
// same 4 the settings hint tooltip rounds its identical backing by (content_box.cpp).
constexpr int tooltip_corner_radius = 4; // rounded-corner radius
constexpr color tooltip_fill_color{18, 16, 15, 230};      // ~90% opaque dark backing
constexpr color tooltip_border_color{150, 138, 116, 245}; // thin warm-grey rounded border
constexpr color tooltip_divider_color{96, 90, 78, 255};   // the rule between the stats and the description
constexpr color tooltip_name_color{245, 245, 245, 255};   // white item name
constexpr color tooltip_stat_color{200, 200, 205, 255};   // light grey item stats (type / material / equip)
constexpr color tooltip_effect_color{150, 210, 150, 255}; // soft green use-effect line (reads as beneficial)
constexpr color tooltip_restriction_color{224, 96, 84, 255}; // red: a restriction the current player VIOLATES
constexpr color tooltip_desc_color{162, 162, 165, 255};   // readable grey description (dark but legible)

// the rounded chrome (fill_rounded_rect / stroke_rounded_rect) is the SHARED kit helper in content_box.h -
// the settings hint tooltip draws the same backing, so it lives in one place rather than per surface

// The three text atlases the tooltip draws with - the same faces and logical sizes as the pinned screen
// bindings, but each baked at the density its rows are ACTUALLY drawn at.
struct tooltip_fonts
{
	font& name;
	font& stat;
	font& desc;
};

// Binds the three, each at the dialog UI scale times that block's own post-scale. A glyph atlas is
// NEAREST-sampled, so text is only crisp where the bake density equals the draw density: these rows are
// drawn inside the UI-scale scope AND then post-scaled by draw_text_scaled, so their true draw density is
// the product - a density no pinned binding covers, and one nothing has ever baked for them before.
//
// The logical HEIGHT stays whatever the pinned faces use (asked of them rather than restated), and the
// post-scales stay on the draw calls, so every measurement below is unchanged: font_cache reports metrics
// in LOGICAL units and a TrueType advance is exactly linear in the bake size, so the same face at the same
// logical height measures the same at any density. Only sharpness moves.
//
// Bound in TWO passes deliberately. font_cache::at hands back a reference that only a LATER lookup which
// misses (and evicts) could invalidate; the first pass bakes anything missing, so the second pass is all
// hits, and a hit never inserts. (Even the first pass is safe - max_lazy_font_atlases is far above the
// three sizes in flight and eviction takes the COLDEST entry - but the second pass makes it structural
// rather than a fact about the cap.) Nothing here outlives this draw, per font_cache.h.
tooltip_fonts bind_tooltip_fonts(screen_context& ctx, float ui_scale)
{
	const float name_height = ctx.font_bold.get_pixel_height();
	const float body_height = ctx.font_regular.get_pixel_height();
	static_cast<void>(ctx.fonts.at(font_face::body_bold, name_height, ui_scale * tooltip_name_scale));
	static_cast<void>(ctx.fonts.at(font_face::body, body_height, ui_scale * tooltip_stat_scale));
	static_cast<void>(ctx.fonts.at(font_face::body, body_height, ui_scale * tooltip_desc_scale));
	return tooltip_fonts{ctx.fonts.at(font_face::body_bold, name_height, ui_scale * tooltip_name_scale),
	                     ctx.fonts.at(font_face::body, body_height, ui_scale * tooltip_stat_scale),
	                     ctx.fonts.at(font_face::body, body_height, ui_scale * tooltip_desc_scale)};
}

// Draws the held item's tooltip - a minimal rounded strip (90% backing + 1px border, no panel chrome) - at
// the cursor, clamped to the UI view. The manager draws this pass inside the owning window's UI scale about
// the cursor, so the tooltip matches the window it came from. The layout, top to bottom: the white name; a
// stats row with the type-subtype on the left and the material on the right; the equip slot; a thin divider;
// then the smaller, greyed description. Empty fields are skipped.
void draw_item_tooltip(renderer& target, screen_context& ctx, const panel_item& item)
{
	const float overlay_scale = target.active_ui_scale();
	const tooltip_fonts faces = bind_tooltip_fonts(ctx, overlay_scale);
	font& name_font = faces.name;
	font& stat_font = faces.stat;
	font& body_font = faces.desc;
	const auto scaled_w = [](font& f, std::string_view text, float scale)
	{ return static_cast<int>(std::lround(static_cast<float>(f.measure_text(text)) * scale)); };
	const auto scaled_h = [](font& f, float scale)
	{ return static_cast<int>(std::lround(static_cast<float>(f.get_line_height()) * scale)); };

	// localized stat strings (empty when the code is none/unknown); "type - subtype" collapses to whichever
	// it has
	const std::string type_str = item_text::type_name(item.item_type);
	const std::string sub_str = item_text::sub_type_name(item.item_sub_type);
	const std::string material_str = item_text::material_name(item.material_type);
	const std::string equip_str = item_text::equip_position_name(item.equip_position);
	// server-authored text resolved through the content cache (design/plans/partial/cache-system.md): the item NAME and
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
	const int desc_wrap_width = static_cast<int>(static_cast<float>(tooltip_desc_wrap) / tooltip_desc_scale);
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
	const int name_w = has_name ? scaled_w(name_font, display_name, tooltip_name_scale) : 0;
	const int type_line_w = scaled_w(stat_font, type_line, tooltip_stat_scale);
	const int material_w = scaled_w(stat_font, material_str, tooltip_stat_scale);
	int stat_row_w = type_line.empty() ? material_w : type_line_w;
	if (!type_line.empty() && !material_str.empty())
	{
		stat_row_w = type_line_w + tooltip_stat_gap + material_w;
	}
	const int equip_w = scaled_w(stat_font, equip_str, tooltip_stat_scale);
	const int effect_w = scaled_w(stat_font, effect_str, tooltip_stat_scale);
	const int damage_w = scaled_w(stat_font, damage_str, tooltip_stat_scale);
	const int defense_w = scaled_w(stat_font, defense_str, tooltip_stat_scale);
	const int durability_w = scaled_w(stat_font, durability_str, tooltip_stat_scale);
	const int gender_w = scaled_w(stat_font, gender_str, tooltip_stat_scale);
	const int qty_w = scaled_w(stat_font, qty_str, tooltip_stat_scale);
	int desc_w = 0;
	for (const std::string& line : lines)
	{
		desc_w = std::max(desc_w, scaled_w(body_font, line, tooltip_desc_scale));
	}
	const int content_w = std::min(std::max({name_w, stat_row_w, equip_w, effect_w, damage_w, defense_w,
	                                         durability_w, gender_w, desc_w, qty_w}),
	                               tooltip_max_content_width);

	const int name_h = scaled_h(name_font, tooltip_name_scale);
	const int stat_h = scaled_h(stat_font, tooltip_stat_scale);
	const int line_h = scaled_h(body_font, tooltip_desc_scale);

	int box_h = tooltip_pad_y;
	if (has_name)
	{
		box_h += name_h;
	}
	if (has_stats)
	{
		box_h += (has_name ? tooltip_section_gap : 0) + (has_stat_row ? stat_h : 0) + (has_equip ? stat_h : 0) +
		         (has_damage ? stat_h : 0) + (has_defense ? stat_h : 0) + (has_durability ? stat_h : 0) +
		         (has_gender ? stat_h : 0) + (has_effect ? stat_h : 0);
	}
	if (has_desc)
	{
		box_h += 2 * tooltip_section_gap + 1 + static_cast<int>(lines.size()) * line_h; // gap + divider + gap
	}
	if (has_qty)
	{
		box_h += tooltip_section_gap + stat_h; // a gap, then the right-aligned stack-size line
	}
	box_h += tooltip_pad_y;
	const int box_w = content_w + 2 * tooltip_pad_x;

	// anchor near the cursor, clamped to the UI view. The bounds are the pre-image of the view under the
	// active scale-about-cursor scope (see cursor_overlay_bounds), so the box reaches the real screen edge
	// instead of stopping (1 - scale) x (distance from the cursor) short of it.
	const overlay_bounds x_range =
		cursor_overlay_bounds(overlay_scale, ctx.mouse_x, box_w, ctx.target.ui_width());
	const overlay_bounds y_range = cursor_overlay_bounds(overlay_scale, ctx.mouse_y, box_h, view_height);
	const int box_x = std::clamp(ctx.mouse_x + tooltip_cursor_offset, x_range.low, x_range.high);
	const int box_y = std::clamp(ctx.mouse_y + tooltip_cursor_offset, y_range.low, y_range.high);

	// minimal rounded chrome: a 90%-opaque backing under a 1px rounded border (no content-box panel)
	const rect box{box_x, box_y, box_w, box_h};
	fill_rounded_rect(target, box, tooltip_corner_radius, tooltip_fill_color);
	stroke_rounded_rect(target, box, tooltip_corner_radius, tooltip_border_color);

	const int text_x = box_x + tooltip_pad_x; // the shared left edge for the name and every left-aligned row
	int y = box_y + tooltip_pad_y;
	if (has_name)
	{
		name_font.draw_text_scaled(target, display_name, static_cast<float>(text_x), static_cast<float>(y),
		                           tooltip_name_scale, tooltip_name_color);
		y += name_h;
	}
	if (has_stats)
	{
		y += has_name ? tooltip_section_gap : 0;
		if (has_stat_row)
		{
			if (!type_line.empty())
			{
				stat_font.draw_text_scaled(target, type_line, static_cast<float>(text_x), static_cast<float>(y),
				                           tooltip_stat_scale, tooltip_stat_color);
			}
			if (!material_str.empty())
			{
				const int material_x = box_x + box_w - tooltip_pad_x - material_w; // right-aligned
				stat_font.draw_text_scaled(target, material_str, static_cast<float>(material_x),
				                           static_cast<float>(y), tooltip_stat_scale, tooltip_stat_color);
			}
			y += stat_h;
		}
		if (has_equip)
		{
			stat_font.draw_text_scaled(target, equip_str, static_cast<float>(text_x), static_cast<float>(y),
			                           tooltip_stat_scale, tooltip_stat_color);
			y += stat_h;
		}
		if (has_damage)
		{
			stat_font.draw_text_scaled(target, damage_str, static_cast<float>(text_x), static_cast<float>(y),
			                           tooltip_stat_scale, tooltip_stat_color);
			y += stat_h;
		}
		if (has_defense)
		{
			stat_font.draw_text_scaled(target, defense_str, static_cast<float>(text_x), static_cast<float>(y),
			                           tooltip_stat_scale, tooltip_stat_color);
			y += stat_h;
		}
		if (has_durability)
		{
			// red when broken (0): the item is unusable until repaired at a blacksmith
			stat_font.draw_text_scaled(target, durability_str, static_cast<float>(text_x), static_cast<float>(y),
			                           tooltip_stat_scale,
			                           item_broken ? tooltip_restriction_color : tooltip_stat_color);
			y += stat_h;
		}
		if (has_gender)
		{
			// draw the restriction RED when the current player cannot wear it (a sex the player is not), so an
			// un-equippable garment reads as blocked; normal stat color when the player matches (or sex unknown).
			const bool blocked = ctx.wearer_sex >= 0 &&
			                     !hb::shared::game::sex_can_wear(item.sex_restriction, ctx.wearer_sex);
			stat_font.draw_text_scaled(target, gender_str, static_cast<float>(text_x), static_cast<float>(y),
			                           tooltip_stat_scale, blocked ? tooltip_restriction_color : tooltip_stat_color);
			y += stat_h;
		}
		if (has_effect)
		{
			stat_font.draw_text_scaled(target, effect_str, static_cast<float>(text_x), static_cast<float>(y),
			                           tooltip_stat_scale, tooltip_effect_color);
			y += stat_h;
		}
	}
	if (has_desc)
	{
		y += tooltip_section_gap;
		target.fill_rect(rect{text_x, y, box_w - 2 * tooltip_pad_x, 1}, tooltip_divider_color);
		y += 1 + tooltip_section_gap;
		for (const std::string& line : lines)
		{
			body_font.draw_text_scaled(target, line, static_cast<float>(text_x), static_cast<float>(y),
			                           tooltip_desc_scale, tooltip_desc_color);
			y += line_h;
		}
	}
	if (has_qty)
	{
		// the stack size, right-aligned at the very bottom (below the description), like the material stat
		y += tooltip_section_gap;
		const int qty_x = box_x + box_w - tooltip_pad_x - qty_w;
		stat_font.draw_text_scaled(target, qty_str, static_cast<float>(qty_x), static_cast<float>(y),
		                           tooltip_stat_scale, tooltip_stat_color);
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
