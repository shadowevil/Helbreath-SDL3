#pragma once

#include "content_box.h" // kit_button: a row's button control (the Hotkeys page)
#include "rich_text.h"   // the sentence choice row's laid-out explanation
#include "settings_catalog.h"
#include "ui_controls.h"
#include "ui_layout.h"    // the section heading bands both surfaces lay out
#include "ui_text_memo.h" // face_stamp: the row painter's label widths, measured once per bake

#include <array>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::client
{

	class renderer;
	class sound_manager;
	class sprite;
	struct screen_context;

	// One catalog row paired with the control that draws it. The catalog declares what exists, in what
	// order and under which heading; this is the widget standing in for it on a surface.
	struct bound_setting
	{
		const settings_catalog::entry* def = nullptr;
		toggle* tog = nullptr;
		dropdown* drop = nullptr;
		slider* sld = nullptr;
		segmented_control* seg = nullptr;
		kit_button* btn = nullptr; // an action row's button
		// what a row the machine cannot honour SHOWS instead of its saved value (nullptr or empty: the saved value);
		// the saved value is untouched, since a disabled control never writes
		const settings_catalog::setting_value* pinned = nullptr;

		[[nodiscard]] bool has_control() const
		{
			return tog != nullptr || drop != nullptr || sld != nullptr || seg != nullptr || btn != nullptr;
		}
	};

	// Feeds an event to whichever control a catalog row carries. Returns consumed; sets `changed` when the value
	// moved or an action row's button fired (`audio` plays the button's click).
	[[nodiscard]] bool handle_bound_event(const bound_setting& row, const event& incoming, sound_manager& audio,
	                                      bool& changed);

	// The CONTROLS for every catalog setting, one per row seeded through its read() and handed back by id; a
	// surface keeps only its layout and its per-channel Sound rows (decisions/ui-window-system.md).
	class settings_control_bank
	{
	public:
		// Creates a control for every catalog row that has one (the System read-outs get none) and seeds it
		// from `values` - options first, then the value the row's read() resolves.
		void build(const settings_catalog::settings_bundle& values);

		// One category's rows in catalog order with their controls (info rows have none), gathered once by build();
		// a row whose control kind produced no widget is logged once there and skipped. Empty before build().
		[[nodiscard]] const std::vector<bound_setting>& rows_of(settings_catalog::category which) const;

		// The row for one id, for the few places a surface must address a specific setting (the display
		// rows it stages behind an Apply button). `def` is null when this build has no such row.
		[[nodiscard]] bound_setting find(settings_catalog::setting_id which) const;

	private:
		// How many options a long dropdown shows before it scrolls; 0 leaves the control's own default.
		[[nodiscard]] static int visible_rows_for(settings_catalog::setting_id which);
		// A slider's range: control shape, not catalog data (the constants live with the setting they bound).
		static void apply_slider_range(settings_catalog::setting_id which, slider& control);
		// a time-of-day row: the sky look over the clock t, whole minutes, read out as HH:MM
		static void apply_sky_time(slider& control);
		// the chat font row: -4..+4 whole px, each step's read-out naming the face it gives (HB-0610)
		static void apply_chat_font_range(slider& control);

	public:
		// lets every bound toggle go of an armed press and every slider of its drag (a modal took the pointer)
		void cancel_press()
		{
			for (slot& bound : m_slots)
			{
				if (bound.tog)
				{
					bound.tog->cancel_press();
				}
				if (bound.sld)
				{
					bound.sld->cancel_press();
				}
				if (bound.btn)
				{
					bound.btn->cancel_press();
				}
			}
		}

		// a slider or action row's control stands disabled on a surface where the row cannot apply (the front-end page
		// has no world for the sky rows)
		void disable(settings_catalog::setting_id which);
		// the rows this machine's renderer cannot honour stand disabled (the grass rows without the depth stamp, the
		// player models without the model path; asking may build that path once)
		void disable_unsupported(renderer& target);

	private:
		struct slot
		{
			const settings_catalog::entry* def = nullptr;
			std::unique_ptr<toggle> tog;
			std::unique_ptr<dropdown> drop;
			std::unique_ptr<slider> sld;
			std::unique_ptr<segmented_control> seg;
			std::unique_ptr<kit_button> btn;
			// bound_setting::pinned points into it: on the heap, so the pointer outlives a move of the bank
			std::unique_ptr<settings_catalog::setting_value> pinned = std::make_unique<settings_catalog::setting_value>();
		};

		// gathers one category's rows from the built slots (build() runs it once per category)
		[[nodiscard]] std::vector<bound_setting> gather_rows(settings_catalog::category which) const;

		std::array<slot, static_cast<std::size_t>(settings_catalog::setting_id::count)> m_slots;
		// each category's rows, gathered once after build() so no surface allocates them per frame
		std::array<std::vector<bound_setting>, static_cast<std::size_t>(settings_catalog::category::count)> m_rows;
	};

	inline constexpr int segmented_label_gap = 10; // a segmented row's label (and hint badge) to its control
	inline constexpr ui_widgets::button_width action_button_width = ui_widgets::button_width::l; // an action row's button
	inline constexpr int sky_slider_min_track_w = 160; // a sky row's track: room for the arc to read as an arc

	// Where a segmented row's control sits: right-aligned to `right` at its natural width (at least `min_width`),
	// never reaching back past `label_end` plus a gap - narrower than that, its segments share what room there is.
	// Measures the control's labels in `label_font` on first use (the static layout is measured once).
	[[nodiscard]] rect place_segmented(segmented_control& control, font& label_font, int label_end, int right,
	                                   int min_width, int y, int height);
	// The same seat for any control of `natural_width`.
	[[nodiscard]] rect place_beside_label(int natural_width, int label_end, int right, int min_width, int y,
	                                      int height);

	// The control's current value in the catalog's shape (what a change writes back).
	[[nodiscard]] settings_catalog::setting_value control_value(const bound_setting& row);
	// config -> control, through the row's read(); a read with no value leaves the control alone.
	void load_control(const bound_setting& row, const settings_catalog::settings_bundle& values);
	// control -> config, through the row's write(); its side effects are on_change flags for run_applies.
	void store_control(const bound_setting& row, settings_catalog::settings_bundle& values);

	// A row's declared side effects in ONE order: make it real (window, fonts, renderer, mixer), then save;
	// callbacks the context does not carry are skipped (decisions/ui-window-system.md).
	void run_applies(screen_context& ctx, settings_catalog::apply_flags flags);

	// The section heading bands (section_metrics, section_band_walk, draw_section_header) are UI-kit pieces now:
	// ui_layout.h (HB-0459).

	// How long the cursor must rest on a label before its hint appears. Shared because a hint that appeared
	// after a different pause on each surface would read as a bug rather than as a delay.
	inline constexpr double hint_dwell_seconds = 0.45;

	// The dwell clock behind a row's hover hint: it shows only once the cursor has RESTED on one label, so
	// hints do not strobe as the mouse crosses a page.
	class hover_dwell
	{
	public:
		// The hint the cursor is over THIS pass (empty = none), resolved by each surface in its own space.
		void set_candidate(std::string_view hint) { m_candidate = hint; }
		[[nodiscard]] std::string_view candidate() const { return m_candidate; }

		// Times how long the candidate has been the SAME one; moving to another label restarts the clock.
		void update(double step_seconds);

		// True once the cursor has rested on one label long enough for its hint to be shown.
		[[nodiscard]] bool ready() const { return !m_candidate.empty() && m_seconds >= hint_dwell_seconds; }

	private:
		std::string_view m_candidate;
		std::string_view m_timed; // the candidate m_seconds is currently counting for
		double m_seconds = 0.0;
	};

	// One settings row as the shared painter sees it: resolved label text, the heading and hint ids, and at most
	// one control (a System read-out has none). Built per row by each surface from its own row type.
	struct settings_row_view
	{
		std::string_view label;   // resolved TEXT
		std::string_view section; // lang.json id of the heading this row opens, or empty
		std::string_view hint;    // lang.json id of the hover hint, or empty
		toggle* tog = nullptr;
		dropdown* drop = nullptr;
		slider* sld = nullptr;
		segmented_control* seg = nullptr;
		toggle* mute = nullptr; // a sound row's on/off tick, in the rightmost column
		bool info = false;      // a System read-out: the label plus a value right-aligned
		// a kit button right-aligned as the row's control (the Hotkeys page's binding, HB-0633), its live label and
		// the buttons sheet it is cut from
		kit_button* button = nullptr;
		std::string_view button_label;
		sprite* button_sheet = nullptr;
	};

	// A surface's row metrics and ink, fixed for its life.
	struct settings_row_style
	{
		section_metrics sections{};
		int row_h = 0;
		int control_h = 0;
		int row_pad = 0;                         // above the first row and below the last
		section_ink heading_ink = section_ink::plain;
		bool shadowed_labels = false;            // the front-end page shadows its labels over the busy backdrop
	};

	// The in-game Settings window's rows: compact, so a page carries no slack (HB-0610). HB-0823: one style for every
	// window that draws settings rows (the Debug grass look menu), never a copy of the numbers.
	inline constexpr settings_row_style window_row_style{
		.sections = section_metrics{.heading_h = 20, .gap_above = 10, .rule_gap = 3, .indent = 10},
		.row_h = 24,
		.control_h = 20,
		.row_pad = 4, // top padding before a page's first row
		.heading_ink = section_ink::plain,
		.shadowed_labels = false};

	// The faces a row draws in; per frame, since a window's checkbox face follows its scale.
	struct settings_row_fonts
	{
		font& label;   // labels, headings, control text
		font& icon;    // the hint marker
		font& segment; // a segmented control's buttons (the kit button label face)
		font& box;     // checkbox_font() at the density the row draws at
	};

	// The ONE row painter both Settings surfaces share (HB-0619): the heading walk, each row's label, hint marker and
	// control, the controls' layout and the scroll height. Label widths are measured once per face bake.
	class settings_row_painter
	{
	public:
		explicit settings_row_painter(const settings_row_style& style)
			: m_style(style)
		{
		}

		[[nodiscard]] const settings_row_style& style() const { return m_style; }

		// The walk every pass runs from the same origin (`top_y` = the rows' top, before the padding), so headings,
		// controls and the height all agree.
		[[nodiscard]] section_band_walk walk(int top_y) const
		{
			return section_band_walk{m_style.sections, top_y + m_style.row_pad, m_style.row_h};
		}
		// The content height once `walk` (started at 0) has passed every row: trailing padding included.
		[[nodiscard]] int height(const section_band_walk& walk) const { return walk.end_y() + m_style.row_pad; }

		// Forgets the cached label widths when the row set changes (`identity` + `count`); a no-op otherwise.
		void bind_rows(const void* identity, std::size_t count);
		// Forgets them unconditionally, sized for a new row set of `count` rows.
		void reset_labels(std::size_t count);

		// Seats row `index`'s control(s): drop/slider/segment right-aligned at `control_w` (less the tick's column for a
		// sound row), a toggle across the row with its box in that column.
		void layout_row(std::size_t index, const settings_row_view& row, const settings_row_fonts& fonts,
		                const rect& area, const section_band_walk::placement& at, int control_w);

		// The label plus its marker, the hover hint's area; empty when the row has no hint.
		[[nodiscard]] rect hint_area(std::size_t index, const settings_row_view& row, const settings_row_fonts& fonts,
		                             const rect& area, const section_band_walk::placement& at);

		// Draws the heading the row opens, then its label, control and hint marker; `info_value` is a read-out's value,
		// right-aligned to the controls' margin. A row with no control and no `info` draws only its heading.
		void draw_row(renderer& target, sprite& scrollbar_sheet, std::size_t index, const settings_row_view& row,
		              const settings_row_fonts& fonts, const rect& area, const section_band_walk::placement& at,
		              std::string_view info_value = {});

		// Whether the row at `at` (its heading included) overlaps `view` vertically: a row even partly inside draws, one
		// wholly outside is skipped (HB-0685). Layout and hover never consult this.
		[[nodiscard]] bool row_visible(const section_band_walk::placement& at, const rect& view) const;

		// Row `index`'s label width in `face`, cached against the face's bake.
		[[nodiscard]] int label_width(std::size_t index, std::string_view label, font& face);

	private:
		void draw_label(renderer& target, font& face, std::string_view text, int x, int y) const;

		struct label_slot
		{
			face_stamp stamp;
			std::string text; // the text measured (a language switch re-measures)
			int width = 0;
		};

		// row_visible's slack past the view: the clip rounds outward to whole pixels and a label shadow sits 1 px low,
		// so a row this close to the edge may still put pixels inside it
		static constexpr int cull_margin = 2;

		settings_row_style m_style;
		std::vector<label_slot> m_labels;
		const void* m_rows_identity = nullptr;
	};

	// HB-0772: a sentence choice row (lifted from the Social pane's privacy rows) - NOT a settings row. One sentence
	// whose choice sits inline ("Show my level to [People I've added]", an optional trailing text after the choice), and
	// under it an always-visible explanation of what the CURRENT choice means, swapped when the choice changes. When the
	// sentence does not fit one line the choice (and its trailing text) drop to the line below the lead.
	struct sentence_choice_metrics
	{
		int choice_gap = 6;     // between the lead and the choice, and the choice and its trailing text
		int choice_height = 18; // the choice's closed box
		int line_gap = 3;       // between the choice and the explanation (and the lead and a dropped choice)
	};

	class sentence_choice_row
	{
	public:
		// resolved text: the lead, one option label per choice, one explanation per choice (markup allowed), and an
		// optional trailing text after the choice
		void set_text(std::string lead, std::vector<std::string> options, std::vector<std::string> explanations,
		              std::string trail = {});

		[[nodiscard]] dropdown& choice() { return m_choice; }
		[[nodiscard]] const dropdown& choice() const { return m_choice; }
		[[nodiscard]] const std::string& lead() const { return m_lead; }

		// the choice moved off the one the explanation was laid out for: the owner re-lays out
		[[nodiscard]] bool choice_moved() const { return m_choice_seen != m_choice.selected(); }
		// lays the row out at content offset `y` across `width`; returns the y below the explanation. Unscrolled: the
		// owner re-runs it when the width or the choice moved (choice_moved), never per frame
		[[nodiscard]] int layout(int y, int width, font& lead_face, const rich_text::faces& explain_faces,
		                         const sentence_choice_metrics& metrics);
		// seats the choice's box at the scrolled position (`left` = the text column, `top` = the scrolled content top)
		void place(int left, int top, int width, font& lead_face, const sentence_choice_metrics& metrics);
		// the lead and trailing text (panel ink, shadowed), the closed choice, the explanation (the explain ink); the
		// owner draws the choice's open list last (choice().render_popup), over everything. layout, place and draw take
		// the SAME metrics.
		void draw(renderer& target, font& lead_face, const rich_text::faces& explain_faces, int left, int top, int width,
		          const sentence_choice_metrics& metrics) const;

	private:
		static constexpr int unseen = -1;
		static constexpr double full_opacity = 1.0;

		std::string m_lead;
		std::string m_trail;
		std::vector<std::string> m_explanations;
		dropdown m_choice;
		rich_text::block m_explain;
		int m_choice_seen = unseen; // the choice the explanation was laid out for
		int m_lead_width = 0;
		int m_trail_width = 0;
		// unscrolled content offsets from the owner's content top, from layout
		int m_lead_y = 0;
		int m_choice_y = 0;
		int m_explain_y = 0;
		bool m_choice_below = false; // the lead and the choice did not fit one line
	};

	// --- the display lists the two runtime-option rows are built from (run BEFORE build()) -------------
	// VALUES only: the option text and initial pick come from the catalog row's own binding.

	// What the adapter enumerates, plus the CURRENT output when it is missing from that list - so a size the
	// adapter did not report stays selectable. Sorted, like the adapter's own list.
	[[nodiscard]] std::vector<std::pair<int, int>> detect_resolutions(const renderer& target,
	                                                                  const graphics_settings& current);
	// "Unlimited" (the stored 0) followed by the rates the display reports. The GAME's render rate is not
	// bounded by the monitor, so nothing here is filtered against it.
	[[nodiscard]] std::vector<int> detect_refresh_rates(const renderer& target);

	// The System page's clock read-out, "YYYY-MM-DD  HH:MM:SS" LOCAL, shared by both surfaces; a numeric
	// format, not prose, so not a lang.json string.
	[[nodiscard]] std::string local_time_string();

} // namespace hb::client
