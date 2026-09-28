#include "settings_controls.h"

#include "graphics_settings.h" // the scale sliders' ranges
#include "renderer.h"          // the display query behind detect_resolutions / detect_refresh_rates
#include "screen.h"            // screen_context: the apply/persist callbacks run_applies drives

#include "shared/util/log.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <string>
#include <utility>

namespace hb::client
{
	namespace
	{

		using settings_catalog::apply_flags;
		using settings_catalog::has_flag;
		using settings_catalog::kind;
		using settings_catalog::setting_id;
		using settings_catalog::setting_value;

		// How many options a long dropdown shows before it scrolls. This is a per-control presentation detail
		// with no home on a catalog row (which declares WHAT a setting is, not how tall its open list draws),
		// so it lives here - one place both surfaces get the same list heights from.
		constexpr int long_list_rows = 8;    // the detected-resolution, refresh-rate and FPS lists
		constexpr int ui_scale_list_rows = 5; // the scale presets: a short list, kept compact

		[[nodiscard]] int visible_rows_for(setting_id which)
		{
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

		// The 640x480 logical view is the floor a listed output size may not go below - a smaller stored size is
		// not one either surface offers, so it is never folded into the detected list.
		constexpr int min_listed_output_width = 640;
		constexpr int min_listed_output_height = 480;
		// the stored refresh rate meaning "leave the display at whatever rate it is running" (always option 0)
		constexpr int unlimited_refresh_rate = 0;

		// A slider carries a RANGE rather than a list of options; like the visible counts above it is control
		// shape, not catalog data, and the constants themselves live with the setting they bound.
		void apply_slider_range(setting_id which, slider& control)
		{
			switch (which)
			{
			case setting_id::bar_scale:
				control.set_range(min_action_bar_scale, max_action_bar_scale, action_bar_scale_step);
				break;
			case setting_id::cursor_scale:
				control.set_range(min_cursor_scale, max_cursor_scale, cursor_scale_step);
				break;
			default:
				break;
			}
		}

	} // namespace

	void settings_control_bank::build(const settings_catalog::settings_bundle& values)
	{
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
				case kind::info:
				default:
					break; // a read-out has no control
				}
				load_control(find(def.id), values);
			}
		}
	}

	bound_setting settings_control_bank::find(setting_id which) const
	{
		const std::size_t index = static_cast<std::size_t>(which);
		if (index >= m_slots.size())
		{
			return {};
		}
		const slot& found = m_slots[index];
		return bound_setting{found.def, found.tog.get(), found.drop.get(), found.sld.get()};
	}

	std::vector<bound_setting> settings_control_bank::rows_of(settings_catalog::category which) const
	{
		std::vector<bound_setting> rows;
		for (const settings_catalog::entry& def : settings_catalog::entries_of(which))
		{
			bound_setting row = find(def.id);
			row.def = &def;
			if (def.control != kind::info && !row.has_control())
			{
				log::warning("settings: '{}' is declared but has no control bound - row skipped", def.label);
				continue;
			}
			rows.push_back(row);
		}
		return rows;
	}

	setting_value control_value(const bound_setting& row)
	{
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
		return {};
	}

	void load_control(const bound_setting& row, const settings_catalog::settings_bundle& values)
	{
		if (row.def == nullptr || row.def->read == nullptr)
		{
			return;
		}
		const setting_value current = row.def->read(values);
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
	}

	void store_control(const bound_setting& row, settings_catalog::settings_bundle& values)
	{
		if (row.def == nullptr || row.def->write == nullptr)
		{
			return;
		}
		const setting_value current = control_value(row);
		if (current.empty())
		{
			return;
		}
		row.def->write(values, current);
	}

	void run_applies(screen_context& ctx, apply_flags flags)
	{
		// The order is fixed and deliberate: re-make the window, re-bake the fonts it will draw with,
		// re-apply the renderer, push the mixer - THEN save. A row carrying several flags therefore always
		// applies before it persists, which is the order the hand-written helpers ran in.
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

	section_band_walk::placement section_band_walk::next(std::string_view section)
	{
		placement where;
		if (!section.empty() && section != m_section)
		{
			m_section = section;
			// air above a heading that is not the first on the page, then the band the heading occupies
			m_y += m_first_section ? 0 : m_bands.gap_above;
			m_first_section = false;
			where.opens_section = true;
			where.heading_y = m_y;
			m_y += m_bands.heading_h;
		}
		// rows sit indented under their heading; a category with no headings keeps the full width
		where.indent = m_section.empty() ? 0 : m_bands.indent;
		where.row_y = m_y;
		m_y += m_row_h;
		return where;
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
		std::vector<std::pair<int, int>> found = target.supported_resolutions();
		// always include the CURRENT output so it stays selectable even if the adapter did not enumerate that
		// exact size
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
		// Entry 0 is ALWAYS the stored 0 = "Unlimited" (draw as fast as we can); the rest is whatever native
		// rates the display reports.
		std::vector<int> rates(1, unlimited_refresh_rate);
		for (const int rate : target.supported_refresh_rates())
		{
			rates.push_back(rate);
		}
		return rates;
	}

	std::string local_time_string()
	{
		const std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
		std::tm broken{};
		localtime_s(&broken, &now);
		std::array<char, 32> buffer{};
		std::snprintf(buffer.data(), buffer.size(), "%04d-%02d-%02d  %02d:%02d:%02d", broken.tm_year + 1900,
		              broken.tm_mon + 1, broken.tm_mday, broken.tm_hour, broken.tm_min, broken.tm_sec);
		return buffer.data();
	}

} // namespace hb::client
