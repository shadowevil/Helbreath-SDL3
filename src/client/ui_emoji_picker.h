#pragma once

#include "events.h"
#include "renderer.h"
#include "rich_text.h"
#include "ui_list_popup.h"

#ifdef DEF_CLAUDE_TESTING
#include "agent_widget.h"
#endif

#include "shared/util/claude_testing.h"

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// The UI kit's emoji picker (HB-0612, lifted out of the chat overlay): a bare ':' in a chat input opens a list of
// shortcodes under (or over) it, filtered as the shortcode is typed, and Tab / Enter / a click puts the ":shortcode:"
// in. One instance per input; the input owns the field and says which way the list opens. The list itself (selection,
// scroll, wheel, press-to-row, Up / Down) is the kit's list_popup_rows.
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
		[[nodiscard]] int visible_rows() const;
		void show(std::size_t anchor, const std::string& query, std::vector<std::size_t>&& matches);
		bool insert_picked(editable_text& field);
		// the ':' that opened the shortcode run ending at the caret, or npos
		[[nodiscard]] static std::size_t find_anchor(const std::string& value, std::size_t caret);
		// whether the ':' at `anchor` closes a ":word:" run rather than opening a new one
		[[nodiscard]] static bool closes_shortcode_run(const std::string& value, std::size_t anchor);
		[[nodiscard]] static std::vector<std::size_t> match_shortcodes(const std::string& query);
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
		std::size_t m_anchor = 0;           // byte index of the ':' that opened it
		std::string m_query;                // typed since, lowercased shortcode characters
		std::vector<std::size_t> m_matches; // indices into emoji_store::entries(), in file order
		list_popup_rows m_list;              // selection, scroll (px), wheel and press-to-row; placed in render
		int m_rows_shown = max_visible_rows; // the metrics' row count, from the last render
		int m_row_height = 0;               // the row pitch the panel was last drawn at
		rect m_track{};
		std::unordered_map<std::size_t, row_label> m_labels; // by emoji_store index; cleared when the query moves
		const font* m_label_face = nullptr;                  // the faces the labels were laid in
		int m_label_line = 0;
	};

} // namespace hb::client
