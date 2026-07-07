#include "inventory_panel.h"

#include "asset_ids.h"
#include "content_cache.h"
#include "font.h"
#include "graphics_settings.h"
#include "item_catalog.h"
#include "item_text.h"
#include "item_ui_constants.h"
#include "screen.h"
#include "sprite.h"
#include "ui_colors.h"

#include "shared/game/item.h" // sex_can_wear (red restriction line)
#include "shared/game/pak.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <numeric>
#include <string>
#include <vector>

namespace hb::client
{
namespace
{

constexpr int view_height = 480; // the in-game UI view is 480 tall; its width fills the window

// placeholder for an item whose display_id the catalog cannot resolve (or whose pack icon is absent for the
// wearer): a small magenta square in the icon's place, so a missing display reads loudly instead of vanishing.
constexpr int missing_icon_size = 8;
constexpr color missing_icon_color{255, 0, 255, 255};

// hit detection extends this many pixels (Chebyshev) past the icon's solid silhouette, so small items are
// easier to grab (the user-requested margin); applied to the broad-phase rect gate and the pixel mask alike.
constexpr int item_hit_margin = 4;

// the largest stacking layer a raise can reach: pos_z rides the wire as a u8, so this caps the "raise to
// front" bump. Reaching it would need hundreds of grabs in one session; there the topmost items share the
// ceiling and the active-drag draw-order rule still keeps the grabbed one on top while it is held.
constexpr int item_pos_z_max = 255;

// a faint warm additive pass laid over the hovered / dragged item to brighten it (tint.a scales intensity).
constexpr color highlight_tint{255, 238, 190, 95};

// the item tooltip is deliberately minimal: a thin-bordered dark strip (no full panel chrome) with small
// text - a compact name and a smaller, lightly-greyed description (it is just flavour for now). Sizes are in
// logical pixels; the text is drawn scaled down from the body fonts so it stays crisp from a dense atlas.
constexpr float tooltip_name_scale = 0.82f;    // the name (white, bold)
constexpr float tooltip_stat_scale = 0.74f;    // the stat rows (type / subtype / material / equip)
constexpr float tooltip_desc_scale = 0.72f;    // the description, smallest + de-emphasised
constexpr int tooltip_pad_x = 8;               // horizontal inner padding
constexpr int tooltip_pad_y = 6;               // vertical inner padding (top + bottom)
constexpr int tooltip_section_gap = 4;         // gap between the name / stats / description blocks
constexpr int tooltip_stat_gap = 16;           // min gap between the type-subtype (left) and material (right)
constexpr int tooltip_desc_wrap = 170;         // description column width (logical display px)
constexpr int tooltip_max_content_width = 240; // overall content cap (logical display px)
constexpr int tooltip_cursor_offset = 16;      // offset from the cursor so the pointer never covers the text
constexpr int tooltip_corner_radius = 4;       // rounded-corner radius
constexpr color tooltip_fill_color{18, 16, 15, 230};      // ~90% opaque dark backing
constexpr color tooltip_border_color{150, 138, 116, 245}; // thin warm-grey rounded border
constexpr color tooltip_divider_color{96, 90, 78, 255};   // the rule between the stats and the description
constexpr color tooltip_name_color{245, 245, 245, 255};   // white item name
constexpr color tooltip_stat_color{200, 200, 205, 255};   // light grey item stats (type / material / equip)
constexpr color tooltip_effect_color{150, 210, 150, 255}; // soft green use-effect line (reads as beneficial)
constexpr color tooltip_restriction_color{224, 96, 84, 255}; // red: a restriction the current player VIOLATES
constexpr color tooltip_desc_color{162, 162, 165, 255};   // readable grey description (dark but legible)

float panel_scale(const screen_context& ctx)
{
	return std::clamp(ctx.graphics.ui_scale, min_ui_scale, max_ui_scale);
}

// Horizontal inset of a `radius`-px rounded corner at `row` rows in from the top/bottom edge (a quarter
// circle): 0 along the straight edges, growing to `radius` at the very corner.
int rounded_corner_inset(int row, int radius)
{
	const int up = radius - row; // vertical distance from the arc centre (1..radius)
	const double chord = std::sqrt(static_cast<double>(radius * radius - up * up));
	return radius - static_cast<int>(std::lround(chord));
}

// A filled rectangle with `radius`-px rounded corners (alpha-blended, like fill_rect): the straight middle
// band plus one inset 1px strip per corner row, top and bottom.
void fill_rounded_rect(renderer& target, const rect& area, int radius, const color& fill)
{
	const int r = std::clamp(radius, 0, std::min(area.width, area.height) / 2);
	if (r <= 0)
	{
		target.fill_rect(area, fill);
		return;
	}
	target.fill_rect(rect{area.x, area.y + r, area.width, area.height - 2 * r}, fill);
	for (int row = 0; row < r; ++row)
	{
		const int inset = rounded_corner_inset(row, r);
		const int strip = area.width - 2 * inset;
		if (strip <= 0)
		{
			continue;
		}
		target.fill_rect(rect{area.x + inset, area.y + row, strip, 1}, fill);
		target.fill_rect(rect{area.x + inset, area.y + area.height - 1 - row, strip, 1}, fill);
	}
}

// A 1px rounded-rectangle outline (drawn ON TOP of the fill, so the interior keeps its own opacity rather
// than stacking two translucent layers): the four straight edges plus the four corner arcs.
void stroke_rounded_rect(renderer& target, const rect& area, int radius, const color& line)
{
	const int r = std::clamp(radius, 0, std::min(area.width, area.height) / 2);
	target.fill_rect(rect{area.x + r, area.y, area.width - 2 * r, 1}, line);                   // top
	target.fill_rect(rect{area.x + r, area.y + area.height - 1, area.width - 2 * r, 1}, line); // bottom
	target.fill_rect(rect{area.x, area.y + r, 1, area.height - 2 * r}, line);                  // left
	target.fill_rect(rect{area.x + area.width - 1, area.y + r, 1, area.height - 2 * r}, line); // right
	for (int row = 0; row < r; ++row)
	{
		const int inset = rounded_corner_inset(row, r);
		const int prev = (row == 0) ? r : rounded_corner_inset(row - 1, r);
		const int seg = std::max(1, prev - inset); // the outline run exposed this row (>=1 keeps it connected)
		const int top_y = area.y + row;
		const int bot_y = area.y + area.height - 1 - row;
		target.fill_rect(rect{area.x + inset, top_y, seg, 1}, line);
		target.fill_rect(rect{area.x + inset, bot_y, seg, 1}, line);
		target.fill_rect(rect{area.x + area.width - inset - seg, top_y, seg, 1}, line);
		target.fill_rect(rect{area.x + area.width - inset - seg, bot_y, seg, 1}, line);
	}
}

// Draws the held item's tooltip - a minimal rounded strip (90% backing + 1px border, no panel chrome) - near
// the cursor in OUTPUT-readable logical space (not under the panel's UI scale), clamped to the UI view. The
// layout, top to bottom: the white name; a stats row with the type-subtype on the left and the material on
// the right; the equip slot; a thin divider; then the smaller, greyed description. Empty fields are skipped.
void draw_item_tooltip(renderer& target, screen_context& ctx, const panel_item& item)
{
	font& name_font = ctx.font_bold;
	font& stat_font = ctx.font_regular;
	font& body_font = ctx.font_regular;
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
	// server-authored text resolved through the content cache (docs/plans/cache-system.md): the item NAME and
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

	// anchor near the cursor, clamped to the UI view
	const int view_w = ctx.target.ui_width();
	const int box_x = std::clamp(ctx.mouse_x + tooltip_cursor_offset, 0, std::max(0, view_w - box_w));
	const int box_y = std::clamp(ctx.mouse_y + tooltip_cursor_offset, 0, std::max(0, view_height - box_h));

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

void inventory_panel::toggle()
{
	m_open = !m_open;
	m_dragging = false;
	m_drag_guid = 0;
	m_hover_guid = 0;
	if (m_open)
	{
		m_metrics_ready = false; // re-centre + re-size at the current UI scale each time it opens
	}
}

void inventory_panel::update(double step_seconds)
{
	if (m_double_click_timer > 0.0)
	{
		m_double_click_timer = std::max(0.0, m_double_click_timer - step_seconds);
	}
}

void inventory_panel::ensure_metrics(screen_context& ctx)
{
	if (m_metrics_ready)
	{
		return;
	}
	sprite& panel = ctx.ui_widgets[ui_widgets::inventory];
	const hb::shared::pak::sprite_frame frame = panel.get_frame(ui_widgets::inventory_background);
	m_panel.width = frame.logical_width();
	m_panel.height = frame.logical_height();
	const float scale = panel_scale(ctx);
	const int draw_w = static_cast<int>(static_cast<float>(m_panel.width) * scale);
	const int draw_h = static_cast<int>(static_cast<float>(m_panel.height) * scale);
	m_panel.x = (ctx.target.ui_width() - draw_w) / 2;
	m_panel.y = (view_height - draw_h) / 2;
	m_metrics_ready = true;
}

std::uint64_t inventory_panel::item_at(int screen_x, int screen_y, screen_context& ctx,
                                       std::span<const panel_item> items, int wearer_sex)
{
	if (items.empty())
	{
		return 0;
	}
	m_item_masks.ensure_loaded(ctx.asset_root / "sprites" / "item_atlases.pak");
	const float scale = panel_scale(ctx);
	// the cursor mapped into the panel's pre-scale logical space (the space items are positioned in)
	const int local_x = static_cast<int>(std::lround((screen_x - m_panel.x) / scale));
	const int local_y = static_cast<int>(std::lround((screen_y - m_panel.y) / scale));

	// front-to-back order: highest pos_z first; for equal layers, the later-drawn (higher index) is on top
	std::vector<std::size_t> order(items.size());
	std::iota(order.begin(), order.end(), static_cast<std::size_t>(0));
	std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b)
	          {
		          if (items[a].pos_z != items[b].pos_z)
		          {
			          return items[a].pos_z > items[b].pos_z;
		          }
		          return a > b;
	          });

