#include "fog_field.h"

#include "shared/util/rng.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace hb::client
{
	namespace
	{

		[[nodiscard]] float fade_curve(float t)
		{
			return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); // smootherstep
		}

		[[nodiscard]] float lerpf(float a, float b, float t)
		{
			return a + (b - a) * t;
		}

		// one octave of value noise, periodic in X (cx columns wrap), free in Y (cy + 1 rows)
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

		[[nodiscard]] lattice make_lattice(hb::shared::util::rng& r, int cx, int cy)
		{
			lattice grid;
			grid.cx = std::max(1, cx);
			grid.cy = std::max(1, cy);
			grid.v.resize(static_cast<std::size_t>(grid.cy + 1) * grid.cx);
			for (float& value : grid.v)
			{
				value = static_cast<float>(r.range_real(0.0, 1.0));
			}
			return grid;
		}

		// sample at u in [0,1) (wraps in X) and v in [0,1] (clamped in Y)
		[[nodiscard]] float sample(const lattice& grid, float u, float v)
		{
			const float fx = u * static_cast<float>(grid.cx);
			const float fy = v * static_cast<float>(grid.cy);
			const int ix = static_cast<int>(std::floor(fx));
			const int iy = static_cast<int>(std::floor(fy));
			const float tx = fade_curve(fx - static_cast<float>(ix));
			const float ty = fade_curve(fy - static_cast<float>(iy));
			const float a = grid.at(ix, iy);
			const float b = grid.at(ix + 1, iy);
			const float c = grid.at(ix, iy + 1);
			const float d = grid.at(ix + 1, iy + 1);
			return lerpf(lerpf(a, b, tx), lerpf(c, d, tx), ty);
		}

	} // namespace

	fog_field::fog_field(renderer& target, const fog_config& config) : m_config(config)
	{
		m_tile_w = std::max(8, m_config.tile_width);
		m_tile_h = std::max(1, m_config.band.height);
		const int layers = std::max(1, m_config.layers);
		const float top_fade = std::clamp(m_config.top_fade, 0.0f, 1.0f);

		for (int layer = 0; layer < layers; ++layer)
		{
			// near (bottom) layers carry large features, far (top) layers small ones; each layer is
			// weighted toward its own height in the band so feature size reads as depth
			const float depth_t = layers > 1 ? static_cast<float>(layer) / static_cast<float>(layers - 1) : 0.0f;
			const float size = lerpf(m_config.depth_size_near, m_config.depth_size_far, depth_t);
			const float center = 1.0f - depth_t; // 0 at top, 1 at bottom; coarse layer (layer 0) hugs the bottom
			const float spread = layers > 1 ? 1.0f / static_cast<float>(layers - 1) : 1.0f;

			const int base_cx = std::max(2, static_cast<int>(std::lround(m_config.base_cells / std::max(0.05f, size))));

			hb::shared::util::rng r(m_config.seed + static_cast<std::uint64_t>(layer) * 0x9e3779b97f4a7c15ull);
			std::vector<lattice> octaves;
			int cx = base_cx;
			for (int o = 0; o < std::max(1, m_config.octaves); ++o)
			{
				const int cy =
					std::max(1, static_cast<int>(std::lround(static_cast<double>(cx) * m_tile_h / m_tile_w)));
				octaves.push_back(make_lattice(r, cx, cy));
				cx *= 2;
			}

			std::vector<std::uint8_t> pixels(static_cast<std::size_t>(m_tile_w) * static_cast<std::size_t>(m_tile_h)
			                                     * 4,
			                                 0);
			for (int y = 0; y < m_tile_h; ++y)
			{
				const float t = static_cast<float>(y) / static_cast<float>(std::max(1, m_tile_h - 1)); // 0 top, 1 bottom

				// this layer's vertical weight (a triangular bump centred at its depth), and a fade of the
				// very top edge so the fog thins into nothing at the back
				const float depth_weight = std::max(0.0f, 1.0f - std::abs(t - center) / spread);
				const float edge = top_fade > 0.0f ? fade_curve(std::clamp(t / top_fade, 0.0f, 1.0f)) : 1.0f;
				const float column_weight = depth_weight * edge;

				for (int x = 0; x < m_tile_w; ++x)
				{
					const float u = static_cast<float>(x) / static_cast<float>(m_tile_w); // wraps at 1.0
					float fbm = 0.0f;
					float amp = 1.0f;
					float total = 0.0f;
					for (const lattice& octave : octaves)
					{
						fbm += amp * sample(octave, u, t);
						total += amp;
						amp *= 0.5f;
					}
					fbm = total > 0.0f ? fbm / total : 0.0f; // [0,1]

					// carve to wispy, irregular fog rather than a uniform wash
					float shaped = (fbm - (1.0f - m_config.density)) * m_config.contrast;
					shaped = std::clamp(shaped, 0.0f, 1.0f);

					const float alpha = std::clamp(shaped * column_weight, 0.0f, 1.0f);
					const std::size_t i =
						(static_cast<std::size_t>(y) * static_cast<std::size_t>(m_tile_w) + static_cast<std::size_t>(x))
						* 4;
					pixels[i + 0] = 255;
					pixels[i + 1] = 255;
					pixels[i + 2] = 255;
					pixels[i + 3] = static_cast<std::uint8_t>(alpha * 255.0f + 0.5f);
				}
			}

			m_textures.push_back(target.create_texture(pixels.data(), m_tile_w, m_tile_h));
			// nearer (larger) layers scroll faster across the screen - a parallax depth cue
			m_speed.push_back(m_config.base_scroll * size * (1.0f + m_config.scroll_step * static_cast<float>(layer)));
			m_offset.push_back(0.0f);
		}
	}

	void fog_field::update(double step_seconds)
	{
		const float dt = static_cast<float>(step_seconds);
		for (std::size_t i = 0; i < m_offset.size(); ++i)
		{
			m_offset[i] += m_speed[i] * dt;
		}
	}

	void fog_field::render(renderer& target)
	{
		if (m_textures.empty() || m_tile_w <= 0)
		{
			return;
		}
		const rect& band = m_config.band;
		const std::uint8_t alpha =
			static_cast<std::uint8_t>(std::clamp(m_config.layer_alpha, 0.0f, 1.0f) * 255.0f + 0.5f);
		const color tint{m_config.tint.r, m_config.tint.g, m_config.tint.b, alpha};
		const rect src{0, 0, m_tile_w, m_tile_h};

		target.push_clip(band);
		for (std::size_t layer = 0; layer < m_textures.size(); ++layer)
		{
			// the layer's content is shifted by its accumulated offset (a direct screen velocity, so a
			// negative scroll moves it left = right-to-left); keep the tiling anchor at or just left of the band
			float shift = std::fmod(m_offset[layer], static_cast<float>(m_tile_w));
			if (shift > 0.0f)
			{
				shift -= static_cast<float>(m_tile_w);
			}
			const int start_x = band.x + static_cast<int>(shift);
			for (int x = start_x; x < band.x + band.width; x += m_tile_w)
			{
				target.draw_tinted(*m_textures[layer], src, x, band.y, tint);
			}
		}
		target.pop_clip();
	}

} // namespace hb::client
