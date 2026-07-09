#pragma once

#include "asset_archives.h"

#include "shared/game/sprite_sheet.h"

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace hb::client
{

// One RGBA tile sheet's pixels, handed out for atlas packing.
struct decoded_tile_sheet
{
	std::vector<std::uint8_t> pixels; // RGBA, width * height * 4
	int width = 0;
	int height = 0;
	bool loaded = false;
	bool failed = false;
};

// Loads a tile sheet GROUP from the mounted archive set (a split "<base>1", "<base>2", ... group) and
// hands its sheets out on demand. The archive already stores decoded RGBA, so this no longer runs stb;
// the pixels are the group's own buffers, moved out on first request. Shared by the tile atlas and the
// holiday-overlay path (tile_variant). Move-only (owns the sheet buffers).
class tile_sheet_set
{
public:
	// Loads the split group (e.g. base "sprites/tiles"). An empty/absent group yields zero sheets.
	tile_sheet_set(const asset_archives& archives, std::string_view base_prefix);

	tile_sheet_set(tile_sheet_set&&) = default;
	tile_sheet_set& operator=(tile_sheet_set&&) = default;
	tile_sheet_set(const tile_sheet_set&) = delete;
	tile_sheet_set& operator=(const tile_sheet_set&) = delete;

	[[nodiscard]] std::size_t sprite_count() const { return m_sheets.size(); }

	// The frame table of sheet `index` (the atlas packer reads a cell's frame rect from here).
	[[nodiscard]] const std::vector<hb::shared::sprite_sheet::sprite_frame>& frames_at(std::size_t index) const
	{
		return m_sheets[index].frames;
	}

	// The RGBA pixels of sheet `index`, materialized on first request (nullptr, logged once, when the index
	// is out of range or the sheet is an empty/gap slot).
	[[nodiscard]] const decoded_tile_sheet* decoded(std::size_t sprite_index);

private:
	std::vector<loaded_sprite> m_sheets;         // the group's sheets (frames + rgba), rgba moved into cache below
	std::vector<decoded_tile_sheet> m_decoded;   // lazy per-sheet pixel views (rgba moved out of m_sheets)
};

} // namespace hb::client
