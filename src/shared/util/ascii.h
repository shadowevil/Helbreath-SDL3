#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string_view>

namespace hb::shared::ascii
{

	// The printable ASCII window, space (0x20) through '~' (0x7E): what a chat line and a password may carry,
	// and what the chat log writes unescaped.
	inline constexpr std::uint8_t printable_first = 0x20;
	inline constexpr std::uint8_t printable_last = 0x7E;

	// Equal ignoring ASCII case.
	[[nodiscard]] inline bool iequals(std::string_view left, std::string_view right)
	{
		return std::ranges::equal(left, right, [](char a, char b)
		{
			return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
		});
	}

} // namespace hb::shared::ascii
