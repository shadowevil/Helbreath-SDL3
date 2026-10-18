#pragma once

#include "events.h"
#include "renderer.h"
#include "rich_text.h"
#include "ui_colors.h" // the list popup fill default

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

// The UI kit's list popup (HB-0612, HB-0618): the panel a list hangs from a field in - the emoji picker and the command
// palette under a chat input, the settings dropdown under its box - with its selection wash and its always-visible
// scrollbar, plus list_popup_rows, which owns the list's selection, scroll, wheel, press-to-row and Up / Down. The
// caller says which way it opens: the top-left overlay's input drops DOWN, the chat dialog's drops UP so the list stays
// inside its window.
namespace hb::client
{

	class font;

	enum class list_popup_direction : std::uint8_t
	{
		down,
		up,
	};

	// A list popup's measures. The stock values are the chat overlay's at chat scale; a surface drawn at another density
	// passes scaled_list_popup_metrics, and the overlay floors the scrollbar parts to whole device pixels itself.
	struct list_popup_metrics
	{
		static constexpr int stock_pad_y = 3;          // above the first row and below the last
		static constexpr int stock_pad_left = 8;       // the rows' text inset
		static constexpr int stock_row_inset = 2;      // how far the selected row's wash sits inside the panel
		static constexpr int stock_bar_inset = 3;      // the scrollbar's clearance from the panel's edges
		static constexpr int stock_track_width = 4;    // the scrollbar track
		static constexpr int stock_scroll_clear = 1;   // clear px either side of the scrubber
		static constexpr int stock_scrubber_width = 2; // the track less a clear px either side
		static constexpr int stock_min_scrubber = 8;   // the scrubber never shrinks below this
		static constexpr int stock_visible_rows = 6;   // the emoji list's rows at a time; the command list's ceiling
		static constexpr int stock_row_height = 19;    // one emoji row (the caller derives it from the live chat pitch)
		static constexpr int stock_wheel_rows = 3;     // emoji rows one wheel notch moves
		static constexpr int stock_wheel_pixels = 24;  // command-list px one notch moves (its rows vary in height)
		static constexpr int stock_row_pad_y = 2;      // above and below a command row's text
		static constexpr int stock_description_indent = 10; // a command's description under its syntax
		static constexpr int stock_glyph_column = 16;  // the emoji glyph's fixed column, so labels start at one x
		static constexpr int stock_glyph_gap = 10;     // between that column and the label
		static constexpr int stock_divider_height = 5; // the divider property's span: a rule centred in it
		static constexpr int stock_divider_inset = 6;  // the rule's clearance from the panel's sides
		static constexpr int divider_thickness = 1;    // the divider's rule: one thin kit line at any pitch

		int pad_y = stock_pad_y;
		int pad_left = stock_pad_left;
		int row_inset = stock_row_inset;
		int bar_inset = stock_bar_inset;
		int track_width = stock_track_width;
		int scroll_clear = stock_scroll_clear;
		int scrubber_width = stock_scrubber_width;
		int min_scrubber = stock_min_scrubber;
		int visible_rows = stock_visible_rows;
		int row_height = stock_row_height;
		int wheel_rows = stock_wheel_rows;
		int wheel_pixels = stock_wheel_pixels;
		int row_pad_y = stock_row_pad_y;
		int description_indent = stock_description_indent;
		int glyph_column = stock_glyph_column;
		int glyph_gap = stock_glyph_gap;
		int divider_height = stock_divider_height;
		int divider_inset = stock_divider_inset;
	};

	// `base` with every length multiplied by `factor` (rounded, never below 1 px where it was positive)
	[[nodiscard]] list_popup_metrics scaled_list_popup_metrics(const list_popup_metrics& base, float factor);

	// Where a list popup hangs: the field's edge it meets, its column, the direction and the room past the edge.
	struct list_popup_anchor
	{
		int x = 0;
		int width = 0;
		int edge_y = 0; // the field's bottom edge (down) or top edge (up)
		list_popup_direction direction = list_popup_direction::down;
		std::optional<int> room; // the most px the panels may take past the edge; none = unbounded
	};

