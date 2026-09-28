#include "ambient_director.h"

#include "sound_bindings.h" // the daybreak / nightfall stings, bound in data like every other event

#include "shared/game/tile_registry.h" // tile_pixels: world px -> tiles for the thunder delay distance

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <random>

namespace hb::client
{
	namespace
	{

		// --- phase boundaries on the 0..1 day fraction (sky_time01) ------------------------------------
		// The server clock runs 0 at the start of the pre-dawn hour and wraps back to 0 at the next dawn, so
		// the day reads left-to-right with no wrap: a short dawn window, a long day, then night to the wrap.
		// These are deliberately round, named, and easy to retune - the user will tune the feel.
		constexpr double early_morning_end = 0.10; // dawn occupies the first tenth of the day
		constexpr double night_start = 0.72;       // dusk hands over to night here; day is [0.10, 0.72)

		// The crossfade window for every ambiance swap (bed phase change, variation rotation, weather layer
		// fade in/out). >= 1s so the swap is inaudible (the user's rule: all ambiance crossfades >= 1s); also
		// the lead time we begin the next variation before the current one ends.
		constexpr double bed_crossfade_seconds = 1.5;

		// A weather duck / intensity ramp moves a touch faster than a full crossfade so rain "arriving" or a
		// storm building feels responsive rather than sludgy.
		constexpr double weather_duck_seconds = 0.75;

		// Indoor and perpetual-night maps (the map_environments.json classification) keep the time-of-day bed
		// playing but heavily ducked: you are inside / underground, so the outdoor nature ambiance is only a
		// faint bleed-through (15% at most).
		constexpr float indoor_bed_gain = 0.15f;

		// While rain OR storm is up, hold the time-of-day bed at this fraction so the weather sits on top but
		// the nature bed keeps quietly playing under it. Restored to 1 when the weather clears. Tune-friendly.
		constexpr float weather_bed_duck = 0.5f;

		// --- rain layer --------------------------------------------------------------------------------
		// Rain turns on at rain_threshold and off at the lower rain_stop_threshold (hysteresis, so a value
		// hovering on the edge does not flicker the loop). Tune-friendly.
		constexpr double rain_threshold = 0.40;      // weather01 at/above which rain sounds
		constexpr double rain_stop_threshold = 0.35; // and below which it fades back out
		// Rain-voice gain grows GRADUALLY with intensity across this weather band, on a curve (see rain_gain):
		// the first sprinkles are almost inaudible and it only swells to a full downpour as the rain turns
		// heavy. Tune-friendly: the user's spec is "a few sprinkles ~ inaudible, heavy rain at 1.0".
		constexpr double rain_light_weather = 0.40; // weather01 where rain is lightest (barely audible)
		constexpr double rain_heavy_weather = 0.85; // weather01 at/above which rain is at full gain
		constexpr float rain_light_gain = 0.02f;    // rain-voice gain at the first sprinkles (near-silent)
		constexpr float rain_heavy_gain = 1.00f;    // rain-voice gain at heavy rain
		// The rain gain curve exponent (> 1 keeps the light/medium range quieter and pushes the swell toward
		// heavy rain, so light rain stays a faint patter rather than a steady wash). Tune-friendly.
		constexpr double rain_gain_curve = 2.2;

		// --- storm rumble layer ------------------------------------------------------------------------
		// The storm rumble rides the top precipitation band; below storm_stop_threshold it fades out
		// (hysteresis against the on-threshold). Tune-friendly.
		constexpr double storm_threshold = 0.85;      // weather01 at/above which the storm rumbles
		constexpr double storm_stop_threshold = 0.82; // and below which it fades back out
		// Rumble gain by storm proximity: a building storm (bottom of the band) sounds DISTANT, an overhead
		// one (top) is loud. Linear between the named endpoints. Tune-friendly.
		constexpr double storm_distant_weather = 0.85;  // weather01 where the storm is distant
		constexpr double storm_overhead_weather = 1.00; // weather01 where it is right overhead
		constexpr float storm_distant_gain = 0.35f;     // rumble gain for a distant storm
		constexpr float storm_overhead_gain = 1.00f;    // rumble gain for an overhead storm

