#pragma once

#include "dialog.h"
#include "inventory_panel.h" // panel_item (the shared item-surface unit) + render_item_tooltip
#include "item_drop_target.h" // the bag opts INTO receiving drops (an unequipped worn item lands here)
#include "item_hitmask.h"
#include "shared/net/protocol.h" // net::inventory_pos_z_max
#include "ui_colors.h"

#include <cstdint>
#include <functional>
#include <span>
#include <string_view>
#include <vector>

namespace hb::client
{

	struct screen_context;

	// The in-game inventory: its own chest panel with the items free-floating on it in unscaled panel space
	// (pixel-perfect hover, drag, double-click to use / equip); the owner feeds items and hears the outcomes.
	class inventory_dialog : public dialog, public item_drop_target
	{
	public:
		inventory_dialog();

		void set_items(std::span<const panel_item> items);
		void set_wearer_sex(int sex) { m_wearer_sex = sex; }
		// the owner persists a finished drag (row_id + new pos/layer), equips a double-clicked bag item (row_id), and
		// unequips a worn item dropped here from the Character window (row_id).
		void set_move_handler(std::function<void(std::uint64_t, int, int, int)> handler) { m_on_move = std::move(handler); }
		void set_equip_handler(std::function<void(std::uint64_t)> handler) { m_on_equip = std::move(handler); }
		void set_unequip_handler(std::function<void(std::uint64_t)> handler) { m_on_unequip = std::move(handler); }
		// a warehouse row dropped here (HB-0896): the row's row_id and whether Shift asked for the whole row
		void set_warehouse_take_handler(std::function<void(std::uint64_t, bool)> handler)
		{
			m_on_warehouse_take = std::move(handler);
		}
		// double-clicking a consumable uses it (row_id); the owner sends the use_item_request
		void set_use_handler(std::function<void(std::uint64_t)> handler) { m_on_use = std::move(handler); }
		// a double-click is offered to the owner first (as the drag payload); returning true consumes it (a shop sale)
		void set_double_click_handler(std::function<bool(const drag_payload&)> handler) { m_on_double_click = std::move(handler); }
		// the front-most item under a SCREEN point, or 0 (an armed dye picks its target with it; HB-0597)
		[[nodiscard]] std::uint64_t item_at_screen(int screen_x, int screen_y, screen_context& ctx)
		{
			return item_at(screen_x - m_panel.x, screen_y - m_panel.y, ctx);
		}

		void on_open(screen_context& ctx) override; // size to the chest sprite + centre, BEFORE the first render

		// item_drop_target: takes a worn item off the doll (-> unequip); a same-bag move is a local reposition, refused
		[[nodiscard]] bool can_accept_drop(const drag_payload& payload, int local_x, int local_y) const override;
		bool accept_drop(const drag_payload& payload, int local_x, int local_y, screen_context& ctx) override;

