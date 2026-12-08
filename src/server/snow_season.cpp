#include "snow_season.h"

#include "shared/util/log.h"
#include "shared/util/unix_time.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <exception>
#include <format>
#include <string_view>
#include <system_error>
#include <utility>

namespace hb::server
{

	// The month curve's and the date text's helpers: free functions no other file calls.
	namespace
	{

		constexpr double depth_full = 1.0; // the deepest snow the look allows
		// smoothstep's polynomial, 3t^2 - 2t^3: eases a ramp in and out
		constexpr double smoothstep_square = 3.0;
		constexpr double smoothstep_cube = 2.0;

		[[nodiscard]] double eased(double t)
		{
			const double c = std::clamp(t, 0.0, 1.0);
			return c * c * (smoothstep_square - smoothstep_cube * c);
		}

		[[nodiscard]] double lerp(double from, double to, double t)
		{
			return from + (to - from) * t;
		}

		// "YYYY-MM-DD": the dash positions and the whole length.
		constexpr std::size_t date_length = 10;
		constexpr std::size_t year_digits = 4;
		constexpr std::size_t month_at = 5;
		constexpr std::size_t day_at = 8;
		constexpr std::size_t pair_digits = 2;
		constexpr char date_dash = '-';

		[[nodiscard]] std::optional<int> digits_at(std::string_view text, std::size_t at, std::size_t count)
		{
			int value = 0;
			const char* first = text.data() + at;
			const char* last = first + count;
			const std::from_chars_result parsed = std::from_chars(first, last, value);
			if (parsed.ec != std::errc{} || parsed.ptr != last || value < 0)
			{
				return std::nullopt;
			}
			return value;
		}

	} // namespace

	snow_config parse_snow_config(const nlohmann::json& snow)
	{
		snow_config config;
		if (!snow.is_object())
		{
			return config;
		}
		const auto read_fraction = [&](std::string_view key, double fallback)
		{
			return std::clamp(snow.value(key, fallback), 0.0, depth_full);
		};
		const auto read_positive = [&](std::string_view key, double fallback)
		{
			const double value = snow.value(key, fallback);
			if (!(value > 0.0))
			{
				log::warning("sky.snow config: '{}' must be positive; keeping {}", key, fallback);
				return fallback;
			}
			return value;
		};
		config.hold_light = read_fraction("hold_light", config.hold_light);
		config.hold_deep = read_fraction("hold_deep", config.hold_deep);
		config.deep_ramp_days = read_positive("deep_ramp_days", config.deep_ramp_days);
		config.storm_cap_light = read_fraction("storm_cap_light", config.storm_cap_light);
		config.storm_cap_deep = read_fraction("storm_cap_deep", config.storm_cap_deep);
		config.snowfall_weather = read_fraction("snowfall_weather", config.snowfall_weather);
		config.heavy_weather = read_positive("heavy_weather", config.heavy_weather);
		config.build_up_hours = read_positive("build_up_hours", config.build_up_hours);
		config.settle_hours = read_positive("settle_hours", config.settle_hours);
		config.melt_per_day = read_positive("melt_per_day", config.melt_per_day);
		config.ease_depth = read_positive("ease_depth", config.ease_depth);
		config.push_min_seconds = std::max(0.0, snow.value("push_min_seconds", config.push_min_seconds));
		config.save_min_seconds = std::max(0.0, snow.value("save_min_seconds", config.save_min_seconds));
		return config;
	}

	season_point season_at(const snow_config& config, std::chrono::year_month_day date, double day_fraction)
	{
		namespace chrono = std::chrono;
		const chrono::month month = date.month();
		const double days_in = static_cast<double>(static_cast<unsigned>(date.day())) - 1.0 + day_fraction;
		const double month_days = static_cast<double>(
			static_cast<unsigned>(chrono::year_month_day_last{date.year(), chrono::month_day_last{month}}.day()));
		season_point point;
		double storm_cap = 0.0;
		if (month == chrono::November)
		{
			point.hold = config.hold_light * eased(days_in / month_days);
			storm_cap = config.storm_cap_light;
		}
		else if (month == chrono::December)
		{
			point.hold = lerp(config.hold_light, config.hold_deep, eased(days_in / config.deep_ramp_days));
			storm_cap = config.storm_cap_deep;
		}
		else if (month == chrono::January)
		{
			point.hold = config.hold_deep;
			storm_cap = config.storm_cap_deep;
		}
		else if (month == chrono::February)
		{
			point.hold = config.hold_deep * (1.0 - eased(days_in / month_days));
			storm_cap = config.storm_cap_light;
		}
		else
		{
			return point; // March to October: rain, no hold, no cap
		}
		point.snow_falls = true;
		point.cap = std::min(depth_full, point.hold + storm_cap);
		return point;
	}

