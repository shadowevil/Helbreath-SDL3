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

} // namespace hb::shared::net
