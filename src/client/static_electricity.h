#pragma once

#include "bolt_geometry.h" // bolt_style, build_bolt_path, draw_bolt_path - the lightning this is made of
#include "camera.h"        // world_point
#include "renderer.h"      // color, renderer, texture

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numbers>
#include <random>
#include <vector>

namespace hb::client
{

	//=============================================================================
	// STATIC ELECTRICITY - stateless lightning webs over a body (spells.md 4.47), in the Lightning spells' own
	// geometry with every length a fraction of the body's height.
	//=============================================================================

	// A hue pair for one arc: the thin bright core and the soft glow around it.
	struct static_palette
	{
		color core{255, 255, 255, 255};
		color glow{255, 255, 255, 255};
	};

	// ONE STATIC EFFECT'S AUTHORED LOOK - statuses.json's "static" block (keys documented in status_overlays.cpp).
	// `arcs` slots root in an ellipse over the torso and head outward; each strikes a new web every dwell.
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

	// Draws static over bodies. It owns only what a draw needs not to allocate (the strip texture and one scratch
	// path per web tier), so one instance serves every body on screen.
	class static_electricity
	{
	public:
		// One body's crackle: `foot` in WORLD px, `seed` the entity id (bodies out of step), `seconds` a shared
		// clock. ADDITIVE, so in_game_screen draws it after the light layer's multiply.
		void draw(renderer& target, const camera& view, const static_spec& spec, world_point foot,
		          double body_height, std::uint32_t seed, double seconds, double strength);

	private:
		// arc, branch, twig
		static constexpr std::size_t tier_count = 3;

		static constexpr double two_pi = 2.0 * std::numbers::pi;
		static constexpr double half = 0.5;
		static constexpr double channel_max = 255.0;
		// Knuth's multiplicative hash, spreading consecutive slots and dwell steps across the seed range.
		static constexpr std::uint32_t seed_mix = 2654435761u;
		static constexpr std::uint32_t slot_salt = 0x9e3779b9u;
		// the shortest dwell a slot keeps - one frame at 60 fps
		static constexpr double min_dwell_seconds = 1.0 / 60.0;
		// a fork near its parent's tip still gets this share of the parent's length, so it never reads as a pip
		static constexpr double min_parent_share = 0.35;
		// the main arc strays off straight-outward by up to this share of the fork angle
		static constexpr double arc_angle_share = 0.5;
		// a fork turns off its parent by at least this share of the fork angle - never straight on
		static constexpr double min_fork_turn = 0.5;
		// lit along its whole length at once, with no swell: static has no leader groping for the ground
		static constexpr double fully_lit = 1.0;
		static constexpr double no_width_gain = 1.0;
		// a path needs an interior point to hang a fork on, besides its two ends
		static constexpr std::size_t min_forkable_points = 3;

		[[nodiscard]] static double unit(std::mt19937& rng);
		[[nodiscard]] static double signed_unit(std::mt19937& rng); // [-1, 1)
		// The bolt style for one palette: no leader and no swell, everything else the record's.
		[[nodiscard]] static bolt_style style_of(const static_spec& spec, const static_palette& palette);

		// Grows and draws the forks of the path held in m_tiers[tier], one tier deeper per fork.
		void grow(renderer& target, const camera& view, const static_spec& spec, const bolt_style& style,
		          std::mt19937& rng, std::size_t tier, double heading, double length, double alpha);

		std::unique_ptr<texture> m_strip;
		std::array<std::vector<world_point>, tier_count> m_tiers;
	};

} // namespace hb::client
