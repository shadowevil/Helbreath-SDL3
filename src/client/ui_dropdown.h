#pragma once

#include "renderer.h"

#include <cstdint>
#include <optional>

// The UI kit's input dropdown (HB-0612): the panel the emoji picker and the command palette hang from a chat input,
// its selection wash and its always-visible scrollbar. The caller says which way it opens: the top-left overlay's
// input drops DOWN, the chat dialog's drops UP so the list stays inside its window.
namespace hb::client
{

	enum class dropdown_direction : std::uint8_t
	{
		down,
		up,
	};

	// A dropdown's measures. The stock values are the overlay's at chat scale; a surface drawn at another density
	// passes scaled_dropdown_metrics, and the overlay floors the scrollbar parts to whole device pixels itself.
	struct dropdown_metrics
	{
		int pad_y = 3;          // above the first row and below the last
		int pad_left = 8;       // the rows' text inset
		int row_inset = 2;      // how far the selected row's wash sits inside the panel
		int bar_inset = 3;      // the scrollbar's clearance from the panel's edges
		int track_width = 4;    // the scrollbar track
		int scroll_clear = 1;   // clear px either side of the scrubber
		int scrubber_width = 2;
		int min_scrubber = 8;   // the scrubber never shrinks below this
		int visible_rows = 6;   // the emoji list's rows at a time; the command list's ceiling is the same height
		int row_height = 19;    // one emoji row (the caller derives it from the live chat pitch)
		int wheel_rows = 3;     // emoji rows one wheel notch moves
		int wheel_pixels = 24;  // command-list px one wheel notch moves (its rows vary in height)
		int row_pad_y = 2;      // above and below a command row's text
		int description_indent = 10; // a command's description under its syntax, and a value's internal name
		int glyph_column = 16;  // the emoji glyph's fixed column, so every ":shortcode:" label starts at one x
		int glyph_gap = 10;     // between that column and the label
	};

	// `base` with every length multiplied by `factor` (rounded, never below 1 px where it was positive)
	[[nodiscard]] dropdown_metrics scaled_dropdown_metrics(const dropdown_metrics& base, float factor);

	// Where a dropdown hangs: the input's edge it meets, its column, the direction and the room past the edge.
	struct dropdown_anchor
	{
		int x = 0;
		int width = 0;
		int edge_y = 0; // the input's bottom edge (down) or top edge (up)
		dropdown_direction direction = dropdown_direction::down;
		std::optional<int> room; // the most px the panels may take past the edge; none = unbounded
	};

	// The content height a panel `offset` px past the edge may show: `wanted`, cut to the room left after the pads.
	[[nodiscard]] int dropdown_fit(const dropdown_anchor& anchor, const dropdown_metrics& metrics, int wanted, int offset);
	// whether all of `content_height` fits `offset` px past the edge (a one-line strip or notice is shown whole or not at all)
	[[nodiscard]] bool dropdown_fits(const dropdown_anchor& anchor, const dropdown_metrics& metrics, int content_height,
	                                 int offset);
	// The panel for `content_height` of rows, `offset` px past the edge (a strip already drawn there), in its direction.
	[[nodiscard]] rect dropdown_panel_rect(const dropdown_anchor& anchor, const dropdown_metrics& metrics,
	                                       int content_height, int offset);
	// Fills and outlines the panel: square where it meets the input, rounded on the far side.
	void draw_dropdown_panel(renderer& target, const rect& panel, dropdown_direction direction);
	void draw_dropdown_selection(renderer& target, const dropdown_metrics& metrics, const rect& panel, int row_y,
	                             int row_height);
	// the scrollbar track at the panel's right, `height` tall from the first row
	[[nodiscard]] rect dropdown_track(const dropdown_metrics& metrics, const rect& panel, int height);
	// A faint track and a gold scrubber for `offset` into `total`, `visible` of it shown. Any unit: the emoji list
	// counts rows, the command list pixels.
	void draw_dropdown_scrollbar(renderer& target, const dropdown_metrics& metrics, const rect& track, int visible,
	                             int total, int offset);
	// a scrubber's length on a track, floored at `min_length`
	[[nodiscard]] int scrubber_length(int track_height, int visible, int total, int min_length);

} // namespace hb::client
