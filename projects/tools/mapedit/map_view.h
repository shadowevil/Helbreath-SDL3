#pragma once

#include "editor_state.h"

#include <SDL3/SDL.h>

#include <cstddef>
#include <unordered_set>

namespace hb::tools::mapedit
{

class map_document;
class tile_sheets;

// The canvas camera: a uniform zoom and a world-pixel center, mapping the editable map onto
// the central viewport rect. World pixels are tile*tile_pixels. The view fills the available
// central area (no letterboxing); a single zoom factor keeps every tile square.
class map_view
{
public:
	void set_viewport(const SDL_FRect& rect) { m_viewport = rect; }
	[[nodiscard]] const SDL_FRect& viewport() const { return m_viewport; }
	[[nodiscard]] float zoom() const { return m_zoom; }

	// Centers on a freshly opened map and picks an initial zoom that frames it.
	void frame_map(int map_width, int map_height);

	// Alt + wheel: zoom in (+1) / out (-1) anchored at the cursor so the tile under the
	// pointer stays put.
	void zoom_at(float screen_x, float screen_y, int wheel_steps);

	// Space + drag: pan by a screen-space delta (the map follows the cursor).
	void pan(float screen_dx, float screen_dy);

	// Screen pixel -> tile coordinate (floored). Returns whether the point is inside the
	// viewport rect; the caller still checks map bounds.
	bool screen_to_tile(float screen_x, float screen_y, int& tile_x, int& tile_y) const;

	// The on-screen rect of a tile cell at the current zoom/pan.
	[[nodiscard]] SDL_FRect tile_screen_rect(int tile_x, int tile_y) const;

	// Draws the ground tiles, then the enabled attribute overlays, then an optional grid,
	// clipped to the viewport by the caller.
	void render_map(SDL_Renderer* renderer, tile_sheets& sheets, const map_document& document,
	                const editor_state& state) const;

	// Draws the active tool's hover outline (and the brush's tile ghost, or the clone clip
	// ghost) at the hovered cell.
	void render_cursor(SDL_Renderer* renderer, tile_sheets& sheets, const map_document& document,
	                   const editor_state& state, int hover_tile_x, int hover_tile_y) const;

	// Ghosts the current stamp pattern with its top-left at (anchor_tile_x, anchor_tile_y).
	void render_pattern_ghost(SDL_Renderer* renderer, tile_sheets& sheets, const tile_pattern& pattern,
	                          int anchor_tile_x, int anchor_tile_y) const;

	// Highlights an irregular selection (a set of background cell indices).
	void render_selection(SDL_Renderer* renderer, const std::unordered_set<std::size_t>& cells,
	                      int map_width) const;

private:
	[[nodiscard]] double world_x_at_screen(float screen_x) const;
	[[nodiscard]] double world_y_at_screen(float screen_y) const;
	[[nodiscard]] float screen_x_of_world(double world_x) const;
	[[nodiscard]] float screen_y_of_world(double world_y) const;

	SDL_FRect m_viewport{0.0f, 0.0f, 1.0f, 1.0f};
	double m_center_world_x = 0.0;
	double m_center_world_y = 0.0;
	float m_zoom = 1.0f;
};

} // namespace hb::tools::mapedit
