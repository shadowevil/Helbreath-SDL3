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

	// A flame flicker in [0, 1]: layered sines at incommensurate rates read as organic, never periodic.
	// Shared by every front-end screen that lights its backdrop with the same torch feel.
	[[nodiscard]] inline double flicker(double t, double phase)
	{
		const double v = 0.62 + 0.22 * std::sin(t * 10.0 + phase) + 0.12 * std::sin(t * 17.3 + phase * 2.3)
		                 + 0.08 * std::sin(t * 27.9 + phase * 0.6);
		return std::clamp(v, 0.0, 1.0);
	}

	// A flame painted into a cover-fit backdrop, located in source-image pixels so its glow follows the art
	// as the visible crop changes with resolution. Phase is per-flame so two lanterns never flicker in lockstep.
	struct backdrop_flame
	{
		int image_x = 0; // glow center, in source-image pixels
		int image_y = 0;
		double phase = 0.0;
	};

	// How bright and large that glow reads. Defaults are the main menu's torches; other backdrops scale from there.
	struct backdrop_flame_style
	{
		color tint{255, 240, 180, 255}; // white-yellow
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
			                 static_cast<std::uint8_t>(intensity * 255.0 + 0.5)};
			target.draw_tinted_scaled_additive(*glow, rect{0, 0, glow_size, glow_size},
			                                   static_cast<float>(center_x - radius),
			                                   static_cast<float>(center_y - radius), static_cast<float>(2.0 * radius),
			                                   static_cast<float>(2.0 * radius), tint);
		}
	}

	// The S-curve: t*t*(3-2t) over a clamped input. Zero slope at both ends, so whatever it eases has no
	// visible shoulder where it starts or stops.
	[[nodiscard]] inline double smoothstep01(double t)
	{
		const double clamped = std::clamp(t, 0.0, 1.0);
		return clamped * clamped * (3.0 - 2.0 * clamped);
	}

	// The one radial falloff, shared because it is baked into a texture here AND evaluated on the CPU by the
	// light field (.claude/design/plans/partial/lighting-rework-design.md). `d` is 0 at the centre, 1 at the
	// rim; `plateau` is the fraction held at full strength before falloff starts (0 = a smudge with no edge,
	// ~0.65 = a visible rim); `power` shapes the taper (~3.0 long/faint for a field, ~1.6 firm for a beam).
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

	// The shared body of a beam/glow strip: white pixels whose alpha depends only on the distance from the
	// horizontal centre line, via `falloff`. Built SMOOTH (linear) since it is stretched far past its own size.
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

	// A light shaft: soft across its width and fading along its length (.claude/design/plans/partial/
	// lighting-rework-design.md sect. 5), mapped with length along X and width along Y like the channel strip.
	[[nodiscard]] inline std::unique_ptr<texture> make_shaft(renderer& target, int size)
	{
		std::vector<std::uint8_t> pixels(static_cast<std::size_t>(size) * static_cast<std::size_t>(size) * 4, 0);
		const double center = (size - 1) / 2.0;
		// Both ends fade: a shaft already at full strength where it enters the picture reads as a beam with a
		// top edge, so it has to ramp in rather than start solid (see decisions/shadows/sky-and-weather.md).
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

	// The cloud puff's radial profile. Shared because TWO systems need the same curve: this baker paints it,
	// and the weather's coverage sampler evaluates it analytically to find a shaft's hole in the clouds.
	// (see decisions/shadows/sky-and-weather.md for the drift incident that made sharing it mandatory)
	inline constexpr double cloud_puff_core = 0.18;      // fraction of the radius held at full strength
	inline constexpr double cloud_puff_tail_power = 1.6; // gentle: a cloud has no edge, it just runs out

	// A cloud puff: soft nearly all the way through, with only a small core at full strength, so overlapping
	// puffs vary in density rather than each reading as its own disc (see decisions/shadows/sky-and-weather.md).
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

	// A projection cone: make_glow's radial falloff multiplied by an angular mask, so light throws in one
	// direction. Baked facing +X; the caller rotates the quad to aim it. `plateau`/`falloff_power` belong to
	// the caller's tier and are never defaulted (see decisions/shadows/casting.md for why).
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

	// A channel strip: alpha falls off across the width and is constant along the length, so a quad stretched
	// along a path lights brightest on the line - a channel has an axis, unlike the glow's disc.
	// (make_beam_glow; see .claude/design/plans/partial/lighting-rework.md 1a.)
	[[nodiscard]] inline std::unique_ptr<texture> make_beam_glow(renderer& target, int size)
	{
		std::vector<std::uint8_t> pixels(static_cast<std::size_t>(size) * static_cast<std::size_t>(size) * 4, 0);
		const double center = (size - 1) / 2.0;
		// Concentrated on the axis: a narrow core with a steep tail, so light off a channel reads as intense
		// right at it rather than a painted stripe. A low tail rather than a hard edge, since lit air has no boundary.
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

	// A thin elliptical ring sprite (alpha peaking near the rim) - the rain ripple: drawn squashed and
	// expanding, it reads as a ground ring spreading from a drop's impact.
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

	// The same radial glow with the falloff baked into RGB instead of alpha - the PREMULTIPLIED form the
	// light-merge blends need. Draw with draw_tinted_scaled_screen or draw_tinted_scaled_max only; never with
	// the alpha-blended or additive draws, which expect make_glow instead.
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
				// same curve make_glow bakes into alpha - one falloff, two encodings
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

} // namespace hb::client
