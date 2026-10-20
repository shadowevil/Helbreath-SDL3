#pragma once

#include "agent_widget.h" // gated internally by DEF_CLAUDE_TESTING
#include "asset_ids.h"    // ui_widgets - the Unlearn button's kit frame
#include "content_box.h"  // kit_button - the Unlearn button
#include "rich_text.h"    // paragraph - the empty list's line, laid out once
#include "settings_controls.h" // hover_dwell - the shared hint dwell the row tooltip rests on
#include "ui_controls.h"  // scroll_view - the list's viewport
#include "ui_layout.h"    // row_list, the progress bar and its mastery palette
#include "ui_text_memo.h" // face_stamp - the skill readouts measured once per face bake

#include "shared/net/protocol.h" // profession_skill_entry

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace hb::client
{
	class content_cache;
	class renderer;
	struct event;
	struct screen_context;

	// THE CHARACTER WINDOW'S PROFESSIONS TAB (HB-0645): each learned profession is a row - its name and skill over
	// the mastery bar toward its next point - in one scrolling list; the footer's Unlearn button acts on the
	// selected row. The owner (character_sheet_dialog) routes its page calls here.
	class profession_page
	{
	public:
		// The roster (content cache) and the learned rows (profession_skills). Rebuilds only when `stamp` moves,
		// so the owner may feed it every frame.
		void set_professions(const content_cache& content,
		                     const std::vector<hb::shared::net::profession_skill_entry>& held, std::uint64_t stamp);
		// Unlearn pressed on a row: the owner confirms, then sends profession_unlearn_request.
		void set_unlearn_handler(std::function<void(std::uint16_t profession_id)> handler)
		{
			m_on_unlearn = std::move(handler);
		}

		void measure(screen_context& ctx); // once at open: the row and footer heights
		void layout(const rect& area, screen_context& ctx);
		void render(renderer& target, screen_context& ctx);
		bool handle_event(const event& incoming, screen_context& ctx);

		[[nodiscard]] int footer_height() const { return m_footer_height; }
		void render_footer(renderer& target, const rect& footer, screen_context& ctx);
		bool handle_footer_event(const event& incoming, const rect& footer, screen_context& ctx);

		void update(double step_seconds);
		// The hovered row's tooltip, drawn in the cursor overlay pass so nothing covers it.
		void render_tooltip(renderer& target, screen_context& ctx);
		void cancel_press();
		void clear_hover() { m_list.clear_hover(); }
#ifdef DEF_CLAUDE_TESTING
		// each visible row (id = the internal name, value = selected) and the Unlearn button
		void agent_widgets(std::vector<agent_widget>& out, const rect& footer, screen_context& ctx);
#endif

	private:
		// Every string a row shows, built from the roster, the loc cache and lang.json on each change.
		struct row_text
		{
			std::uint16_t id = 0;
			std::string internal_name; // the agent bridge's widget id
			std::string name;          // server content, raw when un-localized
			std::string skill_line;    // "37 / 400", drawn centred in the bar
			std::string tip;           // the hover tooltip; empty when it would add nothing beyond the row
			double fraction = 0.0;     // toward the next point; full at the top
			std::uint8_t kind = 0;     // professions.kind: 1 primary, 2 secondary (0 = an old blob: primary)
			int name_width = 0;        // name measured once per face bake
		};

		static constexpr double percent_whole = 100.0; // progress shown as a percent in the tooltip
		static constexpr std::uint64_t never_built = ~std::uint64_t{0};
		// a row is one line: the name on the left, the labelled mastery bar (skill centred inside) filling the rest
		static constexpr int row_pad_x = 6;
		static constexpr int row_pad_y = 3;
		static constexpr int name_bar_gap = 8; // between the widest name and the bars
		static constexpr int list_pad_y = 4; // air above the first row and below the last, inside the pane
		static constexpr int pane_inset = 2; // the viewport, in from the pane's border
		static constexpr int empty_inset = 12; // the empty line's air from the pane's sides
		static constexpr int footer_pad = 3;   // the band around the Unlearn button (the Level-Up band's)
		// the Primary / Secondary headings over the rows (the kit's section heading)
		static constexpr section_metrics heading_metrics{.heading_h = 20, .gap_above = 6, .rule_gap = 2, .indent = 0};
		static constexpr std::uint8_t secondary_kind = 2; // game::profession_kind::secondary
		[[nodiscard]] static bool is_secondary(const row_text& row) { return row.kind == secondary_kind; }

		void build_rows(const content_cache& content,
		                const std::vector<hb::shared::net::profession_skill_entry>& held);
		void rebuild_list();
		void place_unlearn(const rect& footer, sprite& buttons);
		void measure_groups();
		void draw_row(renderer& target, const rect& row, const row_text& text, screen_context& ctx) const;
		[[nodiscard]] const row_text* selected_row() const;

		std::vector<row_text> m_rows;
		std::string m_empty_line; // no profession learned yet
		std::string m_unlearn_label;
		struct group_box
		{
			rect box;  // header band through the category's last row
			rect band; // the header band
			bool secondary = false;
		};
		std::vector<group_box> m_groups; // measured in layout
		std::string m_primary_heading;   // "Primary" / "Secondary", from lang.json
		std::string m_secondary_heading;
		std::function<void(std::uint16_t)> m_on_unlearn;

		rect m_box{};
		scroll_view m_scroll;
		row_list m_list;
		rich_text::paragraph m_empty_paragraph;
		kit_button m_unlearn{ui_widgets::kit_btn_l_normal};
		// a row's bar, measured once against a row at x 0 / y 0 and offset per row (progress-bar.md)
		progress_bar_layout m_row_bar{};
		int m_row_bar_width = -1;

		std::uint64_t m_source_stamp = never_built;
		bool m_text_dirty = true;
		face_stamp m_label_stamp;
		face_stamp m_name_stamp;
		int m_name_column = 0; // the widest name: the bars start past it
		hover_dwell m_hover;

		// measured once at open
		int m_name_line = 0;
		int m_label_line = 0;
		int m_row_height = 0;
		int m_footer_height = 0;
	};

} // namespace hb::client
