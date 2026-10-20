#include "perf_panel.h"

#ifdef DEF_CLAUDE_TESTING

#include "font.h"
#include "frame_timing.h"
#include "lang.h"
#include "tooltip_style.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>

namespace hb::client
{
	namespace
	{
		// --- lang keys: headings, labels and units (data/lang.json, perfpanel.*) ---
		constexpr std::string_view heading_frame = "perfpanel.heading_frame";
		constexpr std::string_view heading_cpu = "perfpanel.heading_cpu";
		constexpr std::string_view heading_draw = "perfpanel.heading_draw";
		constexpr std::string_view heading_world = "perfpanel.heading_world";
		constexpr std::string_view heading_memory = "perfpanel.heading_memory";
		constexpr std::string_view heading_network = "perfpanel.heading_network";
		constexpr std::string_view heading_display = "perfpanel.heading_display";

		constexpr std::string_view label_fps = "perfpanel.label_fps";
		constexpr std::string_view label_average = "perfpanel.label_average";
		constexpr std::string_view label_p99 = "perfpanel.label_p99";
		constexpr std::string_view label_worst = "perfpanel.label_worst";
		constexpr std::string_view label_slowest_one = "perfpanel.label_slowest_one";
		constexpr std::string_view label_slowest_tenth = "perfpanel.label_slowest_tenth";
		constexpr std::string_view label_budget = "perfpanel.label_budget";
		constexpr std::string_view label_update = "perfpanel.label_update";
		constexpr std::string_view label_network_pump = "perfpanel.label_network_pump";
		constexpr std::string_view label_render = "perfpanel.label_render";
		constexpr std::string_view label_waiting = "perfpanel.label_waiting";
		constexpr std::string_view label_pacing = "perfpanel.label_pacing";
		constexpr std::string_view label_world_draws = "perfpanel.label_world_draws";
		constexpr std::string_view label_ui_draws = "perfpanel.label_ui_draws";
		constexpr std::string_view label_texture_switches = "perfpanel.label_texture_switches";
		constexpr std::string_view label_solid_fills = "perfpanel.label_solid_fills";
		constexpr std::string_view label_batched_draws = "perfpanel.label_batched_draws";
		constexpr std::string_view label_own_draws = "perfpanel.label_own_draws";
		constexpr std::string_view label_tiles = "perfpanel.label_tiles";
		constexpr std::string_view label_entities = "perfpanel.label_entities";
		constexpr std::string_view label_effects = "perfpanel.label_effects";
		constexpr std::string_view label_lights = "perfpanel.label_lights";
		constexpr std::string_view label_emitters = "perfpanel.label_emitters";
		constexpr std::string_view label_textures_created = "perfpanel.label_textures_created";
		constexpr std::string_view label_textures_session = "perfpanel.label_textures_session";
		constexpr std::string_view label_resamples = "perfpanel.label_resamples";
		constexpr std::string_view label_log_lines = "perfpanel.label_log_lines";
		constexpr std::string_view label_ping = "perfpanel.label_ping";
		constexpr std::string_view label_received = "perfpanel.label_received";
		constexpr std::string_view label_sent = "perfpanel.label_sent";
		constexpr std::string_view label_output = "perfpanel.label_output";
		constexpr std::string_view label_view = "perfpanel.label_view";
		constexpr std::string_view label_zoom = "perfpanel.label_zoom";
		constexpr std::string_view label_last_path = "perfpanel.label_last_path";
		constexpr std::string_view label_path_nodes = "perfpanel.label_path_nodes";

		constexpr std::string_view unit_none = "";
		constexpr std::string_view unit_ms = "perfpanel.unit_ms";
		constexpr std::string_view unit_fps = "perfpanel.unit_fps";
		constexpr std::string_view unit_per_frame = "perfpanel.unit_per_frame";
		constexpr std::string_view unit_mib = "perfpanel.unit_mib";
		constexpr std::string_view unit_kib_per_second = "perfpanel.unit_kib_per_second";
		constexpr std::string_view unit_pixels = "perfpanel.unit_pixels";
		constexpr std::string_view unit_zoom = "perfpanel.unit_zoom";

		// every label and unit the panel can show, measured once per bake of the label face
		constexpr std::array all_label_keys{
			label_fps, label_average, label_p99, label_worst, label_slowest_one, label_slowest_tenth, label_budget,
			label_update, label_network_pump, label_render, label_waiting, label_pacing, label_world_draws,
			label_ui_draws, label_texture_switches, label_solid_fills, label_batched_draws, label_own_draws,
			label_tiles, label_entities, label_effects, label_lights, label_emitters, label_textures_created,
			label_textures_session, label_resamples, label_log_lines, label_ping, label_received, label_sent,
			label_output, label_view, label_zoom, label_last_path, label_path_nodes};
		constexpr std::array all_unit_keys{unit_ms,  unit_fps,           unit_per_frame, unit_mib,
		                                   unit_kib_per_second, unit_pixels, unit_zoom};

