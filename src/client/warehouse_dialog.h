#pragma once

#include "content_box.h"      // kit_button
#include "dialog.h"           // dialog base + tab strip
#include "drag_payload.h"     // drag_payload (the store drop, the row drag)
#include "inventory_panel.h"  // panel_item + render_item_tooltip
#include "item_drop_target.h" // the warehouse takes a dropped bag item (-> store)
#include "ui_item_row.h"      // item_row - the card each stored row draws on
#include "ui_layout.h"        // row_list
#include "ui_stage_cells.h"   // stage_cells - the capacity strip and its Burst
#include "ui_text_memo.h"     // face_stamp

#include "shared/util/claude_testing.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace hb::client
{

	struct screen_context;

	// One capacity stage as the dialog shows it: the slots it adds and its price (the cost item with the amount in
	// `cost.quantity`; cost.item_id 0 for the base, which costs nothing).
	struct warehouse_stage_view
	{
		int slots = 0;
		panel_item cost;
	};

	// One tab's snapshot: the bought stage, the stage table ([0] = the base) and the stored rows in the order they
	// arrived. The owner builds it from the server's warehouse_tab_state.
	struct warehouse_tab_view
	{
		int bought_stage = 0;
		std::vector<warehouse_stage_view> stages;
		std::vector<panel_item> rows;
	};

	// HB-0896: the warehouse window. Two pages on the base tab strip (Character, Shared), each ONE scrollable list of
	// every stored row (only the rows the viewport shows are drawn and hit-tested), with the capacity strip of stage
	// cells on top and Sort / Expand in the footer. It holds no authority: every move and purchase goes to the owner.
	class warehouse_dialog : public closable_dialog, public item_drop_target
	{
	public:
		static constexpr int page_character = 0;
		static constexpr int page_shared = 1;
		static constexpr int page_count = 2;

		explicit warehouse_dialog(dialog_id id);
		~warehouse_dialog() override;

		void set_wearer_sex(int sex) { m_wearer_sex = sex; }
		// Replaces a page's snapshot. `stage_bought` (0 = none) is the stage the server just sold: the Burst plays on it.
		void set_tab(int page, warehouse_tab_view view, int stage_bought);
		[[nodiscard]] int bought_stage(int page) const { return m_tabs[static_cast<std::size_t>(page)].view.bought_stage; }
		// the next stage on sale in `page`, or nullptr when the last one is bought
		[[nodiscard]] const warehouse_stage_view* next_stage(int page) const;
		// the stored quantity of the row `row_id` in `page` (0 = no such row)
		[[nodiscard]] int row_quantity(int page, std::uint64_t row_id) const;
		[[nodiscard]] int active_tab_page() const { return active_page(); }
		// A whole-row take just sent for `row_id` is remembered until the next snapshot (or a short lapse, should the
		// server refuse it and send none), so a fast double-click never sends it twice.
		[[nodiscard]] bool take_pending(std::uint64_t row_id) const { return row_id != 0 && row_id == m_pending_take_row_id; }
		void note_take_sent(std::uint64_t row_id);

		// What the owner needs to know: a bag item to store (row_id, move the whole stack), a row to take (page, row_id,
		// whole), and the Expand press (page; the owner confirms before it sends).
		void set_store_handler(std::function<void(std::uint64_t row_id, bool whole)> handler) { m_on_store = std::move(handler); }
		void set_take_handler(std::function<void(int page, std::uint64_t row_id, bool whole)> handler)
		{
			m_on_take = std::move(handler);
		}
		void set_expand_handler(std::function<void(int page)> handler) { m_on_expand = std::move(handler); }
		// how many of an item the bag holds, for the price's affordability ink
		void set_held_resolver(std::function<int(std::uint32_t item_id)> resolver) { m_held_of = std::move(resolver); }
		// The amount prompt the owner opened holds a bag item (the store) or a stored row (the take): the bag item fades
		// and takes no input, the row draws faded and takes none. 0 and 0 release both.
		void set_prompt_hold(std::uint64_t bag_row_id, std::uint64_t warehouse_row_id);

		void on_open(screen_context& ctx) override;
		void update(double step_seconds) override;

		// item_drop_target: a bag item dropped anywhere on the window is stored into the current page
		[[nodiscard]] bool can_accept_drop(const drag_payload& payload, int local_x, int local_y) const override;
		bool accept_drop(const drag_payload& payload, int local_x, int local_y, screen_context& ctx) override;
		// the item stays in the bag until the server's snapshot moves it, so a drag snaps it home meanwhile
		[[nodiscard]] bool keeps_source_item() const override { return true; }
		// A bag double-click: the same as dropping the item here (always the warehouse's while it is open).
		bool accept_bag_double_click(const drag_payload& payload, screen_context& ctx);

		void cancel_drag() override;

	protected:
		[[nodiscard]] std::vector<std::string> tab_labels() const override;
		[[nodiscard]] int page_content_height(int page) const override;
		[[nodiscard]] int page_header_height(int page) const override;
		void render_page_header(renderer& target, int page, const rect& header, screen_context& ctx) override;
		[[nodiscard]] int page_footer_height(int page) const override;
		void render_page_footer(renderer& target, int page, const rect& footer, screen_context& ctx) override;
		bool handle_page_footer_event(const event& incoming, int page, const rect& footer, screen_context& ctx) override;
		void cancel_page_press() override;
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
		[[nodiscard]] bool page_is_capturing() const override { return m_dragging || m_press_row_id != 0; }
		void render_cursor_overlay(renderer& target, screen_context& ctx, const tooltip_style::scope& tip) override;
#ifdef DEF_CLAUDE_TESTING
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;
#endif
		[[nodiscard]] item_drop_target* as_drop_target() override { return this; }
		void clear_hover() override;

	private:
		static constexpr int panel_width = 372;
		static constexpr int panel_height = 348;
		static constexpr int fit_rows_cut = 2; // the panel may cut this many card rows when the view is short

		// --- layout ---
		static constexpr int card_gap = 2; // air above each card
		static constexpr item_row_density row_density = item_row_density::compact;
		static constexpr int card_height = item_row::compact_card_height;
		static constexpr int row_pitch = card_height + card_gap;
		static constexpr int name_count_gap = 6; // the name stops this short of the count
		static constexpr int header_text_band = 16; // the "Stored N / owned" line
		static constexpr int header_bottom_gap = 4;
		static constexpr int drag_slop = 4;       // px a pressed row must travel before it becomes a drag
		static constexpr int fallback_button_h = 22; // the footer height before the kit button is measured
		static constexpr double pending_take_seconds = 1.0; // how long a sent take blocks a repeat with no snapshot

		struct tab_state
		{
			warehouse_tab_view view;
			std::vector<std::size_t> order; // indices into view.rows, in the order the list shows them
			row_list rows;
			stage_cells cells;
			bool order_dirty = true; // the snapshot or the sort changed: rebuild order + the row list once
			// the Expand button's price text and preset width, rebuilt only on a new snapshot or a new face bake
			bool expand_dirty = true;
			std::string expand_amount;
			ui_widgets::button_width expand_width = ui_widgets::button_width::m;
			face_stamp expand_stamp;
			std::string stored_text;  // "Stored  N / owned", rebuilt only when either number moves
			int stored_seen = -1;
			int owned_seen = -1;
		};

		[[nodiscard]] tab_state& tab(int page) { return m_tabs[static_cast<std::size_t>(page)]; }
		[[nodiscard]] const tab_state& tab(int page) const { return m_tabs[static_cast<std::size_t>(page)]; }
		// rebuilds the list order (arrival, or item type then name when Sort is on) and the row list; once per change
		void rebuild_order(tab_state& state, screen_context& ctx);
		void refresh_hover(tab_state& state, screen_context& ctx);
		// seats Sort and Expand; true (and `cost` filled) while a next stage is on sale
		bool place_footer_controls(int page, const rect& footer, screen_context& ctx, kit_button_cost& cost);
		[[nodiscard]] drag_payload make_row_payload(const panel_item& item) const;
		[[nodiscard]] int row_at(const tab_state& state, int x, int y) const; // list index under a point, or -1
		bool handle_press(tab_state& state, const event& incoming);
		bool handle_release(tab_state& state, int page, const event& incoming, screen_context& ctx);
		bool handle_drag_move(tab_state& state, const event& incoming);

		int m_wearer_sex = 0;
		std::array<tab_state, page_count> m_tabs;
		bool m_sort_on = false; // Sort is a view order: on, every page lists by item type then name; off, as it arrived
		std::function<void(std::uint64_t, bool)> m_on_store;
		std::function<void(int, std::uint64_t, bool)> m_on_take;
		std::function<void(int)> m_on_expand;
		std::function<int(std::uint32_t)> m_held_of;

		item_row m_item_row{row_density};
		rich_text::paragraph m_empty_notice;
		rich_text::paragraph m_drop_cue;
		kit_button m_sort{ui_widgets::button_width::m};
		kit_button m_expand{ui_widgets::button_width::m};
		int m_button_h = fallback_button_h;

		int m_hover_index = -1;           // list index under the cursor, -1 = none
		std::uint64_t m_press_row_id = 0;   // the row a left press landed on, until release
		int m_press_x = 0;
		int m_press_y = 0;
		bool m_dragging = false;          // the pressed row became a drag
		std::uint64_t m_held_warehouse_row_id = 0; // the row an amount prompt holds
		std::uint64_t m_held_bag_row_id = 0; // the bag item an amount prompt holds
		std::uint64_t m_pending_take_row_id = 0; // the row a whole take was sent for, until the next snapshot
		double m_pending_take_left = 0.0;
	};

} // namespace hb::client
