#pragma once

#include "amd_map.h"
#include "override.h"
#include "tile_art.h"

#include <SDL3/SDL.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace hb::tools::mapedit
{

// One map placed on the unbounded canvas. Position is in world tiles (signed - the
// canvas has no origin bias and no size; bounds exist only when something is exported).
struct placement
{
	amd_map map;
	int tile_x = 0;
	int tile_y = 0;
	SDL_Texture* overview = nullptr;  // 1 px per tile, average tile colors
	SDL_Texture* attribute_overlay = nullptr; // 1 px per tile, blocked/teleport/farm tint
};

struct view_options
{
	bool show_attributes = false;
	bool show_teleports = true;
	bool show_placement_borders = true;
	bool show_overrides = true; // yellow synthesized-tile highlight / red failed zones
};

// What the cursor is over - feeds the inspector.
struct hover_info
{
	const placement* over = nullptr;
	int world_tile_x = 0;
	int world_tile_y = 0;
	int local_x = 0;
	int local_y = 0;
};

// The composition canvas: placements + camera + rendering. Zoomed in (>= the true-tile
// threshold) it draws real tile art for the visible window only; zoomed out it draws the
// per-placement overview textures - drags stay texture-quad moves at every zoom level.
class canvas
{
public:
	explicit canvas(SDL_Renderer& renderer);
	~canvas();

	canvas(const canvas&) = delete;
	canvas& operator=(const canvas&) = delete;

	// Adds a map at the given world tile position, building its cached textures.
	placement& add(amd_map&& map, tile_art& art, int tile_x, int tile_y);
	void remove(const placement* target);
	void clear();

	const std::vector<std::unique_ptr<placement>>& placements() const { return m_placements; }
	placement* find(const std::string& map_name);

	// Topmost placement under a world tile (later placements draw on top).
	placement* pick(int world_tile_x, int world_tile_y);

	// Bounding box of all placements in world tiles - the "current max map size".
	std::optional<tile_rect> bounding_box() const;

	void render(tile_art& art, const override_store* overrides, const view_options& options,
	            const placement* selected, int viewport_width, int viewport_height);

	// camera ------------------------------------------------------------------
	void set_viewport_center(double world_pixel_x, double world_pixel_y);
	void pan_by_screen_delta(float delta_x, float delta_y);
	void zoom_at(float screen_x, float screen_y, float wheel_steps,
	             int viewport_width, int viewport_height);
	void frame_all(int viewport_width, int viewport_height); // fit every placement on screen
	double zoom() const { return m_zoom; }
	void set_zoom(double zoom);

	// transforms --------------------------------------------------------------
	void screen_to_world(float screen_x, float screen_y, int viewport_width, int viewport_height,
	                     double& world_x, double& world_y) const;
	void world_to_screen(double world_x, double world_y, int viewport_width, int viewport_height,
	                     float& screen_x, float& screen_y) const;

	hover_info hover_at(float screen_x, float screen_y, int viewport_width, int viewport_height);

	static constexpr int tile_pixels = 32; // one tile = 32x32 px in world space
	// below this many screen pixels per tile, cached overview textures replace the
	// per-tile pass (shared with the app's brush rendering)
	static constexpr double true_tile_threshold_pixels = 16.0;

private:
	void render_placement_tiles(const placement& placed, tile_art& art,
	                            int viewport_width, int viewport_height);
	void render_placement_overview(const placement& placed, int viewport_width, int viewport_height);
	void render_region_tiles(const override_region& region, tile_art& art,
	                         int viewport_width, int viewport_height);
	SDL_FRect placement_screen_rect(const placement& placed,
	                                int viewport_width, int viewport_height) const;
	SDL_FRect zone_screen_rect(const tile_rect& zone,
	                           int viewport_width, int viewport_height) const;

	SDL_Renderer& m_renderer;
	std::vector<std::unique_ptr<placement>> m_placements;

	// camera: world pixel at the viewport center + screen pixels per world pixel
	double m_center_x = 0.0;
	double m_center_y = 0.0;
	double m_zoom = 1.0;
};

} // namespace hb::tools::mapedit
