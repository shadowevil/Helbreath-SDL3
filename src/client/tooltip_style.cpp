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

	namespace
	{
		// The table's closing note, wrapped at desc_wrap, laid out once per (face bake, text); the memo keeps
		// the block, so a redrawn frame only looks it up.
		[[nodiscard]] const rich_text::block& note_layout(font& face, std::string_view text)
		{
			static text_memo<rich_text::block> laid_notes{template_cache_cap};
			return laid_notes.get(face, std::bit_cast<std::int32_t>(item_desc_scale), text, [&]
			{
				const rich_text::faces face_set{face, nullptr, nullptr, nullptr, item_desc_scale};
				return rich_text::layout(rich_text::parse(text, {}, rich_text::all_syntax), face_set, desc_wrap);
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

	anchor cursor_anchor(renderer& target, const screen_context& ctx, int box_w, int box_h, int view_height, bool held)
	{
		// the top-left sits just past the cursor art (it hangs down-right from the tip), flowing down and right; it
		// flips up / left only at the view's edges. The cursor art is unscaled by the UI, hence the divide.
		const float overlay_scale = target.active_ui_scale();
		const int art_w = static_cast<int>(std::lround(static_cast<float>(ctx.cursor_art_width) / overlay_scale));
		const int art_h = static_cast<int>(std::lround(static_cast<float>(ctx.cursor_art_height) / overlay_scale));
		const int held_room = held ? held_item_clearance : 0;
		const int right_clear = std::max(art_w, held_room) + cursor_art_gap;
		const int down_clear = std::max(art_h, held_room) + cursor_art_gap;
		const int back_clear = held_room + cursor_art_gap; // up / left of the tip: no cursor art there
		const overlay_bounds x_range = cursor_overlay_bounds(overlay_scale, ctx.mouse_x, box_w, target.ui_width());
		const overlay_bounds y_range = cursor_overlay_bounds(overlay_scale, ctx.mouse_y, box_h, view_height);
		int box_x = ctx.mouse_x + right_clear;
		int box_y = ctx.mouse_y + down_clear;
		if (box_x > x_range.high)
		{
			box_x = ctx.mouse_x - box_w - back_clear;
		}
		if (box_y > y_range.high)
		{
			box_y = ctx.mouse_y - box_h - back_clear;
		}
		return anchor{std::clamp(box_x, x_range.low, x_range.high), std::clamp(box_y, y_range.low, y_range.high)};
	}

	void draw_table(renderer& target, screen_context& ctx, std::span<const table_row> rows, std::string_view note,
	                int view_height)
	{
		const fonts faces = bind_fonts(ctx, target.active_ui_scale(), font_face::general_bold, item_name_scale,
		                               item_stat_scale, item_desc_scale);
		const int row_h = scaled_height(faces.stat, item_stat_scale);
		const rich_text::faces note_faces{faces.desc, nullptr, nullptr, nullptr, item_desc_scale};
		const rich_text::block& note_block = note_layout(faces.desc, note);
		const bool has_note = !note_block.rows.empty();

		int content_w = 0;
		for (const table_row& row : rows)
		{
			content_w = std::max(content_w, template_width(faces.stat, row.label, item_stat_scale) + stat_gap +
			                                    template_width(faces.stat, row.value, item_stat_scale));
		}
		for (const rich_text::row& line : note_block.rows)
		{
			content_w = std::max(content_w, line.width);
		}
		content_w = std::min(content_w, max_content_width);

		int box_h = 2 * pad_y + static_cast<int>(rows.size()) * row_h;
		if (has_note)
		{
			box_h += 2 * section_gap + divider_thickness + note_block.height;
		}
		const int box_w = content_w + 2 * pad_x;
		const anchor at = cursor_anchor(target, ctx, box_w, box_h, view_height);
		draw_box(target, rect{at.x, at.y, box_w, box_h});

		const int text_x = at.x + pad_x;
		int y = at.y + pad_y;
		for (const table_row& row : rows)
		{
			draw_template(target, faces.stat, row.label, text_x, y, item_stat_scale, ui_colors::tooltip_stat);
			const int value_w = template_width(faces.stat, row.value, item_stat_scale);
			draw_template(target, faces.stat, row.value, text_x + content_w - value_w, y, item_stat_scale,
			              ui_colors::tooltip_stat);
			y += row_h;
		}
		if (has_note)
		{
			y += section_gap;
			draw_divider(target, text_x, y, content_w);
			y += divider_thickness + section_gap;
			rich_text::draw(target, note_block, note_faces, text_x, note_block.wrap_width, static_cast<float>(y),
			                rich_text::align::left, ui_colors::tooltip_desc, ui_colors::no_shadow, opaque_alpha);
		}
	}

} // namespace hb::client::tooltip_style
