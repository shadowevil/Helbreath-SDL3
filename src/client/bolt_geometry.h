#pragma once

#include "camera.h"   // world_point - a bolt is a list of them
#include "renderer.h" // color, renderer, texture

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <random>
#include <span>
#include <vector>

namespace hb::client
{

	//=============================================================================
	// PROCEDURAL LIGHTNING - a bolt's shape and lighting, shared by spell_player and static_electricity.
	// Smaller bolts are smaller GEOMETRY, never scaled art.
	//=============================================================================

	// The deepest subdivision a path may take: 2^7 = 128 segments. Each consumer clamps `splits` to this.
	inline constexpr int bolt_max_splits = 7;

	// The strip's own size; it is stretched far past this.
	inline constexpr int bolt_strip_size = 16;
	// The wide outer pass against the core's full strength.
	inline constexpr double bolt_glow_pass_alpha = 0.45;
	// A pass dimmer than this adds under one 8-bit step: skip it.
	inline constexpr double bolt_min_visible_pass = 0.004;
	// The 8-bit channel ceiling the colour mix and the pass alpha scale to.
	inline constexpr double bolt_channel_max = 255.0;

	// How a polyline is lit. The defaults are the Lightning spells' own (spells.json leaves most unauthored).
	struct bolt_style
	{
		double core_width = 2.0;  // px width of the bright core
		double glow_width = 11.0; // px width of the soft outer glow
		color core{235, 240, 255, 255};
		color glow{90, 90, 220, 255};
		// A lit segment shifts toward `hot` by `hot_mix` and swells by `hot_width_gain`, reading as heat.
		color hot{255, 255, 255, 255};
		double hot_mix = 1.0;
		double hot_width_gain = 1.5;
		// an unlit segment's brightness against the peak - the dim groping leader of a strike
		double leader_alpha = 0.5;
	};

	// The whole strip, the source rectangle of every bolt quad.
	inline constexpr rect bolt_strip_source{0, 0, bolt_strip_size, bolt_strip_size};

	// Blend two colours; t = 0 is `from`, 1 is `to`. Alpha rides `from` - the caller carries alpha separately.
	[[nodiscard]] inline color bolt_mix_color(const color& from, const color& to, double t)
	{
		const auto channel = [t](std::uint8_t a, std::uint8_t b)
		{
			return static_cast<std::uint8_t>(std::clamp(a + (b - a) * t, 0.0, bolt_channel_max));
		};
		return color{channel(from.r, to.r), channel(from.g, to.g), channel(from.b, to.b), from.a};
	}

	// The unit perpendicular of a segment (screen +y down) and its length; a zero normal when degenerate.
	inline double bolt_segment_normal(double ax, double ay, double bx, double by, double& normal_x, double& normal_y)
	{
		const double dx = bx - ax;
		const double dy = by - ay;
		const double len = std::sqrt(dx * dx + dy * dy);
		normal_x = len > 0.0 ? -dy / len : 0.0;
		normal_y = len > 0.0 ? dx / len : 0.0;
		return len;
	}

	// Midpoint displacement from `a` to `b` into `out` (2^splits + 1 points, `a` first). In place, drawing the
	// RNG in the original two-buffer order so a seed keeps its shape; `out` keeps its capacity. `rng` is any
	// 32-bit engine with mt19937's range (static_electricity replays a strike's cached words through one).
	template <typename random_engine>
	void build_bolt_path(std::vector<world_point>& out, world_point a, world_point b, int splits, double wander,
	                     double roughness, random_engine& rng)
	{
		constexpr double midpoint_fraction = 0.5;
		out.clear();
		out.push_back(a);
		out.push_back(b);
		std::uniform_real_distribution<double> sway(-1.0, 1.0);
		double amount = wander;
		for (int level = 0; level < std::clamp(splits, 1, bolt_max_splits); ++level)
		{
			// spread every point to twice its index (walked from the back), leaving the odd slots for midpoints
			const std::size_t count = out.size();
			out.resize(count * 2 - 1);
			for (std::size_t i = count; i-- > 1;)
			{
				out[i * 2] = out[i];
			}
			// midpoints in ascending order, one sway draw each - the order the two-buffer walk drew them in
			for (std::size_t i = 0; i + 1 < count; ++i)
			{
				const world_point p0 = out[i * 2];
				const world_point p1 = out[i * 2 + 2];
				// along the perpendicular, so the channel wanders without doubling back
				double nx = 0.0;
				double ny = 0.0;
				bolt_segment_normal(p0.x, p0.y, p1.x, p1.y, nx, ny);
				const double push = sway(rng) * amount;
				out[i * 2 + 1] = world_point{(p0.x + p1.x) * midpoint_fraction + nx * push,
				                             (p0.y + p1.y) * midpoint_fraction + ny * push};
			}
			// at exactly 0.5 the fine detail vanishes; roughness above it keeps the small kinks a real bolt has
			amount *= roughness;
		}
	}

