#pragma once

#include "content_box.h"     // kit_button
#include "dialog.h"
#include "inventory_panel.h" // panel_item
#include "ui_item_row.h"     // item_row - one row per granted item
#include "ui_layout.h"       // section_metrics
#include "ui_text_memo.h"    // text_memo - the count widths, once per bake

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace hb::client
{

	struct screen_context;

	// One path as the dialog shows it, resolved by the owner from the archetypes cache (HB-0629).
	struct path_choice_entry
	{
		std::uint8_t archetype_id = 0;
		std::string internal_name; // the agent widget id; never shown
		std::string name;          // localized, or the raw internal name when un-localized
		std::vector<panel_item> items; // display items, quantity = the granted count
		std::vector<std::string> counts; // per item: "x5" for a count above one, else empty (the dialog fills it)
		std::vector<std::string> spells; // localized spell names, in the cache's order
	};

	// HB-0629: the path NPC's choice window. A list of path buttons (the default one highlighted); picking one opens
	// its page - the items it grants (hover for the item tooltip) and its spells - with Back (the list again, nothing
	// granted) and Confirm (the owner sends the request; the buttons wait for the result).
	class path_choice_dialog : public closable_dialog
	{
	public:
		// `on_confirm(archetype_id)` sends the choice (false = nothing sent); `on_timeout` reports a choice no result
		// answered in time; `default_index` is the path highlighted first
		path_choice_dialog(std::string heading, std::vector<path_choice_entry> paths, std::size_t default_index,
		                   int wearer_sex, std::function<bool(std::uint8_t archetype_id)> on_confirm,
		                   std::function<void()> on_timeout);

		void on_open(screen_context& ctx) override;
		void update(double step_seconds) override; // the wait for a result runs out here
		// Escape on a path's page is Back; on the list it closes (the owner then leaves the NPC)
		void dismiss() override;
		// the server refused or failed the choice (bag full, failed): the page's buttons work again
		void choice_refused() { m_waiting = false; }
		void render_cursor_overlay(renderer& target, screen_context& ctx) override; // the hovered item's tooltip
		void clear_hover() override;

	protected:
		[[nodiscard]] int page_content_height(int page) const override;
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
		[[nodiscard]] int page_footer_height(int page) const override;
		void render_page_footer(renderer& target, int page, const rect& footer, screen_context& ctx) override;
		bool handle_page_footer_event(const event& incoming, int page, const rect& footer,
		                              screen_context& ctx) override;
		void cancel_page_press() override;
#ifdef DEF_CLAUDE_TESTING
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;
#endif

	private:
		static constexpr std::size_t no_path = static_cast<std::size_t>(-1);

		// the list, or one path's page (m_open_path)
		[[nodiscard]] bool on_list() const { return m_open_path == no_path; }
		void open_path(std::size_t index, screen_context& ctx);
		void back_to_list();
		void move_focus(int step);
		// measures the current view and sizes the panel to it (once per view change, never per frame)
		void fit(screen_context& ctx);
		[[nodiscard]] const path_choice_entry& open_entry() const { return m_paths[m_open_path]; }

		static constexpr int content_width = 300;
		static constexpr int max_content_height = 300; // a longer page scrolls
		static constexpr int content_pad = 6;
		static constexpr int path_button_gap = 6;
		static constexpr int row_h = 52;   // one item row's pitch
		static constexpr int row_gap = 4;  // the air under each card
		static constexpr int count_gap = 6; // the count keeps clear of the name
		static constexpr int name_gap = 6;  // the path name -> the first section
		static constexpr int spell_line_gap = 2;
		static constexpr int footer_pad = 6;
		static constexpr section_metrics sections{.heading_h = 20, .gap_above = 8, .rule_gap = 2, .indent = 0};

		std::vector<path_choice_entry> m_paths;
		std::function<bool(std::uint8_t)> m_on_confirm;
		std::function<void()> m_on_timeout;
		screen_context* m_ctx = nullptr; // from on_open: Escape's Back re-fits at once (dismiss has no ctx)
		double m_wait_left = 0.0;        // seconds the pending Confirm still waits for its result
		static constexpr double result_timeout_seconds = 10.0; // a result is one round trip; past this it is lost
		int m_wearer_sex = 0;
		std::size_t m_focus = 0;          // the highlighted path on the list
		std::size_t m_open_path = no_path; // the path whose page is open
		bool m_waiting = false;            // Confirm is on the wire: Back and Confirm wait for the result
		bool m_view_dirty = true;          // the view changed: fit() before the next layout
		int m_content_h = 0;               // the current view's measured height
		int m_footer_h = 0;                // the page's footer band (0 on the list)

		std::vector<kit_button> m_path_buttons; // one per path, in m_paths order
		kit_button m_back{ui_widgets::kit_btn_m_normal};
		kit_button m_confirm{ui_widgets::kit_btn_m_normal, kit_button_role::primary};
		item_row m_item_row;
		std::vector<rect> m_row_rects; // the open page's item cards, from the last layout
		int m_page_top = 0;             // the scrolled top of the content, from the last layout
		static constexpr std::size_t count_width_cache_cap = 64;
		mutable text_memo<int> m_count_width{count_width_cache_cap};
		int m_hover_item = -1;          // the item card under the cursor (-1 = none), for the tooltip
		rect m_footer_buttons{};        // Back + Confirm, window-local, from the last draw: the tooltip keeps off them
	};

} // namespace hb::client
