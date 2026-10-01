#include "shared/game/tile_registry.h"

#include "shared/util/config.h"
#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <fstream>
#include <utility>

namespace hb::shared::game
{

	bool tile_registry::load(const std::filesystem::path& path)
	{
		m_entries.clear();
		m_lookup.clear();

		std::ifstream file(path);
		if (!file.is_open())
		{
			// no registry yet - the first map will create it
			return true;
		}

		try
		{
			const nlohmann::json doc = nlohmann::json::parse(file);
			for (const auto& item : doc.at("tiles"))
			{
				tile_entry entry;
				entry.tile_id = item.at("tile_id").get<std::uint16_t>();
				entry.floor_id = item.at("floor_id").get<std::uint16_t>();
				entry.frame = item.at("frame").get<std::uint16_t>();
				entry.pak = item.at("pak").get<std::string>();
				entry.sprite = item.at("sprite").get<std::uint16_t>();
				entry.category = item.value("category", std::string("tile"));

				if (entry.tile_id != m_entries.size() + 1)
				{
					log::error("tile registry: non-contiguous tile_id {} (expected {})", entry.tile_id,
					           m_entries.size() + 1);
					return false;
				}
				m_lookup.emplace(key_of(entry.floor_id, entry.frame), entry.tile_id);
				m_entries.push_back(std::move(entry));
			}
		}
		catch (const std::exception& error)
		{
			log::error("tile registry: failed to parse {}: {}", path.string(), error.what());
			return false;
		}
		return true;
	}

	bool tile_registry::save(const std::filesystem::path& path) const
	{
		nlohmann::ordered_json doc;
		doc["version"] = 1;
		doc["tile_count"] = m_entries.size();
		doc["tiles"] = nlohmann::ordered_json::array();
		for (const tile_entry& entry : m_entries)
		{
			doc["tiles"].push_back({{"tile_id", entry.tile_id},
			                        {"floor_id", entry.floor_id},
			                        {"frame", entry.frame},
			                        {"pak", entry.pak},
			                        {"sprite", entry.sprite},
			                        {"category", entry.category}});
		}

		if (path.has_parent_path())
		{
			std::error_code ignored;
			std::filesystem::create_directories(path.parent_path(), ignored);
		}
		std::ofstream file(path, std::ios::trunc);
		file << doc.dump(hb::shared::config::json_indent_spaces) << '\n';
		if (file.fail())
		{
			log::error("tile registry: failed to write {}", path.string());
			return false;
		}
		return true;
	}

	std::uint16_t tile_registry::get_or_add(std::uint16_t floor_id, std::uint16_t frame,
	                                        std::string_view pak, std::uint16_t sprite,
	                                        std::string_view category)
	{
		const std::uint32_t key = key_of(floor_id, frame);
		const auto existing = m_lookup.find(key);
		if (existing != m_lookup.end())
		{
			return existing->second;
		}

		const auto tile_id = static_cast<std::uint16_t>(m_entries.size() + 1);
		tile_entry entry;
		entry.tile_id = tile_id;
		entry.floor_id = floor_id;
		entry.frame = frame;
		entry.pak = std::string(pak);
		entry.sprite = sprite;
		entry.category = std::string(category);
		m_entries.push_back(std::move(entry));
		m_lookup.emplace(key, tile_id);
		return tile_id;
	}

	std::optional<std::uint16_t> tile_registry::find(std::uint16_t floor_id, std::uint16_t frame) const
	{
		const auto found = m_lookup.find(key_of(floor_id, frame));
		if (found == m_lookup.end())
		{
			return std::nullopt;
		}
		return found->second;
	}

	const tile_entry* tile_registry::entry_of(std::uint16_t tile_id) const
	{
		if (tile_id == none || tile_id > m_entries.size())
		{
			return nullptr;
		}
		return &m_entries[tile_id - 1];
	}

} // namespace hb::shared::game
