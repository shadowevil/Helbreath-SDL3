#include "character_sheet_dialog.h"

#include "appearance_colors.h"
#include "asset_ids.h"
#include "sound_manager.h"
#include "content_box.h" // draw_kit_button (the Level-Up footer button)
#include "item_catalog.h"
#include "item_ui_constants.h"
#include "lang.h"
#include "panel.h" // draw_outline (the 1px box border)
#include "screen.h"
#include "sprite.h"
#include "ui_colors.h"

#include "shared/game/item.h"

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
	namespace
	{

		namespace game = hb::shared::game;

		constexpr int slot_size = 28; // square equip slot (uniform, no caption)
		constexpr int box_inset = 5;  // inner padding inside a bordered box (tightened so the stats box gets more room)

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

		// the on-doll equip overlay anchor table + doll reference point now live in item_ui_constants.h (doll_anchors,
		// doll_anchor_offset), shared with the portrait and dev doll views.

		// back-to-front draw order for the equipped overlays on the doll: leggings, shirt, feet, chest armor, helm,
		// then the cape OVER the armor, then the hands. A lower number draws first (further back). The cape art bakes
		// a body-shaped hole (the figure + armor show through the cutout), so drawing the whole cape over the armor
		// reads correctly - the clasps land on top while the drape frames the figure. Pieces with no doll overlay
		// (rings, amulet) get a middle value - they never draw, so it is moot.
		int equip_layer_order(int equip_position)
		{
			using ep = game::equip_position;
			switch (static_cast<ep>(equip_position))
			{
			case ep::pants: return 1;      // leggings
			case ep::arms: return 2;       // shirt
			case ep::leggings: return 3;   // feet / boots
			case ep::body: return 4;       // chest armor
			case ep::head: return 5;       // helm
			case ep::back: return 6;       // cape - over the body + armor (its body cutout shows the figure through)
			case ep::right_hand:
			case ep::two_hand: return 7;   // main hand
			case ep::left_hand: return 8;  // off hand
			default: return 4;             // accessories with no doll overlay (order is moot - they do not draw)
			}
		}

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

		// the player's derived combat numbers, computed from the equipped items + the streamed scaling config, so the
		// Combat column mirrors what the server would roll. Total defense is the sum of every worn armor piece's
		// defense (non-armor items carry 0 from the server). The Damage range is the equipped weapon's range - or the
		// bare-hand range when no weapon is worn - scaled by the STR bonus exactly as handle_attack does:
		// total = round(roll * (1 + str_frac)), str_frac ramping 0..(bonus_bp/1000) linearly across stat_base..stat_cap.
		struct combat_derived
		{
			int defense = 0;      // worn armour + every active status's flat bonus (what the server mitigates with)
			int worn_defense = 0; // the worn half alone, so the buff can be shown as the difference it makes
			int damage_min = 0;
			int damage_max = 0;
			int damage_reduction_pct = 0; // min(cap, defense/(defense+k)) * 100 - mirrors the server's mitigation
			double attack_speed = 0.0;    // full swings per second (1000 / attack_swing_ms)
			double dps = 0.0;             // average damage x attack_speed
		};

		combat_derived compute_combat(const character_sheet_dialog::sheet_stats& s, std::span<const panel_item> items)
		{
			combat_derived out;
			int base_min = s.hand_damage_min;
			int base_max = s.hand_damage_max;
			bool weapon_worn = false;
			for (const panel_item& item : items)
			{
				if (item.location != static_cast<int>(game::item_location::equipped))
				{
					continue;
				}
				out.defense += item.defense; // non-armor items carry 0, so summing every worn piece is safe
				// the equipped WEAPON replaces the bare-hand range (the first worn weapon with a real range wins, as on
				// the server); anything else worn is armor/accessory and does not change the roll range.
				if (!weapon_worn && item.item_type == static_cast<int>(game::item_type::weapon) && item.damage_max > 0)
				{
					base_min = item.damage_min;
					base_max = item.damage_max;
					weapon_worn = true;
				}
			}
			// ACTIVE STATUSES MOVE DEFENCE TOO, and the sheet has to say so. A Defense Shield adds a flat bonus in
			// the same unit as items.defense (.claude/design/plans/spells.md 4.41), the server mitigates with the sum, and a
			// sheet that showed only the worn half would quietly under-report the Damage Reduction for the whole 60
			// seconds the buff is up. The worn total is kept beside it so the buff can be displayed as its own term
			// rather than vanishing into one number.
			out.worn_defense = out.defense;
			out.defense = std::max(0, out.defense + s.status_defense_bonus);
			const int strength = s.attributes[0];
			const double span = static_cast<double>(std::max(1, s.stat_cap - s.stat_base));
			const double str_frac =
				std::clamp(static_cast<double>(strength - s.stat_base) / span, 0.0, 1.0) * (s.str_damage_bonus_bp / 1000.0);
			out.damage_min = static_cast<int>(std::lround(base_min * (1.0 + str_frac)));
			out.damage_max = static_cast<int>(std::lround(base_max * (1.0 + str_frac)));
			// percentage-defense mitigation, exactly as the server rolls it: reduction = min(cap, defense/(defense + k))
			const double k = static_cast<double>(std::max(1, s.defense_k));
			const double raw_reduction = static_cast<double>(out.defense) / (static_cast<double>(out.defense) + k);
			out.damage_reduction_pct = std::min(s.defense_cap_pct, static_cast<int>(std::lround(raw_reduction * 100.0)));
			// attack speed (full swings per second) + DPS (average damage across that cadence)
			out.attack_speed = s.attack_swing_ms > 0 ? 1000.0 / static_cast<double>(s.attack_swing_ms) : 0.0;
			const double avg_damage = (static_cast<double>(out.damage_min) + static_cast<double>(out.damage_max)) / 2.0;
			out.dps = avg_damage * out.attack_speed;
			return out;
		}

		// the selectable stat categories, built from the live values the client has. Either column's dropdown picks a
		// category (two visible at a time). The Combat category derives Defense + potential Damage from the worn items
		// (see compute_combat); the rest are read straight off the streamed stats.
		std::vector<stat_category> all_categories(const character_sheet_dialog::sheet_stats& s,
		                                          std::span<const panel_item> items)
		{
			const auto over = [](std::uint64_t a, std::uint64_t b) { return std::format("{} / {}", a, b); };
			// the seven primary attributes in canonical order (str, vit, dex, int, mag, spi, agi), shown with their FULL
			// names in standard casing (reusing the character-creation labels) - there is room in the wider dialog.
			constexpr std::array<std::string_view, 7> attribute_ids{"charcreate.strength",     "charcreate.vitality",
			                                                       "charcreate.dexterity",    "charcreate.intelligence",
			                                                       "charcreate.magic",        "charcreate.spirit",
			                                                       "charcreate.agility"};
			std::vector<stat_row> attribute_rows;
			for (std::size_t i = 0; i < std::size(attribute_ids); ++i)
			{
				attribute_rows.push_back({lang::get(attribute_ids[i]), std::format("{}", s.attributes[i])});
			}
			const combat_derived combat = compute_combat(s, items);
			return {
				{lang::get("charsheet.attributes"), std::move(attribute_rows)},
				{lang::get("charsheet.combat"),
				 {{lang::get("charsheet.damage"), std::format("{}-{}", combat.damage_min, combat.damage_max)},
				  {lang::get("charsheet.attack_speed"), std::format("{:.2f}/s", combat.attack_speed)},
				  {lang::get("charsheet.dps"), std::format("{:.1f}", combat.dps)},
				  // Defense reads "65 (+15)" while a status is adding to it: the total the server actually mitigates
				  // with, and the buffed term spelled out beside it so a player can see it arrive and see it lapse.
				  // The signed format covers an affliction that SUBTRACTS - "(-5)" rather than "(+-5)" - because
				  // nothing here decides that a status is a boon.
				  {lang::get("charsheet.defense"),
				   combat.defense == combat.worn_defense
				       ? std::format("{}", combat.defense)
				       : std::format("{} ({:+})", combat.defense, combat.defense - combat.worn_defense)},
				  {lang::get("charsheet.damage_reduction"), std::format("{}%", combat.damage_reduction_pct)}}},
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

		void draw_stat_line(renderer& target, font& f, int left_x, int right_x, int y, std::string_view label,
		                    std::string_view value)
		{
			f.draw_text_shadowed(target, label, left_x, y, stat_label_color, status_shadow);
			f.draw_text_shadowed(target, value, right_x - f.measure_text(value), y, stat_value_color, status_shadow);
		}

		// the display name of an EMPTY equip slot (what goes there), shown as a hover tooltip. Keyed by equip_position;
		// the strings are the shared item.equip.* labels (Head, Body, Cape, One-Handed, ...).
		std::string_view slot_lang_id(int equip_position)
		{
			using ep = game::equip_position;
			switch (static_cast<ep>(equip_position))
			{
			case ep::head: return "item.equip.head";
			case ep::body: return "item.equip.body";
			case ep::arms: return "item.equip.arms";
			case ep::pants: return "item.equip.pants";
			case ep::leggings: return "item.equip.leggings";
			case ep::neck: return "item.equip.neck";
			case ep::back: return "item.equip.back";
			case ep::right_hand: return "item.equip.right_hand";
			case ep::two_hand: return "item.equip.two_hand";
			case ep::left_hand: return "item.equip.left_hand";
			case ep::right_finger: return "item.equip.right_finger";
			case ep::left_finger: return "item.equip.left_finger";
			default: return "item.equip.head";
			}
		}

		constexpr color tooltip_fill{18, 16, 15, 235};
		constexpr color tooltip_border{120, 108, 88, 255};
		constexpr color tooltip_text{206, 198, 180, 255};
		constexpr int label_tooltip_pad = 5;         // inner padding around the single text line
		constexpr int label_tooltip_offset_x = 14;   // offset from the cursor so the pointer never covers the text
		constexpr int label_tooltip_offset_y = 18;
		constexpr int label_tooltip_flip_gap = 6;    // the gap kept when the box flips to the other side of the cursor

		// a small one-line tooltip box at the cursor (empty-slot label), like the item tooltip. Drawn inside the
		// manager's scale-about-cursor scope, so the dialog-density face it uses is finally drawn at the density it
		// is baked at; kept on-screen by flipping to the other side of the cursor near the right/bottom edges.
		void draw_label_tooltip(renderer& target, screen_context& ctx, std::string_view text)
		{
			font& f = ctx.dialog_font_label;
			const int tw = f.measure_text(text);
			const int th = f.get_line_height();
			const int bw = tw + 2 * label_tooltip_pad;
			const int bh = th + 2 * label_tooltip_pad;
			constexpr int ui_view_height = 480; // the UI view is always 480 tall (renderer: ui_width() x 480)
			// the room the box has in the scope's own logical space - see cursor_overlay_bounds
			const float overlay_scale = target.active_ui_scale();
			const overlay_bounds x_range = cursor_overlay_bounds(overlay_scale, ctx.mouse_x, bw, target.ui_width());
			const overlay_bounds y_range = cursor_overlay_bounds(overlay_scale, ctx.mouse_y, bh, ui_view_height);
			int x = ctx.mouse_x + label_tooltip_offset_x;
			int y = ctx.mouse_y + label_tooltip_offset_y;
			if (x > x_range.high) x = ctx.mouse_x - bw - label_tooltip_flip_gap;
			if (y > y_range.high) y = ctx.mouse_y - bh - label_tooltip_flip_gap;
			x = std::clamp(x, x_range.low, x_range.high);
			y = std::clamp(y, y_range.low, y_range.high);
			const rect box{x, y, bw, bh};
			target.fill_rect(box, tooltip_fill);
			draw_outline(target, box, tooltip_border);
			f.draw_text_shadowed(target, text, box.x + label_tooltip_pad, box.y + label_tooltip_pad, tooltip_text,
			                     status_shadow);
		}

	} // namespace

	character_sheet_dialog::character_sheet_dialog()
		: closable_dialog(dialog_id::character_sheet, std::string(lang::get("charsheet.title")), dialog_tier::normal),
		  m_doll("sheet_doll")
	{
		set_size(335, 392); // 25% wider than the original 268 so the stat columns + combat lines breathe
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
		for (const stat_category& cat : all_categories(m_stats, m_items))
		{
			names.emplace_back(cat.label);
		}
		m_cat_left.set_options(names);
		m_cat_right.set_options(names);
		// restore the player's last-picked categories (fed by the owner); defaults are Attributes + Combat. Clamp in
		// case the category list shrank since the choice was made.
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
		static_cast<void>(m_doll.load_group(
			ctx.target, ctx.archives, std::format("sprites/equip_doll_{}", sex == 1 ? "female" : "male")));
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
		int off_x = 0;
		int off_y = 0;
		if (!doll_anchor_offset(item.equip_position, sex, off_x, off_y))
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
		// the worn item whose on-doll art the point actually lands ON, tested PIXEL-PERFECT (with a small margin,
		// like the inventory) against each equip frame's opaque silhouette. A bounding-box test let a piece with a
		// large transparent frame - the cape, whose art bakes a body-shaped HOLE - swallow clicks meant for the
		// armor showing through that hole; testing the real silhouette lets those pass to the piece underneath.
		// The front-most (highest layer_order) OPAQUE hit wins.
		constexpr int doll_hit_margin = 2; // matches the inventory's slight grab margin
		m_equip_masks.ensure_loaded(ctx.archives, "sprites/item_atlases", item_catalog::equip_atlas_sprite);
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
			// hit_test folds in the frame pivot exactly as sprite::draw does, so rel is the cursor relative to the
			// piece's DRAW ORIGIN (draw_x/draw_y). A transparent spot (the cape's cutout) simply misses here.
			if (!m_equip_masks.hit_test(frame, local_x - draw_x, local_y - draw_y, doll_hit_margin))
			{
				continue;
			}
			// pick the VISUALLY front-most piece: draw_doll draws by equip_layer_order, so the highest order is on
			// top. >= keeps the later m_items entry on a tie, mirroring draw_doll's stable_sort tie order.
			if (const int order = equip_layer_order(item.equip_position); order >= best_order)
			{
				best_order = order;
				hit = item.guid;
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
		const hb::shared::sprite_sheet::sprite_frame f =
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
		const hb::shared::sprite_sheet::sprite_frame body = m_doll[0].get_frame(0);
		const int hair = m_look.hair_style % game::appearance_hair_style_count;

		m_doll[0].draw_tinted(target, 0, anchor_x, anchor_y, tints.skin);
		m_doll[1].draw_tinted(target, 0, anchor_x, anchor_y, tints.underwear);
		m_doll[2].draw_tinted(target, static_cast<std::size_t>(hair), anchor_x, anchor_y, tints.hair);

		// collect the drawable equipped overlays, then draw them in the layer order (so a shirt sits over leggings,
		// a helm over hair, the cape over the armor, etc.) regardless of the order the items arrived in. The cape's
		// body cutout shows the figure through, so drawing it over the armor reads correctly.
		struct doll_overlay
		{
			int frame;
			int draw_x;
			int draw_y;
			int order;
			std::uint64_t guid;
		};
		std::vector<doll_overlay> overlays;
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
			overlays.push_back({frame, draw_x, draw_y, equip_layer_order(item.equip_position), item.guid});
		}
		std::stable_sort(overlays.begin(), overlays.end(),
		                 [](const doll_overlay& a, const doll_overlay& b) { return a.order < b.order; });
		sprite& equip = ctx.item_atlases[item_catalog::equip_atlas_sprite];
		for (const doll_overlay& o : overlays)
		{
			equip.draw(target, static_cast<std::size_t>(o.frame), o.draw_x, o.draw_y);
			if (o.guid == m_hover_worn_guid)
			{
				equip.draw_tinted_additive(target, static_cast<std::size_t>(o.frame), o.draw_x, o.draw_y,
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
		const int row_step = slot_size + 2;
		const int left_x = box.x + box_inset;
		const int right_x = box.x + box.width - box_inset - slot_size;
		const int col_top = box.y + box_inset;

		const std::array<ep, 5> left_col{ep::head, ep::body /*chest*/, ep::arms /*shirt*/, ep::pants /*leggings*/,
		                                 ep::leggings /*boots*/};
		const std::array<ep, 4> right_col{ep::neck /*necklace*/, ep::back /*cape*/, ep::right_finger, ep::left_finger};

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

		const int weapon_y = std::max(dm.top + dm.height, col_top + 5 * row_step) + 3;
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

		content_top = line2 + small.get_line_height() + 2; // tightened gap so the doll box seats higher
	}

	void character_sheet_dialog::draw_slot(renderer& target, screen_context& ctx, const rect& cell,
	                                       int equip_position, bool weapon)
	{
		target.fill_rect(cell, slot_fill);
		draw_outline(target, cell, weapon ? weapon_slot_border : slot_border);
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
		const hb::shared::sprite_sheet::sprite_frame f = icons.get_frame(static_cast<std::size_t>(frame));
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
			icons.draw(target, static_cast<std::size_t>(frame), icon_x, icon_y);
			if (worn->guid == m_hover_worn_guid)
			{
				icons.draw_tinted_additive(target, static_cast<std::size_t>(frame), icon_x, icon_y,
				                           ui_colors::item_hover_highlight);
			}
			return;
		}
		// too big for the slot: downscale slightly toward the slot (never below half) and scissor-clip to the cell
		// so the edges do not bleed past the slot border. Aims a touch larger than the slot (fit_factor) so only a
		// thin margin is trimmed rather than shrinking the whole icon. The hover feedback rides the slot wash.
		constexpr double fit_factor = 1.15;
		const double scale =
			std::clamp(static_cast<double>(slot_dim) * fit_factor / std::max(icon_w, icon_h), 0.5, 1.0);
		const int scaled_w = std::max(1, static_cast<int>(std::lround(icon_w * scale)));
		const int scaled_h = std::max(1, static_cast<int>(std::lround(icon_h * scale)));
		const rect dest{cx - scaled_w / 2, cy - scaled_h / 2, scaled_w, scaled_h};
		// clip 1px INSIDE the slot border on every side, so a slightly-oversized icon is trimmed to the inner well
		// and never bleeds onto the border line.
		target.push_clip(rect{cell.x + 1, cell.y + 1, cell.width - 2, cell.height - 2});
		icons.draw_scaled(target, static_cast<std::size_t>(frame), dest);
		target.pop_clip();
	}

	void character_sheet_dialog::draw_stat_column(renderer& target, screen_context& ctx, scroll_view& scroll,
	                                              const rect& content_box, int category_index)
	{
		const std::vector<stat_category> cats = all_categories(m_stats, m_items);
		target.fill_rect(content_box, stat_box_fill);
		draw_outline(target, content_box, box_border);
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

	namespace
	{
		constexpr int level_up_btn_w = 73; // kit_btn_l baked size (was a stale 74x17; the current bake is 73x19)
		constexpr int level_up_btn_h = 19;
		constexpr int footer_pad = 3; // tightened band around the Level-Up button

		// the Level-Up button, anchored bottom-right of the footer band
		[[nodiscard]] rect level_up_button_rect(const rect& footer)
		{
			return rect{footer.x + footer.width - level_up_btn_w - footer_pad,
			            footer.y + (footer.height - level_up_btn_h) / 2, level_up_btn_w, level_up_btn_h};
		}
	} // namespace

	int character_sheet_dialog::page_footer_height(int /*page*/) const
	{
		return level_up_btn_h + 2 * footer_pad; // a fixed band for the Level-Up button
	}

	void character_sheet_dialog::render_page_footer(renderer& target, int /*page*/, const rect& footer,
	                                                screen_context& ctx)
	{
		// a subtle separator above the band, then the Level-Up button (the unspent-points count was removed - the
		// pulsing Level-Up button IS the "you have points" signal now, see the brightness pulse below).
		target.fill_rect(rect{footer.x, footer.y, footer.width, 1}, color{90, 78, 60, 180});
		const rect button = level_up_button_rect(footer);
		draw_kit_button(target, ctx.ui_widgets[ui_widgets::buttons], ctx.dialog_font_label, button,
		                lang::get("charsheet.level_up"), ui_widgets::kit_btn_l_normal, m_level_up_hover, false);
		// when points are waiting to spend, pulse the button brightness (a gentle additive breathe) so it draws the
		// eye without a separate badge. Re-draw the button's OWN art additively (not a flat rect) so the glow is
		// exactly the button's shape + size. m_points_pulse is a 0..1 triangle driven in update().
		if (m_stats.unspent_points > 0)
		{
			const auto glow = static_cast<std::uint8_t>(std::lround(130.0 * m_points_pulse));
			ctx.ui_widgets[ui_widgets::buttons].draw_tinted_additive(target, ui_widgets::kit_btn_l_normal, button.x,
			                                                         button.y, color{255, 232, 168, glow});
		}
	}

	bool character_sheet_dialog::handle_page_footer_event(const event& incoming, int /*page*/, const rect& footer,
	                                                      screen_context& ctx)
	{
		const rect button = level_up_button_rect(footer);
		if (incoming.type == event_type::mouse_move)
		{
			m_level_up_hover = button.contains(incoming.x, incoming.y);
			return false;
		}
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left &&
		    button.contains(incoming.x, incoming.y) && m_on_level_up)
		{
			ctx.audio.play_ui_click();
			m_on_level_up();
			return true;
		}
		return false;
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

		const hb::shared::sprite_sheet::sprite_frame body = m_doll[0].get_frame(0);
		const int center_x = m_equip_box.x + m_equip_box.width / 2;
		m_doll_anchor_x = center_x - body.pivot_x - body.logical_width() / 2;
		m_doll_anchor_y = (m_equip_box.y + box_inset) - body.pivot_y;
		m_dm = doll_metrics{m_doll_anchor_x, m_doll_anchor_y, m_doll_anchor_x + body.pivot_x,
		                    m_doll_anchor_y + body.pivot_y, body.logical_width(), body.logical_height()};

		place_slots(m_equip_box, m_dm);
		const int weapon_bottom = m_slot_rects[9].area.y + slot_size;
		m_equip_box.height = (weapon_bottom + box_inset) - m_equip_box.y;

		// the stats box fills the rest: two columns, each a category dropdown over a scrolling content area
		m_stats_box.x = area.x + 2;
		m_stats_box.width = area.width - 4;
		m_stats_box.y = m_equip_box.y + m_equip_box.height + 4;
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
		const std::vector<stat_category> cats = all_categories(m_stats, m_items);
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
		draw_outline(target, m_equip_box, box_border);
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
		draw_outline(target, m_stats_box, box_border);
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

	void character_sheet_dialog::render_cursor_overlay(renderer& target, screen_context& ctx)
	{
		// while dragging a worn item off, show ITS tooltip (the held-item tooltip, per source - same as the bag);
		// otherwise the tooltip for the equip slot under the cursor. The manager scales this pass about the mouse,
		// so the tooltip hangs off the cursor at the same size as the window.
		if (m_drag_guid != 0)
		{
			inventory_panel::render_held_tooltip(target, ctx, m_items, m_drag_guid);
			return;
		}
		// the equip slot under the cursor shows its item's tooltip; an EMPTY slot shows a label naming the slot.
		if (m_hover_slot >= 0 && m_hover_slot < static_cast<int>(m_slot_rects.size()))
		{
			const int slot_pos = m_slot_rects[static_cast<std::size_t>(m_hover_slot)].equip_position;
			const panel_item* worn = equipped_in(slot_pos);
			if (worn != nullptr)
			{
				inventory_panel::render_item_tooltip(target, ctx, *worn);
			}
			else
			{
				draw_label_tooltip(target, ctx, lang::get(slot_lang_id(slot_pos)));
			}
			return;
		}
		// ...and if the cursor is instead over a piece drawn on the doll FIGURE (not a slot), show that item's
		// tooltip too, the same way a hovered bag item does (m_hover_worn_guid is set for both slot + doll hover).
		if (m_hover_worn_guid != 0)
		{
			for (const panel_item& item : m_items)
			{
				if (item.guid == m_hover_worn_guid)
				{
					inventory_panel::render_item_tooltip(target, ctx, item);
					return;
				}
			}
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
		if (is_mouse_event(incoming) && (m_stats_left.handle_event(incoming) || m_stats_right.handle_event(incoming)))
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
		// gentle brightness "breathe" for the Level-Up button while points are unspent (~1.7s period, 0..1)
		constexpr double pulse_speed = 3.6; // rad/s
		m_pulse_phase += step_seconds * pulse_speed;
		m_points_pulse = 0.5 + 0.5 * std::sin(m_pulse_phase);
	}

} // namespace hb::client
