#pragma once

#include "tile_sheet_set.h"

#include "shared/game/tile_registry.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <unordered_map>

namespace hb::client
{

// A sparse tile re-skin overlay (e.g. the warehouse holiday ground): a small standalone tile pak plus
// the exact set of tile_ids it replaces, baked by 'assetc tiles-variant'. When active, the tile atlas
// reads those tile_ids' 32x32 cells from here instead of the main tile pak; when dormant it is simply
// held in memory, ready for the server to switch on - so a seasonal swap costs one tiny pak, not a
// second full tile set. A missing pak/sidecar is non-fatal: the overlay just never overrides anything.
class tile_variant
{
public:
	// Loads the overlay pak (load_split, falling back to a single file) and its sidecar list of
	// tile_ids. Returns false and stays empty on an absent / unreadable / malformed pair (logged once);
	// safe to call when the files do not exist.
	bool load(const std::filesystem::path& pak_path, const std::filesystem::path& json_path);

	[[nodiscard]] bool is_loaded() const { return m_sheets.has_value() && !m_cells.empty(); }

	// The overlay's sheets, decoded on demand (only valid when is_loaded()).
	[[nodiscard]] tile_sheet_set& sheets() { return *m_sheets; }

	// tile_id -> its cell in the overlay pak, for exactly the tile_ids this overlay replaces.
	[[nodiscard]] const std::unordered_map<std::uint16_t, hb::shared::game::tile_sheet_cell>& cells() const
	{
		return m_cells;
	}

private:
	std::optional<tile_sheet_set> m_sheets;
	std::unordered_map<std::uint16_t, hb::shared::game::tile_sheet_cell> m_cells;
};

} // namespace hb::client
