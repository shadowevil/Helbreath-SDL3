#pragma once

#include "events.h"
#include "renderer.h"
#include "ui_colors.h" // the toggle label default

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	class font;
	class sprite;

	// Reusable interactive controls for the dialog system. Each composes the baked UI-kit slices (never
	// slicing in code) and is fed window events by its owner. They hold their own small state (value,
	// scroll, open) but no layout authority - the owning dialog positions them each frame.

	// A vertically scrolling viewport. Clips content taller than its on-screen rect and draws the baked
	// 9-patch scrollbar (rail + thumb) in a gutter on the right. The owner: sets the viewport rect and the
	// total content height, draws content between begin()/end() shifted up by scroll_offset(), and forwards
	// events to handle_event (wheel scrolls when the cursor is over the viewport, the thumb drags, a rail
	// click pages).
	class scroll_view
	{
	public:
		void set_viewport(const rect& viewport);
		[[nodiscard]] const rect& viewport() const { return m_viewport; }

		void set_content_height(int height);
		[[nodiscard]] int content_height() const { return m_content_height; }
		// the EASED (displayed) scroll offset, rounded - render + hit-testing both use this so they agree
		[[nodiscard]] int scroll_offset() const;
		[[nodiscard]] bool overflowing() const { return m_content_height > m_viewport.height; }

		// The area content should lay out into: the viewport minus the scrollbar's width (when overflowing).
		[[nodiscard]] rect content_rect() const;

		// Clips drawing to the viewport. Draw content at content_rect().y - scroll_offset().
		void begin(renderer& target) const;
		// Pops the clip and draws the scrollbar hugging the viewport's right edge when the content overflows.
		void end(renderer& target, sprite& kit) const;

		// Wheel (cursor over the viewport), thumb drag, rail paging. Returns true when consumed. Wheel/paging
		// move the target and the displayed offset eases toward it; a thumb drag tracks instantly.
		bool handle_event(const event& incoming);
		// Eases the displayed offset toward the target (smooth wheel/page scrolling).
		void update(double step_seconds);

	private:
		[[nodiscard]] int max_scroll() const;
		[[nodiscard]] rect rail_rect() const;
		[[nodiscard]] rect thumb_rect() const;
		void set_target(int target); // clamp into [0, max_scroll] and assign

		rect m_viewport{};
		int m_content_height = 0;
		int m_scroll_target = 0;       // where the content wants to be
		float m_scroll_display = 0.0f; // where it is drawn (eases toward the target)
		bool m_dragging = false;
		int m_drag_anchor_mouse = 0;  // mouse y when the thumb drag began
		int m_drag_anchor_scroll = 0; // target offset when the thumb drag began
		bool m_thumb_hot = false;     // thumb hovered or being dragged (picks the active art)
	};

	// A row of bottom tabs (the baked 3-slice tab art in three states) that select among pages. Laid out
	// left-to-right from an anchor; each tab is sized to its label. The selected index drives which page
	// the owning dialog shows.
	class tab_strip
	{
	public:
		void set_tabs(std::vector<std::string> labels);
		[[nodiscard]] int selected() const { return m_selected; }
		void set_selected(int index);
		[[nodiscard]] bool empty() const { return m_labels.empty(); }
		[[nodiscard]] std::size_t count() const { return m_labels.size(); }

		// Measures + positions the tabs with their top-left at (left, top). Call when the dialog moves.
		void layout(int left, int top, font& label_font, sprite& kit);
		// One tab's laid-out hit rect (empty before the first layout, or for an index out of range), and its
		// label. For a caller that must REPORT the strip rather than draw it - the agent bridge's widget
		// discovery, which hands back the rects the strip already hit-tests against.
		[[nodiscard]] rect rect_at(std::size_t index) const
		{
			return index < m_rects.size() ? m_rects[index] : rect{};
		}
		[[nodiscard]] std::string_view label_at(std::size_t index) const
		{
			return index < m_labels.size() ? std::string_view(m_labels[index]) : std::string_view{};
		}
		[[nodiscard]] int height() const { return m_height; }
		[[nodiscard]] int total_width() const { return m_total_width; }

		// The width a strip of these labels WOULD take, without needing a laid-out strip. A tabbed window
		// sizes its panel from this in its constructor, so the panel is wide enough to seat its own tabs
		// instead of hardcoding a width that stops fitting the moment a tab is added or a label changes.
		[[nodiscard]] static int measure_total_width(const std::vector<std::string>& labels,
		                                             font& label_font, sprite& kit);

		void render(renderer& target, sprite& kit, font& label_font) const;
		// Click selects a tab; hover tracked for art. Returns true when the selection changed.
		bool handle_event(const event& incoming);

	private:
		std::vector<std::string> m_labels;
		std::vector<rect> m_rects; // per-tab hit rects, filled by layout()
		int m_selected = 0;
		int m_hover = -1;
		int m_height = 0;
		int m_total_width = 0;
	};

	// A real dropdown: a closed value box (current value + a caret) that opens a list of options below it.
	// The popup list draws UNCLIPPED above other content, so the owner draws render_closed() inline with its
	// content but calls render_popup() last, and routes events to handle_event() (which handles the open
	// popup first). One selected option; closing on a pick or an outside click.
	class dropdown
	{
	public:
		void set_options(std::vector<std::string> options);
		void set_selected(int index);
		[[nodiscard]] int selected() const { return m_selected; }
		[[nodiscard]] std::string_view selected_text() const;
		[[nodiscard]] bool is_open() const { return m_open; }
		void close() { m_open = false; }
		// true when (x,y) is over the closed value box or, while open, over the popup list - i.e. a click this
		// dropdown would handle. Lets the owner keep ONE dropdown open by closing the others a click is not on.
		[[nodiscard]] bool captures_point(int x, int y) const
		{
			return m_box.contains(x, y) || (m_open && popup_rect().contains(x, y));
		}

		// a disabled dropdown renders grayed (no caret) and ignores clicks - for an option that does not apply
		// in the current state (e.g. the resolution while in fullscreen).
		void set_enabled(bool on);
		[[nodiscard]] bool enabled() const { return m_enabled; }

		// how many options the open list shows at once before it scrolls (the rest reached by wheel / the thumb).
		// Default shows them all (up to a sane cap); set this for a long list that should stay compact.
		void set_visible_count(int rows);

		void set_bounds(const rect& box) { m_box = box; } // the closed value box
		[[nodiscard]] const rect& bounds() const { return m_box; }

		void render_closed(renderer& target, sprite& kit, font& label_font) const;
		void render_popup(renderer& target, sprite& kit, font& label_font) const; // a no-op while closed

		// Toggles open, picks an option, or closes on an outside click. Returns consumed; sets `changed`
		// true when the selection changed.
		bool handle_event(const event& incoming, bool& changed);

	private:
		[[nodiscard]] rect popup_rect() const;
		[[nodiscard]] rect option_rect(std::size_t index) const;
		[[nodiscard]] int visible_rows() const; // how many options the open popup shows at once (the rest scroll)
		[[nodiscard]] int max_scroll() const;    // the largest valid m_scroll for the current option count

		std::vector<std::string> m_options;
		int m_selected = 0;
		rect m_box{};
		bool m_open = false;
		bool m_enabled = true;
		int m_hover = -1;
		int m_scroll = 0;       // first visible option index when the list is taller than visible_rows()
		int m_max_visible = 14; // max options shown at once before scrolling (set_visible_count overrides)
	};

	// A horizontal value slider built from the baked 9-slice scrollbar art: a stretchable rail with a
	// draggable thumb, and the current value shown as a percentage on the right. It snaps to discrete steps
	// (min..max by step) so it carries the same preset values the old dropdown did, but reads as a track. The
	// owner sets the bounds (track + readout area) and routes events; handle_event drags/clicks the thumb.
	class slider
	{
	public:
		void set_range(float min_value, float max_value, float step);
		void set_value(float value); // snapped to the nearest step
		[[nodiscard]] float value() const { return m_value; }

		void set_bounds(const rect& box) { m_box = box; } // the track plus the right-hand value readout
		[[nodiscard]] const rect& bounds() const { return m_box; }

		void render(renderer& target, sprite& kit, font& label_font) const;
		// A click on the track jumps to that step; dragging the thumb tracks the mouse and snaps. Returns
		// consumed; sets `changed` true when the snapped value changed.
		bool handle_event(const event& incoming, bool& changed);

	private:
		[[nodiscard]] int step_count() const;
		[[nodiscard]] rect track_rect() const; // the rail span (the box minus the value readout on the right)
		[[nodiscard]] rect thumb_rect() const;
		[[nodiscard]] float value_at(int mouse_x) const; // the snapped value for a track x
		bool apply_from_mouse(int mouse_x, bool& changed);

		float m_min = 0.0f;
		float m_max = 1.0f;
		float m_step = 0.25f;
		float m_value = 0.5f;
		rect m_box{};
		bool m_dragging = false;
		bool m_hot = false;
	};

	// An on/off toggle drawn as the kit checkbox (box + check) with a label to its right. A click anywhere
	// on the row flips it.
	class toggle
	{
	public:
		void set_value(bool on) { m_value = on; }
		[[nodiscard]] bool value() const { return m_value; }
		void set_bounds(const rect& row) { m_row = row; } // the clickable row (box + label)
		// Where the row currently is - the counterpart to set_bounds, matching what slider and dropdown
		// already expose. For a caller that has to REPORT a control's rect rather than place it (the agent
		// bridge's widget discovery).
		[[nodiscard]] const rect& bounds() const { return m_row; }
		// Draw the checkbox at the row's RIGHT edge with the label left, instead of the default
		// box-then-label reading order. For a settings list, where every control shares one right margin so
		// the eye runs down a single column - a left-hand checkbox would be the one thing breaking it.
		// The clickable area is the whole row either way.
		void set_box_on_right(bool on) { m_box_right = on; }

		// `label_color` defaults to the pale panel ink the toggles have always used; a caller passes its
		// own when the toggle sits in a list whose other rows label differently (the settings pages use
		// the same gold as their dropdown and slider rows, so a checkbox row does not read as special).
		void render(renderer& target, sprite& kit, font& label_font, std::string_view label,
		            const color& label_color = ui_colors::panel_body) const;
		// A left click on the row flips the value. Returns consumed; sets `changed` when it flipped.
		bool handle_event(const event& incoming, bool& changed);

	private:
		bool m_value = false;
		bool m_box_right = false;
		bool m_hot = false; // cursor over the row: the box draws lifted

		rect m_row{};
	};

} // namespace hb::client
