#include "object_placements.h"

#ifdef DEF_CLAUDE_TESTING

#include "shared/util/config.h" // write_authored_json_atomic
#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstddef>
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
		constexpr std::string_view key_overrides = "overrides";
		constexpr std::string_view key_removed = "removed";
		constexpr std::string_view key_to_x = "to_x";
		constexpr std::string_view key_to_y = "to_y";
		constexpr int file_version = 1;               // each editor file's own version
		constexpr std::size_t document_key_count = 2; // version + the entries; anything else is not the editor's file
		constexpr std::size_t entry_key_count = 7;    // a placement: map_id, map_name, display_id, x, y, hint, authored
		constexpr std::size_t override_key_count = 8; // an override: map_id, map_name, display_id, x, y, removed, to_x, to_y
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

		spawn_override override_from_json(const nlohmann::json& entry)
		{
			if (!entry.is_object() || entry.size() != override_key_count)
			{
				throw std::runtime_error("an override is not one the editor wrote");
			}
			spawn_override loaded;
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
			const nlohmann::json& removed = member(entry, key_removed);
			if (!name.is_string() || !removed.is_boolean())
			{
				throw std::runtime_error("an override's map_name or removed is the wrong kind");
			}
			loaded.map_name = name.get<std::string>();
			loaded.removed = removed.get<bool>();
			// a removed object has no new tile; a moved one must have both
			if (loaded.removed != member(entry, key_to_x).is_null() || loaded.removed != member(entry, key_to_y).is_null())
			{
				throw std::runtime_error("an override's to_x / to_y do not match removed");
			}
			if (!loaded.removed)
			{
				loaded.to_x = tile_of(entry, key_to_x);
				loaded.to_y = tile_of(entry, key_to_y);
			}
			return loaded;
		}

		// one editor file: {"version": 1, "<array_key>": [...]}. Throws on anything else, so a caller keeps the file.
		template <typename entry_type, typename parse_entry>
		void read_entries(const std::filesystem::path& file, std::string_view array_key, parse_entry parse,
		                  std::vector<entry_type>& out)
		{
			std::ifstream stream(file, std::ios::binary);
			const nlohmann::json document = nlohmann::json::parse(stream);
			if (!document.is_object() || document.size() != document_key_count ||
			    document.at(std::string(key_version)) != file_version)
			{
				throw std::runtime_error("the file is not the editor's shape"); // saving would drop what it holds
			}
			const nlohmann::json& entries = document.at(std::string(array_key));
			if (!entries.is_array())
			{
				throw std::runtime_error(std::string(array_key) + " is not an array");
			}
			for (const nlohmann::json& entry : entries)
			{
				out.push_back(parse(entry));
			}
		}

		// a missing file is an empty set; a file that does not parse leaves `out` empty and sets `failed`
		template <typename entry_type, typename parse_entry>
		void load_entries(const std::filesystem::path& file, std::string_view array_key, parse_entry parse,
		                  std::vector<entry_type>& out, bool& failed)
		{
			out.clear();
			failed = false;
			std::error_code file_error;
			if (!std::filesystem::exists(file, file_error))
			{
				return;
			}
			try
			{
				read_entries(file, array_key, parse, out);
			}
			catch (const std::exception& problem)
			{
				out.clear();
				failed = true;
				hb::log::error("object editor: {} did not parse ({}); it is left untouched", file.string(), problem.what());
			}
		}

		bool write_entries(const std::filesystem::path& file, bool load_failed, std::string_view array_key,
		                   nlohmann::ordered_json entries, std::string& error)
		{
			if (file.empty() || load_failed)
			{
				error = load_failed ? "the existing file did not parse" : "no file path";
				return false;
			}
			nlohmann::ordered_json document;
			document[std::string(key_version)] = file_version;
			document[std::string(array_key)] = std::move(entries);
			ensure_parent_directory(file);
			return hb::shared::config::write_authored_json_atomic(file, document, error);
		}

		bool same_spawn(const spawn_override& entry, std::uint32_t map_id, std::uint16_t display_id, int x, int y)
		{
			return entry.map_id == map_id && entry.display_id == display_id && entry.x == x && entry.y == y;
		}
	} // namespace

	void object_placements::load(const std::filesystem::path& file)
	{
		m_file = file;
		load_entries(file, key_placements, placement_from_json, m_entries, m_load_failed);
	}

	bool object_placements::save(std::string& error) const
	{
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
		return write_entries(m_file, m_load_failed, key_placements, std::move(placements), error);
	}

	bool object_placements::remove_at(std::size_t index)
	{
		if (index >= m_entries.size())
		{
			return false;
		}
		m_entries.erase(m_entries.begin() + static_cast<std::ptrdiff_t>(index));
		return true;
	}

	void object_spawn_overrides::load(const std::filesystem::path& file)
	{
		m_file = file;
		load_entries(file, key_overrides, override_from_json, m_entries, m_load_failed);
		// one entry per object key: a repeat is a file the editor never wrote, so it is kept untouched like any other
		for (std::size_t index = 0; index < m_entries.size(); ++index)
		{
			const spawn_override& entry = m_entries[index];
			const auto later = std::find_if(m_entries.begin() + static_cast<std::ptrdiff_t>(index) + 1, m_entries.end(),
			                                [&](const spawn_override& other)
			                                { return same_spawn(other, entry.map_id, entry.display_id, entry.x, entry.y); });
			if (later != m_entries.end())
			{
				hb::log::error("object editor: {} lists map {} display {} at {}, {} twice; it is left untouched",
				               file.string(), entry.map_id, entry.display_id, entry.x, entry.y);
				m_entries.clear();
				m_load_failed = true;
				return;
			}
		}
	}

	bool object_spawn_overrides::save(std::string& error) const
	{
		nlohmann::ordered_json overrides = nlohmann::ordered_json::array();
		for (const spawn_override& entry : m_entries)
		{
			nlohmann::ordered_json row;
			row[std::string(key_map_id)] = entry.map_id;
			row[std::string(key_map_name)] = entry.map_name;
			row[std::string(key_display_id)] = entry.display_id;
			row[std::string(key_x)] = std::clamp(entry.x, tile_low, tile_high);
			row[std::string(key_y)] = std::clamp(entry.y, tile_low, tile_high);
			row[std::string(key_removed)] = entry.removed;
			row[std::string(key_to_x)] = entry.removed ? nlohmann::ordered_json(nullptr)
			                                           : nlohmann::ordered_json(std::clamp(entry.to_x, tile_low, tile_high));
			row[std::string(key_to_y)] = entry.removed ? nlohmann::ordered_json(nullptr)
			                                           : nlohmann::ordered_json(std::clamp(entry.to_y, tile_low, tile_high));
			overrides.push_back(std::move(row));
		}
		return write_entries(m_file, m_load_failed, key_overrides, std::move(overrides), error);
	}

	const spawn_override* object_spawn_overrides::find(std::uint32_t map_id, std::uint16_t display_id, int x, int y) const
	{
		const auto found = std::ranges::find_if(m_entries, [&](const spawn_override& entry)
		                                        { return same_spawn(entry, map_id, display_id, x, y); });
		return found == m_entries.end() ? nullptr : &*found;
	}

	void object_spawn_overrides::set(spawn_override entry)
	{
		const auto found = std::ranges::find_if(m_entries, [&](const spawn_override& existing)
		                                        { return same_spawn(existing, entry.map_id, entry.display_id, entry.x,
		                                                            entry.y); });
		if (found != m_entries.end())
		{
			*found = std::move(entry);
			return;
		}
		m_entries.push_back(std::move(entry));
	}

	bool object_spawn_overrides::revert(std::uint32_t map_id, std::uint16_t display_id, int x, int y)
	{
		return std::erase_if(m_entries, [&](const spawn_override& entry)
		                     { return same_spawn(entry, map_id, display_id, x, y); }) > 0;
	}

	std::size_t object_spawn_overrides::count_on(std::uint32_t map_id) const
	{
		return static_cast<std::size_t>(
			std::ranges::count_if(m_entries, [map_id](const spawn_override& entry) { return entry.map_id == map_id; }));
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
