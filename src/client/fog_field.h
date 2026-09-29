#pragma once

#include "renderer.h"

#include "shared/util/rng.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace hb::client
{

	// Tunable look of a fog_field. A ground-fog default: cool grey, drifting right-to-left, denser and
	// coarser toward the bottom and finer toward the top.
	struct fog_config
	{
		rect band{0, 384, 640, 96};      // on-screen band the fog fills (logical coords)
		int tile_width = 320;            // width of each baked, horizontally-tileable noise layer
		int layers = 3;                  // multi-scale layers blended for morphing + depth
		int base_cells = 8;              // noise cells across a tile at unit feature size
		int octaves = 3;                 // fbm octaves per layer (detail on top of the base scale)
		float base_scroll = -20.0f;      // px/s scroll of a unit-size layer (negative = right-to-left)
		float scroll_step = 0.0f;        // extra per-layer scroll fraction (parallax beyond the size scaling)
		float density = 0.55f;           // noise threshold: higher = more fog, lower = wispier (carves gaps)
		float contrast = 1.8f;           // how hard the threshold bites (edge sharpness)
		float layer_alpha = 0.34f;       // peak alpha each layer contributes
		float top_fade = 0.18f;          // fraction of the band height the fog fades over at the very top

		// feature size lerps from near (bottom edge) to far (top edge): larger, nearer puffs hug the ground
		float depth_size_near = 1.25f;   // feature-size multiplier at the bottom edge
		float depth_size_far = 0.5f;     // feature-size multiplier at the top edge

		color tint{160, 160, 168, 255};  // grey fog colour
		std::uint64_t seed = 0x666f67ull; // "fog"
	};

	// A scrolling noise-field fog: a few horizontally-tileable value-noise layers at different feature scales
	// and heights, scrolled at different speeds so they morph like drifting fog. Purely visual; never fails.
	class fog_field
	{
	public:
		fog_field(renderer& target, const fog_config& config);

		void update(double step_seconds);
		void render(renderer& target);

	private:
		// One octave of value noise, periodic in X (cx columns wrap), free in Y (cy + 1 rows).
		struct lattice
		{
			int cx = 1;
			int cy = 1;
			std::vector<float> v;

			[[nodiscard]] float at(int ix, int iy) const
			{
				ix %= cx;
				if (ix < 0)
				{
					ix += cx;
				}
				iy = std::clamp(iy, 0, cy);
				return v[static_cast<std::size_t>(iy) * cx + ix];
			}
		};

		static constexpr int min_tile_width = 8;          // a narrower bake is not worth tiling
		static constexpr int min_base_cells = 2;          // the coarsest lattice still has a period to wrap
		static constexpr float min_feature_size = 0.05f;  // guards the cells-per-size division
		static constexpr float octave_persistence = 0.5f; // each finer octave's weight against the last
		// Golden-ratio stride, so each layer's seed lands far from its neighbour's.
		static constexpr std::uint64_t layer_seed_stride = 0x9e3779b97f4a7c15ull;
		// The baked tiles are white RGBA8; the tint colours them at draw time.
		static constexpr std::size_t rgba_bytes = 4;
		static constexpr std::size_t rgba_alpha_offset = 3;
		static constexpr std::uint8_t white_channel = 255;
		static constexpr float channel_max = 255.0f;
		static constexpr float round_half = 0.5f;

		// The noise.
		[[nodiscard]] static float fade_curve(float t);
		[[nodiscard]] static float lerpf(float a, float b, float t);
		[[nodiscard]] static lattice make_lattice(hb::shared::util::rng& r, int cx, int cy);
		// Samples at u in [0,1) (wraps in X) and v in [0,1] (clamped in Y).
		[[nodiscard]] static float sample(const lattice& grid, float u, float v);

		fog_config m_config;
		std::vector<std::unique_ptr<texture>> m_textures; // one baked noise tile per layer
		std::vector<float> m_speed;                       // scroll speed per layer, px/s
		std::vector<float> m_offset;                      // accumulated scroll offset per layer, px
		int m_tile_w = 0;
		int m_tile_h = 0;
	};

} // namespace hb::client
