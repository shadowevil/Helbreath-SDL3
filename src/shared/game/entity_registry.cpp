#include "shared/game/entity_registry.h"

#include "shared/game/amphis.h"
#include "shared/game/creature.h"
#include "shared/util/config.h"
#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <fstream>
#include <iterator>
#include <string>
#include <utility>

namespace hb::shared::game
{

	bool entity_registry::parse_json(std::string_view text)
	{
		m_entries.clear();
		m_by_name.clear();

		if (text.empty())
		{
			// no registry yet - not an error (callers degrade gracefully)
			return true;
		}

		try
		{
			const nlohmann::json doc = nlohmann::json::parse(text);
			for (const auto& item : doc.at("entities"))
			{
				entity_entry entry;
				entry.display_id = item.at("display_id").get<std::uint16_t>();
				entry.internal_name = item.at("internal_name").get<std::string>();

				if (entry.display_id != m_entries.size())
				{
					log::error("entity registry: non-contiguous display_id {} (expected {})",
					           entry.display_id, m_entries.size());
					return false;
				}
				m_by_name.emplace(entry.internal_name, entry.display_id);
				m_entries.push_back(std::move(entry));
			}
		}
		catch (const std::exception& error)
		{
			log::error("entity registry: failed to parse: {}", error.what());
			return false;
		}
		return true;
	}

	bool entity_registry::load(const std::filesystem::path& path)
	{
		std::ifstream file(path);
		if (!file.is_open())
		{
			// no registry yet - not an error (callers degrade gracefully)
			m_entries.clear();
			m_by_name.clear();
			return true;
		}
		const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
		return parse_json(text);
	}

	bool entity_registry::load_from_bytes(std::span<const std::uint8_t> bytes)
	{
		return parse_json(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
	}

	bool entity_registry::save(const std::filesystem::path& path) const
	{
		nlohmann::ordered_json doc;
		doc["version"] = 1;
		doc["entity_count"] = m_entries.size();
		doc["entities"] = nlohmann::ordered_json::array();
		for (const entity_entry& entry : m_entries)
		{
			doc["entities"].push_back(
				{{"display_id", entry.display_id}, {"internal_name", entry.internal_name}});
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
			log::error("entity registry: failed to write {}", path.string());
			return false;
		}
		return true;
	}

	const entity_entry* entity_registry::entry_of(std::uint16_t display_id) const
	{
		if (display_id >= m_entries.size())
		{
			return nullptr;
		}
		return &m_entries[display_id];
	}

	std::optional<std::uint16_t> entity_registry::find_by_name(std::string_view internal_name) const
	{
		const auto found = m_by_name.find(internal_name);
		if (found == m_by_name.end())
		{
			return std::nullopt;
		}
		return found->second;
	}

	std::unique_ptr<entity> make_entity(const entity_registry& registry, std::uint16_t display_id)
	{
		const entity_entry* entry = registry.entry_of(display_id);
		const std::string name = entry != nullptr ? entry->internal_name : std::string{};

		// dedicated per-entity classes slot in here as they gain custom logic; everything else uses the
		// default creature model (carrying its display_id so the renderer can resolve its art)
		if (name == "amphis")
		{
			return std::make_unique<amphis>(display_id);
		}
		return std::make_unique<creature>(display_id);
	}

} // namespace hb::shared::game
