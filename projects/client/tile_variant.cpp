#include "tile_variant.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <exception>
#include <fstream>
#include <system_error>

namespace hb::client
{

bool tile_variant::load(const std::filesystem::path& pak_path, const std::filesystem::path& json_path)
{
	m_sheets.reset();
	m_cells.clear();

	std::error_code ec;
	if (!std::filesystem::exists(json_path, ec) || !std::filesystem::exists(pak_path, ec))
	{
		return false; // no overlay shipped with this build - not an error
	}

	try
	{
		std::ifstream file(json_path);
		const nlohmann::json doc = nlohmann::json::parse(file);
		const auto& ids = doc.at("tile_ids");
		// the k-th covered tile_id sits at cell tile_sheet_cell_of(k+1) in the overlay pak (the same
		// packing build_tiles uses), so a tile_id's position in this list is the only mapping we need
		for (std::size_t k = 0; k < ids.size(); ++k)
		{
			const auto tile_id = ids[k].get<std::uint16_t>();
			m_cells[tile_id] = hb::shared::game::tile_sheet_cell_of(static_cast<std::uint16_t>(k + 1));
		}
		m_sheets.emplace(pak_path); // tile_sheet_set's ctor load_splits the pak; throws if unreadable
	}
	catch (const std::exception& error)
	{
		hb::log::warning("tile variant overlay '{}' unavailable: {}", json_path.string(), error.what());
		m_sheets.reset();
		m_cells.clear();
		return false;
	}

	hb::log::info("tile variant overlay loaded: {} tile_ids ({})", m_cells.size(), pak_path.filename().string());
	return true;
}

} // namespace hb::client
