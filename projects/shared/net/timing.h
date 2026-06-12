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

} // namespace hb::shared::net