		// --- thunderstrikes ----------------------------------------------------------------------------
		// Real-thunder delay model: the strike's sound arrives distance/speed after the flash. We approximate
		// "speed" as a per-tile delay so a far bolt cracks late and faint (the mixer also attenuates it by
		// distance), a near one almost immediately. All tune-friendly.
		constexpr double thunder_delay_per_tile = 0.35; // seconds of delay per tile between flash and listener
		constexpr double thunder_min_delay = 0.05;      // never fire on the exact same frame as the flash
		constexpr double thunder_max_delay = 8.00;      // cap so a very distant bolt still resolves

		// A rain / storm / thunderstrike gain is only re-ramped when it moves by at least this much, so we do
		// not spam the mixer with a fade every frame as weather01 drifts. Tune-friendly.
		constexpr float gain_change_epsilon = 0.02f;

		// --- catalog groups (ids match sounds.json, channel "ambiance") --------------------------------
		// The time-of-day bed groups. Day and night rotate between two tracks each; dawn is a single track
		// played once.
		constexpr std::array<std::string_view, 1> early_morning_group{"early_morning_ambiance"};
		constexpr std::array<std::string_view, 2> daytime_group{"daytime_ambiance_01", "daytime_ambiance_02"};
		constexpr std::array<std::string_view, 2> night_group{"night_ambiance_01", "night_ambiance_02"};

		// Rain: outdoor curtain vs the muffled-inside-a-building variant; underground night maps get no rain.
		constexpr std::array<std::string_view, 4> rain_outdoor_group{"rain_01", "rain_02", "rain_03", "rain_04"};
		constexpr std::array<std::string_view, 2> rain_indoor_group{"rain_building_01", "rain_building_02"};

		// Storm rumble variations and the positional thunderstrike one-shots.
		constexpr std::array<std::string_view, 3> storm_rumble_group{"thunder_rumble_ambiance_01", "thunder_rumble_ambiance_02",
		                                                              "thunder_rumble_ambiance_03"};
		constexpr std::array<std::string_view, 2> thunderstrike_group{"thunderstrike_01", "thunderstrike_02"};

		// The rain group for a map: outdoor cycle maps get the open curtain, indoor maps the muffled variant,
		// underground perpetual-night maps get none (there is no sky to rain from). Note: the screen zeroes
		// weather01 on skyless maps today, so the indoor route is plumbed but DORMANT until a future server
		// "reference map" piece feeds sheltered rain - it costs nothing to wire it ready.
		std::span<const std::string_view> rain_group_for(map_environment::map_light map_kind)
		{
			switch (map_kind)
			{
			case map_environment::map_light::cycle:
				return rain_outdoor_group;
			case map_environment::map_light::indoor:
				return rain_indoor_group;
			case map_environment::map_light::night:
			default:
				return {};
			}
		}

		// Linear map of `value` from [in_lo, in_hi] to [out_lo, out_hi], clamped to the output range.
		float remap_clamped(double value, double in_lo, double in_hi, float out_lo, float out_hi)
		{
			if (in_hi <= in_lo)
			{
				return out_lo;
			}
			const double t = std::clamp((value - in_lo) / (in_hi - in_lo), 0.0, 1.0);
			return out_lo + static_cast<float>(t) * (out_hi - out_lo);
		}

		// Rain-voice gain for the current precipitation: near-silent at the first sprinkles, swelling on a
		// curve to a full downpour at heavy rain, so light rain is only a faint patter (not a steady wash).
		float rain_gain(double weather01)
		{
			const double t = std::clamp((weather01 - rain_light_weather) / (rain_heavy_weather - rain_light_weather),
			                            0.0, 1.0);
			const double curved = std::pow(t, rain_gain_curve); // stay quiet at the low end, ramp toward heavy
			return rain_light_gain + static_cast<float>(curved) * (rain_heavy_gain - rain_light_gain);
		}

		// Storm-rumble gain for the current precipitation: distant at the bottom of the band, overhead at the top.
		float storm_gain(double weather01)
		{
			return remap_clamped(weather01, storm_distant_weather, storm_overhead_weather, storm_distant_gain,
			                     storm_overhead_gain);
		}

	} // namespace

	ambient_director::ambient_director()
		: m_rng(std::random_device{}()) // audio variety only - a wall-entropy seed is fine (not gameplay-deterministic)
	{
	}

