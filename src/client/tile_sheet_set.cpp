#include "tile_sheet_set.h"

#include "shared/util/log.h"

#include <utility>

namespace hb::client
{

tile_sheet_set::tile_sheet_set(const asset_archives& archives, std::string_view base_prefix)
	: m_sheets(archives.load_split_group(base_prefix)), m_decoded(m_sheets.size())
{
}

const decoded_tile_sheet* tile_sheet_set::decoded(std::size_t sprite_index)
{
	if (sprite_index >= m_decoded.size())
	{
		return nullptr;
	}
	decoded_tile_sheet& sheet = m_decoded[sprite_index];
	if (sheet.loaded)
	{
		return &sheet;
	}
	if (sheet.failed)
	{
		return nullptr;
	}

	loaded_sprite& source = m_sheets[sprite_index];
	if (source.empty())
	{
		hb::log::error("tile sheet {}: empty/gap slot", sprite_index);
		sheet.failed = true;
		return nullptr;
	}
	// the archive already decoded the pixels to RGBA8 - move the buffer out (frames stay for frames_at)
	sheet.pixels = std::move(source.rgba);
	sheet.width = source.width;
	sheet.height = source.height;
	sheet.loaded = true;
	return &sheet;
}

} // namespace hb::client
