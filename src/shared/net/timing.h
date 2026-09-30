#pragma once

namespace hb::shared::net
{

	// Connection timing shared by every screen that talks to a server; there are no artificial stage delays, so
	// the only pacing a player feels is real network and server time.

	// a request with no response within this window surfaces a clear timeout message
	inline constexpr double request_timeout_seconds = 5.0;

	// login server's ceiling while waiting on the world server's preload reply; on expiry the
	// client is told the world is unavailable rather than hanging on the enter-game request
	inline constexpr double interserver_request_timeout_seconds = 5.0;

	// the world server holds a preloaded entry this long for the client to connect and claim its ticket
	inline constexpr double preload_claim_timeout_seconds = 30.0;

	// world server: an accepted socket must deliver a world_enter_request within this long of ACCEPT or be closed -
	// fixed from accept, not an idle timer (user, 2026-09-15); unlike preload_claim, it catches silent connections.
	inline constexpr double world_enter_deadline_seconds = 20.0;

	// login server: an accepted connection must deliver its first complete request within this long of accept,
	// fixed from accept like world_enter_deadline_seconds
	inline constexpr double login_first_request_deadline_seconds = 20.0;

	// Both servers' loops warn when one pass (or one world save) spends this long on work: three ticks of a
	// 20 Hz loop is well past what a player feels as steady (decisions/server-tuning.md).
	inline constexpr double loop_hitch_warn_seconds = 0.05;

} // namespace hb::shared::net