	// The content height a panel `offset` px past the edge may show: `wanted`, cut to the room left after the pads.
	[[nodiscard]] int list_popup_fit(const list_popup_anchor& anchor, const list_popup_metrics& metrics, int wanted,
	                                 int offset);
	// whether all of `content_height` fits `offset` px past the edge (a one-line strip or notice shows whole or not at all)
	[[nodiscard]] bool list_popup_fits(const list_popup_anchor& anchor, const list_popup_metrics& metrics,
	                                   int content_height, int offset);
	// The panel for `content_height` of rows, `offset` px past the edge (a strip already drawn there), in its direction.
	[[nodiscard]] rect list_popup_panel_rect(const list_popup_anchor& anchor, const list_popup_metrics& metrics,
	                                         int content_height, int offset);
	// Fills and outlines the panel: square where it meets the field, rounded on the far side.
	// `fill` defaults to the 90% list popup fill; the settings dropdown's list passes its opaque fill (HB-0215)
	void draw_list_popup_panel(renderer& target, const rect& panel, list_popup_direction direction,
	                           const color& fill = ui_colors::list_popup_fill);
	void draw_list_popup_selection(renderer& target, const list_popup_metrics& metrics, const rect& panel, int row_y,
	                               int row_height);
	// The divider property: a 1 px rule across the panel, centred in a `metrics.divider_height` span whose top is `y`
	// (the owner lists that span as an unpickable row, so the selection steps over it).
	void draw_list_popup_divider(renderer& target, const list_popup_metrics& metrics, const rect& panel, int y);
	// The no-match notice ("No commands match <query>", the emoji picker's equivalent): `label` then the typed `query`
	// in gold, laid out once per query. The query is typed text, never markup.
	[[nodiscard]] rich_text::block layout_list_popup_notice(std::string_view label, std::string_view query, font& body,
	                                                        const list_popup_metrics& metrics);
	// draws a laid notice in a one-line panel `offset` px past the edge, or nothing when that line has no room
	void draw_list_popup_notice(renderer& target, const rich_text::block& notice, font& body,
	                            const list_popup_anchor& anchor, const list_popup_metrics& metrics, int offset);
	// the scrollbar track at the panel's right, `height` tall from the first row
	[[nodiscard]] rect list_popup_track(const list_popup_metrics& metrics, const rect& panel, int height);
	// A faint track and a gold scrubber for `offset` into `total`, `visible` of it shown. Any unit: the emoji list
	// counts rows, the command list pixels.
	void draw_list_popup_scrollbar(renderer& target, const list_popup_metrics& metrics, const rect& track, int visible,
	                               int total, int offset);

	// A list popup's rows: the selection, the scroll (px from the content top), the wheel, press-to-row and Up / Down.
	// Rows share one height (set_uniform) or each have their own span (set_spans); an unpickable span (a header, a
	// status line) is stepped over and never picked. The owner draws the rows and places the content rect per render.
	class list_popup_rows
	{
	public:
		struct span
		{
			int top = 0;    // from the content top, in px
			int height = 0;
			bool pickable = true;
		};

		void set_uniform(int count, int row_height);
		void set_spans(std::vector<span> spans);
		void clear();

		[[nodiscard]] int count() const;
		[[nodiscard]] span span_of(int index) const;
		[[nodiscard]] bool pickable(int index) const;
		[[nodiscard]] int content_height() const;

		[[nodiscard]] int selected() const { return m_selected; }
		// clamps into the rows; never scrolls
		void select(int index);
		[[nodiscard]] int scroll() const { return m_scroll; }
		void scroll_to_top() { m_scroll = 0; }
		// the view's top at `pixels` from the content top, or moved by `pixels`; clamped into the rows either way
		void scroll_to(int pixels);
		void scroll_by(int pixels) { scroll_to(m_scroll + pixels); }
		// the height shown at once; clamps the scroll into the rows
		void set_view_height(int height);
		[[nodiscard]] int view_height() const { return m_view_height; }

		// Up / Down step the selection over unpickable rows and scroll it into view. true = the key was Up or Down.
		bool handle_key(key_code key);
		void step(int direction);
		void reveal(int index);
		// `notches` of `step_pixels` each, when (x, y) is over the placed panel; true = consumed
		bool wheel(int notches, int step_pixels, int pointer_x, int pointer_y);

		// The drawn panel (for wheel and containment) and the rows' content rect, its top at the first row (for hits).
		void place(const rect& panel, const rect& content);
		void unplace();
		[[nodiscard]] const rect& panel() const { return m_panel; }
		[[nodiscard]] const rect& content() const { return m_content; }
		[[nodiscard]] bool contains(int pointer_x, int pointer_y) const;
		// the pickable row under the pointer inside the content rect, or -1
		[[nodiscard]] int row_at(int pointer_x, int pointer_y) const;
		// a row's drawn top on screen
		[[nodiscard]] int row_y(int index) const { return m_content.y + span_of(index).top - m_scroll; }
		[[nodiscard]] bool row_in_view(int index) const;
		// the first row any part of which shows (count() when none), so a draw loop starts there, not at row 0
		[[nodiscard]] int first_row_in_view() const;

	private:
		[[nodiscard]] int max_scroll() const;

		std::vector<span> m_spans; // empty in uniform mode
		int m_uniform_count = 0;
		int m_uniform_height = 0;
		int m_selected = 0;
		int m_scroll = 0;
		int m_view_height = 0;
		rect m_panel{};
		rect m_content{};
	};

} // namespace hb::client
