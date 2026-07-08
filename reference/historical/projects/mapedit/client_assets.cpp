#include "client_assets.h"

#include "shared/game/map_file.h"
#include "shared/util/log.h"

#include <algorithm>
#include <format>
#include <stdexcept>
#include <system_error>

namespace hb::tools::mapedit
{

namespace
{

constexpr const char* maps_subdir = "maps";
constexpr const char* sprites_subdir = "sprites";
constexpr const char* tiles_pak_name = "tiles.pak";
constexpr const char* map_extension = ".map";

// The tile registry is pipeline/analysis data, not part of a client deploy: it lives at
// docs/analysis/map_data/tile_registry.json under the repo root. Resolve the repo root by
// walking up from the working directory until the source assets/ tree (the repo-root marker)
// is found, then append the fixed registry path. Empty when not found - the registry is a
// nice-to-have, so a missing repo root just leaves the info panel without provenance.
constexpr const char* registry_repo_relative = "docs/analysis/map_data/tile_registry.json";

std::filesystem::path resolve_registry_path()
{
	std::filesystem::path probe = std::filesystem::current_path();
	while (true)
	{
		if (std::filesystem::exists(probe / "assets"))
		{
			return probe / registry_repo_relative;
		}
		const std::filesystem::path parent = probe.parent_path();
		if (parent == probe) return {};
		probe = parent;
	}
}

} // namespace

client_assets::client_assets(const std::filesystem::path& client_folder)
	: m_folder(client_folder)
{
	m_maps_dir = m_folder / maps_subdir;
	m_tiles_pak = m_folder / sprites_subdir / tiles_pak_name;
	m_registry_path = resolve_registry_path();

	if (!std::filesystem::exists(m_folder) || !std::filesystem::is_directory(m_folder))
	{
		throw std::runtime_error(std::format("client folder does not exist: {}", m_folder.string()));
	}
	// The tile art is now split into size-capped parts (tiles1.pak, tiles2.pak, ...) which load_split
	// concatenates back into one logical pak; m_tiles_pak stays the logical base path it resolves from.
	// Accept either the split first part or a single un-split tiles.pak (the load_split fallback).
	const std::filesystem::path tiles_first_part =
		m_tiles_pak.parent_path() / (m_tiles_pak.stem().string() + "1" + m_tiles_pak.extension().string());
	if (!std::filesystem::exists(m_tiles_pak) && !std::filesystem::exists(tiles_first_part))
	{
		throw std::runtime_error(
			std::format("not a client folder - missing {} (or its split parts)", m_tiles_pak.string()));
	}
	if (!std::filesystem::exists(m_maps_dir) || !std::filesystem::is_directory(m_maps_dir))
	{
		throw std::runtime_error(std::format("not a client folder - missing {}", m_maps_dir.string()));
	}

	// Index every .map by the internal name stored in its header (identity, not file name).
	std::error_code scan_error;
	for (const auto& entry : std::filesystem::directory_iterator(m_maps_dir, scan_error))
	{
		if (!entry.is_regular_file()) continue;
		if (entry.path().extension() != map_extension) continue;

		try
		{
			const hb::shared::game::map_header_info header =
				hb::shared::game::read_map_header(entry.path());
			if (m_map_paths.contains(header.internal_name))
			{
				log::warning("duplicate map internal name '{}' ({} ignored)", header.internal_name,
				             entry.path().filename().string());
				continue;
			}
			m_map_paths.emplace(header.internal_name, entry.path());
			m_map_names.push_back(header.internal_name);
		}
		catch (const std::exception& error)
		{
			log::warning("skipping unreadable map {}: {}", entry.path().filename().string(),
			             error.what());
		}
	}
	std::ranges::sort(m_map_names);

	// Provenance registry is a nice-to-have for the info panel; absence is not fatal.
	if (std::filesystem::exists(m_registry_path))
	{
		if (!m_registry.load(m_registry_path))
		{
			log::warning("tile registry present but unreadable: {}", m_registry_path.string());
		}
	}

	log::info("client folder loaded: {} ({} maps, {} registry tiles)", m_folder.string(),
	          m_map_names.size(), m_registry.size());
}

const std::filesystem::path* client_assets::map_path(std::string_view internal_name) const
{
	const auto found = m_map_paths.find(internal_name);
	return found == m_map_paths.end() ? nullptr : &found->second;
}

} // namespace hb::tools::mapedit
