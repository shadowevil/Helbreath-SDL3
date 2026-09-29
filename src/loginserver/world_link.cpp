#include "world_link.h"

#include "schema_identity.h"

#include "shared/net/tcp_socket.h"
#include "shared/net/timing.h"
#include "shared/util/log.h"

#include <chrono>
#include <utility>
#include <vector>

namespace hb::server::login
{

	namespace unix_time = hb::shared::util;

	std::chrono::milliseconds world_link::to_milliseconds(double seconds)
	{
		constexpr double milliseconds_per_second = 1000.0;
		return std::chrono::milliseconds(static_cast<std::int64_t>(seconds * milliseconds_per_second));
	}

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
		// Non-blocking from the first byte (the blocking connect this replaces cost ~2s/request, dev-changelog.md).
		// Name resolution inside connect_begin is still synchronous, hence the numeric world_address default.
		if (!socket.connect_begin(m_host, m_port))
		{
			m_retry_at = unix_time::deadline_after(now, to_milliseconds(reconnect_interval_seconds));
			log::warning("world link: could not start a connect to {}:{}", m_host, m_port);
			return false;
		}
		m_connection.emplace(std::move(socket));
		m_settled = false;
		m_verified = false;
		// FIRST on every link: connection::queue_message buffers until the connect settles, and any request queued
		// behind it is handled by the world only after the hello agreed.
		m_connection->queue_message(hb::shared::net::interserver_hello{.schema_hash = std::string(schema_library_hash())}
		                                .serialize());
		// The same ceiling a reply gets: a handshake that has not completed within the window a whole
		// request is allowed is not one the request can wait for.
		constexpr double connect_settle_timeout_seconds = hb::shared::net::interserver_request_timeout_seconds;
		m_connect_deadline = unix_time::deadline_after(now, to_milliseconds(connect_settle_timeout_seconds));
		return true;
	}

	void world_link::drop_link(unix_time::unix_millis now, std::string_view why)
	{
		m_connection.reset();
		m_settled = false;
		m_verified = false;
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
		if (m_verdict_seen || !m_boot_dial_logged)
		{
			log::warning("world link: {} ({}:{})", why, m_host, m_port);
		}
		m_boot_dial_logged = !m_verdict_seen;
	}

	void world_link::poll(unix_time::unix_millis now)
	{
		if (!m_connection.has_value() && !m_verdict_seen)
		{
			// the boot dial: retried on the backoff until the world has answered one hello, whatever it said
			static_cast<void>(ensure_link(now));
		}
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
			if (!route(incoming))
			{
				drop_link(now, "dropped - the hb_schema check failed");
				return;
			}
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
				// the hello's answer gets the same window the connect had
				m_connect_deadline = unix_time::deadline_after(now, to_milliseconds(hello_answer_timeout_seconds));
				log::info("world link: connected to {}:{}, checking hb_schema", m_host, m_port);
			}
			else if (now >= m_connect_deadline)
			{
				drop_link(now, "the connect did not settle in time - the world server is not reachable");
			}
		}
		else if (!m_verified && now >= m_connect_deadline)
		{
			drop_link(now, "the world server did not answer the hb_schema hello in time (an older build?)");
		}
	}

	bool world_link::route(const hb::shared::net::message& incoming)
	{
		using namespace hb::shared::net;

		const auto id = peek_message_id(incoming);
		if (!id.has_value())
		{
			log::warning("world link: unreadable message on the inter-server link - ignored");
			return true;
		}
		if (*id == message_id::interserver_hello_response)
		{
			return route_hello_response(incoming);
		}
		if (!m_verified)
		{
			log::warning("world link: message id 0x{:04x} arrived before the hb_schema verdict",
			             static_cast<std::uint16_t>(*id));
			return false;
		}
		switch (*id)
		{
		case message_id::preload_response:
			route_preload_response(incoming);
			break;
		case message_id::character_presence_response:
			route_presence_response(incoming);
			break;
		default:
			log::warning("world link: unexpected message id 0x{:04x} on the inter-server link",
			             static_cast<std::uint16_t>(*id));
			break;
		}
		return true;
	}

	bool world_link::route_hello_response(const hb::shared::net::message& incoming)
	{
		using namespace hb::shared::net;

		const auto response = interserver_hello_response::deserialize(incoming);
		if (!response.has_value())
		{
			log::warning("world link: malformed interserver_hello_response");
			return false;
		}
		m_verdict_seen = true;
		if (!interserver_hello_accepted(*response, schema_library_hash()))
		{
			log::error("world link refused: hb_schema mismatch - login {}, world {}; rebuild both servers from one "
			           "source state",
			           schema_library_hash(), printable_schema_hash(response->schema_hash));
			return false;
		}
		m_verified = true;
		log::info("world link: hb_schema {} agreed with the world server", schema_library_hash());
		return true;
	}

	void world_link::route_preload_response(const hb::shared::net::message& incoming)
	{
		const auto response = hb::shared::net::preload_response::deserialize(incoming);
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
	}

	void world_link::route_presence_response(const hb::shared::net::message& incoming)
	{
		const auto response = hb::shared::net::character_presence_response::deserialize(incoming);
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
