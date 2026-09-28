#pragma once

#include "renderer.h"

#include <array>
#include <cstddef>
#include <string_view>

namespace hb::client
{

	class font;
	class font_cache;
	class sprite;

	// How a content box is composed: which border, whether a header sits on top (and which), the optional
	// label plate on header type 2, and whether the bottom ornament is shown.
	struct content_box_style
	{
		bool thick_frame = false; // false = thin border, true = thick border
		int header = 0;           // 0 = none, 1 = header type 1 (ornate), 2 = header type 2 (bar)
		bool show_label = false;  // header type 2's optional 3-slice label plate
		// The narrowest header-2 label plate this box may draw, in logical px (0 = default share of the panel
		// width). Pass content_box_title_plate_width() so a title's plate stretches to its text instead of
		// clipping against the header bar.
		int label_min_width = 0;
		bool bottom_ornament = true;
		bool close_button = false;   // replace the top-right corner ornament with an actionable close button
		bool close_disabled = false; // draw the close button greyed out and treat it as non-actionable
		int close_state = 0;         // 0 = normal, 1 = hover, 2 = pressed (ignored when close_disabled)
		bool defer_close_draw = false; // skip drawing the close button in draw_content_box; the caller draws it
		                               // later via draw_content_box_close_button (so a scrollbar passes behind it)
		float fill_opacity = 1.0f;   // interior fill opacity (1 = opaque; < 1 lets the background show through)
		float fill_darken = 0.0f;    // darken the interior fill by this fraction (0 = unchanged, 0.25 = 25% darker)
	};

	// Composes a Citadel content-box panel from the PRE-SLICED `content_box` sprite into `area` (the
	// frame rect, logical coords): a stretched fill, the chosen 8-slice border with corner ornaments, an
	// optional header straddling the top edge, and an optional bottom ornament. Every measurement is read
	// from the slice frames' own sizes - nothing about the geometry is hard-coded here.
	void draw_content_box(renderer& target, sprite& box, const rect& area, const content_box_style& style);

	// The actionable rect of the close button (the round X) for a box drawn at `area` - used to hit-test
	// the mouse. Only meaningful when the box is drawn with close_button = true.
	[[nodiscard]] rect content_box_close_rect(sprite& box, const rect& area);

	// Draws just the close ornament + X (the block draw_content_box would draw when close_button is set). A
	// dialog uses this with defer_close_draw to draw the close button AFTER its scroll view, so the scrollbar
	// renders behind it. Pass the same style used for the box.
	void draw_content_box_close_button(renderer& target, sprite& box, const rect& area,
	                                   const content_box_style& style);

	// The rect of the header's label plate for a box drawn at `area` - so a caller can center a title on
	// it. Only meaningful when the box is drawn with header = 2 and show_label = true. `label_min_width` is
	// the same floor the box was drawn with (content_box_style::label_min_width); pass 0 for the default plate.
	[[nodiscard]] rect content_box_label_rect(sprite& box, const rect& area, int label_min_width = 0);

	// The label plate `title` needs: the text, the plate's two decorative caps and a margin either side, all
	// measured from the baked slices. Hand it to content_box_style::label_min_width so draw_content_box
	// stretches the plate to the title it is about to carry. 0 for an empty title.
	[[nodiscard]] int content_box_title_plate_width(sprite& box, font& title_font, std::string_view title);

	// The PANEL width that plate needs to reach its full size - the plate plus the header's two end caps, which
	// a stretched plate stops short of. A window that sizes itself to its content asks this so its own title is
	// one of the things it fits (dialog::title_content_width). 0 for an empty title.
	[[nodiscard]] int content_box_title_panel_width(sprite& box, font& title_font, std::string_view title);

	// Draws just the 3-slice header label plate into `plate` (left/right blit 1:1, middle stretches) - for
	// a standalone title plate with no header bar. content_box_label_height() gives the plate's art height.
	void draw_content_box_label(renderer& target, sprite& box, const rect& plate);
	[[nodiscard]] int content_box_label_height(sprite& box);

	// Draws `title` centered on the box's header-2 label plate (convenience over content_box_label_rect).
	// Recomputes the same content_box_title_plate_width() floor draw_content_box was given, so the two agree
	// by construction; shrinks the text as a last resort if it still overflows the fully stretched plate.
	void draw_content_box_title(renderer& target, sprite& box, const rect& area, font& title_font,
	                            std::string_view title);

	// Draws `title` centered on the ornate (type-1) header's parchment band, shrinking to fit if it overflows.
	// Takes font_cache + a logical height (not a ready-made font) because the shrink ratio - and so the atlas
	// density to draw at - is only known after measuring here.
	void draw_content_box_header1_title(renderer& target, sprite& box, const rect& area, font_cache& fonts,
	                                    float title_height, std::string_view title);

