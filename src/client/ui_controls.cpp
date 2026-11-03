#include "ui_controls.h"

#include "ui_slots.h"
#include "content_box.h"
#include "font.h"
#include "sprite.h"
#include "ui_badges.h"
#include "ui_colors.h"
#include "ui_list_popup.h" // the dropdown's popup chrome
#include "ui_math.h"       // with_alpha (the fades)

#include "shared/game/day_cycle.h" // the time-of-day slider's phases

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <numbers>
#include <string_view>
#include <utility>

namespace hb::client
{
	namespace
	{
		// the tab sheet's normal-state caps: the strip's height and cap widths are read off them
		constexpr std::size_t tab_normal_left =
			ui_widgets::tab_frame(ui_widgets::tab_state::normal, ui_widgets::three_slice::left);
		constexpr std::size_t tab_normal_right =
			ui_widgets::tab_frame(ui_widgets::tab_state::normal, ui_widgets::three_slice::right);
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

	void scroll_view::shift_scroll(int delta)
	{
		set_target(m_scroll_target + delta);
		m_scroll_display = std::clamp(m_scroll_display + static_cast<float>(delta), 0.0f, static_cast<float>(max_scroll()));
	}

	void scroll_view::snap_to_top()
	{
		m_scroll_target = 0;
		m_scroll_display = 0.0f;
		m_dragging = false;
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
		const int reserve = overflowing() ? rail_reserve : 0;
		return rect{m_viewport.x, m_viewport.y, m_viewport.width - reserve, m_viewport.height};
	}

	rect scroll_view::rail_rect() const
	{
		// flush against the viewport's right edge (which the owner seats near the panel border)
		return rect{m_viewport.x + m_viewport.width - scrollbar_width, m_viewport.y, scrollbar_width,
		            m_viewport.height};
	}

	rect scroll_thumb_rect(const rect& track, int visible, int total, double offset, int min_length)
	{
		const int length = std::clamp(round_px(static_cast<double>(track.height) *
		                                                            static_cast<double>(visible) /
		                                                            static_cast<double>(std::max(1, total))),
		                              std::min(min_length, track.height), std::max(0, track.height));
		const int travel = std::max(0, track.height - length);
		const int scrollable = std::max(0, total - visible);
		const int along = scrollable > 0 ? round_px(static_cast<double>(travel) * offset /
		                                                                static_cast<double>(scrollable))
		                                 : 0;
		return rect{track.x, track.y + std::clamp(along, 0, travel), track.width, length};
	}

	void draw_scrubber(renderer& target, const rect& track, const scrubber_geometry& geometry, int visible, int total,
	                   double offset, const color& ink)
	{
		const rect thumb = scroll_thumb_rect(track, visible, total, offset, geometry.min_length);
		target.fill_rect(rect{track.x + geometry.clear, thumb.y, geometry.width, thumb.height}, ink);
	}

	void fill_fade(renderer& target, const rect& area, const color& ink, std::uint8_t peak_alpha, double strength,
	               fade_toward toward, int steps, fade_sample sample)
	{
		const bool horizontal = toward == fade_toward::left || toward == fade_toward::right;
		const int span = horizontal ? area.width : area.height;
		if (steps <= 0 || span <= 0 || area.width <= 0 || area.height <= 0)
		{
			return;
		}
		// band 0 sits on the strong edge; toward right/down that is the left/top edge
		const bool from_start = toward == fade_toward::right || toward == fade_toward::down;
		constexpr double band_centre_offset = 0.5;
		const double offset = sample == fade_sample::band_centre ? band_centre_offset : 0.0;
		for (int step = 0; step < steps; ++step)
		{
			const int near_edge = span * step / steps;
			const int far_edge = span * (step + 1) / steps;
			if (far_edge <= near_edge)
			{
				continue;
			}
			const double falloff = 1.0 - (static_cast<double>(step) + offset) / static_cast<double>(steps);
			const int start = from_start ? near_edge : span - far_edge;
			const int length = far_edge - near_edge;
			const rect band = horizontal ? rect{area.x + start, area.y, length, area.height}
			                             : rect{area.x, area.y + start, area.width, length};
			target.fill_rect(band, with_alpha_value(ink, scaled_alpha(peak_alpha, falloff * strength)));
		}
	}

	rect scroll_view::thumb_rect() const
	{
		constexpr int scrollbar_min_thumb = 18;

		const rect rail = rail_rect();
		if (m_content_height <= 0)
		{
			return rail;
		}
		return scroll_thumb_rect(rail, m_viewport.height, m_content_height, m_scroll_display, scrollbar_min_thumb);
	}

