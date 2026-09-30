#include "shared/net/connection.h"

#include "shared/util/log.h"
#include "shared/util/units.h"

#include <array>
#include <cstring>

namespace hb::shared::net
{
	namespace
	{

		constexpr std::size_t receive_chunk_size = 4096;

	} // namespace

	connection::connection(tcp_socket socket)
		: m_socket(std::move(socket))
	{
	}

	void connection::queue_message(const message& outgoing)
	{
		if (outgoing.payload.size() > max_payload_size)
		{
			log::error("dropping outbound message: payload {} exceeds cap {}", outgoing.payload.size(),
			           max_payload_size);
			return;
		}

		const auto payload_size = static_cast<std::uint16_t>(outgoing.payload.size());
		m_outbound.push_back(static_cast<std::uint8_t>(payload_size & 0xff));
		m_outbound.push_back(static_cast<std::uint8_t>(payload_size >> units::bits_per_byte));
		m_outbound.push_back(protocol_version);
		m_outbound.push_back(frame_flags_none);
		m_outbound.insert(m_outbound.end(), outgoing.payload.begin(), outgoing.payload.end());
	}

	bool connection::flush()
	{
		if (!m_socket.is_open())
		{
			return false;
		}
		if (m_socket.is_connecting())
		{
			// the handshake is still settling; buffered messages go out right after
			return true;
		}
		if (m_outbound.empty())
		{
			return true;
		}

		const io_result sent = m_socket.send_bytes(m_outbound);
		switch (sent.result)
		{
		case socket_result::ok:
			m_outbound.erase(m_outbound.begin(),
			                 m_outbound.begin() + static_cast<std::ptrdiff_t>(sent.bytes));
			return true;
		case socket_result::would_block:
			// Kernel buffer full - the remainder goes out next tick.
			return true;
		case socket_result::closed:
		case socket_result::error:
		default:
			close();
			return false;
		}
	}

	bool connection::pump_receive(std::vector<message>& out_messages)
	{
		if (!m_socket.is_open())
		{
			return false;
		}
		if (m_socket.is_connecting())
		{
			// settle the background handshake first: alive while pending, dead on
			// failure; on success this same call falls through to normal receiving
			switch (m_socket.connect_poll())
			{
			case connect_status::pending:
				return true;
			case connect_status::failed:
				return false;
			case connect_status::connected:
			default:
				break;
			}
		}

		bool stream_alive = true;
		std::array<std::uint8_t, receive_chunk_size> chunk{};
		while (true)
		{
			const io_result received = m_socket.receive_bytes(chunk);
			if (received.result == socket_result::ok)
			{
				m_inbound.insert(m_inbound.end(), chunk.begin(),
				                 chunk.begin() + static_cast<std::ptrdiff_t>(received.bytes));
				continue;
			}
			if (received.result == socket_result::would_block)
			{
				break;
			}
			stream_alive = false;
			break;
		}

		// Reassemble completed frames.
		std::size_t consumed = 0;
		while (m_inbound.size() - consumed >= frame_header_size)
		{
			const std::uint8_t* header = m_inbound.data() + consumed;
			const std::uint16_t payload_size =
				static_cast<std::uint16_t>(header[0] | (header[1] << units::bits_per_byte));
			const std::uint8_t version = header[2];

			if (version != protocol_version)
			{
				log::error("protocol version mismatch (got {}, expected {}) - dropping connection",
				           version, protocol_version);
				close();
				return false;
			}
			if (payload_size > max_payload_size)
			{
				log::error("frame announces {} bytes (cap {}) - corrupt stream, dropping connection",
				           payload_size, max_payload_size);
				close();
				return false;
			}
			if (m_inbound.size() - consumed < frame_header_size + payload_size)
			{
				break;
			}

			message incoming;
			incoming.payload.assign(header + frame_header_size, header + frame_header_size + payload_size);
			out_messages.push_back(std::move(incoming));
			consumed += frame_header_size + payload_size;
		}
		if (consumed > 0)
		{
			m_inbound.erase(m_inbound.begin(), m_inbound.begin() + static_cast<std::ptrdiff_t>(consumed));
		}

		if (!stream_alive)
		{
			close();
		}
		return stream_alive;
	}

	void connection::close()
	{
		m_socket.close();
		m_outbound.clear();
		m_inbound.clear();
	}

} // namespace hb::shared::net
