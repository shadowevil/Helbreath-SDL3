#include "character_sheet_dialog.h"

#include "appearance_colors.h"
#include "ui_slots.h"
#include "sound_manager.h"
#include "content_box.h" // draw_hint_tooltip
#include "item_art.h"
#include "item_catalog.h"
#include "item_text.h" // display_name: the name a slot row reports
#include "doll_layout.h" // the on-doll overlay anchors, shared with the portrait
#include "entity_renderer.h" // draw_doll_body: the 3D doll body
#include "item_ui_constants.h" // item_double_click_window / _slop
#include "lang.h"
#include "screen.h"
#include "sprite.h"
#include "tooltip_style.h"
#include "ui_colors.h"

#include "shared/game/affix.h" // affixed_damage_range (HB-0840)
#include "shared/game/animation_table.h"
#include "shared/game/entity_action.h" // attack_impact_fraction
#include "shared/game/item.h"
#include "shared/game/item_requirements.h" // wind_up_timing
#include "shared/util/units.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::client
{
	namespace game = hb::shared::game;
	namespace units = hb::shared::units;

	namespace
	{
		// the combat_stats defense array is indexed by hit_location
		constexpr std::size_t body_defense = static_cast<std::size_t>(game::hit_location::body);
		constexpr std::size_t legs_defense = static_cast<std::size_t>(game::hit_location::legs);
		constexpr std::size_t arms_defense = static_cast<std::size_t>(game::hit_location::arms);
		constexpr std::size_t head_defense = static_cast<std::size_t>(game::hit_location::head);
		constexpr std::size_t shield_defense = static_cast<std::size_t>(game::hit_location::shield);

		// a part's per-blow roll as text: "lo-hi", one value when the two meet (and "0" for no cover)
		[[nodiscard]] std::string defense_range_text(int high, int roll_min_pct)
		{
			const int low = game::defense_roll_floor(high, roll_min_pct);
			return low == high ? std::format("{}", high) : std::format("{}-{}", low, high);
		}
	}

	int character_sheet_dialog::equip_layer_order(int equip_position)
	{
		// a lower layer draws first (further back)
		using ep = game::equip_position;
		switch (static_cast<ep>(equip_position))
		{
		case ep::pants:
			return layer_leggings;
		case ep::under_armor:
			return layer_shirt;
		case ep::feet:
			return layer_feet;
		case ep::body:
		case ep::full_body:
			return layer_chest_armor;
		case ep::head:
			return layer_helm;
		case ep::back:
			return layer_cape;
		case ep::right_hand:
		case ep::two_hand:
		case ep::bow:
			return layer_main_hand;
		case ep::left_hand:
			return layer_off_hand;
		default:
			return layer_undrawn;
		}
	}

	// (see .claude/design/decisions/character-window-and-equip.md)
	character_sheet_dialog::combat_derived character_sheet_dialog::compute_combat(const sheet_stats& s,
	                                                                              std::span<const panel_item> items)
	{
		combat_derived out;
		int base_min = s.hand_damage_floor;
		int base_max = s.hand_damage_floor;
		bool weapon_worn = false;
		for (const panel_item& item : items)
		{
			if (item.location != static_cast<int>(game::item_location::equipped))
			{
				continue;
			}
			// the first worn weapon with a real range replaces the bare-hand range, as on the server
			if (!weapon_worn && item.item_type == static_cast<int>(game::item_type::weapon) && item.damage_max > 0)
			{
				// HB-0840 E.9 / G.6: the affix's flat damage on both ends and its dice sides on the max once per die,
				// as the server rolls it
				const game::affix_damage_range range = game::affixed_damage_range(
					item.damage_min, item.damage_max, s.weapon_damage_bonus, s.weapon_dice_sides, item.damage_dice);
				base_min = range.min;
				base_max = range.max;
				weapon_worn = true;
			}
		}
		const int strength = s.full_attributes[attribute_strength];
		double str_mult = 1.0; // bare hands take no STR multiplier
		if (weapon_worn)
		{
			// 1999 STR multiplier: damage grows by str_damage_ppm_per_point millionths per point of STR
			const double str_frac =
				static_cast<double>(strength) * static_cast<double>(s.str_damage_ppm_per_point) / ppm_per_unit;
			str_mult = 1.0 + str_frac;
		}
		else if (s.hand_str_per_damage_side > 0)
		{
			// 1999 bare hands: 1d(STR / side), at least the floor
			base_max = std::max(s.hand_damage_floor, strength / s.hand_str_per_damage_side);
		}
		out.damage_min = static_cast<int>(std::lround(base_min * str_mult));
		out.damage_max = static_cast<int>(std::lround(base_max * str_mult));
		// attack speed (full swings per second) + DPS (average damage across that cadence)
		// HB-0775: the real interval, the wielded melee weapon's slow wind-up included (the same shared timing the
		// client predicts its swing with); a bow or bare hands arrive with a slow percent of 0
		const double swing_ms =
			game::wind_up_timing(static_cast<double>(s.attack_swing_ms), game::attack_impact_fraction, s.swing_slow_pct)
				.total;
		out.attack_speed = swing_ms > 0.0 ? units::milliseconds_per_second / swing_ms : 0.0;
		const double avg_damage = (static_cast<double>(out.damage_min) + static_cast<double>(out.damage_max)) / 2.0;
		out.dps = avg_damage * out.attack_speed;
		return out;
	}

	std::vector<character_sheet_dialog::stat_category> character_sheet_dialog::all_categories(
		const sheet_stats& s, std::span<const panel_item> items)
	{
		// the attributes by their FULL names (the character-creation labels), each with its current value
		std::vector<stat_row> attribute_rows;
		for (std::size_t i = 0; i < std::size(attribute_lang_ids); ++i)
		{
			attribute_rows.push_back({lang::get(attribute_lang_ids[i]), std::format("{}", s.full_attributes[i])});
		}
		const combat_derived combat = compute_combat(s, items);
		return {
			{lang::get("charsheet.attributes"), std::move(attribute_rows)},
			{lang::get("charsheet.combat"),
			 {{lang::get("charsheet.damage"), std::format("{}-{}", combat.damage_min, combat.damage_max)},
			  {lang::get("charsheet.attack_speed"), lang::format("charsheet.attack_speed_value",
			                                                     {std::format("{:.2f}", combat.attack_speed)})},
			  {lang::get("charsheet.dps"), std::format("{:.1f}", combat.dps)},
			  // HB-0770: the resolve numbers, as the server computes them (combat_stats)
			  {lang::get("charsheet.hit_ratio"), std::format("{}", s.hit_ratio)},
			  {lang::get("charsheet.dodge"), std::format("{}", s.dodge)},
			  {lang::get("charsheet.defense"), std::format("{}", s.defense_average), true},
			  {lang::get("charsheet.physical_absorb"), std::format("{}%", s.physical_absorb_pct)},
			  {lang::get("charsheet.block_chance"), std::format("{}%", s.block_chance_pct)},
			  {lang::get("charsheet.critical_flat"), std::format("{}", s.critical_flat)},
			  {lang::get("charsheet.critical_damage"), std::format("{}%", s.critical_damage_pct)}}},
			{lang::get("charsheet.general"),
			 {{lang::get("charsheet.level"), std::format("{}", s.level)},
			  {lang::get("charsheet.exp"),
			   s.exp_next > 0 ? lang::fraction(static_cast<std::int64_t>(s.exp), static_cast<std::int64_t>(s.exp_next)) : std::format("{}", s.exp)}}},
			{lang::get("charsheet.vitals"),
			 {{lang::get("charsheet.hp"), lang::fraction(s.hp, s.max_hp)},
			  {lang::get("charsheet.mp"), lang::fraction(s.mp, s.max_mp)},
			  {lang::get("charsheet.sp"), lang::fraction(s.sp, s.max_sp)}}},
		};
	}

	int character_sheet_dialog::category_content_height(const stat_category& cat)
	{
		return static_cast<int>(cat.rows.size()) * stat_row_h + stat_column_bottom_pad;
	}

	std::string_view character_sheet_dialog::slot_lang_id(int equip_position)
	{
		using ep = game::equip_position;
		switch (static_cast<ep>(equip_position))
		{
		case ep::head:
			return "item.equip.head";
		case ep::body:
			return "item.equip.body";
		case ep::under_armor:
			return "item.equip.under_armor";
		case ep::pants:
			return "item.equip.pants";
		case ep::feet:
			return "item.equip.feet";
		case ep::neck:
			return "item.equip.neck";
		case ep::back:
			return "item.equip.back";
		case ep::right_hand:
			return "item.equip.right_hand";
		case ep::two_hand:
			return "item.equip.two_hand";
		case ep::bow:
			return "item.equip.bow";
		case ep::left_hand:
			return "item.equip.left_hand";
		case ep::right_finger:
			return "item.equip.right_finger";
		case ep::left_finger:
			return "item.equip.left_finger";
		default:
			return "item.equip.head";
		}
	}

	character_sheet_dialog::character_sheet_dialog()
		: closable_dialog(dialog_id::character_sheet, std::string(lang::get("charsheet.title")), dialog_tier::normal),
		  m_doll("sheet_doll")
	{
		set_size(panel_width, panel_height);
		allow_fit_down_to(fit_min_panel_height); // HB-0626: the stat columns scroll what a short panel cannot show
		m_stat_panes.set_style(stats_split);
		m_stat_panes.set_scrollable(pane_side::left, true);
		m_stat_panes.set_scrollable(pane_side::right, true);
	}

	void character_sheet_dialog::set_items(std::span<const panel_item> items)
	{
		m_items.assign(items.begin(), items.end());
	}

	std::vector<std::string> character_sheet_dialog::tab_labels() const
	{
		return {std::string(lang::get("charsheet.tab.character")), std::string(lang::get("charsheet.tab.attributes")),
		        lang::localized("charsheet.tab.professions"), lang::localized("charsheet.tab.statistics")};
	}

	void character_sheet_dialog::ensure_stats_init()
	{
		if (m_stats_init)
		{
			return;
		}
		std::vector<std::string> names;
		for (const stat_category& cat : all_categories(m_stats, m_items))
		{
			names.emplace_back(cat.label);
		}
		m_cat_left.set_options(names);
		m_cat_right.set_options(names);
		// restore the player's last-picked categories, clamped in case the list shrank since
		const int count = static_cast<int>(names.size());
		m_cat_left.set_selected(std::clamp(m_initial_cat_left, 0, std::max(0, count - 1)));
		m_cat_right.set_selected(std::clamp(m_initial_cat_right, 0, std::max(0, count - 1)));
		m_stats_init = true;
	}

	void character_sheet_dialog::ensure_doll(screen_context& ctx)
	{
		const int sex = m_look.sex % game::appearance_sex_count;
		if (m_doll_sex == sex && m_doll.slot_count() != 0)
		{
			return;
		}
		m_doll.clear();
		// UI anti-aliasing may smooth the doll, as it does the equip sheet it wears
		static_cast<void>(m_doll.load_group(
			ctx.target, ctx.archives, std::format("sprites/equip_doll_{}", sex == sex_female ? "female" : "male"),
			doll_first_slot, false, sprite_collection::native_render_density, ui_smoothing::allowed));
		m_doll_sex = sex;
	}

	int character_sheet_dialog::display_cell(int worn_slot)
	{
		switch (static_cast<game::equip_position>(worn_slot))
		{
		case game::equip_position::bow:
			return static_cast<int>(game::equip_position::left_hand);
		case game::equip_position::two_hand:
			return static_cast<int>(game::equip_position::right_hand);
		case game::equip_position::full_body:
			return static_cast<int>(game::equip_position::body);
		default:
			return worn_slot;
		}
	}

	const panel_item* character_sheet_dialog::equipped_in(int equip_position) const
	{
		for (const panel_item& item : m_items)
		{
			if (item.location == static_cast<int>(game::item_location::equipped) &&
			    display_cell(item.worn_slot) == equip_position)
			{
				return &item;
			}
		}
		return nullptr;
	}

	bool character_sheet_dialog::cell_blocked_by_suit(int equip_position) const
	{
		const auto cell = static_cast<game::equip_position>(equip_position);
		if (cell == game::equip_position::body || !game::covered_by_full_body(cell))
		{
			return false;
		}
		for (const panel_item& item : m_items)
		{
			if (item.location == static_cast<int>(game::item_location::equipped) &&
			    item.worn_slot == static_cast<int>(game::equip_position::full_body))
			{
				return true;
			}
		}
		return false;
	}

	int character_sheet_dialog::cell_at(int local_x, int local_y) const
	{
		for (const slot_rect& s : m_slot_rects)
		{
			if (s.area.contains(local_x, local_y))
			{
				return s.equip_position;
			}
		}
		return 0;
	}

	int character_sheet_dialog::equip_overlay_pos(const panel_item& item, int sex, int anchor_x, int anchor_y,
	                                              int& draw_x, int& draw_y) const
	{
		if (item.location != static_cast<int>(game::item_location::equipped))
		{
			return -1;
		}
		int off_x = 0;
		int off_y = 0;
		if (!doll_layout::anchor_offset(item.worn_slot, sex, off_x, off_y))
		{
			return -1;
		}
		const int frame = item_catalog::frame_for(item.display_id, sex, true);
		if (frame < 0)
		{
			return -1;
		}
		draw_x = anchor_x + off_x;
		draw_y = anchor_y + off_y;
		return frame;
	}

	std::uint64_t character_sheet_dialog::doll_item_at(int local_x, int local_y, screen_context& ctx) const
	{
		// the front-most worn piece whose OPAQUE on-doll art is under the point (a box test let the cape's
		// cutout swallow clicks meant for the armour showing through it)
		m_equip_masks.ensure_loaded(ctx.archives, item_catalog::equip_atlas_sprite);
		const int sex = m_look.sex % game::appearance_sex_count;
		std::uint64_t hit = 0;
		int best_order = -1;
		for (const panel_item& item : m_items)
		{
			int draw_x = 0;
			int draw_y = 0;
			const int frame = equip_overlay_pos(item, sex, m_doll_anchor_x, m_doll_anchor_y, draw_x, draw_y);
			if (frame < 0)
			{
				continue;
			}
			// hit_test folds in the frame pivot as sprite::draw does, so this is relative to the DRAW ORIGIN
			if (!m_equip_masks.hit_test(frame, local_x - draw_x, local_y - draw_y, doll_hit_margin))
			{
				continue;
			}
			// the highest layer is on top; >= keeps the later item on a tie, as draw_doll's stable_sort does
			if (const int order = equip_layer_order(item.worn_slot); order >= best_order)
			{
				best_order = order;
				hit = item.row_id;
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
				return worn != nullptr ? worn->row_id : 0;
			}
		}
		return doll_item_at(local_x, local_y, ctx);
	}

	std::uint64_t character_sheet_dialog::worn_item_at_screen(int screen_x, int screen_y, screen_context& ctx) const
	{
		int local_x = 0;
		int local_y = 0;
		screen_point_local(ctx, screen_x, screen_y, local_x, local_y);
		return worn_item_at(local_x, local_y, ctx);
	}

	// (see .claude/design/decisions/character-window-and-equip.md)
	void character_sheet_dialog::begin_equip_drag(std::uint64_t row_id, screen_context& ctx)
	{
		const panel_item* worn = nullptr;
		for (const panel_item& item : m_items)
		{
			if (item.row_id == row_id)
			{
				worn = &item;
				break;
			}
		}
		const int sex = m_look.sex % game::appearance_sex_count;
		// the PACK icon floats
		const int inventory_frame =
			worn != nullptr ? item_catalog::frame_for(worn->display_id, sex, false) : item_catalog::no_frame;
		if (worn == nullptr || inventory_frame == item_catalog::no_frame)
		{
			m_armed_row_id = 0;
			return;
		}
		drag_payload payload;
		payload.row_id = worn->row_id;
		payload.display_id = worn->display_id;
		payload.item_id = worn->item_id;
		payload.color_id = worn->color_id;
		payload.affix_id = worn->affix_id;
		payload.inventory_frame = inventory_frame;
		payload.equip_position = worn->equip_position;
		payload.source_kind = drag_source_kind::equip_slot;
		payload.source_dialog_id = id();
		// centre the icon on the cursor: the broker draws at cursor - grab and draw adds the pivot, so the grab
		// offset includes the pivot
		const hb::shared::sprite_sheet::sprite_frame f =
			ctx.item_atlases[item_catalog::inventory_atlas_sprite].get_frame(static_cast<std::size_t>(inventory_frame));
		begin_item_drag(payload, f.logical_width() / 2 + f.pivot_x, f.logical_height() / 2 + f.pivot_y);
		m_drag_row_id = row_id;
		m_armed_row_id = 0;
		m_hover_slot = -1; // no stale hover wash while the item is in flight
	}

	void character_sheet_dialog::cancel_drag()
	{
		m_drag_row_id = 0;
		m_armed_row_id = 0;
	}

	bool character_sheet_dialog::can_accept_drop(const drag_payload& payload, int local_x, int local_y) const
	{
		// only an equippable BAG item equips here, and only on the Character tab, whose cells the drop resolves against;
		// an equip-slot drag (an unequip) is not for us
		if (active_page() != character_page || payload.source_kind != drag_source_kind::bag_slot ||
		    payload.equip_position == 0)
		{
			return false;
		}
		// off the cells the window takes it anywhere; on a cell, only one the item goes into
		const int cell = cell_at(local_x, local_y);
		if (cell == 0)
		{
			return true;
		}
		const auto item_position = static_cast<game::equip_position>(payload.equip_position);
		return game::fits_slot(item_position, static_cast<game::equip_position>(cell)) ||
		       display_cell(payload.equip_position) == cell;
	}

	bool character_sheet_dialog::accept_drop(const drag_payload& payload, int local_x, int local_y,
	                                         screen_context& /*ctx*/)
	{
		if (!m_on_equip || !can_accept_drop(payload, local_x, local_y))
		{
			return false;
		}
		// a ring dropped on a finger names that finger; anything else lets the server resolve the slot
		std::uint8_t target_slot = 0;
		if (static_cast<game::equip_position>(payload.equip_position) == game::equip_position::finger)
		{
			target_slot = static_cast<std::uint8_t>(cell_at(local_x, local_y));
		}
		m_on_equip(payload.row_id, target_slot);
		return true;
	}

	character_sheet_dialog::doll_metrics character_sheet_dialog::draw_doll(renderer& target, screen_context& ctx,
	                                                                       int anchor_x, int anchor_y)
	{
		const appearance::appearance_tints tints = appearance::tints_for(m_look);
		const int sex = m_look.sex % game::appearance_sex_count;
		const hb::shared::sprite_sheet::sprite_frame body = m_doll[doll_body].get_frame(0);
		const int hair = m_look.hair_style % game::animations().hair_style_count;

		// Graphics "Player models" = model: the 3D body in its doll pose, framed on the doll art, under the same pieces
		const entity_renderer::doll_body drawn =
			ctx.entities.draw_doll_body(m_look, anchor_x + body.pivot_x, anchor_y + body.pivot_y);
		if (drawn == entity_renderer::doll_body::sprites)
		{
			m_doll[doll_body].draw_tinted(target, 0, anchor_x, anchor_y, tints.skin);
			m_doll[doll_underwear].draw_tinted(target, 0, anchor_x, anchor_y, tints.underwear);
		}
		if (drawn != entity_renderer::doll_body::body_and_hair)
		{
			m_doll[doll_hair].draw_tinted(target, static_cast<std::size_t>(hair), anchor_x, anchor_y, tints.hair);
		}

		// collect the drawable equipped overlays, then draw them in layer order (see equip_layer_order)
		std::vector<doll_overlay> overlays;
		for (const panel_item& item : m_items)
		{
			if (item.row_id == m_drag_row_id)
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
			overlays.push_back({frame, draw_x, draw_y, equip_layer_order(item.worn_slot), item.row_id, item.display_id,
			                    item_art::color_of_copy(ctx.content, item.item_id, item.color_id, item.affix_id)});
		}
		std::stable_sort(overlays.begin(), overlays.end(),
		                 [](const doll_overlay& a, const doll_overlay& b) { return a.order < b.order; });
		for (const doll_overlay& o : overlays)
		{
			const item_art::frame_ref art =
				item_art::resolve(target, ctx.item_atlases, item_catalog::equip_atlas_sprite, o.display_id, o.frame,
				                  o.color);
			art.art->draw(target, art.frame, o.draw_x, o.draw_y);
			if (o.row_id == m_hover_worn_row_id)
			{
				art.art->draw_tinted_additive(target, art.frame, o.draw_x, o.draw_y,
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
		const int row_step = slot_size + slot_row_gap;
		const int left_x = box.x + box_inset;
		const int right_x = box.x + box.width - box_inset - slot_size;
		const int col_top = box.y + box_inset;

		const std::array<ep, equip_left_col_count> left_col{ep::head, ep::body /*chest*/, ep::under_armor /*shirt*/,
		                                                    ep::pants /*leggings*/, ep::feet /*boots*/};
		const std::array<ep, equip_right_col_count> right_col{ep::neck /*necklace*/, ep::back /*cape*/,
		                                                      ep::left_finger, ep::right_finger};

		int n = 0;
		for (int i = 0; i < equip_left_col_count; ++i)
		{
			m_slot_rects[static_cast<std::size_t>(n++)] = {
				rect{left_x, col_top + i * row_step, slot_size, slot_size}, static_cast<int>(left_col[i]), false};
		}
		for (int i = 0; i < equip_right_col_count; ++i)
		{
			m_slot_rects[static_cast<std::size_t>(n++)] = {
				rect{right_x, col_top + i * row_step, slot_size, slot_size}, static_cast<int>(right_col[i]), false};
		}

		const int weapon_y = std::max(dm.top + dm.height, col_top + equip_left_col_count * row_step) + weapon_row_gap;
		const int center_x = box.x + box.width / 2;
		const int total = weapon_slot_count * slot_size + weapon_slot_gap;
		const int wx = center_x - total / 2;
		// HB-0771: the doll faces the viewer, so its right hand is on the viewer's left: the right-hand weapon first,
		// then the left hand (off-hand, shield, bow). Only the screen positions swap; the equip positions are the wire's
		m_slot_rects[static_cast<std::size_t>(n++)] = {rect{wx, weapon_y, slot_size, slot_size},
		                                               static_cast<int>(ep::right_hand), true};
		m_slot_rects[static_cast<std::size_t>(n++)] = {
			rect{wx + slot_size + weapon_slot_gap, weapon_y, slot_size, slot_size}, static_cast<int>(ep::left_hand),
			true};
	}

	void character_sheet_dialog::draw_banner(renderer& target, screen_context& ctx, const rect& area)
	{
		font& name_font = ctx.dialog_font_bold;
		font& small = ctx.dialog_font_label;
		const rect banner{area.x + banner_pad_x, area.y + banner_top, area.width - 2 * banner_pad_x,
		                  area.height - banner_top};
		const int right_edge = banner.x + banner.width;

		// the live name + faction label (e.g. "Traveler") and location, with sample strings for the dev host
		const std::string_view name = m_char_name.empty() ? lang::get("charsheet.sample_name")
		                                                  : std::string_view(m_char_name);
		const std::string_view faction = m_char_faction.empty() ? lang::get("charsheet.sample_title")
		                                                        : std::string_view(m_char_faction);
		const std::array<header_line, banner_lines> lines{{
			{name_font, name, ui_colors::sheet_banner_name},
			{small, faction, ui_colors::sheet_banner_subtitle},
		}};
		draw_detail_header(target, banner, lines, detail_header_style{.shadow = ui_colors::sheet_status_shadow});
		const int line2 = banner.y + name_font.get_line_height();
		// m_char_map is the raw INTERNAL map identifier, shown as-is (no display transform); its localized name
		// is a future-cache deliverable, not lang.json content
		const std::string loc =
			m_has_location
				? lang::format("charsheet.location", {m_char_map, std::to_string(m_char_x), std::to_string(m_char_y)})
				: lang::format("charsheet.location", {lang::get("charsheet.sample_map"), lang::get("charsheet.sample_x"),
				                                      lang::get("charsheet.sample_y")});
		small.draw_text_shadowed(target, loc, right_edge - small.measure_text(loc), line2,
		                         ui_colors::sheet_banner_location, ui_colors::sheet_status_shadow);
	}

	void character_sheet_dialog::draw_slot(renderer& target, screen_context& ctx, const rect& cell,
	                                       int equip_position, bool weapon, bool hovered)
	{
		// a worn body suit replaces this slot: the kit's locked well; the hovered slot takes the hot rim
		const bool blocked = cell_blocked_by_suit(equip_position);
		item_slot_state state = equipped_in(equip_position) != nullptr ? item_slot_state::filled : item_slot_state::empty;
		if (blocked)
		{
			state = item_slot_state::locked;
		}
		else if (hovered)
		{
			state = item_slot_state::hot;
		}
		draw_item_slot(target, cell, state, weapon);
		if (blocked)
		{
			return;
		}
		const panel_item* worn = equipped_in(equip_position);
		if (worn == nullptr || worn->row_id == m_drag_row_id)
		{
			return; // empty, or the item lifted off this slot for a drag (only its floating icon shows)
		}
		const int sex = m_look.sex % game::appearance_sex_count;
		const int frame = item_catalog::frame_for(worn->display_id, sex, false);
		if (frame < 0)
		{
			return;
		}
		const item_art::frame_ref art =
			item_art::resolve(target, ctx.item_atlases, item_catalog::inventory_atlas_sprite, worn->display_id, frame,
			                  item_art::color_of_copy(ctx.content, worn->item_id, worn->color_id, worn->affix_id));
		sprite& icons = *art.art;
		const hb::shared::sprite_sheet::sprite_frame f = icons.get_frame(art.frame);
		const int cx = cell.x + cell.width / 2;
		const int cy = cell.y + cell.height / 2;
		const int icon_w = f.logical_width();
		const int icon_h = f.logical_height();
		const int slot_dim = std::min(cell.width, cell.height);
		if (std::max(icon_w, icon_h) <= slot_dim)
		{
			// already fits the slot: draw at native size, centred (pivot-correct), with the hover brighten
			const int icon_x = cx - icon_w / 2 - f.pivot_x;
			const int icon_y = cy - icon_h / 2 - f.pivot_y;
			icons.draw(target, art.frame, icon_x, icon_y);
			if (worn->row_id == m_hover_worn_row_id)
			{
				icons.draw_tinted_additive(target, art.frame, icon_x, icon_y,
				                           ui_colors::item_hover_highlight);
			}
			return;
		}
		// too big for the slot: downscale toward it and scissor-clip so it never bleeds past the slot border
		const double scale = std::clamp(static_cast<double>(slot_dim) * slot_fit_factor / std::max(icon_w, icon_h),
		                                slot_min_icon_scale, 1.0);
		const int scaled_w = std::max(1, static_cast<int>(std::lround(icon_w * scale)));
		const int scaled_h = std::max(1, static_cast<int>(std::lround(icon_h * scale)));
		const rect dest{cx - scaled_w / 2, cy - scaled_h / 2, scaled_w, scaled_h};
		// clip 1px INSIDE the slot border on every side, so a slightly-oversized icon is trimmed to the inner well
		// and never bleeds onto the border line.
		target.push_clip(rect{cell.x + 1, cell.y + 1, cell.width - 2, cell.height - 2});
		icons.draw_scaled(target, art.frame, dest);
		target.pop_clip();
	}

	void character_sheet_dialog::draw_stat_column(renderer& target, screen_context& ctx, pane_side side,
	                                              int category_index)
	{
		const std::vector<stat_category> cats = all_categories(m_stats, m_items);
		m_stat_panes.draw_box(target, side);
		if (category_index < 0 || category_index >= static_cast<int>(cats.size()))
		{
			return;
		}
		const stat_category& cat = cats[static_cast<std::size_t>(category_index)];
		font& f = ctx.dialog_font_label;
		sprite& scrollbar = ctx.ui_widgets[ui_widgets::scrollbar];
		m_stat_panes.begin(target, side);
		const rect cr = m_stat_panes.content_rect(side);
		int y = cr.y - m_stat_panes.scroll(side).scroll_offset() + stat_column_top_pad;
		m_defense_rects[static_cast<std::size_t>(side)] = rect{};
		const label_value_style style{.label_ink = ui_colors::sheet_stat_label, .value_ink = ui_colors::sheet_stat_value,
		                              .shadow = ui_colors::sheet_status_shadow};
		const int right_x = cr.x + cr.width - stat_column_pad_x;
		for (const stat_row& row : cat.rows)
		{
			const rect line{cr.x + stat_column_pad_x, y, right_x - cr.x - stat_column_pad_x, f.get_line_height()};
			m_stat_line.draw(target, f, row.label, f, row.value, line, right_x, style);
			if (row.defense)
			{
				// only the part scrolled into the pane answers a hover
				const rect hover_line{cr.x, y, cr.width, stat_row_h};
				const int top = std::max(hover_line.y, cr.y);
				const int bottom = std::min(hover_line.y + hover_line.height, cr.y + cr.height);
				if (bottom > top)
				{
					m_defense_rects[static_cast<std::size_t>(side)] =
						rect{hover_line.x, top, hover_line.width, bottom - top};
				}
			}
			y += stat_row_h;
		}
		m_stat_panes.end(target, side, scrollbar);
	}

	int character_sheet_dialog::page_content_height(int /*page*/) const
	{
		return 0; // the page never scrolls; only the two stat columns (nested scroll regions) do
	}

	void character_sheet_dialog::on_open(screen_context& ctx)
	{
		m_attributes_page.measure(ctx);
		m_professions.measure(ctx);
		m_statistics.measure(ctx);
	}

	int character_sheet_dialog::page_footer_height(int page) const
	{
		if (page == attributes_page)
		{
			return m_attributes_page.footer_height(); // the Apply / Reset band
		}
		if (page == professions_page)
		{
			return m_professions.footer_height(); // the Unlearn button's band, the same kit button height
		}
		return 0; // the Character tab's columns reach the window's bottom
	}

	void character_sheet_dialog::render_page_footer(renderer& target, int page, const rect& footer,
	                                                screen_context& ctx)
	{
		if (page == attributes_page)
		{
			m_attributes_page.render_footer(target, footer, ctx);
		}
		else if (page == professions_page)
		{
			m_professions.render_footer(target, footer, ctx);
		}
	}

	bool character_sheet_dialog::handle_page_footer_event(const event& incoming, int page, const rect& footer,
	                                                      screen_context& ctx)
	{
		if (page == attributes_page)
		{
			return m_attributes_page.handle_footer_event(incoming, footer, ctx);
		}
		if (page == professions_page)
		{
			return m_professions.handle_footer_event(incoming, footer, ctx);
		}
		return false;
	}

	int character_sheet_dialog::banner_bottom(const rect& area, screen_context& ctx)
	{
		const int banner_line2 = (area.y + banner_top) + ctx.dialog_font_bold.get_line_height();
		return banner_line2 + ctx.dialog_font_label.get_line_height() + banner_to_equip_gap;
	}

	void character_sheet_dialog::layout_page(int page, const rect& area, int /*top_y*/, screen_context& ctx)
	{
		if (page == attributes_page)
		{
			m_attributes_page.layout(rect{area.x + box_margin, area.y + box_margin, area.width - 2 * box_margin,
			                              std::max(0, area.height - 2 * box_margin)},
			                         ctx);
			return;
		}
		if (page == professions_page)
		{
			// no banner here (Character page only); the list fills the content area, in from its edges like the Character tab's boxes
			const int top = area.y + box_margin;
			m_professions.layout(rect{area.x + box_margin, top, area.width - 2 * box_margin,
			                          std::max(0, (area.y + area.height) - top - box_margin)},
			                     ctx);
			return;
		}
		if (page == statistics_page)
		{
			// like the Professions tab: no banner, the page fills the content area in from its edges
			m_statistics.layout(rect{area.x + box_margin, area.y + box_margin, area.width - 2 * box_margin,
			                         std::max(0, area.height - 2 * box_margin)},
			                    ctx);
			return;
		}
		ensure_doll(ctx);
		ensure_stats_init();

		const int content_top = banner_bottom(area, ctx);

		// the equipment bounding box: doll centred, slots at its far edges
		m_equip_box.x = area.x + box_margin;
		m_equip_box.width = area.width - 2 * box_margin;
		m_equip_box.y = content_top;

		const hb::shared::sprite_sheet::sprite_frame body = m_doll[doll_body].get_frame(0);
		const int center_x = m_equip_box.x + m_equip_box.width / 2;
		m_doll_anchor_x = center_x - body.pivot_x - body.logical_width() / 2;
		m_doll_anchor_y = (m_equip_box.y + box_inset) - body.pivot_y;
		m_dm = doll_metrics{m_doll_anchor_x, m_doll_anchor_y, m_doll_anchor_x + body.pivot_x,
		                    m_doll_anchor_y + body.pivot_y, body.logical_width(), body.logical_height()};

		place_slots(m_equip_box, m_dm);
		// the first weapon slot (place_slots appends the two weapon slots after the accessory columns)
		const int weapon_bottom = m_slot_rects[equip_left_col_count + equip_right_col_count].area.y + slot_size;
		m_equip_box.height = (weapon_bottom + box_inset) - m_equip_box.y;

		// the stats box fills the rest: two columns, each a category dropdown over a scrolling content area
		m_stats_box.x = area.x + box_margin;
		m_stats_box.width = area.width - 2 * box_margin;
		m_stats_box.y = m_equip_box.y + m_equip_box.height + box_gap;
		m_stats_box.height = std::max(0, (area.y + area.height) - m_stats_box.y - box_margin);

		// each column: a category dropdown over its pane, the two panes split by the kit's two_pane
		const int top = m_stats_box.y + stats_pad;
		const int content_y = top + stats_dropdown_h + stats_row_gap;
		const int content_h = std::max(0, (m_stats_box.y + m_stats_box.height - stats_pad) - content_y);
		m_stat_panes.layout(rect{m_stats_box.x + stats_pad, content_y, m_stats_box.width - 2 * stats_pad, content_h});
		const rect& left = m_stat_panes.box(pane_side::left);
		const rect& right = m_stat_panes.box(pane_side::right);
		m_cat_left.set_bounds(rect{left.x, top, left.width, stats_dropdown_h});
		m_cat_right.set_bounds(rect{right.x, top, right.width, stats_dropdown_h});

		const std::vector<stat_category> cats = all_categories(m_stats, m_items);
		m_stat_panes.set_content_height(
			pane_side::left, category_content_height(cats[static_cast<std::size_t>(m_cat_left.selected())]));
		m_stat_panes.set_content_height(
			pane_side::right, category_content_height(cats[static_cast<std::size_t>(m_cat_right.selected())]));
	}

	void character_sheet_dialog::render_contents(renderer& target, int page, const rect& area, screen_context& ctx)
	{
		if (page == attributes_page)
		{
			m_attributes_page.render(target, ctx);
			return;
		}
		if (page == professions_page)
		{
			m_professions.render(target, ctx);
			return;
		}
		if (page == statistics_page)
		{
			m_statistics.render(target, ctx);
			return;
		}
		draw_banner(target, ctx, area);

		// equipment box (doll + slots)
		draw_pane_box(target, m_equip_box, ui_colors::pane_fill_faint);
		draw_doll(target, ctx, m_doll_anchor_x, m_doll_anchor_y);
		for (std::size_t i = 0; i < m_slot_rects.size(); ++i)
		{
			const slot_rect& s = m_slot_rects[i];
			draw_slot(target, ctx, s.area, s.equip_position, s.weapon, static_cast<int>(i) == m_hover_slot);
		}

		// stats box: two columns - a category dropdown over a scrolling content area each
		draw_pane_box(target, m_stats_box, ui_colors::pane_fill_faint);
		draw_stat_column(target, ctx, pane_side::left, m_cat_left.selected());
		draw_stat_column(target, ctx, pane_side::right, m_cat_right.selected());
		font& f = ctx.dialog_font_label;
		m_cat_left.render_closed(target, f);
		m_cat_right.render_closed(target, f);
	}

	void character_sheet_dialog::render_page_overlay(renderer& target, int page, screen_context& ctx)
	{
		if (page == statistics_page)
		{
			m_statistics.render_overlay(target, ctx); // the section list
			return;
		}
		if (page != character_page)
		{
			return; // the dropdowns are the Character tab's
		}
		// the open dropdown's option list draws LAST, unclipped, so it sits over everything
		font& f = ctx.dialog_font_label;
		m_cat_left.render_popup(target, f);
		m_cat_right.render_popup(target, f);
	}

	void character_sheet_dialog::render_cursor_overlay(renderer& target, screen_context& ctx,
	                                                   const tooltip_style::scope& tip)
	{
		// mid-drag, the held item's tooltip (as the bag does); the manager scales this pass about the cursor
		if (m_drag_row_id != 0)
		{
			inventory_panel::render_held_tooltip(target, ctx, tip, m_items, m_drag_row_id);
			return;
		}
		if (active_page() == professions_page)
		{
			m_professions.render_tooltip(target, ctx, tip);
			return;
		}
		if (active_page() != character_page)
		{
			return; // the slot and doll tooltips are the Character tab's
		}
		// the Defense row under the cursor opens its per-part breakdown (none while a dropdown list covers it)
		if (m_hover_defense && !page_has_open_popup(character_page))
		{
			render_defense_tooltip(target, ctx, tip);
			return;
		}
		// the equip slot under the cursor shows its item's tooltip; an EMPTY slot shows a label naming the slot.
		if (m_hover_slot >= 0 && m_hover_slot < static_cast<int>(m_slot_rects.size()))
		{
			const int slot_pos = m_slot_rects[static_cast<std::size_t>(m_hover_slot)].equip_position;
			const panel_item* worn = equipped_in(slot_pos);
			if (worn != nullptr)
			{
				inventory_panel::render_item_tooltip(target, ctx, tip, *worn);
			}
			else
			{
				draw_hint_tooltip(target, tip, ctx.dialog_font_label, lang::get(slot_lang_id(slot_pos)), ctx.mouse_x,
				                  ctx.mouse_y, target.ui_width(), dialog_view_height);
			}
			return;
		}
		// ...and if the cursor is instead over a piece drawn on the doll FIGURE (not a slot), show that item's
		// tooltip too, the same way a hovered bag item does (m_hover_worn_row_id is set for both slot + doll hover).
		if (m_hover_worn_row_id != 0)
		{
			for (const panel_item& item : m_items)
			{
				if (item.row_id == m_hover_worn_row_id)
				{
					inventory_panel::render_item_tooltip(target, ctx, tip, item);
					return;
				}
			}
		}
	}

	void character_sheet_dialog::render_defense_tooltip(renderer& target, screen_context& ctx,
	                                                    const tooltip_style::scope& tip)
	{
		// the row strings are rebuilt only when the combat numbers they show change
		const defense_key key{m_stats.defense, m_stats.defense_roll_min_pct, m_stats.defense_flat_cap_pct,
		                      m_stats.block_chance_pct};
		const float overlay_scale = tip.scale();
		const tooltip_style::fonts faces = tooltip_style::bind_fonts(
			ctx, tip, font_face::general_bold, tooltip_style::item_name_scale, tooltip_style::item_stat_scale,
			tooltip_style::item_desc_scale);
		const tooltip_style::section_faces section_faces{
			.name = faces.name,
			.name_scale = tooltip_style::item_name_scale,
			.stat = faces.stat,
			.stat_scale = tooltip_style::item_stat_scale,
			.desc = rich_text::faces{faces.desc, nullptr, nullptr, nullptr, tooltip_style::item_desc_scale}};
		if (!m_defense_built || key != m_defense_key || overlay_scale != m_defense_scale)
		{
			const auto part = [&](std::string_view label_id, std::size_t location)
			{
				return tooltip_style::stat_line{.text = std::string(lang::get(label_id)),
				                                .value = defense_range_text(key.defense[location], key.roll_min_pct)};
			};
			std::vector<tooltip_style::stat_line>& rows = m_defense_content.stats;
			rows.clear();
			rows.push_back(part("charsheet.defense_body", body_defense));
			rows.push_back(part("charsheet.defense_legs", legs_defense));
			rows.push_back(part("charsheet.defense_arms", arms_defense));
			rows.push_back(part("charsheet.defense_head", head_defense));
			// the Shield row shows only with a shield worn: it blocks, or carries a defense of its own
			if (key.block_chance_pct > 0 || key.defense[shield_defense] > 0)
			{
				rows.push_back(part("charsheet.defense_shield", shield_defense));
			}
			// the cap note is the closing description, wrapped once here rather than every frame
			const std::string note = lang::format("charsheet.defense_note", {std::to_string(key.flat_cap_pct)});
			m_defense_content.desc = rich_text::layout(rich_text::parse(note, {}, rich_text::all_syntax),
			                                           section_faces.desc, tooltip_style::desc_wrap);
			m_defense_key = key;
			m_defense_scale = overlay_scale;
			m_defense_built = true;
		}
		const rect size = tooltip_style::measure_sections(section_faces, m_defense_content);
		const tooltip_style::anchor_point at =
			tooltip_style::cursor_anchor(ctx, tip, size.width, size.height, dialog_view_height);
		tooltip_style::draw_sections(target, section_faces, m_defense_content,
		                             rect{at.x, at.y, size.width, size.height});
	}

	bool character_sheet_dialog::page_has_open_popup(int page) const
	{
		if (page == statistics_page)
		{
			return m_statistics.has_open_popup();
		}
		return page == character_page && (m_cat_left.is_open() || m_cat_right.is_open());
	}

	bool character_sheet_dialog::handle_page_event(const event& incoming, int page, screen_context& ctx)
	{
		if (page == attributes_page)
		{
			m_hover_slot = -1; // the Character tab's hover never carries over
			m_hover_worn_row_id = 0;
			return m_attributes_page.handle_event(incoming, ctx);
		}
		if (page == professions_page)
		{
			m_hover_slot = -1; // the Character tab's hover never carries over
			m_hover_worn_row_id = 0;
			return m_professions.handle_event(incoming, ctx);
		}
		if (page == statistics_page)
		{
			m_hover_slot = -1;
			m_hover_worn_row_id = 0;
			return m_statistics.handle_event(incoming, ctx);
		}
		// a live drag keeps move/release here; the release resolves the drop (the bag unequips, nothing else
		// changes), and since m_items is never mutated there is no snap-back
		if (m_drag_row_id != 0 && is_mouse_event(incoming))
		{
			if (incoming.type == event_type::mouse_button_up && incoming.button == mouse_button::left)
			{
				static_cast<void>(end_item_drag(ctx));
				m_drag_row_id = 0;
				m_armed_row_id = 0;
			}
			return true; // swallow everything else mid-drag
		}

		bool changed = false;
		// the hover first, so it stays current whoever consumes the event; none while a dropdown list is open,
		// so the wash never bleeds under the popup
		if (is_mouse_event(incoming) && incoming.type != event_type::mouse_wheel)
		{
			m_hover_slot = -1;
			m_hover_worn_row_id = 0;
			m_hover_defense = false;
			if (!page_has_open_popup(character_page))
			{
				// the rects are in the same dialog space as the event (as the slot rects are)
				for (const rect& row : m_defense_rects)
				{
					m_hover_defense = m_hover_defense || (row.width > 0 && row.contains(incoming.x, incoming.y));
				}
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
				m_hover_worn_row_id = worn_item_at(incoming.x, incoming.y, ctx);
			}
		}
		// an armed press becomes a drag past the threshold, so a stationary press can still double-click-unequip
		if (m_armed_row_id != 0 && incoming.type == event_type::mouse_move)
		{
			if (std::abs(incoming.x - m_drag_press_x) > drag_start_threshold ||
			    std::abs(incoming.y - m_drag_press_y) > drag_start_threshold)
			{
				begin_equip_drag(m_armed_row_id, ctx);
				return true;
			}
		}
		// an armed press released without dragging is a click: drop the arm (the double-click latch has it)
		if (m_armed_row_id != 0 && incoming.type == event_type::mouse_button_up)
		{
			m_armed_row_id = 0;
			return true;
		}

		// report a category switch so the owner persists it across the next open (the dialog is recreated each time)
		const auto emit_category = [&]
		{
			if (changed && m_on_category_change)
			{
				m_on_category_change(m_cat_left.selected(), m_cat_right.selected());
			}
		};
		// an open category dropdown gets first refusal (its list + wheel)
		if (m_cat_left.is_open())
		{
			if (m_cat_left.handle_event(incoming, changed))
			{
				emit_category();
				return true;
			}
		}
		if (m_cat_right.is_open())
		{
			if (m_cat_right.handle_event(incoming, changed))
			{
				emit_category();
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
			emit_category();
			return true;
		}
		if (m_cat_right.handle_event(incoming, changed))
		{
			if (m_cat_right.is_open())
			{
				m_cat_left.close();
			}
			emit_category();
			return true;
		}

		// each content column owns its scroll
		if (is_mouse_event(incoming) && m_stat_panes.handle_event(incoming))
		{
			return true;
		}

		if (incoming.type != event_type::mouse_button_down || incoming.button != mouse_button::left)
		{
			return false;
		}
		const bool is_double = m_double_click_timer > 0.0 &&
		                       std::abs(incoming.x - m_double_click_x) <= item_double_click_slop &&
		                       std::abs(incoming.y - m_double_click_y) <= item_double_click_slop;
		m_double_click_timer = is_double ? 0.0 : item_double_click_window;
		m_double_click_x = incoming.x;
		m_double_click_y = incoming.y;
		if (!is_double)
		{
			// a single press on a worn item (resolved by the hover update above) ARMS a drag; empty space falls
			// through so the base drags the whole window
			const std::uint64_t worn_row_id = m_hover_worn_row_id;
			if (worn_row_id != 0 && ctx.shift_down && ctx.insert_chat_item_link)
			{
				// HB-0844: Shift+click on a worn piece puts its chat link in the open chat input
				const auto linked = std::ranges::find(m_items, worn_row_id, &panel_item::row_id);
				if (linked != m_items.end() && linked->uiid != 0 && ctx.insert_chat_item_link(linked->uiid))
				{
					return true;
				}
			}
			if (worn_row_id != 0)
			{
				m_armed_row_id = worn_row_id; // armed = a worn item is held but the cursor has not moved past the threshold
				m_drag_press_x = incoming.x;
				m_drag_press_y = incoming.y;
				return true;
			}
			return false;
		}

		// double-click a worn piece (its slot or the doll figure) to take it off - the same hit test a press arms by
		if (const std::uint64_t worn_row_id = worn_item_at(incoming.x, incoming.y, ctx); worn_row_id != 0)
		{
			if (m_on_unequip)
			{
				m_on_unequip(worn_row_id);
			}
			return true;
		}
		return false;
	}

	void character_sheet_dialog::update(double step_seconds)
	{
		closable_dialog::update(step_seconds);
		m_stat_panes.update(step_seconds);
		m_professions.update(step_seconds);
		m_statistics.update(step_seconds);
		m_attributes_page.update(step_seconds);
		if (m_double_click_timer > 0.0)
		{
			m_double_click_timer = std::max(0.0, m_double_click_timer - step_seconds);
		}
		// the Attributes tab shows the unspent count as a badge and breathes while points remain (0..1)
		if (m_badge_shown != m_stats.unspent_points)
		{
			m_badge_shown = m_stats.unspent_points;
			set_tab_badge(attributes_page, m_badge_shown);
		}
		m_pulse_phase += step_seconds * pulse_speed;
		set_tab_pulse(attributes_page, m_stats.unspent_points > 0 ? 0.5 + 0.5 * std::sin(m_pulse_phase) : 0.0);
	}

#ifdef DEF_CLAUDE_TESTING
	// (see .claude/design/decisions/agent-test-harness.md)
	void character_sheet_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		if (active_page() == attributes_page)
		{
			m_attributes_page.agent_widgets(out, agent_footer_rect(ctx));
			return;
		}
		if (active_page() == professions_page)
		{
			m_professions.agent_widgets(out, agent_footer_rect(ctx));
			return;
		}
		if (active_page() == statistics_page)
		{
			m_statistics.agent_widgets(out);
			return;
		}
		// the 11 equip slots in layout order (the slot index); an empty one is reported too, disabled, because it is a
		// drop target and not a source. `value` names the slot (Head, Body, ...), `label` the worn item
		for (std::size_t i = 0; i < m_slot_rects.size(); ++i)
		{
			const slot_rect& cell = m_slot_rects[i];
			const panel_item* worn = equipped_in(cell.equip_position);
			add_widget_value(out, "slot" + std::to_string(i), widget_kind::slot,
			                 worn != nullptr ? item_text::instance_name(ctx.content, worn->name, worn->affix_id)
			                                 : std::string{},
			                 cell.area,
			                 std::string(lang::get(slot_lang_id(cell.equip_position))),
			                 worn != nullptr);
			agent_widget& widget = out.back();
			widget.slot = static_cast<int>(i);
			if (worn != nullptr)
			{
				widget.item_id = worn->item_id;
				widget.quantity = worn->quantity;
			}
		}
	}
#endif

	void character_sheet_dialog::cancel_page_press()
	{
		m_attributes_page.cancel_press();
		m_armed_row_id = 0; // no equip drag may begin from a press the modal took
		m_stat_panes.cancel_press();
		m_professions.cancel_press();
		m_statistics.cancel_press();
	}

} // namespace hb::client
