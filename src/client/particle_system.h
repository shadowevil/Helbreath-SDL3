#pragma once

#include "renderer.h"

#include "shared/util/rng.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace hb::client
{

	// Tunable look of a particle_system. The defaults are the main-menu dust: a faint warm haze drifting
	// right-to-left on a gentle swirling flow - atmospheric, never busy.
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

		// an occasional flare-up: a mote briefly swells and brightens, then settles. 0 chance disables it.
		float flare_chance = 0.0f;            // probability per second that an idle mote begins a flare
		float flare_duration = 1.5f;          // seconds for one flare to rise and fall
		float flare_size_gain = 1.6f;         // size multiplier at the flare's peak
		float flare_alpha_gain = 2.5f;        // alpha multiplier at the flare's peak
		color flare_tint{255, 236, 200, 255}; // colour the mote lerps toward at the peak (warm, lit)

		// depth cue: size lerps from depth_size_far at the TOP edge to depth_size_near at the BOTTOM. 1 = uniform.
		float depth_size_near = 1.0f; // size multiplier at the bottom edge (e.g. 1.25 = +25%)
		float depth_size_far = 1.0f;  // size multiplier at the top edge (e.g. 0.5 = -50%)

		color tint{236, 228, 204, 255}; // warm dust colour (alpha is per-particle, set at draw time)
		std::uint64_t seed = 0x64757374ull; // fixed by default -> reproducible captures ("dust")
	};

	// A lightweight CPU particle field for ambient screen effects (drifting dust / motes): base drift plus a
	// swirling flow field, edge fades, wrapping in the bounds. Purely visual; never fails.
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

		static constexpr int dot_texture_size = 16; // the mote texture when the config leaves it unset
		static constexpr double pi = 3.141592653589793;
		static constexpr double two_pi = pi * 2.0;
		// The baked mote is white RGBA8; the tint colours it at draw time.
		static constexpr std::size_t rgba_bytes = 4;
		static constexpr std::size_t rgba_alpha_offset = 3;
		static constexpr std::uint8_t white_channel = 255;
		static constexpr std::uint8_t opaque_alpha = 255;
		static constexpr double channel_max = 255.0;
		static constexpr float channel_max_f = 255.0f;
		static constexpr float round_half = 0.5f;

		// Motion.
		static constexpr float flare_idle = -1.0f;           // flare_t of a mote that is not flaring
		static constexpr double vertical_jitter = 2.0;       // px/s either way added to the base vertical drift
		static constexpr float wrap_margin_pad = 2.0f;       // px past the largest mote before it wraps
		static constexpr float swirl_y_speed_ratio = 1.3f;   // the y flow evolves faster, so x and y never sync

		// Drawing.
		static constexpr float min_visible_alpha = 0.003f;   // fainter than this is not worth a draw
		static constexpr float min_visible_radius = 0.1f;
		static constexpr float min_trail_speed = 0.001f;     // slower than this has no direction to trail along
		static constexpr float trail_shrink_per_step = 0.12f; // each trail copy is this much smaller
		static constexpr float trail_min_scale = 0.3f;       // and never smaller than this

		// Linear blend between two 8-bit channel values.
		[[nodiscard]] static std::uint8_t mix(std::uint8_t a, std::uint8_t b, float t);
		// A soft round white mote with a smooth alpha falloff, so the tint colours a fuzzy dot, not a hard disc.
		[[nodiscard]] static std::unique_ptr<texture> make_dot(renderer& target, int size);

		// (Re)seeds one particle: `initial` spreads it across the bounds, else it enters at the drift's edge.
		void place(particle& p, bool initial);

		particle_config m_config;
		std::vector<particle> m_particles;
		std::unique_ptr<texture> m_dot;
		int m_dot_size = 0;
		double m_elapsed = 0.0;
		hb::shared::util::rng m_rng;
	};

} // namespace hb::client
