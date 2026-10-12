#include "tooltip_style.h"

#include "font.h"
#include "rich_text.h"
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
		static_cast<void>(ctx.fonts.at(font_face::general, body_height, ui_scale * stat_scale));
		static_cast<void>(ctx.fonts.at(font_face::general, body_height, ui_scale * desc_scale));
		return fonts{ctx.fonts.at(name_face, name_height, ui_scale * name_scale),
		             ctx.fonts.at(font_face::general, body_height, ui_scale * stat_scale),
		             ctx.fonts.at(font_face::general, body_height, ui_scale * desc_scale)};
	}

	int scaled_width(font& face, std::string_view text, float scale)
	{
		return static_cast<int>(std::lround(static_cast<float>(face.measure_text(text)) * scale));
	}

	namespace
	{
		constexpr int unwrapped = 1 << 20;          // a tooltip row is one line: never wrapped
		constexpr color no_shadow{0, 0, 0, 0};      // tooltip rows draw unshadowed
		constexpr double opaque_alpha = 1.0;

		[[nodiscard]] rich_text::block template_row(font& face, std::string_view text, float scale)
		{
			const rich_text::faces face_set{face, nullptr, nullptr, nullptr, scale};
			return rich_text::layout(rich_text::parse(text, {}, rich_text::all_syntax), face_set, unwrapped);
		}
	}

	int template_width(font& face, std::string_view text, float scale)
	{
		const rich_text::block laid = template_row(face, text, scale);
		return laid.rows.empty() ? 0 : laid.rows.front().width;
	}

	void draw_template(renderer& target, font& face, std::string_view text, int x, int y, float scale,
	                   const color& ink)
	{
		const rich_text::faces face_set{face, nullptr, nullptr, nullptr, scale};
		rich_text::draw(target, template_row(face, text, scale), face_set, x, unwrapped, static_cast<float>(y),
		                rich_text::align::left, ink, no_shadow, opaque_alpha);
	}

	int scaled_height(font& face, float scale)
	{
		return static_cast<int>(std::lround(static_cast<float>(face.get_line_height()) * scale));
	}

} // namespace hb::client::tooltip_style
