#include "tile_overrides.h"

#ifdef DEF_CLAUDE_TESTING

#include "shared/util/config.h" // dump_authored_json
#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <system_error>

namespace hb::client
{

	namespace
	{
		constexpr std::string_view key_teleports = "teleports";
		constexpr std::string_view key_blocked = "blocked";
		constexpr std::string_view key_flags = "flags";
		constexpr std::string_view flag_name_no_damage = "no_damage";
		constexpr std::string_view flag_name_farm = "farm";
		constexpr std::string_view op_remove = "remove";
		constexpr std::string_view op_add = "add";
		constexpr std::size_t document_key_count = 3;     // teleports + blocked + flags; anything else is not the editor's
		constexpr std::size_t document_key_count_v1 = 2;  // a file written before flags existed: still the editor's
		constexpr int max_tile_coordinate = 9999;      // no map comes near it; a larger value is not the editor's
		constexpr int spawn_coord = hb::shared::net::debug_teleport_spawn_coord;

		bool tile_in_range(int x, int y)
		{
			return x >= 0 && y >= 0 && x <= max_tile_coordinate && y <= max_tile_coordinate;
		}

		template <typename op_type>
		bool same_tile(const op_type& op, std::string_view map_name, int x, int y)
		{
			return op.map_name == map_name && op.x == x && op.y == y;
		}

		nlohmann::ordered_json op_to_json(const teleport_override_op& op)
		{
			nlohmann::ordered_json entry;
			entry["op"] = std::string(op.what == teleport_override_op::kind::add ? op_add : op_remove);
			entry["map"] = op.map_name;
			entry["map_id"] = op.map_id;
			entry["x"] = op.x;
			entry["y"] = op.y;
			if (op.dest.has_value())
			{
				entry["dest_map"] = op.dest->map_name;
				entry["dest_map_id"] = op.dest->map_id;
				entry["dest_x"] = op.dest->x;
				entry["dest_y"] = op.dest->y;
			}
			return entry;
		}

		nlohmann::ordered_json blocked_to_json(const blocked_override_op& op)
		{
			nlohmann::ordered_json entry;
			entry["op"] = std::string(op.what == blocked_override_op::kind::add ? op_add : op_remove);
			entry["map"] = op.map_name;
			entry["map_id"] = op.map_id;
			entry["x"] = op.x;
			entry["y"] = op.y;
			return entry;
		}

		std::string_view flag_name(hb::shared::game::tile_flag flag)
		{
			return flag == hb::shared::game::tile_flag::farm ? flag_name_farm : flag_name_no_damage;
		}

		nlohmann::ordered_json flag_to_json(const flag_override_op& op)
		{
			nlohmann::ordered_json entry;
			entry["op"] = std::string(op.what == flag_override_op::kind::add ? op_add : op_remove);
			entry["map"] = op.map_name;
			entry["map_id"] = op.map_id;
			entry["x"] = op.x;
			entry["y"] = op.y;
			entry["flag"] = std::string(flag_name(op.flag));
			return entry;
		}

		std::optional<flag_override_op> flag_from_json(const nlohmann::json& entry)
		{
			if (!entry.is_object() || !entry.contains("op") || !entry.contains("map") || !entry.contains("map_id") ||
			    !entry.contains("x") || !entry.contains("y") || !entry.contains("flag"))
			{
				return std::nullopt;
			}
			const std::string kind = entry["op"].get<std::string>();
			const std::string flag = entry["flag"].get<std::string>();
			if ((kind != op_add && kind != op_remove) || (flag != flag_name_no_damage && flag != flag_name_farm))
			{
				return std::nullopt;
			}
			flag_override_op op;
			op.what = kind == op_add ? flag_override_op::kind::add : flag_override_op::kind::remove;
			op.map_name = entry["map"].get<std::string>();
			const std::int64_t map_id = entry["map_id"].get<std::int64_t>();
			if (map_id < 0 || map_id > std::numeric_limits<std::uint32_t>::max())
			{
				return std::nullopt;
			}
			op.map_id = static_cast<std::uint32_t>(map_id);
			op.x = entry["x"].get<int>();
			op.y = entry["y"].get<int>();
			op.flag = flag == flag_name_farm ? hb::shared::game::tile_flag::farm : hb::shared::game::tile_flag::no_damage;
			if (!tile_in_range(op.x, op.y))
			{
				return std::nullopt;
			}
			return op;
		}

