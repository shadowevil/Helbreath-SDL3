#include "pixel_art_upscaler.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace hb::client
{
	pixel_art_upscaler::pixel pixel_art_upscaler::grid::at(int x, int y) const
	{
		const int cx = std::clamp(x, 0, width - 1);
		const int cy = std::clamp(y, 0, height - 1);
		return pixels[static_cast<std::size_t>(cy) * width + cx];
	}

	pixel_art_upscaler::image pixel_art_upscaler::xbr_for(const resample_source& source, int dest_width,
	                                                      int dest_height)
	{
		if (source.atlas == nullptr || source.width <= 0 || source.height <= 0 ||
		    (dest_width <= source.width && dest_height <= source.height))
		{
			return {};
		}
		return to_image(xbr(read_frame(source), whole_factor(source, dest_width, dest_height)));
	}

#ifdef DEF_CLAUDE_TESTING
	pixel_art_upscaler::image pixel_art_upscaler::for_filter(const resample_source& source, int dest_width,
	                                                         int dest_height, enlarge_filter filter)
	{
		if (filter != enlarge_filter::scale_nx && filter != enlarge_filter::xbr)
		{
			return {};
		}
		if (source.atlas == nullptr || source.width <= 0 || source.height <= 0 ||
		    (dest_width <= source.width && dest_height <= source.height))
		{
			return {};
		}
		const grid frame = read_frame(source);
		const int factor = whole_factor(source, dest_width, dest_height);
		return to_image(filter == enlarge_filter::scale_nx ? scale_nx(frame, factor) : xbr(frame, factor));
	}
#endif

	pixel_art_upscaler::grid pixel_art_upscaler::read_frame(const resample_source& source)
	{
		constexpr int channels = 4;
		grid frame;
		frame.width = source.width;
		frame.height = source.height;
		frame.pixels.resize(static_cast<std::size_t>(source.width) * source.height);
		for (int y = 0; y < source.height; ++y)
		{
			const std::uint8_t* row =
				source.atlas + (static_cast<std::size_t>(source.y + y) * source.atlas_width + source.x) * channels;
			for (int x = 0; x < source.width; ++x, row += channels)
			{
				pixel packed = 0;
				for (int c = 0; c < channels; ++c)
				{
					packed |= static_cast<pixel>(row[c]) << (channel_bits * c);
				}
				frame.pixels[static_cast<std::size_t>(y) * source.width + x] = packed;
			}
		}
		return frame;
	}

	pixel_art_upscaler::image pixel_art_upscaler::to_image(const grid& frame)
	{
		constexpr int channels = 4;
		image out;
		out.width = frame.width;
		out.height = frame.height;
		out.rgba.resize(frame.pixels.size() * channels);
		for (std::size_t i = 0; i < frame.pixels.size(); ++i)
		{
			const pixel p = frame.pixels[i];
			for (int c = 0; c < channels; ++c)
			{
				out.rgba[i * channels + static_cast<std::size_t>(c)] =
					static_cast<std::uint8_t>((p >> (channel_bits * c)) & channel_mask);
			}
		}
		return out;
	}

	int pixel_art_upscaler::whole_factor(const resample_source& source, int dest_width, int dest_height)
	{
		const double across = static_cast<double>(dest_width) / static_cast<double>(source.width);
		const double down = static_cast<double>(dest_height) / static_cast<double>(source.height);
		const int needed = static_cast<int>(std::ceil(std::max(across, down)));
		return std::clamp(needed, min_factor, max_factor);
	}

	//-----------------------------------------------------------------------------
	// colour comparison
	//-----------------------------------------------------------------------------

	float pixel_art_upscaler::channel(pixel p, int index)
	{
		return static_cast<float>((p >> (channel_bits * index)) & channel_mask);
	}

	std::array<float, 3> pixel_art_upscaler::yuv_delta(pixel a, pixel b)
	{
		const float dr = channel(a, 0) - channel(b, 0);
		const float dg = channel(a, 1) - channel(b, 1);
		const float db = channel(a, 2) - channel(b, 2);
		return {luma_from_r * dr + luma_from_g * dg + luma_from_b * db,
		        u_from_r * dr + u_from_g * dg + u_from_b * db,
		        v_from_r * dr + v_from_g * dg + v_from_b * db};
	}

	float pixel_art_upscaler::distance(pixel a, pixel b)
	{
		const std::array<float, 3> yuv = yuv_delta(a, b);
		const float da = channel(a, 3) - channel(b, 3);
		return luma_weight * (std::fabs(yuv[0]) + std::fabs(da)) + u_weight * std::fabs(yuv[1]) +
		       v_weight * std::fabs(yuv[2]);
	}

	bool pixel_art_upscaler::similar(pixel a, pixel b)
	{
		const bool a_clear = ((a >> (channel_bits * 3)) & channel_mask) < alpha_visible;
		const bool b_clear = ((b >> (channel_bits * 3)) & channel_mask) < alpha_visible;
		if (a_clear || b_clear)
		{
			return a_clear == b_clear;
		}
		const std::array<float, 3> yuv = yuv_delta(a, b);
		return std::fabs(yuv[0]) <= luma_limit && std::fabs(yuv[1]) <= u_limit && std::fabs(yuv[2]) <= v_limit;
	}

	pixel_art_upscaler::pixel pixel_art_upscaler::blend(pixel from, pixel toward, float amount)
	{
		// premultiplied, so a transparent end contributes no colour
		const float from_a = channel(from, 3);
		const float toward_a = channel(toward, 3);
		const float a = from_a + (toward_a - from_a) * amount;
		if (a < round_bias)
		{
			return 0;
		}
		pixel out = static_cast<pixel>(a + round_bias) << (channel_bits * 3);
		for (int c = 0; c < 3; ++c)
		{
			const float from_premul = channel(from, c) * from_a;
			const float premul = from_premul + (channel(toward, c) * toward_a - from_premul) * amount;
			const float straight = std::clamp(premul / a, 0.0f, channel_full);
			out |= static_cast<pixel>(straight + round_bias) << (channel_bits * c);
		}
		return out;
	}

	std::array<int, 2> pixel_art_upscaler::turn(int dx, int dy, int turns)
	{
		// a quarter turn takes the bottom-right corner to the bottom-left, then the top-left, then the top-right
		for (int i = 0; i < turns; ++i)
		{
			const int old_dx = dx;
			dx = -dy;
			dy = old_dx;
		}
		return {dx, dy};
	}

#ifdef DEF_CLAUDE_TESTING
	//-----------------------------------------------------------------------------
	// the EPX family
	//-----------------------------------------------------------------------------

	pixel_art_upscaler::grid pixel_art_upscaler::scale_nx(const grid& frame, int needed)
	{
		// the smallest 2^twos * 3^threes at or above the need; fewer passes break a tie
		int best_twos = 1;
		int best_threes = 0;
		int best_product = max_factor * max_factor;
		for (int threes = 0, power3 = 1; power3 <= max_factor; ++threes, power3 *= 3)
		{
			for (int twos = 0, product = power3; ; ++twos, product *= 2)
			{
				if (product >= needed)
				{
					if (product < best_product || (product == best_product && twos + threes < best_twos + best_threes))
					{
						best_product = product;
						best_twos = twos;
						best_threes = threes;
					}
					break;
				}
			}
		}
		grid out = frame;
		for (int i = 0; i < best_threes; ++i)
		{
			out = scale3x(out);
		}
		for (int i = 0; i < best_twos; ++i)
		{
			out = scale2x(out);
		}
		return out;
	}

	pixel_art_upscaler::grid pixel_art_upscaler::scale2x(const grid& frame)
	{
		constexpr int factor = 2;
		grid out;
		out.width = frame.width * factor;
		out.height = frame.height * factor;
		out.pixels.resize(static_cast<std::size_t>(out.width) * out.height);
		for (int y = 0; y < frame.height; ++y)
		{
			for (int x = 0; x < frame.width; ++x)
			{
				// P with its four edge neighbours: A above, B right, C left, D below
				const pixel p = frame.at(x, y);
				const pixel a = frame.at(x, y - 1);
				const pixel b = frame.at(x + 1, y);
				const pixel c = frame.at(x - 1, y);
				const pixel d = frame.at(x, y + 1);
				const std::size_t top = static_cast<std::size_t>(y * factor) * out.width + x * factor;
				const std::size_t bottom = top + static_cast<std::size_t>(out.width);
				out.pixels[top] = similar(c, a) && !similar(c, d) && !similar(a, b) ? a : p;
				out.pixels[top + 1] = similar(a, b) && !similar(a, c) && !similar(b, d) ? b : p;
				out.pixels[bottom] = similar(d, c) && !similar(d, b) && !similar(c, a) ? c : p;
				out.pixels[bottom + 1] = similar(b, d) && !similar(b, a) && !similar(d, c) ? d : p;
			}
		}
		return out;
	}

	pixel_art_upscaler::grid pixel_art_upscaler::scale3x(const grid& frame)
	{
		constexpr int factor = 3;
		grid out;
		out.width = frame.width * factor;
		out.height = frame.height * factor;
		out.pixels.resize(static_cast<std::size_t>(out.width) * out.height);
		for (int y = 0; y < frame.height; ++y)
		{
			for (int x = 0; x < frame.width; ++x)
			{
				// the 3x3 block around E: A B C / D E F / G H I
				const pixel a = frame.at(x - 1, y - 1);
				const pixel b = frame.at(x, y - 1);
				const pixel c = frame.at(x + 1, y - 1);
				const pixel d = frame.at(x - 1, y);
				const pixel e = frame.at(x, y);
				const pixel f = frame.at(x + 1, y);
				const pixel g = frame.at(x - 1, y + 1);
				const pixel h = frame.at(x, y + 1);
				const pixel i = frame.at(x + 1, y + 1);
				const bool db = similar(d, b) && !similar(d, h) && !similar(b, f); // the top-left corner closes
				const bool bf = similar(b, f) && !similar(b, d) && !similar(f, h); // the top-right
				const bool dh = similar(d, h) && !similar(d, b) && !similar(h, f); // the bottom-left
				const bool hf = similar(h, f) && !similar(h, d) && !similar(f, b); // the bottom-right
				const std::array<pixel, 9> block{
					db ? d : e,
					(db && !similar(e, c)) || (bf && !similar(e, a)) ? b : e,
					bf ? f : e,
					(db && !similar(e, g)) || (dh && !similar(e, a)) ? d : e,
					e,
					(bf && !similar(e, i)) || (hf && !similar(e, c)) ? f : e,
					dh ? d : e,
					(dh && !similar(e, i)) || (hf && !similar(e, g)) ? h : e,
					hf ? f : e};
				for (int row = 0; row < factor; ++row)
				{
					const std::size_t at = static_cast<std::size_t>(y * factor + row) * out.width + x * factor;
					for (int column = 0; column < factor; ++column)
					{
						out.pixels[at + static_cast<std::size_t>(column)] =
							block[static_cast<std::size_t>(row * factor + column)];
					}
				}
			}
		}
		return out;
	}

#endif // DEF_CLAUDE_TESTING

	//-----------------------------------------------------------------------------
	// xBR
	//-----------------------------------------------------------------------------

	pixel_art_upscaler::corner_edge pixel_art_upscaler::xbr_corner(const grid& frame, int x, int y, int turns)
	{
		// the bottom-right corner's neighbourhood, turned to the corner tested:
		//      .  B  C
		//   D  E  F  F4
		//   G  H  I  I4
		//      H5 I5
		const auto neighbour = [&](int dx, int dy)
		{
			const std::array<int, 2> d = turn(dx, dy, turns);
			return frame.at(x + d[0], y + d[1]);
		};
		const pixel e = neighbour(0, 0);
		const pixel f = neighbour(1, 0);
		const pixel h = neighbour(0, 1);
		corner_edge edge;
		if (similar(e, f) || similar(e, h))
		{
			return edge; // the corner continues a neighbour: nothing to cut
		}
		const pixel i = neighbour(1, 1);
		const pixel d = neighbour(-1, 0);
		const pixel b = neighbour(0, -1);
		const pixel c = neighbour(1, -1);
		const pixel g = neighbour(-1, 1);
		// the two diagonals' total contrast: an edge runs along the smoother one (F-H) when it beats the other (E-I)
		const pixel f4 = neighbour(2, 0);
		const pixel i4 = neighbour(2, 1);
		const pixel h5 = neighbour(0, 2);
		const pixel i5 = neighbour(1, 2);
		const float along = distance(e, c) + distance(e, g) + distance(i, f4) + distance(i, h5) +
		                    xbr_diagonal_weight * distance(h, f);
		const float across = distance(h, d) + distance(h, i5) + distance(f, i4) + distance(f, b) +
		                     xbr_diagonal_weight * distance(e, i);
		if (!(along < across))
		{
			return edge;
		}
		edge.active = true;
		edge.toward = distance(e, f) <= distance(e, h) ? f : h;
		const float flat = distance(f, g);  // small when the edge runs out toward G (flatter)
		const float steep = distance(h, c); // small when it runs up toward C (steeper)
		edge.shallow_left = flat * xbr_shallow_ratio <= steep && !similar(e, g) && !similar(d, g);
		edge.shallow_up = flat >= steep * xbr_shallow_ratio && !similar(e, c) && !similar(b, c);
		return edge;
	}

	float pixel_art_upscaler::xbr_coverage(float left, float top, float size, int turns, const corner_edge& edge)
	{
		// sample the sub-pixel on a small grid; each sample turned back into the bottom-right corner's frame
		constexpr float half = 0.5f;
		int inside = 0;
		for (int sy = 0; sy < xbr_coverage_samples; ++sy)
		{
			for (int sx = 0; sx < xbr_coverage_samples; ++sx)
			{
				float cx = left + (static_cast<float>(sx) + half) * size / xbr_coverage_samples - half;
				float cy = top + (static_cast<float>(sy) + half) * size / xbr_coverage_samples - half;
				for (int i = 0; i < turns; ++i)
				{
					const float old_cx = cx; // the inverse of turn(): (x, y) -> (y, -x)
					cx = cy;
					cy = -old_cx;
				}
				const float u = cx + half;
				const float v = cy + half;
				const bool cut = u + v > xbr_cut_45 ||
				                 (edge.shallow_left && u + xbr_shallow_slope * v > xbr_cut_shallow) ||
				                 (edge.shallow_up && xbr_shallow_slope * u + v > xbr_cut_shallow);
				inside += cut ? 1 : 0;
			}
		}
		return static_cast<float>(inside) / static_cast<float>(xbr_coverage_samples * xbr_coverage_samples);
	}

	pixel_art_upscaler::grid pixel_art_upscaler::xbr(const grid& frame, int factor)
	{
		grid out;
		out.width = frame.width * factor;
		out.height = frame.height * factor;
		out.pixels.resize(static_cast<std::size_t>(out.width) * out.height);
		const float size = 1.0f / static_cast<float>(factor);
		for (int y = 0; y < frame.height; ++y)
		{
			for (int x = 0; x < frame.width; ++x)
			{
				std::array<corner_edge, corner_count> edges{};
				bool any = false;
				for (int turns = 0; turns < corner_count; ++turns)
				{
					edges[static_cast<std::size_t>(turns)] = xbr_corner(frame, x, y, turns);
					any = any || edges[static_cast<std::size_t>(turns)].active;
				}
				const pixel e = frame.at(x, y);
				for (int sy = 0; sy < factor; ++sy)
				{
					const std::size_t row = static_cast<std::size_t>(y * factor + sy) * out.width;
					for (int sx = 0; sx < factor; ++sx)
					{
						pixel colour = e;
						for (int turns = 0; any && turns < corner_count; ++turns)
						{
							const corner_edge& edge = edges[static_cast<std::size_t>(turns)];
							if (!edge.active)
							{
								continue;
							}
							const float covered = xbr_coverage(static_cast<float>(sx) * size,
							                                   static_cast<float>(sy) * size, size, turns, edge);
							if (covered > 0.0f)
							{
								colour = blend(colour, edge.toward, covered);
							}
						}
						out.pixels[row + static_cast<std::size_t>(x * factor + sx)] = colour;
					}
				}
			}
		}
		return out;
	}

} // namespace hb::client
