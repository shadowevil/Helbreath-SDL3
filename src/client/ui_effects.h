#pragma once

#include "angles.h"
#include "cover_fit.h" // cover_fit (backdrop-anchored flame glows map through it)
#include "renderer.h"  // renderer, texture
#include "ui_colors.h"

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

	// flicker(): a resting level plus three sines at incommensurate rates, so a flame never reads periodic.
	inline constexpr double flicker_rest_level = 0.62;
	inline constexpr double flicker_slow_amplitude = 0.22;
	inline constexpr double flicker_slow_rate = 10.0;
	inline constexpr double flicker_mid_amplitude = 0.12;
	inline constexpr double flicker_mid_rate = 17.3;
	inline constexpr double flicker_mid_phase_scale = 2.3;
	inline constexpr double flicker_fast_amplitude = 0.08;
	inline constexpr double flicker_fast_rate = 27.9;
	inline constexpr double flicker_fast_phase_scale = 0.6;

	inline constexpr double default_glow_falloff_power = 3.0; // long and faint: the field-light taper

	// Unit intensity -> 8-bit channel, rounded to nearest.
	inline constexpr double channel_scale = 255.0;
	inline constexpr double channel_rounding = 0.5;
	inline constexpr std::uint8_t full_channel = 255;

	// A flame flicker in [0, 1], shared by every front-end screen lighting its backdrop with torches.
	[[nodiscard]] inline double flicker(double t, double phase)
	{
		const double v = flicker_rest_level + flicker_slow_amplitude * std::sin(t * flicker_slow_rate + phase)
		                 + flicker_mid_amplitude * std::sin(t * flicker_mid_rate + phase * flicker_mid_phase_scale)
		                 + flicker_fast_amplitude * std::sin(t * flicker_fast_rate + phase * flicker_fast_phase_scale);
		return std::clamp(v, 0.0, 1.0);
	}

	[[nodiscard]] inline std::uint8_t unit_to_channel(double unit)
	{
		return static_cast<std::uint8_t>(unit * channel_scale + channel_rounding);
	}

	// Texel-bake helpers: a zeroed square RGBA8 buffer, a texel's byte offset, and the two texel encodings.
	[[nodiscard]] inline std::vector<std::uint8_t> square_rgba_pixels(int size)
	{
		return std::vector<std::uint8_t>(
			static_cast<std::size_t>(size) * static_cast<std::size_t>(size) * rgba_bytes_per_pixel, 0);
	}

	[[nodiscard]] inline std::size_t rgba_texel_offset(int x, int y, int size)
	{
		return (static_cast<std::size_t>(y) * static_cast<std::size_t>(size) + static_cast<std::size_t>(x))
		       * rgba_bytes_per_pixel;
	}

	// White light carrying its strength as alpha.
	inline void write_white_texel(std::vector<std::uint8_t>& pixels, std::size_t offset, std::uint8_t alpha)
	{
		pixels[offset + 0] = full_channel;
		pixels[offset + 1] = full_channel;
		pixels[offset + 2] = full_channel;
		pixels[offset + 3] = alpha;
	}

	// Strength in RGB at full alpha: the premultiplied form.
	inline void write_grey_texel(std::vector<std::uint8_t>& pixels, std::size_t offset, std::uint8_t level)
	{
		pixels[offset + 0] = level;
		pixels[offset + 1] = level;
		pixels[offset + 2] = level;
		pixels[offset + 3] = full_channel;
	}

	[[nodiscard]] inline double texture_center(int size)
	{
		return (size - 1) / 2.0;
	}

	// A texel's distance from `center`: 0 at the centre, 1 at the inscribed edge.
	[[nodiscard]] inline double radial_distance(int x, int y, double center)
	{
		const double dx = x - center;
		const double dy = y - center;
		return std::sqrt(dx * dx + dy * dy) / center;
	}

	// A flame in a cover-fit backdrop, in source-image pixels so its glow follows the crop. Per-flame phase
	// keeps two lanterns out of lockstep.
	struct backdrop_flame
	{
		int image_x = 0; // glow center, in source-image pixels
		int image_y = 0;
		double phase = 0.0;
	};

	// How bright and large that glow reads; the defaults are the main menu's torches.
	struct backdrop_flame_style
	{
		color tint = ui_colors::backdrop_flame_tint;
		double min_intensity = 0.5;
		double max_intensity = 1.0;
		double image_radius = 200.0; // glow radius in SOURCE-IMAGE pixels; the cover fit scales it to output
		double radius_jitter = 0.12; // +/- fraction of the radius, driven by the flicker
	};

	// Draws one additive radial glow per flame, in output space, sized and placed through the cover fit.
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
			                 unit_to_channel(intensity)};
			target.draw_tinted_scaled_additive(*glow, rect{0, 0, glow_size, glow_size},
			                                   static_cast<float>(center_x - radius),
			                                   static_cast<float>(center_y - radius), static_cast<float>(2.0 * radius),
			                                   static_cast<float>(2.0 * radius), tint);
		}
	}

	// Fast start, gentle settle: 1 - (1 - t)^3 over [0, 1] (the damage numbers' climb, the tap marker's growth).
	[[nodiscard]] inline double ease_out_cubic(double t)
	{
		const double u = 1.0 - t;
		return 1.0 - u * u * u;
	}

	// The S-curve: t*t*(3-2t) over a clamped input. Zero slope at both ends, so whatever it eases has no
	// visible shoulder where it starts or stops.
	[[nodiscard]] inline double smoothstep01(double t)
	{
		const double clamped = std::clamp(t, 0.0, 1.0);
		return clamped * clamped * (3.0 - 2.0 * clamped);
	}

	// The one radial falloff, baked here AND evaluated by the light field. `plateau` is the share held at
	// full strength (0 smudge, ~0.65 rim); `power` the taper (~3.0 long and faint, ~1.6 firm).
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

	// Builds the radial glow sprite once: opaque white RGB carrying glow_falloff as ALPHA. The draw tint
	// colors it and the additive blend turns it into light.
	[[nodiscard]] inline std::unique_ptr<texture> make_glow(renderer& target, int size, double plateau = 0.0,
	                                                        double falloff_power = default_glow_falloff_power)
	{
		std::vector<std::uint8_t> pixels = square_rgba_pixels(size);
		const double center = texture_center(size);
		for (int y = 0; y < size; ++y)
		{
			for (int x = 0; x < size; ++x)
			{
				const double d = radial_distance(x, y, center);
				const double a = glow_falloff(d, plateau, falloff_power);
				const std::size_t i = rgba_texel_offset(x, y, size);
				write_white_texel(pixels, i, unit_to_channel(a));
			}
		}
		return target.create_texture(pixels.data(), size, size);
	}

	// A strip whose alpha is `falloff` of the distance from the horizontal centre line. SMOOTH-sampled,
	// since it is stretched far past its own size.
	template <typename falloff_fn>
	[[nodiscard]] inline std::unique_ptr<texture> make_strip(renderer& target, int size, falloff_fn falloff)
	{
		std::vector<std::uint8_t> pixels = square_rgba_pixels(size);
		const double center = texture_center(size);
		for (int y = 0; y < size; ++y)
		{
			const double d = std::min(1.0, std::abs(y - center) / center);
			const auto alpha = unit_to_channel(falloff(d));
			for (int x = 0; x < size; ++x)
			{
				const std::size_t i = rgba_texel_offset(x, y, size);
				write_white_texel(pixels, i, alpha);
			}
		}
		return target.create_texture(pixels.data(), size, size, true);
	}

	[[nodiscard]] inline std::unique_ptr<texture> make_beam(renderer& target, int size)
	{
		// squared falloff keeps a bright core with soft shoulders
		return make_strip(target, size, [](double d) { return (1.0 - d) * (1.0 - d); });
	}

	// A light shaft, soft across its width (Y) and fading along its length (X) (lighting-rework-design.md 5).
	[[nodiscard]] inline std::unique_ptr<texture> make_shaft(renderer& target, int size)
	{
		std::vector<std::uint8_t> pixels = square_rgba_pixels(size);
		const double center = texture_center(size);
		// both ends fade: a shaft entering at full strength reads as a beam with a top edge
		constexpr double head_fade = 0.42; // fraction of the length spent ramping in from nothing
		constexpr double shaft_side_power = 1.8; // across-width taper exponent; gentler than the pool's cubic taper
		std::vector<double> reach(static_cast<std::size_t>(size));
		double brightest = 0.0;
		for (int x = 0; x < size; ++x)
		{
			const double along = static_cast<double>(x) / (size - 1);
			// smoothstep in, so the top has no shoulder (smoothstep01 also covers the never-negative clamp)
			const double eased = smoothstep01(along / head_fade);
			// tail: squared, so most of the fade happens late and the shaft keeps its body
			const double fade = (1.0 - along) * (1.0 - along);
			reach[static_cast<std::size_t>(x)] = eased * fade;
			brightest = std::max(brightest, reach[static_cast<std::size_t>(x)]);
		}
		// normalised so softening the head changes the SHAPE and not the brightness
		const double normalise = brightest > 0.0 ? 1.0 / brightest : 0.0;
		for (int y = 0; y < size; ++y)
		{
			// across: shares glow_falloff's no-plateau branch, so every soft edge in this file is one shape
			const double across = std::abs(y - center) / center;
			const double side = glow_falloff(across, 0.0, shaft_side_power);
			for (int x = 0; x < size; ++x)
			{
				const double reach_here = reach[static_cast<std::size_t>(x)] * normalise;
				const std::size_t i = rgba_texel_offset(x, y, size);
				write_white_texel(pixels, i, unit_to_channel(side * reach_here));
			}
		}
		return target.create_texture(pixels.data(), size, size, true);
	}

	// The cloud puff's radial profile, shared with the weather's coverage sampler so the two never drift
	// (decisions/shadows/sky-and-weather.md).
	inline constexpr double cloud_puff_core = 0.18;      // fraction of the radius held at full strength
	inline constexpr double cloud_puff_tail_power = 1.6; // gentle: a cloud has no edge, it just runs out

	// A cloud puff: soft nearly throughout, so overlapping puffs vary in density rather than read as discs.
	[[nodiscard]] inline std::unique_ptr<texture> make_cloud_puff(renderer& target, int size)
	{
		std::vector<std::uint8_t> pixels = square_rgba_pixels(size);
		const double center = texture_center(size);
		for (int y = 0; y < size; ++y)
		{
			for (int x = 0; x < size; ++x)
			{
				const double d = radial_distance(x, y, center);
				const double a = glow_falloff(d, cloud_puff_core, cloud_puff_tail_power);
				const std::size_t i = rgba_texel_offset(x, y, size);
				write_white_texel(pixels, i, unit_to_channel(a));
			}
		}
		return target.create_texture(pixels.data(), size, size, true);
	}

	// make_glow's falloff times an angular mask, baked facing +X for the caller to rotate. plateau and
	// falloff_power belong to the caller's tier, never defaulted (decisions/shadows/casting.md).
	[[nodiscard]] inline std::unique_ptr<texture> make_cone_glow(renderer& target, int size, double cone_degrees,
	                                                             double softness, double plateau,
	                                                             double falloff_power)
	{
		std::vector<std::uint8_t> pixels = square_rgba_pixels(size);
		const double center = texture_center(size);
		constexpr double min_cone_degrees = 1.0;
		constexpr double min_rim_radians = 1e-6; // a zero-width rim never divides by zero
		const double half_angle =
			std::clamp(cone_degrees, min_cone_degrees, full_circle_degrees) * 0.5 * radians_per_degree;
		// the angle held at FULL strength before the rim starts; the rest of the half-angle is the fade
		const double solid_angle = half_angle * (1.0 - std::clamp(softness, 0.0, 1.0));
		for (int y = 0; y < size; ++y)
		{
			for (int x = 0; x < size; ++x)
			{
				const double d = radial_distance(x, y, center);
				double a = glow_falloff(d, plateau, falloff_power);
				if (a > 0.0 && half_angle < std::numbers::pi)
				{
					// how far off the +X axis this pixel sits, folded so both sides of the cone match
					const double off_axis = std::abs(std::atan2(y - center, x - center));
					if (off_axis >= half_angle)
					{
						a = 0.0;
					}
					else if (off_axis > solid_angle)
					{
						const double rim = (off_axis - solid_angle) / std::max(min_rim_radians, half_angle - solid_angle);
						a *= 1.0 - smoothstep01(rim); // smoothstep out to the cone's edge
					}
				}
				const std::size_t i = rgba_texel_offset(x, y, size);
				write_white_texel(pixels, i, unit_to_channel(a));
			}
		}
		return target.create_texture(pixels.data(), size, size, true);
	}

	// A channel strip: alpha falls off across the width only, so a quad stretched along a path lights
	// brightest on its line (lighting-rework.md 1a).
	[[nodiscard]] inline std::unique_ptr<texture> make_beam_glow(renderer& target, int size)
	{
		std::vector<std::uint8_t> pixels = square_rgba_pixels(size);
		const double center = texture_center(size);
		// a narrow core with a steep, low tail: intense at the axis, and lit air has no hard edge
		constexpr double core_half = 0.05; // fraction of the half-width held at full strength
		constexpr double tail_power = 3.0; // higher = the skirt falls away faster
		for (int y = 0; y < size; ++y)
		{
			const double across = std::abs(y - center) / center; // 0 on the axis, 1 at the edge
			const auto alpha =
				unit_to_channel(glow_falloff(across, core_half, tail_power));
			for (int x = 0; x < size; ++x)
			{
				const std::size_t i = rgba_texel_offset(x, y, size);
				write_white_texel(pixels, i, alpha);
			}
		}
		return target.create_texture(pixels.data(), size, size, true);
	}

	// A thin elliptical ring sprite (alpha peaking near the rim) - the rain ripple: drawn squashed and
	// expanding, it reads as a ground ring spreading from a drop's impact.
	[[nodiscard]] inline std::unique_ptr<texture> make_ring(renderer& target, int size)
	{
		std::vector<std::uint8_t> pixels = square_rgba_pixels(size);
		const double center = texture_center(size);
		constexpr double ring_center_radius = 0.82; // the band's peak, as a fraction of the sprite radius
		constexpr double ring_half_width = 0.14;    // half-thickness of the band (soft on both sides)
		for (int y = 0; y < size; ++y)
		{
			for (int x = 0; x < size; ++x)
			{
				const double d = radial_distance(x, y, center);
				const double band = 1.0 - std::min(1.0, std::abs(d - ring_center_radius) / ring_half_width);
				const double a = band * band; // soft falloff to both sides of the band
				const std::size_t i = rgba_texel_offset(x, y, size);
				write_white_texel(pixels, i, unit_to_channel(a));
			}
		}
		return target.create_texture(pixels.data(), size, size);
	}

	// make_glow with the falloff in RGB: the PREMULTIPLIED form. Draw only with draw_tinted_scaled_screen or
	// draw_tinted_scaled_max; the alpha-blended and additive draws expect make_glow.
	[[nodiscard]] inline std::unique_ptr<texture> make_glow_premultiplied(renderer& target, int size,
	                                                                      double plateau = 0.0,
	                                                                      double falloff_power = default_glow_falloff_power)
	{
		std::vector<std::uint8_t> pixels = square_rgba_pixels(size);
		const double center = texture_center(size);
		for (int y = 0; y < size; ++y)
		{
			for (int x = 0; x < size; ++x)
			{
				const double d = radial_distance(x, y, center);
				// same curve make_glow bakes into alpha - one falloff, two encodings
				const double a = glow_falloff(d, plateau, falloff_power);
				const auto level = unit_to_channel(a);
				const std::size_t i = rgba_texel_offset(x, y, size);
				write_grey_texel(pixels, i, level);
			}
		}
		return target.create_texture(pixels.data(), size, size);
	}

} // namespace hb::client
