#pragma once

#include "shadow.h" // shadow_projection

#include <algorithm>
#include <cmath>
#include <numbers>

namespace hb::client
{

// The world's single light: the "giant lamp" - a MAP-ANCHORED point at (world_x, world_y) on the ground
// plane, altitude world-pixels above it. Every caster derives its OWN shadow_projection from its own
// position relative to the lamp, so shadows fan radially and stretch/contract with the light's height -
// place the lamp far (the defaults) and rays become locally near-parallel, reading as a sun. A server
// day/night cycle will drive the lamp's travel later; for now the Debug-tab sliders steer it, and a
// smooth client-side altitude wobble keeps the scene from looking frozen (cosmetic - never synced).
//
// Parameters are NORMALIZED to the map so one set of numbers works on any map: x in map widths (0 = west
// edge, 1 = east edge), y in map heights, altitude in map WIDTHS (one axis so non-square maps do not
// skew).
//
// THE DAY-NIGHT CYCLE: one time-of-day parameter drives the whole lamp. Day sits in the MIDDLE of the
// range and night at BOTH ends, so a looping cycle (t wraps 1 -> 0 inside the night) is seamless - both
// extremes are the same sunless dark. The sun rises far in the east, travels a straight line THROUGH the
// map center while its altitude arcs sin(pi * day_phase) to its peak at noon (t = 0.5, the sun highest
// over the middle of the map), and sets far in the west; outside the day span it is below the horizon
// and casts nothing. Dawn/dusk behavior needs no extra rules: a low sun means huge stretch, and the
// projection's stretch fade dissolves the long shadows into twilight on its own.
// DAY AND NIGHT SPLIT 50/50 (user 2026-07-03): day owns the middle half of the cycle (sunrise 0.25,
// noon 0.5, sunset 0.75), night the outer quarters - midnight is the wrap point, so a looping clock
// stays seamless. The sun's GEOMETRY never leaves the approved sub-arc (edge_phase, from the earlier
// "25%..75% positions are the new limits" tuning): it sweeps the arc across the day span and its
// shadows FADE IN PLACE through a WIDE transition centered on each boundary - the ambient, the sun's
// shadows, and the moon's shadows all glide across the same dawn/dusk window instead of snapping in
// the last few percent (user: "right now it's like a 5% from day to night").
inline constexpr double light_cycle_day_start = 0.25;       // sunrise (transition centers here)
inline constexpr double light_cycle_day_end = 0.75;         // sunset (transition centers here)
inline constexpr double light_cycle_transition_half = 0.07; // half-width of each dawn/dusk crossfade
inline constexpr double light_cycle_edge_phase = 1.0 / 7.0; // the approved sub-arc's ends on the sine
inline constexpr double light_cycle_travel_half = 3.0; // map widths east/west of center at the horizons
// The noon peak must dwarf the map so midday shadows sit UNDER their casters everywhere (stretch at the
// far corner ~ 0.7 / peak): 6.0 gives ~0.12 - a tucked nub - where the earlier 2.4 left a visible
// sideways cast ("below the tree instead of under it"). It also makes the height arc READ: the sun
// falls from 6.0 at noon to ~2.6 by mid-morning/afternoon, so shadow length visibly tracks the hour
// instead of looking locked near midday.
inline constexpr double light_cycle_peak_altitude = 6.0; // map widths straight over the center at noon
inline constexpr double light_path_center = 0.5; // the east-west travel is centered on the map
// The travel line runs SOUTH of the map, not through it: with the sun always somewhat south of every
// caster, a shadow always keeps a northward (up-screen) component, so its tip sweeps a smooth SUNDIAL
// ARC across the day - long west-and-slightly-north at morning, due-north at noon, mirrored east at
// evening - instead of flattening and flipping left/right for casters that sit on the travel line
// (the user's 2026-07-03 "shadow just stays flat" feedback). This also restores the original rule that
// the light stays at the bottom, shadows falling away from the viewer.
//
// The path dips DEEPER south toward noon: with a constant offset the tip's northward reach bottoms out
// at midday (a U-shaped tip path); deepening the south offset with the altitude arc lifts the noon tip
// slightly ABOVE the morning/evening tips instead - a gentle upside-down-U arch (user 2026-07-03:
// "upside down U shape, but don't make the arch too much"; ends ~0.29 of caster height, noon ~0.33).
inline constexpr double light_cycle_south_offset = 0.75; // map heights south, at the range ends
inline constexpr double light_cycle_south_noon = 2.0;    // map heights south, at noon (the arch)
inline constexpr double light_default_time = 0.5;     // noon
inline constexpr double light_night_time = 0.0;       // midnight (the seamless wrap end - full night)
inline constexpr double light_default_wobble = 0.10;  // fraction of altitude the wobble drifts (user spec)

// THE AMBIENT: the world layer is MULTIPLIED by this color each frame (a white ambient is an exact
// no-op). Full day = a faint warm sunlight tint ("normal, maybe a light yellow-ish tone"); night = the
// gentle white-blue moonlit dark - clearly night, still playable, contrast preserved. The blend rides
// time_strength, the same curve the shadow crossfade uses, so light and shadows move in lockstep.
//
// Night has TWO levels: the look NEAR the player, and the deeper FAR darkness the scene sinks into
// with distance - the light layer clears to the far color and a soft radial pool around the player
// lifts their surroundings back to the near level ("you can almost always see better closer to you";
// gentle, not a spotlight). During the day the two collapse to the same value, so the pool vanishes.
inline constexpr color light_ambient_day{255, 250, 232, 255};
inline constexpr color light_ambient_night{112, 130, 172, 255};   // near the player (the familiar night)
inline constexpr color light_ambient_night_far{56, 68, 100, 255}; // away from the player (user: darker edges)

// THE MOON: at night the light becomes a fixed lamp due south of the map (the SAME spot at both wrap
// ends, so a looping clock stays seamless), casting soft white-blue shadows at a fraction of the sun's
// opacity. Its shadows fade in exactly as the sun's fade out (the 1 - time_strength ramp).
inline constexpr double light_moon_x = 0.5;             // due south of the map center
inline constexpr double light_moon_south = 2.0;         // map heights south (matches the noon sun line)
inline constexpr double light_moon_altitude = 4.0;      // map widths - lower than the noon sun
inline constexpr double light_moon_shadow_opacity = 0.35; // fraction of the sun's shadow darkness

class light_source
{
public:
	// The map the normalized parameters resolve against (world pixels). Call on map enter.
	void set_map_size(int width_pixels, int height_pixels)
	{
		m_map_width = std::max(width_pixels, 1);
		m_map_height = std::max(height_pixels, 1);
	}

