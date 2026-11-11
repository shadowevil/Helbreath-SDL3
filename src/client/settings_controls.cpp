#include "settings_controls.h"

#include "chat_message_face.h" // the chat font slider's range and its px read-out
#include "content_box.h"       // the row painter's hint marker and checkbox metrics
#include "font.h"              // the sentence choice row measures and draws its lead
#include "graphics_settings.h" // the scale sliders' ranges
#include "lang.h"
#include "renderer.h"          // the display query behind detect_resolutions / detect_refresh_rates
#include "screen.h"            // screen_context: the apply/persist callbacks run_applies drives
#include "sprite.h"            // the scrollbar sheet the row painter's slider draws from
#include "ui_colors.h"         // the row painter's label, read-out and marker inks

#include "shared/util/log.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <format>
#include <string>
#include <utility>

namespace hb::client
{

	int settings_control_bank::visible_rows_for(settings_catalog::setting_id which)
	{
		// one place both surfaces take their list heights from (a catalog row says WHAT, not how tall)
		constexpr int long_list_rows = 8;     // the detected-resolution, refresh-rate and FPS lists
		constexpr int ui_scale_list_rows = 5; // the scale presets: a short list, kept compact
		using settings_catalog::setting_id;
		switch (which)
		{
		case setting_id::resolution:
		case setting_id::refresh_rate:
		case setting_id::fps_readout:
			return long_list_rows;
		case setting_id::ui_scale:
			return ui_scale_list_rows;
		default:
			return 0; // leave the control's own default (show them all, up to its cap)
		}
	}

	void settings_control_bank::apply_slider_range(settings_catalog::setting_id which, slider& control)
	{
		using settings_catalog::setting_id;
		switch (which)
		{
		case setting_id::action_bar_scale:
			control.set_range(min_action_bar_scale, max_action_bar_scale, action_bar_scale_step);
			break;
		case setting_id::cursor_scale:
			control.set_range(min_cursor_scale, max_cursor_scale, cursor_scale_step);
			break;
		case setting_id::chat_font_size:
			apply_chat_font_range(control);
			break;
		case setting_id::grass_density:
		case setting_id::grass_height:
			control.set_range(min_grass_share, max_grass_share, grass_share_step);
			break;
		default:
			break;
		}
	}

	void settings_control_bank::apply_chat_font_range(slider& control)
	{
		// whole px steps; each step reads as its offset and the face it lands on, e.g. "+0 (10 px)"
		constexpr float whole_px_step = 1.0f;
		control.set_range(static_cast<float>(chat_font_offset_min), static_cast<float>(chat_font_offset_max),
		                  whole_px_step);
		std::vector<std::string> readouts;
		for (int offset = chat_font_offset_min; offset <= chat_font_offset_max; ++offset)
		{
			const int face_px = chat_face_px_for(offset);
			readouts.push_back(lang::format("settings.value_chat_font_size",
			                                {std::format("{:+}", offset), std::to_string(face_px)}));
		}
		control.set_step_readouts(std::move(readouts));
	}

	namespace
	{
		constexpr int minutes_per_hour = 60;
		constexpr int minutes_per_day = 24 * minutes_per_hour;

		// the clock t (shared/game/day_cycle.h) as "HH:MM", 00:00 = midnight, 12:00 = noon; a numeric format, not prose
		std::string clock_readout(float time01)
		{
			const long minute = std::lround(static_cast<double>(time01) * minutes_per_day) % minutes_per_day;
			return std::format("{:02}:{:02}", minute / minutes_per_hour, minute % minutes_per_hour);
		}
	} // namespace

	void settings_control_bank::apply_sky_time(slider& control)
	{
		constexpr float minute_step = 1.0f / static_cast<float>(minutes_per_day);
		// the right end is the last minute before midnight, so the track never wraps under the mouse
		constexpr float last_minute = 1.0f - minute_step;
		constexpr int key_step_minutes = 15; // one arrow press: a quarter hour
		control.set_look(slider_look::sky);
		control.set_range(0.0f, last_minute, minute_step);
		control.set_readout_format(&clock_readout);
		control.set_key_step(key_step_minutes);
	}

