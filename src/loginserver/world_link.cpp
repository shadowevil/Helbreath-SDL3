#include "world_link.h"

#include "shared/net/tcp_socket.h"
#include "shared/net/timing.h"
#include "shared/util/log.h"
#include "shared/util/precise_sleep.h"

#include <chrono>
#include <utility>
#include <vector>

namespace hb::server::login
{

namespace
{
constexpr auto poll_interval = std::chrono::milliseconds(2);

std::chrono::steady_clock::duration seconds_to_duration(double seconds)
{
	return std::chrono::duration_cast<std::chrono::steady_clock::duration>(
		std::chrono::duration<double>(seconds));
}
} // namespace

world_link::world_link(std::string host, std::uint16_t port)
	: m_host(std::move(host)), m_port(port)
{
}

bool world_link::ensure_connected()
{
	if (m_connection.has_value() && m_connection->is_established())
	{
		return true;
	}
	m_connection.reset();

	hb::shared::net::tcp_socket socket;
	if (!socket.connect(m_host, m_port))
	{
		log::warning("world link: connect to {}:{} failed", m_host, m_port);
		return false;
	}
	m_connection.emplace(std::move(socket));
	log::info("world link: connected to {}:{}", m_host, m_port);
	return true;
}

std::optional<hb::shared::net::preload_response>
world_link::request_preload(const hb::shared::net::preload_request& request)
{
	if (!ensure_connected())
	{
		return std::nullopt;
	}

	m_connection->queue_message(request.serialize());
	if (!m_connection->flush())
	{
		log::warning("world link: send failed");
		m_connection.reset();
		return std::nullopt;
	}

	const auto deadline = std::chrono::steady_clock::now() +
	                      seconds_to_duration(hb::shared::net::interserver_request_timeout_seconds);
	std::vector<hb::shared::net::message> received;
	while (std::chrono::steady_clock::now() < deadline)
	{
		received.clear();
		if (!m_connection->pump_receive(received))
		{
			log::warning("world link: dropped while awaiting preload reply");
			m_connection.reset();
			return std::nullopt;
		}
		for (const auto& incoming : received)
		{
			const auto response = hb::shared::net::preload_response::deserialize(incoming);
			if (response.has_value() && response->ticket == request.ticket)
			{
				return response;
			}
		}
		if (!m_connection->flush())
		{
			m_connection.reset();
			return std::nullopt;
		}
		hb::shared::util::precise_sleep_until(std::chrono::steady_clock::now() + poll_interval);
	}

	log::warning("world link: preload timed out [ticket {}]", request.ticket);
	return std::nullopt;
}

void world_link::cancel(const std::string& ticket)
{
	if (!ensure_connected())
	{
		return;
	}
	hb::shared::net::preload_cancel message;
	message.ticket = ticket;
	m_connection->queue_message(message.serialize());
	static_cast<void>(m_connection->flush());
}

} // namespace hb::server::login