	void scroll_view::update(double step_seconds)
	{
		constexpr float scroll_ease_speed = 16.0f; // exponential ease rate for smooth wheel/page scrolling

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

	void scroll_view::end(renderer& target, sprite& scrollbar_sheet) const
	{
		target.pop_clip();
		if (!overflowing())
		{
			return;
		}
		draw_edge_scrims(target); // under the scrollbar, so the rail never darkens
		draw_nine_slice(target, scrollbar_sheet, rail_frames, rail_rect());
		draw_nine_slice(target, scrollbar_sheet, m_thumb_hot ? thumb_active_frames : thumb_normal_frames, thumb_rect());
	}

	void scroll_view::draw_edge_scrims(renderer& target) const
	{
		const rect area = content_rect();
		const int height = std::min(scrim_height_pixels, area.height / 2); // a short viewport keeps a clear middle
		if (height <= 0 || area.width <= 0)
		{
			return;
		}
		// each edge's strength follows how much lies beyond it, so the scrim fades in and out as the list scrolls
		const double above = static_cast<double>(m_scroll_display);
		const double below = static_cast<double>(max_scroll()) - above;
		const double top_strength = std::clamp(above / scrim_height_pixels, 0.0, 1.0);
		const double bottom_strength = std::clamp(below / scrim_height_pixels, 0.0, 1.0);
		// strongest on the edge row, clear at the inner end
		const color ink = ui_colors::scroll_edge_scrim;
		if (top_strength > 0.0)
		{
			fill_fade(target, rect{area.x, area.y, area.width, height}, ink, scrim_max_alpha, top_strength,
			          fade_toward::down, height, fade_sample::band_centre);
		}
		if (bottom_strength > 0.0)
		{
			fill_fade(target, rect{area.x, area.y + area.height - height, area.width, height}, ink, scrim_max_alpha,
			          bottom_strength, fade_toward::up, height, fade_sample::band_centre);
		}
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
		constexpr int wheel_step = 36; // pixels scrolled per wheel notch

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

	namespace
	{
		// How high a sky body stands at `time01`: 0 on the horizon to 1 at its peak, one sine hump per phase (the
		// sun's over the day, the moon's over the night, so noon and midnight are the peaks).
		[[nodiscard]] double sky_altitude(double time01)
		{
			namespace day = hb::shared::game;
			if (day::is_day_phase(time01))
			{
				return std::sin(std::numbers::pi * (time01 - day::day_phase_start) / day::day_phase_span);
			}
			const double into_night =
				time01 >= day::day_phase_end ? time01 - day::day_phase_end : time01 + (1.0 - day::day_phase_end);
			return std::sin(std::numbers::pi * into_night / day::night_phase_span);
		}
	} // namespace

	void slider::set_range(float min_value, float max_value, float step)
	{
		m_min = min_value;
		m_max = max_value;
		m_step = step > 0.0f ? step : 1.0f;
		m_readout_step = -1;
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

	void slider::set_step_readouts(std::vector<std::string> readouts)
	{
		m_step_readouts = std::move(readouts);
		m_readout_step = -1;
	}

	void slider::set_readout_format(readout_format format)
	{
		m_format = format;
		m_readout_step = -1;
	}

	void slider::set_readout_decimals(int places)
	{
		m_readout_decimals = places;
		m_readout_step = -1;
	}

	std::string slider::formatted(float value) const
	{
		if (m_format != nullptr)
		{
			return m_format(value);
		}
		if (m_readout_decimals >= 0)
		{
			return std::format("{:.{}f}", value, m_readout_decimals);
		}
		return {};
	}

	void slider::set_enabled(bool on)
	{
		m_enabled = on;
		if (!on)
		{
			cancel_press();
		}
	}

	void slider::fit_readout(font& label_font)
	{
		int widest = 0;
		if (!m_step_readouts.empty())
		{
			for (const std::string& readout : m_step_readouts)
			{
				widest = std::max(widest, label_font.measure_text(readout));
			}
		}
		else if (m_format != nullptr || m_readout_decimals >= 0)
		{
			const int steps = step_count();
			for (int index = 0; index < steps; ++index)
			{
				widest = std::max(widest, label_font.measure_text(formatted(m_min + static_cast<float>(index) * m_step)));
			}
		}
		m_readout_width = widest;
	}

	int slider::natural_width(int min_track_w) const
	{
		const int readout_w = m_readout_width > 0 ? m_readout_width : default_readout_w;
		return std::max(min_track_w, slider_thumb_w * 2) + readout_gap + readout_w;
	}

	int slider::step_index() const
	{
		const int index = static_cast<int>((m_value - m_min) / m_step + 0.5f);
		return std::clamp(index, 0, step_count() - 1);
	}

	double slider::fraction_of(double value) const
	{
		const double span = static_cast<double>(m_max) - static_cast<double>(m_min);
		return span > 0.0 ? std::clamp((value - static_cast<double>(m_min)) / span, 0.0, 1.0) : 0.0;
	}

	rect slider::track_rect() const
	{
		// the track (a rail, or the sky's well) with the readout column reserved on the right of the bounds
		const int readout_w = m_readout_width > 0 ? m_readout_width : default_readout_w;
		const int track_w = std::max(slider_thumb_w * 2, m_box.width - readout_w - readout_gap);
		return rect{m_box.x, m_box.y, track_w, m_box.height};
	}

	std::pair<int, int> slider::thumb_travel() const
	{
		const rect track = track_rect();
		if (m_look == slider_look::sky)
		{
			// a disc (and the moon's cut) at either end never crosses the well's border
			return {track.x + sky_edge_inset, track.x + track.width - well_border_px - sky_edge_inset};
		}
		return {track.x + slider_thumb_w / 2, track.x + track.width - slider_thumb_w / 2};
	}

	rect slider::thumb_rect() const
	{
		if (m_look == slider_look::sky)
		{
			const double time = m_value;
			return rect{sky_x(time) - sky_body_d / 2, sky_y(time) - sky_body_d / 2, sky_body_d, sky_body_d};
		}
		constexpr int slider_thumb_h = 18; // knob height

		const rect track = track_rect();
		const auto [left, right] = thumb_travel();
		const int x = left - slider_thumb_w / 2 + static_cast<int>(fraction_of(m_value) * (right - left) + 0.5);
		const int y = track.y + (track.height - slider_thumb_h) / 2;
		return rect{x, y, slider_thumb_w, slider_thumb_h};
	}

	const std::string& slider::readout_text() const
	{
		const int index = step_index();
		if (index == m_readout_step)
		{
			return m_readout;
		}
		m_readout_step = index;
		const std::size_t at = static_cast<std::size_t>(index);
		if (at < m_step_readouts.size())
		{
			m_readout = m_step_readouts[at];
		}
		else if (m_format != nullptr || m_readout_decimals >= 0)
		{
			m_readout = formatted(m_value);
		}
		else
		{
			m_readout = std::to_string(static_cast<int>(m_value * percent_scale + 0.5f)) + "%";
		}
		return m_readout;
	}

	void slider::render(renderer& target, sprite& scrollbar_sheet, font& label_font) const
	{
		const color ink = m_enabled ? ui_colors::panel_body : ui_colors::checkbox_ink_disabled;
		const std::string& text = readout_text();
		const int text_y = m_box.y + (m_box.height - label_font.get_line_height()) / 2;
		if (m_look == slider_look::sky)
		{
			render_sky(target);
			// left-aligned in the measured column, so the digits do not jitter as they change
			label_font.draw_text(target, text, m_box.x + m_box.width - m_readout_width, text_y, ink);
			return;
		}
		constexpr int slider_rail_h = 8; // rail thickness (matches the scrollbar rail)

		const rect track = track_rect();
		// the rail: a thin horizontal 9-slice bar, vertically centred in the track band
		const rect rail{track.x, track.y + (track.height - slider_rail_h) / 2, track.width, slider_rail_h};
		draw_nine_slice(target, scrollbar_sheet, rail_frames, rail);
		// the draggable knob (lit while hovered or dragged)
		draw_nine_slice(target, scrollbar_sheet, m_hot ? thumb_active_frames : thumb_normal_frames, thumb_rect());
		// the value readout (e.g. "75%"), right-aligned in the reserved area
		label_font.draw_text(target, text, m_box.x + m_box.width - label_font.measure_text(text), text_y, ink);
	}

	int slider::sky_horizon_y() const
	{
		const rect track = track_rect();
		return track.y + track.height - well_border_px - sky_ground_h - 1;
	}

	int slider::sky_x(double value) const
	{
		const auto [left, right] = thumb_travel();
		return left + static_cast<int>(std::lround(fraction_of(value) * static_cast<double>(right - left)));
	}

	int slider::sky_y(double time01) const
	{
		// the peak keeps the sun's whole glow inside the well
		const int peak = track_rect().y + well_border_px + sky_halo_d / 2;
		const int rise = sky_horizon_y() - peak;
		return sky_horizon_y() - static_cast<int>(std::lround(sky_altitude(time01) * static_cast<double>(rise)));
	}

	void slider::render_sky(renderer& target) const
	{
		const double dim = m_enabled ? 1.0 : sky_disabled_dim;
		const rect track = track_rect();
		const int inner_x = track.x + well_border_px;
		const int inner_w = track.width - 2 * well_border_px;
		const int inner_top = track.y + well_border_px;
		const int horizon = sky_horizon_y();
		draw_field_box(target, track, m_enabled && (m_over_track || m_dragging), ui_colors::dropdown_field_fill);
		// the daylight band, sunrise to sunset, above the horizon
		const int dawn_x = sky_x(hb::shared::game::day_phase_start);
		const int dusk_x = sky_x(hb::shared::game::day_phase_end);
		target.fill_rect(rect{dawn_x, inner_top, dusk_x - dawn_x, horizon - inner_top},
		                 with_alpha(ui_colors::sky_day_wash, dim));
		// the dotted path both bodies ride
		const auto [left, right] = thumb_travel();
		for (int x = left; x <= right && right > left; x += sky_path_dot_spacing)
		{
			const double along = static_cast<double>(x - left) / static_cast<double>(right - left);
			const int y = sky_y(m_min + along * (static_cast<double>(m_max) - static_cast<double>(m_min)));
			if (y < horizon)
			{
				target.fill_rect(rect{x, y, 1, 1}, with_alpha(ui_colors::sky_path, dim));
			}
		}
		draw_sky_body(target, dim);
		// the ground below the horizon hides the lower half of a rising or setting body, so it sinks
		const int ground_bottom = track.y + track.height - well_border_px;
		target.fill_rect(rect{inner_x, horizon + 1, inner_w, ground_bottom - horizon - 1}, ui_colors::sky_ground);
		target.fill_rect(rect{inner_x, horizon, inner_w, 1}, with_alpha(ui_colors::sky_horizon, dim));
	}

	void slider::draw_sky_body(renderer& target, double dim) const
	{
		const double time = m_value;
		const double altitude = sky_altitude(time);
		const double strength = (sky_min_body_strength + (1.0 - sky_min_body_strength) * altitude) * dim;
		const rect disc = thumb_rect();
		const int centre_x = disc.x + sky_body_d / 2;
		const int centre_y = disc.y + sky_body_d / 2;
		if (hb::shared::game::is_day_phase(time))
		{
			// a two-step glow that swells toward noon, then the disc warming from horizon orange to noon gold
			constexpr int halo_inner_d = (sky_halo_d + sky_body_d) / 2;
			const color halo = with_alpha(ui_colors::sky_sun_halo, altitude * dim);
			fill_rounded_rect(target, rect{centre_x - sky_halo_d / 2, centre_y - sky_halo_d / 2, sky_halo_d, sky_halo_d},
			                  ui_corner_radius_round, halo);
			fill_rounded_rect(target,
			                  rect{centre_x - halo_inner_d / 2, centre_y - halo_inner_d / 2, halo_inner_d, halo_inner_d},
			                  ui_corner_radius_round, halo);
			const color core = ui_colors::mix_color(ui_colors::sky_sun_low, ui_colors::sky_sun_high, altitude);
			fill_rounded_rect(target, disc, ui_corner_radius_round, with_alpha(core, strength));
		}
		else
		{
			// a crescent: the disc, then the well's own colour over its right side
			fill_rounded_rect(target, disc, ui_corner_radius_round, with_alpha(ui_colors::sky_moon, strength));
			fill_rounded_rect(target, rect{disc.x + sky_moon_shade_dx, disc.y, sky_body_d, sky_body_d},
			                  ui_corner_radius_round, with_alpha(ui_colors::sky_moon_shade, strength));
		}
		if (m_enabled && (m_hot || m_dragging))
		{
			constexpr int ring_gap = 1; // the hover ring sits one pixel off the disc
			stroke_rounded_rect(target,
			                    rect{disc.x - ring_gap, disc.y - ring_gap, sky_body_d + 2 * ring_gap,
			                         sky_body_d + 2 * ring_gap},
			                    ui_corner_radius_round, ui_colors::sky_body_ring_hot);
		}
	}

	float slider::value_at(int mouse_x) const
	{
		const auto [left, right] = thumb_travel();
		if (right <= left)
		{
			return m_min;
		}
		// map the thumb CENTRE under the mouse, then snap to the nearest step
		const float fraction =
			std::clamp(static_cast<float>(mouse_x - left) / static_cast<float>(right - left), 0.0f, 1.0f);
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
		if (!m_enabled)
		{
			return false;
		}
		switch (incoming.type)
		{
		case event_type::mouse_button_down:
			return handle_press(incoming, changed);
		case event_type::mouse_move:
			return handle_move(incoming, changed);
		case event_type::mouse_button_up:
			return end_drag();
		case event_type::key_down:
			return handle_key(incoming, changed);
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
		m_over_track = track_rect().contains(incoming.x, incoming.y);
		return false;
	}

	bool slider::handle_key(const event& incoming, bool& changed)
	{
		if (m_key_step <= 0 || !m_over_track || (incoming.key != key_code::left && incoming.key != key_code::right))
		{
			return false;
		}
		const int step = incoming.key == key_code::left ? -m_key_step : m_key_step;
		const int index = std::clamp(step_index() + step, 0, step_count() - 1);
		const float previous = m_value;
		set_value(m_min + static_cast<float>(index) * m_step);
		if (m_value != previous)
		{
			changed = true;
		}
		return true;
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
		m_badges.assign(m_labels.size(), 0);
		m_badge_texts.assign(m_labels.size(), std::string{});
		m_pulses.assign(m_labels.size(), 0.0);
		m_measured.reset();
		m_selected = 0;
		m_hover = -1;
		m_first = 0;
		m_shown = 0;
		m_follow_selected = false;
		m_strip = rect{};
		m_arrows.place(rect{}, rect{});
	}

	void tab_strip::set_badge(std::size_t index, int count)
	{
		if (index < m_badges.size())
		{
			m_badges[index] = std::max(0, count);
			std::string text = unread_badge_text(m_badges[index]);
			if (text != m_badge_texts[index])
			{
				m_badge_texts[index] = std::move(text);
				m_measured.reset();
			}
		}
	}

	void tab_strip::set_pulse(std::size_t index, double amount)
	{
		if (index < m_pulses.size())
		{
			m_pulses[index] = std::clamp(amount, 0.0, 1.0);
		}
	}

	int tab_strip::run_width(std::size_t index, font& label_font) const
	{
		const int label_w = label_font.measure_text(m_labels[index]);
		const int badge_w = measure_unread_badge(label_font, m_badge_texts[index]).width;
		return badge_w > 0 ? label_w + tab_badge_gap + badge_w : label_w;
	}

	void tab_strip::measure_runs(font& label_font)
	{
		if (m_measured.current(label_font))
		{
			return;
		}
		m_measured.take(label_font);
		m_label_widths.resize(m_labels.size());
		m_run_widths.resize(m_labels.size());
		for (std::size_t i = 0; i < m_labels.size(); ++i)
		{
			m_label_widths[i] = label_font.measure_text(m_labels[i]);
			m_run_widths[i] = run_width(i, label_font);
		}
	}

	void tab_strip::set_selected(int index)
	{
		if (index >= 0 && index < static_cast<int>(m_labels.size()))
		{
			m_selected = index;
			m_follow_selected = true; // the next layout scrolls it into view when it is out of the viewport
		}
	}

	int tab_strip::measure_total_width(const std::vector<std::string>& labels, font& label_font, sprite& tab_sheet)
	{
		if (labels.empty())
		{
			return 0;
		}
		const int cap_w = tab_sheet.get_frame(tab_normal_left).logical_width() +
		                  tab_sheet.get_frame(tab_normal_right).logical_width();
		int total = 0;
		for (const std::string& label : labels)
		{
			total += label_font.measure_text(label) + tab_label_pad * 2 + cap_w + tab_gap; // the natural (tight default) width
		}
		return total - tab_gap; // no gap after the last tab
	}

	void tab_strip::layout(int left, int top, int available_width, font& label_font, sprite& tab_sheet)
	{
		m_height = tab_sheet.get_frame(tab_normal_left).logical_height();
		const int cap_w =
			tab_sheet.get_frame(tab_normal_left).logical_width() + tab_sheet.get_frame(tab_normal_right).logical_width();
		m_rects.assign(m_labels.size(), rect{});
		measure_runs(label_font);
		const int count = static_cast<int>(m_labels.size());
		int width = available_width;
#ifdef DEF_CLAUDE_TESTING
		if (s_forced_width_cap.has_value())
		{
			width = std::min(width, *s_forced_width_cap);
		}
#endif
		int natural = std::max(0, count - 1) * tab_gap;
		for (int i = 0; i < count; ++i)
		{
			natural += tab_width(static_cast<std::size_t>(i), cap_w);
		}

		// everything fits: the tabs run left to right, no arrows
		if (natural <= width)
		{
			int x = left;
			for (int i = 0; i < count; ++i)
			{
				const int tab_w = tab_width(static_cast<std::size_t>(i), cap_w);
				m_rects[static_cast<std::size_t>(i)] = rect{x, top, tab_w, m_height};
				x += tab_w + tab_gap;
			}
			m_first = 0;
			m_shown = count;
			m_hidden_before = 0;
			m_hidden_after = 0;
			m_total_width = natural;
			m_strip = rect{left, top, natural, m_height};
			m_arrows.place(rect{}, rect{});
			m_follow_selected = false;
			return;
		}

		// overflow: an arrow at each end (the space is kept even when one is hidden, so the tabs do not jump), whole
		// tabs between them
		const int arrow = m_height;
		const int viewport = width - 2 * (arrow + arrow_gap);
		int max_first = 0; // the furthest the row slides: the last tab sits at the viewport's end
		while (max_first + fit_count(max_first, viewport, cap_w) < count)
		{
			++max_first;
		}
		if (m_follow_selected)
		{
			m_follow_selected = false;
			m_first = std::min(m_first, m_selected);
			while (m_selected >= m_first + fit_count(m_first, viewport, cap_w))
			{
				++m_first;
			}
		}
		m_first = std::clamp(m_first, 0, max_first);
		m_shown = fit_count(m_first, viewport, cap_w);

		int used = 0;
		for (int i = m_first; i < m_first + m_shown; ++i)
		{
			used += (i > m_first ? tab_gap : 0) + tab_width(static_cast<std::size_t>(i), cap_w);
		}
		// the shown tabs sit centred between the arrows (user, 2026-10-30)
		int x = left + arrow + arrow_gap + std::max(0, viewport - used) / 2;
		for (int i = m_first; i < m_first + m_shown; ++i)
		{
			const int tab_w = tab_width(static_cast<std::size_t>(i), cap_w);
			m_rects[static_cast<std::size_t>(i)] = rect{x, top, tab_w, m_height};
			x += tab_w + tab_gap;
		}
		m_hidden_before = hidden_badges(0, m_first);
		m_hidden_after = hidden_badges(m_first + m_shown, count);
		const bool more_before = m_first > 0;
		const bool more_after = m_first + m_shown < count;
		m_arrows.place(more_before ? rect{left, top, arrow, arrow} : rect{},
		               more_after ? rect{left + width - arrow, top, arrow, arrow} : rect{});
		m_total_width = width;
		m_strip = rect{left, top, width, m_height};
	}

	int tab_strip::fit_count(int first, int width, int cap_w) const
	{
		int used = 0;
		int shown = 0;
		for (int i = first; i < static_cast<int>(m_labels.size()); ++i)
		{
			const int next = used + (shown > 0 ? tab_gap : 0) + tab_width(static_cast<std::size_t>(i), cap_w);
			if (shown > 0 && next > width)
			{
				break; // a tab that does not fit whole stays out
			}
			used = next;
			++shown;
		}
		return shown;
	}

	int tab_strip::hidden_badges(int from, int to) const
	{
		int total = 0;
		for (int i = from; i < to; ++i)
		{
			total += m_badges[static_cast<std::size_t>(i)];
		}
		return total;
	}

	void tab_strip::slide(int direction)
	{
		m_first = std::max(0, m_first + direction); // layout() clamps the far end
	}

	void tab_strip::render(renderer& target, sprite& tab_sheet, sprite& steppers, font& label_font) const
	{
		const bool measured = m_measured.current(label_font); // layout() measured in this face's bake
		for (std::size_t i = 0; i < m_labels.size(); ++i)
		{
			if (m_rects[i].width <= 0)
			{
				continue; // scrolled out of the viewport
			}
			ui_widgets::tab_state state = ui_widgets::tab_state::normal;
			if (static_cast<int>(i) == m_selected)
			{
				state = ui_widgets::tab_state::selected;
			}
			else if (static_cast<int>(i) == m_hover)
			{
				state = ui_widgets::tab_state::hover;
			}
			draw_three_slice_h(target, tab_sheet, ui_widgets::tab_frame(state, ui_widgets::three_slice::left),
			                   ui_widgets::tab_frame(state, ui_widgets::three_slice::mid),
			                   ui_widgets::tab_frame(state, ui_widgets::three_slice::right), m_rects[i]);

			const color base_ink = (static_cast<int>(i) == m_selected) ? ui_colors::gold_title : ui_colors::button_label;
			const color ink = m_pulses[i] > 0.0 ? ui_colors::mix_color(base_ink, ui_colors::level_up_glow, m_pulses[i])
			                                    : base_ink;
			const int run_w = measured ? m_run_widths[i] : run_width(i, label_font);
			const int label_w = measured ? m_label_widths[i] : label_font.measure_text(m_labels[i]);
			const int text_x = m_rects[i].x + (m_rects[i].width - run_w) / 2;
			const int text_y = m_rects[i].y + (m_rects[i].height - label_font.get_line_height()) / 2;
			label_font.draw_text_shadowed(target, m_labels[i], text_x, text_y, ink, ui_colors::button_label_shadow);
			draw_unread_badge(target, label_font, m_badge_texts[i],
			                  text_x + label_w + tab_badge_gap, text_y);
		}

		// the overflow arrows, each with a badge when unread tabs wait beyond it
		m_arrows.render(target, steppers);
		const auto draw_hidden_badge = [&](const rect& arrow, int unread)
		{
			if (arrow.width > 0 && unread > 0)
			{
				const badge_size size = measure_unread_badge(label_font, unread);
				draw_unread_badge(target, label_font, unread, arrow.x + arrow.width - size.width + arrow_badge_inset,
				                  arrow.y - arrow_badge_inset);
			}
		};
		draw_hidden_badge(m_arrows.decrement_bounds(), m_hidden_before);
		draw_hidden_badge(m_arrows.increment_bounds(), m_hidden_after);
	}

	bool tab_strip::handle_event(const event& incoming)
	{
		if (incoming.type == event_type::mouse_wheel)
		{
			// one notch over the row slides the viewport one tab (up = toward the first tab)
			if (m_first + m_shown >= static_cast<int>(m_labels.size()) && m_first == 0)
			{
				return false; // nothing hidden
			}
			if (incoming.wheel == 0 || !m_strip.contains(incoming.x, incoming.y))
			{
				return false;
			}
			slide(incoming.wheel > 0 ? -1 : 1);
			m_hover = -1; // the tabs moved under the cursor
			return true;
		}
		if (incoming.type == event_type::mouse_move)
		{
			m_hover = -1; // recomputed below; an arrow taking the move must not leave a tab lit
		}
		stepper_step fired;
		const bool arrow_taken = m_arrows.handle_event(incoming, fired);
		if (fired.direction != 0)
		{
			slide(fired.direction);
			m_hover = -1; // the tabs moved under the cursor
		}
		if (arrow_taken)
		{
			return true;
		}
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

	void draw_field_box(renderer& target, const rect& box, bool hot, const color& fill)
	{
		target.fill_rect(box, fill);
		const color border = hot ? ui_colors::form_field_border_hot : ui_colors::form_field_border;
		target.fill_rect(rect{box.x, box.y, box.width, 1}, border);
		target.fill_rect(rect{box.x, box.y + box.height - 1, box.width, 1}, border);
		target.fill_rect(rect{box.x, box.y, 1, box.height}, border);
		target.fill_rect(rect{box.x + box.width - 1, box.y, 1, box.height}, border);
	}

	// a small downward caret (filled triangle), right-aligned and vertically centred in `box`
	void dropdown::draw_caret(renderer& target, const rect& box)
	{
		const int cx = box.x + box.width - field_text_pad - caret_w;
		const int cy = box.y + (box.height - caret_h) / 2;
		for (int row = 0; row < caret_h; ++row)
		{
			const int row_w = caret_w - row * 2;
			if (row_w <= 0)
			{
				break;
			}
			target.fill_rect(rect{cx + row, cy + row, row_w, 1}, ui_colors::dropdown_caret);
		}
	}

	int dropdown::natural_width(font& label_font) const
	{
		int widest = 0;
		for (const std::string& option : m_options)
		{
			widest = std::max(widest, label_font.measure_text(option));
		}
		return field_text_pad + widest + caret_text_gap + caret_w + field_text_pad;
	}

	void dropdown::set_options(std::vector<std::string> options)
	{
		m_options = std::move(options);
		// an empty list has no upper bound to clamp to (clamp's low must not pass its high)
		m_selected = m_options.empty() ? 0 : std::clamp(m_selected, 0, static_cast<int>(m_options.size()) - 1);
		m_list.scroll_to_top();
		sync_list();
	}

	void dropdown::set_bounds(const rect& box)
	{
		m_box = box;
		sync_list();
	}

	void dropdown::sync_list()
	{
		const rect pr = popup_rect();
		m_list.set_uniform(static_cast<int>(m_options.size()), option_height);
		m_list.set_view_height(pr.height);
		m_list.place(pr, pr);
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
		const int space = std::max(native_height - (m_box.y + m_box.height), m_box.y);
		const int by_space = std::max(1, space / option_height);
		return std::min({rows, by_space, m_max_visible});
	}

	rect dropdown::popup_rect() const
	{
		const int h = visible_rows() * option_height;
		const int below = m_box.y + m_box.height;
		// open below the box when the list fits there, otherwise above it
		const int y = (native_height - below >= h) ? below : std::max(0, m_box.y - h);
		return rect{m_box.x, y, m_box.width, h};
	}

	rect dropdown::option_rect(std::size_t index) const
	{
		const rect pr = popup_rect();
		return rect{pr.x, m_list.row_y(static_cast<int>(index)), pr.width, option_height};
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
		sync_list();
	}

	void dropdown::render_closed(renderer& target, font& label_font) const
	{
		const int text_y = m_box.y + (m_box.height - label_font.get_line_height()) / 2;
		if (!m_enabled)
		{
			// grayed-out: muted text and no caret, so it reads as "not applicable here"
			draw_field_box(target, m_box, false, ui_colors::dropdown_field_fill);
			label_font.draw_text(target, selected_text(), m_box.x + field_text_pad, text_y, ui_colors::field_text_disabled);
			return;
		}
		draw_field_box(target, m_box, m_open, ui_colors::dropdown_field_fill);
		label_font.draw_text(target, selected_text(), m_box.x + field_text_pad, text_y, ui_colors::panel_body);
		draw_caret(target, m_box);
	}

	void dropdown::render_popup(renderer& target, font& label_font) const
	{
		if (!m_open)
		{
			return;
		}
		// HB-0618: the kit list popup's chrome (the emoji picker's and the command palette's): square where it meets the
		// box, rounded beyond, the hovered row washed, the scrollbar on the right when the list is longer than the window
		const rect pr = popup_rect();
		const list_popup_direction direction = pr.y >= m_box.y + m_box.height ? list_popup_direction::down
		                                                                      : list_popup_direction::up;
		draw_list_popup_panel(target, pr, direction, ui_colors::dropdown_popup_fill);
		const list_popup_metrics metrics{};
		const int rows = static_cast<int>(m_options.size());
		const int visible = visible_rows();
		// only the visible window of options - each lands inside pr by construction, so no clip is needed
		const int first = first_visible();
		for (int i = first; i < first + visible && i < rows; ++i)
		{
			const rect row = option_rect(static_cast<std::size_t>(i));
			if (i == m_hover)
			{
				draw_list_popup_selection(target, metrics, pr, row.y, row.height);
			}
			const int text_y = row.y + (row.height - label_font.get_line_height()) / 2;
			const color ink = (i == m_selected) ? ui_colors::gold_title : ui_colors::panel_body;
			label_font.draw_text(target, m_options[static_cast<std::size_t>(i)], row.x + field_text_pad, text_y, ink);
		}
		if (rows > visible)
		{
			const rect track = list_popup_track(metrics, pr, pr.height - 2 * metrics.pad_y);
			draw_list_popup_scrollbar(target, metrics, track, visible, rows, first);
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
			sync_list(); // the owner may have moved the box since the list was placed
			if (incoming.type == event_type::mouse_wheel)
			{
				m_list.scroll_by(-incoming.wheel * option_height); // a notch is one option, wherever the pointer is
				return true;
			}
			if (incoming.type == event_type::mouse_move)
			{
				m_hover = m_list.row_at(incoming.x, incoming.y);
				return true;
			}
			if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
			{
				if (const int picked = m_list.row_at(incoming.x, incoming.y); picked >= 0 && picked != m_selected)
				{
					m_selected = picked;
					changed = true;
				}
				m_open = false; // a pick, or a click anywhere else, closes the list
				return true;
			}
			return incoming.type == event_type::mouse_button_up; // swallow the release that follows a pick
		}
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left &&
		    m_box.contains(incoming.x, incoming.y))
		{
			m_open = true;
			m_hover = m_selected;
			sync_list();
			m_list.scroll_to((m_selected - visible_rows() / 2) * option_height); // open near the selection
			return true;
		}
		return false;
	}

	// -------------------------------------------------------------------- toggle

	void segmented_control::set_options(std::vector<std::string> options)
	{
		m_options = std::move(options);
		m_label_widths.clear();
		m_shares.clear();
		set_selected(m_selected);
	}

	void segmented_control::set_selected(int index)
	{
		m_selected = m_options.empty() ? 0 : std::clamp(index, 0, static_cast<int>(m_options.size()) - 1);
	}

	std::string_view segmented_control::selected_text() const
	{
		if (m_options.empty())
		{
			return {};
		}
		return m_options[static_cast<std::size_t>(m_selected)];
	}

	void segmented_control::measure(font& label_font)
	{
		m_label_widths.clear();
		for (const std::string& option : m_options)
		{
			m_label_widths.push_back(label_font.measure_text(option));
		}
	}

	int segmented_control::natural_width() const
	{
		int width = 0;
		for (const int label : m_label_widths)
		{
			width += label + segment_label_pad * 2;
		}
		return width;
	}

	rect segmented_control::segment_rect(std::size_t index) const
	{
		if (index >= m_options.size() || m_box.width <= 0)
		{
			return rect{};
		}
		// each segment's share of the bounds follows its label (equal shares before measure), or the selection when
		// selected_wide; the last one takes what rounding leaves, so the segments always tile the bounds exactly
		const bool measured = m_label_widths.size() == m_options.size();
		const auto share_of = [&](std::size_t i)
		{
			if (m_widths == segment_widths::selected_wide)
			{
				return m_shares.size() == m_options.size() ? static_cast<double>(m_shares[i]) : target_share(i);
			}
			return measured ? static_cast<double>(m_label_widths[i] + segment_label_pad * 2) : 1.0;
		};
		double total = 0.0;
		for (std::size_t i = 0; i < m_options.size(); ++i)
		{
			total += share_of(i);
		}
		double along = 0.0;
		for (std::size_t i = 0; i < index; ++i)
		{
			along += share_of(i);
		}
		const auto edge_at = [&](double weight)
		{
			return m_box.x + round_px(static_cast<double>(m_box.width) * weight / total);
		};
		const int x = edge_at(along);
		const bool last = index + 1 == m_options.size();
		const int right = last ? m_box.x + m_box.width : edge_at(along + share_of(index));
		return rect{x, m_box.y, right - x, m_box.height};
	}

	double segmented_control::target_share(std::size_t index) const
	{
		return static_cast<int>(index) == m_selected ? selected_share : unselected_share;
	}

	void segmented_control::update(double step_seconds)
	{
		constexpr float share_ease_speed = 14.0f; // exponential ease rate of the slide after a pick
		constexpr float share_settle = 0.001f;    // close enough to snap the last sliver

		if (m_widths != segment_widths::selected_wide)
		{
			return;
		}
		if (m_shares.size() != m_options.size())
		{
			// first frame (or new options): seat the shares without a slide
			m_shares.clear();
			for (std::size_t i = 0; i < m_options.size(); ++i)
			{
				m_shares.push_back(static_cast<float>(target_share(i)));
			}
			return;
		}
		const float blend = std::min(1.0f, static_cast<float>(step_seconds) * share_ease_speed);
		for (std::size_t i = 0; i < m_shares.size(); ++i)
		{
			const float goal = static_cast<float>(target_share(i));
			m_shares[i] += (goal - m_shares[i]) * blend;
			if (std::abs(goal - m_shares[i]) < share_settle)
			{
				m_shares[i] = goal;
			}
		}
	}

	void segmented_control::render(renderer& target, font& label_font) const
	{
		draw_field_box(target, m_box, m_hover >= 0, ui_colors::dropdown_field_fill);
		const int text_y = m_box.y + (m_box.height - label_font.get_line_height()) / 2;
		for (std::size_t i = 0; i < m_options.size(); ++i)
		{
			const rect segment = segment_rect(i);
			// fills stay inside the 1px frame, so the border reads unbroken around the whole control
			const rect inner{segment.x + divider_width, segment.y + divider_width, segment.width - divider_width,
			                 segment.height - divider_width * 2};
			const bool picked = static_cast<int>(i) == m_selected;
			if (picked)
			{
				target.fill_rect(inner, ui_colors::segment_selected_fill);
			}
			else if (static_cast<int>(i) == m_hover)
			{
				target.fill_rect(inner, ui_colors::form_option_hover);
			}
			if (i > 0)
			{
				target.fill_rect(rect{segment.x, segment.y, divider_width, segment.height},
				                 ui_colors::form_field_border);
			}
			// the widths measure() cached, so a frame does no text measuring; a control squeezed below its natural
			// width clips each label to its own segment rather than letting it run into the next
			const int label_width = i < m_label_widths.size() ? m_label_widths[i] : 0;
			const int text_x = segment.x + (segment.width - label_width) / 2;
			const color ink = picked ? ui_colors::gold_title : ui_colors::panel_body;
			target.push_clip(inner);
			label_font.draw_text(target, m_options[i], text_x, text_y, ink);
			target.pop_clip();
		}
	}

	bool segmented_control::handle_event(const event& incoming, bool& changed)
	{
		changed = false;
		const auto segment_at = [this](int x, int y)
		{
			for (std::size_t i = 0; i < m_options.size(); ++i)
			{
				if (segment_rect(i).contains(x, y))
				{
					return static_cast<int>(i);
				}
			}
			return -1;
		};
		if (incoming.type == event_type::mouse_move)
		{
			// hover only lights a segment; the move stays available to the page's hints and later controls
			m_hover = segment_at(incoming.x, incoming.y);
			return false;
		}
		if (incoming.type != event_type::mouse_button_down || incoming.button != mouse_button::left)
		{
			return false;
		}
		const int hit = segment_at(incoming.x, incoming.y);
		if (hit < 0)
		{
			return false;
		}
		changed = hit != m_selected;
		m_selected = hit;
		return true;
	}

	void toggle::render(renderer& target, font& box_font, font& label_font, std::string_view label,
	                    const color& label_color) const
	{
		const int box_y = m_row.y + (m_row.height - checkbox_size) / 2;
		// default: [box] [label]. Right-aligned: [label] ............ [box], so the box shares the column
		// every other control's right edge sits in.
		const int box_x = m_box_right ? m_row.x + m_row.width - checkbox_size : m_row.x;
		const int text_x = m_box_right ? m_row.x : m_row.x + checkbox_size + checkbox_label_gap;
		checkbox_look look = checkbox_look::normal;
		if (!m_enabled)
		{
			look = checkbox_look::disabled;
		}
		else if (m_pointer.hot())
		{
			look = checkbox_look::hover;
		}
		draw_checkbox(target, box_font, box_x, box_y, m_value, look);
		const int text_y = m_row.y + (m_row.height - label_font.get_line_height()) / 2;
		label_font.draw_text_shadowed(target, label, text_x, text_y, label_color, ui_colors::text_shadow);
	}

	bool toggle::handle_event(const event& incoming, bool& changed)
	{
		changed = false;
		const bool inside = m_row.contains(incoming.x, incoming.y);
		if (incoming.type == event_type::mouse_move)
		{
			// track the hover for the lit-box cue but never consume the move: the page's hover hints and every
			// later control in the routing order need the same stream.
			m_pointer.track(inside);
			return false;
		}
		if (incoming.button != mouse_button::left)
		{
			return false;
		}
		if (incoming.type == event_type::mouse_button_down)
		{
			return m_pointer.press(inside && m_enabled);
		}
		bool fired = false;
		if (incoming.type == event_type::mouse_button_up && m_pointer.release(inside, fired))
		{
			if (fired && m_enabled)
			{
				m_value = !m_value;
				changed = true;
			}
			return true;
		}
		return false;
	}

} // namespace hb::client
