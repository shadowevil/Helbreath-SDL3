#include "server_request.h"

#include "agent_journal.h"  // gated internally by DEF_CLAUDE_TESTING
#include "packet_journal.h" // gated internally by DEF_CLAUDE_TESTING

#include "shared/net/ports.h"
#include "shared/net/timing.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace hb::client
{
	bool server_request::begin(const hb::shared::net::message& request)
	{
		if (m_connection.has_value())
		{
			return false; // one request at a time; callers guard with active()
		}

		hb::shared::net::tcp_socket socket;
		if (!socket.connect_begin(std::string(login_server_host), hb::shared::net::login_server_port))
		{
#ifdef DEF_CLAUDE_TESTING
			journal_record(journal_channel::net_errors, "connect_failed", [&](journal_fields& fields)
			{
				fields.add("host", login_server_host)
					.add("port", hb::shared::net::login_server_port)
					.add("socket", packet_journal::login_socket);
			});
#endif
			return false;
		}
		m_connection.emplace(std::move(socket));
		m_connection->queue_message(request);
#ifdef DEF_CLAUDE_TESTING
		packet_journal::record(packet_journal::packet_out, request, packet_journal::login_socket);
#endif
		m_elapsed = 0.0;
		return true;
	}

	server_request::status server_request::update(double step_seconds,
	                                              std::vector<hb::shared::net::message>& out_messages)
	{
		if (!m_connection.has_value())
		{
			return status::idle;
		}
		m_elapsed += step_seconds;

#ifdef DEF_CLAUDE_TESTING
		const std::size_t already_held = out_messages.size(); // the caller's vector may hold earlier messages
#endif
		const bool alive = m_connection->pump_receive(out_messages) && m_connection->flush();
#ifdef DEF_CLAUDE_TESTING
		for (std::size_t i = already_held; i < out_messages.size(); ++i)
		{
			packet_journal::record(packet_journal::packet_in, out_messages[i], packet_journal::login_socket);
		}
#endif
		if (!out_messages.empty())
		{
			// deliver first; if the caller leaves the response unhandled, the dead
			// connection or the timeout surfaces on the next step
			return m_connection->is_established() ? status::awaiting : status::connecting;
		}
		if (!alive || m_elapsed >= hb::shared::net::request_timeout_seconds)
		{
#ifdef DEF_CLAUDE_TESTING
			journal_record(journal_channel::net_errors, "request_failed", [&](journal_fields& fields)
			{
				fields.add("reason", alive ? "timeout" : "dropped")
					.add("elapsed_ms", static_cast<std::int64_t>(m_elapsed * milliseconds_per_second))
					.add("socket", packet_journal::login_socket);
			});
#endif
			finish();
			return status::failed;
		}
		return m_connection->is_established() ? status::awaiting : status::connecting;
	}

	void server_request::finish()
	{
		if (m_connection.has_value())
		{
			m_connection->close();
			m_connection.reset();
		}
	}

} // namespace hb::client
