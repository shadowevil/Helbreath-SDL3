#pragma once

#include "dialog.h"
#include "rich_text.h"          // the detail pane's paragraphs, laid out once
#include "mastery_display.h"    // group headings, icons and gain phrasing for the server roster
#include "skills_placeholder.h" // the Skills tab's placeholder rows
#include "ui_layout.h"          // row_list, two_pane, the progress bar
#include "ui_text_memo.h"       // face_stamp - the footer widths, measured once per bake

#include "shared/net/protocol.h" // character_mastery_entry

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::client
{
	class content_cache;

	// THE SKILLS AND MASTERY WINDOW (HB-0487, .claude/design/plans/skills.md sect. 7.7): two bottom tabs, each a
	// grouped list of rows on the left and the selected row's detail on the right. The Mastery tab shows the server
	// roster (HB-0489) and the character's masteries; the Skills tab is still placeholder content.
	class skills_dialog final : public closable_dialog
	{
	public:
		skills_dialog();

		void on_open(screen_context& ctx) override;
		void update(double step_seconds) override;
		void clear_hover() override;

		// The roster (content cache) and the character's masteries (character_masteries; absent = 0). Rebuilds
		// only when `stamp` moves, so the caller may feed it every frame.
		void set_masteries(const content_cache& content,
		                   const std::vector<hb::shared::net::character_mastery_entry>& held, std::uint64_t stamp);

	protected:
		[[nodiscard]] std::vector<std::string> tab_labels() const override;
		[[nodiscard]] int page_content_height(int page) const override;
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;

		[[nodiscard]] int page_footer_height(int page) const override;
		void render_page_footer(renderer& target, int page, const rect& footer, screen_context& ctx) override;
#ifdef DEF_CLAUDE_TESTING
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;
#endif

	private:
		static constexpr int mastery_page = 0;
		static constexpr int skills_page = 1;
		static constexpr std::size_t page_count = 2;

		// the panel's content, sized to seat both panes and the header band inside the 640x480 baseline view
		static constexpr int content_width = 470;
		static constexpr int panes_height = 300;
		static constexpr int fit_min_panes_height = 220; // the shortest panes the view fit cuts to at a large UI scale
		static constexpr two_pane_style panes_split{.split_percent = 52, .gutter = 6, .viewport_inset = 2};

		// the icon slots, in logical pixels (the user's 2026-10-12 decision); the 192 bake is resampled sharp to each
		static constexpr int row_icon_size = 32;
		static constexpr int group_icon_size = 16;
		static constexpr int detail_icon_size = 64;

		// a list row: icon, then the name over its bar or cost line
		static constexpr int row_pad_x = 4;
		static constexpr int row_pad_y = 3;
		static constexpr int row_icon_gap = 6;
		static constexpr int row_line_gap = 2; // between the name and the line under it
		static constexpr int lock_gap = 4;     // the lock glyph's air from the row's right edge
		static constexpr section_metrics group_sections{.heading_h = 20, .gap_above = 6, .rule_gap = 2, .indent = 0};
		static constexpr int group_icon_gap = 5; // between the category slot and its heading text
		static constexpr int list_pad_y = 4;     // air above the first heading and below the last row, inside the pane

		// the Skills tab's draft look: a dashed 1px row border, the script face, and the PLACEHOLDER stamp
		static constexpr int draft_dash_px = 3;
		static constexpr int draft_gap_px = 3;
		static constexpr int draft_row_inset = 1;      // the dashed border sits this far inside the row
		// the script face's logical height for a row name: a little under the regular face, so the draft names sit
		// quieter than the mastery names beside them (black_chancery runs large for its nominal size)
		static constexpr float draft_name_height = 12.0f;
		static constexpr std::string_view number_token = "{0}"; // skills.placeholder.name's row number
		static constexpr std::string_view skill_widget_prefix = "placeholder_skill"; // the bridge's row id, + number
		static constexpr int stamp_margin = 6;         // the stamp's air from the window's bottom-right corner
		static constexpr int stamp_pad_x = 5;          // the stamp text's air inside its border
		static constexpr int stamp_pad_y = 2;

		// the slim footer band under the panes: the mastery points counter, right-aligned
		static constexpr int footer_pad_y = 1;
		static constexpr int footer_pad_x = 4;

		// the detail pane
		static constexpr int detail_pad = 6;
		static constexpr int detail_gap = 6;       // between blocks
		static constexpr int detail_text_gap = 8;  // between the large icon and the text beside it
		static constexpr int tier_rank_column = 34; // the "100%" column of a rank bonus row, before its label

		// One rank bonus row: the rank that unlocks it, shown as "100%", and its label.
		struct tier_text
		{
			int rank = 0;
			std::string rank_label;
			std::string label;
		};

		// Every string a row and its detail show, built from the roster, the loc cache and lang.json on each change.
		// No next-point readout: the server sends a hidden progress counter with no threshold to measure it against.
		struct mastery_text
		{
			std::string internal_name; // the roster key, the agent bridge's widget id
			std::string name;
			std::string group_line; // "Melee mastery"
			std::string rank_line;  // "Rank 62 / 100"
			std::string description; // server content, 'mastery.<internal_name>.description' (raw key when missing)
			std::string raised_by;   // empty for a gain type the client has no phrasing for
			std::vector<tier_text> bonuses; // empty = no Rank bonuses section
			mastery_icons::frame icon = mastery_icons::none;
			std::size_t group = 0;
			int rank = 0;
			double fraction = 0.0;
		};

		// A placeholder row (HB-0534): "Skill 1".. and its dashed value line, drawn as a draft
		struct skill_text
		{
			std::string name;
			std::string cost_line; // "-- stamina - --s", under the name
			std::size_t group = 0;
		};

		// the server content keys the roster resolves through: 'mastery.<internal_name>.name' and
		// 'mastery_bonus.<bonus_kind>.label' (loc_mastery)
		static constexpr std::uint64_t never_built = ~std::uint64_t{0};
		static constexpr std::string_view mastery_bonus_namespace = "mastery_bonus";
		static constexpr std::string_view name_field = "name";
		static constexpr std::string_view label_field = "label";
		static constexpr std::string_view description_field = "description";
		static constexpr double full_opacity = 1.0; // the detail paragraphs never fade

		// a lang.json placeholder ("{rank}") and the text it becomes
		using lang_value = std::pair<std::string_view, std::string>;
		// a lang.json template with its named placeholders filled
		[[nodiscard]] static std::string fill(std::string_view key, std::initializer_list<lang_value> values);

		void build_static_text();
		void build_mastery_text(const content_cache& content,
		                        const std::vector<hb::shared::net::character_mastery_entry>& held);
		void build_skill_text();
		void build_lists();
		void measure_metrics(screen_context& ctx);
		[[nodiscard]] static std::size_t page_index(int page);

		void draw_list(renderer& target, int page, screen_context& ctx);
		void draw_mastery_row(renderer& target, const rect& row, const mastery_text& text, screen_context& ctx) const;
		void draw_skill_row(renderer& target, const rect& row, const skill_text& text, screen_context& ctx) const;
		void draw_mastery_detail(renderer& target, const rect& box, screen_context& ctx);
		// The "Rank bonuses" heading and one row per bonus; returns the y under them.
		int draw_rank_bonuses(renderer& target, const mastery_text& text, int x, int y, int width,
		                      screen_context& ctx) const;
		int draw_skill_detail(renderer& target, const rect& box, screen_context& ctx); // returns the text bottom
		// The red PLACEHOLDER mark in the detail pane's bottom-right corner, clear of its text (a thin rounded border round kit text).
		void draw_placeholder_stamp(renderer& target, const rect& area, int text_bottom, screen_context& ctx) const;
		// An icon slot with no art yet: the kit's bordered field box at the slot's size.
		static void draw_icon_slot(renderer& target, int x, int y, int size);
		// The icon resampled sharp (Lanczos-3) to the slot; the empty slot for `none` or a sheet that failed to load.
		static void draw_icon(renderer& target, mastery_icons::frame icon, int x, int y, int size, screen_context& ctx);
		// One attempt per session: the icon sheet in sharp mode; a miss logs once and every slot draws empty.
		static void load_icons(screen_context& ctx);
		// the text-dependent measures (the footer line), redone only after a rebuild
		void measure_text(screen_context& ctx);

		std::vector<mastery_text> m_masteries;
		std::vector<skill_text> m_skills;
		std::array<std::string, mastery_display::group_count> m_group_names{};
		std::string m_points_line; // "Mastery points 342 / 700"
		std::string m_rank_bonuses;
		std::string m_draft_title;    // the Skills detail's "Draft" title
		std::string m_draft_line;     // and its one line
		std::string m_stamp_text;     // "PLACEHOLDER"

		std::array<two_pane, page_count> m_panes{};
		std::array<row_list, page_count> m_lists{};
		std::array<std::vector<mastery_icons::frame>, page_count> m_header_icons{}; // each heading's icon, by header
		// the detail paragraphs, re-wrapped only when the selection or width changes
		rich_text::paragraph m_detail_paragraph;
		rich_text::paragraph m_raised_by_paragraph; // the mastery detail's second paragraph, under the description

		// the stamp set_masteries last built from; none yet, so the first feed always builds
		std::uint64_t m_source_stamp = never_built;
		bool m_text_dirty = true;         // the text changed; measure_text runs at the next layout
		face_stamp m_text_stamp;      // the label face's bake the widths were measured in
		face_stamp m_text_bold_stamp; // and the bold label face's
		// a list row's progress bar, measured once against a row at x 0 / y 0 and offset per row
		progress_bar_layout m_row_bar{};
		int m_row_bar_width = -1; // the row width m_row_bar was measured for

		// measured once at open
		int m_name_line = 0;
		int m_label_line = 0;
		int m_bold_line = 0;
		int m_row_height = 0;
		// the Skills tab's draft rows are measured from the script face they draw in, with no icon term
		int m_draft_name_line = 0;
		int m_skill_row_height = 0;
		// the stamp's text width and line height, measured with the other text (measure_text)
		int m_stamp_width = 0;
		int m_stamp_line = 0;
		int m_footer_height = 0;
		int m_points_width = 0;
	};

} // namespace hb::client
