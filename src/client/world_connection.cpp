#include "world_connection.h"

#include "shared/net/tcp_socket.h"
#include "shared/util/log.h"

#include <utility>

namespace hb::client
{

bool world_connection::begin(const std::string& host, std::uint16_t port)
{
	hb::shared::net::tcp_socket socket;
	if (!socket.connect_begin(host, port))
	{
		hb::log::warning("world connection: connect to {}:{} could not start", host, port);
		return false;
	}
	m_connection.emplace(std::move(socket));
	return true;
}

void world_connection::queue(const hb::shared::net::message& outgoing)
{
	if (m_connection.has_value())
	{
		m_connection->queue_message(outgoing);
	}
}

bool world_connection::pump(std::vector<hb::shared::net::message>& out)
{
	if (!m_connection.has_value())
	{
		return false;
	}
	// pump_receive drives the background connect while connecting and returns true; flush is
	// a no-op until the socket is established, so buffered messages send once it settles.
	return m_connection->pump_receive(out) && m_connection->flush();
}

bool world_connection::is_open() const
{
	return m_connection.has_value() && m_connection->is_open();
}

bool world_connection::is_established() const
{
	return m_connection.has_value() && m_connection->is_established();
}

void world_connection::close()
{
	if (m_connection.has_value())
	{
		m_connection->close();
		m_connection.reset();
	}
}

} // namespace hb::client