	ambient_director::phase ambient_director::phase_for(double sky_time01)
	{
		if (sky_time01 < early_morning_end)
		{
			return phase::early_morning;
		}
		if (sky_time01 < night_start)
		{
			return phase::daytime;
		}
		return phase::night;
	}

	std::span<const std::string_view> ambient_director::group_for(phase p)
	{
		switch (p)
		{
		case phase::early_morning:
			return early_morning_group;
		case phase::daytime:
			return daytime_group;
		case phase::night:
			return night_group;
		case phase::none:
		default:
			return {};
		}
	}

	std::string_view ambient_director::pick_track(std::span<const std::string_view> group, std::string_view avoid)
	{
		if (group.empty())
		{
			return {};
		}
		if (group.size() == 1)
		{
			return group[0]; // a single-track group (dawn) never has a choice to make
		}
		// pick a random variation; if it lands on the one we just played, step to a DIFFERENT one so a
		// rotation never immediately repeats the same track.
		std::size_t index = static_cast<std::size_t>(m_rng.range(0, static_cast<int>(group.size()) - 1));
		if (group[index] == avoid)
		{
			const std::size_t offset = static_cast<std::size_t>(m_rng.range(1, static_cast<int>(group.size()) - 1));
			index = (index + offset) % group.size();
		}
		return group[index];
	}

	void ambient_director::start_bed(std::string_view track_id, sound_manager& audio)
	{
		if (m_bed != invalid_voice_handle)
		{
			audio.fade_out_and_stop(m_bed, bed_crossfade_seconds); // dissolve the outgoing bed
			m_bed = invalid_voice_handle;
		}
		m_track_id = std::string(track_id);
		m_track_length = track_id.empty() ? 0.0 : audio.sound_length_seconds(track_id);
		m_elapsed = 0.0;
		if (track_id.empty())
		{
			return; // an empty target just fades the bed to silence
		}
		m_bed = audio.play_loop(track_id, bed_crossfade_seconds);
		// bring the fresh voice in at its effective gain (enclosed-map floor x weather duck), not full, so a
		// swap while indoors or mid-weather does not blare to 1 before ducking back down.
		const float gain = effective_bed_gain();
		if (m_bed != invalid_voice_handle && gain < 1.0f)
		{
			audio.fade_voice(m_bed, gain, bed_crossfade_seconds);
		}
		m_applied_gain = gain;
	}

	float ambient_director::effective_bed_gain() const
	{
		return (m_enclosed ? indoor_bed_gain : 1.0f) * m_duck;
	}

	void ambient_director::start_layer(rotating_layer& layer, std::span<const std::string_view> group, float gain,
	                                   sound_manager& audio)
	{
		const std::string_view id = pick_track(group, layer.track_id); // avoid an immediate repeat on rotation
		if (id.empty())
		{
			return; // nothing to play for this group (e.g. rain on an underground map)
		}
		if (layer.voice != invalid_voice_handle)
		{
			audio.fade_out_and_stop(layer.voice, bed_crossfade_seconds); // dissolve the outgoing variation
		}
		layer.voice = audio.play_loop(id, bed_crossfade_seconds);
		layer.track_id = std::string(id);
		layer.length = audio.sound_length_seconds(id);
		layer.elapsed = 0.0;
		layer.applied_gain = gain;
		// crossfade up to the requested gain (play_loop rises toward full; steer it to the layer's real level).
		if (layer.voice != invalid_voice_handle && gain < 1.0f)
		{
			audio.fade_voice(layer.voice, gain, bed_crossfade_seconds);
		}
		layer.active = true;
	}

	void ambient_director::rotate_layer(rotating_layer& layer, std::span<const std::string_view> group,
	                                    double step_seconds, sound_manager& audio)
	{
		if (layer.voice == invalid_voice_handle)
		{
			return; // silent device / nothing playing - nothing to rotate
		}
		layer.elapsed += step_seconds;
		// begin the next variation a crossfade before the current one loops back, carrying the current gain.
		if (layer.length > 0.0 && layer.elapsed >= layer.length - bed_crossfade_seconds)
		{
			start_layer(layer, group, layer.applied_gain, audio);
		}
	}

