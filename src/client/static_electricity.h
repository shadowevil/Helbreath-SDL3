#pragma once

#include "bolt_geometry.h" // bolt_style, build_bolt_path, draw_bolt_path - the lightning this is made of
#include "camera.h"        // world_point
#include "renderer.h"      // color, renderer, texture

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <random>
#include <vector>

namespace hb::client
{

	//=============================================================================
	// STATIC ELECTRICITY - small lightning webs crawling over a body (.claude/design/plans/spells.md 4.47: "static
	// sparking around them, using the existing lightning system scaled down to entity size"). The user,
	// 2026-09-10, on the sprite spark ring this replaced: "it is not lightning it is using a sprite instead of
	// using how lightning is drawn today. But as static electricity... Smaller collective lightning pathways
	// that spiderweb out, and more predominantly yellow than blue".
	//
	// IT IS THE LIGHTNING SPELLS' OWN GEOMETRY (bolt_geometry.h), sized to the body by its measured height:
	// every length here is a FRACTION of that height, so one record crackles over a player and over something
	// twice its size alike. Nothing is a sprite, and the only thing scaled is line coordinates.
	//
	// THE SHAPE: `arcs` independent slots, each rooted at a random point inside an ellipse over the torso and
	// heading roughly OUTWARD from its centre, so the whole reads as charge crawling off the body. Each arc
	// sprouts `branches`, and each branch `twigs`, turned off their parent - that is the web.
	//
	// THE CLOCK: each slot strikes a new shape every dwell (`flicker_seconds`, varied per slot by
	// `flicker_spread` so no two slots keep time), is lit for the first `duty` of that dwell - struck at full
	// and decaying to nothing - and sits a dwell out entirely with `skip_chance`. A body therefore carries a
	// shifting two or three webs at any instant rather than a steady lattice strobing in unison.
	//
	// IT IS STATELESS: the body's seed, a shared clock and the spec decide every pixel. Nothing is stored per
	// entity, nothing is left behind when an entity leaves view, and every observer draws the same crackle on
	// the same body at the same instant.
	//=============================================================================

	// A hue pair for one arc: the thin bright core and the soft glow around it.
	struct static_palette
	{
		color core{255, 255, 255, 255};
		color glow{255, 255, 255, 255};
	};

	// ONE STATIC EFFECT'S AUTHORED LOOK - statuses.json's "static" block. status_overlays.cpp reads it, and the
	// keys and their ranges are documented in that file's header. These defaults are what an absent key keeps.
	struct static_spec
	{
		// HOW MANY, AND HOW BIG. Every length is a fraction of the body's height.
		int arcs = 5;
		double reach = 0.3;                 // an arc's length
		double reach_spread = 0.4;          // an arc is rolled between (1 - spread) and 1 of `reach`
		int splits = 3;                     // an arc's subdivision levels; each web tier below takes one fewer
		double wander = 0.3;                // sideways wander, as a fraction of the path's own length
		double roughness = 0.62;            // wander kept per finer level (0.5 smooth, higher = kinked)
		int branches = 2;                   // forks per arc
		int twigs = 1;                      // forks per branch - the web's second tier
		double branch_reach = 0.55;         // a fork's length against what its parent has left past the fork
		double branch_angle_radians = 0.87; // the widest a fork turns off its parent (authored in degrees)
		double branch_alpha = 0.75;         // each tier's brightness against the tier it grew from
		// WHERE THE ARCS ROOT - an ellipse over the body, as fractions of its height.
		double root_center = 0.5; // the ellipse's centre, above the foot
		double root_width = 0.45; // its full width
		double root_height = 0.7; // its full height
		// HOW IT IS LIT.
		double core_width = 1.5; // px - thin: these are sparks, not strikes
		double glow_width = 5.0; // px
		static_palette primary{{255, 250, 205, 255}, {255, 200, 45, 255}}; // yellow
		static_palette accent{{215, 235, 255, 255}, {80, 150, 255, 255}};  // blue
		double accent_share = 0.2;    // the chance an arc burns in the accent pair instead
		color hot{255, 255, 255, 255};
		double hot_mix = 0.2;         // how far every segment is pushed toward `hot`
		std::uint8_t intensity = 235; // a freshly struck arc's peak brightness
		// THE CRACKLE.
		double flicker_seconds = 0.09;
		double flicker_spread = 0.35;
		double duty = 0.6;
		double skip_chance = 0.3;
	};

	// Draws static over bodies. It owns only what a draw needs in order not to allocate - the strip texture,
	// built on first use, and one scratch path per web tier - so one instance serves every body on screen.
	class static_electricity
	{
	public:
		// One body's crackle. `foot` is the body's anchor in WORLD px (entity_render_center), `body_height` its
		// measured height in px, `seed` what keeps two bodies from crackling in step (the entity id), `seconds`
		// a clock every body shares, and `strength` 0..1 on top of the spec's own intensity.
		//
		// ADDITIVE, like every bolt, so where it lands in the frame decides whether it survives the night.
		// in_game_screen draws it AFTER the light layer's multiply - see draw_status_statics.
		void draw(renderer& target, const camera& view, const static_spec& spec, world_point foot,
		          double body_height, std::uint32_t seed, double seconds, double strength);

	private:
		// arc, branch, twig
		static constexpr std::size_t tier_count = 3;

		// Grows and draws the forks of the path held in m_tiers[tier], one tier deeper per fork.
		void grow(renderer& target, const camera& view, const static_spec& spec, const bolt_style& style,
		          std::mt19937& rng, std::size_t tier, double heading, double length, double alpha);

		std::unique_ptr<texture> m_strip;
		std::array<std::vector<world_point>, tier_count> m_tiers;
	};

} // namespace hb::client
