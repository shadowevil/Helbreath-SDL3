#pragma once

#include "renderer.h"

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

		// depth cue: feature size lerps from depth_size_near at the BOTTOM edge to depth_size_far at the
		// TOP edge - larger (nearer) puffs hug the ground, smaller (farther) ones sit higher
		float depth_size_near = 1.25f;   // feature-size multiplier at the bottom edge
		float depth_size_far = 0.5f;     // feature-size multiplier at the top edge

		color tint{160, 160, 168, 255};  // grey fog colour
		std::uint64_t seed = 0x666f67ull; // "fog"
	};

	// A scrolling noise-field fog: a few horizontally-tileable value-noise layers, each at a different
	// feature scale and weighted toward a different height in the band (coarse low, fine high), scrolled at
	// different speeds. Overlapping, differently-scrolling layers morph and connect like drifting fog
	// rather than reading as discrete sprites. Purely visual; never fails (missing textures draw nothing).
	class fog_field
	{
	public:
		fog_field(renderer& target, const fog_config& config);

		void update(double step_seconds);
		void render(renderer& target);

	private:
		fog_config m_config;
		std::vector<std::unique_ptr<texture>> m_textures; // one baked noise tile per layer
		std::vector<float> m_speed;                       // scroll speed per layer, px/s
		std::vector<float> m_offset;                      // accumulated scroll offset per layer, px
		int m_tile_w = 0;
		int m_tile_h = 0;
	};

} // namespace hb::client
