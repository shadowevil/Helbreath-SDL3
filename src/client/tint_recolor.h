#pragma once

#include "renderer.h"

#include "shared/game/appearance.h"

#include <cstdint>
#include <span>
#include <vector>

namespace hb::client
{

	// Tint-mask recoloring (HB-0441): one frame of an RGBA atlas takes a new hue while keeping each pixel's own
	// brightness, so shading and highlights carry over. A same-sized mask frame, from its own mask atlas, says how
	// much: white = fully, black or transparent = untouched, grey = a blend. Without a mask every opaque pixel
	// recolors.
	namespace tint_recolor
	{
		// A resolved palette tint (HB-0569): luminance = `color` is the target hue; add = signed per-channel offsets
		// (-255..255) laid over the art, the 1999 item-colour model.
		struct tint_spec
		{
			hb::shared::game::tint_blend mode = hb::shared::game::tint_blend::luminance;
			std::int16_t r = 0;
			std::int16_t g = 0;
			std::int16_t b = 0;

			[[nodiscard]] constexpr bool operator==(const tint_spec&) const = default;
		};

		// An atlas on the CPU: tightly packed RGBA8, `atlas_width` pixels a row.
		struct atlas_view
		{
			std::span<const std::uint8_t> pixels;
			int atlas_width = 0;
			int atlas_height = 0;
		};

		// The frame `base` of `atlas` recolored by `tint` (luminance: toward its hue; add: channel offsets clamped to
		// 0..255 and scaled by the mask weight), masked by `mask` of `mask_atlas`
		// when it has a size, as a tightly packed base.width x base.height RGBA8 block. Alpha is the base's own.
		// Empty when either rect leaves its atlas or the mask's size differs from the base's.
		[[nodiscard]] std::vector<std::uint8_t> recolor_frame(const atlas_view& atlas, const rect& base,
		                                                      const atlas_view& mask_atlas, const rect& mask,
		                                                      const tint_spec& spec);

		// The luminance curve exponent that carries a frame's mean luminance `frame_luma` to the tint's own
		// (HB-0474): above 1 darkens, below 1 brightens, 1 keeps the art's brightness. Black and white stay fixed,
		// so shading keeps its order at both ends.
		[[nodiscard]] float luma_exponent(float frame_luma, const color& tint);

		// One pixel: `base` with the tint's hue and saturation at the base's luminance raised to `exponent`,
		// blended by `strength` (0..1). The W3C "color" blend (SetLum(tint, Lum(base)^exponent) with its gamut
		// clip); exponent 1 is the plain blend, which can never move brightness.
		[[nodiscard]] color recolor_pixel(const color& base, const color& tint, float strength, float exponent);
	}

} // namespace hb::client