	// The soft-edged strip every bolt quad is textured with; each owner builds its own on first use.
	[[nodiscard]] std::unique_ptr<texture> make_bolt_strip(renderer& target);

	// Every quad of a bolt in draw order - the glow pass, then the core - handed to `sink(xs, ys, tint)`. Through
	// `view`, so a channel out-runs its ground. `lit_fraction`, from the END back, burns hot at `alpha`; the rest
	// at alpha * leader_alpha. Each quad is textured with bolt_strip_source and blended ADDITIVELY.
	template <typename quad_sink>
	void for_each_bolt_quad(const camera& view, std::span<const world_point> path, const bolt_style& style,
	                        double alpha, double lit_fraction, quad_sink&& sink)
	{
		constexpr double half_width_fraction = 0.5;
		constexpr int glow_pass = 0;
		constexpr int core_pass = 1;
		if (path.size() < 2)
		{
			return;
		}
		const std::size_t segments = path.size() - 1;
		// the return stroke lights the channel from its END backwards
		const std::size_t lit_from =
			static_cast<std::size_t>((1.0 - std::clamp(lit_fraction, 0.0, 1.0)) * segments);
		for (int pass = glow_pass; pass <= core_pass; ++pass)
		{
			const bool core = pass == core_pass;
			const double base_width = core ? style.core_width : style.glow_width;
			const color& cold = core ? style.core : style.glow;
			for (std::size_t i = 0; i < segments; ++i)
			{
				// segments the surge has reached burn hotter, whiter and wider; the rest stay the dim leader
				const bool lit = i >= lit_from;
				const double heat = lit ? std::clamp(style.hot_mix, 0.0, 1.0) : 0.0;
				const double seg_alpha = lit ? alpha : alpha * style.leader_alpha;
				const double a = seg_alpha * (core ? 1.0 : bolt_glow_pass_alpha);
				if (a <= bolt_min_visible_pass)
				{
					continue;
				}
				const double width = base_width * (lit ? style.hot_width_gain : 1.0);
				const color hue = bolt_mix_color(cold, style.hot, heat);
				const double x0 = view.to_screen_x(path[i].x);
				const double y0 = view.to_screen_y(path[i].y);
				const double x1 = view.to_screen_x(path[i + 1].x);
				const double y1 = view.to_screen_y(path[i + 1].y);
				double unit_x = 0.0;
				double unit_y = 0.0;
				if (bolt_segment_normal(x0, y0, x1, y1, unit_x, unit_y) <= 0.0)
				{
					continue;
				}
				const double nx = unit_x * width * half_width_fraction; // half-width, perpendicular
				const double ny = unit_y * width * half_width_fraction;
				const quad_corners xs{static_cast<float>(x0 - nx), static_cast<float>(x1 - nx),
				                      static_cast<float>(x1 + nx), static_cast<float>(x0 + nx)};
				const quad_corners ys{static_cast<float>(y0 - ny), static_cast<float>(y1 - ny),
				                      static_cast<float>(y1 + ny), static_cast<float>(y0 + ny)};
				const color tint{hue.r, hue.g, hue.b,
				                 static_cast<std::uint8_t>(std::clamp(a, 0.0, 1.0) * bolt_channel_max)};
				sink(xs, ys, tint);
			}
		}
	}

	// A bolt's quads drawn one call each, in for_each_bolt_quad's order.
	void draw_bolt_path(renderer& target, const texture& strip, const camera& view,
	                    std::span<const world_point> path, const bolt_style& style, double alpha,
	                    double lit_fraction);

} // namespace hb::client
