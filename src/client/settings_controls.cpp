#include "settings_controls.h"

#include "chat_message_face.h" // the chat font slider's range and its px read-out
#include "graphics_settings.h" // the scale sliders' ranges
#include "lang.h"
#include "renderer.h"          // the display query behind detect_resolutions / detect_refresh_rates
#include "screen.h"            // screen_context: the apply/persist callbacks run_applies drives

#include "shared/util/log.h"

#include <algorithm>
#include <chrono>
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
			readouts.push_back(std::vformat(lang::get("settings.value_chat_font_size"),
			                                std::make_format_args(offset, face_px)));
		}
		control.set_step_readouts(std::move(readouts));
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
		return bound_setting{found.def, found.tog.get(), found.drop.get(), found.sld.get(), found.seg.get()};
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
		const int room = std::max(0, right - (label_end + segmented_label_gap));
		const int width = std::min(room, std::max(min_width, control.natural_width()));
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
		return {};
	}

	void load_control(const bound_setting& row, const settings_catalog::settings_bundle& values)
	{
		if (row.def == nullptr || row.def->read == nullptr)
		{
			return;
		}
		const settings_catalog::setting_value current = row.def->read(values);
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

} // namespace hb::client
