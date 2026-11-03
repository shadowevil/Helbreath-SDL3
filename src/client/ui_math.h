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

	// HB-0840: `base` shifted toward white by `factor` (0 = unchanged, 1 = white, clamped) in HSV: hue kept,
	// saturation x (1 - factor), value raised by factor of its headroom. Alpha is kept. A tinted item's name
	// (item_text::name_ink, by ui_colors::item_name_pale_factor).
	[[nodiscard]] inline color pale_toward_white(const color& base, float factor)
	{
		constexpr float channel_full = 255.0f;
		const float share = std::clamp(factor, 0.0f, 1.0f);
		const float r = static_cast<float>(base.r) / channel_full;
		const float g = static_cast<float>(base.g) / channel_full;
		const float b = static_cast<float>(base.b) / channel_full;
		const float high = std::max({r, g, b});
		const float low = std::min({r, g, b});
		const float saturation = high > 0.0f ? (high - low) / high : 0.0f;
		const float paled_saturation = saturation * (1.0f - share);
		const float paled_value = high + (1.0f - high) * share;
		// each channel's place between the lowest and highest channel is the hue; it is rebuilt at the new s and v
		const auto channel = [high, low, paled_value, paled_saturation](float value)
		{
			const float place = high > low ? (value - low) / (high - low) : 1.0f;
			const float shifted = paled_value * (1.0f - paled_saturation * (1.0f - place));
			return static_cast<std::uint8_t>(std::lround(shifted * channel_full));
		};
		return color{channel(r), channel(g), channel(b), base.a};
	}

	// A `width` x `height` picture fitted inside `box`, aspect kept and centred on the box's centre. It shrinks to fit;
	// it grows only by whole factors up to `max_enlarge` (1 = never), so pixel art stays crisp. Empty art fits empty.
	[[nodiscard]] inline rect fit_inside(int width, int height, const rect& box, int max_enlarge = 1)
	{
		if (width <= 0 || height <= 0 || box.width <= 0 || box.height <= 0)
		{
			return rect{box.x + box.width / 2, box.y + box.height / 2, 0, 0};
		}
		const double fit = std::min(static_cast<double>(box.width) / static_cast<double>(width),
		                            static_cast<double>(box.height) / static_cast<double>(height));
		const double whole = std::floor(fit);
		const double scale = fit < 1.0 ? fit : std::clamp(whole, 1.0, static_cast<double>(std::max(1, max_enlarge)));
		const int drawn_w = std::max(1, round_px(static_cast<double>(width) * scale));
		const int drawn_h = std::max(1, round_px(static_cast<double>(height) * scale));
		const int centre_x = box.x + box.width / 2;
		const int centre_y = box.y + box.height / 2;
		return rect{centre_x - drawn_w / 2, centre_y - drawn_h / 2, drawn_w, drawn_h};
	}

} // namespace hb::client
