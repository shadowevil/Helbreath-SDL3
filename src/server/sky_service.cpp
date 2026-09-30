#include "sky_service.h"

#include "shared/game/day_cycle.h"
#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>

namespace hb::server
{
	// The day-night parameterization is the SHARED contract (shared/game/day_cycle.h): the client paces
	// its local advance against the same boundaries, so neither side may declare its own.
	using hb::shared::game::clock_time_scale_max;
	using hb::shared::game::day_phase_end;
	using hb::shared::game::day_phase_span;
	using hb::shared::game::day_phase_start;
	using hb::shared::game::is_day_phase;
	using hb::shared::game::night_phase_span;

	std::uint16_t sky_service::to_wire_phase_seconds(double seconds, std::string_view phase)
	{
		// the u16 ceiling on a phase duration carried by world_clock (~18.2 hours per phase)
		constexpr double phase_seconds_wire_max = static_cast<double>(std::numeric_limits<std::uint16_t>::max());
		const double rounded = std::round(std::max(0.0, seconds));
		if (rounded > phase_seconds_wire_max)
		{
			log::warning("sky config: the {} phase lasts {:.0f}s, past the {:.0f}s world_clock can carry; "
			             "clients will pace it as {:.0f}s",
			             phase, rounded, phase_seconds_wire_max, phase_seconds_wire_max);
			return std::numeric_limits<std::uint16_t>::max();
		}
		return static_cast<std::uint16_t>(rounded);
	}

	sky_config parse_sky_config(const nlohmann::json& sky)
	{
		sky_config config;
		if (!sky.is_object())
		{
			return config;
		}
		const auto read_positive = [&](std::string_view key, double fallback)
		{
			const double value = sky.value(key, fallback);
			if (!(value > 0.0))
			{
				log::warning("sky config: '{}' must be positive; keeping {}", key, fallback);
				return fallback;
			}
			return value;
		};
		config.day_cycle_seconds = read_positive("day_cycle_seconds", config.day_cycle_seconds);
		config.day_percent = std::max(0.0, sky.value("day_percent", config.day_percent));
		config.night_percent = std::max(0.0, sky.value("night_percent", config.night_percent));
		config.sim_tick_seconds = read_positive("sim_tick_seconds", config.sim_tick_seconds);
		config.max_step_percent = read_positive("max_step_percent", config.max_step_percent);
		config.dwell_min_seconds = std::max(0.0, sky.value("dwell_min_seconds", config.dwell_min_seconds));
		config.dwell_max_seconds =
			std::max(config.dwell_min_seconds, sky.value("dwell_max_seconds", config.dwell_max_seconds));
		config.clock_push_seconds = read_positive("clock_push_seconds", config.clock_push_seconds);
		config.checkpoint_seconds = read_positive("checkpoint_seconds", config.checkpoint_seconds);
		const auto read_weights = [&](std::string_view key, double* weights, std::size_t count)
		{
			if (!sky.contains(key))
			{
				return;
			}
			const auto& list = sky.at(key);
			if (!list.is_array() || list.size() != count)
			{
				log::warning("sky config: '{}' must be an array of {} weights; keeping defaults", key,
				             count);
				return;
			}
			for (std::size_t i = 0; i < count; ++i)
			{
				weights[i] = std::max(0.0, list[i].get<double>());
			}
		};
		read_weights("cloud_weights", config.cloud_weights.data(), cloud_band_count);
		read_weights("weather_weights", config.weather_weights.data(), weather_band_count);
		return config;
	}

