#pragma once

#include <cstdint>

namespace hb::shared::ascii
{

	// The printable ASCII window, space (0x20) through '~' (0x7E): what a chat line and a password may carry,
	// and what the chat log writes unescaped.
	inline constexpr std::uint8_t printable_first = 0x20;
	inline constexpr std::uint8_t printable_last = 0x7E;

} // namespace hb::shared::ascii
