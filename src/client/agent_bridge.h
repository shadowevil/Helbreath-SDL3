#pragma once

#include "shared/util/claude_testing.h"

#ifdef DEF_CLAUDE_TESTING

#include "shared/net/tcp_socket.h"

#include <cstdint>
#include <string>

namespace hb::client
{

class game;
class renderer;

// External-agent test bridge: a localhost TCP command channel that lets an out-of-process
// MCP server drive and inspect the running client - screenshots, synthetic input, and state
// queries. Protocol is newline-delimited JSON: one request object per line
// ({"id",..,"cmd",..,"args",..}) answered by one response object per line
// ({"id",..,"ok",..,"result"|"error"}).
//
// Pumped once per frame from the application loop, on the main thread, AFTER render and
// before present - so a screenshot command captures the frame just drawn, injected input
// flows through the exact same event path as real input (see events.h), and touching the
// game/renderer needs no locking.
//
// Compiled ONLY in debug/testing builds (DEF_CLAUDE_TESTING); release builds contain none of
// this. In debug it is enabled by default (the application starts it unless --no-agent-bridge).
class agent_bridge
{
public:
	// Opens the listener on `port`. Returns false (and logs a warning) if the port is
	// unavailable; the client still runs normally, just without the bridge.
	bool start(std::uint16_t port);

	[[nodiscard]] bool is_listening() const
	{
		return m_listener.is_open();
	}

	// Accepts a pending connection, drains and dispatches any complete command lines, and
	// writes replies. Fully non-blocking: returns immediately when there is nothing to do.
	void poll(game& active_game, renderer& target);

private:
	// Parses one request line and produces one response line (without the trailing newline).
	void dispatch_line(const std::string& line, game& active_game, renderer& target, std::string& out_reply);

	hb::shared::net::tcp_listener m_listener;
	hb::shared::net::tcp_socket m_client;  // one client at a time (the MCP server bridge process)
	std::string m_inbound;                 // accumulates bytes until a full '\n'-terminated line arrives
};

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