		// fixed decimals per kind of value, so a row never changes width by gaining a decimal
		constexpr int decimals_none = 0;
		constexpr int decimals_milli = 1;
		constexpr int decimals_rate = 2;
	} // namespace

	perf_tone perf_panel::tone_for_ms(double milliseconds)
	{
		if (milliseconds <= 0.0)
		{
			return perf_tone::neutral;
		}
		if (milliseconds <= frame_budget_ms + budget_tolerance_ms)
		{
			return perf_tone::good;
		}
		return milliseconds <= frame_budget_ms * over_budget_factor ? perf_tone::warn : perf_tone::bad;
	}

	perf_tone perf_panel::tone_for_fps(double fps)
	{
		return fps > 0.0 ? tone_for_ms(milliseconds_per_second / fps) : perf_tone::neutral;
	}

	color perf_panel::ink_for(perf_tone tone)
	{
		switch (tone)
		{
		case perf_tone::good:
			return ui_colors::perf_good;
		case perf_tone::warn:
			return ui_colors::perf_warn;
		case perf_tone::bad:
			return ui_colors::perf_bad;
		default:
			return ui_colors::perf_value;
		}
	}

	std::string perf_panel::number(double value, int decimals)
	{
		return std::format("{:.{}f}", value, decimals);
	}

	std::string_view perf_panel::unit_of(std::string_view key)
	{
		return key.empty() ? std::string_view{} : lang::get(key);
	}

	void perf_panel::observe_frame(const renderer::draw_stats& frame_draws)
	{
		++m_sums.frames;
		m_sums.world_draws += frame_draws.world_draws;
		m_sums.world_switches += frame_draws.world_texture_changes;
		m_sums.ui_draws += frame_draws.ui_draws;
		m_sums.ui_switches += frame_draws.ui_texture_changes;
		m_sums.fills += frame_draws.fills;
		m_sums.quad_batches += frame_draws.quad_batches;
	}

	bool perf_panel::refresh_due() const
	{
		return std::chrono::steady_clock::now() >= m_next_refresh;
	}

