#pragma once

#include "cover_fit.h" // cover_fit (backdrop-anchored flame glows map through it)
#include "renderer.h"  // renderer, texture

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numbers>
#include <span>
#include <vector>

namespace hb::client
{

	// A flame flicker in [0, 1]: layered sines at incommensurate rates read as organic, never periodic. Shared by
	// the front-end screens (login / main menu / settings) that light their backdrops with the same torch feel.
	[[nodiscard]] inline double flicker(double t, double phase)
	{
		const double v = 0.62 + 0.22 * std::sin(t * 10.0 + phase) + 0.12 * std::sin(t * 17.3 + phase * 2.3)
		                 + 0.08 * std::sin(t * 27.9 + phase * 0.6);
		return std::clamp(v, 0.0, 1.0);
	}

	// A flame painted into a cover-fit backdrop (a wall torch, a hanging lantern), located in SOURCE-IMAGE
	// pixels so its glow follows the art as the visible crop changes with resolution. The phase is per-flame so
	// two lanterns on one wall never flicker in lockstep.
	struct backdrop_flame
	{
		int image_x = 0; // glow center, in source-image pixels
		int image_y = 0;
		double phase = 0.0;
	};

	// How bright and how large that glow reads. The defaults are the main menu's torches; the login and settings
	// backdrops dim and resize them from there (the numbers are that screen's, the MATH is not).
	struct backdrop_flame_style
	{
		color tint{255, 240, 180, 255}; // white-yellow
		double min_intensity = 0.5;
		double max_intensity = 1.0;
		double image_radius = 200.0; // glow radius in SOURCE-IMAGE pixels; the cover fit scales it to output
		double radius_jitter = 0.12; // +/- fraction of the radius, driven by the flicker
	};

	// Draws one additive radial glow per flame, in OUTPUT space, sized and placed through the cover fit. Every
	// front-end backdrop lights itself this way and all three wrote the same eight lines out by hand; the
	// arithmetic lives here now so a change to how a flame reads cannot land on one screen and miss two.
	// `glow` is the make_glow texture the screen already owns (nullptr = nothing to draw).
	inline void draw_backdrop_flames(renderer& target, const texture* glow, int glow_size,
	                                 std::span<const backdrop_flame> flames, const cover_fit& fit,
	                                 const backdrop_flame_style& style, double elapsed)
	{
		if (glow == nullptr)
		{
			return;
		}
		for (const backdrop_flame& flame : flames)
		{
			const double f = flicker(elapsed, flame.phase);
			const double intensity = style.min_intensity + (style.max_intensity - style.min_intensity) * f;
			const double radius =
				style.image_radius * fit.scale() * (1.0 - style.radius_jitter + 2.0 * style.radius_jitter * f);
			const float center_x = fit.to_output_x(static_cast<float>(flame.image_x));
			const float center_y = fit.to_output_y(static_cast<float>(flame.image_y));
			const color tint{style.tint.r, style.tint.g, style.tint.b,
			                 static_cast<std::uint8_t>(intensity * 255.0 + 0.5)};
			target.draw_tinted_scaled_additive(*glow, rect{0, 0, glow_size, glow_size},
			                                   static_cast<float>(center_x - radius),
			                                   static_cast<float>(center_y - radius), static_cast<float>(2.0 * radius),
			                                   static_cast<float>(2.0 * radius), tint);
		}
	}

	// THE S-CURVE, named because nothing in src/ had a name for it and this file was writing it out by hand in
	// more than one bake. t*t*(3 - 2t) over a clamped input: zero slope at BOTH ends, which is the whole reason
	// light reaches for it instead of a straight ramp - whatever it eases has no visible shoulder where it
	// starts and none where it stops. Hand-written it is four characters away from t*t*(3 - 2*t*t) or a missing
	// clamp, and neither mistake looks wrong until it is on screen.
	[[nodiscard]] inline double smoothstep01(double t)
	{
		const double clamped = std::clamp(t, 0.0, 1.0);
		return clamped * clamped * (3.0 - 2.0 * clamped);
	}

