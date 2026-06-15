#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace hb::tools::mapedit
{

// One ground tile is 32x32 pixels (the 1999 Helbreath tile size; matches the runtime client).
inline constexpr int tile_pixels = 32;

// Uniform zoom keeps every tile square (the user's "4:3 for all maps and assets" rule: assets
// are never stretched - a single scale factor applies to both axes). Clamped to a sane range.
inline constexpr float min_zoom = 0.125f;
inline constexpr float max_zoom = 16.0f;

// The editing tools in the left toolbox.
enum class tool : std::uint8_t
{
	brush,   // paint the foreground tile
	dropper, // sample a tile into the foreground slot
	eraser,  // revert a tile to the original map's tile
	blocker, // paint the non-walkable (blocked) attribute (stroke direction from the first cell)
	clone,   // capture a rectangle of tiles and stamp it elsewhere
};

// A captured rectangle of tile ids that the clone tool stamps. Row-major, x fastest.
struct clone_clip
{
	int width = 0;
	int height = 0;
	std::vector<std::uint16_t> tiles;

	[[nodiscard]] bool valid() const
	{
		return width > 0 && height > 0 &&
		       tiles.size() == static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
	}

	void clear()
	{
		width = 0;
		height = 0;
		tiles.clear();
	}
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

	// The clone tool's captured selection (empty until the user picks one).
	clone_clip clip;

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
