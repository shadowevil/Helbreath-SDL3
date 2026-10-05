#include "world_runtime.h"

#include "schema_identity.h"
#include "shared/game/spawn.h"
#include "shared/net/timing.h"
#include "shared/util/log.h"

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// The world runtime's link to the login server: peer accept and verify, preload and presence requests.
// Members declared in world_runtime.h.

namespace hb::server
{

	hb::shared::net::preload_response world_runtime::handle_preload(
		const hb::shared::net::preload_request& request, double now, stored_character loaded)
	{
		using hb::shared::net::preload_result;
		if (std::optional<hb::shared::net::preload_response> refusal = unsaveable_refusal(request))
		{
			return *refusal;
		}
		hb::shared::net::preload_response response;
		response.ticket = request.ticket;

		switch (loaded.status)
		{
		case stored_character_status::loaded:
			break;
		case stored_character_status::read_failed:
			// A failed read is not a missing character, and never an empty inventory.
			log::warning("preload refused for character {}: the character read failed", request.character_id);
			response.result = preload_result::server_error;
			return response;
		case stored_character_status::not_found:
			log::warning("preload rejected: no character id {}", request.character_id);
			response.result = preload_result::character_not_found;
			return response;
		case stored_character_status::not_owned:
			log::warning("preload rejected: character {} not owned by account {}", request.character_id,
			             request.account_id);
			response.result = preload_result::character_not_found;
			return response;
		}
		// One session per character: a second would load the same items beside the first's live copy, and both
		// could then drop them (duplication). The old session must close before the character enters again.
		if (find_session_by_character(static_cast<std::int64_t>(request.character_id)) != nullptr)
		{
			log::warning("preload refused for character {}: it is still in the world on another session",
			             request.character_id);
			response.result = preload_result::already_in_game;
			return response;
		}

		// Stored position, falling back to the starting map's initial point when absent.
		std::string map_name{hb::shared::game::starting_map_name};
		int x = hb::shared::game::position_use_initial_point;
		int y = hb::shared::game::position_use_initial_point;
		int direction = hb::shared::game::default_spawn_direction;
		if (loaded.position.has_value())
		{
			const stored_position& position = *loaded.position;
			const std::string* stored_map = m_maps.name_of(position.map_id);
			if (stored_map == nullptr)
			{
				// the character_position key to maps makes this unreachable; never guess a map if it happens
				log::warning("preload rejected: character {} stands on map id {}, which hb_world lacks",
				             request.character_id, position.map_id);
				response.result = preload_result::position_invalid;
				return response;
			}
			map_name = *stored_map;
			x = static_cast<int>(position.x);
			y = static_cast<int>(position.y);
			direction = static_cast<int>(position.direction);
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

		log::info("preload reserved: '{}' (id {}) at ({},{}) on '{}' [ticket {}] - {} item(s), {} spell(s), {} "
		          "buy-back row(s), read in {:.1f} ms after {:.1f} ms queued",
		          request.character_name, request.character_id, spawn->x, spawn->y, map_name, request.ticket,
		          loaded.items.size(), loaded.spells.size(), loaded.buyback.size(), loaded.read_milliseconds,
		          loaded.queued_milliseconds);
		pending_entry entry;
		entry.ticket = request.ticket;
		entry.account_id = static_cast<std::int64_t>(request.account_id);
		entry.character_id = static_cast<std::int64_t>(request.character_id);
		entry.character_name = request.character_name;
		entry.map_name = map_name;
		entry.spawn = *spawn;
		entry.deadline_seconds = now + hb::shared::net::preload_claim_timeout_seconds;
		entry.character = std::move(loaded);
		m_pending.reserve(std::move(entry));
		response.result = preload_result::ok;
		return response;
	}

	void world_runtime::accept_peers(double now)
	{
		for (int i = 0; i < max_accepts_per_tick; ++i)
		{
			hb::shared::net::tcp_socket incoming;
			if (m_interserver_listener.accept(incoming) != hb::shared::net::socket_result::ok)
			{
				break;
			}
			m_peers.push_back(peer_session{hb::shared::net::connection(std::move(incoming))});
			m_peers.back().accepted_at_seconds = now;
			m_peers.back().link_id = m_next_link_id++;
			log::info("login link connected ({} active), awaiting its hb_schema hello", m_peers.size());
		}
	}

	bool world_runtime::verify_peer(peer_session& peer, const hb::shared::net::message& received)
	{
		using namespace hb::shared::net;

		const auto id = peek_message_id(received);
		if (!id.has_value() || *id != message_id::interserver_hello)
		{
			log::warning("login link closed: its first message was not interserver_hello (0x{:04x})",
			             id.has_value() ? static_cast<std::uint16_t>(*id) : 0);
			return false;
		}
		const auto hello = interserver_hello::deserialize(received);
		if (!hello.has_value())
		{
			log::warning("login link closed: malformed interserver_hello");
			return false;
		}
		const interserver_hello_response response = answer_interserver_hello(*hello, schema_library_hash());
		peer.conn.queue_message(response.serialize());
		if (response.verdict != interserver_verdict::accepted)
		{
			log::error("login link refused: hb_schema mismatch - world {}, login {}; rebuild both servers from one "
			           "source state",
			           schema_library_hash(), printable_schema_hash(hello->schema_hash));
			return false;
		}
		peer.verified = true;
		log::info("login link verified (hb_schema {})", schema_library_hash());
		return true;
	}

	void world_runtime::dispatch_peer(peer_session& peer, const hb::shared::net::message& received)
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
			route_preload_request(peer, received);
			break;
		case message_id::preload_cancel:
			route_preload_cancel(received);
			break;
		case message_id::character_presence_request:
			route_presence_request(peer, received);
			break;
		default:
			log::warning("unhandled inter-server message id 0x{:04x}", static_cast<std::uint16_t>(*id));
			break;
		}
	}

	void world_runtime::route_preload_request(peer_session& peer, const hb::shared::net::message& received)
	{
		const auto request = hb::shared::net::preload_request::deserialize(received);
		if (!request.has_value())
		{
			log::warning("malformed preload_request - ignored");
			return;
		}
		// Refused now: a read behind a stalled queue would only run out the login server's timeout.
		if (const std::optional<hb::shared::net::preload_response> refusal = unsaveable_refusal(*request))
		{
			peer.conn.queue_message(refusal->serialize());
			return;
		}
		defer_preload(peer.link_id, *request);
	}

	void world_runtime::defer_preload(std::uint64_t link_id, const hb::shared::net::preload_request& request)
	{
		// The read IS the barrier (sect. 4.5, P4): on the writer, in queue order, it sees every unit queued
		// before it - a relog's logout save included - and nothing queued after it.
		const std::uint64_t barrier_serial = ++m_write_serial;
		m_deferred_preloads.insert(request.ticket);
		const auto character_id = static_cast<std::int64_t>(request.character_id);
		const auto account_id = static_cast<std::int64_t>(request.account_id);
		const std::chrono::steady_clock::time_point queued_at = std::chrono::steady_clock::now();
		m_persistence.enqueue(read_job{
			std::string(job_preload),
			[this, link_id, request, barrier_serial, character_id, account_id,
			 queued_at](hb::shared::db::connection& connection) -> persistence_completion
			{
				// R5: the read uses the writer's connection and copied ids; `this` is only copied into the
				// completion, which runs on the tick.
				using milliseconds = std::chrono::duration<double, std::milli>;
				const std::chrono::steady_clock::time_point began = std::chrono::steady_clock::now();
				connection_row_source source(connection);
				stored_character loaded = load_stored_character(source, character_id, account_id);
				loaded.queued_milliseconds = milliseconds(began - queued_at).count();
				loaded.read_milliseconds = milliseconds(std::chrono::steady_clock::now() - began).count();
				return [this, link_id, request, barrier_serial, loaded = std::move(loaded)]() mutable
				{ answer_preload(link_id, request, barrier_serial, std::move(loaded)); };
			}});
	}

	void world_runtime::answer_preload(std::uint64_t link_id, const hb::shared::net::preload_request& request,
	                                   std::uint64_t barrier_serial, stored_character loaded)
	{
		if (m_deferred_preloads.erase(request.ticket) == 0)
		{
			log::info("preload [ticket {}] cancelled while its read was queued - nothing reserved", request.ticket);
			return;
		}
		hb::shared::net::connection* peer = find_peer(link_id);
		if (peer == nullptr)
		{
			log::warning("preload [ticket {}] dropped: its login link closed while the read was queued",
			             request.ticket);
			return;
		}
		hb::shared::net::preload_response response;
		if (written_since(static_cast<std::int64_t>(request.character_id), barrier_serial))
		{
			// It played and left again behind the read, so what was read is already stale.
			log::warning("preload refused for character {}: written again while its read was queued",
			             request.character_id);
			response.ticket = request.ticket;
			response.result = hb::shared::net::preload_result::server_error;
		}
		else
		{
			response = handle_preload(request, monotonic_seconds(), std::move(loaded));
		}
		peer->queue_message(response.serialize());
	}

	void world_runtime::route_preload_cancel(const hb::shared::net::message& received)
	{
		const auto request = hb::shared::net::preload_cancel::deserialize(received);
		if (!request.has_value())
		{
			log::warning("malformed preload_cancel - ignored");
			return;
		}
		m_pending.cancel(request->ticket);
		m_deferred_preloads.erase(request->ticket);
		log::info("preload cancelled [ticket {}]", request->ticket);
	}

	void world_runtime::route_presence_request(peer_session& peer, const hb::shared::net::message& received)
	{
		const auto request = hb::shared::net::character_presence_request::deserialize(received);
		if (!request.has_value())
		{
			// no reply: the login server times out and refuses the delete, which is the safe answer
			log::warning("malformed character_presence_request - ignored");
			return;
		}
		const hb::shared::net::character_presence_response immediate = handle_character_presence(*request);
		if (immediate.presence != hb::shared::net::character_presence::absent)
		{
			peer.conn.queue_message(immediate.serialize()); // a refusal cannot be stale
			return;
		}
		defer_presence(peer.link_id, *request);
	}

	void world_runtime::defer_presence(std::uint64_t link_id,
	                                   const hb::shared::net::character_presence_request& request)
	{
		// "Absent" lets the login server delete, so it is said only once every unit of the character queued before
		// the question has landed (sect. 4.5): a unit landing after the delete would meet the keys.
		const std::uint64_t barrier_serial = ++m_write_serial;
		m_persistence.enqueue(read_job{
			std::string(job_presence_barrier),
			[this, link_id, request, barrier_serial](hb::shared::db::connection&) -> persistence_completion
			{
				// `this` is only copied into the completion, which runs on the tick (R5).
				return [this, link_id, request, barrier_serial] { answer_presence(link_id, request, barrier_serial); };
			}});
	}

	void world_runtime::answer_presence(std::uint64_t link_id,
	                                    const hb::shared::net::character_presence_request& request,
	                                    std::uint64_t barrier_serial)
	{
		const auto character_id = static_cast<std::int64_t>(request.character_id);
		hb::shared::net::character_presence_response response;
		response.query_id = request.query_id;
		response.presence = settled_presence(find_session_by_character(character_id) != nullptr,
		                                     m_pending.has_character(character_id),
		                                     written_since(character_id, barrier_serial));
		if (response.presence == hb::shared::net::character_presence::absent)
		{
			m_character_last_write.erase(character_id); // settled: nothing of it is in flight
		}
		log::info("presence: character {} (account {}) is {} after its barrier [query {}]", request.character_id,
		          request.account_id,
		          response.presence == hb::shared::net::character_presence::absent ? "absent" : "back in play",
		          request.query_id);
		hb::shared::net::connection* peer = find_peer(link_id);
		if (peer == nullptr)
		{
			return; // the login server's own timeout refuses the delete
		}
		peer->queue_message(response.serialize());
	}

	hb::shared::net::character_presence world_runtime::settled_presence(bool entered_session,
	                                                                    bool pending_reservation,
	                                                                    bool written_after_barrier)
	{
		// Written behind the barrier means it came back and left again: its latest rows may be in flight.
		if (written_after_barrier)
		{
			return hb::shared::net::character_presence::in_world;
		}
		return presence_verdict(entered_session, pending_reservation);
	}

	bool world_runtime::written_since(std::int64_t character_id, std::uint64_t barrier_serial) const
	{
		const auto found = m_character_last_write.find(character_id);
		return found != m_character_last_write.end() && found->second > barrier_serial;
	}

	hb::shared::net::connection* world_runtime::find_peer(std::uint64_t link_id)
	{
		for (peer_session& peer : m_peers)
		{
			if (peer.link_id == link_id && peer.verified)
			{
				return &peer.conn;
			}
		}
		return nullptr;
	}

	hb::shared::net::character_presence world_runtime::presence_verdict(bool entered_session, bool pending_reservation)
	{
		using hb::shared::net::character_presence;
		if (entered_session)
		{
			return character_presence::in_world;
		}
		return pending_reservation ? character_presence::entering : character_presence::absent;
	}

	hb::shared::net::character_presence_response world_runtime::handle_character_presence(
		const hb::shared::net::character_presence_request& request) const
	{
		const auto character_id = static_cast<std::int64_t>(request.character_id);
		hb::shared::net::character_presence_response response;
		response.query_id = request.query_id;
		response.presence = presence_verdict(find_session_by_character(character_id) != nullptr,
		                                     m_pending.has_character(character_id));
		log::info("presence: character {} (account {}) is {} [query {}]", request.character_id, request.account_id,
		          response.presence == hb::shared::net::character_presence::in_world   ? "in the world"
		          : response.presence == hb::shared::net::character_presence::entering ? "entering (reserved)"
		                                                                                : "absent",
		          request.query_id);
		return response;
	}

	void world_runtime::service_peers(double now)
	{
		std::vector<hb::shared::net::message> received;
		for (auto peer = m_peers.begin(); peer != m_peers.end();)
		{
			received.clear();
			const bool alive = peer->conn.pump_receive(received);
			// Messages after a refusal in the same pump are never dispatched.
			bool refused = false;
			for (const auto& incoming : received)
			{
				if (peer->verified)
				{
					dispatch_peer(*peer, incoming);
				}
				else if (!verify_peer(*peer, incoming))
				{
					refused = true;
					break;
				}
			}
			if (!peer->verified && !refused && now - peer->accepted_at_seconds > peer_hello_deadline_seconds)
			{
				log::warning("login link closed: no interserver_hello within {:.0f}s of connecting",
				             peer_hello_deadline_seconds);
				refused = true;
			}
			// flushed BEFORE a refused link closes, so the refusal and the world's hash reach the login server
			if (!alive || !peer->conn.flush() || refused)
			{
				peer->conn.close();
				peer = m_peers.erase(peer);
				log::info("login link disconnected ({} active)", m_peers.size());
				continue;
			}
			++peer;
		}
	}
} // namespace hb::server
