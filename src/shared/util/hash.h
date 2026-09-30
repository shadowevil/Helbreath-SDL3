#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace hb::shared::util
{

	// the standard FNV-1a 64 offset basis and prime
	constexpr std::uint64_t fnv1a_64_standard_offset_basis = 0xcbf29ce484222325ULL;
	constexpr std::uint64_t fnv1a_64_prime = 0x00000100000001b3ULL;

	// FNV-1a 64-bit, the shared cache-validation hash (.claude/design/plans/partial/cache-system.md): change and
	// corruption detection, deliberately not tamper resistance; one function, so both sides hash alike. The
	// offset_basis is the starting state: a non-standard basis reproduces a legacy hash, and a previous result
	// passed back in continues the same stream across buffers.
	[[nodiscard]] inline std::uint64_t fnv1a_64(std::span<const std::byte> bytes,
	                                            std::uint64_t offset_basis = fnv1a_64_standard_offset_basis)
	{
		std::uint64_t hash = offset_basis;
		for (const std::byte b : bytes)
		{
			hash ^= static_cast<std::uint64_t>(b);
			hash *= fnv1a_64_prime;
		}
		return hash;
	}

	// convenience overload for the common cache-payload case (a u8 byte blob)
	[[nodiscard]] inline std::uint64_t fnv1a_64(std::span<const std::uint8_t> bytes,
	                                            std::uint64_t offset_basis = fnv1a_64_standard_offset_basis)
	{
		return fnv1a_64(std::as_bytes(bytes), offset_basis);
	}

	// convenience overload for hashing text directly (keys, small identifiers)
	[[nodiscard]] inline std::uint64_t fnv1a_64(std::string_view text,
	                                            std::uint64_t offset_basis = fnv1a_64_standard_offset_basis)
	{
		return fnv1a_64(std::as_bytes(std::span<const char>(text.data(), text.size())), offset_basis);
	}

} // namespace hb::shared::util
