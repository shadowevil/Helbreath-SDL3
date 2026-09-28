#include "tile_variant.h"

#include "asset_archives.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <exception>
#include <string>
#include <vector>

namespace hb::client
{

	bool tile_variant::load(const asset_archives& archives, std::string_view tag)
	{
		m_sheets.reset();
		m_cells.clear();

		const std::string base_prefix = "sprites/tiles_" + std::string(tag);
		const std::string json_path = "data/tiles_" + std::string(tag) + ".json";
		if (!archives.contains(json_path) || !archives.contains_group(base_prefix))
		{
			return false; // no overlay shipped with this build - not an error
		}

		try
		{
			const std::vector<std::uint8_t> json_bytes = archives.read_data(json_path);
			const nlohmann::json doc = nlohmann::json::parse(json_bytes);
			const auto& ids = doc.at("tile_ids");
			// the k-th covered tile_id sits at cell tile_sheet_cell_of(k+1) in the overlay pak (the same
			// packing build_tiles uses), so a tile_id's position in this list is the only mapping we need
			for (std::size_t k = 0; k < ids.size(); ++k)
			{
				const auto tile_id = ids[k].get<std::uint16_t>();
				m_cells[tile_id] = hb::shared::game::tile_sheet_cell_of(static_cast<std::uint16_t>(k + 1));
			}
			m_sheets.emplace(archives, base_prefix); // tile_sheet_set loads the split group from the archive set
		}
		catch (const std::exception& error)
		{
			hb::log::warning("tile variant overlay '{}' unavailable: {}", json_path, error.what());
			m_sheets.reset();
			m_cells.clear();
			return false;
		}

		hb::log::info("tile variant overlay loaded: {} tile_ids ({})", m_cells.size(), base_prefix);
		return true;
	}

} // namespace hb::client
