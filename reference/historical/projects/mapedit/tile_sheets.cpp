#include "tile_sheets.h"

#include "shared/game/tile_registry.h"
#include "shared/util/log.h"

#include <SDL3/SDL.h>
#include <stb/stb_image.h>

namespace hb::tools::mapedit
{

tile_sheets::tile_sheets(SDL_Renderer* renderer, const std::filesystem::path& tiles_pak_path)
	: m_renderer(renderer), m_pak(hb::shared::pak::load_split(tiles_pak_path))
{
	// load_split spans the size-capped parts (tiles1.pak, tiles2.pak, ...) the asset compiler now
	// writes, concatenating them in order so the global sprite index tile_sheet_cell_of yields is
	// preserved across the split - exactly as the client's tile_sheet_set loads them. A single
	// un-split tiles.pak still loads (load_split falls back to it).
	m_sheets.resize(m_pak.sprites.size());
	for (const hb::shared::pak::sprite& sheet : m_pak.sprites)
	{
		m_total_tiles += sheet.frames.size();
	}
	log::info("tile pak loaded: {} sheets, {} tiles", m_sheets.size(), m_total_tiles);
}

tile_sheets::~tile_sheets()
{
	for (sheet_texture& sheet : m_sheets)
	{
		if (sheet.texture != nullptr) SDL_DestroyTexture(sheet.texture);
	}
}

SDL_Texture* tile_sheets::ensure_sheet(std::uint16_t sheet_index)
{
	sheet_texture& sheet = m_sheets[sheet_index];
	if (sheet.attempted) return sheet.texture;
	sheet.attempted = true;

	const std::vector<std::uint8_t>& image = m_pak.sprites[sheet_index].image_data;
	int width = 0;
	int height = 0;
	int channels = 0;
	stbi_uc* pixels = stbi_load_from_memory(image.data(), static_cast<int>(image.size()), &width,
	                                        &height, &channels, 4);
	if (pixels == nullptr)
	{
		log::error("tile sheet {} decode failed: {}", sheet_index, stbi_failure_reason());
		return nullptr;
	}

	SDL_Texture* texture = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA32,
	                                         SDL_TEXTUREACCESS_STATIC, width, height);
	if (texture != nullptr)
	{
		SDL_UpdateTexture(texture, nullptr, pixels, width * 4);
		SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
		SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_NEAREST); // pixel-art: no smoothing
		sheet.texture = texture;
		sheet.width = width;
		sheet.height = height;
	}
	else
	{
		log::error("tile sheet {} texture creation failed: {}", sheet_index, SDL_GetError());
	}

	stbi_image_free(pixels);
	return sheet.texture;
}

bool tile_sheets::resolve(std::uint16_t tile_id, resolved_tile& out)
{
	out = resolved_tile{};
	if (tile_id == hb::shared::game::tile_registry::none || tile_id > m_total_tiles) return false;

	const hb::shared::game::tile_sheet_cell cell = hb::shared::game::tile_sheet_cell_of(tile_id);
	if (cell.sprite >= m_sheets.size()) return false;
	const std::vector<hb::shared::pak::sprite_frame>& frames = m_pak.sprites[cell.sprite].frames;
	if (cell.frame >= frames.size()) return false;

	out.texture = ensure_sheet(cell.sprite);
	out.frame = frames[cell.frame];
	out.sheet_width = m_sheets[cell.sprite].width;
	out.sheet_height = m_sheets[cell.sprite].height;
	return true;
}

} // namespace hb::tools::mapedit
