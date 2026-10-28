#include "world_runtime.h"

#include "shared/util/self_test.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// HB-0753: the teleport override tool's read-only debug table. Debug builds only. Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	void world_runtime::handle_debug_teleport_query(client_session& session,
	                                                const hb::shared::net::debug_teleport_query&)
	{
		namespace net = hb::shared::net;
		if (!session.entered)
		{
			return;
		}
		net::debug_teleport_table table;
		table.map_id = static_cast<std::uint32_t>(session.map_id);
		for (const map_teleport& teleport : m_maps.teleports_of(session.map_id))
		{
			net::debug_teleport_row row;
			row.x = static_cast<std::int16_t>(teleport.x);
			row.y = static_cast<std::int16_t>(teleport.y);
			row.dest_map_id = static_cast<std::uint32_t>(teleport.dest_map_id);
			row.dest_x = static_cast<std::int16_t>(teleport.dest_x);
			row.dest_y = static_cast<std::int16_t>(teleport.dest_y);
			table.rows.push_back(row);
		}
		for (const map_identity& identity : m_maps.loaded_maps())
		{
			const hb::shared::game::map_data* data = m_maps.map_of(identity.id);
			if (data == nullptr)
			{
				continue;
			}
			net::debug_map_entry entry;
			entry.map_id = static_cast<std::uint32_t>(identity.id);
			entry.name = identity.name;
			entry.width = static_cast<std::uint16_t>(data->width);
			entry.height = static_cast<std::uint16_t>(data->height);
			table.maps.push_back(std::move(entry));
		}
		session.conn.queue_message(table.serialize());
	}

	bool world_runtime::self_test_debug_teleport_table(hb::shared::db::database& world, map_service& maps)
	{
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		// The wire: an empty table, then rows with a spawn destination and a named map.
		constexpr std::uint32_t wire_map_id = 7;
		constexpr std::int16_t wire_x = 12;
		constexpr std::int16_t wire_y = 34;
		constexpr std::uint32_t wire_dest_map = 9;
		constexpr std::int16_t wire_dest_x = 56;
		constexpr std::int16_t wire_dest_y = 78;
		constexpr std::uint16_t wire_width = 300;
		constexpr std::uint16_t wire_height = 200;
		net::debug_teleport_table empty_table;
		empty_table.map_id = wire_map_id;
		const auto empty_back = net::debug_teleport_table::deserialize(empty_table.serialize());
		check(empty_back.has_value() && empty_back->map_id == wire_map_id && empty_back->rows.empty() &&
		          empty_back->maps.empty(),
		      "debug teleports: an empty table round trips");

		net::debug_teleport_table full_table;
		full_table.map_id = wire_map_id;
		full_table.rows.push_back({wire_x, wire_y, wire_dest_map, wire_dest_x, wire_dest_y});
		full_table.rows.push_back({wire_x, wire_y, wire_dest_map, net::debug_teleport_spawn_coord,
		                           net::debug_teleport_spawn_coord});
		full_table.maps.push_back({wire_map_id, "test_map", wire_width, wire_height});
		const auto full_back = net::debug_teleport_table::deserialize(full_table.serialize());
		check(full_back.has_value() && full_back->rows.size() == 2 && full_back->rows[0].dest_x == wire_dest_x &&
		          full_back->rows[0].dest_y == wire_dest_y && full_back->rows[0].dest_map_id == wire_dest_map &&
		          full_back->rows[1].dest_x == net::debug_teleport_spawn_coord &&
		          full_back->rows[1].dest_y == net::debug_teleport_spawn_coord && full_back->rows[1].x == wire_x &&
		          full_back->maps.size() == 1 && full_back->maps[0].map_id == wire_map_id &&
		          full_back->maps[0].name == "test_map" && full_back->maps[0].width == wire_width &&
		          full_back->maps[0].height == wire_height,
		      "debug teleports: rows (a -1/-1 spawn destination included) and a named map round trip");

		net::message trailing = full_table.serialize();
		trailing.payload.push_back(0);
		net::message truncated = full_table.serialize();
		truncated.payload.pop_back();
		net::message query_trailing = net::debug_teleport_query{}.serialize();
		query_trailing.payload.push_back(0);
		check(!net::debug_teleport_table::deserialize(trailing).has_value() &&
		          !net::debug_teleport_table::deserialize(truncated).has_value() &&
		          net::debug_teleport_query::deserialize(net::debug_teleport_query{}.serialize()).has_value() &&
		          !net::debug_teleport_query::deserialize(query_trailing).has_value(),
		      "debug teleports: trailing and short bytes refused, the empty query round trips");

		// The reply: a session on a map with known teleports gets exactly its rows and every loaded map.
		self_test_rig rig(world, maps);
		std::optional<map_identity> with_teleports;
		for (const map_identity& identity : maps.loaded_maps())
		{
			if (!maps.teleports_of(identity.id).empty())
			{
				with_teleports = identity;
				break;
			}
		}
		check(rig.loaded && with_teleports.has_value(), "debug teleports: a loaded map has teleport rows");
		if (!rig.loaded || !with_teleports.has_value())
		{
			return check.ok();
		}
		constexpr std::uint32_t test_object_id = 0x7F000753;
		constexpr std::int64_t test_character = 9753;
		const std::vector<map_teleport> known = maps.teleports_of(with_teleports->id);
		world_runtime& sim = *rig.sim;
		client_session& caller =
			sim.self_test_enter_player(test_object_id, test_character, *with_teleports, known[0].x, known[0].y);
		const std::size_t mark = caller.conn.queued_bytes().size();
		sim.handle_debug_teleport_query(caller, net::debug_teleport_query{});
		std::optional<net::debug_teleport_table> reply;
		for (const net::message& sent : self_test_queued_messages(caller, mark))
		{
			if (net::peek_message_id(sent) == net::message_id::debug_teleport_table)
			{
				reply = net::debug_teleport_table::deserialize(sent);
			}
		}
		bool rows_match = reply.has_value() && reply->rows.size() == std::min(known.size(), net::max_debug_teleport_rows);
		for (std::size_t at = 0; rows_match && at < reply->rows.size(); ++at)
		{
			rows_match = reply->rows[at].x == known[at].x && reply->rows[at].y == known[at].y &&
			             reply->rows[at].dest_map_id == known[at].dest_map_id &&
			             reply->rows[at].dest_x == known[at].dest_x && reply->rows[at].dest_y == known[at].dest_y;
		}
		check(rows_match && reply->map_id == with_teleports->id, "debug teleports: the reply carries the map's rows as booted");
		const std::vector<map_identity> loaded = maps.loaded_maps();
		bool maps_match = reply.has_value() && reply->maps.size() == std::min(loaded.size(), net::max_debug_teleport_maps);
		for (std::size_t at = 0; maps_match && at < reply->maps.size(); ++at)
		{
			const hb::shared::game::map_data* data = maps.map_of(loaded[at].id);
			maps_match = data != nullptr && reply->maps[at].map_id == loaded[at].id &&
			             reply->maps[at].name == loaded[at].name && reply->maps[at].width == data->width &&
			             reply->maps[at].height == data->height;
		}
		check(maps_match, "debug teleports: the reply lists every loaded map with name and size");

		// Not in the world: nothing is sent.
		caller.entered = false;
		const std::size_t quiet_mark = caller.conn.queued_bytes().size();
		sim.handle_debug_teleport_query(caller, net::debug_teleport_query{});
		check(self_test_queued_messages(caller, quiet_mark).empty(),
		      "debug teleports: a session not in the world is dropped silently");
		return check.ok();
	}

}

#endif
