#include "frame_timing.h"

#ifdef DEF_CLAUDE_TESTING

#include "agent_journal.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <functional>

namespace hb::client
{

	std::string_view frame_section_name(frame_section section)
	{
		switch (section)
		{
		case frame_section::events:
			return "events";
		case frame_section::update:
			return "update";
		case frame_section::network:
			return "network";
		case frame_section::render:
			return "render";
		case frame_section::render_map:
			return "render_map";
		case frame_section::render_fish:
			return "render_fish";
		case frame_section::render_grass:
			return "render_grass";
		case frame_section::render_snow:
			return "render_snow";
		case frame_section::render_smoke:
			return "render_smoke";
		case frame_section::render_items:
			return "render_items";
		case frame_section::render_occluders:
			return "render_occluders";
		case frame_section::render_bubble:
			return "render_bubble";
		case frame_section::render_depth:
			return "render_depth";
		case frame_section::render_sprites:
			return "render_sprites";
		case frame_section::render_lights:
			return "render_lights";
		case frame_section::render_strike_static:
			return "render_strike_static";
		case frame_section::render_composite:
			return "render_composite";
		case frame_section::render_overlays:
			return "render_overlays";
		case frame_section::render_hud:
			return "render_hud";
		case frame_section::render_perf_overlay:
			return "render_perf_overlay";
		case frame_section::bridge:
			return "bridge";
		case frame_section::present:
			return "present";
		case frame_section::pacing:
			return "pacing";
		case frame_section::pacing_late:
			return "pacing_late";
		case frame_section::pacing_lost:
			return "pacing_lost";
		default:
			return "unknown";
		}
	}

	std::string_view frame_mark_name(frame_mark mark)
	{
		switch (mark)
		{
		case frame_mark::sim_steps:
			return "sim_steps";
		case frame_mark::input_events:
			return "input_events";
		case frame_mark::art_rect_measures:
			return "art_rect_measures";
		case frame_mark::row_derivations:
			return "row_derivations";
		case frame_mark::gpu_state_creates:
			return "gpu_state_creates";
		case frame_mark::textures_created:
			return "textures_created";
		case frame_mark::texture_kib:
			return "texture_kib";
		case frame_mark::sharp_resamples:
			return "sharp_resamples";
		case frame_mark::objects_appeared:
			return "objects_appeared";
		case frame_mark::entities_appeared:
			return "entities_appeared";
		case frame_mark::log_lines:
			return "log_lines";
		case frame_mark::journal_events:
			return "journal_events";
		case frame_mark::pacing_resyncs:
			return "pacing_resyncs";
		case frame_mark::blend_additive:
			return "blend_additive";
		case frame_mark::blend_subtractive:
			return "blend_subtractive";
		case frame_mark::blend_lighten:
			return "blend_lighten";
		case frame_mark::blend_screen:
			return "blend_screen";
		case frame_mark::blend_mark:
			return "blend_mark";
		case frame_mark::press_shapes_built:
			return "press_shapes_built";
		case frame_mark::press_shape_us:
			return "press_shape_us";
		case frame_mark::grass_bake_inputs:
			return "grass_bake_inputs";
		case frame_mark::grass_bake_input_us:
			return "grass_bake_input_us";
		case frame_mark::grass_gpu_uploads:
			return "grass_gpu_uploads";
		case frame_mark::grass_gpu_upload_us:
			return "grass_gpu_upload_us";
		case frame_mark::grass_draw_us:
			return "grass_draw_us";
		case frame_mark::grass_receive_us:
			return "grass_receive_us";
		case frame_mark::grass_runs_us:
			return "grass_runs_us";
		case frame_mark::grass_press_pages:
			return "grass_press_pages";
		case frame_mark::grass_press_us:
			return "grass_press_us";
		case frame_mark::late_input_events:
			return "late_input_events";
		default:
			return "unknown";
		}
	}

	std::uint32_t frame_timing::frame_record::work_us() const
	{
		const std::uint32_t blocked = section_us[static_cast<std::size_t>(frame_section::present)]
		                              + section_us[static_cast<std::size_t>(frame_section::pacing)]
		                              + section_us[static_cast<std::size_t>(frame_section::bridge)];
		return interval_us > blocked ? interval_us - blocked : 0;
	}

	frame_timing& frame_timing::get()
	{
		static frame_timing instance;
		return instance;
	}