	void perf_panel::refresh(renderer& target, const perf_fonts& fonts, const perf_sample& sample)
	{
		const auto now = std::chrono::steady_clock::now();
		const bool stale = now - m_last_refresh > stale_after;
		const double elapsed_seconds = std::chrono::duration<double>(now - m_last_refresh).count();
		m_last_refresh = now;
		m_next_refresh = now + refresh_period;

		frame_timing& timing = frame_timing::get();
		const std::uint64_t closed = timing.frames_closed();
		const std::size_t window =
			static_cast<std::size_t>(std::clamp<std::uint64_t>(closed - m_frames_closed_at_refresh, 1, short_window_cap));
		m_frames_closed_at_refresh = closed;
		const frame_timing::recent_stats shorts = timing.recent_summary(window);
		const frame_timing::recent_stats longs = timing.recent_summary(long_window_frames);
		const double short_frames = static_cast<double>(std::max<std::size_t>(shorts.frames, 1));

		const auto per_frame_draws = [this](std::uint64_t total)
		{
			return m_sums.frames > 0 ? static_cast<double>(total) / static_cast<double>(m_sums.frames) : 0.0;
		};
		const auto kib_per_second = [&](std::uint64_t total, std::uint64_t previous)
		{
			// the counters only grow, but a reset one must not underflow; the first reading after an off period
			// has no baseline, so it shows 0 and sets one
			if (stale || elapsed_seconds <= 0.0 || total < previous)
			{
				return 0.0;
			}
			return static_cast<double>(total - previous) / bytes_per_kib / elapsed_seconds;
		};

		m_sections.clear();
		m_sections.reserve(section_count);
		const auto open = [this](std::string_view heading, std::size_t table) -> section&
		{
			section& added = m_sections.emplace_back();
			added.heading_key = heading;
			added.table = table;
			return added;
		};
		const auto add = [](section& into, std::string_view label, std::string value, std::string_view unit,
		                    perf_tone tone = perf_tone::neutral)
		{
			into.rows.push_back(row{label, std::move(value), unit, tone});
		};

		// Frame: the headline from this window's mean, the slow-frame figures from the long window
		const double average_fps = shorts.average_ms > 0.0 ? milliseconds_per_second / shorts.average_ms : 0.0;
		m_headline_fps = number(average_fps, decimals_none);
		m_headline_ms = number(shorts.average_ms, decimals_milli);
		m_headline_tone = tone_for_ms(shorts.average_ms);
		section& frame = open(heading_frame, 0);
		frame.headline = true;
		frame.graph = true;
		add(frame, label_average, number(shorts.average_ms, decimals_milli), unit_ms, tone_for_ms(shorts.average_ms));
		add(frame, label_p99, number(longs.p99_ms, decimals_milli), unit_ms, tone_for_ms(longs.p99_ms));
		add(frame, label_worst, number(shorts.worst_ms, decimals_milli), unit_ms, tone_for_ms(shorts.worst_ms));
		add(frame, label_slowest_one, number(longs.low_one_percent_fps, decimals_none), unit_fps,
		    tone_for_fps(longs.low_one_percent_fps));
		add(frame, label_slowest_tenth, number(longs.low_tenth_percent_fps, decimals_none), unit_fps,
		    tone_for_fps(longs.low_tenth_percent_fps));
		add(frame, label_budget, number(frame_budget_ms, decimals_milli), unit_ms);

		section& cpu = open(heading_cpu, 0);
		add(cpu, label_update, number(shorts.update_ms, decimals_rate), unit_ms);
		add(cpu, label_network_pump, number(shorts.network_ms, decimals_rate), unit_ms);
		add(cpu, label_render, number(shorts.render_ms, decimals_rate), unit_ms);
		add(cpu, label_waiting, number(shorts.present_ms, decimals_rate), unit_ms);
		add(cpu, label_pacing, number(shorts.pacing_ms, decimals_rate), unit_ms);

		section& draws = open(heading_draw, 0);
		add(draws, label_world_draws, number(per_frame_draws(m_sums.world_draws), decimals_none), unit_per_frame);
		add(draws, label_ui_draws, number(per_frame_draws(m_sums.ui_draws), decimals_none), unit_per_frame);
		add(draws, label_texture_switches,
		    number(per_frame_draws(m_sums.world_switches + m_sums.ui_switches), decimals_none), unit_per_frame);
		add(draws, label_solid_fills, number(per_frame_draws(m_sums.fills), decimals_none), unit_per_frame);
		add(draws, label_batched_draws, number(per_frame_draws(m_sums.quad_batches), decimals_none), unit_per_frame);
		add(draws, label_own_draws, std::to_string(m_own_draws), unit_per_frame);
		m_sums = draw_sums{};

		section& world = open(heading_world, 1);
		add(world, label_tiles, std::to_string(sample.tiles), unit_none);
		add(world, label_entities, std::to_string(sample.entities), unit_none);
		add(world, label_effects, std::to_string(sample.effects), unit_none);
		add(world, label_lights, std::to_string(sample.lights), unit_none);
		add(world, label_emitters, std::to_string(sample.emitters), unit_none);

		const double texture_mib = static_cast<double>(timing.texture_kib_total()) / kib_per_mib;
		section& memory = open(heading_memory, 1);
		add(memory, label_textures_created, number(shorts.textures_created / short_frames, decimals_rate),
		    unit_per_frame);
		add(memory, label_textures_session, number(texture_mib, decimals_milli), unit_mib);
		add(memory, label_resamples, number(shorts.sharp_resamples / short_frames, decimals_rate), unit_per_frame);
		add(memory, label_log_lines, number(shorts.log_lines / short_frames, decimals_rate), unit_per_frame);

		section& network = open(heading_network, 1);
		add(network, label_ping, number(sample.ping_ms, decimals_none), unit_ms);
		add(network, label_received,
		    number(kib_per_second(sample.bytes_received_total, m_bytes_received_prev), decimals_milli),
		    unit_kib_per_second);
		add(network, label_sent, number(kib_per_second(sample.bytes_sent_total, m_bytes_sent_prev), decimals_milli),
		    unit_kib_per_second);
		m_bytes_received_prev = sample.bytes_received_total;
		m_bytes_sent_prev = sample.bytes_sent_total;

		section& display = open(heading_display, 1);
		add(display, label_output, std::format("{}x{}", sample.output_width, sample.output_height), unit_pixels);
		add(display, label_view, std::format("{}x{}", sample.view_width, sample.view_height), unit_pixels);
		add(display, label_zoom, number(sample.zoom, decimals_rate), unit_zoom);
		if (sample.has_path)
		{
			add(display, label_last_path, number(sample.path_ms, decimals_rate), unit_ms);
			add(display, label_path_nodes, std::to_string(sample.path_nodes), unit_none);
		}

		timing.recent_intervals_us(graph_max_frames, m_graph_us);
		layout(target, fonts);
	}