	// THE ONE RADIAL FALLOFF, as a function rather than a loop body, because it is baked into a texture here
	// AND evaluated on the CPU by the light field - and the two disagreeing about how lit a spot is would put a
	// sprite in the dark while the ground under it glows.
	//
	// `d` is 0 at the centre and 1 at the rim. Two parameters shape it, and between them they cover every tier
	// a real fixture has (a beam-angle / field-angle diagram, user 2026-07-29):
	//   plateau - the fraction of the radius held at FULL strength before any falloff starts. This is what
	//             gives light an EDGE: at 0 the light is brightest only at the exact centre and everything
	//             outside is already falling away, which reads as a smudge with no boundary; at 0.65 there is a
	//             flat lit disc and then a rim you can see.
	//   power   - how the remaining rim falls. 3.0 is a long faint taper (the outer FIELD, which should end in
	//             nothing in particular); ~1.6 is a firm shoulder (the BEAM, which should end).
	[[nodiscard]] inline double glow_falloff(double d, double plateau, double power)
	{
		if (d >= 1.0)
		{
			return 0.0;
		}
		if (d <= plateau)
		{
			return 1.0;
		}
		const double rim = (d - plateau) / (1.0 - plateau); // 0 at the plateau's edge, 1 at the rim
		return std::pow(1.0 - rim, power);
	}

	// Builds the radial glow sprite once: opaque white RGB carrying glow_falloff as ALPHA, size x size RGBA.
	// The draw tint colors it and the additive blend turns it into light. Defaults are the plain cubic taper
	// every soft light in the front-end screens wants.
	[[nodiscard]] inline std::unique_ptr<texture> make_glow(renderer& target, int size, double plateau = 0.0,
	                                                        double falloff_power = 3.0)
	{
		std::vector<std::uint8_t> pixels(static_cast<std::size_t>(size) * static_cast<std::size_t>(size) * 4, 0);
		const double center = (size - 1) / 2.0;
		for (int y = 0; y < size; ++y)
		{
			for (int x = 0; x < size; ++x)
			{
				const double dx = x - center;
				const double dy = y - center;
				const double d = std::sqrt(dx * dx + dy * dy) / center; // 0 at center, 1 at the edge
				const double a = glow_falloff(d, plateau, falloff_power);
				const std::size_t i =
					(static_cast<std::size_t>(y) * static_cast<std::size_t>(size) + static_cast<std::size_t>(x)) * 4;
				pixels[i + 0] = 255;
				pixels[i + 1] = 255;
				pixels[i + 2] = 255;
				pixels[i + 3] = static_cast<std::uint8_t>(a * 255.0 + 0.5);
			}
		}
		return target.create_texture(pixels.data(), size, size);
	}

	// A BEAM strip: alpha depends only on the distance from the horizontal centre line - solid along the
	// middle, falling smoothly to nothing at the top and bottom edges. Stretched onto a quad whose long
	// axis follows a bolt segment and whose short axis is the beam width, it gives a soft-edged glowing
	// beam at any angle. Built SMOOTH (linear) because it is stretched far past its own size - a nearest
	// sample would band the falloff into hard stripes.
	// The shared body of both strips: white pixels whose alpha depends ONLY on the distance from the
	// horizontal centre line (0 on the line, 1 at either edge), with `falloff` turning that distance into
	// an alpha. Only the falloff differs between a beam and its glow, so only the falloff is written twice.
	template <typename falloff_fn>
	[[nodiscard]] inline std::unique_ptr<texture> make_strip(renderer& target, int size, falloff_fn falloff)
	{
		std::vector<std::uint8_t> pixels(static_cast<std::size_t>(size) * static_cast<std::size_t>(size) * 4, 0);
		const double center = (size - 1) / 2.0;
		for (int y = 0; y < size; ++y)
		{
			const double d = std::min(1.0, std::abs(y - center) / center);
			const auto alpha = static_cast<std::uint8_t>(falloff(d) * 255.0 + 0.5);
			for (int x = 0; x < size; ++x)
			{
				const std::size_t i =
					(static_cast<std::size_t>(y) * static_cast<std::size_t>(size) + static_cast<std::size_t>(x)) * 4;
				pixels[i + 0] = 255;
				pixels[i + 1] = 255;
				pixels[i + 2] = 255;
				pixels[i + 3] = alpha;
			}
		}
		return target.create_texture(pixels.data(), size, size, true);
	}

