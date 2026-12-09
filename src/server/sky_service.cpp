#include "sky_service.h"

#include "persistence_backend.h"
#include "persistence_worker.h"

#include "shared/game/day_cycle.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <limits>
#include <memory>
#include <thread>
#include <utility>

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
		if (const auto snow = sky.find("snow"); snow != sky.end())
		{
			config.snow = parse_snow_config(*snow);
		}
		return config;
	}

	bool sky_service::reconfigure(const sky_config& config)
	{
		const bool phases_moved = config.day_cycle_seconds != m_config.day_cycle_seconds ||
		                          config.day_percent != m_config.day_percent ||
		                          config.night_percent != m_config.night_percent;
		if (config.snow != m_config.snow)
		{
			m_snow.reconfigure(config.snow);
		}
		m_config = config;
		if (phases_moved)
		{
			derive_phases(); // m_time01 is untouched: the clock keeps its place and runs at the new pace
		}
		return phases_moved;
	}

	sky_service::sky_service(const sky_config& config)
		: m_config(config),
		  m_snow(config.snow),
		  m_rng(static_cast<std::uint64_t>(
			  std::chrono::steady_clock::now().time_since_epoch().count()))
	{
		derive_phases();
	}

	void sky_service::derive_phases()
	{
		// normalize the day/night split (the user rule): past 100 the higher wins and the lower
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
		// Derived here only, so nothing recomputes (and re-warns) per call site.
		m_day_phase_seconds = m_config.day_cycle_seconds * m_day_fraction;
		m_night_phase_seconds = m_config.day_cycle_seconds * (1.0 - m_day_fraction);
		m_wire_phase_durations.day_seconds = to_wire_phase_seconds(m_day_phase_seconds, "day");
		m_wire_phase_durations.night_seconds = to_wire_phase_seconds(m_night_phase_seconds, "night");
		log::debug("sky: day phase {:.0f}s, night phase {:.0f}s of a {:.0f}s cycle", m_day_phase_seconds,
		           m_night_phase_seconds, m_config.day_cycle_seconds);
	}

	void sky_service::load(hb::shared::db::database& gamedata, const std::vector<map_identity>& maps,
	                       const std::unordered_map<std::int64_t, std::int64_t>& references)
	{
		m_references = references;
		// resume the clock (a single row; id 1)
		const hb::shared::db::row_set clock_rows =
			gamedata.select_rows(std::string(clock_table), {"time01"}, {{"id", clock_row_id}});
		if (!clock_rows.empty())
		{
			if (const auto* stored = std::get_if<double>(&clock_rows[0].cell(clock_rows.column("time01"))))
			{
				m_time01 = std::clamp(*stored, 0.0, 1.0);
				m_saved_time01 = *stored;
			}
		}
		else if (gamedata.insert(std::string(clock_table), {{"id", clock_row_id}, {"time01", m_time01}}) >= 0)
		{
			m_saved_time01 = m_time01;
		}
		// resume every map's weather; new maps start calm and roll their first goals immediately
		std::size_t resumed = 0;
		for (const map_identity& map : maps)
		{
			map_sky sky;
			sky.map_id = map.id;
			sky.name = map.name;
			const hb::shared::db::row_set rows = gamedata.select_rows(
				std::string(sky_table), {"clouds", "weather", "clouds_goal", "weather_goal"}, {{"map_id", map.id}});
			// Whether memory holds exactly what the row holds, so the first checkpoint can leave the row alone.
			bool as_stored = true;
			if (!rows.empty())
			{
				const hb::shared::db::row_set::row_view row = rows[0];
				const auto read = [&](std::string_view column, double fallback)
				{
					if (const auto* value = std::get_if<double>(&row.cell(rows.column(column))))
					{
						const double clamped = std::clamp(*value, 0.0, 1.0);
						as_stored = as_stored && clamped == *value;
						return clamped;
					}
					as_stored = false;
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
				sky.clouds.goal = roll_goal(m_config.cloud_weights, cloud_bands);
				sky.weather.goal = roll_goal(m_config.weather_weights, weather_bands);
				as_stored = gamedata.insert(std::string(sky_table), {{"map_id", map.id},
				                                                     {"clouds", sky.clouds.value},
				                                                     {"weather", sky.weather.value},
				                                                     {"clouds_goal", sky.clouds.goal},
				                                                     {"weather_goal", sky.weather.goal}}) >= 0;
			}
			if (as_stored)
			{
				sky.saved = image_of(sky);
			}
			m_maps.emplace(map.id, sky);
		}
		log::info("sky: clock resumed at t={:.3f}; {} map(s), {} resumed from gamedata", m_time01,
		          m_maps.size(), resumed);
		// snow lies on the maps that own their sky; a building shows its reference's
		std::vector<std::int64_t> sky_owners;
		for (const auto& [map_id, sky] : m_maps)
		{
			if (resolve_reference(map_id) == map_id)
			{
				sky_owners.push_back(map_id);
			}
		}
		m_snow.load(gamedata, sky_owners);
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
		if (m_clock_paused)
		{
			elapsed = 0.0; // held in place; the weather below still steps
		}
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
		for (auto& [map_id, sky] : m_maps)
		{
			bool moved = false;
			step_level(sky.clouds, m_config.cloud_weights, cloud_bands, now_seconds, moved);
			step_level(sky.weather, m_config.weather_weights, weather_bands, now_seconds, moved);
			if (moved)
			{
				sky.dirty = true;
			}
		}
		// the snow follows each sky owner's own precipitation
		m_snow.step(now_seconds, [this](std::int64_t map_id)
		{
			const auto found = m_maps.find(map_id);
			return found != m_maps.end() ? found->second.weather.value : 0.0;
		});
	}

	bool sky_service::force_weather(std::int64_t map_id, weather_kind kind, double intensity, double hold_seconds,
	                                double now_seconds)
	{
		const auto found = m_maps.find(map_id);
		if (found == m_maps.end())
		{
			return false;
		}
		const auto weather_index = static_cast<std::size_t>(kind);
		if (weather_index >= weather_band_count)
		{
			return false;
		}
		// Rain wants cover: each wetter band takes the next cloud band, the storms sharing the densest.
		const std::size_t cloud_index = std::min(weather_index, cloud_band_count - 1);
		const double share = std::clamp(intensity, 0.0, 1.0);
		const auto in_band = [share](const goal_band& band) { return band[0] + share * (band[1] - band[0]); };
		const auto hold = [now_seconds, hold_seconds](level_state& level, double value)
		{
			level.value = value;
			level.goal = value;
			level.dwell_until_seconds = now_seconds + std::max(0.0, hold_seconds);
		};
		map_sky& sky = found->second;
		hold(sky.weather, in_band(weather_bands[weather_index]));
		hold(sky.clouds, in_band(cloud_bands[cloud_index]));
		sky.dirty = true;
		return true;
	}

	bool sky_service::force_weather_level(std::int64_t map_id, double level, double hold_seconds, double now_seconds)
	{
		const double clamped = std::clamp(level, 0.0, 1.0);
		for (std::size_t index = 0; index < weather_band_count; ++index)
		{
			const goal_band& band = weather_bands[index];
			if (clamped <= band[1] || index + 1 == weather_band_count)
			{
				const double width = band[1] - band[0];
				const double share = width > 0.0 ? (clamped - band[0]) / width : 0.0;
				return force_weather(resolve_reference(map_id), static_cast<weather_kind>(index), share, hold_seconds,
				                     now_seconds);
			}
		}
		return false;
	}

	std::optional<double> sky_service::weather_level_of(std::int64_t map_id) const
	{
		const auto found = m_maps.find(resolve_reference(map_id));
		if (found == m_maps.end())
		{
			return std::nullopt;
		}
		return found->second.weather.value;
	}

	void sky_service::set_time01(double time01)
	{
		m_time01 = time01 - std::floor(time01);
	}

	void sky_service::step_level(level_state& level, std::span<const double> weights, std::span<const goal_band> bands,
	                             double now_seconds, bool& moved)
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
				level.goal = roll_goal(weights, bands);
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

	double sky_service::roll_goal(std::span<const double> weights, std::span<const goal_band> bands)
	{
		const std::size_t weight_count = weights.size();
		double total = 0.0;
		for (const double weight : weights)
		{
			total += weight;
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

	std::int64_t sky_service::resolve_reference(std::int64_t map_id) const
	{
		// A building inherits the weather of the first ancestor with no reference; the sim still runs on
		// each map's own row. The hop cap stops any cycle.
		std::int64_t resolved = map_id;
		for (int hop = 0; hop < max_reference_hops; ++hop)
		{
			const auto ref = m_references.find(resolved);
			if (ref == m_references.end() || ref->second == resolved)
			{
				break; // no reference (an outdoor map) or a self-reference: stop here
			}
			resolved = ref->second;
		}
		// a reference that is not a seeded map falls back to the map's own row
		return m_maps.contains(resolved) ? resolved : map_id;
	}

	sky_service::sky_levels sky_service::levels_of(std::int64_t map_id) const
	{
		const std::int64_t resolved = resolve_reference(map_id);
		const auto found = m_maps.find(resolved);
		if (found == m_maps.end())
		{
			return {};
		}
		// a resolved map's drifting 0..1 levels in the 0..255 wire form
		const map_sky& sky = found->second;
		sky_levels levels;
		levels.clouds = static_cast<std::uint8_t>(std::lround(sky.clouds.value * wire_level_max));
		levels.weather = static_cast<std::uint8_t>(std::lround(sky.weather.value * wire_level_max));
		levels.snow_depth = m_snow.depth_byte(resolved);
		levels.snow_falls = static_cast<std::uint8_t>(m_snow.snow_falls() ? 1 : 0);
		return levels;
	}

	std::vector<std::int64_t> sky_service::consume_dirty()
	{
		std::vector<std::int64_t> dirty;
		for (auto& [map_id, sky] : m_maps)
		{
			if (sky.dirty)
			{
				dirty.push_back(map_id);
				sky.dirty = false;
			}
		}
		return dirty;
	}

	bool sky_service::checkpoint_due(double now_seconds) const
	{
		if (m_checkpoint_forced)
		{
			return true;
		}
		return m_last_checkpoint_seconds >= 0.0
		    && now_seconds - m_last_checkpoint_seconds >= m_config.checkpoint_seconds;
	}

	const row_shape& sky_service::sky_row_shape()
	{
		static const row_shape shape{hb::shared::db::schema_kind::gamedata,
		                             std::string(sky_table),
		                             {"map_id", "clouds", "weather", "clouds_goal", "weather_goal"},
		                             {"map_id"}};
		return shape;
	}

	sky_service::sky_row_image sky_service::image_of(const map_sky& sky)
	{
		return sky_row_image{.clouds = sky.clouds.value,
		                     .weather = sky.weather.value,
		                     .clouds_goal = sky.clouds.goal,
		                     .weather_goal = sky.weather.goal};
	}

	std::optional<write_unit> sky_service::checkpoint_unit()
	{
		// the periodic checkpoint IS the crash tolerance (the server has no shutdown signal handler):
		// a kill loses at most checkpoint_seconds of sky drift, plus the worker's linger
		if (m_last_update_seconds >= 0.0)
		{
			m_last_checkpoint_seconds = m_last_update_seconds;
		}
		m_checkpoint_forced = false;
		// The maps whose row differs from what was last written, in key order.
		std::vector<map_sky*> changed;
		for (auto& [map_id, sky] : m_maps)
		{
			if (sky.checkpointed && sky.saved != image_of(sky))
			{
				changed.push_back(&sky);
			}
		}
		std::ranges::sort(changed, {}, &map_sky::map_id);
		const bool clock_moved = m_saved_time01 != m_time01;
		if (changed.empty() && !clock_moved)
		{
			return std::nullopt;
		}
		write_unit unit;
		unit.label = "sky checkpoint";
		unit.atomic = true; // the clock and the weather land together
		unit.ops.reserve(changed.size() + 1);
		if (clock_moved)
		{
			unit.ops.push_back(write_op{write_kind::update, hb::shared::db::schema_kind::gamedata,
			                            std::string(clock_table), {{"time01", m_time01}}, {{"id", clock_row_id}}});
			m_saved_time01 = m_time01;
		}
		// Side by side and of one shape, so the worker sends them as ONE multi-row upsert.
		for (map_sky* sky : changed)
		{
			const sky_row_image image = image_of(*sky);
			unit.ops.push_back(shaped_row(write_kind::overwrite, sky_row_shape(),
			                              {sky->map_id, image.clouds, image.weather, image.clouds_goal,
			                               image.weather_goal}));
			sky->saved = image;
		}
		return unit;
	}

	void sky_service::checkpoint_refused()
	{
		m_saved_time01.reset();
		for (auto& [map_id, sky] : m_maps)
		{
			sky.saved.reset();
		}
	}

	std::optional<std::vector<std::int64_t>> sky_service::read_world_map_ids(row_source& source)
	{
		const std::optional<hb::shared::db::row_set> rows =
			source.select(hb::shared::db::schema_kind::world, "maps", {"id"}, {});
		if (!rows.has_value())
		{
			return std::nullopt;
		}
		std::vector<std::int64_t> ids;
		ids.reserve(rows->size());
		for (const hb::shared::db::row_set::row_view row : *rows)
		{
			ids.push_back(row.int64(0));
		}
		return ids;
	}

	void sky_service::drop_missing_maps(const std::vector<std::int64_t>& present)
	{
		m_snow.drop_missing_maps(present); // its rows go with the map too
		for (auto& [map_id, sky] : m_maps)
		{
			if (!sky.checkpointed || std::ranges::find(present, sky.map_id) != present.end())
			{
				continue;
			}
			sky.checkpointed = false;
			// The checkpoint that can now land is worth sending at once, not a period later.
			m_checkpoint_forced = true;
			log::warning("sky: map '{}' (id {}) is gone from hb_world - its weather is no longer checkpointed",
			             sky.name, sky.map_id);
		}
	}

#ifdef DEF_CLAUDE_TESTING
	bool sky_service::self_test_checkpoint()
	{
		using hb::shared::db::failure_kind;
		using hb::shared::db::schema_kind;
		using call = scripted_persistence_backend::call;
		using script = std::vector<scripted_persistence_backend::scripted_failure>;
		hb::shared::util::self_test_checks check;

		persistence_settings fast;
		fast.flush_linger = std::chrono::milliseconds{1};

		constexpr std::int64_t map_count = 4;
		constexpr double level_per_map = 0.1; // map N rests at N tenths, so every row differs
		constexpr double moved_step = 0.05;
		const auto name_of = [](std::int64_t id) { return std::format("map{}", id); };
		// Maps 1..map_count and the clock as load() resumes them: memory equal to the stored rows.
		const auto resume = [&name_of](sky_service& sky)
		{
			for (std::int64_t id = 1; id <= map_count; ++id)
			{
				map_sky entry;
				entry.map_id = id;
				entry.name = name_of(id);
				entry.clouds.value = level_per_map * static_cast<double>(id);
				entry.clouds.goal = entry.clouds.value;
				entry.saved = image_of(entry);
				sky.m_maps.emplace(id, entry);
			}
			sky.m_saved_time01 = sky.m_time01;
		};
		const auto move_map = [](sky_service& sky, std::int64_t id)
		{
			sky.m_maps.at(id).clouds.value += moved_step;
		};
		const auto move_clock = [](sky_service& sky) { sky.m_time01 += moved_step; };
		const auto writes_clock = [](const write_unit& unit)
		{
			const write_op& first = unit.ops.front();
			return first.shape == nullptr && first.kind == write_kind::update && first.table == clock_table;
		};
		// The map ids a unit's shaped rows carry, in order.
		const auto map_ids_of = [](const write_unit& unit)
		{
			std::vector<std::int64_t> ids;
			for (const write_op& op : unit.ops)
			{
				if (op.shape == &sky_row_shape() && op.kind == write_kind::overwrite)
				{
					ids.push_back(std::get<std::int64_t>(op.row.front()));
				}
			}
			return ids;
		};
		using id_list = std::vector<std::int64_t>;
		const std::string clock_entry = std::format("{}:{}", clock_table, clock_row_id);
		const auto sky_entry = [](std::int64_t id) { return std::format("{}:{}", sky_table, id); };

		// What a checkpoint holds: nothing after a resume, the clock alone, then only the maps that moved.
		{
			sky_service sky{sky_config{}};
			resume(sky);
			check(!sky.checkpoint_unit().has_value(),
			      "sky checkpoint: the first one after a resume writes nothing while nothing has moved");
			move_clock(sky);
			const std::optional<write_unit> clock_only = sky.checkpoint_unit();
			check(clock_only.has_value() && clock_only->atomic && clock_only->ops.size() == 1 &&
			          writes_clock(*clock_only),
			      "sky checkpoint: with no map changed it is the clock alone");
			move_clock(sky);
			move_map(sky, 4);
			move_map(sky, 2);
			const std::optional<write_unit> mixed = sky.checkpoint_unit();
			check(mixed.has_value() && mixed->atomic && mixed->ops.size() == 3 && writes_clock(*mixed) &&
			          map_ids_of(*mixed) == id_list{2, 4},
			      "sky checkpoint: changed and unchanged maps - only the changed ones ride with the clock, in key order");
			check(mixed.has_value() && bulk_run_length(std::span<const write_op>(mixed->ops).subspan(1)) == 2,
			      "sky checkpoint: the changed maps are one run, so one multi-row write");
			check(!sky.checkpoint_unit().has_value(),
			      "sky checkpoint: what was just written is not written again");
			sky.m_maps.at(1).weather.goal += moved_step;
			const std::optional<write_unit> goal_only = sky.checkpoint_unit();
			check(goal_only.has_value() && goal_only->ops.size() == 1 && map_ids_of(*goal_only) == id_list{1},
			      "sky checkpoint: a new goal alone changes a map's row, and a clock that stood still is left out");
		}

		// Through the worker: every map as one multi-row write beside the clock, then one map as a lone upsert.
		{
			auto backend = std::make_unique<scripted_persistence_backend>(script{});
			scripted_persistence_backend& fake = *backend;
			persistence_worker worker(std::move(backend), fast);
			check(worker.start(), "sky checkpoint landing: the worker starts");
			sky_service sky{sky_config{}};
			resume(sky);
			move_clock(sky);
			for (std::int64_t id = 1; id <= map_count; ++id)
			{
				move_map(sky, id);
			}
			std::optional<write_unit> every_map = sky.checkpoint_unit();
			move_clock(sky);
			move_map(sky, 2);
			std::optional<write_unit> one_map = sky.checkpoint_unit();
			const bool built = every_map.has_value() && one_map.has_value();
			if (built)
			{
				worker.enqueue(std::move(*every_map));
				worker.enqueue(std::move(*one_map));
			}
			worker.pump();
			worker.stop_and_drain();
			const std::vector<std::string> expected = {clock_entry,  sky_entry(1), sky_entry(2), sky_entry(3),
			                                           sky_entry(4), clock_entry,  sky_entry(2)};
			check(built && fake.landed() == expected && worker.stats().dropped_ops == 0,
			      "sky checkpoint landing: the clock and every changed map land, in order");
			check(fake.runs() == 1 && fake.run_statements() == static_cast<std::size_t>(map_count),
			      "sky checkpoint landing: the maps go as ONE multi-row write, a lone changed map as one upsert");
			const std::optional<hb::shared::db::row_set> stored =
				fake.store().select(schema_kind::gamedata, std::string(sky_table), {"clouds"}, {{"map_id", std::int64_t{2}}});
			check(stored.has_value() && stored->size() == 1 &&
			          (*stored)[0].real(0) == sky.m_maps.at(2).clouds.value,
			      "sky checkpoint landing: the lone upsert overwrote the row its map already had");
		}

		// Atomic: a refused map row takes the clock and every other map of that checkpoint with it.
		{
			constexpr std::size_t refused_execute = 3; // the clock, map 1, then map 2
			auto backend = std::make_unique<scripted_persistence_backend>(
				script{{call::execute, refused_execute, failure_kind::refused, 0}});
			const scripted_persistence_backend& fake = *backend;
			persistence_worker worker(std::move(backend), fast);
			check(worker.start(), "sky checkpoint atomicity: the worker starts");
			sky_service sky{sky_config{}};
			resume(sky);
			move_clock(sky);
			for (std::int64_t id = 1; id <= map_count; ++id)
			{
				move_map(sky, id);
			}
			std::optional<write_unit> unit = sky.checkpoint_unit();
			bool told = false;
			if (unit.has_value())
			{
				unit->on_refused = [&told] { told = true; };
				worker.enqueue(std::move(*unit));
			}
			worker.pump();
			worker.stop_and_drain();
			check(fake.landed().empty() && fake.commits() == 0 &&
			          worker.stats().dropped_ops == static_cast<std::uint64_t>(map_count) + 1,
			      "sky checkpoint atomicity: the clock and the weather land together or not at all");
			check(told, "sky checkpoint atomicity: the tick is told its checkpoint was refused");
		}

		// A map deleted from hb_world: its upsert is refused by the key to maps, the checkpoint is dropped once,
		// and the next one goes without that map.
		{
			constexpr std::int64_t missing_id = 3;
			constexpr int no_referenced_row = 1452; // MySQL's ER_NO_REFERENCED_ROW_2
			// Executes before the missing map's row: the world's maps, their one removal, the clock, maps 1 and 2.
			constexpr std::size_t refused_execute = static_cast<std::size_t>(map_count + 1 + 1 + missing_id);
			auto backend = std::make_unique<scripted_persistence_backend>(
				script{{call::execute, refused_execute, failure_kind::refused, no_referenced_row}});
			scripted_persistence_backend& fake = *backend;
			persistence_worker worker(std::move(backend), fast);
			check(worker.start(), "sky checkpoint missing map: the worker starts");
			write_unit world_maps;
			world_maps.label = "world maps";
			for (std::int64_t id = 1; id <= map_count; ++id)
			{
				world_maps.ops.push_back(write_op{write_kind::insert, schema_kind::world, "maps", {{"id", id}}, {{"id", id}}});
			}
			world_maps.ops.push_back(write_op{write_kind::remove, schema_kind::world, "maps", {}, {{"id", missing_id}}});
			worker.enqueue(std::move(world_maps));

			sky_service sky{sky_config{}};
			resume(sky);
			bool answered = false;
			// world_runtime's enqueue_sky_checkpoint and on_sky_checkpoint_refused, over the fake's store.
			const auto enqueue_checkpoint = [&sky, &worker, &fake, &answered]
			{
				std::optional<write_unit> unit = sky.checkpoint_unit();
				if (!unit.has_value())
				{
					return false;
				}
				unit->on_refused = [&sky, &worker, &fake, &answered]
				{
					sky.checkpoint_refused();
					worker.enqueue(read_job{"sky maps", [&sky, &fake, &answered](hb::shared::db::connection&)
					                        {
						                        const std::optional<id_list> present = read_world_map_ids(fake.store());
						                        return persistence_completion([&sky, &answered, present]
						                                                      {
							                                                      if (present.has_value())
							                                                      {
								                                                      sky.drop_missing_maps(*present);
							                                                      }
							                                                      answered = true;
						                                                      });
					                        }});
				};
				worker.enqueue(std::move(*unit));
				return true;
			};
			move_clock(sky);
			for (std::int64_t id = 1; id <= map_count; ++id)
			{
				move_map(sky, id);
			}
			const bool first = enqueue_checkpoint();
			constexpr std::chrono::seconds answer_bound{10};
			const auto deadline = std::chrono::steady_clock::now() + answer_bound;
			while (!answered && std::chrono::steady_clock::now() < deadline)
			{
				worker.pump();
				std::this_thread::sleep_for(std::chrono::milliseconds{1});
			}
			check(first && answered && !sky.m_maps.at(missing_id).checkpointed &&
			          sky.m_maps.at(1).checkpointed && sky.checkpoint_due(0.0),
			      "sky checkpoint missing map: a refusal drops only the map hb_world lost, and the retry is due at once");
			const bool retried = enqueue_checkpoint();
			move_map(sky, missing_id);
			const bool wrote_missing = sky.checkpoint_unit().has_value();
			worker.pump();
			worker.stop_and_drain();
			std::vector<std::string> expected;
			for (std::int64_t id = 1; id <= map_count; ++id)
			{
				expected.push_back(std::format("maps:{}", id));
			}
			expected.push_back(std::format("maps:{}", missing_id));
			expected.insert(expected.end(), {clock_entry, sky_entry(1), sky_entry(2), sky_entry(4)});
			check(retried && fake.landed() == expected &&
			          worker.stats().dropped_ops == static_cast<std::uint64_t>(map_count) + 1,
			      "sky checkpoint missing map: the refused checkpoint lands nothing, the next lands the clock and "
			      "every other map");
			check(!wrote_missing,
			      "sky checkpoint missing map: the lost map's weather still moves and is never written again");
		}

		return check.ok();
	}
#endif

} // namespace hb::server
