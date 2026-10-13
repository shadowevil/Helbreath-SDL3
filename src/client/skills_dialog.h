#pragma once

#include "dialog.h"
#include "rich_text.h"          // the detail pane's paragraphs, laid out once
#include "skills_placeholder.h" // the placeholder rows until the server roster lands
#include "ui_layout.h"          // row_list, two_pane, the progress bar

#include <array>
#include <cstddef>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::client
{

	// THE SKILLS AND MASTERY WINDOW (HB-0487, .claude/design/plans/skills.md sect. 7.7): two bottom tabs, each a
	// grouped list of rows on the left and the selected row's detail on the right. Placeholder content only.
	class skills_dialog final : public closable_dialog
	{
	public:
		skills_dialog();

		void on_open(screen_context& ctx) override;
		void update(double step_seconds) override;
		void clear_hover() override;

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
		static constexpr two_pane_style panes_split{.split_percent = 52, .gutter = 6, .viewport_inset = 2};

		// the icon slots (art pending: drawn as empty bordered boxes); sizes are the user's 2026-10-12 decision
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

		// Every string a row and its detail show, built once from lang.json and the placeholder table.
		struct mastery_text
		{
			std::string name;
			std::string group_line; // "Melee mastery"
			std::string rank_line;  // "Rank 62 / 100"
			std::string next_line;  // "Next point: 15%"
			std::string raised_by;
			std::vector<tier_text> bonuses; // empty = no Rank bonuses section
			std::size_t group = 0;
			double fraction = 0.0;
			double next_point = 0.0;
		};

		struct skill_text
		{
			std::string name;
			std::string cost_line; // "15 stamina - 8s", under the name
			std::string group_line;
			std::string description;
			std::string cost;
			std::string cooldown;
			std::string requires_value;
			std::size_t group = 0;
			bool learned = false;
			bool requirement_met = false;
		};

		static constexpr double round_half = 0.5;   // rounds a fraction to the nearest whole percent or rank
		static constexpr double full_opacity = 1.0; // the detail paragraphs never fade

		// a lang.json placeholder ("{rank}") and the text it becomes
		using lang_value = std::pair<std::string_view, std::string>;
		// a lang.json template with its named placeholders filled
		[[nodiscard]] static std::string fill(std::string_view key, std::initializer_list<lang_value> values);
		[[nodiscard]] static int percent_of(double fraction);

		void build_text();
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
		void draw_skill_detail(renderer& target, const rect& box, screen_context& ctx);
		// An icon slot with no art yet: the kit's bordered field box at the slot's size.
		static void draw_icon_slot(renderer& target, int x, int y, int size);
		// One "label ....... value" line across the detail pane; returns the y under it.
		int draw_detail_pair(renderer& target, font& face, int x, int y, int width, const std::string& label,
		                     const std::string& value, const color& value_ink) const;

		std::vector<mastery_text> m_masteries;
		std::vector<skill_text> m_skills;
		std::array<std::string, skills_placeholder::group_name_keys.size()> m_group_names{};
		std::string m_points_line; // "Mastery points 342 / 700"
		std::string m_rank_bonuses;
		std::string m_not_learned;
		std::string m_cost_label;
		std::string m_cooldown_label;
		std::string m_requires_label;

		std::array<two_pane, page_count> m_panes{};
		std::array<row_list, page_count> m_lists{};
		// the detail paragraphs, re-wrapped only when the selection or width changes
		rich_text::paragraph m_detail_paragraph;

		// measured once at open
		int m_name_line = 0;
		int m_label_line = 0;
		int m_bold_line = 0;
		int m_row_height = 0;
		int m_footer_height = 0;
		int m_points_width = 0;
	};

} // namespace hb::client
