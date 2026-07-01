#include "character_sheet_dialog.h"

#include "appearance_colors.h"
#include "asset_ids.h"
#include "item_catalog.h"
#include "lang.h"
#include "screen.h"
#include "sprite.h"
#include "ui_colors.h"

#include "shared/game/item.h"

#include <algorithm>
#include <cstdlib>
#include <format>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace hb::client
{
namespace
{

namespace game = hb::shared::game;

constexpr int slot_size = 28; // square equip slot (uniform, no caption)
constexpr int box_inset = 8;  // inner padding inside a bordered box

constexpr color slot_fill{24, 22, 20, 235};
constexpr color slot_border{116, 106, 88, 255};
constexpr color weapon_slot_border{150, 120, 84, 255};
constexpr color slot_hover_overlay{255, 240, 210, 55}; // a faint warm wash over the hovered slot
constexpr color box_border{96, 88, 74, 255};
constexpr color box_fill{18, 17, 15, 90};
constexpr color stat_box_fill{28, 26, 23, 235};

constexpr color subtitle_color{176, 166, 146, 255};
constexpr color location_color{158, 168, 150, 255};
constexpr color name_color{238, 224, 188, 255};
constexpr color status_shadow{16, 16, 18, 255};
constexpr color stat_label_color{188, 180, 160, 255};
constexpr color stat_value_color{238, 234, 224, 255};

constexpr int stat_row_h = 15;

// the on-doll equip overlay anchor table (1999 client). Indexed by equip_position 1..12; overlays anchor
// off the doll reference point (171,290).
struct slot_anchor
{
	int male_x, male_y, female_x, female_y;
};
constexpr slot_anchor doll_anchors[13] = {
	{171, 290, 171, 290}, {72, 135, 72, 139},  {171, 290, 171, 290}, {171, 290, 171, 290},
	{171, 290, 171, 290}, {171, 290, 171, 290}, {35, 120, 35, 120},   {90, 170, 84, 175},
	{57, 186, 60, 191},   {57, 186, 60, 191},   {32, 193, 32, 193},   {98, 182, 98, 182},
	{41, 137, 45, 143},
};
constexpr int doll_ref_x = 171;
constexpr int doll_ref_y = 290;

struct stat_row
{
	std::string_view label;
	std::string value;
};
struct stat_category
{
	std::string_view label;
	std::vector<stat_row> rows;
};

// the selectable stat categories, built from the live values the client actually has. Attributes and
// damage/defense are intentionally omitted - there is no stat or player-defense system yet, so showing them
// would be placeholder text. Either column's dropdown picks a category (two visible at a time).
std::vector<stat_category> all_categories(const character_sheet_dialog::sheet_stats& s)
{
	const auto over = [](std::uint64_t a, std::uint64_t b) { return std::format("{} / {}", a, b); };
	return {
		{lang::get("charsheet.general"),
		 {{lang::get("charsheet.level"), std::format("{}", s.level)},
		  {lang::get("charsheet.exp"),
		   s.exp_next > 0 ? over(s.exp, s.exp_next) : std::format("{}", s.exp)}}},
		{lang::get("charsheet.vitals"),
		 {{lang::get("charsheet.hp"), over(static_cast<std::uint64_t>(s.hp), static_cast<std::uint64_t>(s.max_hp))},
		  {lang::get("charsheet.mp"), over(static_cast<std::uint64_t>(s.mp), static_cast<std::uint64_t>(s.max_mp))},
		  {lang::get("charsheet.sp"), over(static_cast<std::uint64_t>(s.sp), static_cast<std::uint64_t>(s.max_sp))}}},
	};
}

int category_content_height(const stat_category& cat)
{
	return static_cast<int>(cat.rows.size()) * stat_row_h + 8;
}

void stroke_rect(renderer& target, const rect& area, const color& line)
{
	target.fill_rect(rect{area.x, area.y, area.width, 1}, line);
	target.fill_rect(rect{area.x, area.y + area.height - 1, area.width, 1}, line);
	target.fill_rect(rect{area.x, area.y, 1, area.height}, line);
	target.fill_rect(rect{area.x + area.width - 1, area.y, 1, area.height}, line);
}

void draw_stat_line(renderer& target, font& f, int left_x, int right_x, int y, std::string_view label,
                    std::string_view value)
{
	f.draw_text_shadowed(target, label, left_x, y, stat_label_color, status_shadow);
	f.draw_text_shadowed(target, value, right_x - f.measure_text(value), y, stat_value_color, status_shadow);
}

} // namespace

character_sheet_dialog::character_sheet_dialog()
	: closable_dialog(dialog_id::character_sheet, std::string(lang::get("charsheet.title")), dialog_tier::normal),
	  m_doll("sheet_doll")
{
	set_size(268, 392);
}

void character_sheet_dialog::set_items(std::span<const panel_item> items)
{
	m_items.assign(items.begin(), items.end());
}

std::vector<std::string> character_sheet_dialog::tab_labels() const
{
	return {std::string(lang::get("charsheet.tab.character"))};
}

void character_sheet_dialog::ensure_stats_init()
{
	if (m_stats_init)
	{
		return;
	}
	std::vector<std::string> names;
	for (const stat_category& cat : all_categories(m_stats))
	{
		names.emplace_back(cat.label);
	}
	m_cat_left.set_options(names);
	m_cat_right.set_options(names);
	m_cat_left.set_selected(0);  // General
	m_cat_right.set_selected(1); // Vitals
	m_stats_init = true;
}

void character_sheet_dialog::ensure_doll(screen_context& ctx)
{
	const int sex = m_look.sex % game::appearance_sex_count;
	if (m_doll_sex == sex && m_doll.slot_count() != 0)
	{
		return;
	}
	const std::filesystem::path sprites = ctx.asset_root / "sprites";
	m_doll.clear();
	static_cast<void>(m_doll.load_pak(ctx.target,
	                                  sprites / std::format("equip_doll_{}.pak", sex == 1 ? "female" : "male")));
	m_doll_sex = sex;
}

const panel_item* character_sheet_dialog::equipped_in(int equip_position) const
{
	for (const panel_item& item : m_items)
	{
		if (item.location == static_cast<int>(game::item_location::equipped) &&
		    item.equip_position == equip_position)
		{
			return &item;
		}
	}
	return nullptr;
}

int character_sheet_dialog::equip_overlay_pos(const panel_item& item, int sex, int anchor_x, int anchor_y,
                                              int& draw_x, int& draw_y) const
{
	if (item.location != static_cast<int>(game::item_location::equipped))
	{
		return -1;
	}
	const int pos = item.equip_position;
	if (pos < 1 || pos >= static_cast<int>(std::size(doll_anchors)))
	{
		return -1;
	}
	const int frame = item_catalog::frame_for(item.display_id, sex, true);
	if (frame < 0)
	{
		return -1;
	}
	const slot_anchor& a = doll_anchors[pos];
	draw_x = anchor_x + (sex == 1 ? a.female_x : a.male_x) - doll_ref_x;
	draw_y = anchor_y + (sex == 1 ? a.female_y : a.male_y) - doll_ref_y;
	return frame;
}

std::uint64_t character_sheet_dialog::doll_item_at(int local_x, int local_y, screen_context& ctx) const
{
	// the worn item whose on-doll overlay the point lands on - a bounding-box test against each equip frame,
	// positioned exactly as draw_doll places it. The equipped pieces overlap on the body, so the FRONT-most
	// (last-drawn) match wins; the equip slots give the pixel-precise per-item grab.
	const int sex = m_look.sex % game::appearance_sex_count;
	sprite& equip = ctx.item_atlases[item_catalog::equip_atlas_sprite];
	std::uint64_t hit = 0;
	for (const panel_item& item : m_items)
	{
		int draw_x = 0;
		int draw_y = 0;
		const int frame = equip_overlay_pos(item, sex, m_doll_anchor_x, m_doll_anchor_y, draw_x, draw_y);
		if (frame < 0)
		{
			continue;
		}
		// sprite::draw places the content at (draw_pos + frame pivot), so the hit box must add the pivot too -
		// equip frames carry large pivots, so without this the grab box sits tens of px off the drawn art.
		const hb::shared::pak::sprite_frame f = equip.get_frame(static_cast<std::size_t>(frame));
		const rect box{draw_x + f.pivot_x, draw_y + f.pivot_y, f.logical_width(), f.logical_height()};
		if (box.contains(local_x, local_y))
		{
			hit = item.guid; // keep going: the last match is the front-most drawn
		}
	}
	return hit;
}

std::uint64_t character_sheet_dialog::worn_item_at(int local_x, int local_y, screen_context& ctx) const
{
	// a press on an equipped slot grabs that slot's item (an empty slot is not a source); otherwise the doll.
	for (const slot_rect& s : m_slot_rects)
	{
		if (s.area.contains(local_x, local_y))
		{
			const panel_item* worn = equipped_in(s.equip_position);
			return worn != nullptr ? worn->guid : 0;
		}
	}
	return doll_item_at(local_x, local_y, ctx);
}

void character_sheet_dialog::begin_equip_drag(std::uint64_t guid, screen_context& ctx)
{
	const panel_item* worn = nullptr;
	for (const panel_item& item : m_items)
	{
		if (item.guid == guid)
		{
			worn = &item;
			break;
		}
	}
	const int sex = m_look.sex % game::appearance_sex_count;
	const int pack_frame = worn != nullptr ? item_catalog::frame_for(worn->display_id, sex, false) : -1; // the PACK icon floats
	if (worn == nullptr || pack_frame < 0)
	{
		m_armed_guid = 0;
		return;
	}
	drag_payload payload;
	payload.guid = worn->guid;
	payload.display_id = worn->display_id;
	payload.pack_frame = pack_frame;
	payload.equip_position = worn->equip_position;
	payload.source_kind = drag_source_kind::equip_slot;
	payload.source_dialog_id = id();
	// centre the floating icon on the cursor (a worn item is not grabbed at a free-float offset like a bag item).
	// The broker draws pack.draw(frame, cursor - grab), and draw adds the frame pivot, so the grab offset must
	// include the pivot for the icon CENTRE (not its frame origin) to sit under the cursor.
	const hb::shared::pak::sprite_frame f =
		ctx.item_atlases[item_catalog::pack_atlas_sprite].get_frame(static_cast<std::size_t>(pack_frame));
	begin_item_drag(payload, f.logical_width() / 2 + f.pivot_x, f.logical_height() / 2 + f.pivot_y);
	m_drag_guid = guid;
	m_armed_guid = 0;
	m_hover_slot = -1; // no stale hover wash while the item is in flight
}

void character_sheet_dialog::cancel_drag()
{
	m_drag_guid = 0;
	m_armed_guid = 0;
}

bool character_sheet_dialog::can_accept_drop(const drag_payload& payload, int /*local_x*/, int /*local_y*/) const
{
	// a bag item dragged onto the Character window equips it (the broker has already confirmed the cursor is
	// over this panel). Only equippable items qualify; an equip-slot drag (an unequip) is not for us.
	return payload.source_kind == drag_source_kind::bag_slot && payload.equip_position != 0;
}

bool character_sheet_dialog::accept_drop(const drag_payload& payload, int /*local_x*/, int /*local_y*/,
                                         screen_context& /*ctx*/)
{
	if (m_on_equip)
	{
		m_on_equip(payload.guid); // the server resolves the slot from the item definition + resnapshots
		return true;
	}
	return false;
}

character_sheet_dialog::doll_metrics character_sheet_dialog::draw_doll(renderer& target, screen_context& ctx,
                                                                       int anchor_x, int anchor_y)
{
	const appearance::appearance_tints tints = appearance::tints_for(m_look);
	const int sex = m_look.sex % game::appearance_sex_count;
	const hb::shared::pak::sprite_frame body = m_doll[0].get_frame(0);
	const int hair = m_look.hair_style % game::appearance_hair_style_count;

	m_doll[0].draw_tinted(target, 0, anchor_x, anchor_y, tints.skin);
	m_doll[1].draw_tinted(target, 0, anchor_x, anchor_y, tints.underwear);
	m_doll[2].draw_tinted(target, static_cast<std::size_t>(hair), anchor_x, anchor_y, tints.hair);

	for (const panel_item& item : m_items)
	{
		if (item.guid == m_drag_guid)
		{
			continue; // the item being dragged off lifts off the doll - only its floating icon shows
		}
		int draw_x = 0;
		int draw_y = 0;
		const int frame = equip_overlay_pos(item, sex, anchor_x, anchor_y, draw_x, draw_y);
		if (frame < 0)
		{
			continue;
		}
		sprite& equip = ctx.item_atlases[item_catalog::equip_atlas_sprite];
		equip.draw(target, static_cast<std::size_t>(frame), draw_x, draw_y);
		if (item.guid == m_hover_worn_guid)
		{
			equip.draw_tinted_additive(target, static_cast<std::size_t>(frame), draw_x, draw_y,
			                           ui_colors::item_hover_highlight);
		}
	}

	doll_metrics m;
	m.base_x = anchor_x;
	m.base_y = anchor_y;
	m.width = body.logical_width();
	m.height = body.logical_height();
	m.left = anchor_x + body.pivot_x;
	m.top = anchor_y + body.pivot_y;
	return m;
}

void character_sheet_dialog::place_slots(const rect& box, const doll_metrics& dm)
{
	using ep = game::equip_position;
	const int row_step = slot_size + 4;
	const int left_x = box.x + box_inset;
	const int right_x = box.x + box.width - box_inset - slot_size;
	const int col_top = box.y + box_inset;

	const ep left_col[5] = {ep::head, ep::body /*chest*/, ep::arms /*shirt*/, ep::pants /*leggings*/,
	                        ep::leggings /*boots*/};
	const ep right_col[4] = {ep::neck /*necklace*/, ep::back /*cape*/, ep::right_finger, ep::left_finger};

	int n = 0;
	for (int i = 0; i < 5; ++i)
	{
		m_slot_rects[static_cast<std::size_t>(n++)] = {
			rect{left_x, col_top + i * row_step, slot_size, slot_size}, static_cast<int>(left_col[i]), false};
	}
	for (int i = 0; i < 4; ++i)
	{
		m_slot_rects[static_cast<std::size_t>(n++)] = {
			rect{right_x, col_top + i * row_step, slot_size, slot_size}, static_cast<int>(right_col[i]), false};
	}

	const int weapon_y = std::max(dm.top + dm.height, col_top + 5 * row_step) + 6;
	const int center_x = box.x + box.width / 2;
	constexpr int gap = 8;
	const int total = 2 * slot_size + gap;
	const int wx = center_x - total / 2;
	m_slot_rects[static_cast<std::size_t>(n++)] = {rect{wx, weapon_y, slot_size, slot_size},
	                                               static_cast<int>(ep::right_hand), true};
	m_slot_rects[static_cast<std::size_t>(n++)] = {rect{wx + slot_size + gap, weapon_y, slot_size, slot_size},
	                                               static_cast<int>(ep::left_hand), true};
}

void character_sheet_dialog::draw_banner(renderer& target, screen_context& ctx, const rect& area,
                                         int& content_top)
{
	font& name_font = ctx.dialog_font_bold;
	font& small = ctx.dialog_font_label;
	const int text_left = area.x + 8;
	const int right_edge = area.x + area.width - 8;
	const int y = area.y + 4;

	// the live identity (name + faction) and location, with the sample strings as a fallback so the dev host
	// still draws a populated banner. The faction is the real faction label (e.g. "Traveler") fed by the owner.
	const std::string name = m_char_name.empty() ? std::string(lang::get("charsheet.sample_name")) : m_char_name;
	const std::string faction =
		m_char_faction.empty() ? std::string(lang::get("charsheet.sample_title")) : m_char_faction;
	name_font.draw_text_shadowed(target, name, text_left, y, name_color, status_shadow);
	const int line2 = y + name_font.get_line_height();
	small.draw_text_shadowed(target, faction, text_left, line2, subtitle_color, status_shadow);
	// m_char_map is the raw INTERNAL map identifier, shown as-is (no display transform); its localized name
	// is a future-cache deliverable, not lang.json content
	const std::string loc = m_has_location
	                            ? std::format("{}   ({}, {})", m_char_map, m_char_x, m_char_y)
	                            : std::format("{}   {}", lang::get("charsheet.sample_map"),
	                                          lang::get("charsheet.sample_coords"));
	small.draw_text_shadowed(target, loc, right_edge - small.measure_text(loc), line2, location_color,
	                         status_shadow);

	content_top = line2 + small.get_line_height() + 6;
}

void character_sheet_dialog::draw_slot(renderer& target, screen_context& ctx, const rect& cell,
                                       int equip_position, bool weapon)
{
	target.fill_rect(cell, slot_fill);
	stroke_rect(target, cell, weapon ? weapon_slot_border : slot_border);
	const panel_item* worn = equipped_in(equip_position);
	if (worn == nullptr || worn->guid == m_drag_guid)
	{
		return; // empty, or the item lifted off this slot for a drag (only its floating icon shows)
	}
	const int sex = m_look.sex % game::appearance_sex_count;
	const int frame = item_catalog::frame_for(worn->display_id, sex, false);
	if (frame < 0)
	{
		return;
	}
	sprite& icons = ctx.item_atlases[item_catalog::pack_atlas_sprite];
	const hb::shared::pak::sprite_frame f = icons.get_frame(static_cast<std::size_t>(frame));
	const int cx = cell.x + cell.width / 2;
	const int cy = cell.y + cell.height / 2;
	const int icon_x = cx - f.logical_width() / 2 - f.pivot_x;
	const int icon_y = cy - f.logical_height() / 2 - f.pivot_y;
	icons.draw(target, static_cast<std::size_t>(frame), icon_x, icon_y);
	if (worn->guid == m_hover_worn_guid)
	{
		icons.draw_tinted_additive(target, static_cast<std::size_t>(frame), icon_x, icon_y, ui_colors::item_hover_highlight);
	}
}

void character_sheet_dialog::draw_stat_column(renderer& target, screen_context& ctx, scroll_view& scroll,
                                              const rect& content_box, int category_index)
{
	const std::vector<stat_category> cats = all_categories(m_stats);
	target.fill_rect(content_box, stat_box_fill);
	stroke_rect(target, content_box, box_border);
	if (category_index < 0 || category_index >= static_cast<int>(cats.size()))
	{
		return;
	}
	const stat_category& cat = cats[static_cast<std::size_t>(category_index)];
	font& f = ctx.dialog_font_label;
	sprite& kit = ctx.ui_widgets[ui_widgets::content_box];
	scroll.begin(target);
	const rect cr = scroll.content_rect();
	int y = cr.y - scroll.scroll_offset() + 3;
	for (const stat_row& row : cat.rows)
	{
		draw_stat_line(target, f, cr.x + 6, cr.x + cr.width - 6, y, row.label, row.value);
		y += stat_row_h;
	}
	scroll.end(target, kit);
}

int character_sheet_dialog::page_content_height(int /*page*/) const
{
	return 0; // the page never scrolls; only the two stat columns (nested scroll regions) do
}

void character_sheet_dialog::layout_page(int /*page*/, const rect& area, int /*top_y*/, screen_context& ctx)
{
	ensure_doll(ctx);
	ensure_stats_init();

	const int banner_line2 = (area.y + 4) + ctx.dialog_font_bold.get_line_height();
	const int content_top = banner_line2 + ctx.dialog_font_label.get_line_height() + 6;
	m_content_top = content_top;

	// the equipment bounding box: doll centred, slots at its far edges
	m_equip_box.x = area.x + 2;
	m_equip_box.width = area.width - 4;
	m_equip_box.y = content_top;

	const hb::shared::pak::sprite_frame body = m_doll[0].get_frame(0);
	const int center_x = m_equip_box.x + m_equip_box.width / 2;
	m_doll_anchor_x = center_x - body.pivot_x - body.logical_width() / 2;
	m_doll_anchor_y = (m_equip_box.y + box_inset + 2) - body.pivot_y;
	m_dm = doll_metrics{m_doll_anchor_x, m_doll_anchor_y, m_doll_anchor_x + body.pivot_x,
	                    m_doll_anchor_y + body.pivot_y, body.logical_width(), body.logical_height()};

	place_slots(m_equip_box, m_dm);
	const int weapon_bottom = m_slot_rects[9].area.y + slot_size;
	m_equip_box.height = (weapon_bottom + box_inset) - m_equip_box.y;

	// the stats box fills the rest: two columns, each a category dropdown over a scrolling content area
	m_stats_box.x = area.x + 2;
	m_stats_box.width = area.width - 4;
	m_stats_box.y = m_equip_box.y + m_equip_box.height + 6;
	m_stats_box.height = std::max(0, (area.y + area.height) - m_stats_box.y - 2);

	constexpr int sp = 6;
	constexpr int col_gap = 8;
	constexpr int dropdown_h = 18;
	constexpr int row_gap = 4;
	const int col_w = (m_stats_box.width - 2 * sp - col_gap) / 2;
	const int left_x = m_stats_box.x + sp;
	const int right_x = left_x + col_w + col_gap;
	const int top = m_stats_box.y + sp;
	m_cat_left.set_bounds(rect{left_x, top, col_w, dropdown_h});
	m_cat_right.set_bounds(rect{right_x, top, col_w, dropdown_h});

	const int content_y = top + dropdown_h + row_gap;
	const int content_h = std::max(0, (m_stats_box.y + m_stats_box.height - sp) - content_y);
	m_left_content = rect{left_x, content_y, col_w, content_h};
	m_right_content = rect{right_x, content_y, col_w, content_h};
	m_stats_left.set_viewport(
		rect{m_left_content.x + 2, m_left_content.y + 2, m_left_content.width - 4, m_left_content.height - 4});
	m_stats_right.set_viewport(rect{m_right_content.x + 2, m_right_content.y + 2, m_right_content.width - 4,
	                                m_right_content.height - 4});
	const std::vector<stat_category> cats = all_categories(m_stats);
	m_stats_left.set_content_height(category_content_height(cats[static_cast<std::size_t>(m_cat_left.selected())]));
	m_stats_right.set_content_height(
		category_content_height(cats[static_cast<std::size_t>(m_cat_right.selected())]));
}

void character_sheet_dialog::render_contents(renderer& target, int /*page*/, const rect& area, screen_context& ctx)
{
	int content_top = area.y;
	draw_banner(target, ctx, area, content_top);

	// equipment box (doll + slots)
	target.fill_rect(m_equip_box, box_fill);
	stroke_rect(target, m_equip_box, box_border);
	draw_doll(target, ctx, m_doll_anchor_x, m_doll_anchor_y);
	for (std::size_t i = 0; i < m_slot_rects.size(); ++i)
	{
		const slot_rect& s = m_slot_rects[i];
		draw_slot(target, ctx, s.area, s.equip_position, s.weapon);
		if (static_cast<int>(i) == m_hover_slot)
		{
			target.fill_rect(s.area, slot_hover_overlay); // light wash on the hovered slot
		}
	}

	// stats box: two columns - a category dropdown over a scrolling content area each
	target.fill_rect(m_stats_box, box_fill);
	stroke_rect(target, m_stats_box, box_border);
	draw_stat_column(target, ctx, m_stats_left, m_left_content, m_cat_left.selected());
	draw_stat_column(target, ctx, m_stats_right, m_right_content, m_cat_right.selected());
	sprite& kit = ctx.ui_widgets[ui_widgets::content_box];
	font& f = ctx.dialog_font_label;
	m_cat_left.render_closed(target, kit, f);
	m_cat_right.render_closed(target, kit, f);
}

void character_sheet_dialog::render_page_overlay(renderer& target, int /*page*/, screen_context& ctx)
{
	// the open dropdown's option list draws LAST, unclipped, so it sits over everything
	sprite& kit = ctx.ui_widgets[ui_widgets::content_box];
	font& f = ctx.dialog_font_label;
	m_cat_left.render_popup(target, kit, f);
	m_cat_right.render_popup(target, kit, f);
}

void character_sheet_dialog::render_unscaled_overlay(renderer& target, screen_context& ctx)
{
	// while dragging a worn item off, show ITS tooltip (the held-item tooltip, per source - same as the bag);
	// otherwise the tooltip for the equip slot under the cursor. Drawn unscaled at 1:1 so it sits at the mouse.
	if (m_drag_guid != 0)
	{
		inventory_panel::render_held_tooltip(target, ctx, m_items, m_drag_guid);
		return;
	}
	if (m_hover_slot < 0 || m_hover_slot >= static_cast<int>(m_slot_rects.size()))
	{
		return;
	}
	const panel_item* worn = equipped_in(m_slot_rects[static_cast<std::size_t>(m_hover_slot)].equip_position);
	if (worn != nullptr)
	{
		inventory_panel::render_item_tooltip(target, ctx, *worn);
	}
}

bool character_sheet_dialog::page_has_open_popup(int /*page*/) const
{
	return m_cat_left.is_open() || m_cat_right.is_open();
}

bool character_sheet_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& ctx)
{
	// a live equip-item drag captures move/release (page_is_capturing keeps the stream here). The broker draws
	// the floating icon from the cursor; we only resolve the drop on release - the bag's accept_drop unequips,
	// and a drop on nothing leaves the item equipped. The sheet never mutates m_items, so there is no snap-back.
	if (m_drag_guid != 0 && is_mouse_event(incoming))
	{
		if (incoming.type == event_type::mouse_button_up && incoming.button == mouse_button::left)
		{
			static_cast<void>(end_item_drag(ctx));
			m_drag_guid = 0;
			m_armed_guid = 0;
		}
		return true; // swallow everything else mid-drag
	}

	bool changed = false;
	// track the equip slot under the cursor for the hover highlight (drawn in render_contents). Updated first so
	// it stays current regardless of which handler below consumes the event; cleared while a category dropdown
	// list is open so the wash never bleeds under the popup.
	if (is_mouse_event(incoming) && incoming.type != event_type::mouse_wheel)
	{
		m_hover_slot = -1;
		m_hover_worn_guid = 0;
		if (!page_has_open_popup(0))
		{
			for (std::size_t i = 0; i < m_slot_rects.size(); ++i)
			{
				if (m_slot_rects[i].area.contains(incoming.x, incoming.y))
				{
					m_hover_slot = static_cast<int>(i);
					break;
				}
			}
			// the worn item under the cursor (a filled slot OR the doll figure) lights up on BOTH the slot and
			// the doll, the same way an inventory item highlights on hover.
			m_hover_worn_guid = worn_item_at(incoming.x, incoming.y, ctx);
		}
	}
	// an armed press (on a worn slot/doll) becomes a drag once the cursor passes a small threshold, so a
	// stationary press stays a candidate double-click-to-unequip.
	if (m_armed_guid != 0 && incoming.type == event_type::mouse_move)
	{
		constexpr int drag_start_threshold = 4;
		if (std::abs(incoming.x - m_drag_press_x) > drag_start_threshold ||
		    std::abs(incoming.y - m_drag_press_y) > drag_start_threshold)
		{
			begin_equip_drag(m_armed_guid, ctx);
			return true;
		}
	}
	// an armed press that releases without ever dragging is just a click - drop the arm (the double-click latch
	// already recorded this press, so a quick second press still unequips).
	if (m_armed_guid != 0 && incoming.type == event_type::mouse_button_up)
	{
		m_armed_guid = 0;
		return true;
	}

	// an open category dropdown gets first refusal (its list + wheel)
	if (m_cat_left.is_open())
	{
		if (m_cat_left.handle_event(incoming, changed))
		{
			return true;
		}
	}
	if (m_cat_right.is_open())
	{
		if (m_cat_right.handle_event(incoming, changed))
		{
			return true;
		}
	}
	// closed: a click on a value box opens that dropdown (closing the other so only one is open)
	if (m_cat_left.handle_event(incoming, changed))
	{
		if (m_cat_left.is_open())
		{
			m_cat_right.close();
		}
		return true;
	}
	if (m_cat_right.handle_event(incoming, changed))
	{
		if (m_cat_right.is_open())
		{
			m_cat_left.close();
		}
		return true;
	}

	// each content column owns its scroll
	if (is_mouse_event(incoming) && (m_stats_left.handle_event(incoming) || m_stats_right.handle_event(incoming)))
	{
		return true;
	}

	if (incoming.type != event_type::mouse_button_down || incoming.button != mouse_button::left)
	{
		return false;
	}
	constexpr double double_click_window = 0.35;
	constexpr int double_click_slop = 6;
	const bool is_double = m_double_click_timer > 0.0 &&
	                       std::abs(incoming.x - m_double_click_x) <= double_click_slop &&
	                       std::abs(incoming.y - m_double_click_y) <= double_click_slop;
	m_double_click_timer = is_double ? 0.0 : double_click_window;
	m_double_click_x = incoming.x;
	m_double_click_y = incoming.y;
	if (!is_double)
	{
		// a single press on a worn item (a slot or the doll figure) ARMS a drag; empty space falls through so
		// the base drags the whole window. The drag itself starts only once the cursor moves past the threshold.
		// The hover update above already resolved the worn item under this press, so reuse it.
		const std::uint64_t worn_guid = m_hover_worn_guid;
		if (worn_guid != 0)
		{
			m_armed_guid = worn_guid; // armed = a worn item is held but the cursor has not moved past the threshold
			m_drag_press_x = incoming.x;
			m_drag_press_y = incoming.y;
			return true;
		}
		return false;
	}

	// double-click the worn piece - on its equip slot OR on the doll figure itself - to take it off.
	// worn_item_at resolves both (an equipped slot first, then the doll overlay), the same hit-test a press
	// uses to arm a drag, so the two ways to grab a piece stay in lockstep.
	if (const std::uint64_t worn_guid = worn_item_at(incoming.x, incoming.y, ctx); worn_guid != 0)
	{
		if (m_on_unequip)
		{
			m_on_unequip(worn_guid);
		}
		return true;
	}
	return false;
}

void character_sheet_dialog::update(double step_seconds)
{
	closable_dialog::update(step_seconds);
	m_stats_left.update(step_seconds);
	m_stats_right.update(step_seconds);
	if (m_double_click_timer > 0.0)
	{
		m_double_click_timer = std::max(0.0, m_double_click_timer - step_seconds);
	}
}

} // namespace hb::client
