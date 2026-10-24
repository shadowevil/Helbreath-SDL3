#pragma once

#include "light_tone.h"
#include "shadow.h" // shadow_projection

#include "shared/game/day_cycle.h" // the SHARED day-night boundaries (the client no longer declares its own)
#include "shared/util/claude_testing.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace hb::client
{

	// The world's single light: a MAP-ANCHORED "giant lamp" every caster projects from, normalized to the map
	// (altitude in map widths). Server-clock driven; its altitude wobble is cosmetic and never synced.

	// Day is the middle half of t, night both ends so the wrap is seamless (user 2026-07-03). The boundaries
	// ALIAS the shared clock contract, so the client paces t against the server's own edges.
	inline constexpr double light_cycle_day_start = hb::shared::game::day_phase_start; // sunrise (transition centers here)
	inline constexpr double light_cycle_day_end = hb::shared::game::day_phase_end;     // sunset (transition centers here)
	inline constexpr double light_cycle_transition_half = 0.07; // half-width of each dawn/dusk crossfade
	inline constexpr double light_cycle_edge_phase = 1.0 / 7.0; // the approved sub-arc's ends on the sine
	inline constexpr double light_cycle_travel_half = 3.0; // map widths east/west of center at the horizons
	// The noon peak dwarfs the map so midday shadows tuck UNDER their casters (stretch ~0.12 at the far corner).
	inline constexpr double light_cycle_peak_altitude = 6.0; // map widths straight over the center at noon
	inline constexpr double light_path_center = 0.5; // the east-west travel is centered on the map
	// The travel line runs SOUTH of the map so a shadow tip sweeps a sundial arc; it dips deeper toward noon
	// for a gentle upside-down-U tip path (user 2026-07-03).
	inline constexpr double light_cycle_south_offset = 0.75; // map heights south, at the range ends
	inline constexpr double light_cycle_south_noon = 2.0;    // map heights south, at noon (the arch)
	inline constexpr double light_default_time = 0.5;     // noon
	inline constexpr double light_night_time = 0.0;       // midnight (the seamless wrap end - full night)
	inline constexpr double light_default_wobble = 0.10;  // fraction of altitude the wobble drifts (user spec)

	// THE CELESTIAL FILLS, added into a black layer that multiplies the world; sun and moon hand over, so they
	// add. The sun fill is the multiply ceiling: do not lower it, and a retune rebaselines every gain.
	inline constexpr color light_sun_fill{255, 244, 202, 255};    // full day, sun high: warm yellow
	inline constexpr color light_sun_horizon{255, 176, 104, 255}; // dawn and dusk, sun low: orange
	inline constexpr color light_moon_fill{56, 68, 100, 255};  // the moon + skyglow: the floor at midnight
	// The Neutral light tone (Graphics > Light tone): the SUN's colours only; lamps, moon and night never read these.
	inline constexpr color light_sun_fill_neutral{255, 255, 255, 255};   // full day: white, crisp
	inline constexpr color light_sun_horizon_neutral{255, 226, 190, 255}; // dawn and dusk: a faint peach, so it still reads as morning or evening

	// THE PLAYER'S FOCUS LIGHT, artificial (user 2026-07-27): its tint is the near-night look above the moon
	// floor, and the static_assert fails a moon retune rather than re-scaling it. No underflow past 0.
	[[nodiscard]] constexpr std::uint8_t light_focus_channel(std::uint8_t near_channel,
	                                                         std::uint8_t floor_channel)
	{
		return static_cast<std::uint8_t>(near_channel > floor_channel ? near_channel - floor_channel : 0);
	}

	inline constexpr color light_focus_near_night{112, 130, 172, 255}; // the night look right around you
	inline constexpr color light_focus_tint{
		light_focus_channel(light_focus_near_night.r, light_moon_fill.r),
		light_focus_channel(light_focus_near_night.g, light_moon_fill.g),
		light_focus_channel(light_focus_near_night.b, light_moon_fill.b), 255};
	static_assert(light_focus_tint.r == 56 && light_focus_tint.g == 62 && light_focus_tint.b == 72,
	              "the focus light is ARTIFICIAL and must not ride a celestial retune. If the moon's fill "
	              "moved on purpose, decide what the player's focus should be and author light_focus_tint "
	              "directly - do not let a moon/skyglow split re-scale it by arithmetic.");

	// Its reach in world px: a whole-view GRADIENT, not a torch (two rounds of user sizing landed it).
	inline constexpr float light_focus_radius = 840.0f;

	// Ground light foreshortens to an ellipse half as tall as it is wide (the lamps author 15 x 7.5 tiles).
	inline constexpr float light_ground_iso_ratio = 0.5f;
	inline constexpr float light_focus_radius_y = light_focus_radius * light_ground_iso_ratio;

	// A soft ground pool's taper: the field light every radial pool is baked and drawn with.
	inline constexpr double ground_pool_falloff_power = 3.0; // long and faint - a pool ends in nothing much
	// How long a soft pool's light is along a line through its centre, in radii: the falloff's integral over
	// [-1, 1], 2 / (power + 1). A row of pools this far apart sums to an even strip of its own peak.
	inline constexpr double ground_pool_axis_length_radii = 2.0 / (ground_pool_falloff_power + 1.0);

	// THE LIFTED POOL (HB-0397): a light hanging above the ground throws a pool that grows with its height.
	// A source this high is fully AIRBORNE; on the floor it lights the ground with its own pixels and needs none.
	inline constexpr double lifted_pool_airborne_height = 48.0; // world px, ~1.5 tiles
	// An airborne effect's pool at no lift: an underlay, not the light (retired-lights.md 11a).
	inline constexpr double lifted_pool_underlay_share = 0.35;
	// The lift at which the share is fully grown: 4 tiles, under Celebrating Light's 140-155 px bursts.
	inline constexpr double lifted_pool_full_height = 128.0; // world px
	// The share at full lift: the ground pool IS the light there, since the source hangs in the air. Sized so a
	// gain-0.6 burst peaks at ~1.0, the pre-07-30 Celebrating Light pool.
	inline constexpr double lifted_pool_full_share = 1.65;
	// Reach gained per world px of lift - a higher source spreads wider - and its ceiling (4 tiles), so a meteor at
	// 460 px cannot wash half the screen.
	inline constexpr double lifted_pool_reach_per_lift = 0.35;
	inline constexpr double lifted_pool_max_reach = 128.0; // world px

	// How airborne a source `height` world px up is: 0 on the floor, 1 from the airborne height on.
	[[nodiscard]] inline double lifted_pool_airborne(double height)
	{
		return std::clamp(height / lifted_pool_airborne_height, 0.0, 1.0);
	}

	// The pool's share at `lift`: the underlay below the airborne height, growing to the full share.
	[[nodiscard]] inline double lifted_pool_share(double lift)
	{
		const double grown = std::clamp((lift - lifted_pool_airborne_height)
		                                    / (lifted_pool_full_height - lifted_pool_airborne_height),
		                                0.0, 1.0);
		return lifted_pool_underlay_share + (lifted_pool_full_share - lifted_pool_underlay_share) * grown;
	}

	// The reach a pool gains from `lift`, added to its own.
	[[nodiscard]] inline double lifted_pool_reach(double lift)
	{
		return std::min(lift * lifted_pool_reach_per_lift, lifted_pool_max_reach);
	}

	// THE MOON: a fixed lamp due south of the map, its soft shadows fading in as the sun's fade out.
	inline constexpr double light_moon_x = 0.5;             // due south of the map center
	inline constexpr double light_moon_south = 2.0;         // map heights south (matches the noon sun line)
	inline constexpr double light_moon_altitude = 4.0;      // map widths - lower than the noon sun
	inline constexpr double light_moon_shadow_opacity = 0.35; // fraction of the sun's shadow darkness

	class light_source
	{
	public:
		// --- steering ---
		// The map the normalized parameters resolve against (world pixels). Call on map enter.
		void set_map_size(int width_pixels, int height_pixels)
		{
			m_map_width = std::max(width_pixels, 1);
			m_map_height = std::max(height_pixels, 1);
		}

		// Steers the lamp along the cycle (the server's world clock, or a map's pinned time). time01 in [0, 1].
		void set_time_of_day(double time01, double wobble)
		{
			const double time = std::clamp(time01, 0.0, 1.0);
			m_time01 = time; // the CLAMPED value: what the model actually stands at, not what it was handed
			// the sun sweeps the sub-arc across the DAY span and parks at its edge outside it (faded out there)
			const double day_span = light_cycle_day_end - light_cycle_day_start;
			const double day_fraction = std::clamp((time - light_cycle_day_start) / day_span, 0.0, 1.0);
			const double phase = light_cycle_edge_phase + day_fraction * (1.0 - 2.0 * light_cycle_edge_phase);
			const double arc = std::sin(phase * std::numbers::pi);
			m_x = light_path_center + light_cycle_travel_half * (1.0 - 2.0 * phase); // east -> center -> west
			// the south offset deepens with the arc, lifting the noon tip slightly above the ends
			const double arc_at_edge = std::sin(light_cycle_edge_phase * std::numbers::pi);
			const double south_blend = std::clamp((arc - arc_at_edge) / (1.0 - arc_at_edge), 0.0, 1.0);
			m_y = light_path_center + light_cycle_south_offset
			    + (light_cycle_south_noon - light_cycle_south_offset) * south_blend;
			m_altitude = light_cycle_peak_altitude * arc;
			// the day strength glides across a smoothstep band centred on each boundary
			const auto smooth01 = [](double value)
			{
				const double clamped = std::clamp(value, 0.0, 1.0);
				return clamped * clamped * (3.0 - 2.0 * clamped);
			};
			const double rise = smooth01((time - (light_cycle_day_start - light_cycle_transition_half))
			                             / (2.0 * light_cycle_transition_half));
			const double fall = smooth01(((light_cycle_day_end + light_cycle_transition_half) - time)
			                             / (2.0 * light_cycle_transition_half));
			m_time_strength = std::min(rise, fall);
			m_wobble = wobble;
		}

		// Advances the cosmetic altitude wobble: two slow non-harmonic sines, so it never repeats or steps.
		void advance(double step_seconds)
		{
			m_wobble_phase_a += step_seconds * wobble_speed_a;
			m_wobble_phase_b += step_seconds * wobble_speed_b;
		}

		// --- shadows ---
		// The per-caster projection: sun carries time_strength, moon the inverse; the stronger wins.
		[[nodiscard]] shadow_projection projection_at(double caster_world_x, double caster_world_y) const
		{
			const double sun_strength = m_time_strength;
			const double moon_strength = (1.0 - m_time_strength) * light_moon_shadow_opacity;
			if (moon_strength > sun_strength)
			{
				return project_from(light_moon_x * m_map_width,
				                    (light_path_center + light_moon_south) * m_map_height,
				                    light_moon_altitude * m_map_width, moon_strength, caster_world_x,
				                    caster_world_y);
			}
			return project_from(world_x_pixels(), world_y_pixels(), effective_altitude_pixels(), sun_strength,
			                    caster_world_x, caster_world_y);
		}

		// --- the fills ---
		// The SUN's full-view fill on the day curve. sky_keep is how much sky reaches the ground (1 = clear).
		[[nodiscard]] color sun_fill_color(double sky_keep) const
		{
			return scaled_fill(sun_tint(), m_time_strength * sky_keep);
		}

		// The sun's colour at this hour, keyed off the day curve (its height here), so colour and brightness
		// agree about the time; the orange shows only through dawn and dusk.
		[[nodiscard]] color sun_tint() const
		{
			const double low = std::clamp(1.0 - m_time_strength, 0.0, 1.0);
			const auto blend = [low](std::uint8_t high_channel, std::uint8_t horizon_channel)
			{
				const double from = high_channel;
				const double to = horizon_channel;
				return static_cast<std::uint8_t>(std::lround(from + (to - from) * low));
			};
			const bool neutral = m_light_tone == light_tone::neutral;
			const color& high = neutral ? light_sun_fill_neutral : light_sun_fill;
			const color& horizon = neutral ? light_sun_horizon_neutral : light_sun_horizon;
			return color{blend(high.r, horizon.r), blend(high.g, horizon.g), blend(high.b, horizon.b),
			             opaque_alpha};
		}

		// The sun's colour set (Graphics > Light tone); read live each frame, so a change shows at once.
		void set_light_tone(light_tone tone) { m_light_tone = tone; }

		// The MOON's fill on the inverse ramp. sky_keep MUST attenuate it too, or a stormy night outshines a
		// clear one.
		[[nodiscard]] color moon_fill_color(double sky_keep) const
		{
			return scaled_fill(light_moon_fill, (1.0 - m_time_strength) * sky_keep);
		}

#ifdef DEF_CLAUDE_TESTING
		// The pre-inversion ambient the layer used to be CLEARED to, for a same-frame comparison with sun+moon.
		// The DOUBLE rounding is deliberate (byte-identical to the retired accessor); retire this with the toggle.
		[[nodiscard]] color legacy_ambient_color(double sky_keep) const
		{
			const auto blend = [&](std::uint8_t sun_channel, std::uint8_t moon_channel)
			{
				const auto lerped = static_cast<std::uint8_t>(
					std::lround(sun_channel * m_time_strength + moon_channel * (1.0 - m_time_strength)));
				// clamped because sky_keep is caller-supplied, not a proven 0..1
				return static_cast<std::uint8_t>(
					std::clamp<std::int32_t>(std::lround(lerped * sky_keep), 0, max_channel));
			};
			return color{blend(light_sun_fill.r, light_moon_fill.r), blend(light_sun_fill.g, light_moon_fill.g),
			             blend(light_sun_fill.b, light_moon_fill.b), opaque_alpha};
		}
#endif

		// THE PLAYER'S FOCUS LIGHT on the moon's ramp, through the same scaled_fill (bit-exact with the retired
		// difference). Artificial, so it casts NO shadow, is NEVER occluded, and takes no sky_keep.
		[[nodiscard]] color focus_light_color() const
		{
			return scaled_fill(light_focus_tint, 1.0 - m_time_strength);
		}

		// --- read-outs (the debug overlay / overview marker) ---
		[[nodiscard]] double world_x_pixels() const { return m_x * m_map_width; }
		[[nodiscard]] double world_y_pixels() const { return m_y * m_map_height; }
		[[nodiscard]] double base_altitude_pixels() const { return m_altitude * m_map_width; }
		[[nodiscard]] double effective_altitude_pixels() const
		{
			// the wobble rides the base altitude, weighted toward the slower sine for a lazy drift
			const double drift = wobble_weight_a * std::sin(m_wobble_phase_a)
			    + wobble_weight_b * std::sin(m_wobble_phase_b);
			return base_altitude_pixels() * (1.0 + m_wobble * drift);
		}
		[[nodiscard]] double normalized_x() const { return m_x; }
		[[nodiscard]] double normalized_y() const { return m_y; }
		[[nodiscard]] double normalized_altitude() const { return m_altitude; }
		[[nodiscard]] double wobble_amount() const { return m_wobble; }
		// The day strength (1 = full day, 0 = night at the range ends).
		[[nodiscard]] double time_strength() const { return m_time_strength; }
		// The cycle position last steered to - from HERE, not the server clock, because indoor and night maps
		// pin the model while that clock keeps turning.
		[[nodiscard]] double time_of_day() const { return m_time01; }

		// THE one projection rule every light shares: displacement per unit height = (caster - light) / altitude,
		// capped and faded as the stretch grows.
		[[nodiscard]] static shadow_projection project_from(double light_x, double light_y,
		                                                    double altitude_pixels, double base_strength,
		                                                    double caster_x, double caster_y)
		{
			if (altitude_pixels <= sunk_altitude_pixels || base_strength <= 0.0)
			{
				return shadow_projection{0.0f, 0.0f, 0.0f};
			}
			double x_per_height = (caster_x - light_x) / altitude_pixels;
			double y_per_height = (caster_y - light_y) / altitude_pixels;
			const double stretch = std::hypot(x_per_height, y_per_height);
			double strength = base_strength;
			if (stretch > fade_start_stretch)
			{
				strength *= std::clamp(1.0 - (stretch - fade_start_stretch) / (max_stretch - fade_start_stretch),
				                       0.0, 1.0);
			}
			if (stretch > max_stretch)
			{
				const double rein_in = max_stretch / stretch;
				x_per_height *= rein_in;
				y_per_height *= rein_in;
			}
			return shadow_projection{static_cast<float>(x_per_height), static_cast<float>(y_per_height),
			                         static_cast<float>(strength)};
		}

		// Stretch shaping: full strength to 1.5 length-per-height, dissolved and reined in by 3.0. Public so a
		// local emitter can size its shadow altitude against the cap.
		static constexpr double fade_start_stretch = 1.5;
		static constexpr double max_stretch = 3.0;

	private:
		static constexpr std::int32_t max_channel = 255;  // the 8-bit channel ceiling
		static constexpr std::uint8_t opaque_alpha = 255; // both light composites need the buffer's alpha full

		// Wobble shape: two slow non-harmonic sines (radians/second, periods ~40 s and ~23 s) blended unevenly.
		static constexpr double wobble_speed_a = 0.157;
		static constexpr double wobble_speed_b = 0.273;
		static constexpr double wobble_weight_a = 0.62;
		static constexpr double wobble_weight_b = 0.38;

		// Below this altitude the lamp counts as set (a hair above zero to dodge the division blow-up).
		static constexpr double sunk_altitude_pixels = 1.0;

		// One emitter's 8-bit contribution at a strength. Every celestial fill rounds HERE and only here.
		[[nodiscard]] static color scaled_fill(const color& full_strength, double strength)
		{
			const auto level = [&](std::uint8_t channel)
			{
				return static_cast<std::uint8_t>(
					std::clamp<std::int32_t>(std::lround(channel * strength), 0, max_channel));
			};
			return color{level(full_strength.r), level(full_strength.g), level(full_strength.b), opaque_alpha};
		}

		// default-constructed = noon, so a scene stands at midday until the server clock's first push
		double m_x = light_path_center;
		double m_y = light_path_center + light_cycle_south_noon;
		double m_altitude = light_cycle_peak_altitude;
		double m_wobble = light_default_wobble;
		double m_time01 = light_default_time; // the cycle position m_time_strength was derived from
		double m_time_strength = 1.0; // 1 = full day; eases to 0 at the range ends (night)
		light_tone m_light_tone = light_tone::warm;
		double m_wobble_phase_a = 0.0;
		double m_wobble_phase_b = 0.0;
		int m_map_width = 1;
		int m_map_height = 1;
	};

} // namespace hb::client
