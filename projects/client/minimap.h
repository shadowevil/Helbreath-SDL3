#pragma once

#include "renderer.h"
#include "tile_atlas.h"
#include "tile_sheet_set.h"

#include "shared/game/map_file.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace hb::client
{

// Discrete minimap zoom modes, ordered zoomed-out -> zoomed-in. The mouse wheel cycles between them.
//   full_map   - the whole map fit to the widget; the player cursor moves freely within it.
//   two_by_two - a 2x2-chunk window, player-centered (the default).
//   one_chunk  - a single-chunk window, player-centered (closest).
enum class minimap_zoom : std::uint8_t
{
	full_map,
	two_by_two,
	one_chunk,
};

// A WoW-style, player-centered, zoomable minimap, built without freezing the game. Two tiers, both
// box-average (a deliberate fidelity decision):
//   - A low-res whole-map COARSE BASE, box-downsampled, baked INCREMENTALLY across frames (a band of
//     map rows per update) so entering a map never stalls. Used for full_map mode.
//   - A LIVE-ATLAS fine tier for the zoomed-in modes: the chunk-sized window around the player is
//     drawn straight from the per-map GPU atlas (sliding as the player moves, so it straddles up to
//     four chunks at a chunk corner) - no per-chunk textures, nothing held beyond the current view.
//
// Zoomed in, the player cursor sits at the widget center and the world slides under it; zoomed fully
// out, the map is fixed and the cursor moves to the player's real position. Before `begin_build`
// binds a map, the minimap is empty (`is_empty()`) and draw is a safe no-op.
class minimap
{
public:
	// Sets up an incremental coarse-base bake for the map and takes ownership of the shared tile
	// sheets (kept until the bake completes). map must outlive the minimap (the in-world screen owns
	// both). Resets the zoom mode to the default. Does no heavy work itself - update() fills the base.
	void begin_build(tile_sheet_set sheets, const hb::shared::game::map_data& map);

	// Advances the incremental coarse-base bake (bounded work per frame). No-op once complete.
	void update(renderer& target);

	// Draws the minimap into widget_rect for the player's tile. No-op while empty (before begin_build).
	void draw(renderer& target, const rect& widget_rect, int player_tile_x, int player_tile_y,
	          tile_atlas& atlas);

	// Steps the zoom mode: positive = zoom in (toward one chunk), negative = out (toward the full map).
	void cycle_zoom(int steps);

	[[nodiscard]] bool is_empty() const { return m_map == nullptr; }

private:
	void bake_tile(int tile_x, int tile_y);
	void upload_coarse(renderer& target);
	// Both tiers draw a window centered on (center_x, center_y) tile coords at the given on-screen
	// pixels-per-tile zoom.
	void draw_coarse(renderer& target, const rect& widget, double center_x, double center_y, double zoom);
	void draw_live(renderer& target, const rect& widget, double center_x, double center_y, double zoom,
	               tile_atlas& atlas);

	const hb::shared::game::map_data* m_map = nullptr; // non-owning; the in-world screen owns it
	std::optional<tile_sheet_set> m_sheets;            // held only while the incremental bake runs

	std::vector<std::uint8_t> m_coarse; // RGBA whole-map overview being filled (freed once complete)
	std::unique_ptr<texture> m_coarse_texture;
	int m_coarse_width = 0;  // pixels
	int m_coarse_height = 0;
	int m_coarse_px = 1;     // pixels per tile in the coarse base
	int m_bake_row = 0;      // next map tile-row to bake
	int m_rows_per_update = 1;
	int m_updates_since_upload = 0;
	bool m_coarse_complete = false;

	minimap_zoom m_view_mode = minimap_zoom::two_by_two;

#ifdef DEF_CLAUDE_TESTING
	int m_bands_baked = 0;        // incremental coarse-base bands (one per filling frame)
	double m_bake_total_ms = 0.0; // accumulated coarse-base bake time across all bands
#endif
};

} // namespace hb::client
