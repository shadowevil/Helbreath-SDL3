#pragma once

#include "shared/db/database.h"
#include "shared/util/rng.h"

#include <nlohmann/json.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::server
{

	// The server-owned sky: one GLOBAL day-night clock plus an independent weather simulation PER MAP.
	// The server decides WHAT the sky does; clients only render it (their cloud positions, drop timing,
	// and lightning moments stay client randomness). State survives restarts - and crashes, via the
	// periodic checkpoint - in gamedata.db (sky_state + world_clock_state, migration 0005).
	//
	// The clock: one full day lasts day_cycle_seconds of real time, split day/night by the configured
	// percentages (normalized: if they sum past 100 the higher wins and the lower is culled to fit; on
	// a tie day is favored; a shortfall scales both up). The wire time t in [0,1) uses the SHARED
	// day-night parameterization (shared/game/day_cycle.h, which both this and the client's light model
	// read) - day is the middle half (0.25 sunrise, 0.5 noon, 0.75 sunset), night the outer quarters -
	// so the server paces t NONLINEARLY: the day span crosses 0.25->0.75 over the day seconds, the night
	// span 0.75->1.25 (wrapping) over the night seconds. world_clock carries BOTH real durations so the
	// client can advance t at the right rate between pushes instead of snapping on each one.
	//
	// The weather: each map runs two 0..1 levels (clouds, precipitation). For each level the sim rolls
	// a GOAL from weighted bands (the worldserver.json weights - more thunderstorm weight = stormier
	// goals), then every sim tick nudges the level a random step toward it - gradual, never instant.
	// On arrival the level DWELLS (a rolled hold, weather settles like a real front) before re-rolling.

	// HOW MANY BANDS EACH SKY AXIS ROLLS ITS GOAL FROM. The weight array below, the band table in
	// sky_service.cpp and every roll take the count separately, so it is named once - the three used to
	// carry a bare 4 and a bare 5 in five places between them, and any one of them disagreeing would read
	// past the end of the weights the config had just filled.
	inline constexpr std::size_t cloud_band_count = 4;   // clear / light / cloudy / dense
	inline constexpr std::size_t weather_band_count = 5; // none / drizzle / rainy / heavy / thunderstorm

	struct sky_config
	{
		double day_cycle_seconds = 3600.0; // one full in-game day, realtime (30 min day + 30 min night)
		double day_percent = 50.0;         // of the cycle; normalized against night_percent (see above)
		double night_percent = 50.0;
		double sim_tick_seconds = 5.0;    // the weather takes one step toward its goals this often
		double max_step_percent = 2.0;    // the biggest single step, in % of the full 0..100 range
		double dwell_min_seconds = 180.0; // the hold at a reached goal before a new roll
		double dwell_max_seconds = 600.0;
		double clock_push_seconds = 2.0;   // how often the clock is re-sent to every client
		double checkpoint_seconds = 30.0;  // sky state -> gamedata.db this often (crash tolerance)
		// goal-roll band weights (any non-negative scale; zero disables a band); the band each entry names is
		// listed beside cloud_band_count / weather_band_count above
		std::array<double, cloud_band_count> cloud_weights = {30.0, 30.0, 25.0, 15.0};
		std::array<double, weather_band_count> weather_weights = {45.0, 20.0, 18.0, 10.0, 7.0};
	};

	// Parses the "sky" block of worldserver.json (missing keys keep the defaults above; never throws).
	[[nodiscard]] sky_config parse_sky_config(const nlohmann::json& sky);

	class sky_service
	{
	public:
		sky_service(const sky_config& config, hb::shared::db::database& gamedata);

		// Resumes the clock + every map's weather from gamedata.db (fresh defaults for new maps) and
		// seeds a row per map. Call once at boot with the loaded map names. `references` maps a building
		// (indoor map with a single door out) to its outdoor reference map; the reported levels_of walks
		// that chain so buildings inherit their town's weather (their own seeded row simply is not read).
		// The default-empty arg keeps existing callers/tests compiling.
		void load(const std::vector<std::string>& map_names,
		          const std::unordered_map<std::string, std::string>& references = {});

		// Advances the clock and, on its own sim cadence, every map's weather. now_seconds is the
		// runtime's monotonic clock.
		void update(double now_seconds);

		// The world time t in [0, 1) (the shared day-night parameterization) and its wire form.
		[[nodiscard]] double time01() const { return m_time01; }
		[[nodiscard]] std::uint16_t time_scaled() const;
		// How often the runtime should re-send the clock to every client.
		[[nodiscard]] double clock_push_seconds() const { return m_config.clock_push_seconds; }

		// How long each phase lasts in REAL seconds, in the world_clock packet's u16 form (clamped at
		// construction, which is also where an overflowing config is warned about - once). The client
		// paces its own advance between pushes off these, so EVERY world_clock the runtime builds must
		// carry them; take them from here rather than recomputing day_cycle_seconds * the day share.
		struct phase_durations
		{
			std::uint16_t day_seconds = 0;
			std::uint16_t night_seconds = 0;
		};
		[[nodiscard]] phase_durations wire_phase_durations() const { return m_wire_phase_durations; }

		// A map's current levels (0..255 wire form); zeros for an unknown map.
		struct sky_levels
		{
			std::uint8_t clouds = 0;
			std::uint8_t weather = 0;
		};
		[[nodiscard]] sky_levels levels_of(std::string_view map_name) const;

		// The maps whose weather moved since the last call (the runtime pushes those to their players).
		[[nodiscard]] std::vector<std::string> consume_dirty();

		// Whether the periodic checkpoint is due; save() writes everything and restamps the timer.
		[[nodiscard]] bool checkpoint_due(double now_seconds) const;
		void save();

	private:
		struct level_state
		{
			double value = 0.0;
			double goal = 0.0;
			double dwell_until_seconds = 0.0; // sim time before which the level rests at its goal
		};
		struct map_sky
		{
			level_state clouds;
			level_state weather;
			bool dirty = false;
		};

		void step_level(level_state& level, const double* weights, std::size_t weight_count,
		                const double (*bands)[2], double now_seconds, bool& moved);
		[[nodiscard]] double roll_goal(const double* weights, std::size_t weight_count,
		                               const double (*bands)[2]);

		sky_config m_config;
		double m_day_fraction = 0.5; // normalized day share of the cycle (the culling rule applied)
		// derived from the config ONCE in the constructor (nothing re-reads it afterwards)
		double m_day_phase_seconds = 0.0;
		double m_night_phase_seconds = 0.0;
		phase_durations m_wire_phase_durations;
		hb::shared::db::database& m_gamedata;
		std::unordered_map<std::string, map_sky> m_maps;
		// building map -> its outdoor reference map (see load); levels_of resolves this chain outward
		std::unordered_map<std::string, std::string> m_references;
		double m_time01 = 0.5; // noon until load() resumes the stored clock
		double m_last_update_seconds = -1.0;
		double m_last_sim_seconds = -1.0;
		double m_last_checkpoint_seconds = -1.0;
		hb::shared::util::rng m_rng;
	};

} // namespace hb::server
