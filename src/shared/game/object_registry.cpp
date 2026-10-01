#include "shared/game/object_registry.h"

#include "shared/util/config.h"
#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <fstream>
#include <utility>

namespace hb::shared::game
{

	bool object_registry::load(const std::filesystem::path& path)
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
			for (const auto& item : doc.at("objects"))
			{
				object_entry entry;
				entry.display_id = item.at("display_id").get<std::uint16_t>();
				entry.object_id = item.at("object_id").get<std::uint16_t>();
				entry.frame = item.at("frame").get<std::uint16_t>();
				entry.pak = item.at("pak").get<std::string>();
				entry.sprite = item.at("sprite").get<std::uint16_t>();
				entry.width = item.at("width").get<std::uint16_t>();
				entry.height = item.at("height").get<std::uint16_t>();
				entry.pivot_x = item.at("pivot_x").get<std::int16_t>();
				entry.pivot_y = item.at("pivot_y").get<std::int16_t>();
				entry.category = item.value("category", std::string("object"));

				if (entry.display_id != m_entries.size() + 1)
				{
					log::error("object registry: non-contiguous display_id {} (expected {})",
					           entry.display_id, m_entries.size() + 1);
					return false;
				}
				m_lookup.emplace(key_of(entry.object_id, entry.frame), entry.display_id);
				m_entries.push_back(std::move(entry));
			}
		}
		catch (const std::exception& error)
		{
			log::error("object registry: failed to parse {}: {}", path.string(), error.what());
			return false;
		}
		return true;
	}

	bool object_registry::save(const std::filesystem::path& path) const
	{
		nlohmann::ordered_json doc;
		doc["version"] = 1;
		doc["object_count"] = m_entries.size();
		doc["objects"] = nlohmann::ordered_json::array();
		for (const object_entry& entry : m_entries)
		{
			doc["objects"].push_back({{"display_id", entry.display_id},
			                          {"object_id", entry.object_id},
			                          {"frame", entry.frame},
			                          {"pak", entry.pak},
			                          {"sprite", entry.sprite},
			                          {"width", entry.width},
			                          {"height", entry.height},
			                          {"pivot_x", entry.pivot_x},
			                          {"pivot_y", entry.pivot_y},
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
			log::error("object registry: failed to write {}", path.string());
			return false;
		}
		return true;
	}

	std::uint16_t object_registry::get_or_add(std::uint16_t object_id, std::uint16_t frame,
	                                          std::string_view pak, std::uint16_t sprite,
	                                          std::uint16_t width, std::uint16_t height,
	                                          std::int16_t pivot_x, std::int16_t pivot_y,
	                                          std::string_view category)
	{
		const std::uint32_t key = key_of(object_id, frame);
		const auto existing = m_lookup.find(key);
		if (existing != m_lookup.end())
		{
			return existing->second;
		}

		const auto display_id = static_cast<std::uint16_t>(m_entries.size() + 1);
		object_entry entry;
		entry.display_id = display_id;
		entry.object_id = object_id;
		entry.frame = frame;
		entry.pak = std::string(pak);
		entry.sprite = sprite;
		entry.width = width;
		entry.height = height;
		entry.pivot_x = pivot_x;
		entry.pivot_y = pivot_y;
		entry.category = std::string(category);
		m_entries.push_back(std::move(entry));
		m_lookup.emplace(key, display_id);
		return display_id;
	}

	std::optional<std::uint16_t> object_registry::find(std::uint16_t object_id, std::uint16_t frame) const
	{
		const auto found = m_lookup.find(key_of(object_id, frame));
		if (found == m_lookup.end())
		{
			return std::nullopt;
		}
		return found->second;
	}

	const object_entry* object_registry::entry_of(std::uint16_t display_id) const
	{
		if (display_id == none || display_id > m_entries.size())
		{
			return nullptr;
		}
		return &m_entries[display_id - 1];
	}

} // namespace hb::shared::game