	void ambient_director::set_layer_gain(rotating_layer& layer, float gain, sound_manager& audio)
	{
		if (layer.voice == invalid_voice_handle)
		{
			return;
		}
		if (std::abs(gain - layer.applied_gain) > gain_change_epsilon)
		{
			audio.fade_voice(layer.voice, gain, weather_duck_seconds);
			layer.applied_gain = gain;
		}
	}

	void ambient_director::stop_layer(rotating_layer& layer, sound_manager& audio)
	{
		if (layer.voice != invalid_voice_handle)
		{
			audio.fade_out_and_stop(layer.voice, bed_crossfade_seconds);
		}
		layer.voice = invalid_voice_handle;
		layer.track_id.clear();
		layer.elapsed = 0.0;
		layer.length = 0.0;
		layer.active = false;
	}

	void ambient_director::update(double step_seconds, const ambient_inputs& inputs, sound_manager& audio)
	{
		m_enclosed = (inputs.map_kind != map_environment::map_light::cycle);

		// the weather layers first, so the bed duck reflects THIS frame's rain/storm state before the bed
		// re-applies its gain (avoids a one-frame gain fight between the duck and the bed).
		update_rain(step_seconds, inputs, audio);
		update_storm(step_seconds, inputs, audio);

		// keep the bed playing but ducked while any weather layer is up; restore to full when it clears.
		const float desired_duck = (m_rain.active || m_storm.active) ? weather_bed_duck : 1.0f;
		if (std::abs(desired_duck - m_duck) > 0.001f)
		{
			set_weather_duck(desired_duck, audio);
		}

		update_bed(step_seconds, inputs.sky_time01, audio);
		update_thunder(step_seconds, inputs, audio);
	}

	void ambient_director::update_bed(double step_seconds, double sky_time01, sound_manager& audio)
	{
		const phase p = phase_for(sky_time01);
		if (p != m_phase)
		{
			// a phase change: crossfade from whatever plays to a fresh track from the new phase's group.
			const phase previous = m_phase;
			m_phase = p;
			m_rotating = (p == phase::daytime || p == phase::night);
			// the 1999 time-of-day stings, over the top of the new bed. Skipped on the FIRST resolve
			// (previous == none) so entering the world does not announce a sunrise you did not watch.
			if (previous != phase::none)
			{
				if (p == phase::daytime)
				{
					audio.play(sound_bindings::event("daybreak"));
				}
				else if (p == phase::night)
				{
					audio.play(sound_bindings::event("nightfall"));
				}
			}
			start_bed(pick_track(group_for(p), {}), audio);
			return;
		}

		if (m_bed == invalid_voice_handle)
		{
			return; // dawn already finished (or a silent device) - hold quiet until the phase changes
		}

		m_elapsed += step_seconds;
		if (m_rotating)
		{
			// begin the next variation a crossfade before the current one loops back, so day/night never
			// sits on one track. Avoid immediately repeating the same variation.
			if (m_track_length > 0.0 && m_elapsed >= m_track_length - bed_crossfade_seconds)
			{
				start_bed(pick_track(group_for(p), m_track_id), audio);
			}
		}
		else
		{
			// dawn plays ONCE: when it has run its length, dissolve to silence and do NOT restart it.
			if (m_track_length > 0.0 && m_elapsed >= m_track_length)
			{
				audio.fade_out_and_stop(m_bed, bed_crossfade_seconds);
				m_bed = invalid_voice_handle;
				m_track_id.clear();
				return;
			}
		}

		// track the effective gain as the map (walking into a building) or weather duck shifts underfoot,
		// with no track swap - ramp the held voice to the new level.
		const float gain = effective_bed_gain();
		if (m_bed != invalid_voice_handle && std::abs(gain - m_applied_gain) > 0.001f)
		{
			audio.fade_voice(m_bed, gain, weather_duck_seconds);
			m_applied_gain = gain;
		}
	}