	[[nodiscard]] inline std::unique_ptr<texture> make_beam(renderer& target, int size)
	{
		// squared falloff keeps a bright core with soft shoulders
		return make_strip(target, size, [](double d) { return (1.0 - d) * (1.0 - d); });
	}

	// A LIGHT SHAFT: soft ACROSS its width and fading ALONG its length, so a quad stretched from a gap in the
	// cloud down to the ground is brightest where it leaves the cloud and gone by the time it lands. The
	// bright patch on the ground is NOT this - that is the sun simply not being blocked, which cloud
	// occlusion already gives for nothing. This is only the scattering you SEE in the air, which is why it
	// has to fade out rather than end.
	//
	// Mapped with the length along X and the width along Y, the same convention the channel strip uses.
	[[nodiscard]] inline std::unique_ptr<texture> make_shaft(renderer& target, int size)
	{
		std::vector<std::uint8_t> pixels(static_cast<std::size_t>(size) * static_cast<std::size_t>(size) * 4, 0);
		const double center = (size - 1) / 2.0;
		// BOTH ENDS FADE, and the head end matters as much as the tail: a shaft that is already at full
		// strength where it enters the picture reads as a beam with a top edge, and what you want to see is
		// only the scattering (user spec). Ramping in over the first stretch leaves a streak with no
		// findable start or finish - just the ray itself.
		constexpr double head_fade = 0.42; // fraction of the length spent ramping in from nothing
		// The ACROSS-width taper's exponent, named for exactly the reason head_fade is: it is a tunable that
		// decides what a shaft looks like, and it sat in the loop below as a bare 1.8 while the tunable beside
		// it had a name. Gentler than the pool's cubic taper on purpose - a shaft is lit air seen edge-on, so it
		// has to stay soft the whole way across and never show a side.
		constexpr double shaft_side_power = 1.8;
		std::vector<double> reach(static_cast<std::size_t>(size));
		double brightest = 0.0;
		for (int x = 0; x < size; ++x)
		{
			const double along = static_cast<double>(x) / (size - 1);
			// smoothstep in, so the top has no shoulder. smoothstep01 clamps, which is what the min() this
			// replaces was for - `along` is never negative, so only the upper end was ever in play.
			const double eased = smoothstep01(along / head_fade);
			// tail: squared, so most of the fade happens late and the shaft keeps its body instead of
			// tapering the whole way down
			const double fade = (1.0 - along) * (1.0 - along);
			reach[static_cast<std::size_t>(x)] = eased * fade;
			brightest = std::max(brightest, reach[static_cast<std::size_t>(x)]);
		}
		// normalised so softening the head changes the SHAPE and not the brightness - the peak stays where
		// it was tuned, it just no longer sits at the very top
		const double normalise = brightest > 0.0 ? 1.0 / brightest : 0.0;
		for (int y = 0; y < size; ++y)
		{
			// across: soft the whole way, so a shaft has no visible sides. This was re-typing glow_falloff's
			// no-plateau branch by hand - same curve, same rim cut-off - so it calls the shared one now and
			// every soft edge in this file stays one shape.
			const double across = std::abs(y - center) / center;
			const double side = glow_falloff(across, 0.0, shaft_side_power);
			for (int x = 0; x < size; ++x)
			{
				const double reach_here = reach[static_cast<std::size_t>(x)] * normalise;
				const std::size_t i =
					(static_cast<std::size_t>(y) * static_cast<std::size_t>(size) + static_cast<std::size_t>(x)) * 4;
				pixels[i + 0] = 255;
				pixels[i + 1] = 255;
				pixels[i + 2] = 255;
				pixels[i + 3] = static_cast<std::uint8_t>(side * reach_here * 255.0 + 0.5);
			}
		}
		return target.create_texture(pixels.data(), size, size, true);
	}

	// THE CLOUD PUFF'S PROFILE, named because TWO systems need it: the baker below paints it, and the
	// weather's coverage sampler measures the same clouds analytically to decide where a light shaft has a
	// hole to shine through. The sampler re-typed these numbers once and drifted immediately - it dropped
	// the core entirely and under-read coverage by 27% everywhere outside it, under a comment claiming it
	// used "the SAME profile the puff is drawn with". Both call glow_falloff with these now.
	inline constexpr double cloud_puff_core = 0.18;      // fraction of the radius held at full strength
	inline constexpr double cloud_puff_tail_power = 1.6; // gentle: a cloud has no edge, it just runs out

