#include "ui_controls.h"

#include "asset_ids.h"
#include "content_box.h"
#include "font.h"
#include "sprite.h"
#include "ui_colors.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace hb::client
{
	namespace
	{
		// gap between a checkbox and the label beside it (the toggle's own reading order; the settings
		// rows reuse the same value so their label column lines up with it)
		constexpr int checkbox_label_gap = 8;
		// the additive lift drawn over a hovered checkbox - low enough to read as a highlight rather
		// than a state change, since the box already uses brightness to mean checked
		constexpr color checkbox_hover_lift{58, 52, 40, 255};

		// scrollbar geometry: a thin rail + thumb hugging the viewport's right edge.
		constexpr int scrollbar_width = 8;         // rail / thumb width
		constexpr int scrollbar_content_gap = 2;   // gap between the content and the rail
		constexpr int scrollbar_min_thumb = 18;
		constexpr int wheel_step = 36;             // pixels scrolled per wheel notch
		constexpr float scroll_ease_speed = 16.0f; // exponential ease rate for smooth wheel/page scrolling

		// tabs: padding around each label, gap between tabs
		constexpr int tab_label_pad = 12;
		constexpr int tab_gap = 2;

		// form controls (dropdown box + list): a flat dark field with a 1px border
		constexpr color field_fill{18, 16, 14, 215};
		constexpr color field_border{96, 82, 60, 255};
		constexpr color field_border_hot{150, 128, 92, 255};
		constexpr color option_hover_fill{70, 60, 44, 220};
		constexpr color caret_color{182, 160, 120, 255};
		constexpr color field_text_disabled{108, 99, 84, 255}; // muted parchment for a grayed-out (disabled) field
		constexpr int field_text_pad = 7;
		constexpr int option_height = 18;
		constexpr int dropdown_view_h = 480; // the fixed 640x480 logical UI view the popup must fit within

		// slider (the scale track): a thin 9-slice rail + a draggable knob, with a percentage readout reserved on
		// the right of the bounds.
		constexpr int slider_value_w = 42;  // right-hand area for the "100%" readout
		constexpr int slider_value_gap = 6; // gap between the track and the readout
		constexpr int slider_rail_h = 8;    // rail thickness (matches the scrollbar rail)
		constexpr int slider_thumb_w = 14;  // knob width
		constexpr int slider_thumb_h = 18;  // knob height

		// the baked 9-patch frame sets (tl,t,tr,l,c,r,bl,b,br) for draw_nine_slice
		constexpr std::array<std::size_t, 9> rail_frames{
		    ui_widgets::rail_tl, ui_widgets::rail_t, ui_widgets::rail_tr,
		    ui_widgets::rail_l,  ui_widgets::rail_c, ui_widgets::rail_r,
		    ui_widgets::rail_bl, ui_widgets::rail_b, ui_widgets::rail_br};
		constexpr std::array<std::size_t, 9> thumb_normal_frames{
		    ui_widgets::thumb_n_tl, ui_widgets::thumb_n_t, ui_widgets::thumb_n_tr,
		    ui_widgets::thumb_n_l,  ui_widgets::thumb_n_c, ui_widgets::thumb_n_r,
		    ui_widgets::thumb_n_bl, ui_widgets::thumb_n_b, ui_widgets::thumb_n_br};
		constexpr std::array<std::size_t, 9> thumb_active_frames{
		    ui_widgets::thumb_a_tl, ui_widgets::thumb_a_t, ui_widgets::thumb_a_tr,
		    ui_widgets::thumb_a_l,  ui_widgets::thumb_a_c, ui_widgets::thumb_a_r,
		    ui_widgets::thumb_a_bl, ui_widgets::thumb_a_b, ui_widgets::thumb_a_br};

		void draw_field_box(renderer& target, const rect& box, bool hot)
		{
			target.fill_rect(box, field_fill);
			const color border = hot ? field_border_hot : field_border;
			target.fill_rect(rect{box.x, box.y, box.width, 1}, border);
			target.fill_rect(rect{box.x, box.y + box.height - 1, box.width, 1}, border);
			target.fill_rect(rect{box.x, box.y, 1, box.height}, border);
			target.fill_rect(rect{box.x + box.width - 1, box.y, 1, box.height}, border);
		}

		// a small downward caret (filled triangle), right-aligned and vertically centred in `box`
		void draw_caret(renderer& target, const rect& box)
		{
			constexpr int caret_w = 7;
			constexpr int caret_h = 4;
			const int cx = box.x + box.width - field_text_pad - caret_w;
			const int cy = box.y + (box.height - caret_h) / 2;
			for (int row = 0; row < caret_h; ++row)
			{
				const int row_w = caret_w - row * 2;
				if (row_w <= 0)
				{
					break;
				}
				target.fill_rect(rect{cx + row, cy + row, row_w, 1}, caret_color);
			}
		}

	} // namespace

	// ---------------------------------------------------------------- scroll_view

	void scroll_view::set_viewport(const rect& viewport)
	{
		m_viewport = viewport;
		set_target(m_scroll_target);
	}

	void scroll_view::set_content_height(int height)
	{
		m_content_height = std::max(0, height);
		set_target(m_scroll_target);
	}

	int scroll_view::max_scroll() const
	{
		return std::max(0, m_content_height - m_viewport.height);
	}

	int scroll_view::scroll_offset() const
	{
		return static_cast<int>(m_scroll_display + 0.5f);
	}

	void scroll_view::set_target(int target)
	{
		m_scroll_target = std::clamp(target, 0, max_scroll());
	}

	rect scroll_view::content_rect() const
	{
		const int reserve = overflowing() ? (scrollbar_width + scrollbar_content_gap) : 0;
		return rect{m_viewport.x, m_viewport.y, m_viewport.width - reserve, m_viewport.height};
	}

	rect scroll_view::rail_rect() const
	{
		// flush against the viewport's right edge (which the owner seats near the panel border)
		return rect{m_viewport.x + m_viewport.width - scrollbar_width, m_viewport.y, scrollbar_width,
		            m_viewport.height};
	}

	rect scroll_view::thumb_rect() const
	{
		const rect rail = rail_rect();
		if (m_content_height <= 0)
		{
			return rail;
		}
		const double visible_fraction = static_cast<double>(m_viewport.height) / static_cast<double>(m_content_height);
		int thumb_h = static_cast<int>(visible_fraction * rail.height + 0.5);
		thumb_h = std::clamp(thumb_h, scrollbar_min_thumb, rail.height);
		const int travel = rail.height - thumb_h;
		const int limit = max_scroll();
		const int thumb_y =
			rail.y +
			(limit > 0 ? static_cast<int>(static_cast<double>(m_scroll_display) / limit * travel + 0.5) : 0);
		return rect{rail.x, thumb_y, rail.width, thumb_h};
	}

	void scroll_view::update(double step_seconds)
	{
		const float target = static_cast<float>(m_scroll_target);
		if (m_scroll_display == target)
		{
			return;
		}
		const float blend = std::min(1.0f, static_cast<float>(step_seconds) * scroll_ease_speed);
		m_scroll_display += (target - m_scroll_display) * blend;
		if (std::abs(target - m_scroll_display) < 0.5f)
		{
			m_scroll_display = target;
		}
	}

	void scroll_view::begin(renderer& target) const
	{
		target.push_clip(m_viewport);
	}

	void scroll_view::end(renderer& target, sprite& kit) const
	{
		target.pop_clip();
		if (!overflowing())
		{
			return;
		}
		draw_nine_slice(target, kit, rail_frames, rail_rect());
		draw_nine_slice(target, kit, m_thumb_hot ? thumb_active_frames : thumb_normal_frames, thumb_rect());
	}

	bool scroll_view::handle_event(const event& incoming)
	{
		if (!overflowing())
		{
			m_dragging = false;
			m_thumb_hot = false;
			return false;
		}
		switch (incoming.type)
		{
		case event_type::mouse_wheel:
			return handle_wheel(incoming);
		case event_type::mouse_button_down:
			return handle_press(incoming);
		case event_type::mouse_move:
			return handle_move(incoming);
		case event_type::mouse_button_up:
			return end_drag();
		default:
			return false;
		}
	}

	bool scroll_view::handle_wheel(const event& incoming)
	{
		// only the viewport under the cursor scrolls, so a multi-column owner routes the wheel to the hovered panel
		if (!m_viewport.contains(incoming.x, incoming.y))
		{
			return false;
		}
		set_target(m_scroll_target - incoming.wheel * wheel_step);
		return true;
	}

	bool scroll_view::handle_press(const event& incoming)
	{
		if (incoming.button != mouse_button::left)
		{
			return false;
		}
		if (thumb_rect().contains(incoming.x, incoming.y))
		{
			m_dragging = true;
			m_thumb_hot = true;
			m_drag_anchor_mouse = incoming.y;
			m_drag_anchor_scroll = m_scroll_target;
			return true;
		}
		if (rail_rect().contains(incoming.x, incoming.y))
		{
			// page toward the click
			set_target(m_scroll_target + ((incoming.y < thumb_rect().y) ? -m_viewport.height : m_viewport.height));
			return true;
		}
		return false;
	}

	bool scroll_view::handle_move(const event& incoming)
	{
		if (m_dragging)
		{
			const rect rail = rail_rect();
			const int travel = rail.height - thumb_rect().height;
			const int limit = max_scroll();
			if (travel > 0 && limit > 0)
			{
				const int delta = incoming.y - m_drag_anchor_mouse;
				set_target(m_drag_anchor_scroll + static_cast<int>(static_cast<double>(delta) / travel * limit + 0.5));
				m_scroll_display = static_cast<float>(m_scroll_target); // thumb tracks the mouse instantly
			}
			return true;
		}
		m_thumb_hot = thumb_rect().contains(incoming.x, incoming.y);
		return false;
	}

	bool scroll_view::end_drag()
	{
		if (!m_dragging)
		{
			return false;
		}
		m_dragging = false;
		return true;
	}

	// -------------------------------------------------------------------- slider

	void slider::set_range(float min_value, float max_value, float step)
	{
		m_min = min_value;
		m_max = max_value;
		m_step = step > 0.0f ? step : 1.0f;
		set_value(m_value);
	}

	int slider::step_count() const
	{
		if (m_max <= m_min)
		{
			return 1;
		}
		return static_cast<int>((m_max - m_min) / m_step + 0.5f) + 1;
	}

	void slider::set_value(float value)
	{
		const float clamped = std::clamp(value, m_min, m_max);
		const int index = static_cast<int>((clamped - m_min) / m_step + 0.5f);
		m_value = m_min + static_cast<float>(index) * m_step;
	}

	rect slider::track_rect() const
	{
		const int track_w = std::max(slider_thumb_w * 2, m_box.width - slider_value_w - slider_value_gap);
		return rect{m_box.x, m_box.y, track_w, m_box.height};
	}

	rect slider::thumb_rect() const
	{
		const rect track = track_rect();
		const float span = m_max - m_min;
		const float fraction = span > 0.0f ? (m_value - m_min) / span : 0.0f;
		const int travel = track.width - slider_thumb_w;
		const int x = track.x + static_cast<int>(fraction * travel + 0.5f);
		const int y = track.y + (track.height - slider_thumb_h) / 2;
		return rect{x, y, slider_thumb_w, slider_thumb_h};
	}

	void slider::render(renderer& target, sprite& kit, font& label_font) const
	{
		const rect track = track_rect();
		// the rail: a thin horizontal 9-slice bar, vertically centred in the track band
		const rect rail{track.x, track.y + (track.height - slider_rail_h) / 2, track.width, slider_rail_h};
		draw_nine_slice(target, kit, rail_frames, rail);
		// the draggable knob (lit while hovered or dragged)
		draw_nine_slice(target, kit, m_hot ? thumb_active_frames : thumb_normal_frames, thumb_rect());
		// the value readout (e.g. "75%"), right-aligned in the reserved area
		const std::string text = std::to_string(static_cast<int>(m_value * percent_scale + 0.5f)) + "%";
		const int text_x = m_box.x + m_box.width - label_font.measure_text(text);
		const int text_y = m_box.y + (m_box.height - label_font.get_line_height()) / 2;
		label_font.draw_text(target, text, text_x, text_y, ui_colors::panel_body);
	}

	float slider::value_at(int mouse_x) const
	{
		const rect track = track_rect();
		const int travel = track.width - slider_thumb_w;
		if (travel <= 0)
		{
			return m_min;
		}
		// map the knob CENTRE under the mouse, then snap to the nearest step
		const float fraction =
			std::clamp(static_cast<float>(mouse_x - track.x - slider_thumb_w / 2) / static_cast<float>(travel),
		               0.0f, 1.0f);
		const int steps = step_count();
		const int index = steps > 1 ? static_cast<int>(fraction * static_cast<float>(steps - 1) + 0.5f) : 0;
		return m_min + static_cast<float>(index) * m_step;
	}

	bool slider::apply_from_mouse(int mouse_x, bool& changed)
	{
		const float previous = m_value;
		set_value(value_at(mouse_x));
		if (m_value != previous)
		{
			changed = true;
		}
		return true;
	}

	bool slider::handle_event(const event& incoming, bool& changed)
	{
		switch (incoming.type)
		{
		case event_type::mouse_button_down:
			return handle_press(incoming, changed);
		case event_type::mouse_move:
			return handle_move(incoming, changed);
		case event_type::mouse_button_up:
			return end_drag();
		default:
			return false;
		}
	}

	bool slider::handle_press(const event& incoming, bool& changed)
	{
		if (incoming.button != mouse_button::left)
		{
			return false;
		}
		// a click on the thumb begins a drag; a click anywhere else on the track jumps to that step
		if (thumb_rect().contains(incoming.x, incoming.y))
		{
			m_dragging = true;
			m_hot = true;
			return true;
		}
		if (track_rect().contains(incoming.x, incoming.y))
		{
			m_dragging = true;
			m_hot = true;
			return apply_from_mouse(incoming.x, changed);
		}
		return false;
	}

	bool slider::handle_move(const event& incoming, bool& changed)
	{
		if (m_dragging)
		{
			return apply_from_mouse(incoming.x, changed);
		}
		m_hot = thumb_rect().contains(incoming.x, incoming.y);
		return false;
	}

	bool slider::end_drag()
	{
		if (!m_dragging)
		{
			return false;
		}
		m_dragging = false;
		return true;
	}

	// ----------------------------------------------------------------- tab_strip

	void tab_strip::set_tabs(std::vector<std::string> labels)
	{
		m_labels = std::move(labels);
		m_rects.assign(m_labels.size(), rect{});
		m_selected = 0;
		m_hover = -1;
	}

	void tab_strip::set_selected(int index)
	{
		if (index >= 0 && index < static_cast<int>(m_labels.size()))
		{
			m_selected = index;
		}
	}

	int tab_strip::measure_total_width(const std::vector<std::string>& labels, font& label_font, sprite& kit)
	{
		if (labels.empty())
		{
			return 0;
		}
		const int cap_w = kit.get_frame(ui_widgets::tab_n_left).logical_width() +
		                  kit.get_frame(ui_widgets::tab_n_right).logical_width();
		int total = 0;
		for (const std::string& label : labels)
		{
			total += label_font.measure_text(label) + tab_label_pad * 2 + cap_w + tab_gap;
		}
		return total - tab_gap; // no gap after the last tab
	}

	void tab_strip::layout(int left, int top, font& label_font, sprite& kit)
	{
		m_height = kit.get_frame(ui_widgets::tab_n_left).logical_height();
		const int cap_w =
			kit.get_frame(ui_widgets::tab_n_left).logical_width() + kit.get_frame(ui_widgets::tab_n_right).logical_width();
		m_rects.assign(m_labels.size(), rect{});
		int x = left;
		for (std::size_t i = 0; i < m_labels.size(); ++i)
		{
			const int tab_w = label_font.measure_text(m_labels[i]) + tab_label_pad * 2 + cap_w;
			m_rects[i] = rect{x, top, tab_w, m_height};
			x += tab_w + tab_gap;
		}
		m_total_width = (x - tab_gap) - left;
	}

	void tab_strip::render(renderer& target, sprite& kit, font& label_font) const
	{
		for (std::size_t i = 0; i < m_labels.size(); ++i)
		{
			std::size_t left_frame = ui_widgets::tab_n_left;
			std::size_t mid_frame = ui_widgets::tab_n_mid;
			std::size_t right_frame = ui_widgets::tab_n_right;
			if (static_cast<int>(i) == m_selected)
			{
				left_frame = ui_widgets::tab_s_left;
				mid_frame = ui_widgets::tab_s_mid;
				right_frame = ui_widgets::tab_s_right;
			}
			else if (static_cast<int>(i) == m_hover)
			{
				left_frame = ui_widgets::tab_h_left;
				mid_frame = ui_widgets::tab_h_mid;
				right_frame = ui_widgets::tab_h_right;
			}
			draw_three_slice_h(target, kit, left_frame, mid_frame, right_frame, m_rects[i]);

			const color ink = (static_cast<int>(i) == m_selected) ? ui_colors::gold_title : ui_colors::button_label;
			const int text_x = m_rects[i].x + (m_rects[i].width - label_font.measure_text(m_labels[i])) / 2;
			const int text_y = m_rects[i].y + (m_rects[i].height - label_font.get_line_height()) / 2;
			label_font.draw_text_shadowed(target, m_labels[i], text_x, text_y, ink, ui_colors::button_label_shadow);
		}
	}

	bool tab_strip::handle_event(const event& incoming)
	{
		if (incoming.type == event_type::mouse_move)
		{
			m_hover = -1;
			for (std::size_t i = 0; i < m_rects.size(); ++i)
			{
				if (m_rects[i].contains(incoming.x, incoming.y))
				{
					m_hover = static_cast<int>(i);
					break;
				}
			}
			return false;
		}
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
		{
			for (std::size_t i = 0; i < m_rects.size(); ++i)
			{
				if (m_rects[i].contains(incoming.x, incoming.y))
				{
					m_selected = static_cast<int>(i); // consume any tab click, even the active one
					return true;
				}
			}
		}
		return false;
	}

	// ------------------------------------------------------------------ dropdown

	void dropdown::set_options(std::vector<std::string> options)
	{
		m_options = std::move(options);
		m_selected = std::clamp(m_selected, 0, static_cast<int>(m_options.size()) - 1);
		if (m_options.empty())
		{
			m_selected = 0;
		}
		m_scroll = 0;
	}

	void dropdown::set_selected(int index)
	{
		if (index >= 0 && index < static_cast<int>(m_options.size()))
		{
			m_selected = index;
		}
	}

	std::string_view dropdown::selected_text() const
	{
		if (m_selected >= 0 && m_selected < static_cast<int>(m_options.size()))
		{
			return m_options[static_cast<std::size_t>(m_selected)];
		}
		return {};
	}

	int dropdown::visible_rows() const
	{
		const int rows = static_cast<int>(m_options.size());
		// fit within whichever side of the box has more room (the popup opens up or down to suit), then cap
		const int space = std::max(dropdown_view_h - (m_box.y + m_box.height), m_box.y);
		const int by_space = std::max(1, space / option_height);
		return std::min({rows, by_space, m_max_visible});
	}

	int dropdown::max_scroll() const
	{
		return std::max(0, static_cast<int>(m_options.size()) - visible_rows());
	}

	rect dropdown::popup_rect() const
	{
		const int h = visible_rows() * option_height;
		const int below = m_box.y + m_box.height;
		// open below the box when the list fits there, otherwise above it
		const int y = (dropdown_view_h - below >= h) ? below : std::max(0, m_box.y - h);
		return rect{m_box.x, y, m_box.width, h};
	}

	rect dropdown::option_rect(std::size_t index) const
	{
		const rect pr = popup_rect();
		const int row = static_cast<int>(index) - m_scroll; // shifted up by the scroll offset
		return rect{pr.x, pr.y + row * option_height, pr.width, option_height};
	}

	void dropdown::set_enabled(bool on)
	{
		m_enabled = on;
		if (!on)
		{
			m_open = false; // a disabled field can't stay open
		}
	}

	void dropdown::set_visible_count(int rows)
	{
		m_max_visible = std::max(1, rows);
	}

	void dropdown::render_closed(renderer& target, sprite& kit, font& label_font) const
	{
		static_cast<void>(kit);
		const int text_y = m_box.y + (m_box.height - label_font.get_line_height()) / 2;
		if (!m_enabled)
		{
			// grayed-out: muted text and no caret, so it reads as "not applicable here"
			draw_field_box(target, m_box, false);
			label_font.draw_text(target, selected_text(), m_box.x + field_text_pad, text_y, field_text_disabled);
			return;
		}
		draw_field_box(target, m_box, m_open);
		label_font.draw_text(target, selected_text(), m_box.x + field_text_pad, text_y, ui_colors::panel_body);
		draw_caret(target, m_box);
	}

	void dropdown::render_popup(renderer& target, sprite& kit, font& label_font) const
	{
		static_cast<void>(kit);
		if (!m_open)
		{
			return;
		}
		const rect pr = popup_rect();
		draw_field_box(target, pr, true);
		const int rows = static_cast<int>(m_options.size());
		const int visible = visible_rows();
		// only the visible window of options - each lands inside pr by construction, so no clip is needed
		for (int i = m_scroll; i < m_scroll + visible && i < rows; ++i)
		{
			const rect row = option_rect(static_cast<std::size_t>(i));
			if (i == m_hover)
			{
				target.fill_rect(rect{row.x + option_hover_inset, row.y, row.width - 2 * option_hover_inset,
				                      row.height},
				                 option_hover_fill);
			}
			const int text_y = row.y + (row.height - label_font.get_line_height()) / 2;
			const color ink = (i == m_selected) ? ui_colors::gold_title : ui_colors::panel_body;
			label_font.draw_text(target, m_options[static_cast<std::size_t>(i)], row.x + field_text_pad, text_y, ink);
		}
		// a thin scroll thumb on the right edge when the list is taller than the visible window
		if (rows > visible)
		{
			constexpr int track_w = 2;
			const int track_x = pr.x + pr.width - track_w - 1;
			const int thumb_h = std::max(popup_min_thumb_h, pr.height * visible / rows);
			const int thumb_y = pr.y + (max_scroll() > 0 ? (pr.height - thumb_h) * m_scroll / max_scroll() : 0);
			target.fill_rect(rect{track_x, pr.y, track_w, pr.height}, field_border);
			target.fill_rect(rect{track_x, thumb_y, track_w, thumb_h}, caret_color);
		}
	}

	bool dropdown::handle_event(const event& incoming, bool& changed)
	{
		changed = false;
		if (!m_enabled)
		{
			m_open = false;
			return false; // disabled: ignore all input
		}
		if (m_open)
		{
			const int rows = static_cast<int>(m_options.size());
			const int visible = visible_rows();
			if (incoming.type == event_type::mouse_wheel)
			{
				m_scroll = std::clamp(m_scroll - incoming.wheel, 0, max_scroll());
				return true;
			}
			if (incoming.type == event_type::mouse_move)
			{
				m_hover = -1;
				for (int i = m_scroll; i < m_scroll + visible && i < rows; ++i)
				{
					if (option_rect(static_cast<std::size_t>(i)).contains(incoming.x, incoming.y))
					{
						m_hover = i;
						break;
					}
				}
				return true;
			}
			if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
			{
				for (int i = m_scroll; i < m_scroll + visible && i < rows; ++i)
				{
					if (option_rect(static_cast<std::size_t>(i)).contains(incoming.x, incoming.y))
					{
						if (i != m_selected)
						{
							m_selected = i;
							changed = true;
						}
						m_open = false;
						return true;
					}
				}
				m_open = false; // a click anywhere else closes the list
				return true;
			}
			return incoming.type == event_type::mouse_button_up; // swallow the release that follows a pick
		}
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left &&
		    m_box.contains(incoming.x, incoming.y))
		{
			m_open = true;
			m_hover = m_selected;
			m_scroll = std::clamp(m_selected - visible_rows() / 2, 0, max_scroll()); // open near the selection
			return true;
		}
		return false;
	}

	// -------------------------------------------------------------------- toggle

	void toggle::render(renderer& target, sprite& kit, font& label_font, std::string_view label,
	                    const color& label_color) const
	{
		const auto box_frame = kit.get_frame(ui_widgets::checkbox_box);
		const int box_y = m_row.y + (m_row.height - box_frame.logical_height()) / 2;
		// default: [box] [label]. Right-aligned: [label] ............ [box], so the box shares the column
		// every other control's right edge sits in.
		const int box_x = m_box_right ? m_row.x + m_row.width - box_frame.logical_width() : m_row.x;
		const int text_x = m_box_right ? m_row.x : m_row.x + box_frame.logical_width() + checkbox_label_gap;
		kit.draw(target, ui_widgets::checkbox_box, box_x, box_y);
		if (m_value)
		{
			kit.draw(target, ui_widgets::checkbox_check, box_x, box_y);
		}
		if (m_hot)
		{
			// a faint ADDITIVE pass over the same art lifts it. Modulation could only ever darken, and the
			// kit has no baked hover frame for the checkbox the way the buttons and scrollbar thumb do.
			kit.draw_tinted_additive(target, ui_widgets::checkbox_box, box_x, box_y, checkbox_hover_lift);
			if (m_value)
			{
				kit.draw_tinted_additive(target, ui_widgets::checkbox_check, box_x, box_y, checkbox_hover_lift);
			}
		}
		const int text_y = m_row.y + (m_row.height - label_font.get_line_height()) / 2;
		label_font.draw_text_shadowed(target, label, text_x, text_y, label_color, ui_colors::text_shadow);
	}

	bool toggle::handle_event(const event& incoming, bool& changed)
	{
		changed = false;
		if (incoming.type == event_type::mouse_move)
		{
			// track the hover for the lit-box cue but never consume the move: the page's hover hints and every
			// later control in the routing order need the same stream.
			m_hot = m_row.contains(incoming.x, incoming.y);
			return false;
		}
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left &&
		    m_row.contains(incoming.x, incoming.y))
		{
			m_value = !m_value;
			changed = true;
			return true;
		}
		return false;
	}

} // namespace hb::client
