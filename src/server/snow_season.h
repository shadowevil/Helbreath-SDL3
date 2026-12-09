#pragma once

#include "persistence_unit.h"

#include "shared/db/database.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hb::server
{

	// HB-0905: the seasonal snow depth per map (plans/snow.md sect. 3). The season (the server's real date, November
	// to February) only decides whether precipitation falls as snow, the month's hold level and its storm cap; snow
	// is added only while it falls, settles back to the hold, and melts when the hold drops below it.

	// worldserver.json "sky.snow" (live): the month curve, the caps and the rates. Depth runs 0 (bare) .. 1.
	struct snow_config
	{
		double hold_light = 0.30;        // the hold at the end of November, where December's ramp starts
		double hold_deep = 0.65;         // the hold after December's ramp and through January
		double deep_ramp_days = 7.0;     // December's ramp from hold_light to hold_deep
		double storm_cap_light = 0.25;   // a storm's reach above the hold in November and February
		double storm_cap_deep = 0.30;    // and in December and January
		double snowfall_weather = 0.15;  // the weather level (0..1) from which precipitation falls: drizzle's floor
		double heavy_weather = 0.75;     // the weather level that counts as heavy snowfall (the heavy band's middle)
		double build_up_hours = 2.0;     // heavy snowfall fills bare ground to the cap in this long
		double settle_hours = 4.0;       // a full deep storm cap settles back to the hold in about this long
		double melt_per_day = 0.1;       // depth lost per day while the hold is below the settled snow
		double ease_depth = 0.05;        // within this of its target, settling and melting slow down
		double push_min_seconds = 15.0;  // a map's depth change goes to its players at most this often
		double save_min_seconds = 60.0;  // a map's season_map_state row is written at most this often

		[[nodiscard]] bool operator==(const snow_config&) const = default;
	};

	// Parses the "sky.snow" block (missing keys keep the defaults above; never throws).
	[[nodiscard]] snow_config parse_snow_config(const nlohmann::json& snow);

	// What one moment of the season allows.
	struct season_point
	{
		bool snow_falls = false; // precipitation falls as snow
		double hold = 0.0;       // fallen snow up to this stays between snowfalls
		double cap = 0.0;        // snowfall builds up to this (hold + storm cap, at most 1)
	};

	// The season on `date`, `day_fraction` (0..1) of the way through that day: the eased month curve.
	[[nodiscard]] season_point season_at(const snow_config& config, std::chrono::year_month_day date,
	                                     double day_fraction);

	// "YYYY-MM-DD" as a valid calendar date; nullopt otherwise (29 February only in a leap year).
	[[nodiscard]] std::optional<std::chrono::year_month_day> parse_season_date(std::string_view text);
	// A date as "YYYY-MM-DD".
	[[nodiscard]] std::string format_season_date(std::chrono::year_month_day date);

	class snow_season
	{
	public:
		explicit snow_season(const snow_config& config);
		void reconfigure(const snow_config& config);

		// Boot only: every stored row of the maps in `map_ids` (the maps that own their sky); other rows are left.
		// Downtime is not caught up: a map resumes at the depth it was saved with.
		void load(hb::shared::db::database& gamedata, std::span<const std::int64_t> map_ids);

		// Advances every map by the real time since the last step; `weather_of` answers a map's weather level (0..1).
		void step(double now_seconds, const std::function<double(std::int64_t)>& weather_of);

		// A map's depth (0..1); nullopt for a map the season does not hold.
		[[nodiscard]] std::optional<double> depth_of(std::int64_t map_id) const;
		// The depth in its wire form, 0..255; 0 for a map the season does not hold.
		[[nodiscard]] std::uint8_t depth_byte(std::int64_t map_id) const;
		[[nodiscard]] bool snow_falls() const
		{
			return m_season.snow_falls;
		}
		[[nodiscard]] const season_point& season() const
		{
			return m_season;
		}

		// GM: a map's depth now (clamped to 0..1); pushed and saved at once. False for a map the season does not hold.
		bool set_depth(std::int64_t map_id, double depth);

		// The date the season runs on for this server run instead of the real one; nullopt returns to the real date.
		void set_date_override(std::optional<std::chrono::year_month_day> date);
		[[nodiscard]] bool date_overridden() const
		{
			return m_date_override.has_value();
		}
		// The date the season runs on now (the override, else the server's local date).
		[[nodiscard]] std::chrono::year_month_day season_date() const
		{
			return m_date_override.value_or(m_local_date);
		}

		// The maps whose snow must be pushed now (a depth byte that moved past its throttle, a GM set, a season
		// flip), by id; each comes back once.
		[[nodiscard]] std::vector<std::int64_t> consume_dirty();

		// Whether a save scan is due; save_unit() restamps it. `all` (clean shutdown) ignores the per-map throttle.
		[[nodiscard]] bool save_due(double now_seconds) const;
		// One multi-row upsert of the maps whose row differs from what was last written; nullopt when none.
		[[nodiscard]] std::optional<write_unit> save_unit(double now_seconds, bool all);
		// The worker refused a save: nothing counts as written, so the next one writes it all.
		void save_refused();
		// The maps that are not among `present` leave the save: their row went with the map.
		void drop_missing_maps(const std::vector<std::int64_t>& present);

	private:
		// One season_map_state row's values, as stored (updated_at aside).
		struct snow_image
		{
			double depth = 0.0;
			std::optional<std::int64_t> snowing_since; // unix seconds; empty = not snowing

			[[nodiscard]] bool operator==(const snow_image&) const = default;
		};
		struct map_snow
		{
			// The depth is pack + fresh: pack is fallen snow within the hold (it melts when the hold drops below it),
			// fresh is a storm's excess above it (it settles back in hours).
			double pack = 0.0;
			double fresh = 0.0;
			// when the current snowfall began (unix seconds); kept across a restart while it still snows, and a stored
			// one tells load() a storm was in progress
			std::optional<std::int64_t> snowing_since;
			std::uint8_t pushed_byte = 0;
			double last_push_seconds = 0.0;
			std::optional<snow_image> saved; // empty = unknown, so the next save writes it
			double last_save_seconds = 0.0;
			bool save_now = false;
			bool saved_ever = false; // the per-map throttle starts at the first write
			bool row_exists = false; // read at boot or queued since: a refused save rewrites it
			bool checkpointed = true; // false once the map is gone from hb_world
		};

		[[nodiscard]] static const row_shape& snow_row_shape();
		[[nodiscard]] static double depth_of(const map_snow& snow);
		[[nodiscard]] static std::uint8_t to_wire(double depth);
		[[nodiscard]] static snow_image image_of(const map_snow& snow);

		// The local date and time of day, then the season on the date in force; a snow/rain flip pushes every map.
		void refresh_calendar();
		void step_map(map_snow& snow, double weather, double elapsed_seconds);
		// `value` toward `target` at `rate` per second, slowing within ease_depth of it.
		[[nodiscard]] double ease_toward(double value, double target, double rate, double elapsed_seconds) const;
		// Splits a restored or GM-set depth: all of it is settled snow (it melts over days), except that a storm in
		// progress (`storming`) keeps its excess over the hold, up to the storm cap, as fresh snow that settles back.
		void place_depth(map_snow& snow, double depth, bool storming) const;

		static constexpr double wire_depth_max = 255.0;   // a 0..1 depth rides the wire as 0..255
		static constexpr double seconds_per_hour = 3600.0;
		static constexpr double seconds_per_day = 86400.0;
		static constexpr double max_step_seconds = 300.0; // one step's catch-up after a stall
		static constexpr double ease_floor = 0.1;         // the slowest an eased change runs, so it always arrives
		static constexpr double arrived_depth = 0.0001;   // a change this close to its target snaps onto it
		static constexpr double save_scan_seconds = 5.0;  // how often the save looks for due rows
		static constexpr std::string_view snow_table = "season_map_state";

		snow_config m_config;
		std::map<std::int64_t, map_snow> m_maps; // by map id, walked in ascending order
		std::vector<std::int64_t> m_dirty;
		season_point m_season;
		std::chrono::year_month_day m_local_date{};
		double m_day_fraction = 0.0;
		std::optional<std::chrono::year_month_day> m_date_override;
		// the server's time zone, resolved once at construction; null without a time-zone database (the UTC day stands in)
		const std::chrono::time_zone* m_zone = nullptr;
		double m_last_step_seconds = -1.0;
		double m_last_save_scan_seconds = 0.0;
	};

} // namespace hb::server