	// A CLOUD PUFF: soft nearly all the way through, with only a small core at full strength.
	//
	// NOT a plateau glow, which these used to borrow. A plateau holding full alpha across 62% of the radius
	// gives every puff a defined circular edge wherever it protrudes from the mass, so a cloud built from
	// them reads as a pile of discs rather than as cloud (user: "more circles in the sky"). A long gradual
	// falloff instead means overlapping puffs vary in DENSITY - thicker where several stack, thinning at the
	// fringes - which is what makes an irregular mass out of round parts.
	//
	// The plateau is not zero, though: some solid core is what keeps a heavy overcast from washing out into
	// a uniform haze with no shape in it at all.
	[[nodiscard]] inline std::unique_ptr<texture> make_cloud_puff(renderer& target, int size)
	{
		std::vector<std::uint8_t> pixels(static_cast<std::size_t>(size) * static_cast<std::size_t>(size) * 4, 0);
		const double center = (size - 1) / 2.0;
		for (int y = 0; y < size; ++y)
		{
			for (int x = 0; x < size; ++x)
			{
				const double dx = x - center;
				const double dy = y - center;
				const double d = std::sqrt(dx * dx + dy * dy) / center;
				const double a = glow_falloff(d, cloud_puff_core, cloud_puff_tail_power);
				const std::size_t i =
					(static_cast<std::size_t>(y) * static_cast<std::size_t>(size) + static_cast<std::size_t>(x)) * 4;
				pixels[i + 0] = 255;
				pixels[i + 1] = 255;
				pixels[i + 2] = 255;
				pixels[i + 3] = static_cast<std::uint8_t>(a * 255.0 + 0.5);
			}
		}
		return target.create_texture(pixels.data(), size, size, true);
	}

