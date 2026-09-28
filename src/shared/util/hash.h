#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace hb::shared::util
{

	// FNV-1a 64-bit content hash - the shared cache-validation hash (.claude/design/plans/partial/cache-system.md). The server
	// hashes a resource's canonical bytes; the client re-hashes the exact bytes it stored and sends that hash,
	// so a mismatch means only that the content changed server-side or the client's file corrupted (both
	// correctly trigger a resend). Non-cryptographic by design: a display-only, server-authored cache needs
	// change + corruption detection, not tamper resistance (a client can only fool its own screen). It is one
	// function in shared/, so the two sides can never disagree on how a byte sequence hashes. Deterministic,
	// fast, dependency-free.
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
