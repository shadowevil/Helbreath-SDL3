#pragma once

#include "shared/net/message.h"
#include "shared/net/tcp_socket.h"

#include <chrono>
#include <vector>

namespace hb::shared::net
{

	// Wire frame (.claude/design/decisions.md: framing + version on top of the 1999 payloads):
	//   u16 payload_size (little-endian)
	//   u8  protocol_version
	//   u8  flags (reserved, zero)
	//   payload_size bytes of payload
	inline constexpr std::size_t frame_header_size = 4;
	inline constexpr std::uint8_t protocol_version = 1;
	inline constexpr std::uint8_t frame_flags_none = 0;

	// Generous cap pending the protocol once-over (original packets are far smaller). A frame announcing more
	// than this marks the stream corrupt and the connection is dropped. Raised to give the bundled cache
	// handshake (all requested resources in one cache_sync_response - .claude/design/plans/partial/cache-system.md) ample headroom
	// as content grows to hundreds of items/creatures; still far under the u16 frame-length ceiling (65535). If
	// the bundle ever approaches this, per-resource delivery (one message per resource) is the documented fix.
	inline constexpr std::size_t max_payload_size = 48 * 1024;

	// One framed, buffered TCP connection. Outbound messages coalesce into a single send per
	// flush() call - the application/server tick calls flush() exactly once per tick
	// (.claude/design/decisions.md: one coalesced send per tick).
	class connection
	{
	public:
		explicit connection(tcp_socket socket);

		// Frames and buffers the message; nothing touches the wire until flush().
		void queue_message(const message& outgoing);

		// Sends the outbound buffer in one shot. Partial sends carry the remainder to the
		// next tick. Returns false once the connection is dead.
		bool flush();

		// Drains the socket and appends every completed frame to out_messages.
		// Returns false when the connection closed or the stream was invalid.
		bool pump_receive(std::vector<message>& out_messages);

		[[nodiscard]] bool is_open() const
		{
			return m_socket.is_open();
		}

		// true once the background handshake settled and the socket is live
		[[nodiscard]] bool is_established() const
		{
			return m_socket.is_open() && !m_socket.is_connecting();
		}

		// true while flushed bytes are still waiting for the kernel to take them
		[[nodiscard]] bool has_pending_outbound() const
		{
			return !m_outbound.empty();
		}

		// Blocks until there is something to receive, room for pending output, a settled handshake, a
		// wake, or the timeout - for a caller that owns this connection on its own thread.
		[[nodiscard]] io_readiness wait_ready(const wake_signal* wake, std::chrono::milliseconds timeout) const
		{
			return m_socket.wait_ready(has_pending_outbound(), wake, timeout);
		}

		// Adds this connection to a wait: readable data, or send space while flushed bytes are still queued.
		void watch(socket_wait_set& waiting) const
		{
			waiting.add(m_socket, has_pending_outbound());
		}

		void close();

	private:
		tcp_socket m_socket;
		std::vector<std::uint8_t> m_outbound;
		std::vector<std::uint8_t> m_inbound;
	};

} // namespace hb::shared::net
