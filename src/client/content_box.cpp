#include "content_box.h"

#include "asset_ids.h"
#include "font.h"
#include "sprite.h"
#include "ui_colors.h"

#include "shared/game/sprite_sheet.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace hb::client
{
namespace
{

// Layout choices (NOT slice geometry - those come from the frame sizes). Fractions of the relevant
// piece, kept here so the panel's proportions are tunable in one place. The absolute-px offsets were
// re-tuned when the chrome art was baked at 75% (the slice SIZES auto-scaled from the frames; these
// seating offsets are positioning, not scaling, so they were adjusted by hand).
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

// the rect of the 3-slice label plate that rides header type 2's centre (assumes header type 2)
void label_geometry(sprite& box, const rect& area, rect& label)
{
	const int header_h = box.get_frame(ui_widgets::cb_header2_left).logical_height();
	const int header_y = area.y - header_h + header2_drop;
	const int left_w = box.get_frame(ui_widgets::lbl_tl).logical_width();
	const int right_w = box.get_frame(ui_widgets::lbl_tr).logical_width();
	const int label_h = label_plate_height;
	int label_w = static_cast<int>(static_cast<float>(area.width) * label_width_fraction);
	label_w = std::max(label_w, left_w + right_w);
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
				label_geometry(box, area, label);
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

rect content_box_label_rect(sprite& box, const rect& area)
{
	rect label;
	label_geometry(box, area, label);
	return label;
}

void draw_content_box_label(renderer& target, sprite& box, const rect& plate)
{
	if (plate.width <= 0 || plate.height <= 0)
	{
		return;
	}
	const std::size_t frames[9] = {ui_widgets::lbl_tl, ui_widgets::lbl_t,  ui_widgets::lbl_tr,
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
	const rect label = content_box_label_rect(box, area);
	title_font.draw_text(target, title, label.x + (label.width - title_font.measure_text(title)) / 2,
	                     label.y + (label.height - title_font.get_line_height()) / 2,
	                     ui_colors::title_on_label);
}

void draw_content_box_header1_title(renderer& target, sprite& box, const rect& area, font& title_font,
                                    std::string_view title)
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

	const int text_w = title_font.measure_text(title);
	const float scale = text_w > avail ? static_cast<float>(avail) / static_cast<float>(text_w) : 1.0f;
	const float draw_w = static_cast<float>(text_w) * scale;
	const float line_h = static_cast<float>(title_font.get_line_height()) * scale;
	const float tx = static_cast<float>(area.x) + (static_cast<float>(area.width) - draw_w) / 2.0f;
	const float ty = static_cast<float>(band_cy) - line_h / 2.0f;
	if (scale < 0.999f)
	{
		title_font.draw_text_scaled(target, title, tx, ty, scale, ui_colors::title_on_label);
	}
	else
	{
		title_font.draw_text(target, title, static_cast<int>(tx), static_cast<int>(ty),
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

void draw_nine_slice(renderer& target, sprite& kit, const std::size_t (&f)[9], const rect& dest)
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

	kit.draw(target, f[0], ax, ay);             // tl
	kit.draw(target, f[2], axr - rw, ay);       // tr
	kit.draw(target, f[6], ax, ayb - bh);       // bl
	kit.draw(target, f[8], axr - rw, ayb - bh); // br
	if (mid_w > 0)
	{
		kit.draw_tiled(target, f[1], rect{ax + lw, ay, mid_w, th});       // top edge
		kit.draw_tiled(target, f[7], rect{ax + lw, ayb - bh, mid_w, bh}); // bottom edge
	}
	if (mid_h > 0)
	{
		kit.draw_tiled(target, f[3], rect{ax, ay + th, lw, mid_h});       // left edge
		kit.draw_tiled(target, f[5], rect{axr - rw, ay + th, rw, mid_h}); // right edge
	}
	if (mid_w > 0 && mid_h > 0)
	{
		kit.draw_tiled(target, f[4], rect{ax + lw, ay + th, mid_w, mid_h}); // centre
	}
}

} // namespace hb::client
