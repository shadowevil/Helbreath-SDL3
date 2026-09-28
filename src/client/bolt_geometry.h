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
	// PROCEDURAL LIGHTNING - the one implementation of a bolt's SHAPE and of how that shape is LIT.
	//
	// Two consumers, which is the whole reason this is its own file rather than private to either:
	//
	//   spell_player        the Lightning spells' strike - one long channel between two anchors, with forks
	//                       that fall toward its far end, run through a four-phase leader/surge/hold/fade clock.
	//   static_electricity  the electrocuted status - many SHORT arcs branching outward over a body, each on
	//                       its own crackle clock (.claude/design/plans/spells.md 4.47: "using the existing lightning
	//                       system scaled down to entity size").
	//
	// They differ in what they BUILD and share everything underneath it: the midpoint-displacement walk that
	// gives a channel its kinks, and the stacked additive quads - a wide dim glow under a thin bright core -
	// that make a polyline read as light rather than as a line. Both lived as members of spell_player until
	// the status needed them, and the alternative to moving them here was a second copy.
	//
	// SCALING IS GEOMETRY, NOT ART. A consumer that wants a smaller bolt passes nearer endpoints, less wander
	// and thinner widths; nothing here scales a sprite, so the rule against render-time scaling of art does
	// not reach it.
	//=============================================================================

	// The deepest subdivision a path may take: 2^7 = 128 segments, well past what reads at any size a bolt is
	// drawn at. Each consumer clamps its authored `splits` to this in its own loader.
	inline constexpr int bolt_max_splits = 7;

	// HOW A POLYLINE IS LIT - everything draw_bolt_path needs to turn points into light, and nothing about
	// the path's shape or its timing. The defaults are the Lightning spells' own (spells.json leaves most of
	// these unauthored), which is why they live here and nowhere else.
	struct bolt_style
	{
		double core_width = 2.0;  // px width of the bright core
		double glow_width = 11.0; // px width of the soft outer glow
		color core{235, 240, 255, 255};
		color glow{90, 90, 220, 255};
		// what a LIT segment burns toward (see draw_bolt_path's lit_fraction): the cold colours shift toward
		// this by `hot_mix` and the segment swells by `hot_width_gain`, so a surge reads as heat racing up the
		// channel rather than as a brightness step
		color hot{255, 255, 255, 255};
		double hot_mix = 1.0;
		double hot_width_gain = 1.5;
		// an UNLIT segment's brightness against the peak - the dim groping leader of a strike
		double leader_alpha = 0.5;
	};

	// Builds one path from `a` to `b` by midpoint displacement: split every span, push each new midpoint
	// along the span's perpendicular by up to `wander` px, and keep `roughness` of that wander for each finer
	// level. Replaces `out` with the points, `a` first and `b` last - 2^splits + 1 of them.
	//
	// IN PLACE, and the RNG is consumed in exactly the order the original two-buffer version consumed it, so
	// a seed builds the same shape it always built: a strike's locked channel does not move because its
	// geometry changed files. `out` keeps its capacity, so a caller that reuses one allocates nothing.
	void build_bolt_path(std::vector<world_point>& out, world_point a, world_point b, int splits, double wander,
	                     double roughness, std::mt19937& rng);

	// The soft-edged strip every bolt quad is textured with. It needs a renderer, so each owner builds its
	// own on first use rather than at construction; it is 16 px square and costs nothing worth sharing.
	[[nodiscard]] std::unique_ptr<texture> make_bolt_strip(renderer& target);

	// Draws one polyline (WORLD points, through `view`) as two passes of additive quads - the wide glow, then
	// the core over it. `alpha` is the whole path's brightness, 0..1. `lit_fraction` is how much of the path,
	// measured back from its END, burns at `alpha` with the hot mix applied; the rest draws at
	// `alpha * leader_alpha` in its cold colours. 1 lights all of it.
	//
	// ADDITIVE, and it has to be: a channel of light must out-run the ground it crosses. Alpha-blended it can
	// never exceed the backdrop and reads as dull grey at night.
	void draw_bolt_path(renderer& target, const texture& strip, const camera& view,
	                    std::span<const world_point> path, const bolt_style& style, double alpha,
	                    double lit_fraction);

} // namespace hb::client
