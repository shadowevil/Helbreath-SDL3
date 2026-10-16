#pragma once

#include "rich_text.h"
#include "social_book.h"
#include "ui_controls.h"
#include "ui_icon_button.h"
#include "ui_icons.h"
#include "ui_layout.h"
#include "ui_message_input.h"

#ifdef DEF_CLAUDE_TESTING
#include "agent_widget.h"
#endif

#include "shared/util/claude_testing.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	class font;
	struct screen_context;

	// THE SOCIAL PANE (HB-0563): the chat dialog's Social tab. Sections on the left (Friends, Ignored, and Privacy for
	// a citizen); on the right the selected section: the friends with their online dot, level and map and a message
	// and a remove button, or the ignored names with a remove button, each with an add-by-name field that answers
	// inline; or the Privacy rows choosing who sees the viewer's level and map. A traveler keeps no friends list, so
	// Friends shows a line saying who keeps one and Privacy is not listed; ignoring stays open to everyone.
	class chat_social_pane
	{
	public:
		explicit chat_social_pane(social_book& book);

		// the input needs a face, so it is built when the dialog opens
		void open(screen_context& ctx);
		void layout(const rect& area, screen_context& ctx);
		void render(renderer& target, screen_context& ctx);
		// the open choice list, drawn over everything else in the window
		void render_overlay(renderer& target, screen_context& ctx);
		// the hover hint at the cursor, when it has rested on a control that explains itself; `local_x/y` is the cursor
		// in the dialog's own space, so a hint never outlives the pointer leaving its control
		void render_tip(renderer& target, screen_context& ctx, int local_x, int local_y);
		// a pointer event in the dialog's own space, or a key; true = consumed
		bool handle_event(const event& incoming, screen_context& ctx);
		// `shown`: the Social tab is the page on screen
		void update(double step_seconds, bool shown);
		void clear_hover();
		[[nodiscard]] bool has_open_popup() const;

		[[nodiscard]] bool input_active() const;
		void blur_input();
		// a left press at a point in the dialog's space that is not on the input lets go of the keyboard
		void blur_unless_on_input(int local_x, int local_y);

		// the message button: the dialog opens the conversation with this friend in the Messages tab
		std::function<void(const std::string& name)> m_on_message;

#ifdef DEF_CLAUDE_TESTING
		// the sections, the rows and their buttons, the choices and the input, in the dialog's local space
		void agent_widgets(std::vector<agent_widget>& out) const;
#endif

	private:
		// the left column's entries, in order (Privacy is left out for a traveler)
		enum class section : std::uint8_t
		{
			friends = 0,
			ignored = 1,
			privacy = 2,
		};
		static constexpr std::size_t section_count = 3;
		// each section's glyph, in section order
		static constexpr std::array<int, section_count> section_glyphs{ui_icons::group, ui_icons::block,
		                                                                ui_icons::visibility};

		// what a hint is about, so the hint text is formatted once per control rather than per frame
		enum class tip_kind : std::uint8_t
		{
			none,
			message,        // a friend's message button
			remove_friend,  // a friend's remove button
			remove_ignored, // an ignored name's remove button
			ignored_friend, // a friend shown red, because the viewer also ignores them
		};

		// the section column: a share of the pane, held between a floor and a ceiling (logical px)
		static constexpr int list_percent = 34;
		static constexpr int list_min_width = 92;
		static constexpr int list_max_width = 130;
		static constexpr int pane_gutter = 6;
		static constexpr int row_pad_x = 4;
		static constexpr int row_pad_y = 3;
		static constexpr int icon_gap = 5;     // between a section's glyph and its name
		static constexpr int dot_gap = 4;      // between the presence dot and the name
		static constexpr int detail_gap = 1;   // between a friend's name line and the level / map line under it
		static constexpr int column_gap = 8;   // between the level column and the map
		static constexpr int button_gap = 3;   // between two row buttons, and the name before them
		static constexpr int view_pad = 5;     // the right pane's air inside its box
		static constexpr int input_pad = 3;    // the add band's air above and below
		static constexpr int input_height = 20;
		static constexpr int strip_gap = 2;    // between the answer line and the field under it
		static constexpr int privacy_row_gap = 9;   // between two privacy rows
		static constexpr int privacy_line_gap = 3;  // between a row's choice and its explanation
		static constexpr int choice_label_gap = 6;  // between "Show my level to" and its choice
		static constexpr int choice_height = 18;    // the choice's closed box
		// how long an answer stays in the add band before the band's own hint returns
		static constexpr double answer_seconds = 6.0;
		// m_built_revision before the first build: no book revision can equal it
		static constexpr std::uint64_t never_built = ~std::uint64_t{0};
		static constexpr int no_width = -1;
		static constexpr int no_item = -1;
		// the widest level the level column is measured for
		static constexpr std::string_view widest_level_sample = "000";

		// lang.json ids
		static constexpr std::array<std::string_view, section_count> id_sections{
			"chat.social.section.friends", "chat.social.section.ignored", "chat.social.section.privacy"};
		static constexpr std::string_view id_count = "chat.social.count";
		static constexpr std::string_view id_level = "chat.social.friend.level";
		static constexpr std::string_view id_offline = "chat.social.friend.offline";
		static constexpr std::string_view id_withheld = "chat.social.withheld";
		static constexpr std::string_view id_friends_empty = "chat.social.friends.empty";
		static constexpr std::string_view id_ignored_empty = "chat.social.ignored.empty";
		static constexpr std::string_view id_friends_traveler = "chat.social.friends.traveler";
		static constexpr std::string_view id_friends_placeholder = "chat.social.friends.placeholder";
		static constexpr std::string_view id_ignored_placeholder = "chat.social.ignored.placeholder";
		static constexpr std::string_view id_friends_hint = "chat.social.friends.hint";
		static constexpr std::string_view id_ignored_hint = "chat.social.ignored.hint";
		static constexpr std::string_view id_privacy_intro = "chat.social.privacy.intro";
		static constexpr std::array<std::string_view, social_visibility_field_count> id_privacy_rows{
			"chat.social.privacy.row.level", "chat.social.privacy.row.map"};
		// the choices, in social_visibility order (hidden, added, anyone)
		static constexpr std::size_t choice_count = static_cast<std::size_t>(social_visibility::anyone) + 1;
		static constexpr std::array<std::string_view, choice_count> id_privacy_options{
			"chat.social.privacy.option.hidden", "chat.social.privacy.option.added", "chat.social.privacy.option.anyone"};
		// [field][choice]: one plain sentence saying who sees that field
		static constexpr std::array<std::array<std::string_view, choice_count>, social_visibility_field_count> id_privacy_explain{{
			{"chat.social.privacy.explain.level.hidden", "chat.social.privacy.explain.level.added",
			 "chat.social.privacy.explain.level.anyone"},
			{"chat.social.privacy.explain.map.hidden", "chat.social.privacy.explain.map.added",
			 "chat.social.privacy.explain.map.anyone"}}};
		static constexpr std::string_view id_tip_message = "chat.social.tip.message";
		static constexpr std::string_view id_tip_remove_friend = "chat.social.tip.remove_friend";
		static constexpr std::string_view id_tip_remove_ignored = "chat.social.tip.remove_ignored";
		static constexpr std::string_view id_tip_ignored_friend = "chat.social.tip.ignored_friend";

		// one list row's controls and text, rebuilt when the book moves rather than per frame
		struct row_controls
		{
			std::string name;
			std::string level;    // "Level 42", "Level -" (friends only)
			std::string map;      // the localized map, or the dash (friends only)
			bool online = false;
			bool ignored = false; // a friend the viewer also ignores: the name shows red
			int name_width = 0;
			rect name_area{};     // where the name was drawn, for its hint
			icon_button message;  // friends only
			icon_button remove;
		};

		// one privacy row: the sentence's lead, its choice, and the explanation of the current choice
		struct privacy_row
		{
			std::string label;
			int label_width = 0;
			dropdown choice;
			rich_text::block explain;
			int choice_seen = -1; // the choice the explanation was laid out for
			// placed by layout (unscrolled content offsets from the pane's content top)
			int label_y = 0;
			int choice_y = 0;
			int explain_y = 0;
			bool choice_below = false; // the lead and the choice did not fit one line
		};

		[[nodiscard]] bool friends_closed() const; // Friends shows for a traveler, who keeps no list
		[[nodiscard]] bool shows_input() const;
		[[nodiscard]] social_kind current_kind() const;
		void select(section which);
		// rebuilds the section column, the rows and their text when the book (or the viewer's side) moved
		void sync(screen_context& ctx);
		void sync_sections(screen_context& ctx);
		void sync_rows(screen_context& ctx);
		void sync_placeholder();
		// a two-line friend row's height, and the least the list keeps when the add band grows
		[[nodiscard]] static int friend_row_height(screen_context& ctx);
		// wraps the add band's line (the fresh answer, else the band's hint) to `width`, when either moved
		void layout_strip(int width, screen_context& ctx);
		void layout_rows(screen_context& ctx);
		void layout_privacy(int width, screen_context& ctx);
		void submit();
		void render_sections(renderer& target, screen_context& ctx);
		void render_rows(renderer& target, screen_context& ctx);
		void render_row(renderer& target, screen_context& ctx, int item);
		void render_privacy(renderer& target, screen_context& ctx);
		void render_add_band(renderer& target, screen_context& ctx);
		// a centred wrapped line in the right pane (an empty list's hint, the traveler's line)
		void render_centred_hint(renderer& target, screen_context& ctx, std::string_view id);
		bool handle_row_buttons(const event& incoming, screen_context& ctx);
		bool handle_privacy(const event& incoming, screen_context& ctx);
		void track_tip(int local_x, int local_y);
		[[nodiscard]] std::string tip_text() const;
		[[nodiscard]] rect tip_area() const;
		[[nodiscard]] static std::string format_one(std::string_view id, std::string_view value);
		[[nodiscard]] static std::string format_two(std::string_view id, std::string_view first, std::string_view second);
		// the map's localized name, the raw name when it has none, or the dash when it is withheld
		[[nodiscard]] static std::string map_text(screen_context& ctx, const std::string& raw);

		social_book& m_book;
		two_pane m_panes;
		row_list m_sections;
		std::vector<section> m_section_order; // the section each left row stands for
		std::vector<std::string> m_section_counts; // "3/50", empty for Privacy
		std::vector<int> m_section_name_widths;    // measured with the rows, never per frame
		std::vector<int> m_section_count_widths;
		section m_selected = section::friends;
		row_list m_rows;
		std::vector<row_controls> m_row_controls;
		std::array<privacy_row, social_visibility_field_count> m_privacy{};
		rich_text::block m_intro;
		int m_privacy_width = no_width;
		int m_privacy_height = 0;
		int m_level_column = 0; // the level column's width, measured once per build
		std::unique_ptr<message_input> m_input;
		std::uint64_t m_built_revision = never_built;
		bool m_built_traveler = false;
		section m_built_section = section::friends;

		rich_text::block m_hint_laid; // the centred hint, wrapped once per width and text
		std::string_view m_hint_id;
		int m_hint_width = no_width;

		rich_text::block m_strip_laid; // the add band's line, wrapped once per text and width
		std::string m_strip_text;
		int m_strip_width = no_width;
		color m_strip_ink = ui_colors::input_placeholder;

		std::uint64_t m_answer_serial = 0; // the book's answer this pane last showed
		double m_answer_left = 0.0;        // seconds the answer stays

		tip_kind m_tip = tip_kind::none;
		int m_tip_item = no_item;
		double m_tip_seconds = 0.0;
	};

} // namespace hb::client