	void settings_control_bank::build(const settings_catalog::settings_bundle& values)
	{
		using settings_catalog::kind;
		for (const settings_catalog::category which : settings_catalog::active_categories())
		{
			for (const settings_catalog::entry& def : settings_catalog::entries_of(which))
			{
				slot& made = m_slots[static_cast<std::size_t>(def.id)];
				made.def = &def;
				switch (def.control)
				{
				case kind::toggle:
				{
					made.tog = std::make_unique<toggle>();
					break;
				}
				case kind::dropdown:
				{
					made.drop = std::make_unique<dropdown>();
					// options first: a dropdown clamps its selection against the list it holds
					made.drop->set_options(settings_catalog::option_texts(def, values.display));
					const int visible = visible_rows_for(def.id);
					if (visible > 0)
					{
						made.drop->set_visible_count(visible);
					}
					break;
				}
				case kind::slider:
				{
					made.sld = std::make_unique<slider>();
					apply_slider_range(def.id, *made.sld);
					break;
				}
				case kind::segmented:
				{
					made.seg = std::make_unique<segmented_control>();
					made.seg->set_options(settings_catalog::option_texts(def, values.display));
					break;
				}
				case kind::sky_time:
				{
					made.sld = std::make_unique<slider>();
					apply_sky_time(*made.sld);
					break;
				}
				case kind::action:
				{
					made.btn = std::make_unique<kit_button>(action_button_width);
					break;
				}
				case kind::info:
				default:
					break; // a read-out has no control
				}
				load_control(find(def.id), values);
			}
		}
		for (const settings_catalog::category which : settings_catalog::active_categories())
		{
			m_rows[static_cast<std::size_t>(which)] = gather_rows(which);
		}
	}

	bound_setting settings_control_bank::find(settings_catalog::setting_id which) const
	{
		const std::size_t index = static_cast<std::size_t>(which);
		if (index >= m_slots.size())
		{
			return {};
		}
		const slot& found = m_slots[index];
		return bound_setting{found.def,       found.tog.get(), found.drop.get(), found.sld.get(),
		                     found.seg.get(), found.btn.get(), found.pinned.get()};
	}

	void settings_control_bank::disable(settings_catalog::setting_id which)
	{
		const bound_setting row = find(which);
		if (row.tog != nullptr)
		{
			row.tog->set_enabled(false);
		}
		if (row.drop != nullptr)
		{
			row.drop->set_enabled(false);
		}
		if (row.sld != nullptr)
		{
			row.sld->set_enabled(false);
		}
		if (row.btn != nullptr)
		{
			row.btn->set_enabled(false);
		}
	}

	void settings_control_bank::disable_unsupported(renderer& target)
	{
		// the grass needs the depth stamp's shader; without it there is no grass at all, so its rows stand greyed
		if (!target.grass_available())
		{
			disable(settings_catalog::setting_id::grass);
			disable(settings_catalog::setting_id::grass_density);
			disable(settings_catalog::setting_id::grass_height);
			disable(settings_catalog::setting_id::grass_displacement);
			disable(settings_catalog::setting_id::grass_quality);
		}
		// the 3D player models need the model path (Vulkan); without it every body is a sprite, so the row shows
		// Sprites (a saved "model" is kept for a machine that can run it)
		if (!target.models_available())
		{
			constexpr auto shown = settings_catalog::setting_value::from_index(static_cast<int>(player_model_style::sprite));
			slot& models = m_slots[static_cast<std::size_t>(settings_catalog::setting_id::player_models)];
			*models.pinned = shown;
			if (models.drop != nullptr)
			{
				models.drop->set_selected(shown.as_index());
			}
			disable(settings_catalog::setting_id::player_models);
		}
	}

	bool handle_bound_event(const bound_setting& row, const event& incoming, sound_manager& audio, bool& changed)
	{
		if (row.tog != nullptr)
		{
			return row.tog->handle_event(incoming, changed);
		}
		if (row.drop != nullptr)
		{
			return row.drop->handle_event(incoming, changed);
		}
		if (row.sld != nullptr)
		{
			return row.sld->handle_event(incoming, changed);
		}
		if (row.seg != nullptr)
		{
			return row.seg->handle_event(incoming, changed);
		}
		if (row.btn != nullptr)
		{
			return row.btn->handle_event(incoming, audio, changed);
		}
		return false;
	}