	std::optional<std::chrono::year_month_day> parse_season_date(std::string_view text)
	{
		namespace chrono = std::chrono;
		// each dash sits just before the month and the day
		if (text.size() != date_length || text[month_at - 1] != date_dash || text[day_at - 1] != date_dash)
		{
			return std::nullopt;
		}
		const std::optional<int> year = digits_at(text, 0, year_digits);
		const std::optional<int> month = digits_at(text, month_at, pair_digits);
		const std::optional<int> day = digits_at(text, day_at, pair_digits);
		if (!year.has_value() || !month.has_value() || !day.has_value())
		{
			return std::nullopt;
		}
		const chrono::year_month_day date{chrono::year{*year}, chrono::month{static_cast<unsigned>(*month)},
		                                  chrono::day{static_cast<unsigned>(*day)}};
		if (!date.ok())
		{
			return std::nullopt;
		}
		return date;
	}

	std::string format_season_date(std::chrono::year_month_day date)
	{
		return std::format("{:04}-{:02}-{:02}", static_cast<int>(date.year()), static_cast<unsigned>(date.month()),
		                   static_cast<unsigned>(date.day()));
	}

	snow_season::snow_season(const snow_config& config) : m_config(config)
	{
		// resolved once: the per-tick calendar never throws
		try
		{
			m_zone = std::chrono::current_zone();
		}
		catch (const std::exception&)
		{
			m_zone = nullptr;
			log::warning("snow: no time-zone database; the season follows the UTC date");
		}
		refresh_calendar();
	}

	void snow_season::reconfigure(const snow_config& config)
	{
		m_config = config;
		refresh_calendar(); // the month curve may have moved
	}

	const row_shape& snow_season::snow_row_shape()
	{
		// keyed by its UNIQUE map_id: the row id is generated on the first write and never written here
		static const row_shape shape{hb::shared::db::schema_kind::gamedata,
		                             std::string(snow_table),
		                             {"map_id", "snow_depth", "snowing_since", "updated_at"},
		                             {"map_id"}};
		return shape;
	}

	double snow_season::depth_of(const map_snow& snow)
	{
		return std::clamp(snow.pack + snow.fresh, 0.0, depth_full);
	}

	std::uint8_t snow_season::to_wire(double depth)
	{
		return static_cast<std::uint8_t>(std::lround(std::clamp(depth, 0.0, depth_full) * wire_depth_max));
	}

	snow_season::snow_image snow_season::image_of(const map_snow& snow)
	{
		return snow_image{.depth = depth_of(snow), .snowing_since = snow.snowing_since};
	}

	void snow_season::load(hb::shared::db::database& gamedata, std::span<const std::int64_t> map_ids)
	{
		for (const std::int64_t map_id : map_ids)
		{
			map_snow snow;
			snow.saved = snow_image{}; // no row is a bare map: nothing to write until snow falls
			m_maps.emplace(map_id, snow);
		}
		const hb::shared::db::row_set rows =
			gamedata.select_rows(std::string(snow_table), {"map_id", "snow_depth", "snowing_since"}, {});
		std::size_t resumed = 0;
		if (!rows.empty())
		{
			const hb::shared::db::column_index map_column = rows.column("map_id");
			const hb::shared::db::column_index depth_column = rows.column("snow_depth");
			const hb::shared::db::column_index since_column = rows.column("snowing_since");
			for (const hb::shared::db::row_set::row_view row : rows)
			{
				const auto* map_id = std::get_if<std::int64_t>(&row.cell(map_column));
				const auto* depth = std::get_if<double>(&row.cell(depth_column));
				if (map_id == nullptr || depth == nullptr)
				{
					continue;
				}
				const auto found = m_maps.find(*map_id);
				if (found == m_maps.end())
				{
					continue; // a building or an unloaded map: its row is left as it is
				}
				map_snow& snow = found->second;
				if (const auto* since = std::get_if<std::int64_t>(&row.cell(since_column)))
				{
					snow.snowing_since = *since;
				}
				place_depth(snow, *depth, snow.snowing_since.has_value());
				snow.row_exists = true;
				snow.pushed_byte = to_wire(depth_of(snow));
				snow.saved = snow_image{.depth = *depth, .snowing_since = snow.snowing_since};
				++resumed;
			}
		}
		log::info("snow: {} map(s), {} resumed from gamedata; the season runs on {} ({})", m_maps.size(), resumed,
		          format_season_date(season_date()), m_season.snow_falls ? "snow" : "rain");
	}

