#pragma once

#include "renderer.h"

#include <cstddef>
#include <string_view>

namespace hb::client
{

class font;
class sprite;

// How a content box is composed: which border, whether a header sits on top (and which), the optional
// label plate on header type 2, and whether the bottom ornament is shown.
struct content_box_style
{
	bool thick_frame = false; // false = thin border, true = thick border
	int header = 0;           // 0 = none, 1 = header type 1 (ornate), 2 = header type 2 (bar)
	bool show_label = false;  // header type 2's optional 3-slice label plate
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
// it. Only meaningful when the box is drawn with header = 2 and show_label = true.
[[nodiscard]] rect content_box_label_rect(sprite& box, const rect& area);

// Draws just the 3-slice header label plate into `plate` (left/right blit 1:1, middle stretches) - for
// a standalone title plate with no header bar. content_box_label_height() gives the plate's art height.
void draw_content_box_label(renderer& target, sprite& box, const rect& plate);
[[nodiscard]] int content_box_label_height(sprite& box);

// Draws `title` centered on the box's header-2 label plate, in the dark title ink. Convenience over
// content_box_label_rect for the screens that put a title on a dialog header.
void draw_content_box_title(renderer& target, sprite& box, const rect& area, font& title_font,
                            std::string_view title);

// Draws `title` centered on the ornate (type-1) header's parchment banner, in the dark title ink (the
// type-1 header has no separate label plate; its parchment IS the title spot).
void draw_content_box_header1_title(renderer& target, sprite& box, const rect& area, font& title_font,
                                    std::string_view title);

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
void draw_nine_slice(renderer& target, sprite& kit, const std::size_t (&frames)[9], const rect& dest);

} // namespace hb::client
