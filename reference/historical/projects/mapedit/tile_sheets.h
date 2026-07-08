#pragma once

#include "shared/game/pak.h"

#include <cstdint>
#include <filesystem>
#include <vector>

struct SDL_Renderer;
struct SDL_Texture;

namespace hb::tools::mapedit
{

// The art for one tile_id: the GPU texture of its sheet plus the pixel rect of its cell
// within that sheet. texture is null when the sheet has not decoded (callers skip drawing).
struct resolved_tile
{
	SDL_Texture* texture = nullptr;
	hb::shared::pak::sprite_frame frame; // x/y/width/height within the sheet
	int sheet_width = 0;
	int sheet_height = 0;
};

// Owns tiles.pak and turns a tile_id into drawable art. A tile_id resolves to a (sheet, frame)
// cell by the registry arithmetic (tile_sheet_cell_of); the cell's pixel rect comes from the
// pak's per-sheet frame table. Sheets are large PNGs (up to 1000 32x32 cells each), so they
// are stb-decoded and uploaded to one SDL texture lazily, on first use, and cached - browsing
// the palette only decodes the sheets actually scrolled into view.
class tile_sheets
{
public:
	tile_sheets(SDL_Renderer* renderer, const std::filesystem::path& tiles_pak_path);
	~tile_sheets();

	tile_sheets(const tile_sheets&) = delete;
	tile_sheets& operator=(const tile_sheets&) = delete;

	// Highest valid tile_id (== total registered tiles across all sheets). Valid ids are 1..n.
	[[nodiscard]] std::size_t total_tiles() const { return m_total_tiles; }

	// Resolves a tile_id to its art, decoding/uploading its sheet on demand. Returns false for
	// tile_id 0, an out-of-range id, or a frame the pak does not contain.
	[[nodiscard]] bool resolve(std::uint16_t tile_id, resolved_tile& out);

private:
	struct sheet_texture
	{
		SDL_Texture* texture = nullptr;
		int width = 0;
		int height = 0;
		bool attempted = false; // decode tried (success or failure) - never retried
	};

	SDL_Texture* ensure_sheet(std::uint16_t sheet_index);

	SDL_Renderer* m_renderer;
	hb::shared::pak::pak_file m_pak;
	std::vector<sheet_texture> m_sheets;
	std::size_t m_total_tiles = 0;
};

} // namespace hb::tools::mapedit