	protected:
		[[nodiscard]] item_drop_target* as_drop_target() override { return this; }
		void clear_hover() override { m_hover_row_id = 0; } // occluded by a window in front: drop the item hover
		void cancel_drag() override; // a modal stole focus / the bag closed mid-drag: drop the grab, snap home
		[[nodiscard]] bool draws_content_box_chrome() const override { return false; } // draws its own chest panel
		[[nodiscard]] bool can_close() const override { return false; }                 // closed by right-click / the bar
		[[nodiscard]] int page_content_height(int /*page*/) const override { return 0; } // never scrolls
		[[nodiscard]] bool clips_page_contents() const override { return false; } // item art may overflow the bag
		[[nodiscard]] bool page_is_capturing() const override { return m_drag_row_id != 0; } // keep events mid-drag
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_background(renderer& target, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		void render_cursor_overlay(renderer& target, screen_context& ctx,
		                           const tooltip_style::scope& tip) override; // the held-item tooltip
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
		void update(double step_seconds) override;
#ifdef DEF_CLAUDE_TESTING
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;
#endif

	private:
		// the front-most item whose silhouette (plus the hit margin) the panel-local point lands on, or 0
		std::uint64_t item_at(int local_x, int local_y, screen_context& ctx);
		// one inventory icon at its panel-relative position, with an optional faint additive highlight
		void draw_pack_item(renderer& target, screen_context& ctx, const panel_item& item, bool highlighted);
		// the stack count just below the icon's opaque art, right-aligned to a fraction of its width; drawn in a pass
		// after every icon, so no overlapping item ever covers a count (HB-0105)
		void draw_item_stack_badge(renderer& target, screen_context& ctx, const panel_item& item);

		// the page events, one per mouse action
		bool handle_mouse_down(const event& incoming, screen_context& ctx);
		bool handle_mouse_move(const event& incoming, screen_context& ctx);
		bool handle_mouse_up(const event& incoming, screen_context& ctx);
		void use_or_equip(std::uint64_t row_id, screen_context& ctx); // a double-click: a usable item is used, an equippable equipped
		static bool has_use_effect(const panel_item& item, screen_context& ctx); // an on_item_use effect slot (HB-0666)
		[[nodiscard]] drag_payload make_payload(const panel_item& item) const; // the drag payload for a bag item
		bool offer_double_click(std::uint64_t row_id); // true when the owner's override consumed the double-click
		[[nodiscard]] bool item_disabled(std::uint64_t row_id) const; // every unit held by a window (HB-0834)
		void begin_grab(std::uint64_t row_id, int local_x, int local_y); // raise the item and hand it to the broker
		void refresh_hover(const event& incoming, screen_context& ctx);
		// the item's art rect relative to its position (opaque content bounds, or the placeholder square)
		void item_art_bounds(const panel_item& item, int& left, int& top, int& right, int& bottom) const;
		// pull a position in so the item's art sits inside the panel, inset by item_margin_fraction per side
		void clamp_to_panel(const panel_item& item, int& pos_x, int& pos_y) const;
		// clamp every resting item; a stored position that moved is sent once through the move handler to persist
		void clamp_resting_items();

#ifdef DEF_CLAUDE_TESTING
		static constexpr std::string_view reserved_widget_value = "reserved"; // a held item's slot row (HB-0834)
#endif

		// placeholder for an item whose display_id the catalog cannot resolve: a small magenta square in its place.
		static constexpr int missing_icon_size = 8;

		// hover/grab reach this many px (Chebyshev) past the icon's silhouette, so small items are easier to grab
		static constexpr int item_hit_margin = 4;

		// the raise-to-front ceiling: pos_z rides the wire as a u16, so a grab's bump caps here.
		static constexpr int item_pos_z_max = hb::shared::net::inventory_pos_z_max;

		// an item's art stays this fraction of the panel's width/height inside each edge (HB-0473)
		static constexpr float item_margin_fraction = 0.03f;

		// a clamp correction already sent for this row_id at this position, so a refused move is not resent per frame
		struct sent_correction
		{
			std::uint64_t row_id = 0;
			int pos_x = 0;
			int pos_y = 0;
		};
		std::vector<sent_correction> m_sent_corrections;

		// the stack count right-aligns to this fraction of the art's width, so a longer count flows leftward
		static constexpr float stack_count_width_fraction = 0.8f;
		static constexpr int stack_count_below_gap = 1;               // px between the art bottom and the count
		static constexpr float stack_count_font_scale = 13.0f / 11.0f; // the 11px label font read at ~13px

		std::vector<panel_item> m_items; // a copy fed by the owner each frame (a live drag mutates this copy)
		int m_wearer_sex = 0;
		std::function<void(std::uint64_t, int, int, int)> m_on_move;
		std::function<void(std::uint64_t)> m_on_equip;
		std::function<void(std::uint64_t)> m_on_unequip; // fired when a worn item is dropped here from the doll
		std::function<void(std::uint64_t, bool)> m_on_warehouse_take; // fired when a warehouse row is dropped here
		std::function<void(std::uint64_t)> m_on_use;     // fired when a consumable is double-clicked (use it)
		std::function<bool(const drag_payload&)> m_on_double_click; // owner override, tried before use/equip
		item_hitmask m_item_masks;      // pixel-perfect inventory-icon hit masks, lazily loaded
		std::uint64_t m_hover_row_id = 0; // item under the cursor (highlight), refreshed on each move
		std::uint64_t m_drag_row_id = 0;  // item being dragged (0 = none); its tooltip shows while held
		int m_item_drag_dx = 0;         // grab offset of the cursor within the dragged item (logical)
		int m_item_drag_dy = 0;
		int m_drag_origin_x = 0; // the dragged item's position/layer at grab, to snap back if dropped off-panel
		int m_drag_origin_y = 0;
		int m_drag_origin_z = 1;
		bool m_item_moved = false;  // the current drag changed the item's position (persist on release)
		bool m_item_raised = false; // the grab raised the item's layer (persist even with no position change)

		// double-click detection (no native event): a second press on the same item, soon + close, equips it
		double m_double_click_timer = 0.0;
		std::uint64_t m_double_click_row_id = 0;
		int m_double_click_x = 0;
		int m_double_click_y = 0;
	};

} // namespace hb::client
