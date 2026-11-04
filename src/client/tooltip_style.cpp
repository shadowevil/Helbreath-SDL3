#include "tooltip_style.h"

#include "ui_math.h" // round_px
#include "content_box.h" // the rounded backing and border at the tooltip radius
#include "font.h"
#include "rich_text.h"
#include "screen.h" // screen_context
#include "ui_text_memo.h" // the stat rows, laid out once per bake

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>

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

	item_fonts bind_item_fonts(screen_context& ctx, float ui_scale)
	{
		const float name_height = ctx.font_bold.get_pixel_height();
		const float body_height = ctx.font_regular.get_pixel_height();
		const float name_density = ui_scale * item_name_scale;
		const float stat_density = ui_scale * item_stat_scale;
		const float desc_density = ui_scale * item_desc_scale;
		// pass one bakes anything missing, so pass two is all hits and hands out no reference that can be evicted
		static_cast<void>(ctx.fonts.at(font_face::general_bold, name_height, name_density));
		static_cast<void>(ctx.fonts.at(font_face::general, body_height, stat_density));
		static_cast<void>(ctx.fonts.at(font_face::general_bold, body_height, stat_density));
		static_cast<void>(ctx.fonts.at(font_face::general, body_height, desc_density));
		static_cast<void>(ctx.fonts.at(font_face::icons, body_height, stat_density));
		return item_fonts{ctx.fonts.at(font_face::general_bold, name_height, name_density),
		                  ctx.fonts.at(font_face::general, body_height, stat_density),
		                  ctx.fonts.at(font_face::general_bold, body_height, stat_density),
		                  ctx.fonts.at(font_face::general, body_height, desc_density),
		                  ctx.fonts.at(font_face::icons, body_height, stat_density)};
	}

	void draw_box(renderer& target, const rect& box, int band_height)
	{
		fill_rounded_rect(target, box, ui_corner_radius_tooltip, ui_colors::tooltip_fill);
		if (band_height > 0)
		{
			target.push_clip(rect{box.x, box.y, box.width, band_height});
			fill_rounded_rect(target, box, ui_corner_radius_tooltip, ui_colors::tooltip_band);
			target.pop_clip();
			if (band_height < box.height)
			{
				target.fill_rect(rect{box.x, box.y + band_height - band_rule_thickness, box.width, band_rule_thickness},
				                 ui_colors::tooltip_border);
			}
		}
		stroke_rounded_rect(target, box, ui_corner_radius_tooltip, ui_colors::tooltip_border);
	}

	void draw_divider(renderer& target, int x, int y, int width)
	{
		target.fill_rect(rect{x, y, width, divider_thickness}, ui_colors::tooltip_divider);
	}

	int scaled_width(font& face, std::string_view text, float scale)
	{
		return round_px(static_cast<float>(face.measure_text(text)) * scale);
	}

	namespace
	{
		constexpr double opaque_alpha = 1.0;
		constexpr std::size_t template_cache_cap = 256; // laid rows kept; past this the memo starts over

		// One stat row laid out once per (face bake, scale, text): a hovered tooltip redraws the same rows every
		// frame, and its width pass and its draw share the one layout.
		[[nodiscard]] const rich_text::block& template_row(font& face, std::string_view text, float scale)
		{
			static text_memo<rich_text::block> laid_rows{template_cache_cap};
			return laid_rows.get(face, std::bit_cast<std::int32_t>(scale), text, [&]
			{
				const rich_text::faces face_set{face, nullptr, nullptr, nullptr, scale};
				return rich_text::layout(rich_text::parse(text, {}, rich_text::all_syntax), face_set,
				                         rich_text::unwrapped_width);
			});
		}
	}

	int template_width(font& face, std::string_view text, float scale)
	{
		const rich_text::block& laid = template_row(face, text, scale);
		return laid.rows.empty() ? 0 : laid.rows.front().width;
	}

	void draw_template(renderer& target, font& face, std::string_view text, int x, int y, float scale,
	                   const color& ink)
	{
		const rich_text::faces face_set{face, nullptr, nullptr, nullptr, scale};
		rich_text::draw(target, template_row(face, text, scale), face_set, x, rich_text::unwrapped_width,
		                static_cast<float>(y), rich_text::align::left, ink, ui_colors::no_shadow, opaque_alpha);
	}

	int scaled_height(font& face, float scale)
	{
		return round_px(static_cast<float>(face.get_line_height()) * scale);
	}

	anchor_point cursor_anchor(screen_context& ctx, float overlay_scale, int width, int height, int view_height,
	                           int held_room)
	{
		// the cursor art is unscaled by the UI, hence the divide; a held sprite is centred on the cursor, so it needs its
		// half-size clearance on every side
		const int art_w = static_cast<int>(std::lround(static_cast<float>(ctx.cursor_art_width) / overlay_scale));
		const int art_h = static_cast<int>(std::lround(static_cast<float>(ctx.cursor_art_height) / overlay_scale));
		const int right_clear = std::max(art_w, held_room) + cursor_art_gap;
		const int down_clear = std::max(art_h, held_room) + cursor_art_gap;
		const int back_clear = held_room + cursor_art_gap; // up / left of the tip: no cursor art there
		const overlay_bounds x_range = cursor_overlay_bounds(overlay_scale, ctx.mouse_x, width, ctx.target.ui_width());
		const overlay_bounds y_range = cursor_overlay_bounds(overlay_scale, ctx.mouse_y, height, view_height);
		int box_x = ctx.mouse_x + right_clear;
		int box_y = ctx.mouse_y + down_clear;
		if (box_x > x_range.high)
		{
			box_x = ctx.mouse_x - width - back_clear;
		}
		if (box_y > y_range.high)
		{
			box_y = ctx.mouse_y - height - back_clear;
		}
		return anchor_point{std::clamp(box_x, x_range.low, x_range.high), std::clamp(box_y, y_range.low, y_range.high)};
	}

	namespace
	{
		// a layout metric at the owner's layout_scale (1.0 = the shared look)
		[[nodiscard]] int layout_px(int base, float layout_scale)
		{
			return static_cast<int>(std::lround(static_cast<float>(base) * layout_scale));
		}

		// the gap, rule and gap that set a section off from the one above it
		[[nodiscard]] int divided_gap_at(float layout_scale)
		{
			return 2 * layout_px(section_gap, layout_scale) + divider_thickness;
		}

		[[nodiscard]] bool has_stats(const sections& content)
		{
			return std::any_of(content.stats.begin(), content.stats.end(),
			                   [](const stat_line& line) { return !line.text.empty(); });
		}
	}

	rect measure_sections(const section_faces& faces, const sections& content, float layout_scale)
	{
		const bool named = !content.name.empty();
		const bool stats = has_stats(content);
		const bool described = !content.desc.rows.empty();
		const bool footed = content.footer_height > 0;
		if (!named && !stats && !described && !footed)
		{
			return {};
		}
		const int stat_h = scaled_height(faces.stat, faces.stat_scale);
		const int pad_x_px = layout_px(pad_x, layout_scale);
		const int pad_y_px = layout_px(pad_y, layout_scale);
		const int gap_px = layout_px(section_gap, layout_scale);
		const int divided_gap = divided_gap_at(layout_scale);
		int content_w = named ? scaled_width(faces.name, content.name, faces.name_scale) : 0;
		int box_h = pad_y_px;
		if (named)
		{
			box_h += scaled_height(faces.name, faces.name_scale);
		}
		if (stats)
		{
			box_h += named ? gap_px : 0;
			for (const stat_line& line : content.stats)
			{
				if (!line.text.empty())
				{
					const int value_w = line.value.empty() ? 0 : layout_px(stat_gap, layout_scale) + template_width(faces.stat, line.value, faces.stat_scale);
					content_w = std::max(content_w, template_width(faces.stat, line.text, faces.stat_scale) + value_w);
					box_h += stat_h;
				}
			}
		}
		for (const rich_text::row& line : content.desc.rows)
		{
			content_w = std::max(content_w, line.width);
		}
		if (described)
		{
			box_h += divided_gap + content.desc.height;
		}
		if (footed)
		{
			// a divided footer, or a bare one with nothing above it to set it off from
			box_h += (named || stats || described ? divided_gap : 0) + content.footer_height;
			content_w = std::max(content_w, content.footer_width);
		}
		box_h += pad_y_px;
		return rect{0, 0, std::min(content_w, layout_px(max_content_width, layout_scale)) + 2 * pad_x_px, box_h};
	}

	int draw_sections(renderer& target, const section_faces& faces, const sections& content, const rect& box,
	                  float layout_scale)
	{
		draw_box(target, box);
		const int pad_x_px = layout_px(pad_x, layout_scale);
		const int gap_px = layout_px(section_gap, layout_scale);
		const int text_x = box.x + pad_x_px;
		const int divider_w = box.width - 2 * pad_x_px;
		const bool named = !content.name.empty();
		const bool stats = has_stats(content);
		const bool described = !content.desc.rows.empty();
		int y = box.y + layout_px(pad_y, layout_scale);
		const auto divide = [&]
		{
			y += gap_px;
			draw_divider(target, text_x, y, divider_w);
			y += divider_thickness + gap_px;
		};
		if (named)
		{
			faces.name.draw_text_scaled(target, content.name, static_cast<float>(text_x), static_cast<float>(y),
			                            faces.name_scale, ui_colors::tooltip_name);
			y += scaled_height(faces.name, faces.name_scale);
		}
		if (stats)
		{
			y += named ? gap_px : 0;
			const int stat_h = scaled_height(faces.stat, faces.stat_scale);
			for (const stat_line& line : content.stats)
			{
				if (!line.text.empty())
				{
					draw_template(target, faces.stat, line.text, text_x, y, faces.stat_scale, line.ink);
					if (!line.value.empty())
					{
						const int value_w = template_width(faces.stat, line.value, faces.stat_scale);
						draw_template(target, faces.stat, line.value, text_x + divider_w - value_w, y, faces.stat_scale,
						              line.ink);
					}
					y += stat_h;
				}
			}
		}
		if (described)
		{
			divide();
			rich_text::draw(target, content.desc, faces.desc, text_x, content.desc.wrap_width, static_cast<float>(y),
			                rich_text::align::left, ui_colors::tooltip_desc, ui_colors::no_shadow, opaque_alpha);
			y += content.desc.height;
		}
		if (content.footer_height > 0 && (named || stats || described))
		{
			divide();
		}
		return y;
	}

} // namespace hb::client::tooltip_style