	// A PROJECTION CONE: the same radial falloff as make_glow, multiplied by an angular mask so the light is
	// thrown in one direction instead of everywhere. Baked FACING +X (screen right); the caller rotates the
	// quad to aim it, which is why one bake serves every facing and only the ANGLE needs its own texture.
	//
	// `softness` is how much of the half-angle is spent fading rather than held at full: 0 gives a hard wedge
	// with a visible straight edge (which reads as drawn geometry, not light), 1 gives a wash that merely
	// favours a direction. The angular rim is smoothstepped rather than cut for the same reason the radial rim
	// is a taper rather than a step - light has no edge.
	//
	// `plateau` and `falloff_power` are glow_falloff's own two shape parameters, in its own order, and BOTH
	// belong to the caller, because a cone is not a tier - it is a mask any tier can wear, and each tier has
	// its own radial curve. This used to take the power alone and bake a hardcoded plateau of 0, which was
	// harmless while the only caller was a lamp's FIELD, since the field is authored at no plateau anyway.
	// Then the beam tier began drawing through the cone as well (in_game_screen.cpp, the draw_cone_tier call
	// under lit.has_beam) and silently inherited a curve that was never the beam's. The beam ladder bakes
	// beam_plateau_for_rung(rung) at pool_beam_power 1.6, so on the top rung it still reads FULL strength out
	// to 0.62 of the beam radius - where the cone, plateau-less and carrying whatever power its one caller
	// passed (the FIELD's cubic), reads (1 - 0.62)^3 = 0.055. An 18x drop, on the tier carrying
	// pool_beam_share 0.72 against the field's 0.473: the bright bounded disc a hooded fitting is meant to lay
	// down came out as a point taper sitting inside a wedge.
	//
	// And it was a DISAGREEMENT, not only a look: local_shadow_claim evaluates the beam at the rung's plateau
	// to decide whose light owns a caster's shadow, so a character standing on the flat part of a coned beam
	// was claimed - and had their shadow aimed - by light the screen showed as having all but stopped reaching
	// them. That is the same failure glow_falloff's header exists to prevent, arriving through a bake that
	// took only half the curve.
	//
	// Neither parameter is defaulted, deliberately. A default on `plateau` forces one onto `falloff_power` as
	// well, and the five-argument call this signature replaces passes the POWER in what is now the plateau
	// slot: it would go on compiling, bind plateau = 3.0, and glow_falloff reads that as "hold full strength
	// out to three times the radius" - a flat disc with a cut edge, wrong in a way nothing would report. A
	// compile error at every call site, forcing each to state which tier it is baking, is the cheaper outcome.
	[[nodiscard]] inline std::unique_ptr<texture> make_cone_glow(renderer& target, int size, double cone_degrees,
	                                                             double softness, double plateau,
	                                                             double falloff_power)
	{
		std::vector<std::uint8_t> pixels(static_cast<std::size_t>(size) * static_cast<std::size_t>(size) * 4, 0);
		const double center = (size - 1) / 2.0;
		const double half_angle = std::clamp(cone_degrees, 1.0, 360.0) * 0.5 * std::numbers::pi / 180.0;
		// the angle held at FULL strength before the rim starts; the rest of the half-angle is the fade
		const double solid_angle = half_angle * (1.0 - std::clamp(softness, 0.0, 1.0));
		for (int y = 0; y < size; ++y)
		{
			for (int x = 0; x < size; ++x)
			{
				const double dx = x - center;
				const double dy = y - center;
				const double d = std::sqrt(dx * dx + dy * dy) / center;
				// The radial term, at whatever shape the CALLER's tier uses - the header says why that choice
				// is the caller's. It goes through glow_falloff rather than the pow this line used to write out
				// by hand, because a coned lamp is meant to BE the disc pool with an angular mask over it, and
				// local_shadow_claim evaluates glow_falloff on the CPU for this same emitter. See glow_falloff's
				// own header for the stake: the bake and the evaluation disagreeing about how lit a spot is puts
				// a sprite in the dark while the ground under it glows.
				double a = glow_falloff(d, plateau, falloff_power);
				if (a > 0.0 && half_angle < std::numbers::pi)
				{
					// how far off the +X axis this pixel sits, folded so both sides of the cone match
					const double off_axis = std::abs(std::atan2(dy, dx));
					if (off_axis >= half_angle)
					{
						a = 0.0;
					}
					else if (off_axis > solid_angle)
					{
						const double rim = (off_axis - solid_angle) / std::max(1e-6, half_angle - solid_angle);
						a *= 1.0 - smoothstep01(rim); // smoothstep out to the cone's edge
					}
				}
				const std::size_t i =
					(static_cast<std::size_t>(y) * static_cast<std::size_t>(size) + static_cast<std::size_t>(x)) * 4;
				pixels[i + 0] = 255;
				pixels[i + 1] = 255;
				pixels[i + 2] = 255;
				pixels[i + 3] = static_cast<std::uint8_t>(a * 255.0 + 0.5);
			}
		}
		return target.create_texture(pixels.data(), size, size, true);
	}

	// A CHANNEL strip: alpha falls off ACROSS the width and is constant ALONG the length, so a quad stretched
	// between two points of a path lights brightest on the line and fades either side. That is what a line
	// source looks like, and it is why a bolt cannot be drawn with the radial glow - a disc has a centre, a
	// channel has an axis.
	//
	// (This is make_beam_glow, back from .claude/design/plans/partial/lighting-rework.md 1a's reset. make_glow and
	// make_glow_premultiplied below stay whether or not they currently have a caller: they are the field's own
	// shapes, not a lamp's.)
	[[nodiscard]] inline std::unique_ptr<texture> make_beam_glow(renderer& target, int size)
	{
		std::vector<std::uint8_t> pixels(static_cast<std::size_t>(size) * static_cast<std::size_t>(size) * 4, 0);
		const double center = (size - 1) / 2.0;
		// CONCENTRATED ON THE AXIS. The core is deliberately narrow and the tail steep: a broad plateau with a
		// gentle roll-off reads as a glowing stripe painted along the bolt, where light coming OFF a channel is
		// intense right at it and gone a short way out. A low tail rather than a hard edge, though - lit air
		// has no boundary, and a cliff here reads as drawn geometry.
		constexpr double core_half = 0.05; // fraction of the half-width held at full strength
		constexpr double tail_power = 3.0; // higher = the skirt falls away faster
		for (int y = 0; y < size; ++y)
		{
			const double across = std::abs(y - center) / center; // 0 on the axis, 1 at the edge
			const auto alpha =
				static_cast<std::uint8_t>(glow_falloff(across, core_half, tail_power) * 255.0 + 0.5);
			for (int x = 0; x < size; ++x)
			{
				const std::size_t i =
					(static_cast<std::size_t>(y) * static_cast<std::size_t>(size) + static_cast<std::size_t>(x)) * 4;
				pixels[i + 0] = 255;
				pixels[i + 1] = 255;
				pixels[i + 2] = 255;
				pixels[i + 3] = alpha;
			}
		}
		return target.create_texture(pixels.data(), size, size, true);
	}

