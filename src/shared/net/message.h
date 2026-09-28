#pragma once

#include <cstdint>
#include <vector>

namespace hb::shared::net
{

	// How a message must be delivered. TCP gives reliable_ordered for free today; the class
	// is recorded per message so the transport can be swapped later (.claude/design/decisions.md, wire
	// strategy: API shaped as messages-with-delivery-class) without touching call sites.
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
