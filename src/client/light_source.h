#pragma once

#include "shadow.h" // shadow_projection

#include "shared/game/day_cycle.h" // the SHARED day-night boundaries (the client no longer declares its own)
#include "shared/util/claude_testing.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace hb::client
{

	// The world's single light: the "giant lamp" - a MAP-ANCHORED point at (world_x, world_y) on the ground
	// plane, altitude world-pixels above it. Every caster derives its OWN shadow_projection from its own
	// position relative to the lamp, so shadows fan radially and stretch/contract with the light's height -
	// place the lamp far (the defaults) and rays become locally near-parallel, reading as a sun. The
	// SERVER's world clock drives the lamp's travel (the client only relays it); a smooth client-side
	// altitude wobble keeps the scene from looking frozen (cosmetic - never synced).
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
	//
	// THE BOUNDARIES ARE NOT DECLARED HERE ANY MORE, they are ALIASED from the shared clock contract
	// (shared/game/day_cycle.h). They used to be an independent second declaration of the same two
	// numbers the server paces its clock against, agreeing only by coincidence of authorship - harmless
	// while the client merely displayed whatever t the server pushed, but the client now ADVANCES t
	// locally between pushes and paces each phase against these edges. Two declarations would mean the
	// client counting the day out against a boundary the server is not using the moment either moved.
	// The client-facing names stay, because every call site below reads as sunrise/sunset rather than as
	// a wire contract - what is gone is the second DEFINITION.
	// Note the 50/50 above is a split of t, not of real time: the two phases are given separate real
	// durations (world_clock carries both), so equal spans of t can take very unequal seconds.
	inline constexpr double light_cycle_day_start = hb::shared::game::day_phase_start; // sunrise (transition centers here)
	inline constexpr double light_cycle_day_end = hb::shared::game::day_phase_end;     // sunset (transition centers here)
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

	// THE CELESTIAL FILLS: the light layer starts BLACK and every source ADDS into it; the finished field
	// then MULTIPLIES the world (final = world * light), which is what keeps the pixel art's own contrast.
	// Nothing is lit for free - "daylight" is the SUN contributing a full-view fill, not the absence of a
	// light pass. That inversion is the whole point: while day was the colour the buffer was CLEARED to, no
	// cloud, canopy or roof could ever stand between it and the ground, because you cannot occlude a
	// constant. Full day = a faint warm sunlight tint ("normal, maybe a light yellow-ish tone"); the moon
	// carries the gentle white-blue floor the scene sinks to - clearly night, still playable.
	//
	// The sun and the moon are a HANDOVER, not two lights both shining: the sun burns at time_strength and
	// the moon at its exact complement, the same curve the shadow crossfade rides, so light and shadows move
	// in lockstep. That is why their fills ADD rather than screen. A convex combination is bounded by the
	// brighter of the pair, so the sum can never clip (the per-channel maxima over the whole cycle are the
	// sun fill's own channels, today 255 / 244 / 202 - they were quoted as literals here and went stale the
	// moment that fill was retuned, so they are named rather than copied now), and it reproduces the
	// pre-inversion day<->night ambient lerp bit for bit.
	// Screening them would subtract the union's cross term ts*(1-ts)*sun*moon/255 - measured at up to 24/255
	// on a channel through dawn and dusk, and hue-shifted warm because blue loses 1.6x what red does. The
	// trap worth recording: screen is EXACT at noon and at midnight, so a noon-plus-midnight check PASSES
	// that broken mapping and misses a visibly darker, more orange dawn across 28% of the cycle. Screen is
	// still right for genuinely INDEPENDENT overlapping sources, which is what the lamp-pool merge is.
	//
	// DO NOT LOWER THE SUN "to leave headroom for the emitters". Four passes defined their daytime
	// behaviour as "the field is already saturated, so I vanish": the lamp day-fade gate, the effect-light
	// pools and halos, the in-layer bolt light, and the lightning wash. All four are REMOVED for now
	// (.claude/design/plans/partial/lighting-rework.md 1a), so nothing depends on this today - but every one of them comes
	// back as a field contributor, and a sun lowered in the meantime would un-hide them together.
	// THE SUN IS YELLOW, AND ORANGE WHEN IT IS LOW (user spec). Two tints rather than one, because a single
	// flat colour is wrong at both ends of the day: what makes dawn read as dawn is the light changing COLOUR
	// with the angle, not just dimming. A low sun's light travels much further through the air and arrives
	// with the blue scattered out of it, so the fill leans from warm yellow overhead to orange at the horizon.
	//
	// THIS IS NOT A HUE-ONLY CHANGE, whatever a previous version of this comment claimed. The fill went from
	// {255, 250, 232} to {255, 244, 202}, and only RED held: green fell 250 -> 244 and blue 232 -> 202. Green
	// is the channel carrying most of the luminance (~72% of Rec.709 luma, against red's ~21%), so the honest
	// figure is that NOON LUMINANCE IS ABOUT 2.6% LOWER than it was (2.8% on Rec.601 weights) - and more than
	// that through dawn and dusk, where sun_tint blends toward light_sun_horizon, which is lower again on both
	// of the channels that moved.
	//
	// That cost was traded KNOWINGLY against the standing warning above about lowering the sun: the warmth is
	// an approved look and it is worth its 2.6%. Do not "restore" the old numbers on the strength of the
	// arithmetic alone - the arithmetic was never the argument.
	//
	// WHAT IT DOES MEAN, and the reason it is written down rather than waved off: this fill is the CEILING of
	// the multiply layer, so moving it rebaselined every authored gain measured against it. If effect or
	// emitter gains are retuned later and come out reading dimmer than the notes they were originally tuned
	// to, THIS is the reference that moved underneath them.
	inline constexpr color light_sun_fill{255, 244, 202, 255};    // full day, sun high: warm yellow
	inline constexpr color light_sun_horizon{255, 176, 104, 255}; // dawn and dusk, sun low: orange
	inline constexpr color light_moon_fill{56, 68, 100, 255};  // the moon + skyglow: the floor at midnight

	// THE PLAYER'S FOCUS LIGHT: the one emitter in this file that is not a light in the world at all. It is
	// ARTIFICIAL and non-diegetic - nothing in the fiction carries it - and its whole job is to draw the eye
	// to where the player is (user 2026-07-27). Everything else here models something; this one models the
	// player's attention, which is why it gets exemptions no physical source may have (see focus_light_color).
	//
	// It used to be a DIFFERENCE - the near-night level minus the far floor - and that only ever worked
	// because the layer CLEARED to that floor, so the pool's job was literally to lift one ambient level to
	// the other. The inversion moved the floor onto the moon, which turned the difference into a live
	// hazard: it subtracts a CELESTIAL constant, so a moon retune would silently re-scale the player's
	// focus, and the scheduled moon/skyglow split would drain it toward nothing with no line deleted and no
	// build error. So it is now an emitter in its own right - an authored tint, an authored reach, its own
	// ramp - exactly the shape the sun and the moon have.
	//
	// The numbers are CARRIED OVER, not re-tuned: the promotion is a re-homing. The near-night level is kept
	// as the constant the tint derives FROM because that subtraction is what the tint means - at full night
	// the pool's centre lifts the moon's floor back to the familiar look right around you, and the falloff
	// carries the rest of the view down to the bare floor. The static_assert is what makes the derivation
	// CHECKABLE rather than merely documented: constexpr arithmetic follows its inputs in silence, so
	// without it a narrowed moon would move this light instead of failing the build and forcing a decision.
	//
	// One channel of that tint: how far the near-night look sits ABOVE the floor. Guarded exactly as the
	// retired runtime accessor guarded it - a floor above the near level contributes nothing rather than
	// wrapping the unsigned subtraction into a blinding value.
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

	// Its reach, in WORLD pixels. This is a whole-view GRADIENT, not a spotlight: 840 spans well past the
	// view corner (~500px at the default zoom, where the cubic falloff still carries ~7% of the tint), which
	// is what makes it read as "you can always see better close to you" rather than as a torch the player is
	// holding. Two rounds of user sizing landed it; re-authoring it to a lamp-scale radius would be a
	// redesign, not a promotion. It lives HERE, beside the tint it colours, because the two are one light -
	// they sat in different files while this was a difference, which is how a reach and a colour drift apart.
	inline constexpr float light_focus_radius = 840.0f;

	// Ground light lies ON the ground, and the ground is seen at an angle, so a round pool foreshortens to an
	// ELLIPSE half as tall as it is wide. The lamps author both radii themselves (15 x 7.5 tiles); this is the
	// same 2:1 for the one ground light with no authored pair. The reach above is the WIDE axis and is
	// unchanged - 420 px still clears the view's half-height, so what the two rounds of sizing landed still
	// holds vertically while the pool stops being a circle laid over a world that has none.
	inline constexpr float light_ground_iso_ratio = 0.5f;
	inline constexpr float light_focus_radius_y = light_focus_radius * light_ground_iso_ratio;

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

		// Steers the lamp along the day-night cycle (the server's world clock, or a map's pinned time).
		// time01 in [0, 1]: night in the outer quarters, the sun's approved sub-arc across the
		// middle half (noon at 0.5), with wide smooth crossfades centered on sunrise/sunset. Both night
		// ends look identical, so a looping clock wraps seamlessly at midnight.
		void set_time_of_day(double time01, double wobble)
		{
			const double time = std::clamp(time01, 0.0, 1.0);
			m_time01 = time; // the CLAMPED value: what the model actually stands at, not what it was handed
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

		// The SUN's contribution to the field: a full-view fill riding the day curve. sky_keep is how much of
		// the sky reaches the ground (1 = clear); today the weather hands over one scalar for the whole sky,
		// and the occlusion phase replaces it with a real mask - which is the entire reason the sun is a fill
		// DRAWN INTO the buffer rather than the colour the buffer is cleared to.
		[[nodiscard]] color sun_fill_color(double sky_keep) const
		{
			return scaled_fill(sun_tint(), m_time_strength * sky_keep);
		}

		// The sun's COLOUR at this hour, yellow overhead through orange at the horizon. Keyed off the day
		// curve because that curve IS the sun's height here - 1 with the sun up, 0 with it on the horizon -
		// so the colour and the brightness cannot disagree about what time it is.
		//
		// The orange lands where it can be SEEN, which is the reason this is worth doing rather than picking
		// one warm constant: at full night the fill is scaled to nothing and the tint is moot, so the whole
		// visible range of the blend is dawn and dusk.
		[[nodiscard]] color sun_tint() const
		{
			const double low = std::clamp(1.0 - m_time_strength, 0.0, 1.0);
			const auto blend = [low](std::uint8_t high_channel, std::uint8_t horizon_channel)
			{
				const double from = high_channel;
				const double to = horizon_channel;
				return static_cast<std::uint8_t>(std::lround(from + (to - from) * low));
			};
			return color{blend(light_sun_fill.r, light_sun_horizon.r),
			             blend(light_sun_fill.g, light_sun_horizon.g),
			             blend(light_sun_fill.b, light_sun_horizon.b), opaque_alpha};
		}

		// The MOON's contribution: the floor the scene sinks to at midnight, on the exact inverse ramp.
		// sky_keep attenuates it too, and MUST - an overcast has always pulled the night down as far as the
		// day, so dimming only the sun would leave a stormy night brighter than a clear one. That is the most
		// tempting wrong move here after screen-vs-add, because "clouds occlude the sun" reads as sun-only.
		[[nodiscard]] color moon_fill_color(double sky_keep) const
		{
			return scaled_fill(light_moon_fill, (1.0 - m_time_strength) * sky_keep);
		}

#ifdef DEF_CLAUDE_TESTING
		// THE PRE-INVERSION AMBIENT: the single colour the light layer used to be CLEARED to - the day/night
		// lerp with the weather's sky_keep (1 - gloom) folded in - kept so the old model stays callable now
		// that the layer starts black and the two fills above add into it. It has two jobs, and both need it
		// to be evaluable on the SAME FRAME as the new model: the debug read-out prints it beside sun+moon so
		// the agreement can be READ rather than eyeballed, and debug_legacy_ambient draws it instead of the
		// fills so the old look can be judged without a rebuild. The world clock is server-driven and never
		// stops, so the same dawn moment cannot be captured twice across two builds - a same-frame comparison
		// is the only kind the clock, the flame flicker and the cloud drift cannot confound.
		// It now OWNS the lerp rather than delegating: the inversion is the change that retired
		// ambient_color(), so this is where that arithmetic came to live. The DOUBLE rounding is the point
		// and must not be tidied into one - the lerp rounds to 8 bits, then sky_keep rounds again, exactly
		// as the retired accessor and its caller did between them. Collapsing it would make this "close to"
		// the old value instead of byte-identical to it, and byte-identical is the whole claim.
		// RETIRE THIS WITH THE TOGGLE once clouds attenuate the sun separately from the moon: one flat colour
		// cannot express that frame, so the comparison stops meaning anything rather than merely going stale.
		[[nodiscard]] color legacy_ambient_color(double sky_keep) const
		{
			const auto blend = [&](std::uint8_t sun_channel, std::uint8_t moon_channel)
			{
				const auto lerped = static_cast<std::uint8_t>(
					std::lround(sun_channel * m_time_strength + moon_channel * (1.0 - m_time_strength)));
				// clamped because sky_keep is a caller-supplied scale, not a proven 0..1 - today's gloom
				// bottoms out at 0.65 so it never bites, but an unclamped lround would wrap the cast
				return static_cast<std::uint8_t>(
					std::clamp<std::int32_t>(std::lround(lerped * sky_keep), 0, max_channel));
			};
			return color{blend(light_sun_fill.r, light_moon_fill.r), blend(light_sun_fill.g, light_moon_fill.g),
			             blend(light_sun_fill.b, light_moon_fill.b), opaque_alpha};
		}
#endif

		// THE PLAYER'S FOCUS LIGHT's contribution: the authored artificial tint on the exact ramp the moon
		// rides, so it burns at full night and is gone through the day - the pool only exists when the
		// darkness does. The light pass gives it its shape (light_focus_radius through the shared cubic glow
		// texture), and the falloff is what turns one flat tint into "you see better close by".
		//
		// It runs through the SAME scaled_fill the celestial pair does, which is what makes the promotion
		// bit-exact rather than merely close: the retired difference rounded lround(max(0, near - far) *
		// night) and this rounds lround(tint * night) over the identical integers, so no frame moves (swept
		// over 2,000,001 ramp positions: zero mismatches). At full night the centre still lifts the floor to
		// exactly light_focus_near_night.
		//
		// THE TWO EXEMPTIONS, because this light is artificial and MUST NOT obey the physical rules:
		//   IT CASTS NO SHADOW. Enforced by staying out of whatever source list the shadow pass reads - see
		//     the comment at in_game_screen's combined_projection_at. A shadow-casting focus light would
		//     erase the player's own shadow and re-aim it at their own feet.
		//   IT IS NEVER OCCLUDED. Enforced by DRAW ORDER: the light pass adds it AFTER the cloud pass and it
		//     is never routed through the celestial fill, so nothing that stands between the sky and the
		//     ground can touch it. Walking behind a cloud, a canopy or a roof must not cost the player the
		//     one thing marking where they are.
		// It also takes NO sky_keep, unlike the sun and the moon, and that is now correct rather than the
		// inconsistency it was: gloom occludes the SKY, and an artificial light is not in the sky. The
		// inversion fixed it - do not "fix" it again.
		[[nodiscard]] color focus_light_color() const
		{
			return scaled_fill(light_focus_tint, 1.0 - m_time_strength);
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
		// The raw cycle position the model was last steered to (0.5 = noon, 0 = midnight), for the debug
		// read-out. It has to come from HERE and not from the server clock the client relays: indoor maps
		// pin the model to noon and always-night maps to midnight while that clock keeps turning, so a
		// read-out fed from the clock would report dusk over a map standing at full midday. time_strength()
		// alone cannot substitute either - it is 0 through the whole night and 1 through the whole day, so
		// it cannot tell morning from evening.
		[[nodiscard]] double time_of_day() const { return m_time01; }

		// One light's ground projection for one caster: displacement per unit height = (caster - light) /
		// altitude, with the stretch cap + fade as a safety net (the clamped day arc rarely reaches it).
		// Public because it is the ONE projection rule every light shares. Today only the celestial pair
		// calls it, with map-scale positions - the local emitters that called it with pixel-scale ones (a
		// lamp post's flame a head-height above its base, a lightning strike) were deleted with the rest of
		// the bespoke lights, .claude/design/plans/partial/lighting-rework.md 1a. It stays public and stays THE rule so a
		// local light rebuilt into the field bends and stretches by exactly the same geometry the sun does.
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
		// geometry is reined in at the cap so nothing smears across the whole screen. Public because a
		// LOCAL emitter has to size its shadow altitude against this cap (land it at the rim of its own
		// pool, or the pool's falloff and the shadow's dissolve end at different distances). No such
		// emitter exists right now - both callers went with the bespoke lights - and it stays public
		// because the ones rebuilt into the field will need it back, unchanged.
		static constexpr double fade_start_stretch = 1.5;
		static constexpr double max_stretch = 3.0;

	private:
		static constexpr std::int32_t max_channel = 255;          // the 8-bit channel ceiling
		static constexpr std::uint8_t opaque_alpha = 255; // both light composites need the buffer's alpha full

		// Wobble shape: two slow non-harmonic sines (radians/second) blended unevenly. Full period ~40s and
		// ~23s - felt, not watched.
		static constexpr double wobble_speed_a = 0.157;
		static constexpr double wobble_speed_b = 0.273;
		static constexpr double wobble_weight_a = 0.62;
		static constexpr double wobble_weight_b = 0.38;

		// Below this altitude the lamp counts as set (a hair above zero to dodge the division blow-up).
		static constexpr double sunk_altitude_pixels = 1.0;

		// One emitter's 8-bit contribution at a given strength. Every celestial fill rounds HERE and only
		// here, so two contributors summing into one buffer can never quantise differently from each other -
		// which is what lets the pair reproduce the single value the layer used to be cleared to.
		[[nodiscard]] static color scaled_fill(const color& full_strength, double strength)
		{
			const auto level = [&](std::uint8_t channel)
			{
				return static_cast<std::uint8_t>(
					std::clamp<std::int32_t>(std::lround(channel * strength), 0, max_channel));
			};
			return color{level(full_strength.r), level(full_strength.g), level(full_strength.b), opaque_alpha};
		}

		// default-constructed = noon (matches light_default_time), so a scene stands at midday until the
		// server clock's first push arrives rather than starting in an arbitrary dark
		double m_x = light_path_center;
		double m_y = light_path_center + light_cycle_south_noon;
		double m_altitude = light_cycle_peak_altitude;
		double m_wobble = light_default_wobble;
		double m_time01 = light_default_time; // the cycle position m_time_strength was derived from
		double m_time_strength = 1.0; // 1 = full day; eases to 0 at the range ends (night)
		double m_wobble_phase_a = 0.0;
		double m_wobble_phase_b = 0.0;
		int m_map_width = 1;
		int m_map_height = 1;
	};

} // namespace hb::client
