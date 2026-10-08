#pragma once

#include "shared/net/message.h"
#include "shared/net/tcp_socket.h"
#include "shared/util/claude_testing.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace hb::shared::net
{

	// Wire frame (.claude/design/decisions.md): u16 payload_size (little-endian), u8 protocol_version, u8 flags
	// (reserved, zero), then payload_size bytes of payload.
	inline constexpr std::size_t frame_header_size = 4;
	inline constexpr std::uint8_t protocol_version = 1;
	inline constexpr std::uint8_t frame_flags_none = 0;

	// A frame announcing more than this marks the stream corrupt and drops the connection; sized for the bundled
	// cache handshake, well under the u16 frame-length ceiling.
	inline constexpr std::size_t max_payload_size = 48 * 1024;

#ifdef DEF_CLAUDE_TESTING
	// HB-0399 measurement: a connection's outbound traffic by key. The key is the message id; an entity message's
	// key also carries traffic_key_non_player_bit when its leading object id is not a player's.
	inline constexpr std::size_t traffic_key_count = 0x800;
	inline constexpr std::uint16_t traffic_key_non_player_bit = 0x400;
	// every id at or past the split bit tallies here, so the split never mislabels a future id
	inline constexpr std::uint16_t traffic_key_overflow = traffic_key_non_player_bit - 1;
	// Players count up from 1 and stay far below this; the world's other id ranges (creatures, ground items,
	// fields) all start at or above it.
	inline constexpr std::uint32_t player_object_id_ceiling = 0x10000000;

	struct traffic_line
	{
		std::uint64_t messages = 0;
		std::uint64_t bytes = 0; // framed: the payload plus frame_header_size
	};

	struct traffic_tally
	{
		std::array<traffic_line, traffic_key_count> by_key{};
		std::uint64_t sends = 0;      // flushes that handed bytes to the kernel (TCP_NODELAY: one segment or more each)
		std::uint64_t sent_bytes = 0;
		// Motion messages (moved / stopped / facing) queued right after a message that is not one: the bundles an
		// "any ordered message seals the bundle" rule would make. The player's own move answers and clock replies
		// neither start nor break a run, since they would overtake a bundle.
		std::uint64_t motion_runs = 0;
		bool last_was_motion = false;
		std::uint64_t batch_entries = 0; // entries appended to batches (HB-0399: motion bundle entries)
	};
#endif

	// One framed, buffered TCP connection: outbound messages coalesce into one send per flush(), called once per
	// tick (.claude/design/decisions.md).
	class connection
	{
	public:
		explicit connection(tcp_socket socket);

		// Frames and buffers the message; nothing touches the wire until flush(). An open batch is closed into the
		// stream FIRST, so the stream keeps the order things were queued in.
		void queue_message(const message& outgoing);

		// Frames and buffers the message AHEAD of an open batch, which stays open. Only for a message that names no
		// entity a batch entry could name (the player's own move answer, a clock reply), so nothing reorders.
		void queue_overtaking(const message& outgoing);

		// Appends one entry to the open batch: a message of u16 batch_id, u8 count, then the entries (HB-0399's
		// entity_motion_bundle). A batch of another id is closed first; a batch holding max_entries (at most
		// max_batch_entries) is closed and a new one opened, into the same stream.
		void append_batch_entry(std::uint16_t batch_id, std::span<const std::uint8_t> entry, std::size_t max_entries);

		// Writes the open batch into the stream as one message; nothing when none is open.
		void close_batch();

		// Closes any open batch, then sends the outbound buffer in one shot. Partial sends carry the remainder to
		// the next tick. Returns false once the connection is dead.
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

		// Why the background connect failed (tcp_socket::connect_failure); empty when it has not.
		[[nodiscard]] const std::string& connect_failure() const
		{
			return m_socket.connect_failure();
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

#ifdef DEF_CLAUDE_TESTING
		// The framed bytes queued and not yet flushed, for a self-test that checks what a step sent.
		[[nodiscard]] const std::vector<std::uint8_t>& queued_bytes() const
		{
			return m_outbound;
		}

		// Everything queued and sent since the connection opened (HB-0399); never reset.
		[[nodiscard]] const traffic_tally& tally() const
		{
			return *m_tally;
		}

		// A tick boundary: the next motion message starts a new run, as a bundle sealed per tick would.
		void mark_traffic_tick()
		{
			m_tally->last_was_motion = false;
		}
#endif

		// a batch's count is one byte
		static constexpr std::size_t max_batch_entries = 0xff;

	private:
		void frame(const message& outgoing);
#ifdef DEF_CLAUDE_TESTING
		void tally_outbound(const message& outgoing);
#endif

		tcp_socket m_socket;
		std::vector<std::uint8_t> m_outbound;
		std::vector<std::uint8_t> m_inbound;
		// the open batch: its id, entry count and entry bytes (count 0 = none open)
		std::uint16_t m_batch_id = 0;
		std::size_t m_batch_count = 0;
		std::vector<std::uint8_t> m_batch_entries;
#ifdef DEF_CLAUDE_TESTING
		// on the heap: 16 KB inline would ride every move of a session vector
		std::unique_ptr<traffic_tally> m_tally = std::make_unique<traffic_tally>();
#endif
	};

} // namespace hb::shared::net
