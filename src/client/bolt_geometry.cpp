#include "bolt_geometry.h"

#include "ui_effects.h" // make_beam (the strip's soft falloff)

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace hb::client
{
	// This file implements free functions only; its two helpers have no class to belong to.
	namespace
	{

		// Blend two colours; t = 0 is `from`, 1 is `to`. Alpha rides `from` - the caller carries alpha separately.
		[[nodiscard]] color mix_color(const color& from, const color& to, double t)
		{
			const auto channel = [t](std::uint8_t a, std::uint8_t b)
			{
				return static_cast<std::uint8_t>(std::clamp(a + (b - a) * t, 0.0, bolt_channel_max));
			};
			return color{channel(from.r, to.r), channel(from.g, to.g), channel(from.b, to.b), from.a};
		}

		// The unit perpendicular of a segment (screen +y down) and its length; a zero normal when degenerate.
		double segment_normal(double ax, double ay, double bx, double by, double& normal_x, double& normal_y)
		{
			const double dx = bx - ax;
			const double dy = by - ay;
			const double len = std::sqrt(dx * dx + dy * dy);
			normal_x = len > 0.0 ? -dy / len : 0.0;
			normal_y = len > 0.0 ? dx / len : 0.0;
			return len;
		}

	} // namespace

	void build_bolt_path(std::vector<world_point>& out, world_point a, world_point b, int splits, double wander,
	                     double roughness, std::mt19937& rng)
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
				segment_normal(p0.x, p0.y, p1.x, p1.y, nx, ny);
				const double push = sway(rng) * amount;
				out[i * 2 + 1] = world_point{(p0.x + p1.x) * midpoint_fraction + nx * push,
				                             (p0.y + p1.y) * midpoint_fraction + ny * push};
			}
			// at exactly 0.5 the fine detail vanishes; roughness above it keeps the small kinks a real bolt has
			amount *= roughness;
		}
	}

	std::unique_ptr<texture> make_bolt_strip(renderer& target)
	{
		return make_beam(target, bolt_strip_size);
	}

	void draw_bolt_path(renderer& target, const texture& strip, const camera& view,
	                    std::span<const world_point> path, const bolt_style& style, double alpha,
	                    double lit_fraction)
	{
		constexpr double half_width_fraction = 0.5;
		constexpr int glow_pass = 0;
		constexpr int core_pass = 1;
		if (path.size() < 2)
		{
			return;
		}
		// every polyline passes through here, so a returning light tier would hook in at this point
		const rect source{0, 0, bolt_strip_size, bolt_strip_size};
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
				const color hue = mix_color(cold, style.hot, heat);
				const double x0 = view.to_screen_x(path[i].x);
				const double y0 = view.to_screen_y(path[i].y);
				const double x1 = view.to_screen_x(path[i + 1].x);
				const double y1 = view.to_screen_y(path[i + 1].y);
				double unit_x = 0.0;
				double unit_y = 0.0;
				if (segment_normal(x0, y0, x1, y1, unit_x, unit_y) <= 0.0)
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
				target.draw_quad_additive(strip, source, xs, ys, tint);
			}
		}
	}

} // namespace hb::client
