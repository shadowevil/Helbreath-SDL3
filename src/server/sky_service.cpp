#include "sky_service.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>

namespace hb::server
{
namespace
{

// The goal-roll bands: a weighted pick chooses a band, then a uniform roll inside it. Ranges are
// fixed (the weights in worldserver.json are the tuning surface); they cover [0,1] contiguously.
constexpr double cloud_bands[4][2] = {
	{0.00, 0.15}, // clear
	{0.15, 0.45}, // light
	{0.45, 0.75}, // cloudy
	{0.75, 1.00}, // dense
};
constexpr double weather_bands[5][2] = {
	{0.00, 0.15}, // none
	{0.15, 0.40}, // drizzle
	{0.40, 0.65}, // rainy
	{0.65, 0.85}, // heavy rain
	{0.85, 1.00}, // thunderstorm
};

// The client light model's day span: t in [0.25, 0.75] is daylight, the outer quarters are night.
constexpr double clock_day_start = 0.25;
constexpr double clock_day_end = 0.75;
constexpr double clock_span = 0.5; // each phase crosses half of t's full range

constexpr double time_scale_max = 65535.0; // the wire's u16 resolution

// a level counts as arrived at its goal within this much (of the 0..1 range)
constexpr double goal_epsilon = 0.002;

[[nodiscard]] double read_positive(const nlohmann::json& block, const char* key, double fallback)
{
	const double value = block.value(key, fallback);
	if (!(value > 0.0))
	{
		log::warning("sky config: '{}' must be positive; keeping {}", key, fallback);
		return fallback;
	}
	return value;
}

} // namespace

sky_config parse_sky_config(const nlohmann::json& sky)
{
	sky_config config;
	if (!sky.is_object())
	{
		return config;
	}
	config.day_cycle_seconds = read_positive(sky, "day_cycle_seconds", config.day_cycle_seconds);
	config.day_percent = std::max(0.0, sky.value("day_percent", config.day_percent));
	config.night_percent = std::max(0.0, sky.value("night_percent", config.night_percent));
	config.sim_tick_seconds = read_positive(sky, "sim_tick_seconds", config.sim_tick_seconds);
	config.max_step_percent = read_positive(sky, "max_step_percent", config.max_step_percent);
	config.dwell_min_seconds = std::max(0.0, sky.value("dwell_min_seconds", config.dwell_min_seconds));
	config.dwell_max_seconds =
		std::max(config.dwell_min_seconds, sky.value("dwell_max_seconds", config.dwell_max_seconds));
	config.clock_push_seconds = read_positive(sky, "clock_push_seconds", config.clock_push_seconds);
	config.checkpoint_seconds = read_positive(sky, "checkpoint_seconds", config.checkpoint_seconds);
	const auto read_weights = [&](const char* key, double* weights, std::size_t count)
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
	read_weights("cloud_weights", config.cloud_weights, 4);
	read_weights("weather_weights", config.weather_weights, 5);
	return config;
}

sky_service::sky_service(const sky_config& config, hb::shared::db::database& gamedata)
	: m_config(config), m_gamedata(gamedata),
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
		day = 50.0;
		night = 50.0;
	}
	const double total = day + night;
	if (total > 100.0)
	{
		if (day >= night) // ties favor the day
		{
			day = std::min(day, 100.0);
			night = 100.0 - day;
		}
		else
		{
			night = std::min(night, 100.0);
			day = 100.0 - night;
		}
		log::info("sky config: day/night percents summed past 100; normalized to {:.1f}/{:.1f}", day,
		          night);
	}
	else if (total < 100.0)
	{
		day = day * 100.0 / total;
		night = 100.0 - day;
		log::info("sky config: day/night percents under 100; scaled to {:.1f}/{:.1f}", day, night);
	}
	m_day_fraction = day / 100.0;
}

