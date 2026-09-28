#include "world_link.h"

#include "shared/net/tcp_socket.h"
#include "shared/net/timing.h"
#include "shared/util/log.h"

#include <chrono>
#include <utility>
#include <vector>

namespace hb::server::login
{

	namespace unix_time = hb::shared::util;

	namespace
	{
		constexpr double milliseconds_per_second = 1000.0;

		constexpr std::chrono::milliseconds to_milliseconds(double seconds)
		{
			return std::chrono::milliseconds(static_cast<std::int64_t>(seconds * milliseconds_per_second));
		}

		// How long a background connect is given to settle before it is abandoned and the world counted
		// unreachable. The same ceiling a reply gets, deliberately: a world server whose TCP handshake has not
		// completed within the window a whole request is allowed is not one the request can wait for.
		constexpr double connect_settle_timeout_seconds = hb::shared::net::interserver_request_timeout_seconds;

		// The earliest a failed connect is retried. Deliberately coarse. The link is only ever dialled because a
		// client request needs it, so one request's window buys two or three attempts rather than one per 50 ms
		// tick - which against a refused port would print a winsock error line twenty times a second for as long
		// as the request waited.
		constexpr double reconnect_interval_seconds = 2.0;
	} // namespace

	world_link::world_link(std::string host, std::uint16_t port)
		: m_host(std::move(host)), m_port(port)
	{
	}

	bool world_link::ensure_link(unix_time::unix_millis now)
	{
		if (m_connection.has_value())
		{
			return true;
		}
		if (now < m_retry_at)
		{
			return false; // still inside the backoff window; the caller's own deadline decides when to give up
		}

		hb::shared::net::tcp_socket socket;
		// NON-BLOCKING FROM THE FIRST BYTE. The blocking connect this replaces cost the login loop ~2 s per
		// request against a world server that was not running (tester, 2026-09-17). Name resolution inside
		// connect_begin is still synchronous, which is why world_address defaults to a numeric address.
		if (!socket.connect_begin(m_host, m_port))
		{
			m_retry_at = unix_time::deadline_after(now, to_milliseconds(reconnect_interval_seconds));
			log::warning("world link: could not start a connect to {}:{}", m_host, m_port);
			return false;
		}
		m_connection.emplace(std::move(socket));
		m_settled = false;
		m_connect_deadline = unix_time::deadline_after(now, to_milliseconds(connect_settle_timeout_seconds));
		return true;
	}

	void world_link::drop_link(unix_time::unix_millis now, std::string_view why)
	{
		m_connection.reset();
		m_settled = false;
		m_retry_at = unix_time::deadline_after(now, to_milliseconds(reconnect_interval_seconds));
		// Nothing outstanding can be answered on a connection that no longer exists, and a reply still sitting
		// in a store came from one. The generation bump is what lets a waiting request notice.
		m_presence.clear();
		m_preloads.clear();
		++m_generation;
		if (m_generation == 0)
		{
			m_generation = 1; // wrapped: 0 stays reserved as "never sent on any link"
		}
		log::warning("world link: {} ({}:{})", why, m_host, m_port);
	}

	void world_link::poll(unix_time::unix_millis now)
	{
		if (!m_connection.has_value())
		{
			return;
		}

		std::vector<hb::shared::net::message> received;
		const bool alive = m_connection->pump_receive(received);
		// ROUTED BEFORE THE DROP IS ACTED ON: a world server that answers and then closes delivers both in one
		// pump, and the answer it did send is still the answer to a waiting request.
		for (const hb::shared::net::message& incoming : received)
		{
			route(incoming);
		}
		if (!alive)
		{
			// a link that never settled did not drop, it was refused - and against a world server that is not
			// running that is the ONLY thing this ever reports, so the two must not read the same
			drop_link(now, m_settled ? "link lost" : "the connect was refused - the world server is not reachable");
			return;
		}

		if (!m_settled)
		{
			if (m_connection->is_established())
			{
				m_settled = true;
				log::info("world link: connected to {}:{}", m_host, m_port);
			}
			else if (now >= m_connect_deadline)
			{
				drop_link(now, "the connect did not settle in time - the world server is not reachable");
			}
		}
	}