	const std::vector<bound_setting>& settings_control_bank::rows_of(settings_catalog::category which) const
	{
		static const std::vector<bound_setting> no_rows;
		const std::size_t index = static_cast<std::size_t>(which);
		if (index >= m_rows.size())
		{
			return no_rows;
		}
		return m_rows[index];
	}

	std::vector<bound_setting> settings_control_bank::gather_rows(settings_catalog::category which) const
	{
		std::vector<bound_setting> rows;
		for (const settings_catalog::entry& def : settings_catalog::entries_of(which))
		{
			bound_setting row = find(def.id);
			row.def = &def;
			if (def.control != settings_catalog::kind::info && !row.has_control())
			{
				log::warning("settings: '{}' is declared but has no control bound - row skipped", def.label);
				continue;
			}
			rows.push_back(row);
		}
		return rows;
	}

	rect place_segmented(segmented_control& control, font& label_font, int label_end, int right, int min_width, int y,
	                     int height)
	{
		if (!control.measured())
		{
			control.measure(label_font);
		}
		return place_beside_label(control.natural_width(), label_end, right, min_width, y, height);
	}

	rect place_beside_label(int natural_width, int label_end, int right, int min_width, int y, int height)
	{
		const int room = std::max(0, right - (label_end + segmented_label_gap));
		const int width = std::min(room, std::max(min_width, natural_width));
		return rect{right - width, y, width, height};
	}

	settings_catalog::setting_value control_value(const bound_setting& row)
	{
		using settings_catalog::setting_value;
		if (row.tog != nullptr)
		{
			return setting_value::from_bool(row.tog->value());
		}
		if (row.drop != nullptr)
		{
			return setting_value::from_index(row.drop->selected());
		}
		if (row.sld != nullptr)
		{
			return setting_value::from_number(row.sld->value());
		}
		if (row.seg != nullptr)
		{
			return setting_value::from_index(row.seg->selected());
		}
		if (row.btn != nullptr)
		{
			return setting_value::from_bool(true); // an action's value is that it fired
		}
		return {};
	}

	void load_control(const bound_setting& row, const settings_catalog::settings_bundle& values)
	{
		if (row.def == nullptr || row.def->read == nullptr)
		{
			return;
		}
		const settings_catalog::setting_value current =
			row.pinned != nullptr && !row.pinned->empty() ? *row.pinned : row.def->read(values);
		if (current.empty())
		{
			return; // nothing to show for it - leave the control where it is
		}
		if (row.tog != nullptr)
		{
			row.tog->set_value(current.as_bool());
		}
		else if (row.drop != nullptr)
		{
			row.drop->set_selected(current.as_index());
		}
		else if (row.sld != nullptr)
		{
			row.sld->set_value(current.as_number());
		}
		else if (row.seg != nullptr)
		{
			row.seg->set_selected(current.as_index());
		}
		else if (row.btn != nullptr)
		{
			row.btn->set_enabled(current.as_bool());
		}
	}

	void store_control(const bound_setting& row, settings_catalog::settings_bundle& values)
	{
		if (row.def == nullptr || row.def->write == nullptr)
		{
			return;
		}
		const settings_catalog::setting_value current = control_value(row);
		if (current.empty())
		{
			return;
		}
		row.def->write(values, current);
	}

	void run_applies(screen_context& ctx, settings_catalog::apply_flags flags)
	{
		// a fixed order - make the change real (window, fonts, renderer, mixer), THEN save - so a row with
		// several flags always applies before it persists
		using settings_catalog::apply_flags;
		using settings_catalog::has_flag;
		if (has_flag(flags, apply_flags::resize_window) && ctx.apply_display_settings)
		{
			ctx.apply_display_settings();
		}
		if (has_flag(flags, apply_flags::rebake_fonts) && ctx.apply_ui_scale)
		{
			ctx.apply_ui_scale();
		}
		if (has_flag(flags, apply_flags::reapply_display))
		{
			ctx.target.apply_settings(ctx.graphics);
		}
		if (has_flag(flags, apply_flags::reapply_audio) && ctx.apply_audio_settings)
		{
			ctx.apply_audio_settings();
		}
#ifdef DEF_CLAUDE_TESTING
		if (has_flag(flags, apply_flags::rebake_item_icons) && ctx.apply_item_upscaler)
		{
			ctx.apply_item_upscaler();
		}
#endif
		if (has_flag(flags, apply_flags::persist_graphics) && ctx.persist_graphics_settings)
		{
			ctx.persist_graphics_settings();
		}
		if (has_flag(flags, apply_flags::persist_game) && ctx.persist_game_settings)
		{
			ctx.persist_game_settings();
		}
		if (has_flag(flags, apply_flags::persist_sound) && ctx.persist_sound_settings)
		{
			ctx.persist_sound_settings();
		}
	}

