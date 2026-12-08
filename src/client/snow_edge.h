#pragma once

#include "snow_core.h"
#include "snow_look.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

namespace hb::client::snow_edge
{
	// HB-0905: one rule for every snow edge (snow.md sect. 4, user 2026-12-08: "This effectively breaks up the edge of the
	// object - this logic can be moved to all aspects"): wherever snow meets something, the boundary is a small soft
	// volume, never a painted line. A port of snow_layer.js putSnow and edgeStrip, shared by the cap overhangs and raised
	// tops (snow_caps) and the drift mounds at object bases (snow_bases). Keep the constants in step with the painter.

	inline constexpr double shade_tone = 0.76;   // CAP_SHADE_TONE: the tone a full shade reads at
	inline constexpr double shade_blue = 0.75;   // CAP_SHADE_BLUE: how far a full shade leans to the shadow colour
	inline constexpr double tone_max = 1.04;     // CAP_TONE_MAX
	inline constexpr double min_span = 0.5;      // EDGE_MIN_SPAN
	inline constexpr double top_share = 0.35;    // EDGE_TOP_SHARE: the upper 35 % faces the sky
	inline constexpr double top_tone = 1.02;     // EDGE_TOP_TONE
	inline constexpr double face_drop = 0.14;    // EDGE_FACE_DROP: edge_shade 1 = the face's lower end at 86 %
	inline constexpr double contact_px = 2.0;    // EDGE_CONTACT_PX
	inline constexpr double contact_tone = 0.45; // EDGE_CONTACT_TONE
	inline constexpr double contact_alpha = 0.6; // EDGE_CONTACT_ALPHA
	inline constexpr double rounding = 0.5;      // Math.round
	inline constexpr double channel_max = 255.0;
	inline constexpr std::size_t rgba_bytes = 4;
	inline constexpr std::size_t alpha_channel = 3;
	inline constexpr std::ptrdiff_t no_px = -1;  // an at / contact sampler's "no px here"

	[[nodiscard]] inline std::uint8_t to_channel(double value)
	{
		return static_cast<std::uint8_t>(std::clamp(std::lround(value), 0L, static_cast<long>(channel_max)));
	}

	// putSnow's colours at a share of the look's tint (caps 0.45, the base mound 1), plus the contact line's
	struct palette
	{
		std::array<double, 3> lit{};
		std::array<double, 3> shade{};
		std::array<double, 3> contact{};
	};

	[[nodiscard]] inline palette palette_of(const snow_tint& tint, double tint_share)
	{
		palette out{};
		for (std::size_t c = 0; c < out.lit.size(); ++c)
		{
			out.lit[c] = snow_white_rgb[c] + (tint.snow[c] - snow_white_rgb[c]) * tint_share;
			out.shade[c] = snow_grey_rgb[c] + (tint.shadow[c] - snow_grey_rgb[c]) * tint_share;
			out.contact[c] = tint.shadow[c] * contact_tone;
		}
		return out;
	}

	// the shared edge sliders as edgeStrip reads them (snow_layer.js edgeParams)
	struct style
	{
		double face = 1.0;      // the face's lower-end tone
		double wave = 0.0;      // crest waviness
		double height = 0.0;    // crest height scale
		double contact = 0.0;   // contact shadow strength
		int contact_count = 0;  // contact line px
	};

	[[nodiscard]] inline style style_of(const snow_look& look)
	{
		style out{};
		out.face = 1.0 - look.edge_shade * face_drop;
		out.wave = look.edge_wave;
		out.height = look.edge_height;
		out.contact = look.edge_contact;
		out.contact_count = static_cast<int>(std::floor(contact_px * look.edge_height + rounding));
		return out;
	}

	// one px of snow at tone k (below 1 leans blue toward the shade colour) and alpha 0..1 (snow_layer.js putSnow)
	inline void put_snow(std::uint8_t* px, const palette& colours, double k, double alpha)
	{
		const double blue = snow_core::clamp01((1.0 - k) / (1.0 - shade_tone)) * shade_blue;
		const double kk = std::min(tone_max, k);
		for (std::size_t c = 0; c < colours.lit.size(); ++c)
		{
			px[c] = to_channel((colours.lit[c] + (colours.shade[c] - colours.lit[c]) * blue) * kk);
		}
		px[alpha_channel] = to_channel(alpha * channel_max);
	}

	// where a strip grows from its anchor: up (a drift mound) or hanging down (an overhang); its contact line sits past the
	// free end, above for up and below for down
	enum class direction
	{
		up,
		down,
	};

	struct strip
	{
		int x = 0;          // the column
		double ylo = 0.0;   // top, fractional
		double yhi = 0.0;   // bottom, fractional
		direction way = direction::up;
		int foot = 0;       // px of feathered foot past yhi
		bool lit = false;   // no face falloff (a raised top)
		double strength = 1.0; // the contact line's scale
	};

	// One column of `out` (RGBA) from ylo to yhi (snow_layer.js edgeStrip): the sky-facing upper share lit, the face below
	// falling off toward the style's face tone, both ends anti-aliased, an optional feathered foot, then the contact line.
	// at(x, y) and contact_at(y) give a px index into out, or no_px; base(y) scales the tone (the art's own shade).
	template <typename at_fn, typename base_fn, typename contact_fn>
	void draw(std::span<std::uint8_t> out, const palette& colours, const style& edge, const strip& s, at_fn&& at,
	          base_fn&& base, contact_fn&& contact_at)
	{
		const double span = std::max(min_span, s.yhi - s.ylo);
		const auto y0 = static_cast<int>(std::floor(s.ylo));
		const int y1 = static_cast<int>(std::ceil(s.yhi)) - 1;
		for (int yy = y0; yy <= y1 + s.foot; ++yy)
		{
			const std::ptrdiff_t q = at(s.x, yy);
			if (q < 0)
			{
				continue;
			}
			const double alpha = yy > y1 ? 1.0 - static_cast<double>(yy - y1) / (s.foot + 1)
			                             : std::min(snow_core::clamp01(yy + 1 - s.ylo), snow_core::clamp01(s.yhi - yy));
			if (alpha <= 0.0)
			{
				continue;
			}
			const double t = snow_core::clamp01((yy + rounding - s.ylo) / span);
			const double tone = s.lit || t < top_share
				? top_tone
				: top_tone + (edge.face - top_tone) * snow_core::ease((t - top_share) / (1.0 - top_share));
			put_snow(out.data() + static_cast<std::size_t>(q) * rgba_bytes, colours, tone * base(yy), alpha);
		}
		for (int j = 0; j < edge.contact_count; ++j)
		{
			const std::ptrdiff_t q = contact_at(s.way == direction::up ? y0 - 1 - j : y1 + 1 + j);
			if (q < 0)
			{
				break;
			}
			std::uint8_t* px = out.data() + static_cast<std::size_t>(q) * rgba_bytes;
			if (px[alpha_channel] != 0)
			{
				continue;
			}
			for (std::size_t c = 0; c < colours.contact.size(); ++c)
			{
				px[c] = to_channel(colours.contact[c]);
			}
			px[alpha_channel] = to_channel(channel_max * edge.contact * contact_alpha * s.strength
			                               * (1.0 - static_cast<double>(j) / edge.contact_count));
		}
	}
}
