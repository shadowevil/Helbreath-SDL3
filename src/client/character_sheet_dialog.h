#pragma once

#include "appearance_colors.h" // item_color
#include "attribute_labels.h" // attribute_count - the seven primary attributes
#include "attribute_page.h"   // the Attributes tab (HB-0771)
#include "dialog.h"
#include "inventory_panel.h"  // panel_item
#include "item_drop_target.h" // the doll/equip box accepts a bag item dropped on it (-> equip)
#include "item_hitmask.h"     // pixel-perfect equip-doll hit-testing
#include "profession_page.h"  // the Professions tab (HB-0645)
#include "sprite_collection.h"
#include "statistics_view.h" // the Statistics tab (HB-0794)
#include "tooltip_style.h"   // sections - the Defense breakdown's table
#include "ui_controls.h" // dropdown
#include "ui_layout.h"   // two_pane - the two stat columns

#include "shared/game/appearance.h"
#include "shared/game/item.h" // hit_location_count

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
		// the same from a SCREEN point (undoes the window scale first; an armed dye's target pick)
		[[nodiscard]] std::uint64_t worn_item_at_screen(int screen_x, int screen_y, screen_context& ctx) const;
		void set_unequip_handler(std::function<void(std::uint64_t)> handler) { m_on_unequip = std::move(handler); }
		// (row_id, target_slot): target_slot names the finger a ring was dropped on, 0 lets the server choose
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
			// HB-0776: the same seven with the worn stat bonuses added; the Character rows and the STR ramp read it
			std::array<int, attribute_count> full_attributes{};
			int unspent_points = 0;
			// combat-scaling server config streamed by world_rules (these defaults hold until it lands): the STR
			// ramp bounds, the bare-hand range and the STR damage multiplier in ppm per point (2000 = STR/500)
			int stat_base = 10;
			int stat_cap = 200;
			int stat_total_max = stat_cap * static_cast<int>(attribute_count); // most the seven may sum to
			int hand_damage_floor = 1;
			int hand_str_per_damage_side = 12;
			int str_damage_ppm_per_point = 2000;
			// one full swing (Attack Speed + DPS)
			int attack_swing_ms = 600;
			int swing_slow_pct = 0; // HB-0775: how much slower the worn melee weapon swings at this STR
			int weapon_damage_bonus = 0; // HB-0840: the wielded copy's affix flat damage, on both ends of its range
			int weapon_dice_sides = 0;   // HB-0840 G.6: the worn affixes' dice sides, on the max once per die
			// HB-0770: the server's own combat numbers (the combat_stats message); the client derives none of them
			int hit_ratio = 0;
			int dodge = 0;
			// the flat cut when each hit location is struck, in hit_location order: body, legs, arms, head, shield
			std::array<int, hb::shared::game::hit_location_count> defense{};
			// the shown Defense (expected cut per landed hit) and the roll's live settings, for the hover breakdown
			int defense_average = 0;
			int defense_roll_min_pct = 0; // the roll's floor as a % of a piece's defense
			int defense_flat_cap_pct = 0; // the most of a blow the cut may take
			int physical_absorb_pct = 0;
			int block_chance_pct = 0; // 0 = no shield
			int critical_flat = 0;
			int critical_damage_pct = 0;
		};
		void set_stats(const sheet_stats& stats)
		{
			m_stats = stats;
			m_attributes_page.set_state(stats.attributes, stats.unspent_points, stats.stat_cap, stats.stat_total_max);
			m_attributes_page.set_hints(stats.hit_ratio, stats.dodge);
		}
		// HB-0771: the Attributes tab's Apply sends the staged per-stat batch; the owner (in_game_screen) owns the
		// connection it goes out on
		void set_allocate_handler(std::function<void(const attribute_page::attribute_values&)> handler)
		{
			m_attributes_page.set_apply_handler(std::move(handler));
		}
		// opens straight to the Attributes tab (the HUD Character button does when points are unspent)
		void open_attributes_tab() { select_tab(attributes_page); }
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
		// HB-0645: the Professions tab's rows (the owner feeds them every frame; they rebuild when `stamp` moves) and
		// its Unlearn button, which the owner confirms before sending
		void set_professions(const content_cache& content,
		                     const std::vector<hb::shared::net::profession_skill_entry>& held, std::uint64_t stamp)
		{
			m_professions.set_professions(content, held, stamp);
		}
		void set_unlearn_handler(std::function<void(std::uint16_t)> handler)
		{
			m_professions.set_unlearn_handler(std::move(handler));
		}
		// HB-0794: the Statistics tab's data (nullptr before the first snapshot; the page copies when `revision`
		// moves), and whether that tab is the one showing: the owner subscribes to the server's pushes only then
		void set_statistics(const hb::shared::net::statistics_snapshot* latest, std::uint64_t revision)
		{
			m_statistics.set_snapshot(latest, revision);
		}
		void set_statistics_clock(const statistics_view::time_anchor& anchor, std::uint64_t server_now_ms,
		                          std::uint64_t snapshot_at_ms, std::uint32_t current_map_id)
		{
			m_statistics.set_clock(anchor, server_now_ms, snapshot_at_ms, current_map_id);
		}
		[[nodiscard]] bool statistics_tab_open() const { return active_page() == statistics_page; }

	protected:
		[[nodiscard]] int header_kind() const override { return header_banner; }
		[[nodiscard]] std::vector<std::string> tab_labels() const override;
		[[nodiscard]] int page_content_height(int page) const override;
		// the Attributes tab's footer band carries Apply / Reset; the Character tab has none
		void on_open(screen_context& ctx) override; // measures the tabs' footer heights
		[[nodiscard]] int page_footer_height(int page) const override;
		void render_page_footer(renderer& target, int page, const rect& footer, screen_context& ctx) override;
		bool handle_page_footer_event(const event& incoming, int page, const rect& footer,
		                              screen_context& ctx) override;
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		void render_page_overlay(renderer& target, int page, screen_context& ctx) override;
		void render_cursor_overlay(renderer& target, screen_context& ctx,
		                           const tooltip_style::scope& tip) override; // equip-slot tooltip
		[[nodiscard]] bool page_has_open_popup(int page) const override;
		// keep events mid-drag, and while an attribute stud's middle-button hold repeats
		[[nodiscard]] bool page_is_capturing() const override { return m_drag_row_id != 0 || m_attributes_page.capturing(); }
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
		void cancel_page_press() override;
		void update(double step_seconds) override;
