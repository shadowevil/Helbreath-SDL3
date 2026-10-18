#pragma once

#include "events.h"
#include "renderer.h"
#include "rich_text.h"
#include "ui_list_popup.h"
#include "ui_text_memo.h" // face_stamp - the no-match notice, laid out once per bake

#ifdef DEF_CLAUDE_TESTING
#include "agent_widget.h"
#endif

#include "shared/util/claude_testing.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// The UI kit's emoji picker (HB-0612, lifted out of the chat overlay): a bare ':' in a chat input opens a list of
// shortcodes under (or over) it, filtered as the shortcode is typed, and Tab / Enter / a click puts the ":shortcode:"
// in. A bare ':' pins the last used emoji and the ten most used above the full list, past a divider (HB-0620, usage
// kept in client_logistics); a query nothing matches shows the kit's no-match notice instead of a list. One instance
// per input; the input owns the field and says which way the list opens. The list itself (selection, scroll, wheel,
// press-to-row, Up / Down) is the kit's list_popup_rows.
namespace hb::client
{

	class font;
	class editable_text;

	class emoji_picker
	{
	public:
		struct faces
		{
			font& body;
			font& emoji;
		};

		[[nodiscard]] bool is_open() const { return m_open; }
		// a picker on a chat line: its picks are discounted when that line is sent (client_logistics)
		void set_chat_line(bool chat_line) { m_chat_line = chat_line; }
		[[nodiscard]] const rect& panel() const { return m_list.panel(); }

		// Re-derives the list from the field's value and caret; called after every edit.
		void update(const editable_text& field);
		void close(std::string_view reason);
		// Escape / Up / Down / Tab / Enter while the list is up; `inserted` is set when a shortcode went in.
		bool handle_key(key_code key, editable_text& field, bool& inserted);
		// A press inside the panel: picks the row under it. true = the press was the panel's.
		bool press(int pointer_x, int pointer_y, editable_text& field, bool& inserted);
		// a wheel over the panel scrolls it; true = consumed
		bool wheel(int notches, int pointer_x, int pointer_y, const list_popup_metrics& metrics);
		// Draws the list `metrics.row_height` per row at `anchor`, or forgets the panel when closed.
		void render(renderer& target, const faces& face_set, const list_popup_anchor& anchor,
		            const list_popup_metrics& metrics);

#ifdef DEF_CLAUDE_TESTING
		// the listed rows (the pick marked) as `<prefix>row<N>`, rects through `to_screen`
		void agent_widgets(std::vector<agent_widget>& out, std::string_view prefix,
		                   const std::function<rect(const rect&)>& to_screen) const;
#endif

	private:
		// a row of m_matches that is the pinned rows' divider, not an emoji
		static constexpr std::size_t divider_row = static_cast<std::size_t>(-1);
		// the most-used emoji pinned under the last used one (user ruling, 2026-10-16: "the top 10")
		static constexpr std::size_t pinned_top_count = 10;
		static constexpr std::string_view id_none_match = "chat.emoji.none_match";

		// the rows' content height, cut to the visible ceiling
		[[nodiscard]] int wanted_height() const;
		void set_rows();
		void show(std::size_t anchor, const std::string& query, std::vector<std::size_t>&& matches);
		bool insert_picked(editable_text& field);
		// the ':' that opened the shortcode run ending at the caret, or npos
		[[nodiscard]] static std::size_t find_anchor(const std::string& value, std::size_t caret);
		// whether the ':' at `anchor` closes a ":word:" run rather than opening a new one
		[[nodiscard]] static bool closes_shortcode_run(const std::string& value, std::size_t anchor);
		[[nodiscard]] static std::vector<std::size_t> match_shortcodes(const std::string& query);
		// a bare ':' list: the pins (last used, then the top by count), the divider, then every other emoji
		[[nodiscard]] static std::vector<std::size_t> pinned_then_rest();
		// ":shortcode:" - what the picker inserts and the wire carries
		[[nodiscard]] static std::string wrap_shortcode(std::string_view shortcode);
		// A row's label laid out once per query: the matched ":prefix" in gold and the "rest:" after it, one rich_text
		// line, plus the glyph's measured width.
		struct row_label
		{
			rich_text::block laid;
			int glyph_width = 0;
		};
		const row_label& label_for(std::size_t entry_index, const faces& face_set);
		void draw_row(renderer& target, const faces& face_set, const list_popup_metrics& metrics, const row_label& label,
		              int codepoint, int row_y, bool selected) const;

		static constexpr std::size_t shortcode_delimiter_count = 2; // one ':' either side
		static constexpr int max_visible_rows = list_popup_metrics::stock_visible_rows; // until the first render's

		bool m_open = false;
		bool m_chat_line = false;
		std::size_t m_anchor = 0;           // byte index of the ':' that opened it
		std::string m_query;                // typed since, lowercased shortcode characters
		std::vector<std::size_t> m_matches; // indices into emoji_store::entries() (divider_row marks the divider)
		std::string m_notice_query;         // the query nothing matched: the notice shows (empty = none)
		rich_text::block m_notice_laid;     // its line, laid out once per query
		face_stamp m_notice_stamp;          // the face bake the notice was laid out in; reset = lay out again
		list_popup_rows m_list;              // selection, scroll (px), wheel and press-to-row; placed in render
		int m_rows_shown = max_visible_rows; // the metrics' row count, from the last render
		int m_row_height = 0;               // the row pitch the panel was last drawn at
		int m_divider_height = list_popup_metrics::stock_divider_height;
		// what the list's rows were last built from: set_rows rebuilds only when one of these moves
		std::uint64_t m_matches_revision = 0;
		std::uint64_t m_rows_revision = 0;
		int m_rows_row_height = -1;
		int m_rows_divider_height = -1;
		rect m_track{};
		std::unordered_map<std::size_t, row_label> m_labels; // by emoji_store index; cleared when the query moves
		const font* m_label_face = nullptr;                  // the faces the labels were laid in
		int m_label_line = 0;
	};

} // namespace hb::client
