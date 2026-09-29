#include "world_connection.h"

#include "shared/net/protocol.h"
#include "shared/net/tcp_socket.h"
#include "shared/util/log.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING

#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>

namespace hb::client
{
#ifdef DEF_CLAUDE_TESTING
	std::string world_connection::message_type_name(const hb::shared::net::message& carried)
	{
		const auto id = hb::shared::net::peek_message_id(carried);
		if (!id.has_value())
		{
			return std::string(unnamed_message_type);
		}
		for (const auto& [known, name] : message_type_names)
		{
			if (known == *id)
			{
				return std::string(name);
			}
		}
		return std::format("0x{:04x}", static_cast<std::uint16_t>(*id));
	}

	void world_connection::record_packet(std::string_view journal_type, const hb::shared::net::message& carried)
	{
		journal_record(journal_channel::net_packet, journal_type, [&](journal_fields& fields)
		{
			fields.add("message", message_type_name(carried)).add("bytes", carried.payload.size());
		});
	}
#endif // DEF_CLAUDE_TESTING

	bool world_connection::begin(const std::string& host, std::uint16_t port)
	{
		hb::shared::net::tcp_socket socket;
		if (!socket.connect_begin(host, port))
		{
			hb::log::warning("world connection: connect to {}:{} could not start", host, port);
#ifdef DEF_CLAUDE_TESTING
			journal_record(journal_channel::net_errors, "connect_failed", [&](journal_fields& fields)
			{
				fields.add("host", host).add("port", port);
			});
#endif
			return false;
		}
		m_connection.emplace(std::move(socket));
#ifdef DEF_CLAUDE_TESTING
		m_drop_recorded = false;  // a fresh connection may report its own drop
#endif
		return true;
	}

	void world_connection::queue(const hb::shared::net::message& outgoing)
	{
		if (m_connection.has_value())
		{
			m_connection->queue_message(outgoing);
#ifdef DEF_CLAUDE_TESTING
			record_packet("packet_out", outgoing);
#endif
		}
	}

	bool world_connection::pump(std::vector<hb::shared::net::message>& out)
	{
		if (!m_connection.has_value())
		{
			return false;
		}
#ifdef DEF_CLAUDE_TESTING
		// `out` may already hold messages (a warp replay prepends buffered AOI); record only this pump's
		const std::size_t already_held = out.size();
		const bool was_established = m_connection->is_established();
#endif
		// pump_receive drives the background connect; flush no-ops until established, then sends the buffer.
		const bool alive = m_connection->pump_receive(out) && m_connection->flush();
#ifdef DEF_CLAUDE_TESTING
		for (std::size_t i = already_held; i < out.size(); ++i)
		{
			record_packet("packet_in", out[i]);
		}
		if (!alive && !m_drop_recorded)
		{
			// once per connection; `established` separates a handshake that never completed from a cut session
			m_drop_recorded = true;
			journal_record(journal_channel::net_errors, "connection_lost", [&](journal_fields& fields)
			{
				fields.add("established", was_established);
			});
		}
#endif
		return alive;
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
