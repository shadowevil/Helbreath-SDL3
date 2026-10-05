#pragma once

#include "shared/util/claude_testing.h"

#ifdef DEF_CLAUDE_TESTING

#include "shared/net/message.h"

#include <chrono>
#include <optional>
#include <string>
#include <string_view>

namespace hb::client::packet_journal
{

	// The journal's net.packet events for BOTH sockets (the world connection and the login-side server_request).
	// They carry the message NAME and byte size, never the payload.
	inline constexpr std::string_view packet_in = "packet_in";
	inline constexpr std::string_view packet_out = "packet_out";

	// The `socket` field of a login / char-select event; an event with no `socket` is the world socket's.
	inline constexpr std::string_view login_socket = "login";

	// A received message's life on the world socket: when the network thread read it, and when the game thread
	// drained it (the difference is the wait for the frame).
	struct arrival
	{
		std::chrono::steady_clock::time_point read_at{};
		std::chrono::steady_clock::time_point drained_at{};
	};

	// The message's name; an unlisted id falls back to its hex value ("0x00bc"), so a missing row still names it.
	[[nodiscard]] std::string message_name(const hb::shared::net::message& carried);

	// Records one packet_in / packet_out. `socket` empty = the world socket; `timing` adds `read_us` (the journal
	// clock in microseconds at the read) and `read_to_drain_us` to a packet_in.
	void record(std::string_view journal_type, const hb::shared::net::message& carried, std::string_view socket = {},
	            const std::optional<arrival>& timing = std::nullopt);

} // namespace hb::client::packet_journal

#endif // DEF_CLAUDE_TESTING