	// A thin elliptical RING sprite (white, alpha peaking in a narrow band near the rim, transparent
	// inside and out) - the rain ripple: drawn squashed and expanding, it reads as a ground ring
	// spreading from a drop's impact. Alpha carries the band so the additive/blend draw tints freely.
	[[nodiscard]] inline std::unique_ptr<texture> make_ring(renderer& target, int size)
	{
		std::vector<std::uint8_t> pixels(static_cast<std::size_t>(size) * static_cast<std::size_t>(size) * 4, 0);
		const double center = (size - 1) / 2.0;
		constexpr double ring_center_radius = 0.82; // the band's peak, as a fraction of the sprite radius
		constexpr double ring_half_width = 0.14;    // half-thickness of the band (soft on both sides)
		for (int y = 0; y < size; ++y)
		{
			for (int x = 0; x < size; ++x)
			{
				const double dx = x - center;
				const double dy = y - center;
				const double d = std::sqrt(dx * dx + dy * dy) / center; // 0 at center, 1 at the edge
				const double band = 1.0 - std::min(1.0, std::abs(d - ring_center_radius) / ring_half_width);
				const double a = band * band; // soft falloff to both sides of the band
				const std::size_t i =
					(static_cast<std::size_t>(y) * static_cast<std::size_t>(size) + static_cast<std::size_t>(x)) * 4;
				pixels[i + 0] = 255;
				pixels[i + 1] = 255;
				pixels[i + 2] = 255;
				pixels[i + 3] = static_cast<std::uint8_t>(a * 255.0 + 0.5);
			}
		}
		return target.create_texture(pixels.data(), size, size);
	}

	// The same radial glow with the falloff baked into RGB (a white-to-black ramp, alpha fully opaque) -
	// the PREMULTIPLIED form the light-merge blends need: neither has a source-alpha term (max ignores
	// alpha factors outright, screen spends both factors on the color terms), so an alpha-falloff glow
	// would slam its whole quad to the tint. Draw with draw_tinted_scaled_screen or draw_tinted_scaled_max
	// only - never with the alpha-blended or additive draws, which expect make_glow instead.
	[[nodiscard]] inline std::unique_ptr<texture> make_glow_premultiplied(renderer& target, int size,
	                                                                      double plateau = 0.0,
	                                                                      double falloff_power = 3.0)
	{
		std::vector<std::uint8_t> pixels(static_cast<std::size_t>(size) * static_cast<std::size_t>(size) * 4, 0);
		const double center = (size - 1) / 2.0;
		for (int y = 0; y < size; ++y)
		{
			for (int x = 0; x < size; ++x)
			{
				const double dx = x - center;
				const double dy = y - center;
				const double d = std::sqrt(dx * dx + dy * dy) / center; // 0 at center, 1 at the edge
				// the same curve make_glow bakes, at whatever shape the caller asked for - the two are one
				// falloff in two encodings, so it must not be written differently in each
				const double a = glow_falloff(d, plateau, falloff_power);
				const auto level = static_cast<std::uint8_t>(a * 255.0 + 0.5);
				const std::size_t i =
					(static_cast<std::size_t>(y) * static_cast<std::size_t>(size) + static_cast<std::size_t>(x)) * 4;
				pixels[i + 0] = level;
				pixels[i + 1] = level;
				pixels[i + 2] = level;
				pixels[i + 3] = 255;
			}
		}
		return target.create_texture(pixels.data(), size, size);
	}

}
