#pragma once

#include "events.h"
#include "renderer.h"
#include "ui_colors.h" // the mastery bar palette
#include "ui_controls.h" // scroll_view, which each two_pane pane owns

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// The UI kit's layout pieces (HB-0459): section headings, a list of selectable rows, and a two-pane split.
// Dialogs build on these rather than re-deriving row math, washes or bordered columns of their own.
namespace hb::client
{

	class font;
	class sprite;

	// --- section headings: their own band, a pale heading over a dim 1px rule, rows indented under it ----------
	// Each surface passes its own metrics (the two Settings surfaces differ in size today).
	struct section_metrics
	{
		int heading_h = 0; // band the heading text + its rule occupy
		int gap_above = 0; // extra air before a heading that is not the first on the page
		int rule_gap = 0;  // gap between the heading text and its rule
		int indent = 0;    // how far a section's rows sit in from its heading
	};

	inline constexpr int section_rule_thickness = 1;

	// Whether the heading text carries the kit text shadow (the front-end page) or draws plain (in-game windows).
	enum class section_ink
	{
		plain,
		shadowed
	};

	// One heading at (x, y): its text in the heading ink, then the rule `width` wide under it.
	void draw_section_header(renderer& target, font& face, std::string_view text, int x, int y, int width,
	                         const section_metrics& metrics, section_ink ink);

	// A titled section box: a bordered pane (draw_pane_box) with `band` the header band on top holding `title` in
	// `face` (pass the bold font), so the title reads as owning the content inside. The owner draws the content.
	void draw_titled_section(renderer& target, font& face, std::string_view title, const rect& box, const rect& band,
	                         int title_inset);

	// A row stack with a heading band wherever the section changes; measure, position and draw all run this one
	// walk so they agree to the pixel.
	class section_band_walk
	{
	public:
		// `top_y` is where the first row's band begins; `row_h` is the fixed height every row occupies.
		section_band_walk(const section_metrics& bands, int top_y, int row_h)
			: m_bands(bands)
			, m_y(top_y)
			, m_row_h(row_h)
		{
		}

		// Where one row lands.
		struct placement
		{
			bool opens_section = false; // this row is the first of a new section: draw its heading
			int heading_y = 0;          // top of that heading's band (only meaningful when opens_section)
			int row_y = 0;              // top of the row itself
			int indent = 0;             // how far in the row sits (0 while outside any section)
		};

		// Advances past one row, given the id of the section it declares (empty = continue the group).
		placement next(std::string_view section);

		// The y just past the last row - the content height when the walk started from a surface's padding.
		[[nodiscard]] int end_y() const { return m_y; }

	private:
		section_metrics m_bands;
		int m_y = 0;
		int m_row_h = 0;
		std::string_view m_section; // the section the rows are currently under
		bool m_first_section = true;
	};

	// --- selectable rows --------------------------------------------------------------------------------------
	enum class row_state
	{
		normal,
		hovered,
		selected
	};

	// The wash under one row: nothing when normal, faint when hovered, lit when selected.
	void draw_row_wash(renderer& target, const rect& row, row_state state);

	// A vertical list of item rows, optionally broken by group-heading rows, laid into a scrolling viewport. It
	// owns the geometry, the hit-test, hover and a selected item; the owner draws each item's content and
	// forwards events. Items are numbered 0..item_count()-1 in order; headings are never hit and never selected.
	class row_list
	{
	public:
		// Every item is `item_height` tall; `item_gap` is air ABOVE each item that belongs to neither item.
		void set_item_height(int item_height, int item_gap = 0);
		// Heading rows take their band, gap and indent from these metrics.
		void set_header_metrics(const section_metrics& metrics) { m_header_metrics = metrics; }

		// Rebuild the rows. set_items keeps hover and selection, dropping either past the new item count.
		void clear();
		void add_item();
		// an item of its own height (a wrapped label's row); as for every item, item_gap is taken from the top of that
		// height, not added to it
		void add_item(int item_height);
		void add_header(std::string text);
		void set_items(int count); // clear(), then `count` plain items

		// The scrolled placement: `viewport` is the visible band (scroll_view::content_rect()), `top_y` the
		// scrolled content top. Items span `item_width` (the viewport width when <= 0).
		void layout(const rect& viewport, int top_y, int item_width = 0);

		[[nodiscard]] int item_count() const { return m_item_count; }
		[[nodiscard]] int content_height() const { return m_content_height; }
		[[nodiscard]] const rect& viewport() const { return m_viewport; }
		[[nodiscard]] rect item_rect(int item) const;
		// False once the item lies wholly outside the viewport (render and the agent report skip it).
		[[nodiscard]] bool item_visible(int item) const;
		// The item under a point inside the viewport, or -1.
		[[nodiscard]] int item_at(int x, int y) const;

