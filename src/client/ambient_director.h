#pragma once

#include "sound_manager.h" // voice_handle + the crossfade/fade API this drives

#include "map_environment.h" // map_light: routes the rain layer (outdoor / indoor / underground)

#include "shared/util/rng.h" // the project rng (track selection); seeded per-instance in the ctor

#include <array>
#include <span>
#include <string>
#include <string_view>

namespace hb::client
{

	// Owns the in-world time-of-day AMBIANCE bed and the weather layers that sit on top of it. The bed
	// watches the global day fraction and crossfades the right nature bed in as the sky moves through
	// dawn -> day -> night, rotating between the two day and two night variations so the loop never feels
	// static. On top of that, three INDEPENDENT weather layers - rain, storm rumble, and delayed
	// positional thunderstrikes - fade in and out with the current map's precipitation (weather01). This
	// is SEPARATE from the persistent MENU bed the front-end screens own via play_ambiance_bed; the
	// in-world screen drives this one each frame (.claude/design/decisions/sound-system.md). All fades route through
	// the mixer's per-voice director fade, so the weather layers duck the bed via set_weather_duck.
	class ambient_director
	{
	public:
		ambient_director();

		// Everything the director reads each in-world frame, gathered so update() stays one call. sky_time01
		// is the server's day fraction (0..1); weather01 is the CURRENT MAP's precipitation (0..1, already
		// shelter-zeroed by the screen on skyless maps); map_kind routes the rain group (cycle -> outdoor,
		// indoor -> building, night -> none) and drives the enclosed-bed duck; flash_active/x/y is the live
		// lightning flash (a rising edge schedules a thunderstrike); listener_x/y is the audio listener
		// (camera center) for the distance-based thunder delay.
		struct ambient_inputs
		{
			double sky_time01 = 0.0;
			double weather01 = 0.0;
			map_environment::map_light map_kind = map_environment::map_light::cycle;
			bool flash_active = false;
			double flash_x = 0.0;
			double flash_y = 0.0;
			double listener_x = 0.0;
			double listener_y = 0.0;
		};

		// Called each in-world frame. step_seconds is the real sim/frame step. Advances the bed phase and
		// its rotation, then the rain and storm layers (fade in/out on weather bands, rotate variations,
		// ramp gain by intensity, duck the bed while weather is up), then the pending thunderstrikes.
		void update(double step_seconds, const ambient_inputs& inputs, sound_manager& audio);

		// Fade every layer out (leaving the world / teardown). Idempotent; safe with nothing playing.
		void stop(sound_manager& audio);

		// Duck the current bed toward `level` (0..1) so rain/storm can sit on top. Ramps the held bed handle
		// and remembers the level so a bed swap mid-weather re-applies it. level 1 restores full volume.
		void set_weather_duck(float level, sound_manager& audio);

	private:
		// The three logical time-of-day phases. `none` is the pre-first-update state (no bed yet).
		enum class phase
		{
			none,
			early_morning, // the short dawn window - a single track, played ONCE, then silence into day
			daytime,       // rotates between the two daytime variations for the length of the day
			night          // rotates between the two night variations for the length of the night
		};

		// A held looping voice that rotates between a group's variations exactly like the bed does: pick a
		// random track, crossfade to the next a bed_crossfade_seconds before it ends, avoid an immediate
		// repeat. Rain and storm rumble are each one of these on top of the bed.
		struct rotating_layer
		{
			voice_handle voice = invalid_voice_handle;
			std::string track_id;      // the id currently playing (avoid an immediate repeat)
			double elapsed = 0.0;      // seconds the current track has played (rotation clock)
			double length = 0.0;       // decoded length of the current track (0 = unknown)
			float applied_gain = 1.0f; // last gain pushed to the voice (change detect + rotation carry)
			bool active = false;       // the layer is meant to be sounding (its band is in range)
		};

		// A thunderstrike waiting out its distance delay before it fires (positional, at the flash spot).
		struct pending_strike
		{
			double countdown = 0.0; // seconds until it fires
			double world_x = 0.0;
			double world_y = 0.0;
			std::string_view track_id; // points into a static constexpr group - program lifetime, safe to hold
		};

		[[nodiscard]] static phase phase_for(double sky_time01);
		[[nodiscard]] static std::span<const std::string_view> group_for(phase p);
		[[nodiscard]] std::string_view pick_track(std::span<const std::string_view> group, std::string_view avoid);

		// The time-of-day bed (the original behavior, unchanged): (re)select the phase, crossfade on a phase
		// change, rotate day/night variations, and hold the bed at its effective (enclosed / ducked) gain.
		void update_bed(double step_seconds, double sky_time01, sound_manager& audio);
		// (Re)start the bed on `track_id`, crossfading; an empty id fades the bed to silence.
		void start_bed(std::string_view track_id, sound_manager& audio);

		// The rain and storm-rumble layers: fade in/out on their weather band, rotate variations, ramp gain.
		void update_rain(double step_seconds, const ambient_inputs& inputs, sound_manager& audio);
		void update_storm(double step_seconds, const ambient_inputs& inputs, sound_manager& audio);
		// The pending thunderstrikes: schedule one on a new flash (rising edge) during a storm, then count
		// each down and fire it positionally at the flash spot.
		void update_thunder(double step_seconds, const ambient_inputs& inputs, sound_manager& audio);

		// Shared rotating-layer helpers (bed rotation stays inline for its phase quirks; rain/storm use these).
		void start_layer(rotating_layer& layer, std::span<const std::string_view> group, float gain, sound_manager& audio);
		void rotate_layer(rotating_layer& layer, std::span<const std::string_view> group, double step_seconds, sound_manager& audio);
		void set_layer_gain(rotating_layer& layer, float gain, sound_manager& audio);
		void stop_layer(rotating_layer& layer, sound_manager& audio);

		// The bed's target gain right now: the enclosed-map floor (indoor_bed_gain on indoor / perpetual-night
		// maps, else 1) times any active weather duck. Applied to the held voice whenever it changes.
		[[nodiscard]] float effective_bed_gain() const;

		// Pending thunderstrikes are capped: past the cap, new strikes are dropped (a dense storm would only
		// pile up overlapping cracks anyway).
		static constexpr std::size_t max_pending_strikes = 8;

		phase m_phase = phase::none;
		bool m_rotating = false; // true for day/night (rotate variations), false for the one-shot dawn track
		voice_handle m_bed = invalid_voice_handle; // the current bed voice (invalid = silent)
		std::string m_track_id;                    // the id currently playing (avoid an immediate repeat)
		double m_elapsed = 0.0;                    // seconds the current track has been playing (rotation clock)
		double m_track_length = 0.0;               // decoded length of the current track (0 = unknown)
		bool m_enclosed = false;                   // current map is indoor / perpetual-night: duck the bed low
		float m_duck = 1.0f;                       // active weather (rain/storm) duck level (1 = no duck)
		float m_applied_gain = 1.0f;               // last effective gain pushed to the bed voice (change detect)

		rotating_layer m_rain;  // outdoor / indoor rain, faded by intensity
		rotating_layer m_storm; // storm rumble, faded by proximity

		std::array<pending_strike, max_pending_strikes> m_pending{}; // waiting thunderstrikes
		std::size_t m_pending_count = 0;
		bool m_prev_flash_active = false; // last frame's flash state (rising-edge detect for a NEW strike)

		hb::shared::util::rng m_rng; // track selection; seeded from random_device in the ctor
	};

} // namespace hb::client
