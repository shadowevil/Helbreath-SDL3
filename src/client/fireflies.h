#pragma once

#include <algorithm>
#include <cmath>

namespace hb::client::fireflies
{

	// Ambient light bugs circling the trees. STATELESS by design: a bug's position is a pure function of
	// (tree seed, bug index, time), so there is no per-bug lifetime bookkeeping across streaming/warps,
	// the trail is just the same function sampled a few frames back, and the world pass and the light
	// pass (the night glow) can evaluate the identical position independently. All positions are
	// ART-LOCAL (pixels from the tree frame's top-left); the caller places them in the world.
	//
	// The path: an elliptical orbit around the canopy's center whose radius breathes in and out - the
	// bug slips INTO the branches (near the center, behind the art) and back OUT - plus a vertical bob,
	// and an occasional smooth lift ABOVE the crown. The near half of the orbit draws OVER the tree art,
	// the far half UNDER it, which is what sells the circling.

	struct spot
	{
		float x = 0.0f;
		float y = 0.0f;
		float brightness = 0.0f; // the firefly blink, 0..1
		bool in_front = false;   // near side of the orbit: draw OVER the tree art
		// How far toward the viewer the bug is from the trunk it circles, in ART PIXELS - the same number
		// in_front is the sign of, kept whole. The ART only needs the sign (over or under the branches), but
		// the LIGHT wants the magnitude: it lets a bug sort as a sub-tile position of its own, so its glow
		// slides behind the canopy and back out as it comes round instead of flipping at the halfway mark.
		float depth_offset = 0.0f;
	};

	// How many bugs a tree carries - wider crowns host more (deterministic, no randomness needed).
	inline constexpr int small_tree_bugs = 3;
	inline constexpr int medium_tree_bugs = 4;
	inline constexpr int large_tree_bugs = 6;
	inline constexpr int medium_tree_width = 48;
	inline constexpr int large_tree_width = 80;

	// Path shaping, in fractions of the tree frame (so one set of numbers fits every tree size).
	inline constexpr double canopy_center_height = 0.32; // the orbit centers in the crown's upper third
	inline constexpr double orbit_radius_x = 0.55;       // half-width of the orbit at its widest
	inline constexpr double orbit_breathe = 0.30;        // fraction of the x radius the orbit breathes
	inline constexpr double orbit_radius_y = 0.16;       // vertical flattening (the oblique view)
	inline constexpr double bob_amount = 0.06;           // gentle vertical wander
	inline constexpr double lift_amount = 0.22;          // the occasional rise above the crown
	inline constexpr double lift_threshold = 0.72;       // how rarely the lift happens (sine gate)

	// Motion rates (radians/second) - incommensurate so the swarm never visibly repeats.
	inline constexpr double orbit_speed_base = 0.55;
	inline constexpr double orbit_speed_step = 0.13; // per-bug speed spread (fraction of base per index)
	inline constexpr double breathe_speed = 0.37;
	inline constexpr double bob_speed = 0.83;
	inline constexpr double lift_speed = 0.11;
	inline constexpr double blink_speed = 1.9;
	inline constexpr double blink_floor = 0.30; // a bug never fully vanishes, it dims between flashes

	[[nodiscard]] inline int count_for(int frame_width)
	{
		if (frame_width >= large_tree_width)
		{
			return large_tree_bugs;
		}
		return frame_width >= medium_tree_width ? medium_tree_bugs : small_tree_bugs;
	}

	[[nodiscard]] inline spot evaluate(double tree_seed, int bug_index, double time, int frame_width,
	                                   int frame_height)
	{
		// per-bug phases spread by a golden-angle-ish step so no two bugs sync; alternating orbit
		// direction reads as a loose swarm instead of a carousel
		const double phase = tree_seed * 1.7 + bug_index * 2.399;
		const double direction = (bug_index % 2 == 0) ? 1.0 : -1.0;
		const double orbit_speed = orbit_speed_base * (1.0 + orbit_speed_step * bug_index);
		const double angle = direction * (time * orbit_speed + phase);

		const double width = frame_width;
		const double height = frame_height;
		// the orbit breathes: at its widest the bug clears the crown's silhouette, at its narrowest it
		// is IN the branches
		const double breathe = std::sin(time * breathe_speed + phase * 2.3);
		const double radius_x = width * (orbit_radius_x + orbit_breathe * orbit_radius_x * breathe);
		const double radius_y = height * orbit_radius_y;
		// the occasional lift above the crown: a slow sine gated past a high threshold, smoothed so the
		// rise and fall are gentle
		const double lift_gate = std::sin(time * lift_speed + phase * 0.7);
		const double lift =
			lift_gate > lift_threshold
				? (lift_gate - lift_threshold) / (1.0 - lift_threshold) * height * lift_amount
				: 0.0;
		const double bob = std::sin(time * bob_speed + phase * 1.3) * height * bob_amount;

		spot result;
		result.x = static_cast<float>(width * 0.5 + std::cos(angle) * radius_x);
		result.y = static_cast<float>(height * canopy_center_height + std::sin(angle) * radius_y + bob - lift);
		// the firefly blink: a soft periodic flash (cubed sine spends most of its time dim)
		const double flash = std::max(0.0, std::sin(time * blink_speed + phase * 3.1));
		result.brightness = static_cast<float>(blink_floor + (1.0 - blink_floor) * flash * flash * flash);
		// the near half of the orbit (toward the viewer) draws over the art; a lifted bug is above the
		// crown, so it always shows
		result.depth_offset = static_cast<float>(std::sin(angle) * radius_y);
		result.in_front = std::sin(angle) > 0.0 || lift > 0.0;
		return result;
	}

} // namespace hb::client::fireflies
