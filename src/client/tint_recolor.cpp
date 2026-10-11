#include "tint_recolor.h"

#include <algorithm>
#include <cmath>

namespace hb::client::tint_recolor
{
	// The W3C compositing spec's luminance weights (its "color" blend mode), so a recolor matches what an art
	// tool's Color layer would show.
	static constexpr float luma_red = 0.3f;
	static constexpr float luma_green = 0.59f;
	static constexpr float luma_blue = 0.11f;
	static constexpr float channel_max = 255.0f;
	static constexpr std::size_t rgba_bytes = 4;
	static constexpr std::size_t alpha_offset = 3;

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

	color recolor_pixel(const color& base, const color& tint, float strength)
	{
		const rgb_float b{base.r / channel_max, base.g / channel_max, base.b / channel_max};
		const rgb_float t{tint.r / channel_max, tint.g / channel_max, tint.b / channel_max};
		const rgb_float toned = with_luminance(t, luminance(b));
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
	                                        const rect& mask, const color& tint)
	{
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
		std::size_t write = 0;
		for (int row = 0; row < base.height; ++row)
		{
			for (int column = 0; column < base.width; ++column, write += rgba_bytes)
			{
				const std::size_t read = at(atlas, base.x + column, base.y + row);
				const color pixel{atlas.pixels[read], atlas.pixels[read + 1], atlas.pixels[read + 2],
				                  atlas.pixels[read + alpha_offset]};
				// the mask's grey level times its coverage; no mask = every pixel fully (a transparent one stays so)
				float strength = 1.0f;
				if (masked)
				{
					const std::size_t m = at(mask_atlas, mask.x + column, mask.y + row);
					const std::span<const std::uint8_t> mp = mask_atlas.pixels;
					const rgb_float grey{mp[m] / channel_max, mp[m + 1] / channel_max, mp[m + 2] / channel_max};
					strength = luminance(grey) * (mp[m + alpha_offset] / channel_max);
				}
				const color made = strength > 0.0f ? recolor_pixel(pixel, tint, strength) : pixel;
				out[write] = made.r;
				out[write + 1] = made.g;
				out[write + 2] = made.b;
				out[write + alpha_offset] = made.a;
			}
		}
		return out;
	}

} // namespace hb::client::tint_recolor