	void hover_dwell::update(double step_seconds)
	{
		if (m_candidate.empty() || m_candidate != m_timed)
		{
			m_timed = m_candidate;
			m_seconds = 0.0;
		}
		else
		{
			m_seconds += step_seconds;
		}
	}

	std::vector<std::pair<int, int>> detect_resolutions(const renderer& target, const graphics_settings& current)
	{
		// the 640x480 logical view is the floor: a smaller stored size is never folded into the list
		constexpr int min_listed_output_width = 640;
		constexpr int min_listed_output_height = 480;
		std::vector<std::pair<int, int>> found = target.supported_resolutions();
		// the CURRENT output stays selectable even when the adapter did not enumerate that exact size
		const std::pair<int, int> now{current.output_width, current.output_height};
		if (now.first >= min_listed_output_width && now.second >= min_listed_output_height &&
		    std::find(found.begin(), found.end(), now) == found.end())
		{
			found.push_back(now);
			std::sort(found.begin(), found.end());
		}
		return found;
	}

	std::vector<int> detect_refresh_rates(const renderer& target)
	{
		// entry 0 is ALWAYS the stored 0 = "Unlimited" (leave the display at its rate); then the native rates
		constexpr int unlimited_refresh_rate = 0;
		std::vector<int> rates(1, unlimited_refresh_rate);
		for (const int rate : target.supported_refresh_rates())
		{
			rates.push_back(rate);
		}
		return rates;
	}

	// ---------------------------------------------------------------- sentence choice row (HB-0772)

	void sentence_choice_row::set_text(std::string lead, std::vector<std::string> options,
	                                   std::vector<std::string> explanations, std::string trail)
	{
		m_lead = std::move(lead);
		m_trail = std::move(trail);
		m_explanations = std::move(explanations);
		m_choice.set_options(std::move(options));
		m_choice_seen = unseen; // the next layout lays the explanation out again
	}

	int sentence_choice_row::layout(int y, int width, font& lead_face, const rich_text::faces& explain_faces,
	                                const sentence_choice_metrics& metrics)
	{
		const int lead_height = lead_face.get_line_height();
		m_lead_width = lead_face.measure_text(m_lead);
		m_trail_width = m_trail.empty() ? 0 : lead_face.measure_text(m_trail);
		const int trail_room = m_trail.empty() ? 0 : metrics.choice_gap + m_trail_width;
		const int choice_width = m_choice.natural_width(lead_face);
		// "Show my level to [People I've added]" reads as one sentence when it fits; else the choice goes under
		m_choice_below = m_lead_width + metrics.choice_gap + choice_width + trail_room > width;
		if (m_choice_below)
		{
			m_lead_y = y;
			y += lead_height + metrics.line_gap;
			m_choice_y = y;
			y += metrics.choice_height;
		}
		else
		{
			const int band = std::max(lead_height, metrics.choice_height);
			m_lead_y = y + (band - lead_height) / 2;
			m_choice_y = y + (band - metrics.choice_height) / 2;
			y += band;
		}
		y += metrics.line_gap;
		m_choice_seen = m_choice.selected();
		m_explain = rich_text::block{};
		if (!m_explanations.empty())
		{
			const auto shown = static_cast<std::size_t>(
				std::clamp(m_choice_seen, 0, static_cast<int>(m_explanations.size()) - 1));
			m_explain = rich_text::make(m_explanations[shown], {}, explain_faces, width);
		}
		m_explain_y = y;
		return y + m_explain.height;
	}

	void sentence_choice_row::place(int left, int top, int width, font& lead_face,
	                                const sentence_choice_metrics& metrics)
	{
		const int choice_width = std::min(m_choice.natural_width(lead_face), width);
		const int choice_x = left + (m_choice_below ? 0 : m_lead_width + metrics.choice_gap);
		m_choice.set_bounds(rect{choice_x, top + m_choice_y, choice_width, metrics.choice_height});
	}

