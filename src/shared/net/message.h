#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace hb::shared::net
{

	// the little-endian codec's wider shifts (a byte's is units::bits_per_byte): a u32 is two u16 halves, a u64 two u32
	inline constexpr int bits_per_u16 = 16;
	inline constexpr int bits_per_u32 = 32;

	// A frame announcing more than this marks the stream corrupt and drops the connection; sized for the bundled
	// cache handshake, well under the u16 frame-length ceiling. Here so a message's bound can be derived from it.
	inline constexpr std::size_t max_payload_size = 48 * 1024;

	// How a message must be delivered; recorded per message so the transport can change without touching call
	// sites (.claude/design/decisions.md, wire strategy).
	enum class delivery_class : std::uint8_t
	{
		reliable_ordered,
		// Sent reliably over TCP today; a future transport may downgrade these for latency.
		unreliable_sequenced,
	};

	// The transport envelope: opaque payload bytes. Packet semantics (message ids, field
	// layouts) live above this layer and arrive with the protocol once-over.
	struct message
	{
		delivery_class delivery = delivery_class::reliable_ordered;
		std::vector<std::uint8_t> payload;
	};

} // namespace hb::shared::net
