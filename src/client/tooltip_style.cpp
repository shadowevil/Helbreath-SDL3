#include "tooltip_style.h"

#include "font.h"
#include "screen.h" // screen_context

#include <cmath>

namespace hb::client::tooltip_style
{

	fonts bind_fonts(screen_context& ctx, float ui_scale, font_face name_face, float name_scale,
	                 float stat_scale, float desc_scale)
	{
		const float name_height = ctx.font_bold.get_pixel_height();
		const float body_height = ctx.font_regular.get_pixel_height();
		// pass one: bake anything missing, so pass two is all hits and no lookup can evict a reference
		// pass two already handed out (see the note in tooltip_style.h)
		static_cast<void>(ctx.fonts.at(name_face, name_height, ui_scale * name_scale));
		static_cast<void>(ctx.fonts.at(font_face::body, body_height, ui_scale * stat_scale));
		static_cast<void>(ctx.fonts.at(font_face::body, body_height, ui_scale * desc_scale));
		return fonts{ctx.fonts.at(name_face, name_height, ui_scale * name_scale),
		             ctx.fonts.at(font_face::body, body_height, ui_scale * stat_scale),
		             ctx.fonts.at(font_face::body, body_height, ui_scale * desc_scale)};
	}

	int scaled_width(font& face, std::string_view text, float scale)
	{
		return static_cast<int>(std::lround(static_cast<float>(face.measure_text(text)) * scale));
	}

	int scaled_height(font& face, float scale)
	{
		return static_cast<int>(std::lround(static_cast<float>(face.get_line_height()) * scale));
	}

} // namespace hb::client::tooltip_style
