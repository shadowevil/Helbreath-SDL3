#pragma once

#include "sound_catalog.h" // ids_with_tag: the track groups are tags in sounds.json
#include "sound_manager.h" // voice_handle + the crossfade/fade API this drives

#include "map_environment.h" // map_light: routes the rain layer (outdoor / indoor / underground)

#include "shared/util/rng.h" // the project rng (track selection); seeded per-instance in the ctor

#include <array>
#include <span>
#include <string>
#include <string_view>

namespace hb::client
{

	// The in-world time-of-day ambiance bed plus the rain, storm-rumble and thunderstrike layers over it.
	// Separate from the front-end menu bed (.claude/design/decisions/sound-system.md).
	class ambient_director
	{
	public:
		ambient_director();

		// Everything update() reads each in-world frame. weather01 is the current map's precipitation
		// (already zeroed on skyless maps); flash_* is the live lightning flash; listener_* the camera centre.
		struct ambient_inputs
		{
			double sky_time01 = 0.0;
			double weather01 = 0.0;
			bool snowing = false; // HB-0905: the precipitation falls as snow - the rain bed stays silent
			map_environment::map_light map_kind = map_environment::map_light::cycle;
			bool flash_active = false;
			double flash_x = 0.0;
			double flash_y = 0.0;
			double listener_x = 0.0;
			double listener_y = 0.0;
		};

		// Once per in-world frame: the weather layers, the bed duck, the bed, then pending thunderstrikes.
		void update(double step_seconds, const ambient_inputs& inputs, sound_manager& audio);

		// Fade every layer out (leaving the world / teardown). Idempotent; safe with nothing playing.
		void stop(sound_manager& audio);

		// Duck the bed toward `level` (0..1, 1 = full volume); remembered so a bed swap re-applies it.
		void set_weather_duck(float level, sound_manager& audio);

	private:
		// The time-of-day phases. `none` is the pre-first-update state (no bed yet).
		enum class phase
		{
			none,
			early_morning, // a single dawn track, played ONCE, then silence into day
			daytime,       // rotates between the two daytime variations
			night          // rotates between the two night variations
		};

		// A held looping voice that rotates between a group's variations the way the bed does.
		struct rotating_layer
		{
			voice_handle voice = invalid_voice_handle;
			std::string track_id;      // the id currently playing (avoid an immediate repeat)
			double elapsed = 0.0;      // seconds the current track has played (rotation clock)
			double length = 0.0;       // decoded length of the current track (0 = unknown)
			float applied_gain = 1.0f; // last gain pushed to the voice (change detect + rotation carry)
			bool active = false;       // the layer is meant to be sounding (its band is in range)
		};

		// A thunderstrike waiting out its distance delay before it fires at the flash spot.
		struct pending_strike
		{
			double countdown = 0.0; // seconds until it fires
			double world_x = 0.0;
			double world_y = 0.0;
			std::string track_id;
		};

		// Phase boundaries on the 0..1 day fraction: dawn is the first tenth, day runs to 0.72, then night.
		static constexpr double early_morning_end = 0.10;
		static constexpr double night_start = 0.72;

		// Every ambiance swap crossfades over this (the user's rule: >= 1 s), and a rotation starts this early.
		static constexpr double bed_crossfade_seconds = 1.5;
		// Weather ducks and intensity ramps move a touch faster than a crossfade so weather feels responsive.
		static constexpr double weather_duck_seconds = 0.75;
		// Indoor and perpetual-night maps keep the bed as a faint bleed-through at this gain.
		static constexpr float indoor_bed_gain = 0.15f;
		// The bed's gain while rain or storm is up, so the weather sits on top of it.
		static constexpr float weather_bed_duck = 0.5f;
		// A bed gain or duck is only re-ramped when it moves by more than this.
		static constexpr float bed_gain_change_epsilon = 0.001f;

		// Rain: on at rain_threshold, off below rain_stop_threshold (hysteresis against flicker).
		static constexpr double rain_threshold = 0.40;
		static constexpr double rain_stop_threshold = 0.35;
		// Rain gain across its band: near-silent sprinkles to a full downpour, on a curve (see rain_gain).
		static constexpr double rain_light_weather = 0.40;
		static constexpr double rain_heavy_weather = 0.85;
		static constexpr float rain_light_gain = 0.02f;
		static constexpr float rain_heavy_gain = 1.00f;
		// > 1 keeps light and medium rain quiet and pushes the swell toward heavy rain.
		static constexpr double rain_gain_curve = 2.2;

		// Storm rumble: on at storm_threshold, off below storm_stop_threshold.
		static constexpr double storm_threshold = 0.85;
		static constexpr double storm_stop_threshold = 0.82;
		// Rumble gain by proximity: distant at the bottom of the band, overhead at the top.
		static constexpr double storm_distant_weather = 0.85;
		static constexpr double storm_overhead_weather = 1.00;
		static constexpr float storm_distant_gain = 0.35f;
		static constexpr float storm_overhead_gain = 1.00f;