		[[nodiscard]] int hovered() const { return m_hovered; }
		void clear_hover() { m_hovered = -1; }
		[[nodiscard]] int selected() const { return m_selected; }
		void set_selected(int item);
		[[nodiscard]] row_state state_of(int item) const;

		// mouse_move updates the hovered item; never consumes.
		void track_hover(const event& incoming);
		// The item a left press lands on, or -1 (the owner decides what a press does).
		[[nodiscard]] int pressed_item(const event& incoming) const;
		// Up / Down / Home / End move the selection; true when it changed. Optional - forward keys only when
		// the list has focus.
		bool handle_key(const event& incoming);

		// The washes and the heading rows of every visible row; item content is the owner's to draw on top.
		void draw_washes(renderer& target) const;
		// A 1px rule along the foot of every visible item (the Messages / Friends rows' separators).
		void draw_dividers(renderer& target) const;
		// `text_inset` moves each heading's text and rule in from the left, clearing room for a slot the owner draws.
		void draw_headers(renderer& target, font& face, section_ink ink, int text_inset = 0) const;

		// The heading rows, in order, and one heading's band (scrolled, like item_rect) for owner-drawn content.
		[[nodiscard]] int header_count() const;
		[[nodiscard]] rect header_rect(int header) const;

	private:
		struct entry
		{
			bool header = false;
			int offset = 0; // from the content top
			int height = 0;
			std::string text; // headings only
		};

		[[nodiscard]] const entry* item_entry(int item) const;
		[[nodiscard]] rect entry_rect(const entry& row) const;
		[[nodiscard]] bool rect_visible(const rect& area) const;

		std::vector<entry> m_entries;
		std::vector<std::size_t> m_items; // entry index of each item, in item order
		section_metrics m_header_metrics{};
		int m_item_height = 0;
		int m_item_gap = 0;
		int m_item_count = 0;
		int m_content_height = 0;
		rect m_viewport{};
		int m_top_y = 0;
		int m_item_width = 0;
		int m_hovered = -1;
		int m_selected = -1;
	};

	// --- the two-pane split -----------------------------------------------------------------------------------
	enum class pane_side : std::size_t
	{
		left = 0,
		right = 1
	};

	// HB-0618: the kit item well - a slot an item icon sits in (the character sheet, the mailbox's attachments).
	enum class item_slot_state : std::uint8_t
	{
		empty,
		filled,
		hot,    // a dragged item would land here, or the pointer is on a takeable item
		locked, // not open to an item (a mail slot the gold already takes)
	};
	// The well's fill and 1px rim for `state`; `accent` gives the rim the slot-that-stands-out shade. The owner draws
	// the icon and any count inside.
	void draw_item_slot(renderer& target, const rect& box, item_slot_state state, bool accent = false);

	// HB-0560: a bordered pane - a flat `fill` and a 1px `border` (two_pane's boxes, the character sheet's boxes, the
	// shop's cards, the NPC portrait's frame). The owner draws what sits inside.
	void draw_pane_box(renderer& target, const rect& area, const color& fill = ui_colors::pane_fill,
	                   const color& border = ui_colors::pane_border);

	// HB-0560: the 1px rule along the top of a window's footer band, `footer` wide
	void draw_footer_rule(renderer& target, const rect& footer);
	inline constexpr int footer_rule_thickness = 1;

	// the chat dialog's panes (Messages, Social): the gutter between their two boxes
	inline constexpr int compact_pane_gutter = 6;

	struct two_pane_style
	{
		int split_percent = 50; // the left pane's share of the width left after the gutter
		int left_width = 0;     // a fixed left pane width in px instead (0 = split_percent); the right takes the rest
		int gutter = 8;         // between the panes
		int viewport_inset = 2; // a scrolling pane's viewport, in from its border
	};

	// Two side-by-side bordered boxes, each optionally owning a scroll_view, laid into one rect.
	class two_pane
	{
	public:
		static constexpr std::size_t pane_count = 2;
		// what split_percent is a percentage OF; public, so an owner sizing a split measures in the same unit
		static constexpr int percent_whole = 100;

		void set_style(const two_pane_style& style) { m_style = style; }
		// HB-0618: a left column that takes `percent` of `width`, held between a floor and a ceiling (a list column)
		[[nodiscard]] static int column_width(int width, int percent, int min_width, int max_width)
		{
			return std::clamp(width * percent / percent_whole, min_width, max_width);
		}
		void set_scrollable(pane_side side, bool scrollable);
		void layout(const rect& area);

		// A fixed band across the bottom of a pane's box, inside its inset, that never scrolls (an Apply bar): the
		// pane's viewport ends above it. 0 = none; takes effect at the next layout().
		void set_footer_height(pane_side side, int height);
		[[nodiscard]] rect footer_rect(pane_side side) const;