	frame_timing::frame_timing()
		: m_ring(ring_capacity)
	{
	}

	void frame_timing::begin_frame(std::uint64_t frame_number, std::uint64_t t_ms, bool window_on)
	{
		const clock::time_point now = clock::now();
		agent_journal& journal = agent_journal::get();
		const std::uint64_t journal_seq = journal.next_seq();
		if (m_has_open)
		{
			m_open.interval_us = static_cast<std::uint32_t>(
				std::chrono::duration_cast<std::chrono::microseconds>(now - m_open_started).count());
			for (std::size_t mark = 0; mark < frame_mark_count; ++mark)
			{
				m_open.marks[mark] += m_pending_marks[mark].exchange(0, std::memory_order_relaxed);
			}
			m_open.marks[static_cast<std::size_t>(frame_mark::journal_events)] +=
				static_cast<std::uint32_t>(journal_seq - m_journal_seq_at_open);
			m_texture_kib_total += m_open.marks[static_cast<std::size_t>(frame_mark::texture_kib)];
			++m_frames_closed;
			m_ring[m_next] = m_open;
			m_next = (m_next + 1) % ring_capacity;
			m_count = std::min(m_count + 1, ring_capacity);
			if (m_open.interval_us > spike_journal_us && journal.enabled(journal_channel::perf_frame))
			{
				journal_spike(m_open);
			}
		}
		// the channel's edges open and close the measurement window
		if (window_on && !m_window_on)
		{
			m_window_first = frame_number;
			m_window_end = 0;
		}
		else if (!window_on && m_window_on)
		{
			m_window_end = frame_number;
		}
		m_window_on = window_on;
		m_open = frame_record{};
		m_open.frame = frame_number;
		m_open.t_ms = t_ms;
		m_open_started = now;
		// the spike event itself is a journal event; it is charged to the frame that wrote it
		m_journal_seq_at_open = journal.next_seq();
		m_has_open = true;
	}

	void frame_timing::add(frame_section section, clock::duration elapsed)
	{
		m_open.section_us[static_cast<std::size_t>(section)] +=
			static_cast<std::uint32_t>(std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count());
	}

	void frame_timing::journal_spike(const frame_record& record) const
	{
		journal_record(journal_channel::perf_frame, "frame_spike", [&](journal_fields& fields)
		{
			fields.add("frame", record.frame)
				.add("frame_t_ms", record.t_ms)
				.add("total_ms", record.interval_us / microseconds_per_millisecond)
				.add("work_ms", record.work_us() / microseconds_per_millisecond);
			for (std::size_t section = 0; section < frame_section_count; ++section)
			{
				if (record.section_us[section] >= breakdown_min_us)
				{
					fields.add(frame_section_name(static_cast<frame_section>(section)),
					           record.section_us[section] / microseconds_per_millisecond);
				}
			}
			for (std::size_t mark = 0; mark < frame_mark_count; ++mark)
			{
				if (record.marks[mark] > 0)
				{
					fields.add(frame_mark_name(static_cast<frame_mark>(mark)), record.marks[mark]);
				}
			}
		});
	}

	void frame_timing::window_indices(std::vector<std::size_t>& out) const
	{
		out.clear();
		out.reserve(m_count);
		const std::size_t oldest = (m_next + ring_capacity - m_count) % ring_capacity;
		for (std::size_t offset = 0; offset < m_count; ++offset)
		{
			const std::size_t index = (oldest + offset) % ring_capacity;
			const frame_record& record = m_ring[index];
			if (record.frame < m_window_first || (m_window_end != 0 && record.frame >= m_window_end))
			{
				continue;
			}
			out.push_back(index);
		}
	}

