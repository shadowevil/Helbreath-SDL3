#pragma once

#include "dialog.h"
#include "inventory_panel.h" // panel_item (the shared item-surface unit) + render_item_tooltip
#include "item_drop_target.h" // the bag opts INTO receiving drops (an unequipped worn item lands here)
#include "item_hitmask.h"

#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace hb::client
{

	struct screen_context;

	// The in-game inventory window, as a chromeless dialog in the dialog system. It draws its OWN panel (the
	// wooden chest sprite) in render_background and free-floats the owned items on it in render_contents - the
	// same pixel-perfect hover + grab/drag + double-click-to-equip the standalone panel had. Being a dialog, the
	// manager owns its focus / z-order / window-drag (the whole chest is the drag band) and, later, the
	// cross-window item broker. Coordinates live in the dialog's UNSCALED logical space: the base scales the
	// window about its centre and pre-maps events, so item positions are just panel-relative logical pixels (no
	// self-scaling, unlike the former inventory_panel). The owner feeds items each frame (set_items) and is told
	// of a finished move / a double-click-equip through handlers.
	class inventory_dialog : public dialog, public item_drop_target
	{
	public:
		inventory_dialog();

		void set_items(std::span<const panel_item> items);
		void set_wearer_sex(int sex) { m_wearer_sex = sex; }
		// the owner persists a finished drag (guid + new pos/layer), equips a double-clicked bag item (guid), and
		// unequips a worn item dropped here from the Character window (guid).
		void set_move_handler(std::function<void(std::uint64_t, int, int, int)> handler) { m_on_move = std::move(handler); }
		void set_equip_handler(std::function<void(std::uint64_t)> handler) { m_on_equip = std::move(handler); }
		void set_unequip_handler(std::function<void(std::uint64_t)> handler) { m_on_unequip = std::move(handler); }
		// double-clicking a consumable uses it (guid); the owner sends the use_item_request
		void set_use_handler(std::function<void(std::uint64_t)> handler) { m_on_use = std::move(handler); }

		void on_open(screen_context& ctx) override; // size to the chest sprite + centre, BEFORE the first render

		// item_drop_target: the bag accepts a worn item dragged off the doll (-> unequip); a same-bag move is NOT
		// an "accept" (it is a local reposition the source handles), so it is refused here.
		[[nodiscard]] bool can_accept_drop(const drag_payload& payload, int local_x, int local_y) const override;
		bool accept_drop(const drag_payload& payload, int local_x, int local_y, screen_context& ctx) override;

	protected:
		[[nodiscard]] item_drop_target* as_drop_target() override { return this; }
		void clear_hover() override { m_hover_guid = 0; } // occluded by a window in front: drop the item hover
		void cancel_drag() override; // a modal stole focus / the bag closed mid-drag: drop the grab, snap home
		[[nodiscard]] bool draws_content_box_chrome() const override { return false; } // draws its own chest panel
		[[nodiscard]] bool can_close() const override { return false; }                 // closed by right-click / the bar
		[[nodiscard]] int page_content_height(int /*page*/) const override { return 0; } // never scrolls
		[[nodiscard]] bool page_is_capturing() const override { return m_drag_guid != 0; } // keep events mid-drag
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_background(renderer& target, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		void render_cursor_overlay(renderer& target, screen_context& ctx) override; // the held-item tooltip
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
		void update(double step_seconds) override;

	private:
		// The guid of the front-most item whose silhouette (within the hit margin) the panel-local point lands on,
		// or 0. Front-to-back (highest pos_z, later index breaks ties), broad-phase rect gate then per-pixel mask.
		std::uint64_t item_at(int local_x, int local_y, screen_context& ctx);
		// draws one pack icon at its panel-relative position, with an optional faint additive highlight; shared by
		// the clipped body pass and the unclipped dragged-item overlay so neither copy-pastes the draw.
		void draw_pack_item(renderer& target, screen_context& ctx, const panel_item& item, bool highlighted);

		static constexpr int view_height = 480; // the in-game UI view is 480 tall; its width fills the window

		// placeholder for an item whose display_id the catalog cannot resolve: a small magenta square in its place.
		static constexpr int missing_icon_size = 8;
		static constexpr color missing_icon_color{255, 0, 255, 255};

		// hover/grab detection extends this many pixels (Chebyshev) past the icon's silhouette, so small items are
		// easier to grab (the broad-phase rect gate and the pixel mask both honour it).
		static constexpr int item_hit_margin = 4;

		// the raise-to-front ceiling: pos_z rides the wire as a u8, so a grab's bump caps here.
		static constexpr int item_pos_z_max = 255;

		// the stack-count badge sits JUST BELOW the icon art, right-aligned to this fraction of the art's width so
		// it tucks under the item and any longer count flows leftward. gap is the px between the art bottom and the
		// count's top.
		static constexpr float stack_count_width_fraction = 0.8f;
		static constexpr int stack_count_below_gap = 1;
		// the badge uses the 11px label font scaled up ~2px (to ~13px) for readability on the icon.
		static constexpr float stack_count_font_scale = 13.0f / 11.0f;

		std::vector<panel_item> m_items; // a copy fed by the owner each frame (a live drag mutates this copy)
		int m_wearer_sex = 0;
		std::function<void(std::uint64_t, int, int, int)> m_on_move;
		std::function<void(std::uint64_t)> m_on_equip;
		std::function<void(std::uint64_t)> m_on_unequip; // fired when a worn item is dropped here from the doll
		std::function<void(std::uint64_t)> m_on_use;     // fired when a consumable is double-clicked (use it)

		item_hitmask m_item_masks;      // pixel-perfect pack-icon hit masks, lazily loaded
		std::uint64_t m_hover_guid = 0; // item under the cursor (highlight), refreshed on each move
		std::uint64_t m_drag_guid = 0;  // item being dragged (0 = none); its tooltip shows while held
		int m_item_drag_dx = 0;         // grab offset of the cursor within the dragged item (logical)
		int m_item_drag_dy = 0;
		int m_drag_origin_x = 0; // the dragged item's position/layer at grab, to snap back if dropped off-panel
		int m_drag_origin_y = 0;
		int m_drag_origin_z = 1;
		bool m_item_moved = false;  // the current drag changed the item's position (persist on release)
		bool m_item_raised = false; // the grab raised the item's layer (persist even with no position change)

		// double-click detection (no native event): a second press on the same item, soon + close, equips it
		double m_double_click_timer = 0.0;
		std::uint64_t m_double_click_guid = 0;
		int m_double_click_x = 0;
		int m_double_click_y = 0;
	};

} // namespace hb::client
