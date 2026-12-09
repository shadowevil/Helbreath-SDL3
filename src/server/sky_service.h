#pragma once

#include "map_service.h"
#include "persistence_character.h"
#include "persistence_unit.h"
#include "snow_season.h"

#include "shared/db/database.h"
#include "shared/util/claude_testing.h"
#include "shared/util/rng.h"

#include <nlohmann/json.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::server
{

	// The server-owned sky: a global day-night clock plus a weather sim per map. The server decides, clients only
	// render; state survives restarts via a periodic hb_gamedata checkpoint (decisions/shadows/sky-and-weather.md).

	// Named once so the weight array, the band table in sky_service.cpp and every roll agree - they used to
	// carry a bare 4 and 5 in five places, any one of which disagreeing would read out of bounds.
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
		// how often the clock is re-sent to every client (HB-0336): the client advances it itself, so a resync only
		// corrects drift; 45 s sits mid-way in the 30-60 s the audit allowed
		static constexpr double default_clock_push_seconds = 45.0;
		double clock_push_seconds = default_clock_push_seconds;
		double checkpoint_seconds = 30.0;  // sky state -> hb_gamedata this often (crash tolerance)
		// goal-roll band weights (any non-negative scale; zero disables a band); the band each entry names is
		// listed beside cloud_band_count / weather_band_count above
		std::array<double, cloud_band_count> cloud_weights = {30.0, 30.0, 25.0, 15.0};
		std::array<double, weather_band_count> weather_weights = {58.75, 15.0, 13.5, 7.5, 5.25};
		snow_config snow; // HB-0905: the "sky.snow" block

		[[nodiscard]] bool operator==(const sky_config&) const = default;
	};

	// Parses the "sky" block of worldserver.json (missing keys keep the defaults above; never throws).
	[[nodiscard]] sky_config parse_sky_config(const nlohmann::json& sky);

	class sky_service
	{
	public:
		explicit sky_service(const sky_config& config);
		// A reloaded worldserver.json, every key: the day length and split are derived again while the clock keeps
		// its place in the day (HB-0311). True when the phase lengths moved, so the clock must be pushed now.
		[[nodiscard]] bool reconfigure(const sky_config& config);

		// `references` maps a building's id to its outdoor reference map's, so buildings inherit their town's weather.
		// Boot only: reads `gamedata` and writes any cold row.
		void load(hb::shared::db::database& gamedata, const std::vector<map_identity>& maps,
		          const std::unordered_map<std::int64_t, std::int64_t>& references = {});

		// Advances the clock and, on its own sim cadence, every map's weather. now_seconds is the
		// runtime's monotonic clock.
		void update(double now_seconds);

		// The world time t in [0, 1) (the shared day-night parameterization) and its wire form.
		[[nodiscard]] double time01() const { return m_time01; }
		[[nodiscard]] std::uint16_t time_scaled() const;
		// How often the runtime should re-send the clock to every client.
		[[nodiscard]] double clock_push_seconds() const { return m_config.clock_push_seconds; }

		// Real seconds per phase in the world_clock packet's u16 form (clamped at construction). The client
		// paces its own advance off these, so take them from here rather than recomputing.
		struct phase_durations
		{
			std::uint16_t day_seconds = 0;
			std::uint16_t night_seconds = 0;
		};
		// A paused clock sends no pace (zeros), which the client reads as "hold" until the next push.
		[[nodiscard]] phase_durations wire_phase_durations() const
		{
			return m_clock_paused ? phase_durations{} : m_wire_phase_durations;
		}

		// A map's current levels (0..255 wire form) as map_weather carries them; zeros for an unknown map.
		struct sky_levels
		{
			std::uint8_t clouds = 0;
			std::uint8_t weather = 0;
			std::uint8_t snow_depth = 0; // HB-0905
			std::uint8_t snow_falls = 0; // 1 = precipitation falls as snow this season
		};
		[[nodiscard]] sky_levels levels_of(std::int64_t map_id) const;
		// The map whose sky a map shows: a building's outdoor reference, followed outward; the map itself otherwise.
		[[nodiscard]] std::int64_t resolve_reference(std::int64_t map_id) const;

		// HB-0905: the seasonal snow, stepped on the weather's cadence and keyed by the maps that own their sky.
		[[nodiscard]] snow_season& snow()
		{
			return m_snow;
		}
		[[nodiscard]] const snow_season& snow() const
		{
			return m_snow;
		}

		// The maps whose weather moved since the last call, by id (the runtime pushes those to their players).
		[[nodiscard]] std::vector<std::int64_t> consume_dirty();

		// Whether the periodic checkpoint is due. checkpoint_unit() restamps the timer and is ONE atomic unit for the
		// persistence worker: the clock if it moved, and one multi-row write of the maps whose row differs from what
		// was last written (HB-0259). nullopt when nothing changed.
		[[nodiscard]] bool checkpoint_due(double now_seconds) const;
		[[nodiscard]] std::optional<write_unit> checkpoint_unit();

		// The worker refused and dropped a checkpoint: nothing counts as written, so the next one writes it all.
		void checkpoint_refused();
		// Every map id hb_world holds now; nullopt when the read failed. Worker thread: it touches no sky state.
		[[nodiscard]] static std::optional<std::vector<std::int64_t>> read_world_map_ids(row_source& source);
		// Takes the maps that are not among `present` out of the checkpoint, one warning each: their sky_state row
		// went with the map, and an upsert of it is refused by the key to maps. Their weather still steps.
		void drop_missing_maps(const std::vector<std::int64_t>& present);

		// --- direct control (HB-0568: the offline demo's world commands; world thread) ---
		// The weather bands in order, index for index with weather_bands.
		enum class weather_kind : std::uint8_t
		{
			clear,
			drizzle,
			rain,
			heavy_rain,
			thunderstorm,
		};
		// Puts a map's weather (and clouds to match) at `intensity` (0..1) inside `kind`'s band at once and rests it
		// there for `hold_seconds` before the sim rolls a new goal. False for a map the sky does not hold.
		bool force_weather(std::int64_t map_id, weather_kind kind, double intensity, double hold_seconds,
		                   double now_seconds);
		// HB-0905: puts the weather the map shows (a building's town) at `level` (0..1) at once, the clouds with it, and
		// rests it for `hold_seconds`. False for a map the sky does not hold.
		bool force_weather_level(std::int64_t map_id, double level, double hold_seconds, double now_seconds);
		// The weather level (0..1) the map shows; nullopt for a map the sky does not hold.
		[[nodiscard]] std::optional<double> weather_level_of(std::int64_t map_id) const;
		// Moves the clock to t in [0, 1) (wrapped); the runtime pushes the clock after.
		void set_time01(double time01);
		// A paused clock holds its place; the weather keeps stepping.
		void set_clock_paused(bool paused)
		{
			m_clock_paused = paused;
		}
		[[nodiscard]] bool clock_paused() const
		{
			return m_clock_paused;
		}
		[[nodiscard]] const sky_config& config() const
		{
			return m_config;
		}

#ifdef DEF_CLAUDE_TESTING
		// Changed, unchanged, mixed, resumed and missing-map checkpoints, through a scripted backend.
		[[nodiscard]] static bool self_test_checkpoint();
#endif

	private:
		struct level_state
		{
			double value = 0.0;
			double goal = 0.0;
			double dwell_until_seconds = 0.0; // sim time before which the level rests at its goal
		};
		// One sky_state row's values, as stored.
		struct sky_row_image
		{
			double clouds = 0.0;
			double weather = 0.0;
			double clouds_goal = 0.0;
			double weather_goal = 0.0;

			[[nodiscard]] bool operator==(const sky_row_image&) const = default;
		};
		struct map_sky
		{
			std::int64_t map_id = 0; // the sky_state key, held from load
			std::string name;        // the internal name, for log text only
			level_state clouds;
			level_state weather;
			bool dirty = false;
			// What the last checkpoint wrote for this map; empty = unknown, so the next one writes it.
			std::optional<sky_row_image> saved;
			// False once the map is gone from hb_world: no checkpoint writes it again.
			bool checkpointed = true;
		};

		// sky_state's rows as a checkpoint writes them whole, keyed by map_id (its only unique key).
		[[nodiscard]] static const row_shape& sky_row_shape();
		[[nodiscard]] static sky_row_image image_of(const map_sky& sky);

		// One goal-roll band's [low, high] range.
		using goal_band = std::array<double, 2>;

		void step_level(level_state& level, std::span<const double> weights, std::span<const goal_band> bands,
		                double now_seconds, bool& moved);
		[[nodiscard]] double roll_goal(std::span<const double> weights, std::span<const goal_band> bands);

		// The day share and the two phase lengths, from m_config (normalized as the user ruled), logged once per derive.
		void derive_phases();

		// Rounds a phase duration onto the wire, clamping (loudly, once per derive) rather
		// than letting a user-configured day_cycle_seconds wrap silently into a nonsense pace.
		[[nodiscard]] static std::uint16_t to_wire_phase_seconds(double seconds, std::string_view phase);

		static constexpr double percent_full = 100.0;
		static constexpr double even_split_percent = 50.0; // the day/night split when both are configured zero
		static constexpr int max_phase_steps_per_update = 8; // phase boundaries one update may cross after a stall
		static constexpr double wire_level_max = 255.0; // a 0..1 level rides the wire as 0..255
		// the u16 ceiling on a phase duration carried by world_clock (~18.2 hours per phase)
		static constexpr double phase_seconds_wire_max = static_cast<double>(std::numeric_limits<std::uint16_t>::max());
		static constexpr double goal_epsilon = 0.002; // a level counts as arrived at its goal within this (of 0..1)
		static constexpr int max_reference_hops = 8;  // levels_of's cap on a building's reference chain; stops a cycle
		static constexpr std::string_view sky_table = "sky_state";
		static constexpr std::string_view clock_table = "world_clock_state";
		static constexpr std::int64_t clock_row_id = 1; // world_clock_state holds this one row, ever

		// The goal-roll bands: a weighted pick chooses a band, then a uniform roll inside it. Ranges are
		// fixed (the weights in worldserver.json are the tuning surface); they cover [0,1] contiguously.
		static constexpr std::array<goal_band, cloud_band_count> cloud_bands = {{
			{0.00, 0.15}, // clear
			{0.15, 0.45}, // light
			{0.45, 0.75}, // cloudy
			{0.75, 1.00}, // dense
		}};
		static constexpr std::array<goal_band, weather_band_count> weather_bands = {{
			{0.00, 0.15}, // none
			{0.15, 0.40}, // drizzle
			{0.40, 0.65}, // rainy
			{0.65, 0.85}, // heavy rain
			{0.85, 1.00}, // thunderstorm
		}};

		sky_config m_config;
		double m_day_fraction = 0.5; // normalized day share of the cycle (the culling rule applied)
		// derived from the config by derive_phases (construction and every reload)
		double m_day_phase_seconds = 0.0;
		double m_night_phase_seconds = 0.0;
		phase_durations m_wire_phase_durations;
		// By map id, walked in ascending id order: the weather draws never depend on a hash order.
		std::map<std::int64_t, map_sky> m_maps;
		// building map id -> its outdoor reference map's id (see load); levels_of resolves this chain outward
		std::unordered_map<std::int64_t, std::int64_t> m_references;
		snow_season m_snow;
		double m_time01 = 0.5; // noon until load() resumes the stored clock
		bool m_clock_paused = false; // set_clock_paused: update() leaves m_time01 where it is
		// The clock the last checkpoint wrote; empty = unknown, so the next one writes it.
		std::optional<double> m_saved_time01;
		// A checkpoint that just lost a missing map goes again at once, not a period later.
		bool m_checkpoint_forced = false;
		double m_last_update_seconds = -1.0;
		double m_last_sim_seconds = -1.0;
		double m_last_checkpoint_seconds = -1.0;
		hb::shared::util::rng m_rng;
	};

} // namespace hb::server