	sky_service::sky_service(const sky_config& config)
		: m_config(config),
		  m_rng(static_cast<std::uint64_t>(
			  std::chrono::steady_clock::now().time_since_epoch().count()))
	{
		// normalize the day/night split ONCE (the user rule): past 100 the higher wins and the lower
		// is culled to the remainder (day favored on a tie); a shortfall scales both up to fill 100
		double day = m_config.day_percent;
		double night = m_config.night_percent;
		if (day <= 0.0 && night <= 0.0)
		{
			log::warning("sky config: day/night percents both zero; using 50/50");
			day = even_split_percent;
			night = even_split_percent;
		}
		const double total = day + night;
		if (total > percent_full)
		{
			if (day >= night) // ties favor the day
			{
				day = std::min(day, percent_full);
				night = percent_full - day;
			}
			else
			{
				night = std::min(night, percent_full);
				day = percent_full - night;
			}
			log::info("sky config: day/night percents summed past 100; normalized to {:.1f}/{:.1f}", day,
			          night);
		}
		else if (total < percent_full)
		{
			day = day * percent_full / total;
			night = percent_full - day;
			log::info("sky config: day/night percents under 100; scaled to {:.1f}/{:.1f}", day, night);
		}
		m_day_fraction = day / percent_full;
		// Fixed for the server's lifetime, derived once so nothing recomputes (and re-warns) per call site.
		m_day_phase_seconds = m_config.day_cycle_seconds * m_day_fraction;
		m_night_phase_seconds = m_config.day_cycle_seconds * (1.0 - m_day_fraction);
		m_wire_phase_durations.day_seconds = to_wire_phase_seconds(m_day_phase_seconds, "day");
		m_wire_phase_durations.night_seconds = to_wire_phase_seconds(m_night_phase_seconds, "night");
		log::info("sky: day phase {:.0f}s, night phase {:.0f}s of a {:.0f}s cycle", m_day_phase_seconds,
		          m_night_phase_seconds, m_config.day_cycle_seconds);
	}

	void sky_service::load(hb::shared::db::database& gamedata, const std::vector<map_identity>& maps,
	                       const std::unordered_map<std::string, std::string>& references)
	{
		m_references = references;
		// resume the clock (a single row; id 1)
		const hb::shared::db::row_set clock_rows =
			gamedata.select_rows("world_clock_state", {"time01"}, {{"id", std::int64_t{1}}});
		if (!clock_rows.empty())
		{
			if (const auto* stored = std::get_if<double>(&clock_rows[0].cell(clock_rows.column("time01"))))
			{
				m_time01 = std::clamp(*stored, 0.0, 1.0);
			}
		}
		else
		{
			static_cast<void>(
				gamedata.insert("world_clock_state", {{"id", std::int64_t{1}}, {"time01", m_time01}}));
		}
		// resume every map's weather; new maps start calm and roll their first goals immediately
		std::size_t resumed = 0;
		for (const map_identity& map : maps)
		{
			map_sky sky;
			sky.map_id = map.id;
			const hb::shared::db::row_set rows = gamedata.select_rows(
				"sky_state", {"clouds", "weather", "clouds_goal", "weather_goal"}, {{"map_id", map.id}});
			if (!rows.empty())
			{
				const hb::shared::db::row_set::row_view row = rows[0];
				const auto read = [&](std::string_view column, double fallback)
				{
					if (const auto* value = std::get_if<double>(&row.cell(rows.column(column))))
					{
						return std::clamp(*value, 0.0, 1.0);
					}
					return fallback;
				};
				sky.clouds.value = read("clouds", 0.0);
				sky.clouds.goal = read("clouds_goal", sky.clouds.value);
				sky.weather.value = read("weather", 0.0);
				sky.weather.goal = read("weather_goal", sky.weather.value);
				++resumed;
			}
			else
			{
				sky.clouds.goal = roll_goal(m_config.cloud_weights.data(), cloud_band_count, cloud_bands.data());
				sky.weather.goal =
					roll_goal(m_config.weather_weights.data(), weather_band_count, weather_bands.data());
				static_cast<void>(gamedata.insert("sky_state", {{"map_id", map.id},
				                                                {"clouds", sky.clouds.value},
				                                                {"weather", sky.weather.value},
				                                                {"clouds_goal", sky.clouds.goal},
				                                                {"weather_goal", sky.weather.goal}}));
			}
			m_maps.emplace(map.name, sky);
		}
		log::info("sky: clock resumed at t={:.3f}; {} map(s), {} resumed from gamedata", m_time01,
		          m_maps.size(), resumed);
	}

