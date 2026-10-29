#pragma once

#include "shared/game/map_repository.h"
#include "shared/util/log.h"

#include <filesystem>
#include <optional>
#include <string_view>

namespace hb::tools
{
	// Resolves an internal map name to its .map file through the header index (file names never matter, as in the
	// servers). A miss is logged and returns nullopt. A duplicate internal name throws, from the repository scan.
	inline std::optional<std::filesystem::path> find_map_file(const std::filesystem::path& maps_directory,
	                                                         std::string_view internal_name)
	{
		hb::shared::game::map_repository repository;
		repository.scan(maps_directory);
		const std::filesystem::path* found = repository.path_of(internal_name);
		if (found == nullptr)
		{
			hb::log::error("map '{}' not found under {} - internal names come from the .map headers; pass --asset-root <path to bin/client> if the root was wrong",
			               internal_name, maps_directory.string());
			return std::nullopt;
		}
		return *found;
	}
} // namespace hb::tools
