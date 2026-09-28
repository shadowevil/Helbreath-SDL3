#pragma once

#include "dialog.h"
#include "inventory_panel.h"  // panel_item
#include "item_drop_target.h" // the doll/equip box accepts a bag item dropped on it (-> equip)
#include "item_hitmask.h"     // pixel-perfect equip-doll hit-testing
#include "sprite_collection.h"
#include "ui_controls.h" // scroll_view, dropdown

#include "shared/game/appearance.h"

#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace hb::client
{

	// The in-game Character window, built on the dialog system (ornate header straddles above the panel; the
	// bottom Character tab is placed by the chrome). Its single page lays out, top to bottom: a banner (name +
	// citizenship + map/coords), the equipment paper-doll inside a bounding box with the 11 equip slots at its
	// far edges, and a stats box of TWO columns - each a WoW-style category dropdown over an independently
	// scrolling content area that fills the column. The owner feeds it the live look + items and the unequip cb.
	class character_sheet_dialog : public closable_dialog, public item_drop_target
	{
	public:
		character_sheet_dialog();

		void set_look(const hb::shared::game::appearance& look) { m_look = look; }
		void set_items(std::span<const panel_item> items);
		void set_unequip_handler(std::function<void(std::uint64_t)> handler) { m_on_unequip = std::move(handler); }
		void set_equip_handler(std::function<void(std::uint64_t)> handler) { m_on_equip = std::move(handler); }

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
		// the live stat values shown in the "stats at a glance" columns - real data fed by the owner: level,
		// experience (into the level / what the next needs), the HP / MP / SP pools, the seven attributes, and the
		// combat-scaling inputs the Combat column derives Defense + Damage from (see all_categories/compute_combat).
		struct sheet_stats
		{
			int level = 1;
			std::uint64_t exp = 0;
			std::uint64_t exp_next = 0;
			int hp = 0, max_hp = 0;
			int mp = 0, max_mp = 0;
			int sp = 0, max_sp = 0;
			// the seven primary attributes in canonical order (str, vit, dex, int, mag, spi, agi) and the pool of
			// level-up points not yet spent. Fed by the owner from the authoritative world-enter / stats-updated data.
			std::array<int, 7> attributes{};
			int unspent_points = 0;
			// combat-scaling inputs (server config, streamed at world-enter) the Combat column needs to show the
			// player's potential Damage range. stat_base/stat_cap bound the STR ramp; hand_damage_* is the bare-hand
			// range used when no weapon is worn; str_damage_bonus_bp is the STR bonus at max STR in basis points
			// (1000 = +100%). The equipped weapon's range + total worn-armor defense come from the items themselves.
			int stat_base = 10;
			int stat_cap = 200;
			int hand_damage_min = 1;
			int hand_damage_max = 5;
			int str_damage_bonus_bp = 1000;
			// attack pacing + percentage-defense config (streamed at world-enter): attack_swing_ms is one full swing
			// (drives Attack Speed + DPS); defense_k / defense_cap_pct drive the Damage Reduction % (the same formula
			// the server uses: reduction = min(cap, defense / (defense + k))).
			int attack_swing_ms = 600;
			int defense_k = 60;
			int defense_cap_pct = 80;
			// FLAT DEFENCE FROM ACTIVE STATUSES, summed by the owner from the local player's status set through
			// the content cache (status_effect_cache_row::defense_bonus). It is in the SAME unit as items.defense
			// and the server adds it the same way, so the sheet folds it into the Defense total and into the
			// Damage Reduction the total drives - a shield the sheet does not count is a sheet that lies, which
			// is why the number rides on the cache row at all (.claude/design/plans/spells.md 4.39/4.41).
			// It is shown SEPARATELY as well as folded in, so the player can see where the extra came from and
			// notice when it drops off. 0 = nothing active, and the sheet reads exactly as it did before.
			int status_defense_bonus = 0;
		};
		void set_stats(const sheet_stats& stats) { m_stats = stats; }
		// opens the Level-Up allocate dialog. The owner (in_game_screen) wires this - it owns the connection the
		// allocate batch is sent on and the dialog manager the allocate window lives in.
		void set_level_up_handler(std::function<void()> handler) { m_on_level_up = std::move(handler); }
		// the two stat-column categories to show initially (dropdown indices). The dialog is recreated each open, so
		// the owner persists the player's last choice and feeds it here; the change handler reports every switch back
		// so it survives the next open (fixes the "dropdown resets on close/open" bug).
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
		[[nodiscard]] int header_kind() const override { return 1; } // the ornate banner header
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
		[[nodiscard]] item_drop_target* as_drop_target() override { return this; } // accepts a bag item -> equip
		void clear_hover() override { m_hover_slot = -1; m_hover_worn_guid = 0; } // occluded: drop slot + doll hover
		void cancel_drag() override; // a modal stole focus / the sheet closed mid-drag: just drop the grab

	private:
		// --- doll draw order + combat math (compute_combat / all_categories / draw_doll) ------------------
		// back-to-front draw order for an equipped overlay on the doll: leggings, shirt, feet, chest armor,
		// helm, then the cape OVER the armor (its body-shaped cutout lets the armor show through), then the
		// hands. Accessories with no doll overlay never draw, so their order is moot.
		[[nodiscard]] static int equip_layer_order(int equip_position);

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
		// mirrors handle_attack's roll: total = round(roll * (1 + str_frac)), str_frac ramping 0..(bonus_bp/1000)
		// linearly across stat_base..stat_cap; defense reduction mirrors the same percentage-defense formula.
		[[nodiscard]] static combat_derived compute_combat(const sheet_stats& s, std::span<const panel_item> items);
		// the selectable stat categories, built from the live values the client has: Attributes and Vitals read
		// straight off the streamed stats; Combat derives Defense + potential Damage from the worn items.
		[[nodiscard]] static std::vector<stat_category> all_categories(const sheet_stats& s,
		                                                               std::span<const panel_item> items);
		[[nodiscard]] static int category_content_height(const stat_category& cat);
		static void draw_stat_line(renderer& target, font& f, int left_x, int right_x, int y, std::string_view label,
		                           std::string_view value);
		// the display name of an EMPTY equip slot (what goes there), shown as a hover tooltip - the shared
		// item.equip.* labels (Head, Body, Cape, One-Handed, ...), keyed by equip_position.
		[[nodiscard]] static std::string_view slot_lang_id(int equip_position);
		// a small one-line tooltip box at the cursor (an empty-slot label), like the item tooltip. Kept on-screen
		// by flipping to the other side of the cursor near the right/bottom edges.
		static void draw_label_tooltip(renderer& target, screen_context& ctx, std::string_view text);
		// the Level-Up button rect, anchored bottom-right of the footer band
		[[nodiscard]] static rect level_up_button_rect(const rect& footer);

		// --- shared layout/color constants (used across draw_banner / draw_slot / place_slots / layout_page /
		// draw_stat_column / render_contents / the footer) ------------------------------------------------
		static constexpr int slot_size = 28; // square equip slot (uniform, no caption)
		static constexpr int box_inset = 5;  // inner padding inside a bordered box
		static constexpr color box_border{96, 88, 74, 255};
		static constexpr color status_shadow{16, 16, 18, 255};
		static constexpr int stat_row_h = 15;
		static constexpr int level_up_btn_w = 73; // kit_btn_l baked size (was a stale 74x17; the current bake is 73x19)
		static constexpr int level_up_btn_h = 19;
		static constexpr int footer_pad = 3; // tightened band around the Level-Up button

		void ensure_doll(screen_context& ctx);
		// item drag SOURCE: a worn item grabbed off an equip slot or the paper-doll figure starts a brokered drag;
		// dropped on the bag the item unequips. The sheet never mutates m_items during the drag (the server is
		// authoritative) - the item stays drawn in its slot/doll until the resnapshot removes it.
		[[nodiscard]] std::uint64_t worn_item_at(int local_x, int local_y, screen_context& ctx) const; // slot OR doll
		[[nodiscard]] std::uint64_t doll_item_at(int local_x, int local_y, screen_context& ctx) const; // doll overlays
		// The on-doll draw origin of an equipped piece (sprite::draw adds the frame pivot on top), or -1 in the
		// return if the item is not a drawable overlay. Shared by draw_doll + doll_item_at so the equip placement
		// math (the filter + the anchor offset) lives in exactly one place.
		[[nodiscard]] int equip_overlay_pos(const panel_item& item, int sex, int anchor_x, int anchor_y, int& draw_x,
		                                    int& draw_y) const;
		void begin_equip_drag(std::uint64_t guid, screen_context& ctx); // promote an armed press to a brokered drag
		void ensure_stats_init(); // set the two category dropdowns' option lists once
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
		};
		doll_metrics draw_doll(renderer& target, screen_context& ctx, int anchor_x, int anchor_y);
		[[nodiscard]] const panel_item* equipped_in(int equip_position) const;
		// the equip slots' left/right column counts (place_slots lays them out; layout_page uses the total to
		// find where the two weapon slots start in m_slot_rects).
		static constexpr int equip_left_col_count = 5;
		static constexpr int equip_right_col_count = 4;
		void place_slots(const rect& box, const doll_metrics& dm);

		void draw_banner(renderer& target, screen_context& ctx, const rect& area, int& content_top);
		void draw_slot(renderer& target, screen_context& ctx, const rect& cell, int equip_position, bool weapon);
		// draws the selected category's stat rows inside a column's scroll view
		void draw_stat_column(renderer& target, screen_context& ctx, scroll_view& scroll, const rect& content_box,
		                      int category_index);

		sprite_collection m_doll; // equip_doll_{male,female}.pak (body / underwear / hair masks)
		int m_doll_sex = -1;
		// pixel-perfect masks for the equip-atlas frames, so a click on the doll figure resolves to the piece whose
		// OPAQUE art is under the cursor (the cape's body-cutout hole passes clicks through to the armor beneath),
		// not just the front-most bounding box. Lazily loaded; mutable so the const hit-test can prime it.
		mutable item_hitmask m_equip_masks;

		hb::shared::game::appearance m_look{};
		std::vector<panel_item> m_items;
		std::function<void(std::uint64_t)> m_on_unequip;
		std::function<void(std::uint64_t)> m_on_equip; // a bag item dropped on the window equips it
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

		struct slot_rect
		{
			rect area;
			int equip_position = 0;
			bool weapon = false;
		};
		std::array<slot_rect, 11> m_slot_rects{};

		// geometry computed in layout_page (the render + event passes share it so hit rects match the art)
		int m_content_top = 0;
		int m_doll_anchor_x = 0;
		int m_doll_anchor_y = 0;
		doll_metrics m_dm{};
		rect m_equip_box{}; // bordered box wrapping the doll + the equip slots
		rect m_stats_box{}; // bordered box holding the two stat columns
		rect m_left_content{};
		rect m_right_content{};

		// two stat columns: a category dropdown over an independently-scrolling content area (the page never
		// scrolls). The player sees two categories (sets of stats) at a time, one per column.
		dropdown m_cat_left;
		dropdown m_cat_right;
		scroll_view m_stats_left;
		scroll_view m_stats_right;
		bool m_stats_init = false;
		// the initial category selection (fed by the owner from the persisted choice) + the callback that reports a
		// switch back so it survives the next open. Defaults: Attributes (0) + Combat (1).
		int m_initial_cat_left = 0;
		int m_initial_cat_right = 1;
		std::function<void(int, int)> m_on_category_change;

		// double-click detection (no native double-click event): a second left-press close in time + space.
		double m_double_click_timer = 0.0;
		int m_double_click_x = 0;
		int m_double_click_y = 0;
	};

} // namespace hb::client
