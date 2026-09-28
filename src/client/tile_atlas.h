#pragma once

#include "renderer.h"
#include "sprite.h"
#include "tile_sheet_set.h"

#include "shared/game/tile_registry.h"

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace hb::client
{

	// A per-map GPU tile atlas: the only tile art the active map ever holds on the GPU.
	//
	// From the runtime tile pak (stage/client/sprites/tiles.pak) and the set of tile_ids a map actually
	// uses, build() decodes just those 32x32 cells and packs them into ONE texture uploaded once. A
	// tile is then drawn with a single sub-rect blit. tile_id 0 ("no tile") and any id the map does
	// not use draw nothing. A default-constructed atlas (or a failed build) is empty - every draw is
	// a safe no-op, so a missing tile pak degrades to no ground, never a crash.
	class tile_atlas
	{
	public:
		// Builds the atlas for the distinct, non-zero tile_ids in used_tile_ids (duplicates and 0 are
		// ignored), decoding cells through the shared sheet set (decoded at most once for atlas+minimap).
		// Returns false (after logging) on decode failure; the atlas is then left empty. The renderer owns
		// the resulting texture for the atlas's lifetime.
		//
		// When override_sheets and override_cells are given, any used tile_id present in override_cells is
		// decoded from override_sheets at that cell instead of the main pak - the seasonal re-skin overlay
		// (e.g. the holiday warehouse ground). Both null = the normal ground everywhere.
		[[nodiscard]] bool build(
			renderer& target, tile_sheet_set& sheets, const std::vector<std::uint16_t>& used_tile_ids,
			tile_sheet_set* override_sheets = nullptr,
			const std::unordered_map<std::uint16_t, hb::shared::game::tile_sheet_cell>* override_cells = nullptr);

		// Draws tile_id's cell with its top-left at (dest_x, dest_y). Unknown / 0 id: no-op.
		void draw(renderer& target, std::uint16_t tile_id, int dest_x, int dest_y);

		// Draws tile_id's cell scaled into a destination rectangle (the minimap's live-atlas tier).
		void draw_scaled(renderer& target, std::uint16_t tile_id, const rect& dest);

		[[nodiscard]] bool is_empty() const { return m_atlas.is_empty(); }
		[[nodiscard]] std::size_t tile_count() const { return m_tile_to_frame.size(); }

	private:
		sprite m_atlas;
		std::unordered_map<std::uint16_t, std::size_t> m_tile_to_frame;
	};

} // namespace hb::client
