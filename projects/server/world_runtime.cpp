#include "world_runtime.h"

#include "shared/game/spawn.h"
#include "shared/net/ports.h"
#include "shared/net/timing.h"
#include "shared/util/log.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <random>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <variant>

namespace hb::server
{

namespace
{

// world tick cadence - the ~20 TPS reference point (docs/decisions.md); scaffolding only.
constexpr auto tick_interval = std::chrono::milliseconds(50);
constexpr int max_accepts_per_tick = 8;

// How often the whole world's live state is flushed to the database (every entered player's position).
// A safety net against crashes/power loss between the authoritative disconnect saves; 4 minutes keeps
// the write load trivial while bounding how much progress a hard kill could lose.
constexpr double world_save_interval_seconds = 240.0;

// Anti-speedhack floor: the minimum real time between two accepted steps. Below the run cadence
// (0.304 s/tile) with margin for network jitter, so legitimate walking/running passes and a client
// stepping faster than humanly possible is rejected. (The original used a ~200 ms floor.)
constexpr double min_move_interval_seconds = 0.18;

// Interest radius in tiles: an entity is streamed to a client while within this Chebyshev distance of
// the client's own character. At the locked 1.25x zoom the visible view is 25x19 tiles (~13-tile
// half-extent from the centered player), so 20 keeps entities known a comfortable margin before they
// reach the view edge, while distant players are never streamed.
constexpr int aoi_radius_tiles = 20;

// Static objects stream within a larger radius than entities because the client draws objects out to
// 1.5x its tile-render radius so large objects (tall trees, buildings) do not blip in as they overhang
// into view. At the locked 1.25x zoom that client object-render radius is ceil(14 * 1.5 * 1.25) = 27
// tiles, so the server streams a few tiles past it. (Also used for teleport-tile streaming; they are
// ground tiles with no overhang, so 30 is more than enough there.) A wider zoom would need this raised.
constexpr int object_aoi_radius_tiles = 30;

// NPC simulation: an npc only thinks while a player is within this range (dormancy culling - idle
// NPCs cost nothing), and re-evaluates its behaviour / re-plans at most this often.
constexpr int npc_activation_radius_tiles = aoi_radius_tiles + 4;
constexpr double npc_decision_interval_seconds = 0.5;
constexpr int npc_wander_goal_attempts = 8; // tries to find a passable random wander tile before idling
constexpr const char* npc_display_name = "monster"; // placeholder until NPC types are data-driven

[[nodiscard]] bool known_contains(const std::vector<std::uint32_t>& ids, std::uint32_t id)
{
	return std::find(ids.begin(), ids.end(), id) != ids.end();
}

// Walkability oracle over a loaded map for the server-side pathfinder (NPCs). Same rule as the client
// (in-bounds AND not blocked AND not water) via the shared map_data::is_passable.
class map_passability final : public hb::shared::game::passability
{
public:
	explicit map_passability(const hb::shared::game::map_data& map) : m_map(map) {}

