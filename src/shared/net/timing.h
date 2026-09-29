#pragma once

namespace hb::shared::net
{

	// Connection timing shared by every screen that talks to a server, so the feel
	// is identical everywhere and tunable in one place.
	//
	// There are no artificial stage delays: connection stages advance the moment the
	// real event lands (socket established, response received), so the only pacing
	// the player ever feels is genuine network and server time.

	// a request with no response within this window surfaces a clear timeout message
	inline constexpr double request_timeout_seconds = 5.0;

	// login server's ceiling while waiting on the world server's preload reply; on expiry the
	// client is told the world is unavailable rather than hanging on the enter-game request
	inline constexpr double interserver_request_timeout_seconds = 5.0;

	// world server holds a preloaded (reserved) entry this long for the client to connect and
	// claim its ticket; the world tick sweeps expired reservations and frees the slot. Covers
	// a slow client tearing down its login connection and opening a fresh world connection,
	// possibly across the internet.
	inline constexpr double preload_claim_timeout_seconds = 30.0;

	// world server: an ACCEPTED client socket must deliver a valid world_enter_request within this long of
	// being accepted, or it is closed. FIXED FROM ACCEPT, NOT AN IDLE TIMER (the user, 2026-09-15, reworking
	// an earlier idle-reset design): no other traffic pushes the deadline out, valid or malformed - a socket
	// trickling a byte every 19s to stay alive forever is exactly the gap this exists to close. The client
	// queues cache_sync_request and world_enter_request back to back at construction and both leave together
	// as soon as the connect settles (src/client/in_game_screen.cpp), so cache-sync never delays the REQUEST's
	// arrival, only the server's in-order handling of it on its own side - there is nothing legitimate this
	// deadline needs to make room for. Only the receipt of a world_enter_request on the session stops the
	// clock (world_runtime::pre_entry_timed_out) - receipt alone, regardless of whether that request then
	// succeeds; handle_world_enter decides that separately.
	//
	// THIS IS NOT preload_claim_timeout_seconds. That one covers the gap BEFORE this socket exists: the client
	// tearing down its login connection and opening a new one to the world server, possibly across the
	// internet - by the time accept() hands back the socket this timeout measures, that gap is already closed
	// and the ticket already claimed once (m_pending.claim, single-use) or about to be. What THIS timeout
	// catches is what preload's reservation cannot see at all: a connection that opens and then sends
	// nothing - a scan, a stalled client, a connection abandoned before world_enter_request - which otherwise
	// sits in the world server's session list forever (population() counts only entered sessions, so a
	// pre-entry socket stuck below this deadline is invisible to capacity accounting too).
	inline constexpr double world_enter_deadline_seconds = 20.0;

	// login server: an ACCEPTED client connection must deliver its first complete request within this long of
	// being accepted, or it is closed. Same fixed-from-accept shape as world_enter_deadline_seconds and for
	// the same reason (a connection that opens and sends nothing, or trickles bytes to stay open, otherwise
	// sits in the login server's client list forever) - it is simply login's own connection loop that reaches
	// this case first. A real client opens one connection per request and sends it the moment the connect
	// settles (src/client/server_request.cpp), so no legitimate client is close to this deadline.
	inline constexpr double login_first_request_deadline_seconds = 20.0;

	// Both servers' loops warn when one pass (or one world save) spends this long on work: three ticks of a
	// 20 Hz loop is well past what a player feels as steady (decisions/server-tuning.md).
	inline constexpr double loop_hitch_warn_seconds = 0.05;

} // namespace hb::shared::net