	void sky_service::update(double now_seconds)
	{
		// the clock: paced nonlinearly so the configured day/night SECONDS map onto the shared model's
		// fixed day span (0.25..0.75) and night span (0.75..1.25, wrapping) - shared/game/day_cycle.h
		if (m_last_update_seconds < 0.0)
		{
			m_last_update_seconds = now_seconds;
			m_last_sim_seconds = now_seconds;
			m_last_checkpoint_seconds = now_seconds;
		}
		double elapsed = now_seconds - m_last_update_seconds;
		m_last_update_seconds = now_seconds;
		// advance in (at most a few) segment-bounded steps: within one phase t moves linearly; the
		// remainder of the elapsed time carries into the next phase at ITS rate
		int guard = max_phase_steps_per_update; // elapsed spanning many whole phases (huge stall) still terminates
		while (elapsed > 0.0 && guard-- > 0)
		{
			const bool in_day = is_day_phase(m_time01);
			const double phase_seconds = in_day ? m_day_phase_seconds : m_night_phase_seconds;
			const double phase_span = in_day ? day_phase_span : night_phase_span;
			const double rate = phase_seconds > 0.0 ? phase_span / phase_seconds : 1.0; // t per second
			const double phase_end = in_day ? day_phase_end
			                                : (m_time01 >= day_phase_end ? 1.0 + day_phase_start
			                                                             : day_phase_start);
			const double distance = phase_end - m_time01;
			const double step = elapsed * rate;
			if (step < distance)
			{
				m_time01 += step;
			}
			else
			{
				m_time01 = phase_end;
				elapsed -= distance / rate;
			}
			// Wrap every step, not only on a phase crossing: the night segment runs 0.75->1.25 internally, and
			// an unwrapped mid-segment t past 1.0 would clamp on the wire.
			if (m_time01 >= 1.0)
			{
				m_time01 -= 1.0;
			}
			if (step < distance)
			{
				break;
			}
		}

		// the weather: one nudge toward each goal per sim tick, per map
		if (now_seconds - m_last_sim_seconds < m_config.sim_tick_seconds)
		{
			return;
		}
		m_last_sim_seconds = now_seconds;
		for (auto& [name, sky] : m_maps)
		{
			bool moved = false;
			step_level(sky.clouds, m_config.cloud_weights.data(), cloud_band_count, cloud_bands.data(), now_seconds,
			           moved);
			step_level(sky.weather, m_config.weather_weights.data(), weather_band_count, weather_bands.data(),
			           now_seconds, moved);
			if (moved)
			{
				sky.dirty = true;
			}
		}
	}

	void sky_service::step_level(level_state& level, const double* weights, std::size_t weight_count,
	                             const std::array<double, 2>* bands, double now_seconds, bool& moved)
	{
		// a level counts as arrived at its goal within this much (of the 0..1 range)
		constexpr double goal_epsilon = 0.002;
		if (std::abs(level.value - level.goal) <= goal_epsilon)
		{
			// arrived: rest here for the rolled dwell, then pick the next front
			if (level.dwell_until_seconds <= 0.0)
			{
				level.dwell_until_seconds =
					now_seconds + m_rng.range_real(m_config.dwell_min_seconds, m_config.dwell_max_seconds);
				return;
			}
			if (now_seconds >= level.dwell_until_seconds)
			{
				level.goal = roll_goal(weights, weight_count, bands);
				level.dwell_until_seconds = 0.0;
			}
			return;
		}
		// a random step toward the goal - gradual, never instant, and no two ticks alike
		const double max_step = m_config.max_step_percent / percent_full;
		const double step = m_rng.range_real(0.0, max_step);
		const double direction = level.goal > level.value ? 1.0 : -1.0;
		level.value += direction * std::min(step, std::abs(level.goal - level.value));
		level.value = std::clamp(level.value, 0.0, 1.0);
		moved = true;
	}

