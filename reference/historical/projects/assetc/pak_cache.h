#pragma once

#include "shared/game/pak.h"

#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <utility>

namespace hb::tools::assetc
{

// Lazily loads and caches source paks from a directory by name ("<dir>/<name>.pak") - the PNG-payload paks
// the tile build, object build, and map convert all read. Shared so each caller does not re-declare the
// same loader (map_convert's tile_pak_cache composes it; object_build uses it directly).
class pak_cache
{
public:
	explicit pak_cache(std::filesystem::path dir) : m_dir(std::move(dir)) {}

	const hb::shared::pak::pak_file& load(std::string_view pak)
	{
		const std::string key(pak);
		const auto existing = m_cache.find(key);
		if (existing != m_cache.end())
		{
			return existing->second;
		}
		return m_cache.emplace(key, hb::shared::pak::load(m_dir / (key + ".pak"))).first->second;
	}

private:
	std::filesystem::path m_dir;
	std::map<std::string, hb::shared::pak::pak_file> m_cache;
};

}