	void sentence_choice_row::draw(renderer& target, font& lead_face, const rich_text::faces& explain_faces, int left,
	                               int top, int width, const sentence_choice_metrics& metrics) const
	{
		lead_face.draw_text_shadowed(target, m_lead, left, top + m_lead_y, ui_colors::panel_body,
		                             ui_colors::text_shadow);
		m_choice.render_closed(target, lead_face);
		if (!m_trail.empty())
		{
			// on the choice's line, centred on its box as the lead is
			const rect& box = m_choice.bounds();
			lead_face.draw_text_shadowed(target, m_trail, box.x + box.width + metrics.choice_gap,
			                             top + m_choice_y + (metrics.choice_height - lead_face.get_line_height()) / 2,
			                             ui_colors::panel_body, ui_colors::text_shadow);
		}
		rich_text::draw(target, m_explain, explain_faces, left, width, static_cast<float>(top + m_explain_y),
		                rich_text::align::left, ui_colors::choice_explanation, ui_colors::no_shadow, full_opacity);
	}

	std::string local_time_string()
	{
		constexpr int tm_year_base = 1900; // std::tm counts years from 1900
		constexpr int tm_month_base = 1;   // and months from 0
		const std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
		std::tm broken{};
		localtime_s(&broken, &now);
		return std::format("{:04}-{:02}-{:02}  {:02}:{:02}:{:02}", broken.tm_year + tm_year_base,
		                   broken.tm_mon + tm_month_base, broken.tm_mday, broken.tm_hour, broken.tm_min,
		                   broken.tm_sec);
	}

	//-----------------------------------------------------------------------------
	// settings_row_painter
	//-----------------------------------------------------------------------------

	void settings_row_painter::bind_rows(const void* identity, std::size_t count)
	{
		if (identity == m_rows_identity && count == m_labels.size())
		{
			return;
		}
		m_rows_identity = identity;
		reset_labels(count);
	}

	void settings_row_painter::reset_labels(std::size_t count)
	{
		m_labels.assign(count, label_slot{});
	}

	int settings_row_painter::label_width(std::size_t index, std::string_view label, font& face)
	{
		if (index >= m_labels.size())
		{
			return face.measure_text(label); // the surface has not bound this row set yet
		}
		label_slot& cached = m_labels[index];
		if (!cached.stamp.current(face) || cached.text != label)
		{
			cached.stamp.take(face);
			cached.text = label;
			cached.width = face.measure_text(label);
		}
		return cached.width;
	}

	void settings_row_painter::layout_row(std::size_t index, const settings_row_view& row,
	                                      const settings_row_fonts& fonts, const rect& area,
	                                      const section_band_walk::placement& at, int control_w)
	{
		const int y = at.row_y;
		const int row_x = area.x + at.indent;
		const int right = area.x + area.width;
		// controls RIGHT-align to one margin (a single column for the eye); a sound row's slider gives up the width of
		// its on/off tick
		const int tick_col = checkbox_size + checkbox_label_gap;
		const int row_control_w = row.mute != nullptr ? control_w - tick_col : control_w;
		const int control_x = right - (row.mute != nullptr ? tick_col : 0) - row_control_w;
		const int control_y = y + (m_style.row_h - m_style.control_h) / 2;
		if (row.tog != nullptr)
		{
			// the box at the row's right edge, in the controls' column; the whole row stays clickable
			row.tog->set_box_on_right(true);
			row.tog->set_bounds(rect{row_x, y, right - row_x, m_style.row_h});
		}
		else if (row.drop != nullptr)
		{
			row.drop->set_bounds(rect{control_x, control_y, row_control_w, m_style.control_h});
		}
		else if (row.sld != nullptr && row.sld->look() == slider_look::sky)
		{
			// the sky wants a wider track than the controls' column: it reaches back toward its label instead
			if (!row.sld->measured())
			{
				row.sld->fit_readout(fonts.label);
			}
			const int label_end = row_x + label_width(index, row.label, fonts.label) + hint_marker_width(fonts.icon);
			row.sld->set_bounds(place_beside_label(row.sld->natural_width(sky_slider_min_track_w), label_end, right,
			                                       control_w, control_y, m_style.control_h));
		}
		else if (row.sld != nullptr)
		{
			row.sld->set_bounds(rect{control_x, control_y, row_control_w, m_style.control_h});
		}
		else if (row.button != nullptr && row.button_sheet != nullptr)
		{
			const rect frame = row.button->frame_size();
			row.button->place(right - frame.width, y + (m_style.row_h - frame.height) / 2);
		}
		else if (row.seg != nullptr)
		{
			const int label_end = row_x + label_width(index, row.label, fonts.label) + hint_marker_width(fonts.icon);
			row.seg->set_bounds(
				place_segmented(*row.seg, fonts.segment, label_end, right, control_w, control_y, m_style.control_h));
		}
		if (row.mute != nullptr)
		{
			// the tick takes the rightmost slot, so it and the slider never share a hit pixel
			row.mute->set_box_on_right(true);
			row.mute->set_bounds(rect{right - tick_col, y, tick_col, m_style.row_h});
		}
	}