#ifdef DEF_CLAUDE_TESTING
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;
#endif
		[[nodiscard]] item_drop_target* as_drop_target() override { return this; } // accepts a bag item -> equip
		void clear_hover() override
		{
			m_hover_slot = -1; // occluded: drop the slot + doll hover
			m_hover_worn_row_id = 0;
			m_hover_defense = false;
			m_professions.clear_hover();
		}
		void cancel_drag() override; // a modal stole focus / the sheet closed mid-drag: just drop the grab

	private:
		struct stat_row
		{
			std::string_view label;
			std::string value;
			bool defense = false; // the Defense row: hovering it opens the per-part breakdown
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
			int damage_min = 0;
			int damage_max = 0;
			double attack_speed = 0.0;    // swings per second (1000 / the real swing interval)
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
			std::uint64_t row_id = 0;
			int display_id = 0;         // for its tint mask (HB-0441)
			appearance::item_color color; // its tint and palette usage (HB-0450, HB-0569)
		};
		struct slot_rect
		{
			rect area{};
			int equip_position = 0;
			bool weapon = false;
		};

		// --- the pages: the Character tab, the Attributes tab (HB-0771), the Professions tab (HB-0645), then the
		// Statistics tab (HB-0794) ---
		static constexpr int character_page = 0;
		static constexpr int attributes_page = 1;
		static constexpr int professions_page = 2;
		static constexpr int statistics_page = 3;

		// --- the panel ---
		static constexpr int panel_width = 335; // 25% wider than the original 268 so the stat columns breathe
		static constexpr int panel_height = 392;
		static constexpr int fit_stats_cut = 24; // the most the view fit takes from the stats box (its columns scroll)
		static constexpr int fit_min_panel_height = panel_height - fit_stats_cut;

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
		static constexpr double ppm_per_unit = 1'000'000.0;

		// --- shared layout/color constants (draw_slot, place_slots, layout_page, the stat columns, the footer) ---
		static constexpr int slot_size = 28; // square equip slot (uniform, no caption)
		static constexpr int slot_row_gap = 2; // between two slots in a column
		static constexpr int box_inset = 5;  // inner padding inside a bordered box
		static constexpr int box_margin = 2; // the equipment + stats boxes, in from the content edges
		static constexpr int box_gap = 4;    // between the equipment box and the stats box
		static constexpr int stat_row_h = 18; // HB-0771: roomier rows now the columns reach the window's bottom

		// --- the equip slots: left / right columns, then the two weapon slots below ---
		static constexpr int equip_left_col_count = 5;
		static constexpr int equip_right_col_count = 4;
		static constexpr int weapon_slot_count = 2;
		static constexpr int equip_slot_count = equip_left_col_count + equip_right_col_count + weapon_slot_count;
		static constexpr int weapon_row_gap = 3;  // between the doll's feet (or the accessory column) and the weapons
		static constexpr int weapon_slot_gap = 8; // between the two weapon slots
		// an oversized icon is scaled toward a touch over the slot size (only a thin margin trimmed), never below half
		static constexpr double slot_fit_factor = 1.15;
		static constexpr double slot_min_icon_scale = 0.5;
		static constexpr int doll_hit_margin = 2; // matches the inventory's slight grab margin
		static constexpr int drag_start_threshold = 4; // px a press must travel before it becomes a drag

		// --- the banner ---
		static constexpr int banner_pad_x = 8;
		static constexpr int banner_top = 4;
		static constexpr std::size_t banner_lines = 2; // the name, the faction line
		static constexpr int banner_to_equip_gap = 6; // below the banner's second line, to the equipment box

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

		// --- the Attributes tab's breathe while points are unspent (~1.7s period) ---
		static constexpr double pulse_speed = 3.6; // rad/s

		// --- doll draw order + combat math (compute_combat / all_categories / draw_doll) ---
		// back-to-front layer of an equipped overlay on the doll (the layer_* constants above)
		[[nodiscard]] static int equip_layer_order(int equip_position);
		// mirrors the server's attack roll: total = round(roll * (1 + str_frac)), str_frac ramping 0..bonus across
		// stat_base..stat_cap (defense and the other resolve numbers come from the server's combat_stats)
		[[nodiscard]] static combat_derived compute_combat(const sheet_stats& s, std::span<const panel_item> items);
		// the selectable stat categories, built from the live values the client has: Attributes and Vitals read
		// straight off the streamed stats; Combat derives Defense + potential Damage from the worn items.
		[[nodiscard]] static std::vector<stat_category> all_categories(const sheet_stats& s,
		                                                               std::span<const panel_item> items);
		[[nodiscard]] static int category_content_height(const stat_category& cat);
		// the lang id naming an EMPTY equip slot (Head, Body, Cape, ...), keyed by equip_position
		[[nodiscard]] static std::string_view slot_lang_id(int equip_position);

		void ensure_doll(screen_context& ctx);
		// item drag SOURCE: a worn item grabbed off a slot or the doll starts a brokered drag (dropped on the bag it
		// unequips); m_items never changes during it - the server's resnapshot does that
		[[nodiscard]] std::uint64_t doll_item_at(int local_x, int local_y, screen_context& ctx) const; // doll overlays
		// An equipped piece's on-doll draw origin, returning its frame or -1 if it has no overlay; draw_doll and
		// doll_item_at share it so the placement math lives in one place.
		[[nodiscard]] int equip_overlay_pos(const panel_item& item, int sex, int anchor_x, int anchor_y, int& draw_x,
		                                    int& draw_y) const;
		void begin_equip_drag(std::uint64_t row_id, screen_context& ctx); // promote an armed press to a brokered drag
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
		// the y just under the banner's two lines plus its gap: where a page's boxes begin
		[[nodiscard]] static int banner_bottom(const rect& area, screen_context& ctx);
		void draw_slot(renderer& target, screen_context& ctx, const rect& cell, int equip_position, bool weapon, bool hovered);
		// draws the selected category's stat rows inside one column's pane
		void draw_stat_column(renderer& target, screen_context& ctx, pane_side side, int category_index);
		// the hovered Defense row's tooltip: each part's roll range plus the closing line (kit stat table)
		void render_defense_tooltip(renderer& target, screen_context& ctx, const tooltip_style::scope& tip);
		// what the breakdown's strings were built from: they are rebuilt only when this moves
		struct defense_key
		{
			std::array<int, hb::shared::game::hit_location_count> defense{};
			int roll_min_pct = 0;
			int flat_cap_pct = 0;
			int block_chance_pct = 0;
			[[nodiscard]] bool operator==(const defense_key&) const = default;
		};
		defense_key m_defense_key;
		bool m_defense_built = false;
		float m_defense_scale = 0.0f; // the UI scale the note was wrapped at
		tooltip_style::sections m_defense_content; // table rows + the note block, laid out once per rebuild

		sprite_collection m_doll; // equip_doll_{male,female}.pak (body / underwear / hair masks)
		int m_doll_sex = -1;
		// pixel masks for the equip-atlas frames, so a click resolves to the piece whose OPAQUE art is under it (the
		// cape's cutout passes clicks through); lazily loaded, mutable so the const hit-test can prime it
		mutable item_hitmask m_equip_masks;

		hb::shared::game::appearance m_look{};
		std::vector<panel_item> m_items;
		std::function<void(std::uint64_t)> m_on_unequip;
		std::function<void(std::uint64_t, std::uint8_t)> m_on_equip; // a bag item dropped on the window equips it
		// a slow breathe for the Attributes tab's title while points are unspent: rides 0..1 off the accumulating
		// phase, driven in update()
		double m_pulse_phase = 0.0;
		int m_badge_shown = -1; // the unspent count the tab's badge shows (-1 = never set)

		// live banner data (fed by the owner); falls back to the sample strings when unset
		std::string m_char_name;
		std::string m_char_faction;
		std::string m_char_map;
		int m_char_x = 0;
		int m_char_y = 0;
		bool m_has_location = false;
		sheet_stats m_stats{};

		int m_hover_slot = -1;           // the equip slot box under the cursor (-1 = none), for the slot wash
		std::uint64_t m_hover_worn_row_id = 0; // the worn item under the cursor (slot OR doll), lit on both
		bool m_hover_defense = false; // the cursor is on the Defense row (tested in dialog space, like the slots)
		std::array<rect, 2> m_defense_rects{}; // each column's visible Defense row this frame (empty when off-screen)

		// drag-source state: a press on a worn item ARMS a drag; the cursor passing a small threshold promotes it
		// (so a stationary press stays a candidate double-click-to-unequip). m_drag_row_id != 0 = a live drag.
		std::uint64_t m_drag_row_id = 0;   // a worn item being dragged off (0 = none)
		std::uint64_t m_armed_row_id = 0;  // a worn item under a press, not yet past the drag threshold (0 = none)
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
		label_value_row m_stat_line; // every stat line in both columns (its value widths memoised there)
		bool m_stats_init = false;
		// the starting categories (Attributes, Combat by default) and the callback that reports a switch back
		int m_initial_cat_left = 0;
		int m_initial_cat_right = 1;
		std::function<void(int, int)> m_on_category_change;

		attribute_page m_attributes_page; // the Attributes tab (HB-0771)
		profession_page m_professions;    // the Professions tab (HB-0645)
		statistics_view m_statistics;     // the Statistics tab (HB-0794)

		// double-click detection (no native double-click event): a second left-press close in time + space.
		double m_double_click_timer = 0.0;
		int m_double_click_x = 0;
		int m_double_click_y = 0;
	};

} // namespace hb::client
