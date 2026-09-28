#include "bolt_geometry.h"

#include "ui_effects.h" // make_beam (the strip's soft falloff)

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace hb::client
{
	namespace
	{

		constexpr int bolt_strip_size = 16;        // the strip's own size; it is stretched far past this
		constexpr double glow_pass_alpha = 0.45;   // the wide outer pass against the core's full strength
		constexpr double min_visible_pass = 0.004; // a pass dimmer than this adds under one 8-bit step: skip it
		constexpr double half = 0.5;

		// Blend two colours; t = 0 is `from`, 1 is `to`. Alpha rides `from` - the caller carries alpha separately
		// (the per-segment fade) and only ever wants the hue mixed.
		[[nodiscard]] color mix_color(const color& from, const color& to, double t)
		{
			const auto channel = [t](std::uint8_t a, std::uint8_t b)
			{
				return static_cast<std::uint8_t>(std::clamp(a + (b - a) * t, 0.0, 255.0));
			};
			return color{channel(from.r, to.r), channel(from.g, to.g), channel(from.b, to.b), from.a};
		}

		// The unit perpendicular of the (ax, ay)->(bx, by) segment (screen +y is down), plus the segment's own
		// length so a caller that needs both does not take the square root twice. Zero normal for a zero-length
		// segment; the caller decides whether that is a skip or a harmless zero.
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
		out.clear();
		out.push_back(a);
		out.push_back(b);
		std::uniform_real_distribution<double> sway(-1.0, 1.0);
		double amount = wander;
		for (int level = 0; level < std::clamp(splits, 1, bolt_max_splits); ++level)
		{
			// SPREAD, then fill. Every existing point moves to twice its index - walked from the back, so no
			// point is overwritten before it has been moved - which leaves the odd slots for the midpoints.
			const std::size_t count = out.size();
			out.resize(count * 2 - 1);
			for (std::size_t i = count; i-- > 1;)
			{
				out[i * 2] = out[i];
			}
			// Midpoints in ASCENDING order, one sway draw each - the order the two-buffer walk drew them in.
			for (std::size_t i = 0; i + 1 < count; ++i)
			{
				const world_point p0 = out[i * 2];
				const world_point p1 = out[i * 2 + 2];
				// push the midpoint along the PERPENDICULAR, so the channel wanders without doubling back
				double nx = 0.0;
				double ny = 0.0;
				segment_normal(p0.x, p0.y, p1.x, p1.y, nx, ny);
				const double push = sway(rng) * amount;
				out[i * 2 + 1] = world_point{(p0.x + p1.x) * half + nx * push, (p0.y + p1.y) * half + ny * push};
			}
			// each finer level wanders less far. At exactly 0.5 the fine detail vanishes and the channel
			// reads as a smooth ribbon; holding more (roughness > 0.5) keeps the small kinks a real bolt has.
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
		if (path.size() < 2)
		{
			return;
		}
		// The finished channel used to be handed to the LIGHT pass here, so its glow ribbon could never
		// disagree with what was drawn. That whole tier is gone (.claude/design/plans/partial/lighting-rework.md 1a);
		// if it returns, this is still the one place every polyline passes through.
		const rect source{0, 0, bolt_strip_size, bolt_strip_size};
		const std::size_t segments = path.size() - 1;
		// the return stroke lights the channel from its END backwards
		const std::size_t lit_from =
			static_cast<std::size_t>((1.0 - std::clamp(lit_fraction, 0.0, 1.0)) * segments);
		for (int pass = 0; pass < 2; ++pass)
		{
			const bool core = pass == 1;
			const double base_width = core ? style.core_width : style.glow_width;
			const color& cold = core ? style.core : style.glow;
			for (std::size_t i = 0; i < segments; ++i)
			{
				// segments the surge has reached burn hotter, whiter and wider; the rest stay the cold,
				// dim leader
				const bool lit = i >= lit_from;
				const double heat = lit ? std::clamp(style.hot_mix, 0.0, 1.0) : 0.0;
				const double seg_alpha = lit ? alpha : alpha * style.leader_alpha;
				const double a = seg_alpha * (core ? 1.0 : glow_pass_alpha);
				if (a <= min_visible_pass)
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
				const double nx = unit_x * width * half; // half-width, perpendicular
				const double ny = unit_y * width * half;
				const float xs[4] = {static_cast<float>(x0 - nx), static_cast<float>(x1 - nx),
				                     static_cast<float>(x1 + nx), static_cast<float>(x0 + nx)};
				const float ys[4] = {static_cast<float>(y0 - ny), static_cast<float>(y1 - ny),
				                     static_cast<float>(y1 + ny), static_cast<float>(y0 + ny)};
				const color tint{hue.r, hue.g, hue.b, static_cast<std::uint8_t>(std::clamp(a, 0.0, 1.0) * 255.0)};
				target.draw_quad_additive(strip, source, xs, ys, tint);
			}
		}
	}

} // namespace hb::client