		// Thunder arrives distance x per-tile delay after the flash, clamped to a usable window.
		static constexpr double thunder_delay_per_tile = 0.35;
		static constexpr double thunder_min_delay = 0.05; // never on the flash's own frame
		static constexpr double thunder_max_delay = 8.00; // a very distant bolt still resolves
		// Past this cap new strikes are dropped - a dense storm would only pile up overlapping cracks.
		static constexpr std::size_t max_pending_strikes = 8;

		// A rain / storm layer gain is only re-ramped when it moves by at least this much.
		static constexpr float gain_change_epsilon = 0.02f;

		// Catalog groups: tags on the sounds in sounds.json (channel "ambiance"), resolved once in the constructor.
		static constexpr std::string_view early_morning_tag = "early_morning_group";
		static constexpr std::string_view daytime_tag = "daytime_group";
		static constexpr std::string_view night_tag = "night_group";
		static constexpr std::string_view rain_outdoor_tag = "rain_outdoor_group";
		static constexpr std::string_view rain_indoor_tag = "rain_indoor_group";
		static constexpr std::string_view storm_rumble_tag = "storm_rumble_group";
		static constexpr std::string_view thunderstrike_tag = "thunderstrike_group";
		// The 1999 time-of-day stings (sound_bindings events).
		static constexpr std::string_view daybreak_sting_event = "daybreak";
		static constexpr std::string_view nightfall_sting_event = "nightfall";

		// Track selection.
		[[nodiscard]] static phase phase_for(double sky_time01);
		[[nodiscard]] std::span<const std::string_view> group_for(phase p) const;
		// Outdoor maps get the open curtain, indoor the muffled variant, underground none.
		[[nodiscard]] std::span<const std::string_view> rain_group_for(map_environment::map_light map_kind) const;
		[[nodiscard]] std::string_view pick_track(std::span<const std::string_view> group, std::string_view avoid);

		// Gain curves.
		[[nodiscard]] static float remap_clamped(double value, double in_lo, double in_hi, float out_lo,
		                                         float out_hi);
		[[nodiscard]] static float rain_gain(double weather01);
		[[nodiscard]] static float storm_gain(double weather01);
		// The enclosed-map floor times any active weather duck.
		[[nodiscard]] float effective_bed_gain() const;

		// The time-of-day bed: phase changes, day/night rotation, gain tracking.
		void update_bed(double step_seconds, double sky_time01, sound_manager& audio);
		// (Re)start the bed on `track_id`, crossfading; an empty id fades the bed to silence.
		void start_bed(std::string_view track_id, sound_manager& audio);

		// The weather layers and the pending thunderstrikes.
		void update_rain(double step_seconds, const ambient_inputs& inputs, sound_manager& audio);
		void update_storm(double step_seconds, const ambient_inputs& inputs, sound_manager& audio);
		void update_thunder(double step_seconds, const ambient_inputs& inputs, sound_manager& audio);

		// Rotating-layer helpers (rain and storm; the bed keeps its own rotation for its phase quirks).
		void start_layer(rotating_layer& layer, std::span<const std::string_view> group, float gain,
		                 sound_manager& audio);
		void rotate_layer(rotating_layer& layer, std::span<const std::string_view> group, double step_seconds,
		                  sound_manager& audio);
		void set_layer_gain(rotating_layer& layer, float gain, sound_manager& audio);
		void stop_layer(rotating_layer& layer, sound_manager& audio);

		// The track groups, looked up by tag once (the catalog is loaded before the world is entered).
		// These spans point into sound_catalog's tag map: a sound_catalog::load() after construction invalidates them.
		std::span<const std::string_view> m_early_morning_ids;
		std::span<const std::string_view> m_daytime_ids;
		std::span<const std::string_view> m_night_ids;
		std::span<const std::string_view> m_rain_outdoor_ids;
		std::span<const std::string_view> m_rain_indoor_ids;
		std::span<const std::string_view> m_storm_rumble_ids;
		std::span<const std::string_view> m_thunderstrike_ids;

		// The bed.
		phase m_phase = phase::none;
		bool m_rotating = false;                   // day/night rotate variations; dawn is one-shot
		voice_handle m_bed = invalid_voice_handle; // the current bed voice (invalid = silent)
		std::string m_track_id;                    // the id currently playing (avoid an immediate repeat)
		double m_elapsed = 0.0;                    // seconds the current track has been playing
		double m_track_length = 0.0;               // decoded length of the current track (0 = unknown)
		bool m_enclosed = false;                   // current map is indoor / perpetual-night: duck the bed low
		float m_duck = 1.0f;                       // active weather duck level (1 = no duck)
		float m_applied_gain = 1.0f;               // last effective gain pushed to the bed voice

		// The weather layers.
		rotating_layer m_rain;  // outdoor / indoor rain, faded by intensity
		rotating_layer m_storm; // storm rumble, faded by proximity

		// The thunder.
		std::array<pending_strike, max_pending_strikes> m_pending{};
		std::size_t m_pending_count = 0;
		bool m_prev_flash_active = false; // last frame's flash state (rising-edge detect)

		hb::shared::util::rng m_rng; // track selection; seeded from random_device in the ctor
	};

} // namespace hb::client