	void snow_season::refresh_calendar()
	{
		namespace chrono = std::chrono;
		const chrono::system_clock::time_point now = chrono::system_clock::now();
		// the UTC day stands in when the host has no time-zone database
		chrono::local_time<chrono::system_clock::duration> local{now.time_since_epoch()};
		if (m_zone != nullptr)
		{
			local = m_zone->to_local(now);
		}
		const chrono::local_days day = chrono::floor<chrono::days>(local);
		m_local_date = chrono::year_month_day{day};
		m_day_fraction = chrono::duration<double>(local - day).count() / seconds_per_day;
		const bool snowed = m_season.snow_falls;
		m_season = season_at(m_config, season_date(), m_day_fraction);
		if (m_season.snow_falls != snowed)
		{
			// snow_falls rides every map's push: each map's players hear the flip now
			for (auto& [map_id, snow] : m_maps)
			{
				m_dirty.push_back(map_id);
			}
		}
	}

	void snow_season::step(double now_seconds, const std::function<double(std::int64_t)>& weather_of)
	{
		if (m_last_step_seconds < 0.0)
		{
			m_last_step_seconds = now_seconds;
		}
		const double elapsed = std::clamp(now_seconds - m_last_step_seconds, 0.0, max_step_seconds);
		m_last_step_seconds = now_seconds;
		refresh_calendar();
		for (auto& [map_id, snow] : m_maps)
		{
			step_map(snow, weather_of(map_id), elapsed);
			const std::uint8_t byte = to_wire(depth_of(snow));
			if (byte != snow.pushed_byte && now_seconds - snow.last_push_seconds >= m_config.push_min_seconds)
			{
				snow.pushed_byte = byte;
				snow.last_push_seconds = now_seconds;
				m_dirty.push_back(map_id);
			}
		}
	}

	void snow_season::step_map(map_snow& snow, double weather, double elapsed_seconds)
	{
		const bool snowing = m_season.snow_falls && weather >= m_config.snowfall_weather;
		if (snowing && !snow.snowing_since.has_value())
		{
			snow.snowing_since = hb::shared::util::to_db(hb::shared::util::now_unix_seconds());
		}
		else if (!snowing)
		{
			snow.snowing_since.reset();
		}
		if (elapsed_seconds <= 0.0)
		{
			return;
		}
		// snowfall builds toward the cap, faster the heavier it falls
		const double depth = snow.pack + snow.fresh;
		if (snowing && depth < m_season.cap)
		{
			const double fill_rate = m_season.cap / (m_config.build_up_hours * seconds_per_hour);
			const double strength = weather / m_config.heavy_weather;
			snow.fresh += std::min(m_season.cap - depth, fill_rate * strength * elapsed_seconds);
		}
		if (snow.pack < m_season.hold)
		{
			// fallen snow up to the hold stays
			const double kept = std::min(snow.fresh, m_season.hold - snow.pack);
			snow.pack += kept;
			snow.fresh -= kept;
		}
		else if (snow.pack > m_season.hold)
		{
			// a hold dropping below the settled snow (late February, March on) melts it over days
			snow.pack = ease_toward(snow.pack, m_season.hold, m_config.melt_per_day / seconds_per_day, elapsed_seconds);
		}
		// a storm's excess settles back over hours once it stops, or once the cap drops below it
		const double fresh_ceiling = snowing ? std::max(0.0, m_season.cap - snow.pack) : 0.0;
		if (snow.fresh > fresh_ceiling)
		{
			const double reference_cap = std::max({m_config.storm_cap_deep, m_config.storm_cap_light, arrived_depth});
			const double settle_rate = reference_cap / (m_config.settle_hours * seconds_per_hour);
			snow.fresh = ease_toward(snow.fresh, fresh_ceiling, settle_rate, elapsed_seconds);
		}
		snow.pack = std::clamp(snow.pack, 0.0, depth_full);
		snow.fresh = std::clamp(snow.fresh, 0.0, depth_full - snow.pack);
	}

	double snow_season::ease_toward(double value, double target, double rate, double elapsed_seconds) const
	{
		const double remaining = std::abs(target - value);
		if (remaining <= arrived_depth)
		{
			return target;
		}
		const double slow = std::clamp(remaining / m_config.ease_depth, ease_floor, 1.0);
		const double moved = std::min(remaining, rate * slow * elapsed_seconds);
		return target > value ? value + moved : value - moved;
	}

