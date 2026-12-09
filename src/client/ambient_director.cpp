#include "ambient_director.h"

#include "sound_bindings.h" // the daybreak / nightfall stings, bound in data like every other event

#include "shared/game/tile_geometry.h" // tile_pixels: world px -> tiles for the thunder delay distance
#include "shared/util/log.h"           // warns once when a sounds.json tag group comes up empty

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <random>
#include <string>
#include <string_view>

namespace hb::client
{
	namespace
	{
		// An empty group silences its layer, so a typo in sounds.json is reported once at startup.
		std::span<const std::string_view> resolve_group(std::string_view tag)
		{
			const std::span<const std::string_view> ids = sound_catalog::ids_with_tag(tag);
			if (ids.empty())
			{
				log::warning("ambient: sound group '{}' has no sounds - its layer stays silent (check sounds.json)", tag);
			}
			return ids;
		}
	} // namespace

	ambient_director::ambient_director()
		: m_early_morning_ids(resolve_group(early_morning_tag)),
		  m_daytime_ids(resolve_group(daytime_tag)),
		  m_night_ids(resolve_group(night_tag)),
		  m_rain_outdoor_ids(resolve_group(rain_outdoor_tag)),
		  m_rain_indoor_ids(resolve_group(rain_indoor_tag)),
		  m_storm_rumble_ids(resolve_group(storm_rumble_tag)),
		  m_thunderstrike_ids(resolve_group(thunderstrike_tag)),
		  m_rng(std::random_device{}()) // audio variety only, not gameplay: a wall-entropy seed is fine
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

	std::span<const std::string_view> ambient_director::group_for(phase p) const
	{
		switch (p)
		{
		case phase::early_morning:
			return m_early_morning_ids;
		case phase::daytime:
			return m_daytime_ids;
		case phase::night:
			return m_night_ids;
		case phase::none:
		default:
			return {};
		}
	}

	// The indoor route is plumbed but dormant: the screen zeroes weather01 on skyless maps today.
	std::span<const std::string_view> ambient_director::rain_group_for(map_environment::map_light map_kind) const
	{
		switch (map_kind)
		{
		case map_environment::map_light::cycle:
			return m_rain_outdoor_ids;
		case map_environment::map_light::indoor:
			return m_rain_indoor_ids;
		case map_environment::map_light::dungeon:
		default:
			return {};
		}
	}

	// Linear map of `value` from [in_lo, in_hi] to [out_lo, out_hi], clamped to the output range.
	float ambient_director::remap_clamped(double value, double in_lo, double in_hi, float out_lo, float out_hi)
	{
		if (in_hi <= in_lo)
		{
			return out_lo;
		}
		const double t = std::clamp((value - in_lo) / (in_hi - in_lo), 0.0, 1.0);
		return out_lo + static_cast<float>(t) * (out_hi - out_lo);
	}

	float ambient_director::rain_gain(double weather01)
	{
		const double t = std::clamp((weather01 - rain_light_weather) / (rain_heavy_weather - rain_light_weather),
		                            0.0, 1.0);
		const double curved = std::pow(t, rain_gain_curve);
		return rain_light_gain + static_cast<float>(curved) * (rain_heavy_gain - rain_light_gain);
	}

	float ambient_director::storm_gain(double weather01)
	{
		return remap_clamped(weather01, storm_distant_weather, storm_overhead_weather, storm_distant_gain,
		                     storm_overhead_gain);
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
		// a roll that lands on the track just played steps to a different one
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
		m_track_length = 0.0;
		m_elapsed = 0.0;
		if (track_id.empty())
		{
			return; // an empty target just fades the bed to silence
		}
		// the stream opens first and leaves its length cached, so the file is read once
		m_bed = audio.play_loop(track_id, bed_crossfade_seconds);
		m_track_length = audio.sound_length_seconds(track_id);
		// the fresh voice comes in at its effective gain, so a swap indoors or mid-weather never blares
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
		// play_loop rises toward full; steer it to the layer's real level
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
		// the next variation starts a crossfade before this one loops, carrying the current gain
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

		// weather first, so the bed duck reflects THIS frame's rain/storm before the bed re-applies its gain
		update_rain(step_seconds, inputs, audio);
		update_storm(step_seconds, inputs, audio);

		const float desired_duck = (m_rain.active || m_storm.active) ? weather_bed_duck : 1.0f;
		if (std::abs(desired_duck - m_duck) > bed_gain_change_epsilon)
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
			const phase previous = m_phase;
			m_phase = p;
			m_rotating = (p == phase::daytime || p == phase::night);
			// the 1999 time-of-day stings; skipped on entering the world, which watched no sunrise
			if (previous != phase::none)
			{
				if (p == phase::daytime)
				{
					audio.play(sound_bindings::event(daybreak_sting_event));
				}
				else if (p == phase::night)
				{
					audio.play(sound_bindings::event(nightfall_sting_event));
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
			// the next variation starts a crossfade before this one loops, never repeating immediately
			if (m_track_length > 0.0 && m_elapsed >= m_track_length - bed_crossfade_seconds)
			{
				start_bed(pick_track(group_for(p), m_track_id), audio);
			}
		}
		else
		{
			// dawn plays ONCE: when it has run its length, dissolve to silence and do not restart it
			if (m_track_length > 0.0 && m_elapsed >= m_track_length)
			{
				audio.fade_out_and_stop(m_bed, bed_crossfade_seconds);
				m_bed = invalid_voice_handle;
				m_track_id.clear();
				return;
			}
		}

		// follow the map (walking into a building) or the weather duck without a track swap
		const float gain = effective_bed_gain();
		if (m_bed != invalid_voice_handle && std::abs(gain - m_applied_gain) > bed_gain_change_epsilon)
		{
			audio.fade_voice(m_bed, gain, weather_duck_seconds);
			m_applied_gain = gain;
		}
	}

	void ambient_director::update_rain(double step_seconds, const ambient_inputs& inputs, sound_manager& audio)
	{
		const std::span<const std::string_view> group = rain_group_for(inputs.map_kind);
		// hysteresis: once up, rain holds down to the lower stop threshold; a skyless map never rains
		bool want = m_rain.active ? (inputs.weather01 >= rain_stop_threshold) : (inputs.weather01 >= rain_threshold);
		if (group.empty() || inputs.snowing)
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
		// gated on the sky too, so a future sheltered-rain map never rumbles a building interior
		const bool has_sky = !rain_group_for(inputs.map_kind).empty();
		bool want = m_storm.active ? (inputs.weather01 >= storm_stop_threshold) : (inputs.weather01 >= storm_threshold);
		if (!has_sky)
		{
			want = false;
		}

		if (want && !m_storm.active)
		{
			start_layer(m_storm, m_storm_rumble_ids, storm_gain(inputs.weather01), audio);
		}
		else if (!want && m_storm.active)
		{
			stop_layer(m_storm, audio);
		}
		else if (m_storm.active)
		{
			rotate_layer(m_storm, m_storm_rumble_ids, step_seconds, audio);
			set_layer_gain(m_storm, storm_gain(inputs.weather01), audio); // ramp with proximity
		}
	}

	void ambient_director::update_thunder(double step_seconds, const ambient_inputs& inputs, sound_manager& audio)
	{
		// a new flash is a rising edge, and only a storm's flash cracks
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
			strike.track_id = std::string(pick_track(m_thunderstrike_ids, {}));
		}
		m_prev_flash_active = inputs.flash_active;

		// fire each due strike positionally (the mixer attenuates far ones) and swap-remove it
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
