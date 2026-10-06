#include "bolt_geometry.h"

#include "ui_effects.h" // make_beam (the strip's soft falloff)

namespace hb::client
{

	std::unique_ptr<texture> make_bolt_strip(renderer& target)
	{
		return make_beam(target, bolt_strip_size);
	}

	void draw_bolt_path(renderer& target, const texture& strip, const camera& view,
	                    std::span<const world_point> path, const bolt_style& style, double alpha,
	                    double lit_fraction)
	{
		// every polyline passes through here, so a returning light tier would hook in at this point
		for_each_bolt_quad(view, path, style, alpha, lit_fraction,
		                   [&target, &strip](const quad_corners& xs, const quad_corners& ys, const color& tint)
		                   { target.draw_quad_additive(strip, bolt_strip_source, xs, ys, tint); });
	}

} // namespace hb::client
