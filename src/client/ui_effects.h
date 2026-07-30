#pragma once

#include "renderer.h" // renderer, texture

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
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

// (make_beam_glow, the wide low-tailed strip a bolt's channel glow rode, went with the bolt light -
// design/plans/lighting-rework.md 1a. make_glow and make_glow_premultiplied below stay whether or not
// they currently have a caller: they are the field's own shapes, not a lamp's.)

// A PLATEAU glow: full alpha across most of the disc with one smooth roll-off at the rim - an even
// wash of light rather than a hot point (the radial cubic glow reads as a bright burst; lightning
// wants uniform coverage that simply ends softly).
[[nodiscard]] inline std::unique_ptr<texture> make_flat_glow(renderer& target, int size)
{
	std::vector<std::uint8_t> pixels(static_cast<std::size_t>(size) * static_cast<std::size_t>(size) * 4, 0);
	const double center = (size - 1) / 2.0;
	constexpr double plateau_radius = 0.62; // full strength out to here (fraction of the sprite radius)
	for (int y = 0; y < size; ++y)
	{
		for (int x = 0; x < size; ++x)
		{
			const double dx = x - center;
			const double dy = y - center;
			const double d = std::sqrt(dx * dx + dy * dy) / center; // 0 at center, 1 at the edge
			double a = 1.0;
			if (d >= 1.0)
			{
				a = 0.0;
			}
			else if (d > plateau_radius)
			{
				const double edge = (d - plateau_radius) / (1.0 - plateau_radius); // 0 -> 1 across the rim
				a = 1.0 - edge * edge * (3.0 - 2.0 * edge); // smoothstep down to zero
			}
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
