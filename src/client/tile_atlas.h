#pragma once

#include "renderer.h"
#include "sprite.h"
#include "tile_sheet_set.h"

#include "shared/game/tile_registry.h"

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::client
{

	// The active map's only tile art on the GPU: the cells its tile_ids use, packed into one texture. An
	// empty atlas (default or failed build) draws nothing, so a missing tile pak means no ground, not a crash.
	class tile_atlas
	{
	public:
		// Packs the distinct non-zero tile_ids through the shared sheet set; false (atlas left empty) on a
		// decode failure. A tile_id in override_cells reads from override_sheets instead - the seasonal overlay.
		[[nodiscard]] bool build(
			renderer& target, tile_sheet_source& sheets, const std::vector<std::uint16_t>& used_tile_ids,
			tile_sheet_source* override_sheets = nullptr,
			const std::unordered_map<std::uint16_t, hb::shared::game::tile_sheet_cell>* override_cells = nullptr);

		// Draws tile_id's cell with its top-left at (dest_x, dest_y). Unknown / 0 id: no-op.
		void draw(renderer& target, std::uint16_t tile_id, int dest_x, int dest_y);

		// Draws tile_id's cell scaled into a destination rectangle (the minimap's live-atlas tier).
		void draw_scaled(renderer& target, std::uint16_t tile_id, const rect& dest);

		[[nodiscard]] bool is_empty() const { return m_atlas.is_empty(); }
		[[nodiscard]] std::size_t tile_count() const { return m_tile_to_frame.size(); }

	private:
		static constexpr std::string_view atlas_sprite_name = "map_atlas";

		// Asks each source for the sheets the ids resolve to, before any is read.
		static void request_sheets(
			const std::vector<std::uint16_t>& ids, tile_sheet_source& sheets, tile_sheet_source* override_sheets,
			const std::unordered_map<std::uint16_t, hb::shared::game::tile_sheet_cell>* override_cells);
		static constexpr std::size_t bytes_per_kilobyte = 1024;

		sprite m_atlas;
		std::unordered_map<std::uint16_t, std::size_t> m_tile_to_frame;
	};

} // namespace hb::client
