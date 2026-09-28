#include "server_request.h"

#include "shared/net/ports.h"
#include "shared/net/timing.h"

namespace hb::client
{
	namespace
	{

		// the login server lives on loopback during development; the client config file
		// arrives with the cache/login slice
		constexpr const char* login_server_host = "127.0.0.1";

	} // namespace

	bool server_request::begin(const hb::shared::net::message& request)
	{
		if (m_connection.has_value())
		{
			return false; // one request at a time; callers guard with active()
		}

		hb::shared::net::tcp_socket socket;
		if (!socket.connect_begin(login_server_host, hb::shared::net::login_server_port))
		{
			return false;
		}
		m_connection.emplace(std::move(socket));
		m_connection->queue_message(request);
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

		const bool alive = m_connection->pump_receive(out_messages) && m_connection->flush();
		if (!out_messages.empty())
		{
			// deliver first; if the caller leaves the response unhandled, the dead
			// connection or the timeout surfaces on the next step
			return m_connection->is_established() ? status::awaiting : status::connecting;
		}
		if (!alive || m_elapsed >= hb::shared::net::request_timeout_seconds)
		{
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
