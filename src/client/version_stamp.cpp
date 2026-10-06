#include "version_stamp.h"

#include "font.h"
#include "font_cache.h"
#include "lang.h"
#include "screen.h" // screen_context

#include "shared/util/version.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <string>

namespace hb::client
{
	namespace
	{
		// the colour at the stamp's opacity (the alpha channel carries it)
		color at_stamp_opacity(const color& base)
		{
			return color{base.r, base.g, base.b,
			             static_cast<std::uint8_t>(static_cast<float>(base.a) * version_stamp_opacity + 0.5f)};
		}
	}

	void draw_version_stamp(renderer& target, screen_context& ctx)
	{
		// formatted once (lang.json is loaded at boot, before any screen draws the stamp)
		static const std::string_view release = hb::shared::version_string(hb::shared::component::client);
		static const std::string line = std::vformat(lang::get("menu.version_stamp"), std::make_format_args(release));
		const color ink = at_stamp_opacity(version_stamp_ink);
		const color shadow = at_stamp_opacity(version_stamp_shadow);

		int out_w = 0;
		int out_h = 0;
		target.get_output_size(out_w, out_h);
		const float pixel_scale = target.logical_scale();
		// HB-0352: the size in OUTPUT pixels, rounded UP to a whole pixel, rasterised at exactly that size (the
		// cache's device scale divided back out) and drawn 1:1 - a fractional size scaled to the window was the chop
		const float output_height =
			std::ceil(ctx.font_general.get_pixel_height() * version_stamp_size_ratio * pixel_scale);
		const float device_scale = std::max(ctx.fonts.device_scale(), version_stamp_min_scale);
		font& face = ctx.fonts.at(font_face::general, output_height, 1.0f / device_scale);
		// whole output pixels: the margin and the shadow step follow the window, rounded, never fractional
		const int margin = static_cast<int>(std::lround(static_cast<float>(version_stamp_margin) * pixel_scale));
		const int shadow_step = std::max(1, static_cast<int>(std::lround(pixel_scale)));
		const int x = margin;
		const int y = out_h - margin - face.line_height_pixels();

		target.begin_overlay();
		for (const auto& [shadow_dx, shadow_dy] : version_stamp_shadow_offsets)
		{
			face.draw_text_pixels(target, line, x + shadow_dx * shadow_step, y + shadow_dy * shadow_step, shadow);
		}
		face.draw_text_pixels(target, line, x, y, ink);
		target.end_overlay();
	}

} // namespace hb::client
