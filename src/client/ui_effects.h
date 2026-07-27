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

// Builds the radial glow sprite once: opaque white RGB with a cubic alpha falloff from the centre (1.0) to the
// edge (0.0), size x size RGBA. The draw tint colors it and the additive blend turns it into a soft light.
[[nodiscard]] inline std::unique_ptr<texture> make_glow(renderer& target, int size)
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
			double a = d < 1.0 ? 1.0 - d : 0.0;
			a = a * a * a; // cubic falloff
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

// A BEAM GLOW strip: shaped like make_beam - alpha varying only with the distance from the horizontal
// centre line - but with a bell falloff (flat through the middle, shoulders reaching zero with zero
// slope) in place of the beam's peak. Stretched along a bolt this is the LIT AIR around the channel
// rather than the channel itself, so a run of quads down a jagged path reads as one continuous glow
// instead of a row of slabs: the beam's linear-ish edge leaves a faint hard line down each side once
// it is widened this far. SMOOTH, for the same reason make_beam is.
[[nodiscard]] inline std::unique_ptr<texture> make_beam_glow(renderer& target, int size)
{
	// A LOW-TAILED falloff, not a bell - because what matters here is the shape AFTER saturation.
	//
	// The ribbon is drawn additively and overdriven: an authored path_light above 1 spends itself as
	// repeated full-alpha passes, so the middle clips to white and the visible edge is wherever the
	// accumulated value stops clipping. A bell is still falling steeply at that point, which reads as a
	// hard rim. What softens the rim is a long, low tail - so the profile spends its width on the
	// roll-off rather than on the core.
	//
	// (1 - d)^2 measured against the alternatives at two passes: the solid core reaches 0.29 of the
	// half-width and the gradient runs from there to 0.90 - a ramp half again wider than the (1 - d^2)^2
	// bell it replaces, whose gradient spanned only 0.54 to 0.95. Widening the core INSTEAD (a flat
	// plateau) makes it worse, not better: it pushes the clip boundary out and compresses the ramp.
	// Slope is zero at d = 1, so the strip still meets its own edge without a cut.
	return make_strip(target, size, [](double d) { return (1.0 - d) * (1.0 - d); });
}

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
// the PREMULTIPLIED form the lighten/max blend needs (max ignores alpha factors, so an alpha-falloff
// glow would slam its whole quad to the tint). Draw with draw_tinted_scaled_max only.
[[nodiscard]] inline std::unique_ptr<texture> make_glow_premultiplied(renderer& target, int size)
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
			double a = d < 1.0 ? 1.0 - d : 0.0;
			a = a * a * a; // cubic falloff, matching make_glow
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
