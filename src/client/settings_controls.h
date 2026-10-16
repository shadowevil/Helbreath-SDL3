#pragma once

#include "settings_catalog.h"
#include "ui_controls.h"
#include "ui_layout.h" // the section heading bands both surfaces lay out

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
			}
		}

	private:
		struct slot
		{
			const settings_catalog::entry* def = nullptr;
			std::unique_ptr<toggle> tog;
			std::unique_ptr<dropdown> drop;
			std::unique_ptr<slider> sld;
			std::unique_ptr<segmented_control> seg;
		};

		// gathers one category's rows from the built slots (build() runs it once per category)
		[[nodiscard]] std::vector<bound_setting> gather_rows(settings_catalog::category which) const;

		std::array<slot, static_cast<std::size_t>(settings_catalog::setting_id::count)> m_slots;
		// each category's rows, gathered once after build() so no surface allocates them per frame
		std::array<std::vector<bound_setting>, static_cast<std::size_t>(settings_catalog::category::count)> m_rows;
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