	for (const std::size_t idx : order)
	{
		const panel_item& item = items[idx];
		const int rel_x = local_x - item.pos_x;
		const int rel_y = local_y - item.pos_y;
		const int frame = item_catalog::frame_for(item.display_id, wearer_sex, false);
		if (frame < 0)
		{
			// the magenta placeholder: hit it as a small rect (no silhouette to test) plus the margin
			if (rel_x >= -item_hit_margin && rel_x < missing_icon_size + item_hit_margin &&
			    rel_y >= -item_hit_margin && rel_y < missing_icon_size + item_hit_margin)
			{
				return item.guid;
			}
			continue;
		}
		int pivot_x = 0;
		int pivot_y = 0;
		int width = 0;
		int height = 0;
		if (!m_item_masks.frame_bounds(frame, pivot_x, pivot_y, width, height))
		{
			continue;
		}
		// broad-phase: skip the per-pixel test unless the cursor is inside the icon's rect (+ the margin)
		if (rel_x < pivot_x - item_hit_margin || rel_x >= pivot_x + width + item_hit_margin ||
		    rel_y < pivot_y - item_hit_margin || rel_y >= pivot_y + height + item_hit_margin)
		{
			continue;
		}
		if (m_item_masks.hit_test(frame, rel_x, rel_y, item_hit_margin))
		{
			return item.guid;
		}
	}
	return 0;
}

void inventory_panel::render(renderer& target, screen_context& ctx, std::span<const panel_item> items,
                             int wearer_sex)
{
	if (!m_open)
	{
		return;
	}
	ensure_metrics(ctx);
	sprite& panel = ctx.ui_widgets[ui_widgets::inventory];
	// scale about the panel's top-left so the logical origin stays the on-screen origin: the sprite grows
	// down-right with the UI scale and dragging stays a plain 1:1 screen translation.
	target.push_scale_about(panel_scale(ctx), m_panel.x, m_panel.y);
	panel.draw(target, ui_widgets::inventory_background, m_panel.x, m_panel.y);

	// draw items back-to-front (low pos_z first); the actively-dragged item draws last so it floats on top.
	// The hovered or dragged item gets a faint additive highlight pass over its icon.
	sprite& pack_icons = ctx.item_atlases[item_catalog::pack_atlas_sprite];
	const std::uint64_t active = (m_drag_guid != 0) ? m_drag_guid : m_hover_guid;
	std::vector<std::size_t> order(items.size());
	for (std::size_t i = 0; i < items.size(); ++i)
	{
		order[i] = i;
	}
	std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b)
	          {
		          const bool a_drag = m_drag_guid != 0 && items[a].guid == m_drag_guid;
		          const bool b_drag = m_drag_guid != 0 && items[b].guid == m_drag_guid;
		          if (a_drag != b_drag)
		          {
			          return !a_drag; // the dragged item sorts last (drawn on top)
		          }
		          if (items[a].pos_z != items[b].pos_z)
		          {
			          return items[a].pos_z < items[b].pos_z;
		          }
		          return a < b;
	          });

	for (const std::size_t idx : order)
	{
		const panel_item& item = items[idx];
		const int x = m_panel.x + item.pos_x;
		const int y = m_panel.y + item.pos_y;
		const int frame = item_catalog::frame_for(item.display_id, wearer_sex, false);
		if (frame < 0)
		{
			target.fill_rect(rect{x, y, missing_icon_size, missing_icon_size}, missing_icon_color);
			continue;
		}
		if (item.max_durability > 0 && item.current_durability == 0)
		{
			// broken: the icon reads red until a blacksmith repairs it (equip/use are blocked meanwhile)
			pack_icons.draw_tinted(target, static_cast<std::size_t>(frame), x, y, ui_colors::item_broken_tint);
		}
		else
		{
			pack_icons.draw(target, static_cast<std::size_t>(frame), x, y);
		}
		if (active != 0 && item.guid == active)
		{
			pack_icons.draw_tinted_additive(target, static_cast<std::size_t>(frame), x, y, highlight_tint);
		}
	}
	target.pop_scale();

	// the tooltip is a readable overlay drawn OUTSIDE the panel scale, shown only while an item is held
	if (m_drag_guid != 0)
	{
		for (const panel_item& item : items)
		{
			if (item.guid == m_drag_guid)
			{
				draw_item_tooltip(target, ctx, item);
				break;
			}
		}
	}
}

