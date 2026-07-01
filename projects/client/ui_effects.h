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

}
