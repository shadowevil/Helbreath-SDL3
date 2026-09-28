#pragma once

#include "renderer.h"

#include "shared/util/rng.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace hb::client
{

	// Tunable look of a particle_system. The defaults are the main-menu dust: a faint warm haze drifting
	// right-to-left with a gentle swirling flow and per-particle randomness - atmospheric, never busy.
	struct particle_config
	{
		rect bounds{0, 0, 640, 480};    // logical area the particles inhabit; they wrap within it (+margin)
		int count = 46;                 // how many motes are alive at once
		int dot_resolution = 16;        // pixel size of the soft round mote texture; raise it for LARGE
		                                // particles (e.g. fog puffs) so scaling up does not stair-step
		float drift_x = -40.0f;         // base drift velocity, px/s (negative = right-to-left)
		float drift_y = 0.0f;
		float drift_jitter = 0.45f;     // per-particle fraction added to / removed from the base drift
		float swirl_amplitude = 13.0f;  // peak swirl velocity from the flow field, px/s
		float swirl_frequency = 0.014f; // spatial frequency of the flow field, 1/px (smaller = broader swirls)
		float swirl_speed = 0.6f;       // how fast the flow field itself evolves, 1/s
		float size_min = 1.1f;          // particle radius, px (kept small)
		float size_max = 3.0f;
		float alpha_min = 0.16f;        // low, but with enough presence to read as lit dust
		float alpha_max = 0.52f;
		float edge_fade = 70.0f;        // px over which a mote fades in/out at the entry/exit edges
		int trail_length = 4;           // fading copies drawn behind each mote along its motion (0 = none)
		float trail_spacing = 2.5f;     // px between trail samples
		float trail_falloff = 0.5f;     // alpha multiplier applied per trail step

		// occasional per-particle flare-up: at random moments a mote briefly swells and brightens (a billow
		// of smoke catching the light), then settles. flare_chance 0 disables it - the dust default.
		float flare_chance = 0.0f;            // probability per second that an idle mote begins a flare
		float flare_duration = 1.5f;          // seconds for one flare to rise and fall
		float flare_size_gain = 1.6f;         // size multiplier at the flare's peak
		float flare_alpha_gain = 2.5f;        // alpha multiplier at the flare's peak
		color flare_tint{255, 236, 200, 255}; // colour the mote lerps toward at the peak (warm, lit)

		// depth cue: scale a mote's size by its vertical position in the bounds, lerping from depth_size_far
		// at the TOP edge (farther away) to depth_size_near at the BOTTOM edge (nearer). Both 1 = uniform.
		float depth_size_near = 1.0f; // size multiplier at the bottom edge (e.g. 1.25 = +25%)
		float depth_size_far = 1.0f;  // size multiplier at the top edge (e.g. 0.5 = -50%)

		color tint{236, 228, 204, 255}; // warm dust colour (alpha is per-particle, set at draw time)
		std::uint64_t seed = 0x64757374ull; // fixed by default -> reproducible captures ("dust")
	};

	// A lightweight CPU particle field for ambient screen effects (drifting dust / motes). Owns one soft
	// round sprite generated at construction; each particle moves by a base drift plus a swirling flow
	// field, fades at the entry/exit edges, and wraps within the configured bounds. Purely visual - it
	// holds no gameplay state and never fails (a missing sprite simply draws nothing).
	class particle_system
	{
	public:
		particle_system(renderer& target, const particle_config& config);

		void update(double step_seconds);
		void render(renderer& target);

	private:
		struct particle
		{
			float x = 0.0f;
			float y = 0.0f;
			float vx = 0.0f;      // last-frame total velocity (drift + swirl), drives the trail direction
			float vy = 0.0f;
			float speed_x = 0.0f; // base drift, with per-particle jitter
			float speed_y = 0.0f;
			float size = 0.0f;    // radius
			float alpha = 0.0f;   // base alpha (scaled by the edge fade at draw time)
			float phase = 0.0f;   // per-particle swirl offset (the "general randomness")
			float flare_t = -1.0f; // seconds into the current flare-up; < 0 = idle (not flaring)
		};

		// (re)seeds one particle: `initial` spreads it across the bounds, otherwise it enters at the edge
		// the drift flows in from
		void place(particle& p, bool initial);

		particle_config m_config;
		std::vector<particle> m_particles;
		std::unique_ptr<texture> m_dot;
		int m_dot_size = 0;
		double m_elapsed = 0.0;
		hb::shared::util::rng m_rng;
	};

} // namespace hb::client