#ifdef DEF_CLAUDE_TESTING
void inventory_panel::demo_grab_first(screen_context& ctx, std::span<const panel_item> items, int wearer_sex,
                                      int& out_cursor_x, int& out_cursor_y)
{
	if (!m_open || items.empty())
	{
		return;
	}
	ensure_metrics(ctx);
	m_item_masks.ensure_loaded(ctx.asset_root / "sprites" / "item_atlases.pak");
	const panel_item& item = items.front();
	const float scale = panel_scale(ctx);
	int pivot_x = 0;
	int pivot_y = 0;
	int width = missing_icon_size;
	int height = missing_icon_size;
	static_cast<void>(m_item_masks.frame_bounds(item_catalog::frame_for(item.display_id, wearer_sex, false),
	                                             pivot_x, pivot_y, width, height));
	// the icon's centre in panel-relative logical space, then mapped to the on-screen point via the scale
	const float centre_x = static_cast<float>(item.pos_x + pivot_x) + static_cast<float>(width) / 2.0f;
	const float centre_y = static_cast<float>(item.pos_y + pivot_y) + static_cast<float>(height) / 2.0f;
	out_cursor_x = m_panel.x + static_cast<int>(std::lround(centre_x * scale));
	out_cursor_y = m_panel.y + static_cast<int>(std::lround(centre_y * scale));
	// grab it as a left-press would: shows its highlight + tooltip, with a centred grab offset
	m_drag_guid = item.guid;
	m_hover_guid = item.guid;
	m_item_drag_dx = static_cast<int>(std::lround(centre_x)) - item.pos_x;
	m_item_drag_dy = static_cast<int>(std::lround(centre_y)) - item.pos_y;
	m_drag_origin_x = item.pos_x;
	m_drag_origin_y = item.pos_y;
	m_drag_origin_z = item.pos_z;
	m_item_moved = false;
	m_item_raised = false;
}
#endif

