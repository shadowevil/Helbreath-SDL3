#pragma once

#include "settings_catalog.h"
#include "ui_colors.h" // the section-heading ink both surfaces draw with
#include "ui_controls.h"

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

		[[nodiscard]] bool has_control() const
		{
			return tog != nullptr || drop != nullptr || sld != nullptr || seg != nullptr;
		}
	};

	// The CONTROLS for every catalog setting, one per row seeded through its read() and handed back by id; a
	// surface keeps only its layout and its per-channel Sound rows (decisions/ui-window-system.md).
	class settings_control_bank
	{
	public:
		// Creates a control for every catalog row that has one (the System read-outs get none) and seeds it
		// from `values` - options first, then the value the row's read() resolves.
		void build(const settings_catalog::settings_bundle& values);

		// One category's rows in catalog order with their controls (info rows have none); a row whose control
		// kind produced no widget is logged once and skipped.
		[[nodiscard]] std::vector<bound_setting> rows_of(settings_catalog::category which) const;

		// The row for one id, for the few places a surface must address a specific setting (the display
		// rows it stages behind an Apply button). `def` is null when this build has no such row.
		[[nodiscard]] bound_setting find(settings_catalog::setting_id which) const;

	private:
		// How many options a long dropdown shows before it scrolls; 0 leaves the control's own default.
		[[nodiscard]] static int visible_rows_for(settings_catalog::setting_id which);
		// A slider's range: control shape, not catalog data (the constants live with the setting they bound).
		static void apply_slider_range(settings_catalog::setting_id which, slider& control);

		struct slot
		{
			const settings_catalog::entry* def = nullptr;
			std::unique_ptr<toggle> tog;
			std::unique_ptr<dropdown> drop;
			std::unique_ptr<slider> sld;
			std::unique_ptr<segmented_control> seg;
		};

		std::array<slot, static_cast<std::size_t>(settings_catalog::setting_id::count)> m_slots;
	};

	inline constexpr int segmented_label_gap = 10; // a segmented row's label (and hint badge) to its control

	// Where a segmented row's control sits: right-aligned to `right` at its natural width (at least `min_width`),
	// never reaching back past `label_end` plus a gap - narrower than that, its segments share what room there is.
	// Measures the control's labels in `label_font` on first use (the static layout is measured once).
	[[nodiscard]] rect place_segmented(segmented_control& control, font& label_font, int label_end, int right,
	                                   int min_width, int y, int height);

	// The control's current value in the catalog's shape (what a change writes back).
	[[nodiscard]] settings_catalog::setting_value control_value(const bound_setting& row);
	// config -> control, through the row's read(); a read with no value leaves the control alone.
	void load_control(const bound_setting& row, const settings_catalog::settings_bundle& values);
	// control -> config, through the row's write(); its side effects are on_change flags for run_applies.
	void store_control(const bound_setting& row, settings_catalog::settings_bundle& values);

	// A row's declared side effects in ONE order: make it real (window, fonts, renderer, mixer), then save;
	// callbacks the context does not carry are skipped (decisions/ui-window-system.md).
	void run_applies(screen_context& ctx, settings_catalog::apply_flags flags);

	// --- the section heading bands (its own band, a rule, indented rows) -------------------------------
	// Each surface passes its own metrics: the two sizes differ today and unifying them is a separate decision.
	struct section_metrics
	{
		int heading_h = 0; // band the heading text + its rule occupy
		int gap_above = 0; // extra air before a heading that is not the first on the page
		int rule_gap = 0;  // gap between the heading text and its rule
		int indent = 0;    // how far a section's rows sit in from its heading
	};

	// The part both surfaces agree on: a heading in PALE parchment ink over gold rows, two hues so it reads.
	inline constexpr color section_heading_color = ui_colors::panel_body;
	inline constexpr color section_rule_color{86, 74, 58, 200}; // a dim warm rule, the heading's underline
	inline constexpr int section_rule_thickness = 1;

	// The row stack both Settings surfaces lay out, a heading band wherever the section changes; measure,
	// position and draw all run this one walk so they agree to the pixel.
	class section_band_walk
	{
	public:
		// `top_y` is where the first row's band begins (a surface adds its own top padding before that);
		// `row_h` is the fixed height every row of this surface occupies.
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

		// Advances past one row, given the lang id of the section it declares (empty = continue the group).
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