	frame_timing::recent_stats frame_timing::recent_summary(std::size_t newest_frames) const
	{
		recent_stats stats;
		stats.frames = std::min(newest_frames, m_count);
		if (stats.frames == 0)
		{
			return stats;
		}
		std::vector<std::uint32_t> intervals;
		intervals.reserve(stats.frames);
		std::uint64_t interval_total = 0;
		std::array<std::uint64_t, frame_section_count> section_totals{};
		for (std::size_t back = 1; back <= stats.frames; ++back)
		{
			const frame_record& record = m_ring[(m_next + ring_capacity - back) % ring_capacity];
			intervals.push_back(record.interval_us);
			interval_total += record.interval_us;
			for (std::size_t section = 0; section < frame_section_count; ++section)
			{
				section_totals[section] += record.section_us[section];
			}
			stats.textures_created += record.marks[static_cast<std::size_t>(frame_mark::textures_created)];
			stats.sharp_resamples += record.marks[static_cast<std::size_t>(frame_mark::sharp_resamples)];
			stats.log_lines += record.marks[static_cast<std::size_t>(frame_mark::log_lines)];
		}
		const double frame_count = static_cast<double>(stats.frames);
		const auto mean_ms = [&](std::uint64_t total_us)
		{
			return static_cast<double>(total_us) / frame_count / microseconds_per_millisecond;
		};
		const auto section_mean_ms = [&](frame_section section)
		{
			return mean_ms(section_totals[static_cast<std::size_t>(section)]);
		};
		stats.average_ms = mean_ms(interval_total);
		stats.update_ms = section_mean_ms(frame_section::update);
		stats.network_ms = section_mean_ms(frame_section::network);
		stats.render_ms = section_mean_ms(frame_section::render);
		stats.present_ms = section_mean_ms(frame_section::present);
		stats.pacing_ms = section_mean_ms(frame_section::pacing);

		// slowest first, so the lows are a prefix sum and p99 is an index from the front
		std::ranges::sort(intervals, std::greater<>());
		stats.worst_ms = intervals.front() / microseconds_per_millisecond;
		// slowest first: the 99th percentile is the frame just past the slowest 1%
		const std::size_t slowest_one_percent = stats.frames / one_percent_divisor;
		stats.p99_ms = intervals[std::min(slowest_one_percent, intervals.size() - 1)] / microseconds_per_millisecond;
		const auto low_fps = [&](std::size_t divisor)
		{
			const std::size_t slowest = std::max<std::size_t>(1, stats.frames / divisor);
			std::uint64_t slowest_us = 0;
			for (std::size_t rank = 0; rank < slowest; ++rank)
			{
				slowest_us += intervals[rank];
			}
			return slowest_us > 0 ? static_cast<double>(slowest) * microseconds_per_second
			                            / static_cast<double>(slowest_us)
			                      : 0.0;
		};
		stats.low_one_percent_fps = low_fps(one_percent_divisor);
		stats.low_tenth_percent_fps = low_fps(tenth_percent_divisor);
		return stats;
	}

