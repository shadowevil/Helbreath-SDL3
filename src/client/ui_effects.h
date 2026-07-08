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
