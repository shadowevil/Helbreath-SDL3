#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace hb::shared::util
{

	// FNV-1a 64-bit, the shared cache-validation hash (.claude/design/plans/partial/cache-system.md): change and
	// corruption detection, deliberately not tamper resistance; one function, so both sides hash alike.
	[[nodiscard]] inline std::uint64_t fnv1a_64(std::span<const std::byte> bytes)
	{
		constexpr std::uint64_t offset_basis = 0xcbf29ce484222325ULL;
		constexpr std::uint64_t prime = 0x00000100000001b3ULL;
		std::uint64_t hash = offset_basis;
		for (const std::byte b : bytes)
		{
			hash ^= static_cast<std::uint64_t>(b);
			hash *= prime;
		}
		return hash;
	}

	// convenience overload for the common cache-payload case (a u8 byte blob)
	[[nodiscard]] inline std::uint64_t fnv1a_64(std::span<const std::uint8_t> bytes)
	{
		return fnv1a_64(std::as_bytes(bytes));
	}

	// convenience overload for hashing text directly (keys, small identifiers)
	[[nodiscard]] inline std::uint64_t fnv1a_64(std::string_view text)
	{
		return fnv1a_64(std::as_bytes(std::span<const char>(text.data(), text.size())));
	}

} // namespace hb::shared::util
