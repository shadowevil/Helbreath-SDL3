#include "object_footprint_overrides.h"

#ifdef DEF_CLAUDE_TESTING

#include "shared/util/config.h" // dump_authored_json
#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <system_error>

namespace hb::client
{

	namespace
	{
		namespace game = hb::shared::game;

		constexpr std::string_view key_version = "version";
		constexpr std::string_view key_objects = "objects";
		constexpr std::string_view key_id = "gameobject_id";
		constexpr std::string_view key_tiles = "tiles";
		constexpr std::string_view key_base = "base";
		constexpr int file_version = 1;                // the authored footprint file's own version
		constexpr std::size_t document_key_count = 2;  // version + objects; anything else is not the editor's file
		constexpr std::size_t entry_key_count = 3;     // gameobject_id + tiles + base
		constexpr std::size_t offset_pair_size = 2;    // [dx, dy]

		void sort_tiles(std::vector<game::footprint_offset>& tiles)
		{
			std::ranges::sort(tiles, game::footprint_offset_before);
		}

		nlohmann::ordered_json tiles_to_json(const std::vector<game::footprint_offset>& tiles)
		{
			nlohmann::ordered_json list = nlohmann::ordered_json::array();
			for (const game::footprint_offset& tile : tiles)
			{
				list.push_back(nlohmann::ordered_json::array({static_cast<int>(tile.dx), static_cast<int>(tile.dy)}));
			}
			return list;
		}

		std::vector<game::footprint_offset> tiles_from_json(const nlohmann::json& list)
		{
			if (!list.is_array())
			{
				throw std::runtime_error("a tile list is not an array");
			}
			std::vector<game::footprint_offset> tiles;
			tiles.reserve(list.size());
			for (const nlohmann::json& pair : list)
			{
				if (!pair.is_array() || pair.size() != offset_pair_size || !pair[0].is_number_integer() ||
				    !pair[1].is_number_integer())
				{
					throw std::runtime_error("a tile is not [dx, dy]");
				}
				const int dx = pair[0].get<int>();
				const int dy = pair[1].get<int>();
				if (!object_footprint_overrides::in_reach(dx, dy))
				{
					throw std::runtime_error("a tile is past the footprint reach");
				}
				const game::footprint_offset tile{static_cast<std::int8_t>(dx), static_cast<std::int8_t>(dy)};
				if (std::ranges::find(tiles, tile) != tiles.end())
				{
					throw std::runtime_error("a tile repeats");
				}
				tiles.push_back(tile);
			}
			sort_tiles(tiles);
			return tiles;
		}
	} // namespace

	bool object_footprint_overrides::in_reach(int dx, int dy)
	{
		return std::abs(dx) <= footprint_reach && std::abs(dy) <= footprint_reach;
	}

	void object_footprint_overrides::load(const std::filesystem::path& file)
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
			const nlohmann::json& objects = document.at(std::string(key_objects));
			if (!objects.is_array())
			{
				throw std::runtime_error("objects is not an array");
			}
			for (const nlohmann::json& entry : objects)
			{
				if (!entry.is_object() || entry.size() != entry_key_count ||
				    !entry.at(std::string(key_id)).is_number_unsigned())
				{
					throw std::runtime_error("an entry is not one the editor wrote");
				}
				// range-checked whole, so an id past u32 rejects the file instead of truncating
				const std::uint64_t raw_id = entry.at(std::string(key_id)).get<std::uint64_t>();
				if (raw_id == 0 || raw_id > std::numeric_limits<std::uint32_t>::max())
				{
					throw std::runtime_error("a gameobject id is out of range");
				}
				footprint_override loaded;
				loaded.gameobject_id = static_cast<std::uint32_t>(raw_id);
				loaded.tiles = tiles_from_json(entry.at(std::string(key_tiles)));
				loaded.base = tiles_from_json(entry.at(std::string(key_base)));
				if (find(loaded.gameobject_id) != nullptr)
				{
					throw std::runtime_error("a gameobject id repeats");
				}
				m_entries.push_back(std::move(loaded));
			}
			std::ranges::sort(m_entries, {}, &footprint_override::gameobject_id);
		}
		catch (const std::exception& problem)
		{
			m_entries.clear();
			m_load_failed = true;
			hb::log::error("object footprints: {} did not parse ({}); it is left untouched", file.string(),
			               problem.what());
		}
	}

	bool object_footprint_overrides::save(std::string& error) const
	{
		if (m_file.empty() || m_load_failed)
		{
			error = m_load_failed ? "the existing file did not parse" : "no file path";
			return false;
		}
		nlohmann::ordered_json objects = nlohmann::ordered_json::array();
		for (const footprint_override& entry : m_entries)
		{
			nlohmann::ordered_json row;
			row[std::string(key_id)] = entry.gameobject_id;
			row[std::string(key_tiles)] = tiles_to_json(entry.tiles);
			row[std::string(key_base)] = tiles_to_json(entry.base);
			objects.push_back(std::move(row));
		}
		nlohmann::ordered_json document;
		document[std::string(key_version)] = file_version;
		document[std::string(key_objects)] = std::move(objects);
		ensure_parent_directory(m_file);
		return hb::shared::config::write_authored_json_atomic(m_file, document, error);
	}

	const footprint_override* object_footprint_overrides::find(std::uint32_t gameobject_id) const
	{
		const auto found = std::ranges::find(m_entries, gameobject_id, &footprint_override::gameobject_id);
		return found != m_entries.end() ? &*found : nullptr;
	}

	void object_footprint_overrides::toggle(std::uint32_t gameobject_id, game::footprint_offset tile,
	                                        std::span<const game::footprint_offset> cached)
	{
		if (!in_reach(tile.dx, tile.dy))
		{
			return;
		}
		auto found = std::ranges::find(m_entries, gameobject_id, &footprint_override::gameobject_id);
		if (found == m_entries.end())
		{
			footprint_override fresh;
			fresh.gameobject_id = gameobject_id;
			fresh.base.assign(cached.begin(), cached.end());
			sort_tiles(fresh.base);
			fresh.tiles = fresh.base;
			const auto slot = std::ranges::lower_bound(m_entries, gameobject_id, {}, &footprint_override::gameobject_id);
			found = m_entries.insert(slot, std::move(fresh));
		}
		std::vector<game::footprint_offset>& tiles = found->tiles;
		if (const auto present = std::ranges::find(tiles, tile); present != tiles.end())
		{
			tiles.erase(present);
		}
		else
		{
			tiles.push_back(tile);
			sort_tiles(tiles);
		}
		if (tiles == found->base)
		{
			m_entries.erase(found); // back where the cache has it: no override left
		}
	}

	bool object_footprint_overrides::revert(std::uint32_t gameobject_id)
	{
		const auto found = std::ranges::find(m_entries, gameobject_id, &footprint_override::gameobject_id);
		if (found == m_entries.end())
		{
			return false;
		}
		m_entries.erase(found);
		return true;
	}

} // namespace hb::client

#endif