	rect settings_row_painter::hint_area(std::size_t index, const settings_row_view& row,
	                                     const settings_row_fonts& fonts, const rect& area,
	                                     const section_band_walk::placement& at)
	{
		if (row.hint.empty())
		{
			return rect{};
		}
		// the LABEL plus its badge, never the control being adjusted
		return rect{area.x + at.indent, at.row_y,
		            label_width(index, row.label, fonts.label) + hint_marker_width(fonts.icon), m_style.row_h};
	}

	bool settings_row_painter::row_visible(const section_band_walk::placement& at, const rect& view) const
	{
		const int top = (at.opens_section ? at.heading_y : at.row_y) - cull_margin;
		const int bottom = at.row_y + m_style.row_h + cull_margin;
		return bottom > view.y && top < view.y + view.height;
	}

	void settings_row_painter::draw_label(renderer& target, font& face, std::string_view text, int x, int y) const
	{
		if (m_style.shadowed_labels)
		{
			face.draw_text_shadowed(target, text, x, y, ui_colors::gold_label, ui_colors::text_shadow);
		}
		else
		{
			face.draw_text(target, text, x, y, ui_colors::gold_label);
		}
	}

	void settings_row_painter::draw_row(renderer& target, sprite& scrollbar_sheet, std::size_t index, const settings_row_view& row,
	                                    const settings_row_fonts& fonts, const rect& area,
	                                    const section_band_walk::placement& at, std::string_view info_value)
	{
		font& body = fonts.label;
		const bool has_control =
			row.tog != nullptr || row.drop != nullptr || row.sld != nullptr || row.seg != nullptr || row.button != nullptr;
		if (at.opens_section)
		{
			draw_section_header(target, body, lang::get(row.section), area.x, at.heading_y, area.width,
			                    m_style.sections, m_style.heading_ink);
		}
		if (!has_control && !row.info)
		{
			return; // nothing to stand for: no label, no marker
		}
		const int label_x = area.x + at.indent;
		const int label_y = at.row_y + (m_style.row_h - body.get_line_height()) / 2;
		if (row.tog != nullptr)
		{
			row.tog->render(target, fonts.box, body, row.label, ui_colors::gold_label);
		}
		else
		{
			if (row.mute != nullptr)
			{
				row.mute->render(target, fonts.box, body, {}); // the bare box; the label is drawn beside the row
			}
			draw_label(target, body, row.label, label_x, label_y);
			if (row.drop != nullptr)
			{
				row.drop->render_closed(target, body);
			}
			else if (row.sld != nullptr)
			{
				row.sld->render(target, scrollbar_sheet, body);
			}
			else if (row.seg != nullptr)
			{
				row.seg->render(target, fonts.segment);
			}
			else if (row.button != nullptr && row.button_sheet != nullptr)
			{
				row.button->render(target, *row.button_sheet, fonts.segment, row.button_label);
			}
			else if (row.info)
			{
				// read-outs right-align to the controls' margin, so a page reads as one column
				body.draw_text(target, info_value, area.x + area.width - body.measure_text(info_value), label_y,
				               ui_colors::panel_body);
			}
		}
		// a label carrying a hint gets a small circled "i", so the hint is discoverable
		if (!row.hint.empty())
		{
			draw_hint_marker(target, fonts.icon, label_x + label_width(index, row.label, body), label_y,
			                 ui_colors::panel_hint);
		}
	}

} // namespace hb::client