		std::optional<teleport_override_op> op_from_json(const nlohmann::json& entry)
		{
			if (!entry.is_object() || !entry.contains("op") || !entry.contains("map") || !entry.contains("x") ||
			    !entry.contains("y"))
			{
				return std::nullopt;
			}
			const std::string kind = entry["op"].get<std::string>();
			if (kind != op_add && kind != op_remove)
			{
				return std::nullopt;
			}
			teleport_override_op op;
			op.what = kind == op_add ? teleport_override_op::kind::add : teleport_override_op::kind::remove;
			op.map_name = entry["map"].get<std::string>();
			op.map_id = entry.value("map_id", 0U);
			op.x = entry["x"].get<int>();
			op.y = entry["y"].get<int>();
			if (!tile_in_range(op.x, op.y))
			{
				return std::nullopt;
			}
			if (entry.contains("dest_map"))
			{
				teleport_destination dest;
				dest.map_name = entry["dest_map"].get<std::string>();
				dest.map_id = entry.value("dest_map_id", 0U);
				dest.x = entry.value("dest_x", spawn_coord);
				dest.y = entry.value("dest_y", spawn_coord);
				op.dest = std::move(dest);
			}
			if (op.what == teleport_override_op::kind::add && !op.dest.has_value())
			{
				return std::nullopt; // an add without a destination is not one the editor wrote
			}
			return op;
		}

		std::optional<blocked_override_op> blocked_from_json(const nlohmann::json& entry)
		{
			if (!entry.is_object() || !entry.contains("op") || !entry.contains("map") || !entry.contains("map_id") ||
			    !entry.contains("x") || !entry.contains("y"))
			{
				return std::nullopt;
			}
			const std::string kind = entry["op"].get<std::string>();
			if (kind != op_add && kind != op_remove)
			{
				return std::nullopt;
			}
			blocked_override_op op;
			op.what = kind == op_add ? blocked_override_op::kind::add : blocked_override_op::kind::remove;
			op.map_name = entry["map"].get<std::string>();
			op.map_id = entry["map_id"].get<std::uint32_t>();
			op.x = entry["x"].get<int>();
			op.y = entry["y"].get<int>();
			if (!tile_in_range(op.x, op.y))
			{
				return std::nullopt;
			}
			return op;
		}
	} // namespace

