#pragma once

#include "shared/game/tile_registry.h"

#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace hb::tools::mapedit
{

// Everything the editor needs from a chosen CLIENT FOLDER (the runtime asset root). The
// folder is treated exactly as the client treats it: tiles at <root>/sprites/tiles.pak, maps
// at <root>/maps/*.map. The tile registry is pipeline/analysis data (not part of a client
// deploy), so it is loaded separately from docs/analysis/map_data/tile_registry.json under the
// repo root. Construction validates the layout and indexes the maps by their in-file internal
// name; it throws std::runtime_error when the folder is not a usable client root.
class client_assets
{
public:
	explicit client_assets(const std::filesystem::path& client_folder);

	[[nodiscard]] const std::filesystem::path& folder() const { return m_folder; }
	[[nodiscard]] const std::filesystem::path& tiles_pak_path() const { return m_tiles_pak; }
	[[nodiscard]] const std::filesystem::path& maps_dir() const { return m_maps_dir; }

	// Map internal names, sorted, for the File menu.
	[[nodiscard]] const std::vector<std::string>& map_names() const { return m_map_names; }

	// Path of a map by internal name, or nullptr if unknown.
	[[nodiscard]] const std::filesystem::path* map_path(std::string_view internal_name) const;

	// Tile provenance lookup (floor_id / category) for the info panel. May be empty if the
	// registry file was missing or unreadable; that is non-fatal.
	[[nodiscard]] const hb::shared::game::tile_registry& registry() const { return m_registry; }

private:
	std::filesystem::path m_folder;
	std::filesystem::path m_tiles_pak;
	std::filesystem::path m_maps_dir;
	std::filesystem::path m_registry_path;
	std::vector<std::string> m_map_names;
	std::map<std::string, std::filesystem::path, std::less<>> m_map_paths;
	hb::shared::game::tile_registry m_registry;
};

} // namespace hb::tools::mapedit
