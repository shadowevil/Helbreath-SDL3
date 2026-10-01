#pragma once

#include "camera.h"   // world_point - a bolt is a list of them
#include "renderer.h" // color, renderer, texture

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

	// Midpoint displacement from `a` to `b` into `out` (2^splits + 1 points, `a` first). In place, drawing the
	// RNG in the original two-buffer order so a seed keeps its shape; `out` keeps its capacity.
	void build_bolt_path(std::vector<world_point>& out, world_point a, world_point b, int splits, double wander,
	                     double roughness, std::mt19937& rng);

	// The soft-edged strip every bolt quad is textured with; each owner builds its own on first use.
	[[nodiscard]] std::unique_ptr<texture> make_bolt_strip(renderer& target);

	// Additive glow then core quads through `view`, so a channel out-runs its ground. `lit_fraction`, from the
	// END back, burns hot at `alpha`; the rest draws at alpha * leader_alpha.
	void draw_bolt_path(renderer& target, const texture& strip, const camera& view,
	                    std::span<const world_point> path, const bolt_style& style, double alpha,
	                    double lit_fraction);

} // namespace hb::client