	[[nodiscard]] bool is_walkable(int x, int y) const override { return m_map.is_passable(x, y); }

private:
	const hb::shared::game::map_data& m_map;
};

void queue_entity_moved(hb::shared::net::connection& conn, std::uint32_t id,
                        const hb::shared::game::entity& subject)
{
	hb::shared::net::entity_moved message;
	message.object_id = id;
	message.x = subject.tile_x();
	message.y = subject.tile_y();
	message.direction = subject.facing();
	message.running = subject.action() == hb::shared::game::entity_action::run ? 1 : 0;
	conn.queue_message(message.serialize());
}

std::int64_t as_int64(const hb::shared::db::value& column)
{
	return std::get<std::int64_t>(column);
}

} // namespace

world_runtime::world_runtime(hb::shared::db::database& player, map_service& maps,
                             std::uint16_t interserver_port, std::uint16_t game_port,
                             std::size_t max_players)
	: m_player(player), m_maps(maps), m_interserver_port(interserver_port), m_game_port(game_port),
	  m_max_players(max_players)
{
}

std::size_t world_runtime::population() const
{
	std::size_t entered = 0;
	for (const client_session& client : m_clients)
	{
		if (client.entered)
		{
			++entered;
		}
	}
	return entered;
}

hb::shared::net::preload_response world_runtime::handle_preload(
	const hb::shared::net::preload_request& request, double now)
{
	using hb::shared::net::preload_result;
	hb::shared::net::preload_response response;
	response.ticket = request.ticket;

	// Confirm the character exists and belongs to the claimed account. The login server
	// already authenticated, but the world server never trusts that blindly.
	const auto character_rows = m_player.select(
		"characters", {"account_id"}, {{"id", static_cast<std::int64_t>(request.character_id)}}, 1);
	if (character_rows.empty())
	{
		log::warning("preload rejected: no character id {}", request.character_id);
		response.result = preload_result::character_not_found;
		return response;
	}
	if (as_int64(character_rows.front().at("account_id")) != static_cast<std::int64_t>(request.account_id))
	{
		log::warning("preload rejected: character {} not owned by account {}", request.character_id,
		             request.account_id);
		response.result = preload_result::character_not_found;
		return response;
	}

	// Stored position, falling back to the starting map's initial point when absent.
	std::string map_name{hb::shared::game::starting_map_name};
	int x = hb::shared::game::position_use_initial_point;
	int y = hb::shared::game::position_use_initial_point;
	int direction = hb::shared::game::default_spawn_direction;
	const auto position_rows =
		m_player.select("character_position", {"map_name", "x", "y", "direction"},
		                {{"character_id", static_cast<std::int64_t>(request.character_id)}}, 1);
	if (!position_rows.empty())
	{
		const auto& row = position_rows.front();
		map_name = std::get<std::string>(row.at("map_name"));
		x = static_cast<int>(as_int64(row.at("x")));
		y = static_cast<int>(as_int64(row.at("y")));
		direction = static_cast<int>(as_int64(row.at("direction")));
	}

	const auto spawn = m_maps.resolve_spawn(map_name, x, y, direction);
	if (!spawn.has_value())
	{
		response.result = preload_result::position_invalid;
		return response;
	}

	if (m_pending.size() + population() >= m_max_players)
	{
		log::warning("preload rejected: world full ({} in world, {} reserved)", population(),
		             m_pending.size());
		response.result = preload_result::world_full;
		return response;
	}

	pending_entry entry;
	entry.ticket = request.ticket;
	entry.account_id = static_cast<std::int64_t>(request.account_id);
	entry.character_id = static_cast<std::int64_t>(request.character_id);
	entry.character_name = request.character_name;
	entry.map_name = map_name;
	entry.spawn = *spawn;
	entry.deadline_seconds = now + hb::shared::net::preload_claim_timeout_seconds;
	m_pending.reserve(std::move(entry));

	log::info("preload reserved: '{}' (id {}) at ({},{}) on '{}' [ticket {}]", request.character_name,
	          request.character_id, spawn->x, spawn->y, map_name, request.ticket);
	response.result = preload_result::ok;
	return response;
}

void world_runtime::accept_peers()
{
	for (int i = 0; i < max_accepts_per_tick; ++i)
	{
		hb::shared::net::tcp_socket incoming;
		if (m_interserver_listener.accept(incoming) != hb::shared::net::socket_result::ok)
		{
			break;
		}
		m_peers.emplace_back(std::move(incoming));
		log::info("login link connected ({} active)", m_peers.size());
	}
}

void world_runtime::dispatch_peer(hb::shared::net::connection& peer,
                                  const hb::shared::net::message& received, double now)
{
	using namespace hb::shared::net;

	const auto id = peek_message_id(received);
	if (!id.has_value())
	{
		return;
	}
	switch (*id)
	{
	case message_id::preload_request:
	{
		const auto request = preload_request::deserialize(received);
		if (!request.has_value())
		{
			log::warning("malformed preload_request - ignored");
			return;
		}
		peer.queue_message(handle_preload(*request, now).serialize());
		break;
	}
	case message_id::preload_cancel:
	{
		const auto request = preload_cancel::deserialize(received);
		if (!request.has_value())
		{
			log::warning("malformed preload_cancel - ignored");
			return;
		}
		m_pending.cancel(request->ticket);
		log::info("preload cancelled [ticket {}]", request->ticket);
		break;
	}
	default:
		log::warning("unhandled inter-server message id 0x{:04x}", static_cast<std::uint16_t>(*id));
		break;
	}
}

void world_runtime::service_peers(double now)
{
	std::vector<hb::shared::net::message> received;
	for (auto peer = m_peers.begin(); peer != m_peers.end();)
	{
		received.clear();
		const bool alive = peer->pump_receive(received);
		for (const auto& incoming : received)
		{
			dispatch_peer(*peer, incoming, now);
		}
		if (!alive || !peer->flush())
		{
			peer->close();
			peer = m_peers.erase(peer);
			log::info("login link disconnected ({} active)", m_peers.size());
			continue;
		}
		++peer;
	}
}

void world_runtime::accept_clients()
{
	for (int i = 0; i < max_accepts_per_tick; ++i)
	{
		hb::shared::net::tcp_socket incoming;
		if (m_game_listener.accept(incoming) != hb::shared::net::socket_result::ok)
		{
			break;
		}
		m_clients.push_back(client_session{hb::shared::net::connection(std::move(incoming)), false, 0,
		                                   std::string{}, std::string{}, hb::shared::game::player{}, 0.0});
		log::info("client connected ({} session(s))", m_clients.size());
	}
}

hb::shared::net::world_enter_response world_runtime::handle_world_enter(
	client_session& session, const hb::shared::net::world_enter_request& request)
{
	using hb::shared::net::world_enter_result;
	hb::shared::net::world_enter_response response;

	auto claimed = m_pending.claim(request.ticket);
	if (!claimed.has_value() || claimed->character_name != request.character)
	{
		log::warning("world enter rejected: bad/expired ticket or name mismatch [ticket {}]",
		             request.ticket);
		response.result = world_enter_result::bad_ticket;
		return response;
	}

	const auto rows = m_player.select(
		"characters", {"name", "sex", "skin", "hair_style", "hair_color", "underwear_color", "level"},
		{{"id", claimed->character_id}}, 1);
	if (rows.empty())
	{
		log::error("world enter: character {} no longer exists", claimed->character_id);
		response.result = world_enter_result::server_error;
		return response;
	}
	const auto& row = rows.front();

	hb::shared::game::appearance look;
	look.sex = static_cast<std::uint8_t>(as_int64(row.at("sex")));
	look.skin = static_cast<std::uint8_t>(as_int64(row.at("skin")));
	look.hair_style = static_cast<std::uint8_t>(as_int64(row.at("hair_style")));
	look.hair_color = static_cast<std::uint8_t>(as_int64(row.at("hair_color")));
	look.underwear_color = static_cast<std::uint8_t>(as_int64(row.at("underwear_color")));
	const auto name = std::get<std::string>(row.at("name"));
	const auto level = static_cast<std::uint16_t>(as_int64(row.at("level")));

	const std::uint32_t object_id = m_next_object_id++;
	session.entered = true;
	session.character_id = claimed->character_id;
	session.name = name;
	session.map_name = claimed->map_name;
	session.entity.set_id(object_id);
	session.entity.set_tile(static_cast<std::int16_t>(claimed->spawn.x),
	                        static_cast<std::int16_t>(claimed->spawn.y));
	session.entity.set_direction(static_cast<std::uint8_t>(claimed->spawn.direction));
	session.entity.look() = look;

	response.result = world_enter_result::ok;
	response.object_id = object_id;
	response.map_name = claimed->map_name;
	response.x = claimed->spawn.x;
	response.y = claimed->spawn.y;
	response.direction = static_cast<std::uint8_t>(claimed->spawn.direction);
	response.look = look;
	response.name = name;
	response.level = level;

	log::info("player entered: '{}' (object {}) at ({},{}) on '{}'", name, object_id, claimed->spawn.x,
	          claimed->spawn.y, claimed->map_name);
	return response;
}

void world_runtime::service_clients(double now)
{
	std::vector<hb::shared::net::message> received;
	for (auto client = m_clients.begin(); client != m_clients.end();)
	{
		received.clear();
		const bool alive = client->conn.pump_receive(received);
		bool drop = false;
		for (const auto& incoming : received)
		{
			const auto id = hb::shared::net::peek_message_id(incoming);
			if (client->entered)
			{
				// in-world: route by message id (movement now; actions in later slices)
				if (id == hb::shared::net::message_id::move_request)
				{
					if (const auto move = hb::shared::net::move_request::deserialize(incoming))
					{
						handle_move(*client, *move, now);
					}
				}
				continue;
			}
			// pre-entry: only a valid world-enter is accepted; anything else is ignored
			const auto request = hb::shared::net::world_enter_request::deserialize(incoming);
			if (!request.has_value())
			{
				continue;
			}
			client->conn.queue_message(handle_world_enter(*client, *request).serialize());
			if (client->entered)
			{
				announce_enter(*client); // exchange appearances with everyone already in range
			}
			else
			{
				drop = true; // a rejected enter: send the reason, then drop the connection
			}
		}
		if (!alive || !client->conn.flush() || drop)
		{
			if (client->entered)
			{
				save_player(*client);    // persist the final position before the session is gone
				announce_leave(*client); // tell nearby clients this entity is gone
			}
			client->conn.close();
			client = m_clients.erase(client);
			log::info("client session closed ({} session(s))", m_clients.size());
			continue;
		}
		++client;
	}
}

void world_runtime::handle_move(client_session& session, const hb::shared::net::move_request& request,
                                double now)
{
	namespace game = hb::shared::game;

	// snap-back reject: tell the client our authoritative tile/facing so it reconciles
	const auto reject = [&]()
	{
		hb::shared::net::move_reject response;
		response.sequence = request.sequence;
		response.x = session.entity.tile_x();
		response.y = session.entity.tile_y();
		response.direction = session.entity.facing();
		session.conn.queue_message(response.serialize());
		log::debug("move reject: object {} seq {} (claimed {},{} -> {},{})", session.entity.id(),
		           request.sequence, request.from_x, request.from_y, request.to_x, request.to_y);
	};

	// 0. locked: a player who has committed to a teleport tile cannot move until the teleport resolves
	//    (it fires once the slide finishes; a rejection clears this). Snap back any move until then.
	if (session.teleport_pending)
	{
		reject();
		return;
	}

	// 1. the claimed origin must match where the server has the character (anti-desync / anti-cheat)
	if (request.from_x != session.entity.tile_x() || request.from_y != session.entity.tile_y())
	{
		reject();
		return;
	}
	// 2. the destination must be a single adjacent tile, and the facing must match that step
	const int dx = request.to_x - request.from_x;
	const int dy = request.to_y - request.from_y;
	if (dx < -1 || dx > 1 || dy < -1 || dy > 1 || (dx == 0 && dy == 0))
	{
		reject();
		return;
	}
	const game::direction step_dir = game::direction_from_delta(dx, dy);
	if (step_dir != static_cast<game::direction>(request.direction))
	{
		reject();
		return;
	}
	// 3. the destination must be standable on this map (in-bounds, not blocked, not water)
	const game::map_data* map = m_maps.map_of(session.map_name);
	if (map == nullptr || !map->is_passable(request.to_x, request.to_y))
	{
		reject();
		return;
	}
	// 4. anti-speedhack: a step may not arrive faster than the floor allows (below the run cadence)
	if (now - session.last_move_seconds < min_move_interval_seconds)
	{
		reject();
		return;
	}
	// 5. tile-claim: the destination must not already be held by another entity (player or npc). Two
	//    movers racing for one tile are resolved by processing order - the first to be serviced claims
	//    it, the second is rejected and snaps back. (Swap/follow stalls build on this.)
	if (tile_occupied(session.map_name, request.to_x, request.to_y, session.entity.id()))
	{
		reject();
		return;
	}

	// accept: advance the authoritative tile/facing to the validated destination, confirm, and stream
	// the step to every nearby client
	session.entity.set_direction(request.direction);
	session.entity.start_move(step_dir, request.running != 0);
	session.last_move_seconds = now;
	hb::shared::net::move_confirm response;
	response.sequence = request.sequence;
	session.conn.queue_message(response.serialize());
	log::debug("move ok: object {} seq {} -> ({},{})", session.entity.id(), request.sequence,
	           request.to_x, request.to_y);
	broadcast_move(session);

	// teleport: stepping onto a teleport tile STARTS a teleport, but the warp/rejection is deferred until
	// the client's render slide finishes (the player is then fully on the tile). Record it and lock the
	// player; resolve_pending_teleports completes it once teleport_resolve_seconds passes. The lock is set
	// AFTER the step is accepted, so the step itself confirms and the client slides onto the tile.
	if (const auto teleport = m_maps.teleport_at(session.map_name, request.to_x, request.to_y))
	{
		const hb::shared::game::entity_action slide_action =
			request.running != 0 ? hb::shared::game::entity_action::run
			                     : hb::shared::game::entity_action::walk_peace;
		session.teleport_pending = true;
		session.pending_teleport = *teleport;
		session.teleport_resolve_seconds = now + hb::shared::game::action_duration_seconds(slide_action);
	}
}

bool world_runtime::within_interest(const std::string& map_a, int ax, int ay, const std::string& map_b,
                                    int bx, int by) const
{
	if (map_a.empty() || map_a != map_b)
	{
		return false;
	}
	return hb::shared::game::chebyshev_distance(ax, ay, bx, by) <= aoi_radius_tiles;
}

bool world_runtime::tile_occupied(const std::string& map_name, int x, int y,
                                  std::uint32_t exclude_id) const
{
	for (const client_session& other : m_clients)
	{
		if (!other.entered || other.entity.id() == exclude_id || other.map_name != map_name)
		{
			continue;
		}
		if (other.entity.tile_x() == x && other.entity.tile_y() == y)
		{
			return true;
		}
	}
	for (const npc& other : m_npcs)
	{
		if (other.entity.id() == exclude_id || other.map_name != map_name)
		{
			continue;
		}
		if (other.entity.tile_x() == x && other.entity.tile_y() == y)
		{
			return true;
		}
	}
	return false;
}

bool world_runtime::stream_to(client_session& observer, std::uint32_t subject_id,
                              const std::string& subject_map, const hb::shared::game::entity& subject,
                              const std::string& subject_name)
{
	const bool in_range = within_interest(observer.map_name, observer.entity.tile_x(),
	                                      observer.entity.tile_y(), subject_map, subject.tile_x(),
	                                      subject.tile_y());
	const bool known = known_contains(observer.known_ids, subject_id);
	if (in_range)
	{
		if (known)
		{
			return true; // already visible - the caller may follow up with a moved
		}
		hb::shared::net::entity_appeared message;
		message.object_id = subject_id;
		message.x = subject.tile_x();
		message.y = subject.tile_y();
		message.direction = subject.facing();
		message.look = subject.look();
		message.name = subject_name;
		observer.conn.queue_message(message.serialize());
		observer.known_ids.push_back(subject_id);
		return false; // freshly appeared this call
	}
	if (known)
	{
		hb::shared::net::entity_vanished message;
		message.object_id = subject_id;
		observer.conn.queue_message(message.serialize());
		std::erase(observer.known_ids, subject_id);
	}
	return false;
}

void world_runtime::broadcast_move(client_session& mover)
{
	const std::uint32_t mover_id = mover.entity.id();
	for (client_session& other : m_clients)
	{
		if (&other == &mover || !other.entered)
		{
			continue;
		}
		// the mover stepped -> other sees the step (or a fresh appearance / vanish on a range change)
		if (stream_to(other, mover_id, mover.map_name, mover.entity, mover.name))
		{
			queue_entity_moved(other.conn, mover_id, mover.entity);
		}
		// the mover's own view of the (stationary) other player: appeared / vanished on a range change
		stream_to(mover, other.entity.id(), other.map_name, other.entity, other.name);
	}
	// the mover's view of every npc may also change as it crosses their interest range
	for (npc& other : m_npcs)
	{
		stream_to(mover, other.entity.id(), other.map_name, other.entity, npc_display_name);
	}
	// the mover's view of static objects and teleport tiles also changes as it moves (neither moves itself)
	stream_objects(mover);
	stream_teleports(mover);
}

void world_runtime::broadcast_npc_move(npc& subject)
{
	const std::uint32_t subject_id = subject.entity.id();
	for (client_session& observer : m_clients)
	{
		if (!observer.entered)
		{
			continue;
		}
		if (stream_to(observer, subject_id, subject.map_name, subject.entity, npc_display_name))
		{
			queue_entity_moved(observer.conn, subject_id, subject.entity);
		}
	}
}

void world_runtime::announce_enter(client_session& newcomer)
{
	for (client_session& other : m_clients)
	{
		if (&other == &newcomer || !other.entered)
		{
			continue;
		}
		stream_to(newcomer, other.entity.id(), other.map_name, other.entity, other.name);
		stream_to(other, newcomer.entity.id(), newcomer.map_name, newcomer.entity, newcomer.name);
	}
	for (npc& other : m_npcs)
	{
		stream_to(newcomer, other.entity.id(), other.map_name, other.entity, npc_display_name);
	}
	stream_objects(newcomer);
	stream_teleports(newcomer);
}

void world_runtime::stream_objects(client_session& observer)
{
	std::vector<map_object_instance> in_range;
	m_maps.objects_in_interest(observer.map_name, observer.entity.tile_x(), observer.entity.tile_y(),
	                           object_aoi_radius_tiles, in_range);

	// appeared: in range now, not yet known
	std::unordered_set<std::uint32_t> in_range_ids;
	in_range_ids.reserve(in_range.size());
	for (const map_object_instance& object : in_range)
	{
		in_range_ids.insert(object.object_id);
		if (known_contains(observer.known_object_ids, object.object_id))
		{
			continue;
		}
		hb::shared::net::object_appeared message;
		message.object_id = object.object_id;
		message.display_id = object.display_id;
		message.x = static_cast<std::int16_t>(object.x);
		message.y = static_cast<std::int16_t>(object.y);
		observer.conn.queue_message(message.serialize());
		observer.known_object_ids.push_back(object.object_id);
	}

	// vanished: known but no longer in range (swap-erase; order does not matter)
	for (std::size_t i = 0; i < observer.known_object_ids.size();)
	{
		const std::uint32_t id = observer.known_object_ids[i];
		if (in_range_ids.contains(id))
		{
			++i;
			continue;
		}
		hb::shared::net::object_vanished message;
		message.object_id = id;
		observer.conn.queue_message(message.serialize());
		observer.known_object_ids[i] = observer.known_object_ids.back();
		observer.known_object_ids.pop_back();
	}
}

void world_runtime::stream_teleports(client_session& observer)
{
	std::vector<map_teleport> in_range;
	m_maps.teleports_in_interest(observer.map_name, observer.entity.tile_x(), observer.entity.tile_y(),
	                             object_aoi_radius_tiles, in_range);

	// appeared: in range now, not yet known. Teleport tiles are keyed by their packed (x<<16|y) tile.
	std::unordered_set<std::uint32_t> in_range_keys;
	in_range_keys.reserve(in_range.size());
	for (const map_teleport& teleport : in_range)
	{
		const std::uint32_t key = (static_cast<std::uint32_t>(teleport.x) << 16) |
		                          static_cast<std::uint32_t>(teleport.y);
		in_range_keys.insert(key);
		if (known_contains(observer.known_teleport_tiles, key))
		{
			continue;
		}
		hb::shared::net::teleport_tile_appeared message;
		message.x = static_cast<std::int16_t>(teleport.x);
		message.y = static_cast<std::int16_t>(teleport.y);
		observer.conn.queue_message(message.serialize());
		observer.known_teleport_tiles.push_back(key);
	}

	// vanished: known but no longer in range (swap-erase; order does not matter)
	for (std::size_t i = 0; i < observer.known_teleport_tiles.size();)
	{
		const std::uint32_t key = observer.known_teleport_tiles[i];
		if (in_range_keys.contains(key))
		{
			++i;
			continue;
		}
		hb::shared::net::teleport_tile_vanished message;
		message.x = static_cast<std::int16_t>((key >> 16) & 0xffffu);
		message.y = static_cast<std::int16_t>(key & 0xffffu);
		observer.conn.queue_message(message.serialize());
		observer.known_teleport_tiles[i] = observer.known_teleport_tiles.back();
		observer.known_teleport_tiles.pop_back();
	}
}

bool world_runtime::teleport_allowed(const client_session& session, const map_teleport& teleport) const
{
	// No requirements yet: every teleport is allowed. This is the single future hook where per-teleport
	// and map-entry requirements (level gates, items, faction, etc.) will be checked.
	static_cast<void>(session);
	static_cast<void>(teleport);
	return true;
}

void world_runtime::perform_warp(client_session& session, const map_teleport& teleport)
{
	// Resolve the destination, reusing spawn validation: dest_x/dest_y of -1 -> the dest map's initial
	// point; otherwise that exact tile (facing south, the spawn default - the teleport table has no
	// direction column). An invalid/blocked destination aborts the warp (the player simply stays put).
	constexpr int default_facing = static_cast<int>(hb::shared::game::direction::south);
	const auto spawn = m_maps.resolve_spawn(teleport.dest_map, teleport.dest_x, teleport.dest_y, default_facing);
	if (!spawn)
	{
		log::warning("teleport aborted: '{}' -> {} ({},{}) is not a valid destination", session.name,
		             teleport.dest_map, teleport.dest_x, teleport.dest_y);
		return;
	}

	const std::string from_map = session.map_name;

	// Drop the player from the OLD map's observers FIRST, while the session still names the old map.
	announce_leave(session);

	// Switch map and SNAP the player to the destination (no slide), standing and facing the spawn dir.
	session.map_name = teleport.dest_map;
	session.entity.set_tile(static_cast<std::int16_t>(spawn->x), static_cast<std::int16_t>(spawn->y));
	session.entity.set_direction(static_cast<std::uint8_t>(spawn->direction));
	session.entity.start_action(hb::shared::game::entity_action::stand_peace);

	// The interest sets all reference OLD-map subjects/objects/tiles - clear them so the new map streams
	// fresh, and reset the blocked-teleport log so it is once-per-tile per visit.
	session.known_ids.clear();
	session.known_object_ids.clear();
	session.known_teleport_tiles.clear();
	session.logged_blocked_teleports.clear();

	// Tell the client to load the new map and reset its world state BEFORE the new AOI streams arrive.
	hb::shared::net::world_warp warp;
	warp.map_name = session.map_name;
	warp.x = static_cast<std::int16_t>(spawn->x);
	warp.y = static_cast<std::int16_t>(spawn->y);
	warp.direction = static_cast<std::uint8_t>(spawn->direction);
	session.conn.queue_message(warp.serialize());

	// Re-establish the new map's AOI and persist the new authoritative position immediately. announce_enter
	// streams everything in range to the (effectively new) arrival: other players + npcs, AND the static
	// objects + teleport tiles (it calls stream_objects + stream_teleports itself), so the new map fills in.
	announce_enter(session);
	save_player(session);

	log::info("teleport: '{}' warped {} -> {} ({},{})", session.name, from_map, session.map_name, spawn->x,
	          spawn->y);
}

void world_runtime::resolve_pending_teleports(double now)
{
	// A teleport set by handle_move fires only once the mover's render slide has finished, so the player
	// is fully on the tile before it warps. Players only - npcs have no session and never set this. Until
	// it resolves the player stays locked (handle_move rejects its moves): allowed -> warp (re-snaps it
	// onto the destination); rejected -> clear the lock so the player is free again, logging once per tile.
	for (client_session& session : m_clients)
	{
		if (!session.entered || !session.teleport_pending || now < session.teleport_resolve_seconds)
		{
			continue;
		}
		const map_teleport teleport = session.pending_teleport;
		session.teleport_pending = false;
		if (teleport_allowed(session, teleport))
		{
			perform_warp(session, teleport);
		}
		else
		{
			const std::uint32_t key =
				(static_cast<std::uint32_t>(teleport.x) << 16) | static_cast<std::uint32_t>(teleport.y);
			if (session.logged_blocked_teleports.insert(key).second)
			{
				log::info("teleport blocked: '{}' at {} ({},{}) -> {} (requirements not met)", session.name,
				          session.map_name, teleport.x, teleport.y, teleport.dest_map);
			}
		}
	}
}

void world_runtime::announce_leave(const client_session& leaver)
{
	const std::uint32_t leaver_id = leaver.entity.id();
	for (client_session& other : m_clients)
	{
		if (&other == &leaver || !other.entered || !known_contains(other.known_ids, leaver_id))
		{
			continue;
		}
		hb::shared::net::entity_vanished message;
		message.object_id = leaver_id;
		other.conn.queue_message(message.serialize());
		std::erase(other.known_ids, leaver_id);
	}
}

void world_runtime::save_player(const client_session& session)
{
	if (!session.entered || session.character_id == 0)
	{
		return;
	}
	// snapshot the authoritative instance and persist what is durable (its world position). As the
	// entity gains stats/inventory, persist those here too from the same snapshot.
	const std::int64_t affected = m_player.update(
		"character_position",
		{{"map_name", session.map_name},
		 {"x", static_cast<std::int64_t>(session.entity.tile_x())},
		 {"y", static_cast<std::int64_t>(session.entity.tile_y())},
		 {"direction", static_cast<std::int64_t>(session.entity.facing())}},
		{{"character_id", session.character_id}});
	if (affected < 0)
	{
		log::warning("save position failed for character {} ('{}')", session.character_id, session.name);
	}
	else
	{
		log::debug("saved position: character {} -> '{}' ({},{}) dir {}", session.character_id,
		           session.map_name, session.entity.tile_x(), session.entity.tile_y(),
		           session.entity.facing());
	}
}

void world_runtime::save_all_players()
{
	std::size_t saved = 0;
	for (const client_session& session : m_clients)
	{
		if (session.entered)
		{
			save_player(session);
			++saved;
		}
	}
	if (saved != 0)
	{
		log::info("world save: persisted {} player position(s)", saved);
	}
}

world_runtime::client_session* world_runtime::find_session(std::uint32_t object_id)
{
	for (client_session& client : m_clients)
	{
		if (client.entered && client.entity.id() == object_id)
		{
			return &client;
		}
	}
	return nullptr;
}

world_runtime::client_session* world_runtime::nearest_player(const npc& subject, int radius)
{
	client_session* best = nullptr;
	int best_distance = radius + 1;
	for (client_session& client : m_clients)
	{
		if (!client.entered || client.map_name != subject.map_name)
		{
			continue;
		}
		const int distance = hb::shared::game::chebyshev_distance(
			client.entity.tile_x(), client.entity.tile_y(), subject.entity.tile_x(), subject.entity.tile_y());
		if (distance <= radius && distance < best_distance)
		{
			best_distance = distance;
			best = &client;
		}
	}
	return best;
}

void world_runtime::spawn_npcs()
{
	namespace game = hb::shared::game;

	// First cut: a handful of wanderers near the starting map's spawn point so a player meets them
	// immediately. (Per-NPC type/spawn data in world.db, and the dev waypoint route, are later work;
	// the behaviour state machine below is the substance and scales to many NPCs via dormancy culling.)
	constexpr std::string_view starting_map = "default";
	const game::map_data* map = m_maps.map_of(starting_map);
	const auto anchor = m_maps.resolve_spawn(starting_map, -1, -1, 0);
	if (map == nullptr || !anchor.has_value())
	{
		return;
	}

	// a mix of distances from the spawn anchor: the near pair sit inside aggro range (they will chase a
	// player standing at the spawn), the far pair sit outside it (they wander) - exercises both branches
	constexpr int offsets[][2] = {{4, 0}, {0, 4}, {11, 0}, {0, 11}};
	for (const auto& offset : offsets)
	{
		const int x = anchor->x + offset[0];
		const int y = anchor->y + offset[1];
		if (!map->is_passable(x, y) || tile_occupied(std::string(starting_map), x, y, 0))
		{
			continue;
		}
		npc spawned;
		spawned.map_name = std::string(starting_map);
		spawned.spawn_x = x;
		spawned.spawn_y = y;
		spawned.entity.set_id(m_next_object_id++);
		spawned.entity.set_tile(static_cast<std::int16_t>(x), static_cast<std::int16_t>(y));
		spawned.entity.set_direction(static_cast<std::uint8_t>(game::direction::south));
		spawned.entity.start_action(game::entity_action::stand_peace);
		m_npcs.push_back(std::move(spawned));
	}
	log::info("world: spawned {} npc(s) on '{}'", m_npcs.size(), starting_map);
}

void world_runtime::decide_npc(npc& subject, const hb::shared::game::map_data& map, double now)
{
	namespace game = hb::shared::game;
	static_cast<void>(now);

	const map_passability passable(map);
	const game::tile_coord here{subject.entity.tile_x(), subject.entity.tile_y()};
	const game::tile_coord spawn{subject.spawn_x, subject.spawn_y};

	client_session* target = subject.target_id != 0 ? find_session(subject.target_id) : nullptr;

	// while chasing, drop the target if it is gone, has run beyond the leash, or we have strayed too far
	if (subject.state == npc::ai_state::chase)
	{
		const bool target_ok = target != nullptr && target->map_name == subject.map_name;
		const bool target_leashed =
			target_ok && game::chebyshev_distance(target->entity.tile_x(), target->entity.tile_y(),
			                                      subject.spawn_x, subject.spawn_y) > subject.leash_radius;
		const bool we_strayed =
			game::chebyshev_distance(here.x, here.y, subject.spawn_x, subject.spawn_y) > subject.leash_radius;
		if (!target_ok || target_leashed || we_strayed)
		{
			subject.target_id = 0;
			subject.state = npc::ai_state::returning;
			subject.path.clear();
			subject.path_index = 0;
			target = nullptr;
		}
	}

	// acquire a target while wandering: the nearest player inside aggro range
	if (subject.state == npc::ai_state::wander)
	{
		client_session* prey = nearest_player(subject, subject.aggro_radius);
		if (prey != nullptr)
		{
			subject.target_id = prey->entity.id();
			subject.state = npc::ai_state::chase;
			subject.path.clear();
			subject.path_index = 0;
			target = prey;
			log::debug("npc {} acquired target {}", subject.entity.id(), subject.target_id);
		}
	}

	// (re)plan the path for the current state
	if (subject.state == npc::ai_state::chase && target != nullptr)
	{
		subject.path = game::find_path(passable, here,
		                               {target->entity.tile_x(), target->entity.tile_y()});
		subject.path_index = 0;
	}
	else if (subject.state == npc::ai_state::returning)
	{
		if (here == spawn)
		{
			subject.state = npc::ai_state::wander;
			subject.path.clear();
			subject.path_index = 0;
		}
		else
		{
			subject.path = game::find_path(passable, here, spawn);
			subject.path_index = 0;
		}
	}
	else if (subject.state == npc::ai_state::wander && subject.path_index >= subject.path.size())
	{
		// pick a random reachable tile within wander_radius of spawn and path there
		std::uniform_int_distribution<int> offset(-subject.wander_radius, subject.wander_radius);
		game::tile_coord goal = spawn;
		for (int attempt = 0; attempt < npc_wander_goal_attempts; ++attempt)
		{
			const int gx = subject.spawn_x + offset(m_rng);
			const int gy = subject.spawn_y + offset(m_rng);
			if (map.is_passable(gx, gy))
			{
				goal = {gx, gy};
				break;
			}
		}
		subject.path = game::find_path(passable, here, goal);
		subject.path_index = 0;
	}
}

void world_runtime::tick_npcs(double now)
{
	namespace game = hb::shared::game;
	for (npc& subject : m_npcs)
	{
		const game::map_data* map = m_maps.map_of(subject.map_name);
		if (map == nullptr)
		{
			continue;
		}
		// dormancy: only simulate npcs with a player nearby (idle npcs across the world cost nothing)
		if (nearest_player(subject, npc_activation_radius_tiles) == nullptr)
		{
			continue;
		}

		if (now >= subject.next_decision_time)
		{
			decide_npc(subject, *map, now);
			subject.next_decision_time = now + npc_decision_interval_seconds;
		}

		if (now >= subject.next_step_time && subject.path_index < subject.path.size())
		{
			const game::tile_coord next = subject.path[subject.path_index];
			if (!map->is_passable(next.x, next.y) ||
			    tile_occupied(subject.map_name, next.x, next.y, subject.entity.id()))
			{
				// terrain or another entity blocks the next tile: drop the plan and re-decide at once
				subject.path.clear();
				subject.path_index = 0;
				subject.next_decision_time = now;
			}
			else
			{
				const game::direction dir = game::direction_from_delta(next.x - subject.entity.tile_x(),
				                                                        next.y - subject.entity.tile_y());
				subject.entity.start_move(dir, false);
				++subject.path_index;
				subject.next_step_time = now + subject.step_interval;
				broadcast_npc_move(subject);
			}
		}
	}
}

int world_runtime::run(double run_seconds)
{
	if (!m_interserver_listener.listen(m_interserver_port))
	{
		log::error("world: inter-server listen failed on port {}", m_interserver_port);
		return 1;
	}
	log::info("world: inter-server channel listening on port {}", m_interserver_port);

	if (!m_game_listener.listen(m_game_port))
	{
		log::error("world: game listen failed on port {}", m_game_port);
		m_interserver_listener.close();
		return 1;
	}
	log::info("world: game port listening on port {}", m_game_port);

	// NPC spawning is intentionally OFF for now: focusing on single-player movement feel (user request
	// 2026-06-14). The AI (spawn_npcs / tick_npcs) is built and verified - re-enable this call once
	// remote-entity presentation is polished (e.g. a remote that stops should drop out of its walk
	// animation; that needs a stop signal in the entity stream).
	// spawn_npcs();

	const auto started = std::chrono::steady_clock::now();
	// seed the periodic-save timer so the first world save happens one interval in, not immediately
	m_last_world_save_seconds = std::chrono::duration<double>(started.time_since_epoch()).count();
	bool running = true;
	while (running)
	{
		const auto tick_start = std::chrono::steady_clock::now();
		const double now = std::chrono::duration<double>(tick_start.time_since_epoch()).count();

		accept_peers();
		accept_clients();
		service_peers(now);
		// step the NPCs first so their broadcasts flush in the same service_clients pass below
		tick_npcs(now);
		// fire any teleport whose mover has now finished sliding onto the tile, BEFORE servicing clients
		// so the resulting warp message + new-map AOI streams flush in this same tick
		resolve_pending_teleports(now);
		service_clients(now);
		if (now - m_last_world_save_seconds >= world_save_interval_seconds)
		{
			save_all_players(); // periodic safety-net flush of every live position
			m_last_world_save_seconds = now;
		}
		const std::size_t expired = m_pending.sweep(now);
		if (expired != 0)
		{
			log::info("world: {} unclaimed reservation(s) expired", expired);
		}

		if (run_seconds > 0.0 &&
		    std::chrono::duration<double>(tick_start - started).count() >= run_seconds)
		{
			running = false;
			continue;
		}
		std::this_thread::sleep_until(tick_start + tick_interval);
	}

	log::info("world: shutting down ({} player(s), {} login link(s) open)", m_clients.size(),
	          m_peers.size());
	save_all_players(); // flush every live position on a clean shutdown
	m_clients.clear();
	m_peers.clear();
	m_game_listener.close();
	m_interserver_listener.close();
	return 0;
}

} // namespace hb::server