	// Steers the lamp along the day-night cycle (from the Debug-tab slider today, the server clock
	// later). time01 in [0, 1]: night in the outer quarters, the sun's approved sub-arc across the
	// middle half (noon at 0.5), with wide smooth crossfades centered on sunrise/sunset. Both night
	// ends look identical, so a looping clock wraps seamlessly at midnight.
	void set_time_of_day(double time01, double wobble)
	{
		const double time = std::clamp(time01, 0.0, 1.0);
		// the sun sweeps the approved sub-arc across the DAY span and parks at its edge geometry
		// outside it (faded to nothing there anyway - the moon owns the night)
		const double day_span = light_cycle_day_end - light_cycle_day_start;
		const double day_fraction = std::clamp((time - light_cycle_day_start) / day_span, 0.0, 1.0);
		const double phase = light_cycle_edge_phase + day_fraction * (1.0 - 2.0 * light_cycle_edge_phase);
		const double arc = std::sin(phase * std::numbers::pi);
		m_x = light_path_center + light_cycle_travel_half * (1.0 - 2.0 * phase); // east -> center -> west
		// the south offset deepens with the arc (0 at the sub-arc ends, 1 at noon), lifting the noon tip
		// slightly above the ends - the gentle upside-down-U tip path
		const double arc_at_edge = std::sin(light_cycle_edge_phase * std::numbers::pi);
		const double south_blend = std::clamp((arc - arc_at_edge) / (1.0 - arc_at_edge), 0.0, 1.0);
		m_y = light_path_center + light_cycle_south_offset
		    + (light_cycle_south_noon - light_cycle_south_offset) * south_blend;
		m_altitude = light_cycle_peak_altitude * arc;
		// the day strength: 1 through the day, 0 through the night, gliding across a smoothstep band
		// centered on each boundary - shadows dissolve/return IN PLACE and the ambient rides the same
		// curve, so the whole transition is one gradual dawn/dusk instead of a snap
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

	// Advances the smooth altitude wobble: two slow sines with non-harmonic periods, so the drift never
	// visibly repeats and never steps. Purely cosmetic client-side motion.
	void advance(double step_seconds)
	{
		m_wobble_phase_a += step_seconds * wobble_speed_a;
		m_wobble_phase_b += step_seconds * wobble_speed_b;
	}

	// The per-caster ground projection: displacement per unit of caster height = (caster - lamp) /
	// altitude (similar triangles), capped so dusk shadows stretch long but never smear forever, and
	// faded out as the stretch grows / the lamp sinks (real shadows dissolve at dusk, not blacken).
	[[nodiscard]] shadow_projection projection_at(double caster_world_x, double caster_world_y) const
	{
		// the sun and the moon cross-fade through dawn/dusk: sun shadows carry time_strength, moon
		// shadows the inverse (scaled to their softer opacity). One shadow per caster - the stronger
		// light wins; at the handover both are faint, so the direction change is unobtrusive.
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

	// The scene's BASE ambient for the world-layer multiply (the away-from-the-player level), blended
	// day <-> night on the same curve as the shadow crossfade so light and shadows always agree.
	[[nodiscard]] color ambient_color() const
	{
		const double day = m_time_strength;
		const auto blend = [&](std::uint8_t day_channel, std::uint8_t night_channel)
		{
			return static_cast<std::uint8_t>(
				std::lround(day_channel * day + night_channel * (1.0 - day)));
		};
		return color{blend(light_ambient_day.r, light_ambient_night_far.r),
		             blend(light_ambient_day.g, light_ambient_night_far.g),
		             blend(light_ambient_day.b, light_ambient_night_far.b), 255};
	}

	// The soft additive pool drawn around the PLAYER in the light layer: the near-vs-far night
	// difference, scaled by how deep into night we are. Zero during the day (the pool only exists when
	// the darkness does); the glow texture's radial falloff turns it into "see better close by".
	[[nodiscard]] color player_glow_color() const
	{
		const double night = 1.0 - m_time_strength;
		const auto delta = [&](int near_channel, int far_channel)
		{
			return static_cast<std::uint8_t>(
				std::lround(std::max(0, near_channel - far_channel) * night));
		};
		return color{delta(light_ambient_night.r, light_ambient_night_far.r),
		             delta(light_ambient_night.g, light_ambient_night_far.g),
		             delta(light_ambient_night.b, light_ambient_night_far.b), 255};
	}

	// Readouts for the debug overlay / overview marker.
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
	// The day strength (1 = full day, 0 = night at the range ends): the shadow dissolve, and the hook
	// the ambient day/night color pass keys off next.
	[[nodiscard]] double time_strength() const { return m_time_strength; }

	// One light's ground projection for one caster: displacement per unit height = (caster - light) /
	// altitude, with the stretch cap + fade as a safety net (the clamped day arc rarely reaches it).
	// Public because it is the ONE projection rule every light shares - the sun and moon call it with
	// map-scale positions, and the object-mounted lamps (a lamp post's flame a head-height above its
	// base) call it with pixel-scale ones; local lamp shadows therefore bend and stretch by exactly
	// the same geometry as the celestial ones.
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

	// Stretch shaping: today's look sits at ~0.75 length-per-height; shadows keep full strength until
	// double that, dissolve entirely by max_stretch (a low-sun cast ~3x the caster's height), and the
	// geometry is reined in at the cap so nothing smears across the whole screen. Public so the
	// object-lamp shadow pass can size a lamp's shadow altitude to land this cap at its pool's rim.
	static constexpr double fade_start_stretch = 1.5;
	static constexpr double max_stretch = 3.0;

private:
	// Wobble shape: two slow non-harmonic sines (radians/second) blended unevenly. Full period ~40s and
	// ~23s - felt, not watched.
	static constexpr double wobble_speed_a = 0.157;
	static constexpr double wobble_speed_b = 0.273;
	static constexpr double wobble_weight_a = 0.62;
	static constexpr double wobble_weight_b = 0.38;

	// Below this altitude the lamp counts as set (a hair above zero to dodge the division blow-up).
	static constexpr double sunk_altitude_pixels = 1.0;

	// default-constructed = noon (matches light_default_time), so release builds - where the Debug-tab
	// steering never runs - stand at midday until the server clock drives the cycle
	double m_x = light_path_center;
	double m_y = light_path_center + light_cycle_south_noon;
	double m_altitude = light_cycle_peak_altitude;
	double m_wobble = light_default_wobble;
	double m_time_strength = 1.0; // 1 = full day; eases to 0 at the range ends (night)
	double m_wobble_phase_a = 0.0;
	double m_wobble_phase_b = 0.0;
	int m_map_width = 1;
	int m_map_height = 1;
};

} // namespace hb::client
