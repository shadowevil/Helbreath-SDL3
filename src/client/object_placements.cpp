#include "object_placements.h"

#ifdef DEF_CLAUDE_TESTING

#include "shared/util/config.h" // write_authored_json_atomic
#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <system_error>

namespace hb::client
{

	namespace
	{
		constexpr std::string_view key_version = "version";
		constexpr std::string_view key_placements = "placements";
		constexpr std::string_view key_map_id = "map_id";
		constexpr std::string_view key_map_name = "map_name";
		constexpr std::string_view key_display_id = "display_id";
		constexpr std::string_view key_x = "x";
		constexpr std::string_view key_y = "y";
		constexpr std::string_view key_hint = "gameobject_id_hint";
		constexpr std::string_view key_authored = "authored";
		constexpr int file_version = 1;               // the placements file's own version
		constexpr std::size_t document_key_count = 2; // version + placements; anything else is not the editor's file
		constexpr std::size_t entry_key_count = 7;    // every key above but the two document ones
		// a tile coordinate the world tables accept (gameobject_spawns x_pos / y_pos)
		constexpr int tile_low = 0;
		constexpr int tile_high = std::numeric_limits<std::int16_t>::max();

		const nlohmann::json& member(const nlohmann::json& entry, std::string_view key)
		{
			return entry.at(std::string(key));
		}

		std::uint64_t unsigned_of(const nlohmann::json& entry, std::string_view key)
		{
			const nlohmann::json& value = member(entry, key);
			if (!value.is_number_unsigned())
			{
				throw std::runtime_error(std::string(key) + " is not a whole number");
			}
			return value.get<std::uint64_t>();
		}

		int tile_of(const nlohmann::json& entry, std::string_view key)
		{
			const std::uint64_t raw = unsigned_of(entry, key);
			if (raw > static_cast<std::uint64_t>(tile_high))
			{
				throw std::runtime_error(std::string(key) + " is off any map");
			}
			return static_cast<int>(raw);
		}

		dev_placement placement_from_json(const nlohmann::json& entry)
		{
			if (!entry.is_object() || entry.size() != entry_key_count)
			{
				throw std::runtime_error("a placement is not one the editor wrote");
			}
			dev_placement loaded;
			const std::uint64_t map_id = unsigned_of(entry, key_map_id);
			const std::uint64_t display_id = unsigned_of(entry, key_display_id);
			if (map_id > std::numeric_limits<std::uint32_t>::max())
			{
				throw std::runtime_error("a map id is out of range");
			}
			if (display_id == 0 || display_id > std::numeric_limits<std::uint16_t>::max())
			{
				throw std::runtime_error("a display id is out of range");
			}
			loaded.map_id = static_cast<std::uint32_t>(map_id);
			loaded.display_id = static_cast<std::uint16_t>(display_id);
			loaded.x = tile_of(entry, key_x);
			loaded.y = tile_of(entry, key_y);
			const nlohmann::json& name = member(entry, key_map_name);
			const nlohmann::json& hint = member(entry, key_hint);
			const nlohmann::json& authored = member(entry, key_authored);
			if (!name.is_string() || !authored.is_boolean())
			{
				throw std::runtime_error("a placement's map_name or authored is the wrong kind");
			}
			loaded.map_name = name.get<std::string>();
			loaded.authored = authored.get<bool>();
			if (!hint.is_null())
			{
				const std::uint64_t raw_hint = unsigned_of(entry, key_hint);
				if (raw_hint == 0 || raw_hint > std::numeric_limits<std::uint32_t>::max())
				{
					throw std::runtime_error("a gameobject id hint is out of range");
				}
				loaded.gameobject_id_hint = static_cast<std::uint32_t>(raw_hint);
			}
			return loaded;
		}
	} // namespace

	void object_placements::load(const std::filesystem::path& file)
	{
		m_file = file;
		m_entries.clear();
		m_load_failed = false;
		std::error_code file_error;
		if (!std::filesystem::exists(file, file_error))
		{
			return;
		}
		try
		{
			std::ifstream stream(file, std::ios::binary);
			const nlohmann::json document = nlohmann::json::parse(stream);
			if (!document.is_object() || document.size() != document_key_count ||
			    document.at(std::string(key_version)) != file_version)
			{
				throw std::runtime_error("the file is not the editor's shape"); // saving would drop what it holds
			}
			const nlohmann::json& placements = document.at(std::string(key_placements));
			if (!placements.is_array())
			{
				throw std::runtime_error("placements is not an array");
			}
			for (const nlohmann::json& entry : placements)
			{
				m_entries.push_back(placement_from_json(entry));
			}
		}
		catch (const std::exception& problem)
		{
			m_entries.clear();
			m_load_failed = true;
			hb::log::error("object placements: {} did not parse ({}); it is left untouched", file.string(),
			               problem.what());
		}
	}

	bool object_placements::save(std::string& error) const
	{
		if (m_file.empty() || m_load_failed)
		{
			error = m_load_failed ? "the existing file did not parse" : "no file path";
			return false;
		}
		nlohmann::ordered_json placements = nlohmann::ordered_json::array();
		for (const dev_placement& entry : m_entries)
		{
			nlohmann::ordered_json row;
			row[std::string(key_map_id)] = entry.map_id;
			row[std::string(key_map_name)] = entry.map_name;
			row[std::string(key_display_id)] = entry.display_id;
			row[std::string(key_x)] = std::clamp(entry.x, tile_low, tile_high);
			row[std::string(key_y)] = std::clamp(entry.y, tile_low, tile_high);
			row[std::string(key_hint)] = entry.gameobject_id_hint.has_value()
			                                 ? nlohmann::ordered_json(*entry.gameobject_id_hint)
			                                 : nlohmann::ordered_json(nullptr);
			row[std::string(key_authored)] = entry.authored;
			placements.push_back(std::move(row));
		}
		nlohmann::ordered_json document;
		document[std::string(key_version)] = file_version;
		document[std::string(key_placements)] = std::move(placements);
		ensure_parent_directory(m_file);
		return hb::shared::config::write_authored_json_atomic(m_file, document, error);
	}

	bool object_placements::remove_last_on(std::uint32_t map_id)
	{
		// an authored placement is not drawn any more (the server streams it), so it is never the one taken back
		const auto newest = std::find_if(m_entries.rbegin(), m_entries.rend(), [map_id](const dev_placement& entry)
		                                 { return entry.map_id == map_id && !entry.authored; });
		if (newest == m_entries.rend())
		{
			return false;
		}
		m_entries.erase(std::next(newest).base());
		return true;
	}

} // namespace hb::client

#endif