	double sky_service::roll_goal(const double* weights, std::size_t weight_count,
	                              const std::array<double, 2>* bands)
	{
		double total = 0.0;
		for (std::size_t i = 0; i < weight_count; ++i)
		{
			total += weights[i];
		}
		if (total <= 0.0)
		{
			return 0.0; // every band disabled: the sky stays clear
		}
		double pick = m_rng.range_real(0.0, total);
		for (std::size_t i = 0; i < weight_count; ++i)
		{
			if (pick < weights[i] || i == weight_count - 1)
			{
				return m_rng.range_real(bands[i][0], bands[i][1]);
			}
			pick -= weights[i];
		}
		return 0.0;
	}

	std::uint16_t sky_service::time_scaled() const
	{
		return static_cast<std::uint16_t>(
			std::clamp(m_time01, 0.0, 1.0) * clock_time_scale_max);
	}

	sky_service::sky_levels sky_service::levels_of(std::string_view map_name) const
	{
		// A building inherits the weather of the first ancestor with no reference; the sim still runs on
		// each map's own row. The hop cap stops any cycle.
		constexpr int max_hops = 8;
		std::string resolved(map_name);
		for (int hop = 0; hop < max_hops; ++hop)
		{
			const auto ref = m_references.find(resolved);
			if (ref == m_references.end() || ref->second == resolved)
			{
				break; // no reference (an outdoor map) or a self-reference: stop here
			}
			resolved = ref->second;
		}
		// pack a resolved map's drifting 0..1 levels into the 0..255 wire form (same for both branches below)
		const auto to_levels = [](const map_sky& sky)
		{
			sky_levels levels;
			levels.clouds = static_cast<std::uint8_t>(std::lround(sky.clouds.value * wire_level_max));
			levels.weather = static_cast<std::uint8_t>(std::lround(sky.weather.value * wire_level_max));
			return levels;
		};
		const auto found = m_maps.find(resolved);
		if (found == m_maps.end())
		{
			// the resolved reference is not a seeded map: fall back to the original map's own row
			const auto self = m_maps.find(std::string(map_name));
			if (self == m_maps.end())
			{
				return {};
			}
			return to_levels(self->second);
		}
		return to_levels(found->second);
	}

	std::vector<std::string> sky_service::consume_dirty()
	{
		std::vector<std::string> dirty;
		for (auto& [name, sky] : m_maps)
		{
			if (sky.dirty)
			{
				dirty.push_back(name);
				sky.dirty = false;
			}
		}
		return dirty;
	}

	bool sky_service::checkpoint_due(double now_seconds) const
	{
		return m_last_checkpoint_seconds >= 0.0
		    && now_seconds - m_last_checkpoint_seconds >= m_config.checkpoint_seconds;
	}

	write_unit sky_service::checkpoint_unit()
	{
		// the periodic checkpoint IS the crash tolerance (the server has no shutdown signal handler):
		// a kill loses at most checkpoint_seconds of sky drift, plus the worker's linger
		if (m_last_update_seconds >= 0.0)
		{
			m_last_checkpoint_seconds = m_last_update_seconds;
		}
		write_unit unit;
		unit.label = "sky checkpoint";
		unit.atomic = true; // the clock and the weather land together
		unit.ops.reserve(m_maps.size() + 1);
		unit.ops.push_back(write_op{write_kind::update, hb::shared::db::schema_kind::gamedata, "world_clock_state",
		                            {{"time01", m_time01}}, {{"id", std::int64_t{1}}}});
		for (const auto& [name, sky] : m_maps)
		{
			unit.ops.push_back(write_op{write_kind::update, hb::shared::db::schema_kind::gamedata, "sky_state",
			                            {{"clouds", sky.clouds.value},
			                             {"weather", sky.weather.value},
			                             {"clouds_goal", sky.clouds.goal},
			                             {"weather_goal", sky.weather.goal}},
			                            {{"map_id", sky.map_id}}});
		}
		return unit;
	}

} // namespace hb::server