	void perf_panel::measure_static(const perf_fonts& fonts)
	{
		m_measured_generation = fonts.label.generation();
		m_label_width = 0;
		for (const std::string_view key : all_label_keys)
		{
			m_label_width = std::max(m_label_width, fonts.label.measure_text(lang::get(key)));
		}
		m_unit_width = fonts.label.measure_text(unit_width_sample);
		for (const std::string_view key : all_unit_keys)
		{
			m_unit_width = std::max(m_unit_width, fonts.label.measure_text(lang::get(key)));
		}
		m_value_width = std::max(m_value_width, fonts.label.measure_text(value_width_sample));
	}

	void perf_panel::add_text(std::string text, font& face, int x, int y, const color& ink)
	{
		m_texts.push_back(placed_text{std::move(text), &face, x, y, ink});
	}

	// Rules, row bands and graph bars are collected into pixel-quad batches (one draw per tint) rather than drawn with
	// tooltip_style::draw_divider / draw_row_wash, which fill one rect per call: that would add a draw per rule and band
	// to the very counts this panel reports. A batched solid-rect variant in the kit would replace this.
	void perf_panel::add_solid(std::vector<pixel_quad>& quads, renderer& target, const rect& area) const
	{
		rect pixels{};
		if (!target.ui_rect_to_pixels(static_cast<float>(area.x), static_cast<float>(area.y),
		                              static_cast<float>(area.width), static_cast<float>(area.height), pixels))
		{
			return; // the exact-pixel path is off (a debug render scale): the plate and text still draw
		}
		// a thin rule is never thinner than one output pixel
		pixels.width = std::max(pixels.width, 1);
		pixels.height = std::max(pixels.height, 1);
		pixel_quad quad;
		quad.pixels = pixels;
		quad.source_width = 1.0f;
		quad.source_height = 1.0f;
		quads.push_back(quad);
	}

	void perf_panel::add_graph(renderer& target, const rect& area)
	{
		const std::size_t bars = std::min(static_cast<std::size_t>(area.width / graph_bar_width), m_graph_us.size());
		const double full_scale_ms = frame_budget_ms * graph_budgets_high;
		const std::size_t first = m_graph_us.size() - bars;
		for (std::size_t bar = 0; bar < bars; ++bar)
		{
			const double frame_ms = m_graph_us[first + bar] / milliseconds_per_second;
			const int height = std::max(1, static_cast<int>(std::lround(
											   std::min(frame_ms / full_scale_ms, 1.0) * graph_height)));
			const rect column{area.x + static_cast<int>(bar) * graph_bar_width, area.y + graph_height - height,
			                  graph_bar_width, height};
			const perf_tone tone = tone_for_ms(frame_ms);
			// a neutral (zero-length early frame) bar draws with the good ones
			add_solid(tone == perf_tone::bad ? m_graph_bad : (tone == perf_tone::warn ? m_graph_warn : m_graph_good),
			          target, column);
		}
		// the budget as a dashed line across the graph
		const int budget_y = area.y + graph_height - static_cast<int>(std::lround(graph_height / graph_budgets_high));
		for (int x = area.x; x < area.x + area.width; x += dash_length * 2)
		{
			add_solid(m_budget_quads, target, rect{x, budget_y, std::min(dash_length, area.x + area.width - x), 1});
		}
	}

