#pragma once

#include "layers.h"

#include <cstdint>

namespace hb::tools::mapedit
{

// One ground tile is 32x32 pixels (the 1999 Helbreath tile size; matches the runtime client).
inline constexpr int tile_pixels = 32;

// Uniform zoom keeps every tile square (the user's "4:3 for all maps and assets" rule: assets
// are never stretched - a single scale factor applies to both axes). Clamped to a sane range.
inline constexpr float min_zoom = 0.125f;
inline constexpr float max_zoom = 16.0f;

// The editing tools in the left toolbox. All tools edit the ACTIVE LAYER; the loaded map is a
// locked background. select/stamp replace the old rectangular clone with an irregular flow.
enum class tool : std::uint8_t
{
	brush,   // paint the foreground tile onto the active layer
	dropper, // sample the composited tile into the foreground slot
	eraser,  // clear the active layer's cell (reveal what is beneath)
	blocker, // paint the non-walkable (blocked) attribute (stroke direction from the first cell)
	select,  // free paint-select cells into an irregular selection (Shift+drag removes)
	stamp,   // place the current pattern onto the active layer
};

// Which per-tile attribute overlays are drawn over the canvas.
struct overlay_flags
{
	bool blocked = false;
	bool farm = false;
	bool water = false;

	[[nodiscard]] bool any() const { return blocked || farm || water; }
};

// All editor interaction state that the UI panels and the canvas share. Plain data, no m_.
struct editor_state
{
	tool active = tool::brush;

	// Photoshop-style foreground/background tile slots; the brush paints the foreground and
	// the two are swapped with the X key or the swap button. tile_id 0 means "empty".
	std::uint16_t foreground_tile = 1;
	std::uint16_t background_tile = 0;

	overlay_flags overlays;
	bool show_grid = false;

	// The stamp tool's current pattern: either a live capture from the selection or a pattern
	// loaded from the saved library.
	tile_pattern current_pattern;

	// Palette navigation: a middle-click on the canvas asks the tile box to scroll to a tile
	// and highlight it WITHOUT selecting it. scroll_to_tile is consumed (reset) once applied.
	std::uint16_t scroll_to_tile = 0;
	std::uint16_t highlight_tile = 0;

	void swap_slots()
	{
		const std::uint16_t temp = foreground_tile;
		foreground_tile = background_tile;
		background_tile = temp;
	}
};

} // namespace hb::tools::mapedit