	void tile_overrides::load(const std::filesystem::path& file)
	{
		m_file = file;
		m_ops.clear();
		m_blocked.clear();
		m_flags.clear();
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
			if (!document.is_object() || (document.size() != document_key_count && document.size() != document_key_count_v1))
			{
				throw std::runtime_error("the file is not the editor's shape"); // saving would drop what it holds
			}
			const nlohmann::json& teleports = document.at(std::string(key_teleports));
			const nlohmann::json& blocked = document.at(std::string(key_blocked));
			if (!teleports.is_array() || !blocked.is_array())
			{
				throw std::runtime_error("a list is not an array");
			}
			const bool has_flags = document.size() == document_key_count;
			if (has_flags && (!document.contains(std::string(key_flags)) || !document.at(std::string(key_flags)).is_array()))
			{
				throw std::runtime_error("the flags list is missing or not an array");
			}
			for (const nlohmann::json& entry : teleports)
			{
				auto op = op_from_json(entry);
				if (!op.has_value())
				{
					throw std::runtime_error("a teleport entry is not one the editor wrote");
				}
				m_ops.push_back(std::move(*op));
			}
			for (const nlohmann::json& entry : blocked)
			{
				auto op = blocked_from_json(entry);
				if (!op.has_value())
				{
					throw std::runtime_error("a blocked entry is not one the editor wrote");
				}
				m_blocked.push_back(std::move(*op));
			}
			if (has_flags)
			{
				for (const nlohmann::json& entry : document.at(std::string(key_flags)))
				{
					auto op = flag_from_json(entry);
					if (!op.has_value())
					{
						throw std::runtime_error("a flags entry is not one the editor wrote");
					}
					m_flags.push_back(std::move(*op));
				}
			}
		}
		catch (const std::exception& problem)
		{
			m_ops.clear();
			m_blocked.clear();
			m_flags.clear();
			m_load_failed = true;
			hb::log::error("tile overrides: {} did not parse ({}); it is left untouched", file.string(), problem.what());
		}
	}

	bool tile_overrides::save(std::string& error) const
	{
		if (m_file.empty() || m_load_failed)
		{
			error = m_load_failed ? "the existing file did not parse" : "no file path";
			return false;
		}
		nlohmann::ordered_json teleports = nlohmann::ordered_json::array();
		for (const teleport_override_op& op : m_ops)
		{
			teleports.push_back(op_to_json(op));
		}
		nlohmann::ordered_json blocked = nlohmann::ordered_json::array();
		for (const blocked_override_op& op : m_blocked)
		{
			blocked.push_back(blocked_to_json(op));
		}
		nlohmann::ordered_json flags = nlohmann::ordered_json::array();
		for (const flag_override_op& op : m_flags)
		{
			flags.push_back(flag_to_json(op));
		}
		nlohmann::ordered_json document;
		document[std::string(key_teleports)] = std::move(teleports);
		document[std::string(key_blocked)] = std::move(blocked);
		document[std::string(key_flags)] = std::move(flags);
		ensure_parent_directory(m_file);
		return hb::shared::config::write_authored_json_atomic(m_file, document, error);
	}

	bool tile_overrides::is_removed(std::string_view map_name, int x, int y) const
	{
		return std::ranges::any_of(m_ops, [&](const teleport_override_op& op)
		                           { return op.what == teleport_override_op::kind::remove && same_tile(op, map_name, x, y); });
	}

	const teleport_override_op* tile_overrides::added_at(std::string_view map_name, int x, int y) const
	{
		const auto found = std::ranges::find_if(m_ops, [&](const teleport_override_op& op)
		                                        { return op.what == teleport_override_op::kind::add && same_tile(op, map_name, x, y); });
		return found != m_ops.end() ? &*found : nullptr;
	}

	std::vector<const teleport_override_op*> tile_overrides::added_on(std::string_view map_name) const
	{
		std::vector<const teleport_override_op*> adds;
		for (const teleport_override_op& op : m_ops)
		{
			if (op.what == teleport_override_op::kind::add && op.map_name == map_name)
			{
				adds.push_back(&op);
			}
		}
		return adds;
	}

	void tile_overrides::record_remove(std::string_view map_name, std::uint32_t map_id, int x, int y,
	                                   std::optional<teleport_destination> known_dest, bool on_server)
	{
		std::erase_if(m_ops, [&](const teleport_override_op& op)
		              { return op.what == teleport_override_op::kind::add && same_tile(op, map_name, x, y); });
		if (!on_server || is_removed(map_name, x, y))
		{
			return;
		}
		teleport_override_op op;
		op.what = teleport_override_op::kind::remove;
		op.map_name = std::string(map_name);
		op.map_id = map_id;
		op.x = x;
		op.y = y;
		op.dest = std::move(known_dest);
		m_ops.push_back(std::move(op));
	}

	void tile_overrides::record_add(std::string_view map_name, std::uint32_t map_id, int x, int y,
	                                teleport_destination dest)
	{
		const auto existing = std::ranges::find_if(m_ops, [&](const teleport_override_op& op)
		                                           { return op.what == teleport_override_op::kind::add && same_tile(op, map_name, x, y); });
		if (existing != m_ops.end())
		{
			existing->map_id = map_id;
			existing->dest = std::move(dest);
			return;
		}
		teleport_override_op op;
		op.what = teleport_override_op::kind::add;
		op.map_name = std::string(map_name);
		op.map_id = map_id;
		op.x = x;
		op.y = y;
		op.dest = std::move(dest);
		m_ops.push_back(std::move(op));
	}

	const blocked_override_op* tile_overrides::block_added_at(std::string_view map_name, int x, int y) const
	{
		const auto found = std::ranges::find_if(m_blocked, [&](const blocked_override_op& op)
		                                        { return op.what == blocked_override_op::kind::add && same_tile(op, map_name, x, y); });
		return found != m_blocked.end() ? &*found : nullptr;
	}

	const blocked_override_op* tile_overrides::block_removed_at(std::string_view map_name, int x, int y) const
	{
		const auto found = std::ranges::find_if(m_blocked, [&](const blocked_override_op& op)
		                                        { return op.what == blocked_override_op::kind::remove && same_tile(op, map_name, x, y); });
		return found != m_blocked.end() ? &*found : nullptr;
	}

	void tile_overrides::record_block(std::string_view map_name, std::uint32_t map_id, int x, int y, bool opened_in_force)
	{
		std::erase_if(m_blocked, [&](const blocked_override_op& op)
		              { return op.what == blocked_override_op::kind::remove && same_tile(op, map_name, x, y); });
		if (opened_in_force || block_added_at(map_name, x, y) != nullptr)
		{
			return; // the map's own block is back, or the add is already there
		}
		m_blocked.push_back({blocked_override_op::kind::add, std::string(map_name), map_id, x, y});
	}

	void tile_overrides::record_unblock(std::string_view map_name, std::uint32_t map_id, int x, int y,
	                                    bool blocked_in_force)
	{
		std::erase_if(m_blocked, [&](const blocked_override_op& op)
		              { return op.what == blocked_override_op::kind::add && same_tile(op, map_name, x, y); });
		if (blocked_in_force || block_removed_at(map_name, x, y) != nullptr)
		{
			return; // the map is as it was, or the remove is already there
		}
		m_blocked.push_back({blocked_override_op::kind::remove, std::string(map_name), map_id, x, y});
	}

	void tile_overrides::record_flag(std::string_view map_name, std::uint32_t map_id, int x, int y,
	                                 hb::shared::game::tile_flag flag, bool want_on, bool server_has)
	{
		std::erase_if(m_flags, [&](const flag_override_op& op)
		              { return op.flag == flag && same_tile(op, map_name, x, y); });
		if (want_on == server_has)
		{
			return; // the server's own state is what is wanted
		}
		m_flags.push_back({want_on ? flag_override_op::kind::add : flag_override_op::kind::remove, std::string(map_name),
		                   map_id, x, y, flag});
	}

	const hb::shared::net::debug_map_entry* teleport_table::find_map(std::uint32_t id) const
	{
		const auto found = std::ranges::find(maps, id, &hb::shared::net::debug_map_entry::map_id);
		return found != maps.end() ? &*found : nullptr;
	}

	const hb::shared::net::debug_map_entry* teleport_table::find_map(std::string_view name) const
	{
		const auto found = std::ranges::find_if(maps, [&](const hb::shared::net::debug_map_entry& entry)
		                                        { return entry.name == name; });
		return found != maps.end() ? &*found : nullptr;
	}

	bool teleport_table::has_row_at(int x, int y) const
	{
		return std::ranges::any_of(rows, [&](const hb::shared::net::debug_teleport_row& row)
		                           { return row.x == x && row.y == y; });
	}

	std::vector<effective_teleport> effective_teleports(const teleport_table& table, const tile_overrides& overrides,
	                                                    std::string_view map_name)
	{
		std::vector<effective_teleport> result;
		for (const hb::shared::net::debug_teleport_row& row : table.rows)
		{
			if (overrides.is_removed(map_name, row.x, row.y) || overrides.added_at(map_name, row.x, row.y) != nullptr)
			{
				continue;
			}
			result.push_back({row.x, row.y, row.dest_map_id, row.dest_x, row.dest_y});
		}
		for (const teleport_override_op* add : overrides.added_on(map_name))
		{
			result.push_back({add->x, add->y, add->dest->map_id, add->dest->x, add->dest->y});
		}
		return result;
	}

} // namespace hb::client

#endif
