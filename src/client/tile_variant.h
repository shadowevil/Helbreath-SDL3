#pragma once

#include "tile_sheet_set.h"

#include "shared/game/tile_registry.h"

#include <cstdint>
#include <optional>
#include <string_view>
#include <unordered_map>

namespace hb::client
{

	// A sparse tile re-skin overlay (the warehouse holiday ground): a small tile pak plus the tile_ids it
	// replaces, held ready for the server to switch on. A missing pair just never overrides anything.
	class tile_variant
	{
	public:
		// Loads "sprites/tiles_<tag>" and its tile_id list "data/tiles_<tag>.json"; false and empty when the
		// pair is absent or unreadable.
		bool load(const asset_archives& archives, std::string_view tag);

		[[nodiscard]] bool is_loaded() const { return m_sheets.has_value() && !m_cells.empty(); }

		// The overlay's sheets, decoded on demand (only valid when is_loaded()).
		[[nodiscard]] tile_sheet_set& sheets() { return *m_sheets; }

		// tile_id -> its cell in the overlay pak, for exactly the tile_ids this overlay replaces.
		[[nodiscard]] const std::unordered_map<std::uint16_t, hb::shared::game::tile_sheet_cell>& cells() const
		{
			return m_cells;
		}

	private:
		static constexpr std::string_view sheet_group_prefix = "sprites/tiles_";
		static constexpr std::string_view tile_list_prefix = "data/tiles_";
		static constexpr std::string_view tile_list_extension = ".json";
		static constexpr std::string_view tile_ids_key = "tile_ids";

		std::optional<tile_sheet_set> m_sheets;
		std::unordered_map<std::uint16_t, hb::shared::game::tile_sheet_cell> m_cells;
	};

} // namespace hb::client