	// Draws a standalone label plate centered at `center_x`, sitting `gap` px above `panel_top` (so it rides
	// just above a panel that has no header), with `title` centered on it. Returns the plate rect.
	rect draw_standalone_title_plate(renderer& target, sprite& box, font& title_font, std::string_view title,
	                                 int center_x, int panel_top, int gap);

	// Draws a kit button: picks the normal/hover/pressed frame from `base_frame` (the *_normal frame of the
	// wanted width) by mouse state, then centers `label` on it with the shared kit label colors.
	void draw_kit_button(renderer& target, sprite& buttons, font& label_font, const rect& area,
	                     std::string_view label, std::size_t base_frame, bool hovered, bool pressed);

	// Composites a horizontal 3-slice (bottom tab) from three PRE-BAKED slice frames in `kit` - left cap,
	// middle, right cap - into `dest`: the caps blit at native size at the ends, the middle TILES across the
	// gap (never stretched). Drawn at the frames' native height, so dest.height should match the cap height.
	void draw_three_slice_h(renderer& target, sprite& kit, std::size_t left, std::size_t mid,
	                        std::size_t right, const rect& dest);

	// Composites a 9-slice (scrollbar thumb / rail) from nine PRE-BAKED slice frames in `kit`, in
	// tl,t,tr,l,c,r,bl,b,br order, into `dest`: the four corners blit at native size, the edges TILE along
	// their axis, the centre TILES both ways. Corner sizes come from the corner frames.
	void draw_nine_slice(renderer& target, sprite& kit, const std::array<std::size_t, 9>& frames, const rect& dest);

	// A filled rectangle with `radius`-px rounded corners (alpha-blended, like fill_rect): the straight
	// middle band plus one inset 1px strip per corner row, top and bottom.
	void fill_rounded_rect(renderer& target, const rect& area, int radius, const color& fill);

	// A 1px rounded-rectangle outline drawn ON TOP of a fill, so the interior keeps its own opacity rather
	// than stacking two translucent layers: the four straight edges plus the four corner arcs.
	void stroke_rounded_rect(renderer& target, const rect& area, int radius, const color& line);

	// The same outline with a GAP (the callout tail's MOUTH) in its bottom edge between `mouth_x0`/`mouth_x1`,
	// so a speech-bubble tail attaches without a line crossing where it joins the body. An empty, inverted, or
	// out-of-range mouth leaves the edge whole.
	void stroke_rounded_rect_open_bottom(renderer& target, const rect& area, int radius, int mouth_x0,
	                                     int mouth_x1, const color& line);

	// A clock sweep over `area`: the wedge already swept, from 12 o'clock clockwise by `swept_fraction` of a
	// full turn (0 = nothing, 1 = the whole rounded rect), filled and clipped to the rect - a countdown veil
	// over an icon. `radius` rounds the clip the same way fill_rounded_rect rounds its fill; 0 for a square clip.
	void fill_pie_sweep(renderer& target, const rect& area, double swept_fraction, int radius,
	                    const color& fill);

	// The inclusive range a cursor-anchored overlay's top-left may take on ONE axis, in the LOGICAL space the
	// caller lays the box out in. `high` is never below `low`, so a caller can clamp straight into it.
	struct overlay_bounds
	{
		int low = 0;
		int high = 0;
	};

	// Where a cursor-anchored overlay (a tooltip) may sit so it stays fully inside the view after the active
	// scale-about-the-cursor scope maps it to the screen - the pre-image of [0, view_extent] under
	// v -> cursor + (v - cursor) * scale, which is wider than the view itself whenever scale < 1. `overlay_scale`
	// is renderer::active_ui_scale() (1.0 outside any scope, where this is the plain clamp).
	[[nodiscard]] overlay_bounds cursor_overlay_bounds(float overlay_scale, int cursor, int box_extent,
	                                                   int view_extent);

	// The shared hover-hint tooltip: word-wrapped text in the minimal rounded chrome (matching the item
	// tooltip's look) anchored near the cursor and clamped inside the UI view. Honours whatever scale scope is
	// active, so both a scoped dialog caller and the unscoped settings menu draw through the same function.
	// `mouse_x`/`mouse_y` are UI-logical; pass a `text_font` baked at the density it will draw at.
	void draw_hint_tooltip(renderer& target, font& text_font, std::string_view text, int mouse_x, int mouse_y,
	                       int ui_width, int ui_height);

	// The width the hint marker occupies after a label, including the gap that separates them. A caller
	// measures with this so a row can reserve the space (and size a hover rect) before drawing.
	[[nodiscard]] int hint_marker_width(font& icon_font);

	// Draws the small info icon flagging a label as carrying a hover hint, top-aligned after `label_end_x` (so
	// it reads as a superscript annotation). A real glyph (ui_icons::info) rather than hand-drawn primitives,
	// so it stays legible at any UI scale. Pass the SMALL icon face.
	void draw_hint_marker(renderer& target, font& icon_font, int label_end_x, int y, const color& ink);

} // namespace hb::client
