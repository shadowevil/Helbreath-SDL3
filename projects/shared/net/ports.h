#pragma once

#include <cstdint>

namespace hb::shared::net
{

// Remake-chosen default ports (deployment config, not wire format - the original's
// 2500/9907 are not load-bearing for protocol compatibility). Game servers grow upward
// from the base (18201, 18202, ...) when multiple worlds arrive. Runtime-configurable
// once server settings files land; these are the defaults.
inline constexpr std::uint16_t login_server_port = 18100;
inline constexpr std::uint16_t game_server_port = 18201;

} // namespace hb::shared::net
