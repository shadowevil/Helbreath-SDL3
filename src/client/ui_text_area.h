#pragma once

#include "events.h"
#include "renderer.h"
#include "rich_text.h"
#include "ui_controls.h"      // scroll_view - the area's own viewport and scrollbar
#include "ui_dropdown.h"      // dropdown_metrics - the emoji list's measures
#include "ui_editable_text.h"
#include "ui_emoji_picker.h"

#include "agent_widget.h" // gated internally by DEF_CLAUDE_TESTING

#include "shared/util/claude_testing.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The UI kit's multi-line text area (HB-0605, first user: the letter body). The one-line text_box's conventions over
// several rows: the value is raw markup in printable ASCII plus '\n', formatted LIVE (a span's markers hide and show
// dimmed while the caret is in or beside them), a ":shortcode:" draws as one emoji and edits as one unit, and a bare
// ':' opens the kit emoji picker. It wraps at word boundaries (a word wider than a row breaks by character), owns a
// caret, a mouse or Shift selection, the clipboard, a vertical scroll that follows the caret, and an optional
// "used / limit" counter under the field. One owner places it, renders it and routes events in its own space.
namespace hb::client
{

	class font;
	class sprite;

	class text_area : public editable_text
	{
	public:
		text_area(font& text_face, std::size_t max_bytes);

		// --- options, set where the area is made ---
		void set_font(font& text_face);
		// opts in to emoji glyphs and the picker; nullptr (the default) leaves a shortcode as its letters
		void set_emoji_face(font* emoji_face);
		void set_syntax(rich_text::allowed_syntax allowed);
		// a cap on VISIBLE characters (rich_text::visible_length under the syntax) on top of the byte cap; 0 = none
		void set_visible_limit(std::size_t limit) { m_max_visible = limit; }
		// the most '\n' the value may hold (Enter and a paste stop there); 0 = no line breaks at all
		void set_line_break_limit(std::size_t limit) { m_max_breaks = limit; }
		void set_placeholder(std::string text) { m_placeholder = std::move(text); }
		// The counter under the field: `counter_template` is a lang.json template taking {0} used and {1} the visible
		// limit, drawn right-aligned in `counter_face`. No face = no counter row.
		void set_counter(font* counter_face, std::string counter_template);

		// The whole control: the field, then the counter row under it when there is one.
		void set_bounds(const rect& whole);
		[[nodiscard]] const rect& bounds() const { return m_bounds; }
		[[nodiscard]] const rect& field_bounds() const { return m_field; }

		// --- the value ---
		[[nodiscard]] const std::string& get_value() const override { return m_value; }
		[[nodiscard]] std::size_t get_caret() const override { return m_caret; }
		bool replace_range(std::size_t begin, std::size_t end, std::string_view text) override;
		// filtered to what may be typed and cut to the caps; the caret goes to the end
		void set_value(std::string_view value);
		void clear();
		[[nodiscard]] bool empty() const { return m_value.empty(); }
		// the visible characters the counter shows (the server counts the same)
		[[nodiscard]] std::size_t visible_length() const;
		[[nodiscard]] std::size_t visible_limit() const { return m_max_visible; }
		[[nodiscard]] const std::string& counter_text() const;

		// --- focus ---
		void set_active(bool active);
		[[nodiscard]] bool is_active() const { return m_active; }
		[[nodiscard]] bool picker_open() const { return m_picker.is_open(); }
		// Escape's first job while the list is up; true when it was open
		bool close_picker();

		void update(double step_seconds); // the caret's blink and the scroll's ease
		// `kit` draws the scrollbar, `placeholder_face` the greyed hint while the value is empty
		void render(renderer& target, sprite& kit, font& placeholder_face);
		// the emoji list, unclipped over everything else in the window: call it last
		void render_overlay(renderer& target, const dropdown_metrics& metrics);
		// A pointer event in the owner's space, or a key while focused. A press on the field focuses it and places the
		// caret; one elsewhere unfocuses it (not consumed). A focused area takes every key but Tab and Escape.
		bool handle_event(const event& incoming);

#ifdef DEF_CLAUDE_TESTING
		// the emoji list's rows while it is up, as `<prefix>row<N>`
		void agent_picker_widgets(std::vector<agent_widget>& out, std::string_view prefix) const;
#endif

	private:
		static constexpr int border_width = 1;
		static constexpr int text_pad_x = 4;   // the text's inset inside the border
		static constexpr int text_pad_y = 3;
		static constexpr int caret_width = 1;
		static constexpr int counter_gap = 2;  // between the field and the counter under it
		static constexpr double caret_blink_seconds = 0.5;
		static constexpr char first_printable_ascii = ' ';
		static constexpr char last_printable_ascii = '~';
		static constexpr char line_break = '\n';
		static constexpr char carriage_return = '\r';
		static constexpr char tab_character = '\t';
		static constexpr std::uint8_t revealed_marker_alpha = 120; // a shown marker is dimmed, so it reads as markup
		static constexpr int picker_room_rows = 2; // the list opens up when fewer rows than this fit under the caret

		// One drawn character (an emoji, a revealed marker byte, a space or a line break), placed on its row.
		struct unit
		{
			std::size_t begin = 0; // raw byte range it was typed as (an escape includes its backslash)
			std::size_t end = 0;
			int row = 0;
			int left = 0;
			int right = 0;
			bool line_break = false;
		};
		// one drawn run on a row: styled text, or a revealed marker run (plain, dimmed)
		struct piece
		{
			rich_text::span style; // its text is the run's text
			int row = 0;
			int x = 0;
			bool marker = false;
		};
		struct row_span
		{
			std::size_t first = 0; // index into units
			std::size_t end = 0;   // one past the last
		};
		struct layout_view
		{
			std::vector<unit> units;
			std::vector<piece> pieces;
			std::vector<row_span> rows; // at least one, even when empty
		};
		// where a caret draws: its row and x from the text's left
		struct caret_spot
		{
			int row = 0;
			int x = 0;
		};