	void ambient_director::update_rain(double step_seconds, const ambient_inputs& inputs, sound_manager& audio)
	{
		const std::span<const std::string_view> group = rain_group_for(inputs.map_kind);
		// hysteresis: once rain is up it holds down to the lower stop threshold; a skyless map never rains.
		bool want = m_rain.active ? (inputs.weather01 >= rain_stop_threshold) : (inputs.weather01 >= rain_threshold);
		if (group.empty())
		{
			want = false;
		}

		if (want && !m_rain.active)
		{
			start_layer(m_rain, group, rain_gain(inputs.weather01), audio);
		}
		else if (!want && m_rain.active)
		{
			stop_layer(m_rain, audio);
		}
		else if (m_rain.active)
		{
			rotate_layer(m_rain, group, step_seconds, audio);
			set_layer_gain(m_rain, rain_gain(inputs.weather01), audio); // ramp with intensity
		}
	}

	void ambient_director::update_storm(double step_seconds, const ambient_inputs& inputs, sound_manager& audio)
	{
		// storm rumble only over an outdoor sky (the same skyless-zeroing keeps weather01 at 0 indoors, but
		// gate on the group anyway so an indoor "reference map" future never rumbles a building interior).
		const bool has_sky = !rain_group_for(inputs.map_kind).empty();
		bool want = m_storm.active ? (inputs.weather01 >= storm_stop_threshold) : (inputs.weather01 >= storm_threshold);
		if (!has_sky)
		{
			want = false;
		}

		if (want && !m_storm.active)
		{
			start_layer(m_storm, storm_rumble_group, storm_gain(inputs.weather01), audio);
		}
		else if (!want && m_storm.active)
		{
			stop_layer(m_storm, audio);
		}
		else if (m_storm.active)
		{
			rotate_layer(m_storm, storm_rumble_group, step_seconds, audio);
			set_layer_gain(m_storm, storm_gain(inputs.weather01), audio); // ramp with proximity
		}
	}

	void ambient_director::update_thunder(double step_seconds, const ambient_inputs& inputs, sound_manager& audio)
	{
		// a NEW flash is a rising edge of flash_active; only during an actual storm, so a stray flash outside
		// the storm band never cracks.
		const bool new_strike = inputs.flash_active && !m_prev_flash_active;
		if (new_strike && inputs.weather01 >= storm_threshold && m_pending_count < max_pending_strikes)
		{
			const double dist_px = std::hypot(inputs.flash_x - inputs.listener_x, inputs.flash_y - inputs.listener_y);
			const double dist_tiles = dist_px / static_cast<double>(hb::shared::game::tile_pixels);
			const double delay = std::clamp(dist_tiles * thunder_delay_per_tile, thunder_min_delay, thunder_max_delay);

			pending_strike& strike = m_pending[m_pending_count++];
			strike.countdown = delay;
			strike.world_x = inputs.flash_x;
			strike.world_y = inputs.flash_y;
			strike.track_id = pick_track(thunderstrike_group, {});
		}
		m_prev_flash_active = inputs.flash_active;

		// count each pending strike down; fire (positional - the mixer attenuates far strikes) and remove.
		for (std::size_t i = 0; i < m_pending_count;)
		{
			m_pending[i].countdown -= step_seconds;
			if (m_pending[i].countdown <= 0.0)
			{
				audio.play(m_pending[i].track_id, m_pending[i].world_x, m_pending[i].world_y);
				m_pending[i] = m_pending[--m_pending_count]; // swap-remove; re-check the moved-in slot
			}
			else
			{
				++i;
			}
		}
	}

	void ambient_director::set_weather_duck(float level, sound_manager& audio)
	{
		m_duck = std::clamp(level, 0.0f, 1.0f);
		if (m_bed != invalid_voice_handle)
		{
			const float gain = effective_bed_gain();
			audio.fade_voice(m_bed, gain, weather_duck_seconds);
			m_applied_gain = gain;
		}
	}

	void ambient_director::stop(sound_manager& audio)
	{
		if (m_bed != invalid_voice_handle)
		{
			audio.fade_out_and_stop(m_bed, bed_crossfade_seconds);
			m_bed = invalid_voice_handle;
		}
		stop_layer(m_rain, audio);
		stop_layer(m_storm, audio);
		m_pending_count = 0;
		m_prev_flash_active = false;
		m_duck = 1.0f;
		m_phase = phase::none;
		m_track_id.clear();
		m_elapsed = 0.0;
		m_applied_gain = 1.0f;
	}

} // namespace hb::client
