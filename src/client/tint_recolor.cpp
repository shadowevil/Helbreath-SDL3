#include "tint_recolor.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace hb::client::tint_recolor
{
	// The W3C compositing spec's luminance weights (its "color" blend mode), so a recolor matches what an art
	// tool's Color layer would show.
	static constexpr float luma_red = 0.3f;
	static constexpr float luma_green = 0.59f;
	static constexpr float luma_blue = 0.11f;
	static constexpr float channel_max = 255.0f;
	static constexpr int channel_byte_max = 255;
	static constexpr std::size_t rgba_bytes = 4;
	static constexpr std::size_t alpha_offset = 3;
	// The curve's exponent stays in [1/4, 4]: past that a near-black or near-white frame would crush to flat.
	static constexpr float min_luma_exponent = 0.25f;
	static constexpr float max_luma_exponent = 4.0f;
	// Lumas this close to 0 or 1 have no usable log; the curve is left flat there.
	static constexpr float luma_epsilon = 0.01f;

	struct rgb_float
	{
		float r = 0.0f;
		float g = 0.0f;
		float b = 0.0f;
	};

	static float luminance(const rgb_float& c)
	{
		return luma_red * c.r + luma_green * c.g + luma_blue * c.b;
	}

	// SetLum then ClipColor from the spec: shift `c` to luminance `target`, then pull it back into gamut
	// without moving its luminance again.
	static rgb_float with_luminance(const rgb_float& c, float target)
	{
		const float shift = target - luminance(c);
		rgb_float out{c.r + shift, c.g + shift, c.b + shift};
		const float lum = luminance(out);
		const float low = std::min({out.r, out.g, out.b});
		const float high = std::max({out.r, out.g, out.b});
		if (low < 0.0f)
		{
			const float span = lum - low;
			out = {lum + (out.r - lum) * lum / span, lum + (out.g - lum) * lum / span,
			       lum + (out.b - lum) * lum / span};
		}
		if (high > 1.0f)
		{
			const float span = high - lum;
			out = {lum + (out.r - lum) * (1.0f - lum) / span, lum + (out.g - lum) * (1.0f - lum) / span,
			       lum + (out.b - lum) * (1.0f - lum) / span};
		}
		return out;
	}

	static std::uint8_t to_channel(float value)
	{
		return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * channel_max));
	}

	float luma_exponent(float frame_luma, const color& tint)
	{
		const rgb_float t{tint.r / channel_max, tint.g / channel_max, tint.b / channel_max};
		const float from = std::clamp(frame_luma, luma_epsilon, 1.0f - luma_epsilon);
		const float to = std::clamp(luminance(t), luma_epsilon, 1.0f - luma_epsilon);
		return std::clamp(std::log(to) / std::log(from), min_luma_exponent, max_luma_exponent);
	}

	color recolor_pixel(const color& base, const color& tint, float strength, float exponent)
	{
		const rgb_float b{base.r / channel_max, base.g / channel_max, base.b / channel_max};
		const rgb_float t{tint.r / channel_max, tint.g / channel_max, tint.b / channel_max};
		const rgb_float toned = with_luminance(t, std::pow(luminance(b), exponent));
		const float s = std::clamp(strength, 0.0f, 1.0f);
		return color{to_channel(b.r + (toned.r - b.r) * s), to_channel(b.g + (toned.g - b.g) * s),
		             to_channel(b.b + (toned.b - b.b) * s), base.a};
	}

	static bool inside(const atlas_view& atlas, const rect& area)
	{
		return area.x >= 0 && area.y >= 0 && area.width > 0 && area.height > 0 &&
		       area.x + area.width <= atlas.atlas_width && area.y + area.height <= atlas.atlas_height &&
		       atlas.pixels.size() >= static_cast<std::size_t>(atlas.atlas_width) * atlas.atlas_height * rgba_bytes;
	}

	std::vector<std::uint8_t> recolor_frame(const atlas_view& atlas, const rect& base, const atlas_view& mask_atlas,
	                                        const rect& mask, const tint_spec& spec)
	{
		const bool add_mode = spec.mode == hb::shared::game::tint_blend::add;
		const color tint{static_cast<std::uint8_t>(std::clamp<int>(spec.r, 0, channel_byte_max)),
		                 static_cast<std::uint8_t>(std::clamp<int>(spec.g, 0, channel_byte_max)),
		                 static_cast<std::uint8_t>(std::clamp<int>(spec.b, 0, channel_byte_max))};
		const bool masked = mask.width > 0 || mask.height > 0;
		if (!inside(atlas, base) || (masked && (!inside(mask_atlas, mask) || mask.width != base.width ||
		                                        mask.height != base.height)))
		{
			return {};
		}
		std::vector<std::uint8_t> out(static_cast<std::size_t>(base.width) * base.height * rgba_bytes);
		const auto at = [](const atlas_view& source, int x, int y)
		{
			return (static_cast<std::size_t>(y) * source.atlas_width + x) * rgba_bytes;
		};
		// the mask's grey level times its coverage, times the art's own alpha; no mask = the alpha alone
		const auto strength_at = [&](int column, int row)
		{
			const std::size_t read = at(atlas, base.x + column, base.y + row);
			float strength = atlas.pixels[read + alpha_offset] > 0 ? 1.0f : 0.0f;
			if (masked)
			{
				const std::size_t m = at(mask_atlas, mask.x + column, mask.y + row);
				const std::span<const std::uint8_t> mp = mask_atlas.pixels;
				const rgb_float grey{mp[m] / channel_max, mp[m + 1] / channel_max, mp[m + 2] / channel_max};
				strength *= luminance(grey) * (mp[m + alpha_offset] / channel_max);
			}
			return strength;
		};
		if (add_mode)
		{
			// HB-0569: add/subtract offsets, weighted by the mask; alpha stays and transparent pixels are untouched
			const std::array<int, 3> offsets{spec.r, spec.g, spec.b};
			std::size_t put = 0;
			for (int row = 0; row < base.height; ++row)
			{
				for (int column = 0; column < base.width; ++column, put += rgba_bytes)
				{
					const std::size_t read = at(atlas, base.x + column, base.y + row);
					const float strength = strength_at(column, row);
					out[put + alpha_offset] = atlas.pixels[read + alpha_offset];
					if (atlas.pixels[read + alpha_offset] == 0)
					{
						out[put] = atlas.pixels[read];
						out[put + 1] = atlas.pixels[read + 1];
						out[put + 2] = atlas.pixels[read + 2];
						continue; // transparent pixels stay untouched
					}
					for (std::size_t channel = 0; channel < offsets.size(); ++channel)
					{
						const int moved = atlas.pixels[read + channel] +
						                  static_cast<int>(std::lround(static_cast<float>(offsets[channel]) * strength));
						out[put + channel] = static_cast<std::uint8_t>(std::clamp(moved, 0, channel_byte_max));
					}
				}
			}
			return out;
		}
		// HB-0474: the recolored area's mean luminance is mapped to the tint's, so a dark tint darkens as well
		float weighted_luma = 0.0f;
		float weight = 0.0f;
		for (int row = 0; row < base.height; ++row)
		{
			for (int column = 0; column < base.width; ++column)
			{
				const float strength = strength_at(column, row);
				const std::size_t read = at(atlas, base.x + column, base.y + row);
				const rgb_float b{atlas.pixels[read] / channel_max, atlas.pixels[read + 1] / channel_max,
				                  atlas.pixels[read + 2] / channel_max};
				weighted_luma += luminance(b) * strength;
				weight += strength;
			}
		}
		const float exponent = weight > 0.0f ? luma_exponent(weighted_luma / weight, tint) : 1.0f;
		std::size_t write = 0;
		for (int row = 0; row < base.height; ++row)
		{
			for (int column = 0; column < base.width; ++column, write += rgba_bytes)
			{
				const std::size_t read = at(atlas, base.x + column, base.y + row);
				const color pixel{atlas.pixels[read], atlas.pixels[read + 1], atlas.pixels[read + 2],
				                  atlas.pixels[read + alpha_offset]};
				const float strength = strength_at(column, row);
				const color made = strength > 0.0f ? recolor_pixel(pixel, tint, strength, exponent) : pixel;
				out[write] = made.r;
				out[write + 1] = made.g;
				out[write + 2] = made.b;
				out[write + alpha_offset] = made.a;
			}
		}
		return out;
	}

} // namespace hb::client::tint_recolor
