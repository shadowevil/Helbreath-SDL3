#include "tile_sheet_set.h"

#include "shared/util/log.h"

#include <stb/stb_image.h>

namespace hb::client
{
namespace
{
constexpr int rgba_bytes = 4; // bytes per RGBA pixel
} // namespace

tile_sheet_set::tile_sheet_set(const std::filesystem::path& pak_path)
	: m_pak(hb::shared::pak::load_split(pak_path)), m_sheets(m_pak.sprites.size())
{
}

const decoded_tile_sheet* tile_sheet_set::decoded(std::size_t sprite_index)
{
	if (sprite_index >= m_sheets.size())
	{
		return nullptr;
	}
	decoded_tile_sheet& sheet = m_sheets[sprite_index];
	if (sheet.loaded)
	{
		return &sheet;
	}
	if (sheet.failed)
	{
		return nullptr;
	}

	const hb::shared::pak::sprite& source = m_pak.sprites[sprite_index];
	int channels = 0;
	stbi_uc* pixels = stbi_load_from_memory(source.image_data.data(),
	                                        static_cast<int>(source.image_data.size()), &sheet.width,
	                                        &sheet.height, &channels, 4);
	if (pixels == nullptr)
	{
		hb::log::error("tile sheet {}: decode failed: {}", sprite_index, stbi_failure_reason());
		sheet.failed = true;
		return nullptr;
	}
	sheet.pixels.assign(pixels, pixels + static_cast<std::size_t>(sheet.width) * sheet.height * rgba_bytes);
	stbi_image_free(pixels);
	sheet.loaded = true;
	return &sheet;
}

} // namespace hb::client
