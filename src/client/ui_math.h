#pragma once

#include "renderer.h" // color

#include <algorithm>
#include <cmath>
#include <cstdint>

// The UI kit's small arithmetic (HB-0618): a length at a density factor, and a colour faded by a strength. Every
// surface that scales a kit length or fades an ink goes through these, so a rounding rule lives once.
namespace hb::client
{

	// a position, offset or measure in px, rounded to the nearest whole px (the kit's one rounding rule)
	[[nodiscard]] inline int round_px(double value)
	{
		return static_cast<int>(std::lround(value));
	}
	[[nodiscard]] inline int round_px(float value)
	{
		return static_cast<int>(std::lround(value));
	}

	// `offset` at `factor`, rounded; unlike a length it may reach 0 (a position or a signed offset)
	[[nodiscard]] inline int scaled_offset(int offset, float factor)
	{
		return round_px(static_cast<float>(offset) * factor); // a float multiply, as every scaled kit length
	}

	// `length` at `factor`, rounded; a positive length never collapses below 1 px
	[[nodiscard]] inline int scaled_length(int length, float factor)
	{
		const int scaled = round_px(static_cast<float>(length) * factor); // float multiply: the pixels it always gave
		return length > 0 ? std::max(1, scaled) : scaled;
	}

	// an alpha `base` scaled by a 0..1 `strength` (clamped), rounded
	[[nodiscard]] inline std::uint8_t scaled_alpha(std::uint8_t base, double strength)
	{
		return static_cast<std::uint8_t>(std::lround(std::clamp(strength, 0.0, 1.0) * static_cast<double>(base)));
	}

	// `base` with its own alpha scaled by a 0..1 `strength` (clamped)
	[[nodiscard]] inline color with_alpha(const color& base, double strength)
	{
		return color{base.r, base.g, base.b, scaled_alpha(base.a, strength)};
	}

	// `base` with its alpha replaced by `alpha`
	[[nodiscard]] inline color with_alpha_value(const color& base, std::uint8_t alpha)
	{
		return color{base.r, base.g, base.b, alpha};
	}

} // namespace hb::client