	std::string frame_timing::report_json() const
	{
		std::vector<std::size_t> window;
		window_indices(window);
		nlohmann::json report;
		report["budget_ms"] = budget_us / microseconds_per_millisecond;
		report["missed_period_ms"] = missed_period_us / microseconds_per_millisecond;
		nlohmann::json& window_json = report["window"];
		window_json["open"] = m_window_end == 0;
		window_json["first_frame"] = m_window_first;
		window_json["frames"] = window.size();
		// the ring dropped the window's start: the numbers cover only its newest ring_capacity frames
		window_json["truncated"] = !window.empty() && m_ring[window.front()].frame > m_window_first;
		if (window.empty())
		{
			return report.dump();
		}
		window_json["from_ms"] = m_ring[window.front()].t_ms;
		window_json["to_ms"] = m_ring[window.back()].t_ms;
		window_json["last_frame"] = m_ring[window.back()].frame;

		// the tool's own frames (a probe's GPU readback) are counted, then kept out of every figure below
		std::vector<std::size_t> game_frames;
		game_frames.reserve(window.size());
		std::size_t bridge_heavy = 0;
		for (const std::size_t index : window)
		{
			const frame_record& record = m_ring[index];
			if (record.section_us[static_cast<std::size_t>(frame_section::bridge)] >= bridge_heavy_us
			    && record.work_us() <= budget_us)
			{
				++bridge_heavy;
				continue;
			}
			game_frames.push_back(index);
		}
		report["bridge_heavy_frames_excluded"] = bridge_heavy;
		report["frames_measured"] = game_frames.size();
		if (game_frames.empty())
		{
			return report.dump();
		}

		std::size_t over_budget = 0;
		std::size_t missed_period = 0;
		std::size_t work_over_budget = 0;
		std::array<std::uint64_t, frame_mark_count> mark_totals{};
		for (const std::size_t index : game_frames)
		{
			const frame_record& record = m_ring[index];
			over_budget += record.interval_us > budget_us ? 1 : 0;
			missed_period += record.interval_us > missed_period_us ? 1 : 0;
			work_over_budget += record.work_us() > budget_us ? 1 : 0;
			for (std::size_t mark = 0; mark < frame_mark_count; ++mark)
			{
				mark_totals[mark] += record.marks[mark];
			}
		}
		// the rate a player's counter shows: frames over the wall time they took, the tool's own frames included
		std::uint64_t window_us = 0;
		for (const std::size_t index : window)
		{
			window_us += m_ring[index].interval_us;
		}
		report["mean_fps"] = window_us > 0 ? static_cast<double>(window.size()) * microseconds_per_second
		                                       / static_cast<double>(window_us)
		                                   : 0.0;
		report["over_budget"] = over_budget;
		report["missed_period"] = missed_period;
		report["work_over_budget"] = work_over_budget;

		// p50 / p99 / max of one per-frame value over the measured frames
		std::vector<std::uint32_t> values;
		values.reserve(game_frames.size());
		const auto stats_of = [&](const auto& value_of)
		{
			values.clear();
			for (const std::size_t index : game_frames)
			{
				values.push_back(value_of(m_ring[index]));
			}
			const auto at_fraction = [&](double fraction)
			{
				const auto rank = static_cast<std::size_t>(std::floor(fraction * static_cast<double>(values.size() - 1)));
				std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(rank), values.end());
				return values[rank] / microseconds_per_millisecond;
			};
			const double p50 = at_fraction(median_fraction);
			const double p99 = at_fraction(tail_fraction);
			const double max = *std::ranges::max_element(values) / microseconds_per_millisecond;
			return nlohmann::json{{"p50", p50}, {"p99", p99}, {"max", max}};
		};
		nlohmann::json& sections = report["sections_ms"];
		sections["total"] = stats_of([](const frame_record& record) { return record.interval_us; });
		sections["work"] = stats_of([](const frame_record& record) { return record.work_us(); });
		for (std::size_t section = 0; section < frame_section_count; ++section)
		{
			sections[std::string(frame_section_name(static_cast<frame_section>(section)))] =
				stats_of([section](const frame_record& record) { return record.section_us[section]; });
		}
		nlohmann::json& marks = report["marks_total"];
		for (std::size_t mark = 0; mark < frame_mark_count; ++mark)
		{
			marks[std::string(frame_mark_name(static_cast<frame_mark>(mark)))] = mark_totals[mark];
		}

		// the worst frames by wall time, then by their own work
		const std::size_t listed = std::min(worst_frames, game_frames.size());
		std::partial_sort(game_frames.begin(), game_frames.begin() + static_cast<std::ptrdiff_t>(listed),
		                  game_frames.end(), [this](std::size_t a, std::size_t b)
		{
			const frame_record& left = m_ring[a];
			const frame_record& right = m_ring[b];
			if (left.interval_us != right.interval_us)
			{
				return left.interval_us > right.interval_us;
			}
			return left.work_us() > right.work_us();
		});
		nlohmann::json& worst = report["worst"];
		worst = nlohmann::json::array();
		for (std::size_t rank = 0; rank < listed; ++rank)
		{
			const frame_record& record = m_ring[game_frames[rank]];
			nlohmann::json entry = {{"frame", record.frame},
			                        {"t_ms", record.t_ms},
			                        {"total_ms", record.interval_us / microseconds_per_millisecond},
			                        {"work_ms", record.work_us() / microseconds_per_millisecond}};
			nlohmann::json& breakdown = entry["sections_ms"];
			breakdown = nlohmann::json::object();
			for (std::size_t section = 0; section < frame_section_count; ++section)
			{
				if (record.section_us[section] >= breakdown_min_us)
				{
					breakdown[std::string(frame_section_name(static_cast<frame_section>(section)))] =
						record.section_us[section] / microseconds_per_millisecond;
				}
			}
			nlohmann::json& happened = entry["marks"];
			happened = nlohmann::json::object();
			for (std::size_t mark = 0; mark < frame_mark_count; ++mark)
			{
				if (record.marks[mark] > 0)
				{
					happened[std::string(frame_mark_name(static_cast<frame_mark>(mark)))] = record.marks[mark];
				}
			}
			worst.push_back(std::move(entry));
		}
		return report.dump();
	}

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