		// Rebuilt only when the value, the revealed markers, the faces, the syntax or the wrap width change: a caret move
		// re-lays the text only when it steps into or out of a formatted span; the caret itself reads the cached units.
		[[nodiscard]] const layout_view& view() const;
		[[nodiscard]] const std::vector<rich_text::span>& parsed() const;       // per value
		[[nodiscard]] const std::vector<std::size_t>& revealed() const;          // per value and caret
		[[nodiscard]] rich_text::faces faces() const;
		[[nodiscard]] rich_text::allowed_syntax live_syntax() const;
		[[nodiscard]] int line_height() const;
		[[nodiscard]] int wrap_width() const;
		[[nodiscard]] rect text_viewport() const;

		[[nodiscard]] static bool is_typeable(char character);
		// `text` as it may go in: CR LF and lone CR become '\n', a tab a space, anything else unprintable is dropped
		[[nodiscard]] static std::string filtered(std::string_view text);
		[[nodiscard]] bool fits(std::string_view candidate) const;

		[[nodiscard]] caret_spot spot_of(std::size_t index) const;
		[[nodiscard]] std::size_t row_start(int row) const;
		[[nodiscard]] std::size_t row_end(int row) const;
		[[nodiscard]] std::size_t index_at(int x, int row) const;
		[[nodiscard]] std::size_t index_from_point(int local_x, int local_y) const;
		[[nodiscard]] std::size_t step_back(std::size_t index) const;
		[[nodiscard]] std::size_t step_forward(std::size_t index) const;
		[[nodiscard]] std::size_t word_stop_back(std::size_t from) const;
		[[nodiscard]] std::size_t word_stop_forward(std::size_t from) const;
		[[nodiscard]] bool has_selection() const { return m_caret != m_anchor; }
		void selection_range(std::size_t& first, std::size_t& last) const;

		// What moved the caret. A pointer (press or drag) never re-snaps a wheel stop, so the text holds still under it.
		enum class caret_cause : std::uint8_t
		{
			keyboard, // a key or an edit: the scroll settles on whole rows
			pointer,
		};
		void move_caret(std::size_t index, bool keep_selection, caret_cause cause = caret_cause::keyboard);
		void move_vertically(int rows, bool keep_selection);
		void ensure_caret_visible(caret_cause cause);
		void sync_scroll();
		// whole rows that fit the viewport inside its padding (at least one)
		[[nodiscard]] int rows_fitting(int viewport_height) const;
		// A row whose drawn top is `row_top` reaches inside the padding bands: one wholly in a band (the row above the
		// top one at a whole-row stop) or beyond is not drawn, so nothing relies on the clip alone to stay in the field.
		[[nodiscard]] bool row_in_view(int row_top) const;
		void reset_blink();
		// after any change of value or caret: the picker re-reads, the scroll follows
		void edited(caret_cause cause = caret_cause::keyboard);

		void erase_selection();
		void insert_text(std::string_view text);
		void erase_backward();
		void erase_forward();
		void erase_word(bool backward);

		bool handle_press(const event& incoming);
		bool handle_key(const event& incoming);
		void handle_ctrl_key(key_code key, bool shift);
		void copy_selection() const;

		void render_selection(renderer& target, const layout_view& shown, int text_x, int text_y) const;
		void render_text(renderer& target, const layout_view& shown, int text_x, int text_y) const;
		void render_counter(renderer& target) const;

		font* m_font = nullptr;       // never null after construction; a pointer so set_font can re-seat it
		font* m_emoji_face = nullptr; // non-null = emoji glyphs and the picker
		font* m_counter_face = nullptr;
		std::string m_counter_template;
		rich_text::allowed_syntax m_syntax = rich_text::no_syntax;
		std::size_t m_max_bytes = 0;
		std::size_t m_max_visible = 0;
		std::size_t m_max_breaks = 0;
		std::string m_placeholder;

		rect m_bounds{};
		rect m_field{};
		scroll_view m_scroll;

		std::string m_value;
		std::size_t m_caret = 0;
		std::size_t m_anchor = 0;
		std::optional<int> m_goal_x; // the column Up / Down aim for, kept across a run of them
		bool m_active = false;
		bool m_dragging = false;
		double m_blink_elapsed = 0.0;
		bool m_caret_visible = true;
		bool m_follow_owed = false; // the caret moved before the field had a size: set_bounds scrolls to it
		int m_laid_viewport_height = 0; // the size set_bounds last saw: a change keeps the caret in view
		int m_laid_wrap_width = 0;
		emoji_picker m_picker;

		mutable std::optional<std::string> m_parse_value; // the value m_spans was parsed from (empty = stale)
		mutable const font* m_parse_emoji = nullptr;
		mutable std::vector<rich_text::span> m_spans;
		mutable std::optional<std::size_t> m_shown_caret; // the caret m_shown was found for (empty = stale)
		mutable std::vector<std::size_t> m_shown;
		mutable std::optional<std::string> m_view_value; // the value m_view was built for (empty = stale)
		mutable std::vector<std::size_t> m_view_shown;
		mutable const font* m_view_font = nullptr;
		mutable const font* m_view_emoji = nullptr;
		mutable int m_view_width = 0;
		mutable layout_view m_view;
		mutable std::optional<std::string> m_counter_value; // the value the counter text was formatted for
		mutable std::string m_counter_text;
		mutable std::size_t m_visible_cached = 0;
	};

} // namespace hb::client
