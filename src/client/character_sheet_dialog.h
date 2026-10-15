#pragma once

#include "appearance_colors.h" // item_color
#include "attribute_labels.h" // attribute_count - the seven primary attributes
#include "dialog.h"
#include "inventory_panel.h"  // panel_item
#include "item_drop_target.h" // the doll/equip box accepts a bag item dropped on it (-> equip)
#include "item_hitmask.h"     // pixel-perfect equip-doll hit-testing
#include "sprite_collection.h"
#include "ui_controls.h" // dropdown
#include "ui_layout.h"   // two_pane - the two stat columns

#include "shared/game/appearance.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace hb::client
{

	// The in-game Character window: a banner (name, citizenship, map/coords), the equipment paper-doll with its
	// 11 equip slots, and two stat columns - each a category dropdown over its own scroll area.
	class character_sheet_dialog : public closable_dialog, public item_drop_target
	{
	public:
		character_sheet_dialog();

		void set_look(const hb::shared::game::appearance& look) { m_look = look; }
		void set_items(std::span<const panel_item> items);
		// the worn item under a screen point, slot OR doll, or 0 (a drag source, and an armed dye's target; HB-0597)
		[[nodiscard]] std::uint64_t worn_item_at(int local_x, int local_y, screen_context& ctx) const;
		void set_unequip_handler(std::function<void(std::uint64_t)> handler) { m_on_unequip = std::move(handler); }
		// (guid, target_slot): target_slot names the finger a ring was dropped on, 0 lets the server choose
		void set_equip_handler(std::function<void(std::uint64_t, std::uint8_t)> handler)
		{
			m_on_equip = std::move(handler);
		}

		// item_drop_target: a bag item dropped on the Character window equips it (the server resolves the slot).
		[[nodiscard]] bool can_accept_drop(const drag_payload& payload, int local_x, int local_y) const override;
		bool accept_drop(const drag_payload& payload, int local_x, int local_y, screen_context& ctx) override;
		// the live banner identity + location (the owner feeds the real values each frame; empty/unset falls back
		// to the sample strings so the dev host still shows a populated banner)
		void set_identity(std::string name, std::string faction)
		{
			m_char_name = std::move(name);
			m_char_faction = std::move(faction);
		}
		void set_location(std::string map_name, int x, int y)
		{
			m_char_map = std::move(map_name);
			m_char_x = x;
			m_char_y = y;
			m_has_location = true;
		}
		// The live values the stat columns show, fed by the owner: level, experience, the pools, the attributes
		// and the combat-scaling inputs the Combat column derives Defense + Damage from (compute_combat).
		struct sheet_stats
		{
			int level = 1;
			std::uint64_t exp = 0;
			std::uint64_t exp_next = 0;
			int hp = 0, max_hp = 0;
			int mp = 0, max_mp = 0;
			int sp = 0, max_sp = 0;
			// the seven primary attributes in canonical order and the unspent level-up points, from the
			// authoritative world-enter / stats-updated data
			std::array<int, attribute_count> attributes{};
			int unspent_points = 0;
			// combat-scaling server config streamed by world_rules (these defaults hold until it lands): the STR
			// ramp bounds, the bare-hand range and the STR bonus at max STR in basis points (1000 = +100%)
			int stat_base = 10;
			int stat_cap = 200;
			int hand_damage_min = 1;
			int hand_damage_max = 5;
			int str_damage_bonus_per_mille = 1000;
			// one full swing (Attack Speed + DPS) and the server's defense formula:
			// reduction = min(cap, defense / (defense + k))
			int attack_swing_ms = 600;
			int defense_k = 60;
			int defense_cap_per_mille = 800; // the most defense removes, 800 = 80%
			// flat defence from active statuses (status_effect_cache_row::defense_bonus, spells.md 4.39/4.41), in
			// the items.defense unit: folded into Defense and shown separately. 0 = nothing active.
			int status_defense_bonus = 0;
		};
		void set_stats(const sheet_stats& stats) { m_stats = stats; }
		// opens the Level-Up allocate dialog. The owner (in_game_screen) wires this - it owns the connection the
		// allocate batch is sent on and the dialog manager the allocate window lives in.
		void set_level_up_handler(std::function<void()> handler) { m_on_level_up = std::move(handler); }
		// The two columns' starting categories (dropdown indices). The dialog is re-minted each open, so the owner
		// persists the choice, and the change handler reports every switch back.
		void set_selected_categories(int left, int right)
		{
			m_initial_cat_left = left;
			m_initial_cat_right = right;
		}
		void set_category_change_handler(std::function<void(int, int)> handler)
		{
			m_on_category_change = std::move(handler);
		}

	protected:
		[[nodiscard]] int header_kind() const override { return header_banner; }
		[[nodiscard]] std::vector<std::string> tab_labels() const override;
		[[nodiscard]] int page_content_height(int page) const override;
		// a fixed footer band carrying the Level-Up button (opens the allocate dialog); always present so it
		// reads as a permanent action, not a points notification (the badge is deliberately omitted).
		[[nodiscard]] int page_footer_height(int page) const override;
		void render_page_footer(renderer& target, int page, const rect& footer, screen_context& ctx) override;
		bool handle_page_footer_event(const event& incoming, int page, const rect& footer,
		                              screen_context& ctx) override;
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		void render_page_overlay(renderer& target, int page, screen_context& ctx) override;
		void render_cursor_overlay(renderer& target, screen_context& ctx) override; // equip-slot tooltip
		[[nodiscard]] bool page_has_open_popup(int page) const override;
		[[nodiscard]] bool page_is_capturing() const override { return m_drag_guid != 0; } // keep events mid-drag
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
		void update(double step_seconds) override;
#ifdef DEF_CLAUDE_TESTING
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;
#endif
		[[nodiscard]] item_drop_target* as_drop_target() override { return this; } // accepts a bag item -> equip
		void clear_hover() override
		{
			m_hover_slot = -1; // occluded: drop the slot + doll hover
			m_hover_worn_guid = 0;
		}
		void cancel_drag() override; // a modal stole focus / the sheet closed mid-drag: just drop the grab

	private:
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

		// the player's derived combat numbers, computed from the equipped items + the streamed scaling config, so
		// the Combat column mirrors what the server would roll (compute_combat).
		struct combat_derived
		{
			int defense = 0;      // worn armour + every active status's flat bonus (what the server mitigates with)
			int worn_defense = 0; // the worn half alone, so a buff can be shown as the difference it makes
			int damage_min = 0;
			int damage_max = 0;
			int damage_reduction_pct = 0; // min(cap, defense/(defense+k)) * 100 - mirrors the server's mitigation
			double attack_speed = 0.0;    // full swings per second (1000 / attack_swing_ms)
			double dps = 0.0;             // average damage x attack_speed
		};

		struct doll_metrics
		{
			int base_x = 0, base_y = 0, left = 0, top = 0, width = 0, height = 0;
		};
		// one drawable equipped overlay, collected then sorted by layer order so a shirt sits over leggings, a
		// helm over hair, the cape over the armor, etc. regardless of the order the items arrived in.
		struct doll_overlay
		{
			int frame = 0;
			int draw_x = 0;
			int draw_y = 0;
			int order = 0;
			std::uint64_t guid = 0;
			int display_id = 0;         // for its tint mask (HB-0441)
			appearance::item_color color; // its tint and palette usage (HB-0450, HB-0569)
		};
		struct slot_rect
		{
			rect area{};
			int equip_position = 0;
			bool weapon = false;
		};

		// --- the panel ---
		static constexpr int panel_width = 335; // 25% wider than the original 268 so the stat columns breathe
		static constexpr int panel_height = 392;

		// --- doll draw layers, back to front (equip_layer_order); the 1999 DrawDialogBox_Character order ---
		static constexpr int layer_cape = 1;
		static constexpr int layer_leggings = 2;
		static constexpr int layer_shirt = 3;
		static constexpr int layer_feet = 4;
		static constexpr int layer_chest_armor = 5;
		static constexpr int layer_off_hand = 6;
		static constexpr int layer_main_hand = 7;
		static constexpr int layer_helm = 8;
		static constexpr int layer_undrawn = layer_chest_armor; // an accessory with no doll overlay: the order is moot

		// the doll's sprite_collection slots, and the sex code that picks the female doll
		static constexpr std::size_t doll_first_slot = 0;
		static constexpr std::size_t doll_body = 0;
		static constexpr std::size_t doll_underwear = 1;
		static constexpr std::size_t doll_hair = 2;
		static constexpr int sex_female = 1;

		// --- the combat math's unit conversions ---
		static constexpr double per_mille_per_unit = 1000.0;
		static constexpr double percent_per_unit = 100.0;

		// --- shared layout/color constants (draw_slot, place_slots, layout_page, the stat columns, the footer) ---
		static constexpr int slot_size = 28; // square equip slot (uniform, no caption)
		static constexpr int slot_row_gap = 2; // between two slots in a column
		static constexpr int box_inset = 5;  // inner padding inside a bordered box
		static constexpr int box_margin = 2; // the equipment + stats boxes, in from the content edges
		static constexpr int box_gap = 4;    // between the equipment box and the stats box
		static constexpr color box_fill{18, 17, 15, 90};
		static constexpr color status_shadow{16, 16, 18, 255};
		static constexpr int stat_row_h = 15;
		static constexpr int level_up_btn_w = 73; // kit_btn_l baked size (was a stale 74x17; the current bake is 73x19)
		static constexpr int level_up_btn_h = 19;
		static constexpr int footer_pad = 3; // tightened band around the Level-Up button
		static constexpr color footer_separator{90, 78, 60, 180};

		// --- the equip slots: left / right columns, then the two weapon slots below ---
		static constexpr int equip_left_col_count = 5;
		static constexpr int equip_right_col_count = 4;
		static constexpr int weapon_slot_count = 2;
		static constexpr int equip_slot_count = equip_left_col_count + equip_right_col_count + weapon_slot_count;
		static constexpr int weapon_row_gap = 3;  // between the doll's feet (or the accessory column) and the weapons
		static constexpr int weapon_slot_gap = 8; // between the two weapon slots
		static constexpr color slot_fill{24, 22, 20, 235};
		static constexpr color slot_border{116, 106, 88, 255};
		static constexpr color weapon_slot_border{150, 120, 84, 255};
		static constexpr color slot_hover_overlay{255, 240, 210, 55}; // a faint warm wash over the hovered slot
		static constexpr color slot_blocked_overlay{0, 0, 0, 150};    // a slot a worn body suit replaces
		// an oversized icon is scaled toward a touch over the slot size (only a thin margin trimmed), never below half
		static constexpr double slot_fit_factor = 1.15;
		static constexpr double slot_min_icon_scale = 0.5;
		static constexpr int doll_hit_margin = 2; // matches the inventory's slight grab margin
		static constexpr int drag_start_threshold = 4; // px a press must travel before it becomes a drag

		// --- the banner ---
		static constexpr int banner_pad_x = 8;
		static constexpr int banner_top = 4;
		static constexpr int banner_to_equip_gap = 6; // below the banner's second line, to the equipment box
		static constexpr color banner_name_color{238, 224, 188, 255};
		static constexpr color banner_subtitle_color{176, 166, 146, 255};
		static constexpr color banner_location_color{158, 168, 150, 255};

		// --- the two stat columns ---
		static constexpr int stats_pad = 6;
		static constexpr int stats_col_gap = 8;
		static constexpr int stats_dropdown_h = 18;
		static constexpr int stats_row_gap = 4;         // between a column's dropdown and its content
		// the two columns as a kit split: an even share each, the column gap between, the viewport inset
		static constexpr two_pane_style stats_split{.split_percent = 50, .gutter = stats_col_gap, .viewport_inset = 2};
		static constexpr int stat_column_pad_x = 6;
		static constexpr int stat_column_top_pad = 3;
		static constexpr int stat_column_bottom_pad = 8; // extra scroll height below the last row
		static constexpr color stat_label_color{188, 180, 160, 255};
		static constexpr color stat_value_color{238, 234, 224, 255};

		// --- the empty-slot label tooltip ---
		static constexpr int label_tooltip_pad = 5;       // inner padding around the single text line
		static constexpr int label_tooltip_offset_x = 14; // offset from the cursor so the pointer never covers the text
		static constexpr int label_tooltip_offset_y = 18;
		static constexpr int label_tooltip_flip_gap = 6;  // the gap kept when the box flips to the other side of the cursor
		static constexpr color tooltip_fill{18, 16, 15, 235};
		static constexpr color tooltip_border{120, 108, 88, 255};
		static constexpr color tooltip_text{206, 198, 180, 255};

		// --- the Level-Up button's breathe while points are unspent (~1.7s period) ---
		static constexpr double pulse_speed = 3.6; // rad/s
		static constexpr double level_up_glow_peak_alpha = 130.0;
		static constexpr color level_up_glow{255, 232, 168, 0}; // the additive tint; its alpha rides the pulse

		// --- doll draw order + combat math (compute_combat / all_categories / draw_doll) ---
		// back-to-front layer of an equipped overlay on the doll (the layer_* constants above)
		[[nodiscard]] static int equip_layer_order(int equip_position);
		// mirrors the server's attack roll: total = round(roll * (1 + str_frac)), str_frac ramping 0..bonus across
		// stat_base..stat_cap; the defense reduction uses the same percentage formula
		[[nodiscard]] static combat_derived compute_combat(const sheet_stats& s, std::span<const panel_item> items);
		// the selectable stat categories, built from the live values the client has: Attributes and Vitals read
		// straight off the streamed stats; Combat derives Defense + potential Damage from the worn items.
		[[nodiscard]] static std::vector<stat_category> all_categories(const sheet_stats& s,
		                                                               std::span<const panel_item> items);
		[[nodiscard]] static int category_content_height(const stat_category& cat);
		static void draw_stat_line(renderer& target, font& f, int left_x, int right_x, int y, std::string_view label,
		                           std::string_view value);
		// the lang id naming an EMPTY equip slot (Head, Body, Cape, ...), keyed by equip_position
		[[nodiscard]] static std::string_view slot_lang_id(int equip_position);
		// a small one-line tooltip at the cursor (an empty slot's label), flipped to the cursor's other side near
		// the right/bottom edges
		static void draw_label_tooltip(renderer& target, screen_context& ctx, std::string_view text);
		// the Level-Up button rect, anchored bottom-right of the footer band
		[[nodiscard]] static rect level_up_button_rect(const rect& footer);

		void ensure_doll(screen_context& ctx);
		// item drag SOURCE: a worn item grabbed off a slot or the doll starts a brokered drag (dropped on the bag it
		// unequips); m_items never changes during it - the server's resnapshot does that
		[[nodiscard]] std::uint64_t doll_item_at(int local_x, int local_y, screen_context& ctx) const; // doll overlays
		// An equipped piece's on-doll draw origin, returning its frame or -1 if it has no overlay; draw_doll and
		// doll_item_at share it so the placement math lives in one place.
		[[nodiscard]] int equip_overlay_pos(const panel_item& item, int sex, int anchor_x, int anchor_y, int& draw_x,
		                                    int& draw_y) const;
		void begin_equip_drag(std::uint64_t guid, screen_context& ctx); // promote an armed press to a brokered drag
		void ensure_stats_init(); // set the two category dropdowns' option lists once
		doll_metrics draw_doll(renderer& target, screen_context& ctx, int anchor_x, int anchor_y);
		// The item a slot shows: the piece whose worn slot draws in that cell (see display_cell)
		[[nodiscard]] const panel_item* equipped_in(int equip_position) const;
		// The sheet cell a worn slot shows in: a two-hander in the main hand, a bow in the left, a body suit on Body
		[[nodiscard]] static int display_cell(int worn_slot);
		// True when a worn body suit replaces this cell's slot (every covered slot but Body, which shows the suit)
		[[nodiscard]] bool cell_blocked_by_suit(int equip_position) const;
		// The slot cell under a window-local point, or 0 when the point is on no cell
		[[nodiscard]] int cell_at(int local_x, int local_y) const;
		void place_slots(const rect& box, const doll_metrics& dm);

		void draw_banner(renderer& target, screen_context& ctx, const rect& area);
		void draw_slot(renderer& target, screen_context& ctx, const rect& cell, int equip_position, bool weapon);
		// draws the selected category's stat rows inside one column's pane
		void draw_stat_column(renderer& target, screen_context& ctx, pane_side side, int category_index);

		sprite_collection m_doll; // equip_doll_{male,female}.pak (body / underwear / hair masks)
		int m_doll_sex = -1;
		// pixel masks for the equip-atlas frames, so a click resolves to the piece whose OPAQUE art is under it (the
		// cape's cutout passes clicks through); lazily loaded, mutable so the const hit-test can prime it
		mutable item_hitmask m_equip_masks;

		hb::shared::game::appearance m_look{};
		std::vector<panel_item> m_items;
		std::function<void(std::uint64_t)> m_on_unequip;
		std::function<void(std::uint64_t, std::uint8_t)> m_on_equip; // a bag item dropped on the window equips it
		std::function<void()> m_on_level_up;           // opens the allocate dialog (owner-wired)
		bool m_level_up_hover = false;
		// a slow brightness breathe for the Level-Up button while points are unspent: m_points_pulse rides 0..1 off
		// the accumulating phase, driven in update() and read by render_page_footer.
		double m_pulse_phase = 0.0;
		double m_points_pulse = 0.0;

		// live banner data (fed by the owner); falls back to the sample strings when unset
		std::string m_char_name;
		std::string m_char_faction;
		std::string m_char_map;
		int m_char_x = 0;
		int m_char_y = 0;
		bool m_has_location = false;
		sheet_stats m_stats{};

		int m_hover_slot = -1;           // the equip slot box under the cursor (-1 = none), for the slot wash
		std::uint64_t m_hover_worn_guid = 0; // the worn item under the cursor (slot OR doll), lit on both

		// drag-source state: a press on a worn item ARMS a drag; the cursor passing a small threshold promotes it
		// (so a stationary press stays a candidate double-click-to-unequip). m_drag_guid != 0 = a live drag.
		std::uint64_t m_drag_guid = 0;   // a worn item being dragged off (0 = none)
		std::uint64_t m_armed_guid = 0;  // a worn item under a press, not yet past the drag threshold (0 = none)
		int m_drag_press_x = 0;
		int m_drag_press_y = 0;

		std::array<slot_rect, equip_slot_count> m_slot_rects{};

		// geometry computed in layout_page (the render + event passes share it so hit rects match the art)
		int m_doll_anchor_x = 0;
		int m_doll_anchor_y = 0;
		doll_metrics m_dm{};
		rect m_equip_box{}; // bordered box wrapping the doll + the equip slots
		rect m_stats_box{}; // bordered box holding the two stat columns

		// two stat columns: a category dropdown over an independently-scrolling content area (the page never
		// scrolls). The player sees two categories (sets of stats) at a time, one per column.
		dropdown m_cat_left;
		dropdown m_cat_right;
		two_pane m_stat_panes; // the two columns' bordered boxes, each owning its scroll
		bool m_stats_init = false;
		// the starting categories (Attributes, Combat by default) and the callback that reports a switch back
		int m_initial_cat_left = 0;
		int m_initial_cat_right = 1;
		std::function<void(int, int)> m_on_category_change;

		// double-click detection (no native double-click event): a second left-press close in time + space.
		double m_double_click_timer = 0.0;
		int m_double_click_x = 0;
		int m_double_click_y = 0;
	};

} // namespace hb::client
