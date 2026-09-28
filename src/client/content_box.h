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
		// The narrowest header-2 label plate this box may draw, in logical px; 0 leaves the plate at its default
		// share of the panel width. A caller that puts a TITLE on the plate passes
		// content_box_title_plate_width(), so the plate STRETCHES to its text instead of letting the ink run off
		// the parchment - where the dark title colour reads as a CLIPPED word against the header bar rather than
		// as overflow. A stretched plate stops short of the header's own end caps; a title too long even for
		// that is shrunk by draw_content_box_title, and a window that can size itself instead widens its panel
		// (content_box_title_panel_width). The plate is 9-slice art, so stretching it is composition of the
		// baked slices, never draw-scaling of a bitmap.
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

	// Draws `title` centered on the box's header-2 label plate, in the dark title ink. Convenience over
	// content_box_label_rect for the screens that put a title on a dialog header.
	//
	// It sizes the plate with content_box_title_plate_width itself, so it lands where draw_content_box put a
	// plate drawn with the SAME floor in content_box_style::label_min_width. A caller that does not set that
	// field simply keeps the narrow plate: both plate and text centre on the panel, so the title still draws
	// exactly where it always did. A title too wide even for a fully stretched plate is SHRUNK to fit, the
	// same last resort draw_content_box_header1_title takes.
	void draw_content_box_title(renderer& target, sprite& box, const rect& area, font& title_font,
	                            std::string_view title);

	// Draws `title` centered on the ornate (type-1) header's parchment banner, in the dark title ink (the
	// type-1 header has no separate label plate; its parchment IS the title spot). A title too wide for the
	// band is SHRUNK to fit.
	//
	// It takes the size cache and a LOGICAL HEIGHT rather than a ready-made font, and resolves the TITLE
	// face itself for the measure and for both draw paths. Two reasons. First, the shrink ratio is only known
	// AFTER measuring in here: a shrunk title is post-scaled, so it lands at the active scale scope's density
	// times that ratio, which no caller can resolve in advance. Second, taking a font& made "must be the title
	// face" an unenforceable contract - hand it the body face and a short title drew body while a long one
	// drew title, from the same call. Layout is unaffected: font_cache reports metrics in LOGICAL units, so
	// the measuring and the centring are identical whichever atlas backs the glyphs.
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

	// The same outline with a GAP in its bottom edge - the MOUTH a callout's tail attaches at, so the border
	// runs AROUND the tail instead of drawing a line across where it joins the body (which is what makes a
	// speech bubble read as one shape rather than as a triangle stuck on a box). `mouth_x0` / `mouth_x1` are
	// absolute logical x and are themselves KEPT: they are the two posts the tail's own edges rise into, and
	// only the span strictly between them is left open. A mouth that is empty, inverted, or outside the
	// straight bottom run leaves the edge whole - which is how stroke_rounded_rect above is expressed, so the
	// plain outline and the open one are one piece of geometry rather than two that can drift apart.
	void stroke_rounded_rect_open_bottom(renderer& target, const rect& area, int radius, int mouth_x0,
	                                     int mouth_x1, const color& line);

	// A CLOCK SWEEP over `area`: the wedge that has already been swept, starting straight up (12 o'clock)
	// and turning CLOCKWISE by `swept_fraction` of a full turn, filled in `fill` and clipped to the rect.
	// 0 draws nothing, 1 fills the whole (rounded) rect, and the two bounding edges are radial lines from the
	// rect's centre - so a translucent `fill` over an icon reads as a countdown veil eating the icon, which is
	// what the status row uses it for.
	//
	// `radius` rounds the clip exactly the way fill_rounded_rect rounds its fill, sharing that function's
	// corner arc - so a veil over art with rounded corners stops at the art instead of painting the
	// transparent triangles outside it. Pass 0 for a square clip.
	//
	// It lives HERE rather than in that row for the same reason fill_rounded_rect does: it is a shape, not a
	// screen, and the second surface that wants a cooldown or a cast-time dial must not draw its own arc math
	// a second time. Built out of horizontal fill_rect runs like the rounded chrome above, so it needs no
	// renderer primitive that does not already exist and honours the same alpha blend.
	void fill_pie_sweep(renderer& target, const rect& area, double swept_fraction, int radius,
	                    const color& fill);

	// The inclusive range a cursor-anchored overlay's top-left may take on ONE axis, in the LOGICAL space the
	// caller lays the box out in. `high` is never below `low`, so a caller can clamp straight into it.
	struct overlay_bounds
	{
		int low = 0;
		int high = 0;
	};

	// Where a cursor-anchored overlay (a tooltip) may sit so it stays fully inside the view AFTER the active
	// scale-about-the-cursor scope maps it to the screen. Inside push_scale_about(scale, cursor) a logical
	// coordinate v lands at cursor + (v - cursor) * scale, so the logical positions that map INTO
	// [0, view_extent] are the PRE-IMAGE of that range - wider than the range itself whenever scale < 1.
	// Clamping against the raw view instead leaves the box (1 - scale) * (distance from the cursor) short of
	// the edge, floating in from it. `overlay_scale` is the scope's scale (renderer::active_ui_scale(), which
	// is 1.0 outside any scope, where this degrades to the plain [0, view_extent - box_extent] clamp).
	[[nodiscard]] overlay_bounds cursor_overlay_bounds(float overlay_scale, int cursor, int box_extent,
	                                                   int view_extent);

	// The shared hover-hint tooltip: a word-wrapped block of explanatory text in the minimal rounded chrome
	// (90%-opaque backing under a 1px border) anchored near the cursor and clamped inside the UI view. This
	// is the SAME look the item tooltip uses - it lives here so a third surface wanting a hint does not
	// grow a fourth private copy of the chrome, which is how the two existing copies already drifted in
	// their padding. `mouse_x`/`mouse_y` are UI-logical, matching where the caller's hit-test ran.
	//
	// Honours whatever scale scope is active (see cursor_overlay_bounds), so the dialog caller draws inside
	// the UI-scale scope and the full-screen settings MENU - which the UI scale never applies to - draws
	// outside it, both through this one function. Pass a `text_font` baked at the density it will be drawn
	// at, or the glyphs resample: the dialog set for the scoped caller, the screen set for the menu.
	void draw_hint_tooltip(renderer& target, font& text_font, std::string_view text, int mouse_x, int mouse_y,
	                       int ui_width, int ui_height);

	// The width the hint marker occupies after a label, including the gap that separates them. A caller
	// measures with this so a row can reserve the space (and size a hover rect) before drawing.
	[[nodiscard]] int hint_marker_width(font& icon_font);

	// Draws the small info icon that flags a label as carrying a hover hint, a standard gap after
	// `label_end_x` and TOP-aligned to the label's line starting at `y` (it reads as a superscript
	// annotation). The glyph comes from the UI icon face (ui_icons::info) rather than being drawn from
	// primitives - a shape hand-drawn at this size reads as a blob, where a real glyph stays hinted and
	// legible at any UI scale. Pass the SMALL icon face; the marker is sized by that face's bake height.
	void draw_hint_marker(renderer& target, font& icon_font, int label_end_x, int y, const color& ink);

} // namespace hb::client
