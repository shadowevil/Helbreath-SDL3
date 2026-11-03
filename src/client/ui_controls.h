#pragma once

#include "ui_slots.h" // the baked 9-patch frame sets
#include "events.h"
#include "renderer.h"
#include "ui_colors.h" // the toggle label default
#include "ui_list_popup.h" // the dropdown's list
#include "ui_press_state.h" // the toggle's hover + armed press
#include "ui_stepper.h"     // kit_stepper - the tab strip's overflow arrows
#include "ui_text_memo.h"   // face_stamp - the tab widths, measured once per bake

#include "shared/util/claude_testing.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::client
{

	class font;
	class sprite;

	// Reusable dialog controls built from the baked UI-kit slices. Each holds its own small state; the
	// owning dialog positions it each frame and feeds it events.

	// gap between a checkbox and the label beside it; every checkbox row shares it so label columns line up
	inline constexpr int checkbox_label_gap = 8;

	// the baked 9-patch frame sets (tl,t,tr,l,c,r,bl,b,br) for draw_nine_slice; the scrollbar and the slider share them
	inline constexpr std::array<std::size_t, 9> rail_frames = ui_widgets::scrollbar_nine(ui_widgets::scrollbar_part::rail);
	inline constexpr std::array<std::size_t, 9> thumb_normal_frames =
		ui_widgets::scrollbar_nine(ui_widgets::scrollbar_part::thumb);
	inline constexpr std::array<std::size_t, 9> thumb_active_frames =
		ui_widgets::scrollbar_nine(ui_widgets::scrollbar_part::thumb_active);

	// A flat dark form field in `fill` with a 1px border, brighter while `hot` (the dropdown's box and list, the
	// segmented control's frame).
	void draw_field_box(renderer& target, const rect& box, bool hot, const color& fill);

	// HB-0618: every scrollbar's thumb. `visible` of `total` is shown, scrolled `offset` from the top (any one unit:
	// rows or px). Its length is the visible share of `track`, floored at `min_length` and never past the track; it
	// spans the track's width, and a surface picks only its colours (and any inset across the track).
	[[nodiscard]] rect scroll_thumb_rect(const rect& track, int visible, int total, double offset, int min_length);

	// HB-0560: the thin flat scrubber (chat overlay, list popups): a bar `width` wide, `clear` px in from the track's
	// left, never shorter than `min_length`
	inline constexpr int scrubber_clear = 1;      // a clear px either side, so the bar never touches what it scrolls
	inline constexpr int scrubber_width = 2;      // a 4-wide track less its two clear px
	inline constexpr int scrubber_min_length = 8; // still grabbable and visible over a very long list
	struct scrubber_geometry
	{
		int clear = scrubber_clear;
		int width = scrubber_width;
		int min_length = scrubber_min_length;
	};

	// One flat scrubber for `offset` into `total`, `visible` of it shown, in `ink`; the track itself is not painted.
	void draw_scrubber(renderer& target, const rect& track, const scrubber_geometry& geometry, int visible, int total,
	                   double offset, const color& ink);

	// The edge a fade runs toward: `ink` at full strength on the opposite edge, clear at this one.
	enum class fade_toward
	{
		left,
		right,
		up,
		down
	};

	// Where in its band a fade step samples its strength: the leading edge (1 - step/steps, the chat scrim) or the
	// band's centre (1 - (step + 0.5)/steps, the scroll view's edge scrims).
	enum class fade_sample
	{
		band_start,
		band_centre
	};

	// HB-0560: a linear fade over `area` in `steps` flat bands (fill_rect has no gradient). Each band's alpha is
	// `peak_alpha` times its strength times `strength`, rounded once. The chat overlay's scrim and the scroll view's
	// edge scrims.
	void fill_fade(renderer& target, const rect& area, const color& ink, std::uint8_t peak_alpha, double strength,
	               fade_toward toward, int steps, fade_sample sample);

	// A vertically scrolling viewport with the baked 9-patch scrollbar in a right-hand gutter. The owner
	// draws content between begin()/end(), shifted up by scroll_offset(), and forwards events.
	class scroll_view
	{
	public:
		static constexpr int scrollbar_width = 8; // rail / thumb width, hugging the viewport's right edge
		static constexpr int scrollbar_content_gap = 2; // between the content and the rail
		// HB-0772: what an overflowing viewport gives up on its right; content that must line up with a scrolled
		// list's cards while the list does not scroll insets by this
		static constexpr int rail_reserve = scrollbar_width + scrollbar_content_gap;

		void set_viewport(const rect& viewport);
		[[nodiscard]] const rect& viewport() const { return m_viewport; }

		void set_content_height(int height);
		[[nodiscard]] int content_height() const { return m_content_height; }
		// the EASED (displayed) scroll offset, rounded - render + hit-testing both use this so they agree
		[[nodiscard]] int scroll_offset() const;
		[[nodiscard]] bool overflowing() const { return m_content_height > m_viewport.height; }
		// Jumps the target to the bottom (a log following its newest line); at_end says whether it is already there.
		void scroll_to_end() { set_target(max_scroll()); }
		// where the content wants to be (px from the top), and a move of the view by `delta` px at once - target and
		// displayed offset - for a reader whose content above them changed
		[[nodiscard]] int scroll_target() const { return m_scroll_target; }
		void shift_scroll(int delta);
		// target and displayed offset both to the top at once, no ease and no drag left over (a page switched in)
		void snap_to_top();
		[[nodiscard]] bool at_end() const { return m_scroll_target >= max_scroll(); }

		// The area content should lay out into: the viewport minus the scrollbar's width (when overflowing).
		[[nodiscard]] rect content_rect() const;

		// Clips drawing to the viewport. Draw content at content_rect().y - scroll_offset().
		void begin(renderer& target) const;
		// Pops the clip; when the content overflows, scrims the edges that have more to show, then draws the
		// scrollbar (drawn from the scrollbar sheet) hugging the viewport's right edge.
		void end(renderer& target, sprite& scrollbar_sheet) const;

		// Wheel (cursor over the viewport), thumb drag, rail paging. Returns true when consumed. Wheel/paging
		// move the target and the displayed offset eases toward it; a thumb drag tracks instantly.
		bool handle_event(const event& incoming);
		// Eases the displayed offset toward the target (smooth wheel/page scrolling).
		void update(double step_seconds);
		// lets go of a thumb drag without a release (a modal opened over the owner)
		void cancel_press() { m_dragging = false; }

	private:
		[[nodiscard]] int max_scroll() const;
		[[nodiscard]] rect rail_rect() const;
		[[nodiscard]] rect thumb_rect() const;
		void set_target(int target); // clamp into [0, max_scroll] and assign
		bool handle_wheel(const event& incoming);
		bool handle_press(const event& incoming);
		bool handle_move(const event& incoming);
		bool end_drag(); // true when a thumb drag was in progress
		// Black-to-clear scrims over the content's top / bottom edge while more lies beyond that edge.
		void draw_edge_scrims(renderer& target) const;

		// The edge scrim: a gentle cue, so short and well short of opaque; it also eases in over this many px of
		// scroll, so it grows and shrinks with the scroll position.
		static constexpr int scrim_height_pixels = 14;
		static constexpr std::uint8_t scrim_max_alpha = 96; // at the very edge row (~38%)

		rect m_viewport{};
		int m_content_height = 0;
		int m_scroll_target = 0;       // where the content wants to be
		float m_scroll_display = 0.0f; // where it is drawn (eases toward the target)
		bool m_dragging = false;
		int m_drag_anchor_mouse = 0;  // mouse y when the thumb drag began
		int m_drag_anchor_scroll = 0; // target offset when the thumb drag began
		bool m_thumb_hot = false;     // thumb hovered or being dragged (picks the active art)
	};

	// A row of bottom tabs (the baked 3-slice tab art), each sized to its label (snug padding), selecting the page the
	// owning dialog shows.
	class tab_strip
	{
	public:
		void set_tabs(std::vector<std::string> labels);
		[[nodiscard]] int selected() const { return m_selected; }
		void set_selected(int index);
		// An unread count shown as a badge after a tab's label ("Messages (3)"); 0 or less shows none. set_tabs clears
		// them, and the next layout() makes room.
		void set_badge(std::size_t index, int count);
		[[nodiscard]] int badge_at(std::size_t index) const { return index < m_badges.size() ? m_badges[index] : 0; }
		// A breathing glow on a tab's label: 0 = none, 1 = full (the label ink blends toward ui_colors::level_up_glow).
		// The owner drives it each frame; it never changes the tab's size.
		void set_pulse(std::size_t index, double amount);
		[[nodiscard]] bool empty() const { return m_labels.empty(); }
		[[nodiscard]] std::size_t count() const { return m_labels.size(); }

		// Measures + positions the tabs with their top-left at (left, top) inside `available_width`. When every tab
		// fits, nothing changes; when not, a left and a right arrow take the strip's ends and the tabs between them show
		// only WHOLE tabs, a window onto the row that the arrows and the wheel slide by one tab. Call when the dialog moves.
		void layout(int left, int top, int available_width, font& label_font, sprite& tab_sheet);
		// One tab's laid-out hit rect (empty before layout, out of range, or scrolled out of the viewport) and label,
		// for a caller that reports the strip rather than draws it (the agent bridge's widget discovery).
		[[nodiscard]] rect rect_at(std::size_t index) const
		{
			return index < m_rects.size() ? m_rects[index] : rect{};
		}
		// false = the tab is scrolled out of the viewport (its rect is empty)
		[[nodiscard]] bool visible_at(std::size_t index) const
		{
			return index < m_rects.size() && m_rects[index].width > 0;
		}
		// the overflow arrows' hit rects; empty when the strip fits, or at that end of the row (the arrow is hidden)
		[[nodiscard]] rect previous_arrow_rect() const { return m_arrows.decrement_bounds(); }
		[[nodiscard]] rect next_arrow_rect() const { return m_arrows.increment_bounds(); }
		[[nodiscard]] std::string_view label_at(std::size_t index) const
		{
			return index < m_labels.size() ? std::string_view(m_labels[index]) : std::string_view{};
		}
		[[nodiscard]] int height() const { return m_height; }
		[[nodiscard]] int total_width() const { return m_total_width; }

		// The width a strip of these labels WOULD take, so a tabbed window sizes its panel to seat its tabs
		// rather than hardcoding a width.
		[[nodiscard]] static int measure_total_width(const std::vector<std::string>& labels,
		                                             font& label_font, sprite& tab_sheet);

		// `steppers` is the kit steppers sheet the overflow arrows draw from
		void render(renderer& target, sprite& tab_sheet, sprite& steppers, font& label_font) const;
		// Click selects a tab; hover tracked for art; an arrow click or a wheel notch over the strip slides the
		// viewport one tab. Returns true when the event was consumed.
		bool handle_event(const event& incoming);
		// lets go of an armed arrow press (the window's press was cut short)
		void cancel_press() { m_arrows.cancel_press(); }

#ifdef DEF_CLAUDE_TESTING
		// Bridge: caps every strip's available width so overflow can be exercised with today's dialogs; nullopt = off.
		static void force_width_cap(std::optional<int> width) { s_forced_width_cap = width; }
		// the narrowest cap the bridge accepts: both arrows with their gaps (~60 px) plus the widest tab (~140 px), so
		// a tab never overlaps an arrow
		static constexpr int forced_width_cap_min = 200;
#endif

	private:
		static constexpr int tab_label_pad = 5; // each side of a label: snug (the baked caps carry the rounded ends)
		static constexpr int tab_gap = 2;        // gap between tabs
		static constexpr int tab_badge_gap = 4;  // between a label and its unread badge
		static constexpr int arrow_gap = 3;      // between an overflow arrow and the tabs
		static constexpr int arrow_badge_inset = 2; // how far the hidden-tab badge overlaps the arrow's corner

		// the width tab `index` takes laid out, caps and padding included
		[[nodiscard]] int tab_width(std::size_t index, int cap_w) const { return m_run_widths[index] + tab_label_pad * 2 + cap_w; }
		// how many tabs from `first` fit in `width` (whole tabs only; at least one while any remain)
		[[nodiscard]] int fit_count(int first, int width, int cap_w) const;
		// the unread total of the tabs in [from, to)
		[[nodiscard]] int hidden_badges(int from, int to) const;
		void slide(int direction);

		// the label plus its badge, measured as one centred run
		[[nodiscard]] int run_width(std::size_t index, font& label_font) const;
		// measures every label and run once per tab set, badge text and face bake (a re-bake re-measures)
		void measure_runs(font& label_font);

		std::vector<std::string> m_labels;
		std::vector<int> m_badges;              // per-tab unread count, 0 = none
		std::vector<std::string> m_badge_texts; // what each badge shows, built once by set_badge (empty = none)
		std::vector<double> m_pulses;           // per-tab label glow, 0 = none
		std::vector<rect> m_rects; // per-tab hit rects, filled by layout()
		std::vector<int> m_label_widths;          // measured by measure_runs
		std::vector<int> m_run_widths;            // label + badge, measured by measure_runs
		face_stamp m_measured;                    // the face bake the widths are for; reset = stale
		int m_selected = 0;
		int m_hover = -1;
		int m_height = 0;
		int m_total_width = 0;
		// overflow: the first tab shown, how many show, the strip's whole rect (the wheel's area), and the arrows
		int m_first = 0;
		int m_shown = 0;
		bool m_follow_selected = false; // set_selected asked for the selection to be scrolled into view
		rect m_strip{};
		kit_stepper m_arrows{stepper_glyphs::arrows};
		int m_hidden_before = 0; // unread total of the tabs scrolled out on the left / right
		int m_hidden_after = 0;
#ifdef DEF_CLAUDE_TESTING
		static inline std::optional<int> s_forced_width_cap{};
#endif
	};

	// A dropdown: a closed value box that opens an option list below it. The popup draws unclipped, so the
	// owner calls render_popup() last. Closes on a pick or an outside click.
	class dropdown
	{
	public:
		void set_options(std::vector<std::string> options);
		void set_selected(int index);
		[[nodiscard]] int selected() const { return m_selected; }
		[[nodiscard]] std::string_view selected_text() const;
		[[nodiscard]] bool is_open() const { return m_open; }
		// the option list and an option's click rect while the list is open (widget discovery reports them)
		[[nodiscard]] const std::vector<std::string>& options() const { return m_options; }
		[[nodiscard]] rect option_bounds(std::size_t index) const { return option_rect(index); }
		// the first option the open list shows and how many it shows (a long list scrolls the rest)
		[[nodiscard]] std::pair<int, int> visible_option_span() const { return {first_visible(), visible_rows()}; }
		void close() { m_open = false; }
		// Whether a click at (x, y) is this dropdown's, so the owner can keep only ONE dropdown open.
		[[nodiscard]] bool captures_point(int x, int y) const
		{
			return m_box.contains(x, y) || (m_open && popup_rect().contains(x, y));
		}

		// a disabled dropdown renders grayed and ignores clicks (e.g. the resolution while in fullscreen)
		void set_enabled(bool on);
		[[nodiscard]] bool enabled() const { return m_enabled; }

		// how many options the open list shows before it scrolls; default all, up to default_max_visible
		void set_visible_count(int rows);

		void set_bounds(const rect& box); // the closed value box
		[[nodiscard]] const rect& bounds() const { return m_box; }
		// The closed box's width that seats the widest option with its padding and caret, so a surface sizes the
		// field to its content (measure once; the options are static).
		[[nodiscard]] int natural_width(font& label_font) const;

		void render_closed(renderer& target, font& label_font) const;
		void render_popup(renderer& target, font& label_font) const; // a no-op while closed

		// Toggles open, picks an option, or closes on an outside click. Returns consumed; sets `changed`
		// true when the selection changed.
		bool handle_event(const event& incoming, bool& changed);

	private:
		[[nodiscard]] rect popup_rect() const;
		[[nodiscard]] rect option_rect(std::size_t index) const;
		[[nodiscard]] int visible_rows() const; // how many options the open popup shows at once (the rest scroll)
		[[nodiscard]] int first_visible() const { return m_list.scroll() / option_height; }
		// the kit list's rows, view and placement from the options and the box (the list scrolls in whole rows)
		void sync_list();

		// a small downward caret (filled triangle), right-aligned and vertically centred in `box`
		static void draw_caret(renderer& target, const rect& box);

		static constexpr int field_text_pad = 7;
		static constexpr int caret_w = 7;
		static constexpr int caret_h = 4;
		static constexpr int caret_text_gap = 6; // the widest option keeps clear of the caret by this much
		static constexpr int option_height = 18;
		static constexpr int default_max_visible = 14; // a long list's cap before scrolling

		std::vector<std::string> m_options;
		int m_selected = 0;
		rect m_box{};
		bool m_open = false;
		bool m_enabled = true;
		int m_hover = -1;                        // the option under the pointer, or -1
		list_popup_rows m_list;                  // the open list's scroll, wheel and press-to-row (HB-0618)
		int m_max_visible = default_max_visible; // set_visible_count overrides
	};

	// A segmented control (HB-0396): one bordered field split into adjacent segments, one per option, the selected
	// one highlighted. Segments are sized to their labels and share out the bounds. A click picks a segment.
	// How a segmented control shares its bounds out between the segments.
	enum class segment_widths
	{
		by_label,      // each segment's share follows its label
		selected_wide, // the selected segment takes the larger share and slides wide when picked; the rest share evenly
	};

	class segmented_control
	{
	public:
		void set_widths(segment_widths widths) { m_widths = widths; }
		// eases selected_wide's shares toward the selection; call once per frame
		void update(double step_seconds);
		void set_options(std::vector<std::string> options);
		[[nodiscard]] const std::vector<std::string>& options() const { return m_options; }
		void set_selected(int index); // clamped into the options
		[[nodiscard]] int selected() const { return m_selected; }
		[[nodiscard]] std::string_view selected_text() const;

		// Measures the labels in the face this control draws with; call once the options and the face are known.
		void measure(font& label_font);
		[[nodiscard]] bool measured() const { return !m_options.empty() && m_label_widths.size() == m_options.size(); }
		// the width that seats every label with its padding (0 before measure)
		[[nodiscard]] int natural_width() const;

		void set_bounds(const rect& box) { m_box = box; }
		[[nodiscard]] const rect& bounds() const { return m_box; }
		// one segment's hit rect inside the bounds; empty when out of range
		[[nodiscard]] rect segment_rect(std::size_t index) const;

		void render(renderer& target, font& label_font) const;
		// A left click on a segment selects it. Returns consumed; sets `changed` when the selection moved.
		bool handle_event(const event& incoming, bool& changed);

	private:
		static constexpr int segment_label_pad = 5; // air each side of a segment's label
		static constexpr int divider_width = 1;     // the border line between two segments
		// selected_wide weights: 3 to 2 gives two segments a 60 / 40 split (user, 2026-10-30)
		static constexpr int selected_share = 3;
		static constexpr int unselected_share = 2;

		std::vector<std::string> m_options;
		segment_widths m_widths = segment_widths::by_label;
		std::vector<float> m_shares; // selected_wide's eased share per segment (empty = snap on the next update)

		[[nodiscard]] double target_share(std::size_t index) const; // selected_wide's resting share
		std::vector<int> m_label_widths; // measure()'s result, one per option
		int m_selected = 0;
		int m_hover = -1;
		rect m_box{};
	};

	// How a slider draws its track and thumb; the value, read-out, drag and keys are shared by every look.
	enum class slider_look : std::uint8_t
	{
		rail, // the baked 9-slice rail and knob from the scrollbar sheet
		// the time of day: a well with a daylight band, the sun by day and the moon by night riding a shallow arc,
		// highest at the centre (noon); the value is the clock t (shared/game/day_cycle.h)
		sky,
	};

	// A horizontal slider snapping to min..max by step, its value read out on the right (a percentage unless given
	// step read-outs or a formatter). The look picks the track art. The owner sets the bounds and routes events.
	class slider
	{
	public:
		// the read-out for a value, where a percentage does not fit (the sky's HH:MM)
		using readout_format = std::string (*)(float value);

		void set_range(float min_value, float max_value, float step);
		void set_value(float value); // snapped to the nearest step
		[[nodiscard]] float value() const { return m_value; }
		void set_look(slider_look look) { m_look = look; }
		[[nodiscard]] slider_look look() const { return m_look; }
		// One readout per step, in step order, replacing the percentage (the chat font's "+0 (10 px)").
		void set_step_readouts(std::vector<std::string> readouts);
		[[nodiscard]] const std::vector<std::string>& step_readouts() const { return m_step_readouts; }
		// A formatter replacing the percentage (step read-outs, when set, win).
		void set_readout_format(readout_format format);
		// The plain value with `places` decimals ("0.05", "232") replacing the percentage; a formatter or step read-outs
		// win over it. Negative turns it off.
		void set_readout_decimals(int places);
		// a disabled slider ignores input and greys its read-out (the sky look dims whole)
		void set_enabled(bool on);
		[[nodiscard]] bool enabled() const { return m_enabled; }
		// Left / Right move this many steps while the pointer is over the track; 0 (the default) leaves the keys alone.
		void set_key_step(int steps) { m_key_step = steps; }
		// Sizes the readout column to the widest step readout or formatted step in `label_font` (measure once); no-op
		// with neither.
		void fit_readout(font& label_font);
		[[nodiscard]] bool measured() const { return m_readout_width > 0; }
		// the least width that seats a `min_track_w` rail beside the readout column
		[[nodiscard]] int natural_width(int min_track_w) const;
		// the value readout the control draws on its right ("75%"), so a report can quote what a player reads; rebuilt
		// only when the step changes
		[[nodiscard]] const std::string& readout_text() const;
		[[nodiscard]] rect track_rect() const; // the rail span (the box minus the value readout on the right)
		[[nodiscard]] rect thumb_rect() const; // the knob, or the sky look's sun or moon disc

		void set_bounds(const rect& box) { m_box = box; } // the track plus the right-hand value readout
		[[nodiscard]] const rect& bounds() const { return m_box; }
		// a thumb drag (or a press on the track) is held: an owner that defers work until the release reads it
		[[nodiscard]] bool dragging() const { return m_dragging; }

		void render(renderer& target, sprite& scrollbar_sheet, font& label_font) const;
		// A click on the track jumps to that step; dragging the thumb tracks the mouse and snaps. Returns
		// consumed; sets `changed` true when the snapped value changed.
		bool handle_event(const event& incoming, bool& changed);
		// lets go of a thumb drag without a release, and forgets the pointer (a modal opened over the owner)
		void cancel_press()
		{
			m_dragging = false;
			m_hot = false;
			m_over_track = false;
		}

	private:
		[[nodiscard]] int step_count() const;
		[[nodiscard]] float value_at(int mouse_x) const; // the snapped value for a track x
		[[nodiscard]] std::pair<int, int> thumb_travel() const; // the thumb centre's leftmost and rightmost x
		[[nodiscard]] double fraction_of(double value) const;   // 0..1 along the range
		bool apply_from_mouse(int mouse_x, bool& changed);
		bool handle_press(const event& incoming, bool& changed);
		bool handle_move(const event& incoming, bool& changed);
		bool handle_key(const event& incoming, bool& changed);
		bool end_drag(); // true when a drag was in progress

		// --- the sky look ---
		[[nodiscard]] int sky_horizon_y() const;            // a disc centre at altitude 0
		[[nodiscard]] int sky_x(double value) const;
		[[nodiscard]] int sky_y(double time01) const;
		void render_sky(renderer& target) const;
		void draw_sky_body(renderer& target, double dim) const;

		static constexpr float percent_scale = 100.0f; // the readout shows the value as a percentage
		static constexpr int slider_thumb_w = 14;      // knob width
		static constexpr int default_readout_w = 42;   // right-hand area for the "100%" readout
		static constexpr int readout_gap = 6;          // gap between the track and the readout

		static constexpr int well_border_px = 1;    // draw_field_box's border
		static constexpr int sky_body_d = 8;        // the sun / moon disc
		static constexpr int sky_halo_d = 10;       // the sun's glow
		static constexpr int sky_moon_shade_dx = 3; // the crescent's cut, right of the moon's centre
		// a disc centre's inset from the well's sides: the border, a radius, and the crescent's cut beyond it
		static constexpr int sky_edge_inset = well_border_px + sky_body_d / 2 + sky_moon_shade_dx;
		static constexpr int sky_ground_h = sky_body_d / 2; // a setting disc sinks wholly into it, never onto the border
		static constexpr int sky_path_dot_spacing = 3;      // the dotted path's pitch
		static constexpr double sky_min_body_strength = 0.35; // a body on the horizon stays visible enough to grab
		static constexpr double sky_disabled_dim = 0.45;      // everything's alpha on a disabled sky

		[[nodiscard]] int step_index() const; // the current value's step, 0..step_count()-1
		// a step's read-out from the formatter or the decimals (empty with neither)
		[[nodiscard]] std::string formatted(float value) const;

		float m_min = 0.0f;
		float m_max = 1.0f;
		float m_step = 0.25f;
		float m_value = 0.5f;
		rect m_box{};
		slider_look m_look = slider_look::rail;
		bool m_enabled = true;
		bool m_dragging = false;
		bool m_hot = false;        // the pointer is on the thumb
		bool m_over_track = false; // the pointer is on the track (the arrow keys' focus)
		int m_key_step = 0;
		std::vector<std::string> m_step_readouts; // empty = the formatter, else the percentage
		readout_format m_format = nullptr;
		int m_readout_decimals = -1;              // >= 0: the plain value at this many decimals (HB-0823)
		int m_readout_width = 0;                  // 0 = default_readout_w
		// the read-out, rebuilt when the step it was built for changes (-1 = stale)
		mutable std::string m_readout;
		mutable int m_readout_step = -1;
	};

	// An on/off toggle drawn as the kit checkbox (box + check) with a label to its right. A click anywhere on the row
	// flips it, on the kit's one activation rule (a left release inside a press that began inside).
	// It is every checkbox row the kit draws, including the Settings toggles, the confirms' "Don't ask again" and
	// "Skip this dialog", and the mail As GM.
	class toggle
	{
	public:
		void set_value(bool on) { m_value = on; }
		[[nodiscard]] bool value() const { return m_value; }
		void set_bounds(const rect& row) { m_row = row; } // the clickable row (box + label)
		// The row's rect, for a caller that reports the control rather than places it (widget discovery).
		[[nodiscard]] const rect& bounds() const { return m_row; }
		// Puts the checkbox at the row's RIGHT edge, label left, so a settings list keeps one right margin.
		// The whole row stays clickable.
		void set_box_on_right(bool on) { m_box_right = on; }
		// a disabled toggle draws its box greyed and ignores clicks
		void set_enabled(bool on) { m_enabled = on; }
		[[nodiscard]] bool enabled() const { return m_enabled; }

		// `box_font` is checkbox_font() at the density this draws at (content_box.h). `label_color` defaults to the
		// pale panel ink; a list whose other rows label in gold passes that.
		void render(renderer& target, font& box_font, font& label_font, std::string_view label,
		            const color& label_color = ui_colors::panel_body) const;
		// A left click on the row flips the value. Returns consumed (the press on the row and its release); sets
		// `changed` when it flipped.
		bool handle_event(const event& incoming, bool& changed);
		void clear_hover() { m_pointer.clear(); }
		// lets go of an armed press without flipping (a modal took the pointer)
		void cancel_press() { m_pointer.disarm(); }

	private:
		bool m_value = false;
		bool m_enabled = true;
		bool m_box_right = false;
		press_state m_pointer; // hot = the cursor is over the row (the box draws lifted)

		rect m_row{};
	};

} // namespace hb::client
