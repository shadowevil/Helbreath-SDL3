#include "content_box.h"

#include "asset_ids.h"
#include "font.h"
#include "font_cache.h" // the glyph-atlas size cache: a shrunk header title takes its atlas from here
#include "sprite.h"
#include "ui_colors.h"
#include "ui_icons.h"

#include "shared/game/sprite_sheet.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace hb::client
{
	namespace
	{

		// Layout choices (NOT slice geometry - those come from the frame sizes). Fractions of the relevant
		// piece, kept here so the panel's proportions are tunable in one place. The absolute-px offsets were
		// re-tuned when the chrome art was baked at 75% (the slice SIZES auto-scaled from the frames; these
		// seating offsets are positioning, not scaling, so they were adjusted by hand).
		constexpr double two_pi = 6.283185307179586;     // one full turn, for fill_pie_sweep's hand angle
		constexpr int fill_overlap = 2;                  // px the fill extends under the border (no seam at the join)
		constexpr int header1_drop = 3;                  // px header type 1 drops onto the box to close the gap
		constexpr int header2_drop = 6;                  // px header type 2 drops onto the box to close the gap
		// the writable parchment band within the ornate type-1 header frame (the rest is gold scrollwork), as
		// fractions of the header frame measured from the baked art (ui_widgets cb_header1_*, source 188x131): the
		// beige fill spans rows ~24..82 of the 131px-tall frame, and begins ~174/188 across each scrollwork cap end.
		// The type-1 title centres in THIS band (not the full frame) and shrinks to fit its width.
		constexpr float header1_parchment_top_frac = 24.0f / 131.0f;
		constexpr float header1_parchment_bottom_frac = 82.0f / 131.0f;
		constexpr float header1_cap_parchment_frac = 174.0f / 188.0f;
		constexpr int bottom_ornament_lift = 3;          // px the bottom ornament rises from sitting flush below
		constexpr float label_width_fraction = 0.465f;   // label width as a fraction of the panel width (header 2; -25%)
		constexpr int label_lift = 11;                   // px the label plate sits above the header's vertical centre
		constexpr float label_drop_fraction = 0.25f;     // then drop it back down this fraction of its own height
		constexpr int label_plate_height = 32;           // on-screen height of the 9-slice title plate (the 1px centre
		                                                 // stretches to fill it; the decorative border rides the edges)
		constexpr int label_text_margin = 6;             // air between a title and the plate's decorative border, per side
		constexpr float close_recess_x_fraction = 24.0f / 45.0f; // recess centre as a fraction of the ornament
		constexpr float close_recess_y_fraction = 22.0f / 55.0f; // size, so it tracks any rescaling of the art
		constexpr int close_offset_x = 7;                // nudge the close button right
		constexpr int close_offset_y = -2;               // and up

		// button-state art frames sit consecutively per width (normal / hover / pressed; see asset_ids.h
		// button_frame): these are the offsets from a width's normal frame to its hover and pressed frames.
		constexpr std::size_t button_frame_hover_offset = 1;
		constexpr std::size_t button_frame_pressed_offset = 2;

		// draws a sliced strip stretched into `dest` (edges, label middle, base fill)
		void stretch(renderer& target, sprite& box, std::size_t frame, const rect& dest)
		{
			if (dest.width > 0 && dest.height > 0)
			{
				box.draw_scaled(target, frame, dest);
			}
		}

		// draws a sliced strip TILED into `dest` - the header middle repeats its parchment at native scale
		// instead of being smeared by stretching
		void tile(renderer& target, sprite& box, std::size_t frame, const rect& dest)
		{
			if (dest.width > 0 && dest.height > 0)
			{
				box.draw_tiled(target, frame, dest);
			}
		}

		// the rect of the 3-slice label plate that rides header type 2's centre (assumes header type 2).
		// `min_width` is the floor a title-bearing caller asks for (content_box_style::label_min_width): the plate
		// keeps its default share of the panel until a title needs more, and then STRETCHES - it is 9-slice art, so
		// a wider plate is a re-composition of the same slices, never a scaled bitmap.
		void label_geometry(sprite& box, const rect& area, int min_width, rect& label)
		{
			const int header_h = box.get_frame(ui_widgets::cb_header2_left).logical_height();
			const int header_y = area.y - header_h + header2_drop;
			const int left_w = box.get_frame(ui_widgets::lbl_tl).logical_width();
			const int right_w = box.get_frame(ui_widgets::lbl_tr).logical_width();
			const int label_h = label_plate_height;
			const int caps = left_w + right_w; // the two decorative ends: the narrowest plate that still has a shape
			const int default_w = static_cast<int>(static_cast<float>(area.width) * label_width_fraction);
			int label_w = std::max({default_w, min_width, caps});
			// A STRETCHED plate stops short of the header's own end caps - the plate rides the header, and those ends
			// are what make the header read as one. It never clamps BELOW the plate the box would have drawn anyway,
			// so a box that asked for no floor is bit-for-bit unchanged however wide its header caps are.
			const int header_caps = box.get_frame(ui_widgets::cb_header2_left).logical_width() +
			                        box.get_frame(ui_widgets::cb_header2_right).logical_width();
			label_w = std::min(label_w, std::max({default_w, caps, area.width - header_caps}));
			const int label_x = area.x + (area.width - label_w) / 2;
			const int label_y = header_y + (header_h - label_h) / 2 - label_lift
			                    + static_cast<int>(static_cast<float>(label_h) * label_drop_fraction);
			label = rect{label_x, label_y, label_w, label_h};
		}

		// places the close button: its decorated ornament at the top-right corner, and the round X seated in
		// the ornament's recess. Both rects are filled in.
		void close_geometry(sprite& box, const rect& area, rect& ornament, rect& button)
		{
			const int ornament_w = box.get_frame(ui_widgets::cb_close_ornament).logical_width();
			const int ornament_h = box.get_frame(ui_widgets::cb_close_ornament).logical_height();
			const int button_w = box.get_frame(ui_widgets::cb_close_normal).logical_width();
			const int button_h = box.get_frame(ui_widgets::cb_close_normal).logical_height();
			ornament = rect{area.x + area.width - ornament_w + close_offset_x, area.y + close_offset_y, ornament_w,
			                ornament_h};
			const int recess_x = static_cast<int>(static_cast<float>(ornament_w) * close_recess_x_fraction);
			const int recess_y = static_cast<int>(static_cast<float>(ornament_h) * close_recess_y_fraction);
			button = rect{ornament.x + recess_x - button_w / 2, ornament.y + recess_y - button_h / 2, button_w,
			              button_h};
		}

	} // namespace

	void draw_content_box(renderer& target, sprite& box, const rect& area, const content_box_style& style)
	{
		if (area.width <= 0 || area.height <= 0)
		{
			return;
		}

		// pick the chosen border's eight slice frames
		const std::size_t f_tl = style.thick_frame ? ui_widgets::cb_thick_tl : ui_widgets::cb_thin_tl;
		const std::size_t f_t = style.thick_frame ? ui_widgets::cb_thick_t : ui_widgets::cb_thin_t;
		const std::size_t f_tr = style.thick_frame ? ui_widgets::cb_thick_tr : ui_widgets::cb_thin_tr;
		const std::size_t f_l = style.thick_frame ? ui_widgets::cb_thick_l : ui_widgets::cb_thin_l;
		const std::size_t f_r = style.thick_frame ? ui_widgets::cb_thick_r : ui_widgets::cb_thin_r;
		const std::size_t f_bl = style.thick_frame ? ui_widgets::cb_thick_bl : ui_widgets::cb_thin_bl;
		const std::size_t f_b = style.thick_frame ? ui_widgets::cb_thick_b : ui_widgets::cb_thin_b;
		const std::size_t f_br = style.thick_frame ? ui_widgets::cb_thick_br : ui_widgets::cb_thin_br;

		// border thicknesses are simply the corner slice sizes
		const int left_w = box.get_frame(f_tl).logical_width();
		const int right_w = box.get_frame(f_tr).logical_width();
		const int top_h = box.get_frame(f_tl).logical_height();
		const int bottom_h = box.get_frame(f_bl).logical_height();

		const int ax = area.x;
		const int ay = area.y;
		const int axr = area.x + area.width;
		const int ayb = area.y + area.height;
		const int mid_w = area.width - left_w - right_w;
		const int mid_h = area.height - top_h - bottom_h;

		// fill the interior (stretched dark base, at the chosen opacity), extended slightly under the border
		// so there is no seam between the fill and the frame; the border draws on top and hides the overlap
		const rect fill_rect{ax + left_w - fill_overlap, ay + top_h - fill_overlap, mid_w + 2 * fill_overlap,
		                     mid_h + 2 * fill_overlap};
		if (fill_rect.width > 0 && fill_rect.height > 0)
		{
			const std::uint8_t fill_alpha =
				static_cast<std::uint8_t>(std::clamp(style.fill_opacity, 0.0f, 1.0f) * 255.0f + 0.5f);
			// a white tint leaves the dark base art unchanged; a darker tint multiplies it down (fill_darken)
			const std::uint8_t fill_rgb =
				static_cast<std::uint8_t>(std::clamp(1.0f - style.fill_darken, 0.0f, 1.0f) * 255.0f + 0.5f);
			box.draw_tinted_scaled(target, ui_widgets::cb_base, fill_rect,
			                       color{fill_rgb, fill_rgb, fill_rgb, fill_alpha});
		}

		box.draw(target, f_tl, ax, ay);
		box.draw(target, f_tr, axr - right_w, ay);
		box.draw(target, f_bl, ax, ayb - bottom_h);
		box.draw(target, f_br, axr - right_w, ayb - bottom_h);
		stretch(target, box, f_t, rect{ax + left_w, ay, mid_w, top_h});
		stretch(target, box, f_b, rect{ax + left_w, ayb - bottom_h, mid_w, bottom_h});
		stretch(target, box, f_l, rect{ax, ay + top_h, left_w, mid_h});
		stretch(target, box, f_r, rect{axr - right_w, ay + top_h, right_w, mid_h});

		// corner ornaments, flush in each corner
		const int orn_tr_w = box.get_frame(ui_widgets::cb_corner_tr).logical_width();
		const int orn_bl_h = box.get_frame(ui_widgets::cb_corner_bl).logical_height();
		const int orn_br_w = box.get_frame(ui_widgets::cb_corner_br).logical_width();
		const int orn_br_h = box.get_frame(ui_widgets::cb_corner_br).logical_height();
		box.draw(target, ui_widgets::cb_corner_tl, ax, ay);
		if (!style.close_button) // the close button replaces the top-right corner ornament
		{
			box.draw(target, ui_widgets::cb_corner_tr, axr - orn_tr_w, ay);
		}
		box.draw(target, ui_widgets::cb_corner_bl, ax, ayb - orn_bl_h);
		box.draw(target, ui_widgets::cb_corner_br, axr - orn_br_w, ayb - orn_br_h);

		// bottom ornament: centered, mostly below the bottom edge, slightly overlapping up
		if (style.bottom_ornament)
		{
			const hb::shared::sprite_sheet::sprite_frame orn = box.get_frame(ui_widgets::cb_bottom);
			const int ox = ax + (area.width - orn.logical_width()) / 2;
			const int oy = ayb - bottom_ornament_lift;
			box.draw(target, ui_widgets::cb_bottom, ox, oy);
		}

		// header: a 3-slice banner spanning the panel width, straddling the top edge
		if (style.header == 1 || style.header == 2)
		{
			const std::size_t h_l = style.header == 2 ? ui_widgets::cb_header2_left : ui_widgets::cb_header1_left;
			const std::size_t h_m = style.header == 2 ? ui_widgets::cb_header2_mid : ui_widgets::cb_header1_mid;
			const std::size_t h_r = style.header == 2 ? ui_widgets::cb_header2_right : ui_widgets::cb_header1_right;
			const int hl_w = box.get_frame(h_l).logical_width();
			const int hr_w = box.get_frame(h_r).logical_width();
			const int hh = box.get_frame(h_l).logical_height();
			const int hmid_w = area.width - hl_w - hr_w;
			if (hmid_w >= 0) // panel wide enough for this header's fixed ends
			{
				const int hy = ay - hh + (style.header == 2 ? header2_drop : header1_drop);
				// tile the middle FIRST, extended 1px UNDER each cap's inner edge, then draw the opaque caps on
				// top: a sub-pixel snap gap at the mid/cap join then cannot let the backdrop show through, because
				// the cap covers the underlap. (Same fix as draw_three_slice_h; tile at native scale, never stretch.)
				if (hmid_w > 0)
				{
					tile(target, box, h_m, rect{ax + hl_w - 1, hy, hmid_w + 2, hh});
				}
				box.draw(target, h_l, ax, hy);
				box.draw(target, h_r, axr - hr_w, hy);

				// optional label plate over header type 2's centre - drawn with the HD 9-slice plate (lbl_*) that
				// supersedes the legacy 3-slice cb_label_* (28-30). The 9-slice stretches its 1px centre across the
				// whole plate (the parchment fill) and tiles the decorative border on top, so the bottom edge stays
				// seated at any UI scale; the legacy caps were drawn at a fixed native height that no longer matched
				// the plate, which left the bottom border misaligned at fractional UI scales.
				if (style.header == 2 && style.show_label)
				{
					rect label;
					label_geometry(box, area, style.label_min_width, label);
					draw_content_box_label(target, box, label);
				}
			}
		}

		// the close button sits ABOVE everything (drawn last), replacing the top-right corner ornament - unless
		// the caller defers it (a dialog draws it after its scroll view so the scrollbar passes BEHIND it)
		if (style.close_button && !style.defer_close_draw)
		{
			draw_content_box_close_button(target, box, area, style);
		}
	}

	void draw_content_box_close_button(renderer& target, sprite& box, const rect& area,
	                                   const content_box_style& style)
	{
		rect ornament;
		rect button;
		close_geometry(box, area, ornament, button);
		box.draw(target, ui_widgets::cb_close_ornament, ornament.x, ornament.y);
		std::size_t x_frame = ui_widgets::cb_close_normal;
		if (style.close_disabled)
		{
			x_frame = ui_widgets::cb_close_disabled;
		}
		else if (style.close_state == 2)
		{
			x_frame = ui_widgets::cb_close_pressed;
		}
		else if (style.close_state == 1)
		{
			x_frame = ui_widgets::cb_close_hover;
		}
		box.draw(target, x_frame, button.x, button.y);
	}

	rect content_box_close_rect(sprite& box, const rect& area)
	{
		rect ornament;
		rect button;
		close_geometry(box, area, ornament, button);
		return button;
	}

	rect content_box_label_rect(sprite& box, const rect& area, int label_min_width)
	{
		rect label;
		label_geometry(box, area, label_min_width, label);
		return label;
	}

	int content_box_title_plate_width(sprite& box, font& title_font, std::string_view title)
	{
		if (title.empty())
		{
			return 0;
		}
		// the text, the plate's two decorative caps and a margin either side. The cap widths come from the baked
		// slices, so a re-baked plate moves this number on its own.
		const int left_w = box.get_frame(ui_widgets::lbl_tl).logical_width();
		const int right_w = box.get_frame(ui_widgets::lbl_tr).logical_width();
		return title_font.measure_text(title) + left_w + right_w + 2 * label_text_margin;
	}

	int content_box_title_panel_width(sprite& box, font& title_font, std::string_view title)
	{
		const int plate = content_box_title_plate_width(box, title_font, title);
		if (plate <= 0)
		{
			return 0;
		}
		// the inverse of the plate's own clamp above: leave the header's two end caps clear, so a panel sized by
		// this gets the whole plate AND a header that still reads as one
		return plate + box.get_frame(ui_widgets::cb_header2_left).logical_width() +
		       box.get_frame(ui_widgets::cb_header2_right).logical_width();
	}

	void draw_content_box_label(renderer& target, sprite& box, const rect& plate)
	{
		if (plate.width <= 0 || plate.height <= 0)
		{
			return;
		}
		const std::array<std::size_t, 9> frames{ui_widgets::lbl_tl, ui_widgets::lbl_t,  ui_widgets::lbl_tr,
		                                        ui_widgets::lbl_l,  ui_widgets::lbl_c,  ui_widgets::lbl_r,
		                                        ui_widgets::lbl_bl, ui_widgets::lbl_b,  ui_widgets::lbl_br};
		// Back the decorative border with the parchment centre, inset 1px from the plate edge, then overlay the
		// 9-slice border on top. The inset keeps the parchment behind the border's OPAQUE body but NOT behind its
		// 1px anti-aliased outer rim: filling the whole plate put bright parchment behind that rim, which read as
		// a light sliver against the darker scene at the plate's edges (worst on the right, at fractional UI
		// scales). With the inset, the border's rim anti-aliases against the scene, as intended.
		constexpr int label_fill_inset = 1;
		const rect fill{plate.x + label_fill_inset, plate.y + label_fill_inset,
		                plate.width - 2 * label_fill_inset, plate.height - 2 * label_fill_inset};
		if (fill.width > 0 && fill.height > 0)
		{
			box.draw_scaled(target, ui_widgets::lbl_c, fill);
		}
		draw_nine_slice(target, box, frames, plate);
	}

	int content_box_label_height(sprite& /*box*/)
	{
		return label_plate_height;
	}

	void draw_content_box_title(renderer& target, sprite& box, const rect& area, font& title_font,
	                            std::string_view title)
	{
		// THE PLATE STRETCHES TO THE TITLE, and this recomputes the same floor the caller hands
		// draw_content_box rather than taking it as an argument - so the two agree by construction instead of by
		// the caller remembering to pass it twice. A caller that set no floor keeps the narrow plate, and since
		// plate and text are both centred on the panel the title still lands exactly where it always did.
		const rect label =
			content_box_label_rect(box, area, content_box_title_plate_width(box, title_font, title));
		const int left_w = box.get_frame(ui_widgets::lbl_tl).logical_width();
		const int right_w = box.get_frame(ui_widgets::lbl_tr).logical_width();
		const int inner = std::max(1, label.width - left_w - right_w - 2 * label_text_margin);
		const int text_w = title_font.measure_text(title);
		const int line_h = title_font.get_line_height();
		if (text_w <= inner)
		{
			title_font.draw_text(target, title, label.x + (label.width - text_w) / 2,
			                     label.y + (label.height - line_h) / 2, ui_colors::title_on_label);
			return;
		}
		// A title too long even for a fully stretched plate SHRINKS to fit, the same last resort the ornate
		// header takes (draw_content_box_header1_title). The alternative is ink running off the parchment, where
		// the dark title colour disappears into the header bar and reads as a clipped word.
		const float scale = static_cast<float>(inner) / static_cast<float>(text_w);
		const float draw_w = static_cast<float>(text_w) * scale;
		const float draw_h = static_cast<float>(line_h) * scale;
		title_font.draw_text_scaled(
			target, title, static_cast<float>(label.x) + (static_cast<float>(label.width) - draw_w) / 2.0f,
			static_cast<float>(label.y) + (static_cast<float>(label.height) - draw_h) / 2.0f, scale,
			ui_colors::title_on_label);
	}

	void draw_content_box_header1_title(renderer& target, sprite& box, const rect& area, font_cache& fonts,
	                                    float title_height, std::string_view title)
	{
		// the ornate header straddles above the panel top edge; centre the title in its UPPER parchment band (the
		// lower part is gold scrollwork, so the full-frame centre sat too low), and shrink it to fit the band's
		// width if it would overflow into the scrollwork caps. The band extents come from the baked art.
		const hb::shared::sprite_sheet::sprite_frame cap = box.get_frame(ui_widgets::cb_header1_left);
		const int header_h = cap.logical_height();
		const int header_y = area.y - header_h + header1_drop;
		const int band_cy = header_y + static_cast<int>(static_cast<float>(header_h) *
		                                                (header1_parchment_top_frac + header1_parchment_bottom_frac) /
		                                                2.0f);
		const int cap_inset = static_cast<int>(static_cast<float>(cap.logical_width()) * header1_cap_parchment_frac);
		constexpr int text_margin = 6; // breathing room inside the parchment band
		const int avail = std::max(1, area.width - 2 * cap_inset - text_margin);

		// The scale scope this is drawn inside, read off the renderer (as draw_hint_tooltip does) rather than
		// recomputed from the settings, so a window that opts OUT of the UI scale resolves to 1.0 instead of a
		// scale it never applied. At scope_scale the lookup below lands on the SAME pinned entry
		// screen_context hands out, so the common case bakes nothing.
		const float scope_scale = target.active_ui_scale();
		int text_w = 0;
		int line_height = 0;
		{
			// measured through the cache and immediately let go - the reference is never stored (font_cache.h)
			font& measure_font = fonts.at(font_face::title, title_height, scope_scale);
			text_w = measure_font.measure_text(title);
			line_height = measure_font.get_line_height();
		}
		const float scale = text_w > avail ? static_cast<float>(avail) / static_cast<float>(text_w) : 1.0f;
		const float draw_w = static_cast<float>(text_w) * scale;
		const float line_h = static_cast<float>(line_height) * scale;
		const float tx = static_cast<float>(area.x) + (static_cast<float>(area.width) - draw_w) / 2.0f;
		const float ty = static_cast<float>(band_cy) - line_h / 2.0f;
		// A shrunk title is POST-SCALED, so it lands at the scope's density TIMES the shrink - a density no
		// pinned face is baked at, and a NEAREST-sampled atlas resamples the whole difference. Both factors
		// belong in the chain, which is why the draw resolves its own atlas. Unshrunk (scale 1) this is the
		// same lookup the measure just made. font_cache reports LOGICAL metrics, so the shrink ratio and the
		// centring above hold whichever atlas backs the glyphs.
		font& draw_font = fonts.at(font_face::title, title_height, scope_scale * scale);
		if (scale < 0.999f)
		{
			draw_font.draw_text_scaled(target, title, tx, ty, scale, ui_colors::title_on_label);
		}
		else
		{
			draw_font.draw_text(target, title, static_cast<int>(tx), static_cast<int>(ty),
			                    ui_colors::title_on_label);
		}
	}

	rect draw_standalone_title_plate(renderer& target, sprite& box, font& title_font, std::string_view title,
	                                 int center_x, int panel_top, int gap)
	{
		const int plate_h = content_box_label_height(box);
		const int plate_w = std::max(180, title_font.measure_text(title) + 70);
		const rect plate{center_x - plate_w / 2, panel_top - plate_h - gap, plate_w, plate_h};
		draw_content_box_label(target, box, plate);
		title_font.draw_text(target, title, plate.x + (plate.width - title_font.measure_text(title)) / 2,
		                     plate.y + (plate.height - title_font.get_line_height()) / 2,
		                     ui_colors::title_on_label);
		return plate;
	}

	void draw_kit_button(renderer& target, sprite& buttons, font& label_font, const rect& area,
	                     std::string_view label, std::size_t base_frame, bool hovered, bool pressed)
	{
		std::size_t frame = base_frame;
		if (pressed)
		{
			frame = base_frame + button_frame_pressed_offset;
		}
		else if (hovered)
		{
			frame = base_frame + button_frame_hover_offset;
		}
		buttons.draw(target, frame, area.x, area.y);
		const int tx = area.x + (area.width - label_font.measure_text(label)) / 2;
		const int ty = area.y + (area.height - label_font.get_line_height()) / 2;
		label_font.draw_text_shadowed(target, label, tx, ty, ui_colors::button_label,
		                              ui_colors::button_label_shadow);
	}

	void draw_three_slice_h(renderer& target, sprite& kit, std::size_t left, std::size_t mid,
	                        std::size_t right, const rect& dest)
	{
		if (dest.width <= 0 || dest.height <= 0)
		{
			return;
		}
		const int lw = kit.get_frame(left).logical_width();
		const int rw = kit.get_frame(right).logical_width();
		// tile the middle FIRST, extended 1px UNDER each cap's inner edge, then draw the caps on top: a
		// sub-pixel snap gap at the mid/cap join then can't let the backdrop show through, because the opaque
		// cap covers the 1px underlap. (Repeat at native scale, never stretch.)
		const int mid_w = dest.width - lw - rw;
		if (mid_w > 0)
		{
			kit.draw_tiled(target, mid, rect{dest.x + lw - 1, dest.y, mid_w + 2, dest.height});
		}
		kit.draw(target, left, dest.x, dest.y);
		kit.draw(target, right, dest.x + dest.width - rw, dest.y);
	}

	void draw_nine_slice(renderer& target, sprite& kit, const std::array<std::size_t, 9>& f, const rect& dest)
	{
		if (dest.width <= 0 || dest.height <= 0)
		{
			return;
		}
		// corner sizes come from the corner frames; edges/centre tile to fill the gaps
		const int lw = kit.get_frame(f[0]).logical_width();  // left column (tl/l/bl)
		const int rw = kit.get_frame(f[2]).logical_width();  // right column (tr/r/br)
		const int th = kit.get_frame(f[0]).logical_height(); // top row (tl/t/tr)
		const int bh = kit.get_frame(f[6]).logical_height(); // bottom row (bl/b/br)
		const int ax = dest.x;
		const int ay = dest.y;
		const int axr = dest.x + dest.width;
		const int ayb = dest.y + dest.height;
		const int mid_w = dest.width - lw - rw;
		const int mid_h = dest.height - th - bh;

		// Draw OUTWARD-IN, each band extended one px under the piece that covers it, exactly as
		// draw_three_slice_h does: centre first (tucked under all four edges), then the edges (tucked under
		// the corners), then the corners on top. Without it a sub-pixel rounding at any join lets the
		// backdrop show through as a hairline, and unlike the 3-slice this had NO margin at all - so it
		// seamed even at window scales where the tabs looked clean.
		constexpr int slice_underlap = 1;
		constexpr int slice_underlap_both = slice_underlap * 2; // one px at each end of a tiled band
		if (mid_w > 0 && mid_h > 0)
		{
			kit.draw_tiled(target, f[4], rect{ax + lw - slice_underlap, ay + th - slice_underlap,
			                                  mid_w + slice_underlap_both, mid_h + slice_underlap_both});
		}
		if (mid_w > 0)
		{
			kit.draw_tiled(target, f[1], rect{ax + lw - slice_underlap, ay, mid_w + slice_underlap_both, th});
			kit.draw_tiled(target, f[7],
			               rect{ax + lw - slice_underlap, ayb - bh, mid_w + slice_underlap_both, bh});
		}
		if (mid_h > 0)
		{
			kit.draw_tiled(target, f[3], rect{ax, ay + th - slice_underlap, lw, mid_h + slice_underlap_both});
			kit.draw_tiled(target, f[5],
			               rect{axr - rw, ay + th - slice_underlap, rw, mid_h + slice_underlap_both});
		}
		kit.draw(target, f[0], ax, ay);             // tl
		kit.draw(target, f[2], axr - rw, ay);       // tr
		kit.draw(target, f[6], ax, ayb - bh);       // bl
		kit.draw(target, f[8], axr - rw, ayb - bh); // br
	}

	//-----------------------------------------------------------------------------
	// rounded chrome + the shared hover hint
	//-----------------------------------------------------------------------------

	namespace
	{

		// Horizontal inset of a `radius`-px rounded corner at `row` rows in from the top/bottom edge (a quarter
		// circle): 0 along the straight edges, growing to `radius` at the very corner.
		int rounded_corner_inset(int row, int radius)
		{
			const int up = radius - row; // vertical distance from the arc centre (1..radius)
			const double chord = std::sqrt(static_cast<double>(radius * radius - up * up));
			return radius - static_cast<int>(std::lround(chord));
		}

		// the hint tooltip's chrome, matching the item tooltip's (inventory_panel draws the same backing/border)
		constexpr int hint_pad_x = 8;
		constexpr int hint_pad_y = 6;
		constexpr int hint_wrap_width = 210;   // wrap column: wide enough for a sentence, narrow enough to scan
		constexpr int hint_cursor_offset = 16; // offset from the cursor so the pointer never covers the text
		constexpr int hint_corner_radius = 4;
		constexpr color hint_fill_color{18, 16, 15, 230};
		constexpr color hint_border_color{150, 138, 116, 245};
		constexpr color hint_text_color{206, 202, 196, 255};

		// gap between a label's text and the marker flagging it as having a hover hint - tight, so the marker
		// reads as attached to the word rather than as a separate item in the row
		constexpr int hint_marker_gap = 2;

		// Anything at or below this is not a scale anything can be drawn through; treat it as a caller error and
		// map through 1.0 rather than dividing by it.
		constexpr float min_overlay_scale = 0.001f;

	} // namespace

	void fill_rounded_rect(renderer& target, const rect& area, int radius, const color& fill)
	{
		const int r = std::clamp(radius, 0, std::min(area.width, area.height) / 2);
		if (r <= 0)
		{
			target.fill_rect(area, fill);
			return;
		}
		target.fill_rect(rect{area.x, area.y + r, area.width, area.height - 2 * r}, fill);
		for (int row = 0; row < r; ++row)
		{
			const int inset = rounded_corner_inset(row, r);
			const int strip = area.width - 2 * inset;
			if (strip <= 0)
			{
				continue;
			}
			target.fill_rect(rect{area.x + inset, area.y + row, strip, 1}, fill);
			target.fill_rect(rect{area.x + inset, area.y + area.height - 1 - row, strip, 1}, fill);
		}
	}

	void stroke_rounded_rect(renderer& target, const rect& area, int radius, const color& line)
	{
		// no mouth: a degenerate span leaves the bottom edge whole (stroke_rounded_rect_open_bottom)
		stroke_rounded_rect_open_bottom(target, area, radius, 0, -1, line);
	}

	void stroke_rounded_rect_open_bottom(renderer& target, const rect& area, int radius, int mouth_x0,
	                                     int mouth_x1, const color& line)
	{
		const int r = std::clamp(radius, 0, std::min(area.width, area.height) / 2);
		const int bottom_y = area.y + area.height - 1;
		const int edge_x0 = area.x + r;                  // where the straight bottom run starts...
		const int edge_x1 = area.x + area.width - r - 1; // ...and its last pixel
		target.fill_rect(rect{edge_x0, area.y, area.width - 2 * r, 1}, line); // top
		// THE BOTTOM EDGE, minus the mouth. The two posts THEMSELVES stay drawn - they are the corners the
		// tail's own edges rise into - so what is removed is only the span strictly between them. A mouth
		// outside the straight run, or an empty one, leaves the edge whole.
		const bool has_mouth = mouth_x1 - mouth_x0 >= 2 && mouth_x0 >= edge_x0 && mouth_x1 <= edge_x1;
		if (has_mouth)
		{
			target.fill_rect(rect{edge_x0, bottom_y, mouth_x0 - edge_x0 + 1, 1}, line);
			target.fill_rect(rect{mouth_x1, bottom_y, edge_x1 - mouth_x1 + 1, 1}, line);
		}
		else
		{
			target.fill_rect(rect{edge_x0, bottom_y, area.width - 2 * r, 1}, line);
		}
		target.fill_rect(rect{area.x, area.y + r, 1, area.height - 2 * r}, line);                  // left
		target.fill_rect(rect{area.x + area.width - 1, area.y + r, 1, area.height - 2 * r}, line); // right
		for (int row = 0; row < r; ++row)
		{
			const int inset = rounded_corner_inset(row, r);
			const int prev = (row == 0) ? r : rounded_corner_inset(row - 1, r);
			const int seg = std::max(1, prev - inset); // the outline run exposed this row (>=1 keeps it connected)
			const int top_y = area.y + row;
			const int bot_y = area.y + area.height - 1 - row;
			target.fill_rect(rect{area.x + inset, top_y, seg, 1}, line);
			target.fill_rect(rect{area.x + inset, bot_y, seg, 1}, line);
			target.fill_rect(rect{area.x + area.width - inset - seg, top_y, seg, 1}, line);
			target.fill_rect(rect{area.x + area.width - inset - seg, bot_y, seg, 1}, line);
		}
	}

	void fill_pie_sweep(renderer& target, const rect& area, double swept_fraction, int radius,
	                    const color& fill)
	{
		if (area.width <= 0 || area.height <= 0 || fill.a == 0)
		{
			return;
		}
		const double swept = std::clamp(swept_fraction, 0.0, 1.0);
		if (swept <= 0.0)
		{
			return;
		}
		// The SAME clamp fill_rounded_rect applies, so the two agree about the corner shape by construction
		// rather than by two callers passing the same number.
		const int corner = std::clamp(radius, 0, std::min(area.width, area.height) / 2);
		if (swept >= 1.0)
		{
			fill_rounded_rect(target, area, corner, fill); // a full turn is the whole shape - no walk needed
			return;
		}

		// THE TWO BOUNDING RAYS, and a half-plane test instead of an atan2 per pixel. Screen space has y
		// growing DOWNWARD, so cross(u, v) = u.x*v.y - u.y*v.x is positive exactly when v is CLOCKWISE of u -
		// which is the direction a clock hand turns on screen, so the test needs no sign flip.
		//
		// The start ray is straight up, (0, -1), and its cross against a point collapses to the point's own x.
		// The end ray is the hand's current heading. Up to a half turn the wedge is the INTERSECTION of the
		// two half planes; past it the wedge is reflex and becomes their UNION - one bool, not a second path.
		const double angle = swept * two_pi;
		const double hand_x = std::sin(angle);
		const double hand_y = -std::cos(angle);
		const bool reflex = swept > 0.5;
		const double centre_x = static_cast<double>(area.x) + static_cast<double>(area.width) * 0.5;
		const double centre_y = static_cast<double>(area.y) + static_cast<double>(area.height) * 0.5;

		for (int row = 0; row < area.height; ++row)
		{
			// The rounded clip, one row at a time and from the SAME arc the rounded fill uses: 0 along the
			// straight run, growing to `corner` at the very corner rows.
			const int edge_row = std::min(row, area.height - 1 - row);
			const int inset = edge_row < corner ? rounded_corner_inset(edge_row, corner) : 0;
			const int first = inset;
			const int last = area.width - inset; // one past the last drawable column on this row
			if (first >= last)
			{
				continue;
			}
			const double point_y = static_cast<double>(area.y + row) + 0.5 - centre_y;
			int run_start = -1; // the column the current inside-run began at, or -1 while outside
			// one past the last column so a run that reaches the clip's right edge is flushed by the same branch
			for (int col = first; col <= last; ++col)
			{
				bool inside = false;
				if (col < last)
				{
					const double point_x = static_cast<double>(area.x + col) + 0.5 - centre_x;
					const bool after_start = point_x >= 0.0;                              // cross(up, p)
					const bool before_hand = point_x * hand_y - point_y * hand_x >= 0.0;  // cross(p, hand)
					inside = reflex ? (after_start || before_hand) : (after_start && before_hand);
				}
				if (inside && run_start < 0)
				{
					run_start = col;
				}
				else if (!inside && run_start >= 0)
				{
					target.fill_rect(rect{area.x + run_start, area.y + row, col - run_start, 1}, fill);
					run_start = -1;
				}
			}
		}
	}

	int hint_marker_width(font& icon_font)
	{
		const int glyph = icon_font.measure_icon(ui_icons::info);
		return glyph <= 0 ? 0 : hint_marker_gap + glyph;
	}

	void draw_hint_marker(renderer& target, font& icon_font, int label_end_x, int y, const color& ink)
	{
		// TOP-aligned to the label's line, not centred on it: a small glyph riding the cap height reads as a
		// superscript annotation on the word, where a centred one reads as a second, smaller word.
		icon_font.draw_icon(target, ui_icons::info, label_end_x + hint_marker_gap, y, ink);
	}

	overlay_bounds cursor_overlay_bounds(float overlay_scale, int cursor, int box_extent, int view_extent)
	{
		// Invert v -> cursor + (v - cursor) * scale for the two edges of the view: the box's top-left may run
		// from where its NEAR edge maps to 0 up to where its FAR edge maps to view_extent.
		const float scale = overlay_scale > min_overlay_scale ? overlay_scale : 1.0f;
		const float anchor = static_cast<float>(cursor);
		const float low = anchor + (0.0f - anchor) / scale;
		const float high =
			anchor + (static_cast<float>(view_extent) - anchor) / scale - static_cast<float>(box_extent);
		overlay_bounds bounds;
		// round INWARD on both ends so a half-pixel of the mapped box can never spill past the view edge
		bounds.low = static_cast<int>(std::ceil(low));
		bounds.high = std::max(bounds.low, static_cast<int>(std::floor(high)));
		return bounds;
	}

	void draw_hint_tooltip(renderer& target, font& text_font, std::string_view text, int mouse_x, int mouse_y,
	                       int ui_width, int ui_height)
	{
		if (text.empty())
		{
			return;
		}
		const std::vector<std::string> lines = text_font.wrap_text(text, hint_wrap_width);
		if (lines.empty())
		{
			return;
		}
		const int line_h = text_font.get_line_height();
		int widest = 0;
		for (const std::string& line : lines)
		{
			widest = std::max(widest, text_font.measure_text(line));
		}
		const int box_w = widest + 2 * hint_pad_x;
		const int box_h = static_cast<int>(lines.size()) * line_h + 2 * hint_pad_y;
		// The room this box has, in the SAME logical space it is laid out in - which is the pre-image of the
		// view when a scale-about-the-cursor scope is active (see cursor_overlay_bounds). Both the flip test
		// and the clamp run against it, so the hint flips exactly where it would really leave the screen and
		// then sits flush against the real edge instead of floating in from it.
		const float overlay_scale = target.active_ui_scale();
		const overlay_bounds x_range = cursor_overlay_bounds(overlay_scale, mouse_x, box_w, ui_width);
		const overlay_bounds y_range = cursor_overlay_bounds(overlay_scale, mouse_y, box_h, ui_height);
		// prefer below-right of the cursor; flip to the other side when that would run off the view, so a hint
		// on the bottom or right row is still fully readable rather than clipped
		int box_x = mouse_x + hint_cursor_offset;
		int box_y = mouse_y + hint_cursor_offset;
		if (box_x > x_range.high) box_x = mouse_x - box_w - hint_cursor_offset / 2;
		if (box_y > y_range.high) box_y = mouse_y - box_h - hint_cursor_offset / 2;
		box_x = std::clamp(box_x, x_range.low, x_range.high);
		box_y = std::clamp(box_y, y_range.low, y_range.high);

		const rect box{box_x, box_y, box_w, box_h};
		fill_rounded_rect(target, box, hint_corner_radius, hint_fill_color);
		stroke_rounded_rect(target, box, hint_corner_radius, hint_border_color);
		int y = box_y + hint_pad_y;
		for (const std::string& line : lines)
		{
			text_font.draw_text(target, line, box_x + hint_pad_x, y, hint_text_color);
			y += line_h;
		}
	}

} // namespace hb::client