bool inventory_panel::handle_event(const event& incoming, screen_context& ctx, std::span<panel_item> items,
                                   int wearer_sex, panel_item_move& out_move)
{
	if (!m_open)
	{
		return false;
	}
	ensure_metrics(ctx);
	const float scale = panel_scale(ctx);
	const rect on_screen{m_panel.x, m_panel.y, static_cast<int>(static_cast<float>(m_panel.width) * scale),
	                     static_cast<int>(static_cast<float>(m_panel.height) * scale)};
	switch (incoming.type)
	{
	case event_type::mouse_button_down:
		if (!on_screen.contains(incoming.x, incoming.y))
		{
			return false; // a click off the panel falls through to the HUD / world
		}
		if (incoming.button == mouse_button::right)
		{
			m_open = false; // right-click closes, the same as a close button would
			m_dragging = false;
			m_drag_guid = 0;
			return true;
		}
		if (incoming.button == mouse_button::left)
		{
			const std::uint64_t hit = item_at(incoming.x, incoming.y, ctx, items, wearer_sex);
			if (hit != 0)
			{
				// a second quick press on the same item (a double-click) equips it - no drag this press
				const bool double_click = m_double_click_timer > 0.0 && m_double_click_guid == hit &&
				                          std::abs(incoming.x - m_double_click_x) <= item_double_click_slop &&
				                          std::abs(incoming.y - m_double_click_y) <= item_double_click_slop;
				if (double_click)
				{
					m_double_click_timer = 0.0;
					for (const panel_item& item : items)
					{
						if (item.guid == hit && item.equip_position != 0)
						{
							out_move.equip_guid = hit; // the owner sends the equip request
							break;
						}
					}
					m_drag_guid = 0; // do not also start a drag from this press
					return true;
				}
				m_double_click_timer = item_double_click_window;
				m_double_click_guid = hit;
				m_double_click_x = incoming.x;
				m_double_click_y = incoming.y;
				// grab the item: record the cursor's offset within it (logical) + its origin (to snap back
				// if dropped off the panel), in panel space
				m_drag_guid = hit;
				m_hover_guid = hit;
				m_item_moved = false;
				m_item_raised = false;
				const int local_x = static_cast<int>(std::lround((incoming.x - m_panel.x) / scale));
				const int local_y = static_cast<int>(std::lround((incoming.y - m_panel.y) / scale));
				// the highest layer among the OTHER items, so a grab can raise this one strictly above them
				int max_other_z = 0;
				panel_item* grabbed = nullptr;
				for (panel_item& item : items)
				{
					if (item.guid == hit)
					{
						grabbed = &item;
					}
					else
					{
						max_other_z = std::max(max_other_z, item.pos_z);
					}
				}
				if (grabbed != nullptr)
				{
					m_item_drag_dx = local_x - grabbed->pos_x;
					m_item_drag_dy = local_y - grabbed->pos_y;
					m_drag_origin_x = grabbed->pos_x;
					m_drag_origin_y = grabbed->pos_y;
					m_drag_origin_z = grabbed->pos_z;
					// raise it to the front so it STAYS on top after release (the bug was that it only rode on
					// top while held, then fell back); skip when it is already strictly the topmost item
					const int target_z = std::min(max_other_z + 1, item_pos_z_max);
					if (grabbed->pos_z < target_z)
					{
						grabbed->pos_z = target_z;
						m_item_raised = true;
					}
				}
				return true;
			}
			// no item under the cursor: drag the whole window (the original behaviour)
			m_dragging = true;
			m_drag_dx = incoming.x - m_panel.x;
			m_drag_dy = incoming.y - m_panel.y;
		}
		return true; // consume any press on the panel so it never reaches the world
	case event_type::mouse_move:
		if (m_drag_guid != 0)
		{
			panel_item* dragged = nullptr;
			for (panel_item& item : items)
			{
				if (item.guid == m_drag_guid)
				{
					dragged = &item;
					break;
				}
			}
			if (dragged != nullptr)
			{
				// the icon tracks the cursor freely - NOT clamped to the panel - so it can be dragged out of
				// the bag (a drop off the panel snaps it back on release; ground/other-container drops later)
				const int local_x = static_cast<int>(std::lround((incoming.x - m_panel.x) / scale));
				const int local_y = static_cast<int>(std::lround((incoming.y - m_panel.y) / scale));
				const int new_x = local_x - m_item_drag_dx;
				const int new_y = local_y - m_item_drag_dy;
				if (dragged->pos_x != new_x || dragged->pos_y != new_y)
				{
					dragged->pos_x = new_x;
					dragged->pos_y = new_y;
					m_item_moved = true;
				}
			}
			return true;
		}
		if (m_dragging)
		{
			m_panel.x = incoming.x - m_drag_dx;
			m_panel.y = incoming.y - m_drag_dy;
			return true;
		}
		// plain hover: refresh the highlighted item (broad-phase gated inside item_at). Never consumed.
		m_hover_guid =
			on_screen.contains(incoming.x, incoming.y) ? item_at(incoming.x, incoming.y, ctx, items, wearer_sex) : 0;
		return false;
	case event_type::mouse_button_up:
		if (m_drag_guid != 0 && incoming.button == mouse_button::left)
		{
			// dropped ON the panel -> keep + persist the new spot; dropped OFF it -> snap back to the origin
			// (there is no ground / other-container drop target yet). The server is told ONLY here, on
			// release - never during the drag.
			const bool on_panel = on_screen.contains(incoming.x, incoming.y);
			for (panel_item& item : items)
			{
				if (item.guid != m_drag_guid)
				{
					continue;
				}
				// persist a drop on the panel whenever it changed the item - its position OR its layer (a pure
				// click that only raised it to the front still has to be saved, or it falls back next session)
				if (on_panel && (m_item_moved || m_item_raised))
				{
					out_move.committed = true;
					out_move.guid = item.guid;
					out_move.pos_x = item.pos_x;
					out_move.pos_y = item.pos_y;
					out_move.pos_z = item.pos_z;
				}
				else if (!on_panel)
				{
					item.pos_x = m_drag_origin_x;
					item.pos_y = m_drag_origin_y;
					item.pos_z = m_drag_origin_z; // undo the grab's raise too, since the drop is rejected
				}
				break;
			}
			m_drag_guid = 0;
			m_item_moved = false;
			m_item_raised = false;
			return true;
		}
		if (m_dragging && incoming.button == mouse_button::left)
		{
			m_dragging = false;
			return true;
		}
		return false;
	default:
		return false;
	}
}

} // namespace hb::client