		[[nodiscard]] const rect& box(pane_side side) const { return m_panes[index(side)].box; }
		[[nodiscard]] scroll_view& scroll(pane_side side) { return m_panes[index(side)].scroll; }
		// Where a pane's content lays out: the scroll's content rect when scrollable, else the box minus its inset.
		[[nodiscard]] rect content_rect(pane_side side) const;
		void set_content_height(pane_side side, int height);

		void draw_box(renderer& target, pane_side side) const; // the kit pane fill + 1px border
		// A 1px rule down the middle of the gutter, for a split with no boxes (a list column beside a detail pane).
		void draw_divider(renderer& target) const;
		void begin(renderer& target, pane_side side) const;     // clip a scrollable pane (no-op otherwise)
		void end(renderer& target, pane_side side, sprite& scrollbar_sheet) const;

		bool handle_event(const event& incoming); // either pane's scroll; true when consumed
		void update(double step_seconds);
		// both panes' scrolls let go of a thumb drag without a release (a modal opened over the owner)
		void cancel_press()
		{
			for (pane& each : m_panes)
			{
				each.scroll.cancel_press();
			}
		}

	private:
		struct pane
		{
			rect box{};
			bool scrollable = false;
			int footer_height = 0;
			scroll_view scroll;
		};

		[[nodiscard]] static std::size_t index(pane_side side) { return static_cast<std::size_t>(side); }

		two_pane_style m_style{};
		std::array<pane, pane_count> m_panes{};
	};

	// --- the progress bar -------------------------------------------------------------------------------------
	// A rounded bar (radius half its height) drawn from primitives: a dark track with a 1px rim, a fill shaded top to
	// bottom under a faint highlight, an optional right-aligned "NN%" readout and, on the thick size, an optional
	// pale sub-progress line along the bottom inside the track. Heights are LOGICAL px: the 3 / 6 / 11 px mockup
	// converted at the 1440p / UI 150% target (about 0.45 logical per mockup px), floored at 2 so a thin bar
	// still shows its fill.
	inline constexpr int thin_bar_height = 2;
	inline constexpr int normal_bar_height = 3;
	inline constexpr int thick_bar_height = 5;
	inline constexpr int bar_rim_thickness = 1;
	inline constexpr int labelled_bar_pad = 2; // air above and below the text of a labelled bar, inside the rim
	inline constexpr int sub_progress_thickness = 1; // the mockup's 2px line, in logical px
	inline constexpr int readout_gap = 6;            // between the track's end and the readout
	inline constexpr int progress_percent_whole = 100;
	inline constexpr std::string_view widest_readout = "100%"; // the readout column's measure

	enum class progress_bar_size
	{
		thin,
		normal,
		thick,
		labelled // as tall as its centred label plus labelled_bar_pad each side (measure_labelled_progress_bar)
	};

	struct progress_bar_palette
	{
		color track;
		color rim;
		color fill_top;
		color fill_bottom;
		color highlight;
		color sub_progress;
		color readout;
	};

	inline constexpr progress_bar_palette mastery_bar_palette{
		ui_colors::mastery_bar_track,     ui_colors::mastery_bar_rim,       ui_colors::mastery_bar_fill_top,
		ui_colors::mastery_bar_fill_bottom, ui_colors::mastery_bar_highlight, ui_colors::mastery_bar_sub_progress,
		ui_colors::mastery_bar_readout};

	[[nodiscard]] int progress_bar_height(progress_bar_size size);

	// Where a bar lands in a row, measured once (the readout's widest text sets its column).
	struct progress_bar_layout
	{
		progress_bar_size size = progress_bar_size::normal;
		rect track{};
		bool readout = false;
		int readout_right = 0; // the readout's right edge
		int readout_y = 0;
	};

	// Lays a bar of `size` across `row`, vertically centred; with a `readout_font` the readout column takes the
	// right end and the track the rest.
	[[nodiscard]] progress_bar_layout measure_progress_bar(const rect& row, progress_bar_size size,
	                                                       font* readout_font = nullptr);

	// A bar sized to `label_font`'s line, for a label drawn inside it (draw_progress_bar's `centre_label`).
	[[nodiscard]] progress_bar_layout measure_labelled_progress_bar(const rect& row, font& label_font);
	// that bar's height alone, for a row or footer sized before its width is known
	[[nodiscard]] int labelled_progress_bar_height(font& label_font);

	// `fraction` and `sub_fraction` are 0..1; a negative sub_fraction draws no sub line (thick bars only). A
	// non-empty `centre_label` is drawn shadowed in the middle of the track, over fill and empty part alike, in
	// `readout_font` and the palette's readout colour.
	void draw_progress_bar(renderer& target, const progress_bar_layout& bar, double fraction,
	                       const progress_bar_palette& palette, font* readout_font = nullptr,
	                       double sub_fraction = -1.0, std::string_view centre_label = {});

} // namespace hb::client