void sky_service::load(const std::vector<std::string>& map_names,
                       const std::unordered_map<std::string, std::string>& references)
{
	m_references = references;
	// resume the clock (a single row; id 1)
	const auto clock_rows = m_gamedata.select("world_clock_state", {"time01"}, {{"id", std::int64_t{1}}});
	if (!clock_rows.empty())
	{
		if (const auto* stored = std::get_if<double>(&clock_rows.front().at("time01")))
		{
			m_time01 = std::clamp(*stored, 0.0, 1.0);
		}
	}
	else
	{
		static_cast<void>(
			m_gamedata.insert("world_clock_state", {{"id", std::int64_t{1}}, {"time01", m_time01}}));
	}
	// resume every map's weather; new maps start calm and roll their first goals immediately
	std::size_t resumed = 0;
	for (const std::string& name : map_names)
	{
		map_sky sky;
		const auto rows = m_gamedata.select(
			"sky_state", {"clouds", "weather", "clouds_goal", "weather_goal"}, {{"map", name}});
		if (!rows.empty())
		{
			const auto& row = rows.front();
			const auto read = [&](const char* column, double fallback)
			{
				if (const auto* value = std::get_if<double>(&row.at(column)))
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
			sky.clouds.goal = roll_goal(m_config.cloud_weights, 4, cloud_bands);
			sky.weather.goal = roll_goal(m_config.weather_weights, 5, weather_bands);
			static_cast<void>(m_gamedata.insert("sky_state", {{"map", name},
			                                                  {"clouds", sky.clouds.value},
			                                                  {"weather", sky.weather.value},
			                                                  {"clouds_goal", sky.clouds.goal},
			                                                  {"weather_goal", sky.weather.goal}}));
		}
		m_maps.emplace(name, sky);
	}
	log::info("sky: clock resumed at t={:.3f}; {} map(s), {} resumed from gamedata", m_time01,
	          m_maps.size(), resumed);
}

void sky_service::update(double now_seconds)
{
	// the clock: paced nonlinearly so the configured day/night SECONDS map onto the client light
	// model's fixed day span (0.25..0.75) and night span (0.75..1.25, wrapping)
	if (m_last_update_seconds < 0.0)
	{
		m_last_update_seconds = now_seconds;
		m_last_sim_seconds = now_seconds;
		m_last_checkpoint_seconds = now_seconds;
	}
	double elapsed = now_seconds - m_last_update_seconds;
	m_last_update_seconds = now_seconds;
	const double day_seconds = m_config.day_cycle_seconds * m_day_fraction;
	const double night_seconds = m_config.day_cycle_seconds * (1.0 - m_day_fraction);
	// advance in (at most a few) segment-bounded steps: within one phase t moves linearly; the
	// remainder of the elapsed time carries into the next phase at ITS rate
	int guard = 8; // elapsed spanning many whole phases (huge stall) still terminates
	while (elapsed > 0.0 && guard-- > 0)
	{
		const bool in_day = m_time01 >= clock_day_start && m_time01 < clock_day_end;
		const double phase_seconds = in_day ? day_seconds : night_seconds;
		const double rate = phase_seconds > 0.0 ? clock_span / phase_seconds : 1.0; // t per second
		const double phase_end = in_day ? clock_day_end
		                                : (m_time01 >= clock_day_end ? 1.0 + clock_day_start
		                                                             : clock_day_start);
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
		// wrap EVERY step, not only on a phase crossing: the night segment runs 0.75 -> 1.25
		// internally, and an unwrapped mid-segment t past 1.0 would clamp on the wire (a client
		// frozen at midnight for up to a quarter cycle) and persist out of range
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
		step_level(sky.clouds, m_config.cloud_weights, 4, cloud_bands, now_seconds, moved);
		step_level(sky.weather, m_config.weather_weights, 5, weather_bands, now_seconds, moved);
		if (moved)
		{
			sky.dirty = true;
		}
	}
}

void sky_service::step_level(level_state& level, const double* weights, std::size_t weight_count,
                             const double (*bands)[2], double now_seconds, bool& moved)
{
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
	const double max_step = m_config.max_step_percent / 100.0;
	const double step = m_rng.range_real(0.0, max_step);
	const double direction = level.goal > level.value ? 1.0 : -1.0;
	level.value += direction * std::min(step, std::abs(level.goal - level.value));
	level.value = std::clamp(level.value, 0.0, 1.0);
	moved = true;
}

double sky_service::roll_goal(const double* weights, std::size_t weight_count,
                              const double (*bands)[2])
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
		std::clamp(m_time01, 0.0, 1.0) * time_scale_max);
}

sky_service::sky_levels sky_service::levels_of(std::string_view map_name) const
{
	// Resolve the reference chain OUTWARD: a building inherits the weather of the first ancestor with no
	// reference (a real outdoor map). Only the reported levels resolve - the weather SIM still runs on each
	// map's own row (a building's row simply is not read here). Hop cap + visited guard stop any cycle; a
	// map must never resolve to itself, so a cycle rests on the last valid hop.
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
	const auto found = m_maps.find(resolved);
	if (found == m_maps.end())
	{
		// the resolved reference is not a seeded map: fall back to the original map's own row
		const auto self = m_maps.find(std::string(map_name));
		if (self == m_maps.end())
		{
			return {};
		}
		sky_levels levels;
		levels.clouds = static_cast<std::uint8_t>(std::lround(self->second.clouds.value * 255.0));
		levels.weather = static_cast<std::uint8_t>(std::lround(self->second.weather.value * 255.0));
		return levels;
	}
	sky_levels levels;
	levels.clouds = static_cast<std::uint8_t>(std::lround(found->second.clouds.value * 255.0));
	levels.weather = static_cast<std::uint8_t>(std::lround(found->second.weather.value * 255.0));
	return levels;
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

void sky_service::save()
{
	// the periodic checkpoint IS the crash tolerance (the server has no shutdown signal handler):
	// a kill loses at most checkpoint_seconds of sky drift
	if (m_last_update_seconds >= 0.0)
	{
		m_last_checkpoint_seconds = m_last_update_seconds;
	}
	static_cast<void>(
		m_gamedata.update("world_clock_state", {{"time01", m_time01}}, {{"id", std::int64_t{1}}}));
	for (const auto& [name, sky] : m_maps)
	{
		static_cast<void>(m_gamedata.update("sky_state",
		                                    {{"clouds", sky.clouds.value},
		                                     {"weather", sky.weather.value},
		                                     {"clouds_goal", sky.clouds.goal},
		                                     {"weather_goal", sky.weather.goal}},
		                                    {{"map", name}}));
	}
}

} // namespace hb::server
