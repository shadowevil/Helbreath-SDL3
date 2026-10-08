#pragma once

#include "shared/util/claude_testing.h"
#include "sharp_resampler.h" // resample_source, enlarge_filter

#include <array>
#include <cstdint>
#include <vector>

namespace hb::client
{

	// Edge-directed pixel-art enlargement (HB-0396): a 1x frame enlarged by a WHOLE factor, which the sharp resampler
	// then reduces (Lanczos) to the exact draw size. xBR ships - UI anti-aliasing blends it over the sharp resample;
	// the EPX family stays a Debug-tab candidate.
	class pixel_art_upscaler
	{
	public:
		// a frame enlarged by a whole factor, straight RGBA8, tightly packed
		struct image
		{
			std::vector<std::uint8_t> rgba;
			int width = 0;
			int height = 0;
		};

		// `source` enlarged by xBR for a draw at dest_width x dest_height, or an EMPTY image when the draw does not
		// enlarge.
		[[nodiscard]] static image xbr_for(const resample_source& source, int dest_width, int dest_height);

#ifdef DEF_CLAUDE_TESTING
		// `source` enlarged for a draw at dest_width x dest_height, or an EMPTY image when `filter` is not a
		// pre-upscaler or the draw does not enlarge (the resampler then works from the source itself).
		[[nodiscard]] static image for_filter(const resample_source& source, int dest_width, int dest_height,
		                                      enlarge_filter filter);
#endif

	private:
		using pixel = std::uint32_t; // RGBA8 packed little-endian: r in the low byte

		// a frame as packed pixels with its size, the form every pass reads and writes
		struct grid
		{
			std::vector<pixel> pixels;
			int width = 0;
			int height = 0;

			[[nodiscard]] pixel at(int x, int y) const; // clamped to the edge
		};

		// one corner's xBR verdict: whether an edge cuts it, the colour it blends toward, and the shallow edges
		struct corner_edge
		{
			bool active = false;
			pixel toward = 0;
			bool shallow_left = false; // the edge runs flatter, out along the bottom
			bool shallow_up = false;   // the edge runs steeper, out along the side
		};

		[[nodiscard]] static grid read_frame(const resample_source& source);
		[[nodiscard]] static image to_image(const grid& frame);

		// The whole factor a draw needs: at least 2, and at least the larger axis' enlargement.
		[[nodiscard]] static int whole_factor(const resample_source& source, int dest_width, int dest_height);

#ifdef DEF_CLAUDE_TESTING
		// --- the EPX family: Scale2x / Scale3x composed to the smallest product of 2s and 3s at or above the need
		[[nodiscard]] static grid scale_nx(const grid& frame, int needed);
		[[nodiscard]] static grid scale2x(const grid& frame);
		[[nodiscard]] static grid scale3x(const grid& frame);
#endif

		// --- xBR at any whole factor: per corner an edge rule, then sub-pixel coverage of the edge's line
		[[nodiscard]] static grid xbr(const grid& frame, int factor);
		[[nodiscard]] static corner_edge xbr_corner(const grid& frame, int x, int y, int turns);
		// how much of one output sub-pixel lies past the corner's edge lines, in the corner's own frame
		[[nodiscard]] static float xbr_coverage(float left, float top, float size, int turns, const corner_edge& edge);

		// --- colour comparison: luma and chroma weighted (the hqx / xBR metric), alpha counted as luma
		[[nodiscard]] static float channel(pixel p, int index); // 0 r, 1 g, 2 b, 3 a
		[[nodiscard]] static std::array<float, 3> yuv_delta(pixel a, pixel b); // a - b as Y, U, V
		[[nodiscard]] static float distance(pixel a, pixel b);
		[[nodiscard]] static bool similar(pixel a, pixel b);
		[[nodiscard]] static pixel blend(pixel from, pixel toward, float amount);

		// a canonical-corner offset (bottom-right) turned by `turns` quarter turns to the corner being tested
		[[nodiscard]] static std::array<int, 2> turn(int dx, int dy, int turns);

		static constexpr int min_factor = 2;
		static constexpr int max_factor = 12; // 4x a 1440p draw at the largest UI scale, with headroom
		static constexpr int corner_count = 4;
		static constexpr int channel_bits = 8;
		static constexpr pixel channel_mask = 0xFF;
		static constexpr float channel_full = 255.0f;
		static constexpr float round_bias = 0.5f;
		static constexpr std::uint8_t alpha_visible = 8; // below this alpha a pixel counts as transparent
		// BT.601 RGB -> YUV, the conversion the hqx / xBR metric is defined in
		static constexpr float luma_from_r = 0.299f;
		static constexpr float luma_from_g = 0.587f;
		static constexpr float luma_from_b = 0.114f;
		static constexpr float u_from_r = -0.169f;
		static constexpr float u_from_g = -0.331f;
		static constexpr float u_from_b = 0.5f;
		static constexpr float v_from_r = 0.5f;
		static constexpr float v_from_g = -0.419f;
		static constexpr float v_from_b = -0.081f;
		// the hqx / xBR colour metric: Y, U and V weights, and the per-component limits under which two pixels match
		static constexpr float luma_weight = 48.0f;
		static constexpr float u_weight = 7.0f;
		static constexpr float v_weight = 6.0f;
		static constexpr float luma_limit = 48.0f;
		static constexpr float u_limit = 7.0f;
		static constexpr float v_limit = 6.0f;
		// xBR: the cross-diagonal weight in the edge rule, and the factor that marks an edge as shallow
		static constexpr float xbr_diagonal_weight = 4.0f;
		static constexpr float xbr_shallow_ratio = 2.0f;
		// xBR sub-pixel coverage: samples per side inside one output pixel
		static constexpr int xbr_coverage_samples = 4;
		// the corner's edge lines in its own frame (u right, v down, the corner at 1,1): the 45-degree cut and the two
		// shallow ones, as a*u + b*v > c
		static constexpr float xbr_cut_45 = 1.5f;
		static constexpr float xbr_cut_shallow = 2.0f;
		static constexpr float xbr_shallow_slope = 2.0f;
	};

} // namespace hb::client