	void perf_panel::layout(renderer& target, const perf_fonts& fonts)
	{
		if (m_measured_generation != fonts.label.generation())
		{
			measure_static(fonts);
		}
		// values and the headline may be wider than the sample: the column only ever grows
		for (const section& block : m_sections)
		{
			for (const row& entry : block.rows)
			{
				m_value_width = std::max(m_value_width, fonts.label.measure_text(entry.value));
			}
		}
		m_value_width = std::max(m_value_width, fonts.headline.measure_text(m_headline_fps));
		m_unit_width = std::max(m_unit_width, fonts.label.measure_text(m_headline_ms + " " + std::string(unit_of(unit_ms))));

		m_texts.clear();
		m_band_quads.clear();
		m_rule_quads.clear();
		m_graph_good.clear();
		m_graph_warn.clear();
		m_graph_bad.clear();
		m_budget_quads.clear();
		if (m_solid == nullptr)
		{
			constexpr std::array<std::uint8_t, rgba_bytes_per_pixel> white_texel{255, 255, 255, 255};
			m_solid = target.create_texture(white_texel.data(), 1, 1);
		}

		const int row_height = fonts.label.get_line_height() + row_pad * 2;
		const int heading_height = fonts.heading.get_line_height();
		const int headline_height = fonts.headline.get_line_height();
		const int table_width = m_label_width + column_gap + m_value_width + column_gap + m_unit_width;
		const int panel_width = plate_pad * 2 + table_width * 2 + table_gutter;
		m_laid_ui_width = target.ui_width();
		m_plate.x = m_laid_ui_width - panel_width - screen_margin;
		m_plate.y = screen_margin;
		m_plate.width = panel_width;

		std::array<int, 2> cursor{m_plate.y + plate_pad, m_plate.y + plate_pad};
		std::array<bool, 2> table_started{false, false};
		for (const section& block : m_sections)
		{
			const int left = m_plate.x + plate_pad + static_cast<int>(block.table) * (table_width + table_gutter);
			const int value_right = left + m_label_width + column_gap + m_value_width;
			const int unit_left = value_right + column_gap;
			int& y = cursor[block.table];
			if (table_started[block.table])
			{
				y += heading_gap;
			}
			table_started[block.table] = true;

			add_text(std::string(lang::get(block.heading_key)), fonts.heading, left, y, ui_colors::perf_heading);
			y += heading_height + heading_rule_gap;
			add_solid(m_rule_quads, target, rect{left, y, table_width, rule_thickness});
			y += rule_thickness + row_pad;

			if (block.headline)
			{
				const int label_y = y + (headline_height - fonts.label.get_line_height()) / centre_divisor;
				add_text(std::string(lang::get(label_fps)), fonts.label, left, label_y, ui_colors::perf_label);
				add_text(m_headline_fps, fonts.headline, value_right - fonts.headline.measure_text(m_headline_fps), y,
				         ink_for(m_headline_tone));
				add_text(m_headline_ms + " " + std::string(unit_of(unit_ms)), fonts.label, unit_left, label_y,
				         ink_for(m_headline_tone));
				y += headline_height + row_pad;
			}
			std::size_t index = 0;
			for (const row& entry : block.rows)
			{
				if (index % band_every == 1)
				{
					add_solid(m_band_quads, target, rect{left, y - row_pad, table_width, row_height});
				}
				add_text(std::string(lang::get(entry.label_key)), fonts.label, left, y, ui_colors::perf_label);
				add_text(entry.value, fonts.label, value_right - fonts.label.measure_text(entry.value), y,
				         ink_for(entry.tone));
				if (!entry.unit_key.empty())
				{
					add_text(std::string(unit_of(entry.unit_key)), fonts.label, unit_left, y, ui_colors::perf_unit);
				}
				y += row_height;
				++index;
			}
			if (block.graph)
			{
				y += graph_gap;
				add_graph(target, rect{left, y, table_width, graph_height});
				y += graph_height;
			}
		}
		m_plate.height = std::max(cursor[0], cursor[1]) + plate_pad - m_plate.y;

		m_laid_out = true;
	}

	void perf_panel::release()
	{
		m_solid.reset();
		m_laid_out = false; // the next refresh lays out and recreates the texel
	}

	void perf_panel::draw(renderer& target, const perf_fonts& fonts)
	{
		if (!m_laid_out)
		{
			return;
		}
		if (target.ui_width() != m_laid_ui_width || fonts.label.generation() != m_measured_generation)
		{
			layout(target, fonts);
		}
		const std::uint32_t ui_draws_before = target.building_draw_stats().ui_draws;
		tooltip_style::draw_box(target, m_plate);
		const auto batch = [&](const std::vector<pixel_quad>& quads, const color& tint)
		{
			if (!quads.empty() && m_solid != nullptr)
			{
				target.draw_pixel_quads(*m_solid, quads, tint);
			}
		};
		batch(m_band_quads, ui_colors::perf_band);
		batch(m_rule_quads, ui_colors::perf_rule);
		batch(m_graph_good, ink_for(perf_tone::good));
		batch(m_graph_warn, ink_for(perf_tone::warn));
		batch(m_graph_bad, ink_for(perf_tone::bad));
		batch(m_budget_quads, ui_colors::perf_budget_line);
		for (const placed_text& text : m_texts)
		{
			text.face->draw_text_shadowed(target, text.text, text.x, text.y, text.ink, ui_colors::perf_shadow);
		}
		// exact: the textured UI draws the renderer counted across this panel's own drawing (the next refresh shows it)
		m_own_draws = target.building_draw_stats().ui_draws - ui_draws_before;
	}

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
