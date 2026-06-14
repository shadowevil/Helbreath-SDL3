#pragma once

#include "shared/game/pak.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace hb::client
{

// One decoded RGBA tile sheet from the tile pak (decoded at most once, on first use).
struct decoded_tile_sheet
{
	std::vector<std::uint8_t> pixels; // RGBA, width * height * 4
	int width = 0;
	int height = 0;
	bool loaded = false;
	bool failed = false;
};

// Loads a tile pak once and decodes its sheets lazily on demand, caching them. Shared by the tile
// atlas and the minimap so a given sheet is decoded at most once for both (no double work). Move-only
// (owns the decoded buffers); the minimap takes ownership while it bakes incrementally, then frees it.
class tile_sheet_set
{
public:
	// Loads the pak. Throws std::runtime_error if it cannot be read.
	explicit tile_sheet_set(const std::filesystem::path& pak_path);

	tile_sheet_set(tile_sheet_set&&) = default;
	tile_sheet_set& operator=(tile_sheet_set&&) = default;
	tile_sheet_set(const tile_sheet_set&) = delete;
	tile_sheet_set& operator=(const tile_sheet_set&) = delete;

	[[nodiscard]] std::size_t sprite_count() const { return m_pak.sprites.size(); }
	[[nodiscard]] const hb::shared::pak::sprite& sprite_at(std::size_t index) const
	{
		return m_pak.sprites[index];
	}

	// Lazily decodes (and caches) the sheet for sprite_index. Returns nullptr (logged once) when the
	// index is out of range or the image fails to decode.
	[[nodiscard]] const decoded_tile_sheet* decoded(std::size_t sprite_index);

private:
	hb::shared::pak::pak_file m_pak;
	std::vector<decoded_tile_sheet> m_sheets;
};

} // namespace hb::client