	void world_link::route(const hb::shared::net::message& incoming)
	{
		using namespace hb::shared::net;

		const auto id = peek_message_id(incoming);
		if (!id.has_value())
		{
			log::warning("world link: unreadable message on the inter-server link - ignored");
			return;
		}
		switch (*id)
		{
		case message_id::preload_response:
		{
			const auto response = preload_response::deserialize(incoming);
			if (!response.has_value())
			{
				log::warning("world link: malformed preload_response - ignored");
				return;
			}
			if (!m_preloads.accept_reply(response->ticket, *response))
			{
				// the enter-game it belongs to was already answered, abandoned at its deadline, or never made
				log::warning("world link: dropped a preload_response for an unknown or expired ticket {}",
				             response->ticket);
			}
			break;
		}
		case message_id::character_presence_response:
		{
			const auto response = character_presence_response::deserialize(incoming);
			if (!response.has_value())
			{
				log::warning("world link: malformed character_presence_response - ignored");
				return;
			}
			if (!m_presence.accept_reply(response->query_id, response->presence))
			{
				// NEVER APPLIED TO ANOTHER DELETE. A stale or unknown query id is dropped here and said so;
				// the delete that owns the id is the only thing that can ever read this reply.
				log::warning("world link: dropped a character_presence_response for an unknown or expired query {}",
				             response->query_id);
			}
			break;
		}
		default:
			log::warning("world link: unexpected message id 0x{:04x} on the inter-server link",
			             static_cast<std::uint16_t>(*id));
			break;
		}
	}

	void world_link::flush(unix_time::unix_millis now)
	{
		if (!m_connection.has_value())
		{
			return;
		}
		if (!m_connection->flush())
		{
			drop_link(now, "send failed");
		}
	}

	bool world_link::send_preload(unix_time::unix_millis now, const hb::shared::net::preload_request& request)
	{
		if (!ensure_link(now))
		{
			return false;
		}
		if (!m_preloads.register_request(request.ticket))
		{
			// a ticket is a fresh random string per enter-game, so this is a defect rather than a race
			log::error("world link: preload ticket {} is already outstanding - request not sent", request.ticket);
			return false;
		}
		m_connection->queue_message(request.serialize());
		return true;
	}

	std::optional<hb::shared::net::preload_response> world_link::take_preload_reply(const std::string& ticket)
	{
		return m_preloads.take(ticket);
	}

	void world_link::abandon_preload(const std::string& ticket)
	{
		m_preloads.abandon(ticket);
	}

	std::optional<std::uint32_t> world_link::send_presence_query(unix_time::unix_millis now,
	                                                             std::int64_t account_id,
	                                                             std::int64_t character_id)
	{
		if (!ensure_link(now))
		{
			return std::nullopt;
		}

		hb::shared::net::character_presence_request request;
		request.query_id = m_next_presence_query++;
		if (m_next_presence_query == 0)
		{
			m_next_presence_query = 1; // wrapped: 0 stays reserved as "never a query"
		}
		request.account_id = static_cast<std::uint64_t>(account_id);
		request.character_id = static_cast<std::uint64_t>(character_id);

		if (!m_presence.register_request(request.query_id))
		{
			// only reachable if the counter wrapped all the way round onto a query that is still waiting
			log::error("world link: presence query id {} is already outstanding - query not sent", request.query_id);
			return std::nullopt;
		}
		m_connection->queue_message(request.serialize());
		return request.query_id;
	}

	std::optional<hb::shared::net::character_presence> world_link::take_presence_reply(std::uint32_t query_id)
	{
		return m_presence.take(query_id);
	}

	void world_link::abandon_presence_query(std::uint32_t query_id)
	{
		m_presence.abandon(query_id);
	}

	void world_link::cancel(unix_time::unix_millis now, const std::string& ticket)
	{
		if (!ensure_link(now))
		{
			return;
		}
		hb::shared::net::preload_cancel message;
		message.ticket = ticket;
		m_connection->queue_message(message.serialize());
	}

} // namespace hb::server::login