	void snow_season::place_depth(map_snow& snow, double depth, bool storming) const
	{
		// Only depth is stored, not its split: settled is the safe reading, as a restart must never take days of
		// snow away in hours. A storm still falling keeps its reach over the hold as fresh snow.
		const double clamped = std::clamp(depth, 0.0, depth_full);
		snow.fresh = 0.0;
		if (storming)
		{
			const double storm_reach = std::max(0.0, m_season.cap - m_season.hold);
			snow.fresh = std::min(std::max(0.0, clamped - m_season.hold), storm_reach);
		}
		snow.pack = clamped - snow.fresh;
	}

	std::optional<double> snow_season::depth_of(std::int64_t map_id) const
	{
		const auto found = m_maps.find(map_id);
		if (found == m_maps.end())
		{
			return std::nullopt;
		}
		return depth_of(found->second);
	}

	std::uint8_t snow_season::depth_byte(std::int64_t map_id) const
	{
		const auto found = m_maps.find(map_id);
		if (found == m_maps.end())
		{
			return 0;
		}
		return to_wire(depth_of(found->second));
	}

	bool snow_season::set_depth(std::int64_t map_id, double depth)
	{
		const auto found = m_maps.find(map_id);
		if (found == m_maps.end())
		{
			return false;
		}
		map_snow& snow = found->second;
		place_depth(snow, depth, false); // a GM's snow is settled: in March it melts over days
		snow.pushed_byte = to_wire(depth_of(snow));
		snow.save_now = true;
		m_dirty.push_back(map_id);
		return true;
	}

	void snow_season::set_date_override(std::optional<std::chrono::year_month_day> date)
	{
		m_date_override = date;
		refresh_calendar();
		log::info("snow: the season runs on {} ({}){}", format_season_date(season_date()),
		          m_season.snow_falls ? "snow" : "rain", m_date_override.has_value() ? ", set by a GM" : "");
	}

	std::vector<std::int64_t> snow_season::consume_dirty()
	{
		return std::exchange(m_dirty, {});
	}

	bool snow_season::save_due(double now_seconds) const
	{
		return now_seconds - m_last_save_scan_seconds >= save_scan_seconds;
	}

	std::optional<write_unit> snow_season::save_unit(double now_seconds, bool all)
	{
		m_last_save_scan_seconds = now_seconds;
		const std::int64_t updated_at = hb::shared::util::to_db(hb::shared::util::now_unix_seconds());
		write_unit unit;
		unit.label = "snow save";
		unit.atomic = true; // one refusal (a map gone from hb_world) drops the whole save, then the map leaves it
		for (auto& [map_id, snow] : m_maps)
		{
			const snow_image image = image_of(snow);
			if (!snow.checkpointed || snow.saved == image)
			{
				continue;
			}
			const bool throttled = snow.saved_ever && now_seconds - snow.last_save_seconds < m_config.save_min_seconds;
			if (throttled && !all && !snow.save_now)
			{
				continue;
			}
			// Side by side and of one shape, so the worker sends them as ONE multi-row upsert.
			const hb::shared::db::value since = image.snowing_since.has_value()
			                                        ? hb::shared::db::value{*image.snowing_since}
			                                        : hb::shared::db::value{nullptr};
			unit.ops.push_back(shaped_row(write_kind::overwrite, snow_row_shape(),
			                              {map_id, image.depth, since, updated_at}));
			snow.saved = image;
			snow.last_save_seconds = now_seconds;
			snow.saved_ever = true;
			snow.row_exists = true;
			snow.save_now = false;
		}
		if (unit.ops.empty())
		{
			return std::nullopt;
		}
		return unit;
	}

	void snow_season::save_refused()
	{
		for (auto& [map_id, snow] : m_maps)
		{
			// a bare map that never had a row has nothing to rewrite
			if (snow.row_exists || snow.saved != snow_image{})
			{
				snow.saved.reset();
			}
		}
	}

	void snow_season::drop_missing_maps(const std::vector<std::int64_t>& present)
	{
		for (auto& [map_id, snow] : m_maps)
		{
			if (!snow.checkpointed || std::ranges::find(present, map_id) != present.end())
			{
				continue;
			}
			snow.checkpointed = false;
			log::warning("snow: map id {} is gone from hb_world - its snow is no longer saved", map_id);
		}
	}

} // namespace hb::server
