#pragma once

#include "shared/util/claude_testing.h"
#include "shared/util/password.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hb::shared::net
{

	// HB-0886: the machine fingerprint both sides share (.claude/scratch/server/hb0886/contract.md sect. 1-3). The
	// client reads the parts, canonicalises and digests them here; the server re-hashes the digests with its own salt
	// and never sees a raw value. One definition, so the two sides cannot drift.

	// One hardware part. Never renumber a value.
	enum class machine_part : std::uint8_t
	{
		system_uuid = 1,
		boot_disk_serial = 2,
		nic_mac = 3,
		os_install_id = 4,
		monitor_serial = 5,
		cpu_model = 6,
		gpu_model = 7,
		ram_total = 8,
	};
	inline constexpr std::size_t machine_part_count = 8;
	inline constexpr std::uint8_t first_machine_part = 1;

	// A strong part names one machine; a generic part (cpu, gpu, ram) only narrows it down.
	[[nodiscard]] constexpr bool is_strong_part(machine_part kind)
	{
		return static_cast<std::uint8_t>(kind) >= static_cast<std::uint8_t>(machine_part::system_uuid) &&
		       static_cast<std::uint8_t>(kind) <= static_cast<std::uint8_t>(machine_part::monitor_serial);
	}

	// The bit a part holds in present_mask / placeholder_mask.
	[[nodiscard]] constexpr std::uint16_t machine_part_bit(machine_part kind)
	{
		return static_cast<std::uint16_t>(1u << (static_cast<std::uint8_t>(kind) - first_machine_part));
	}

	// The kind at a 0-based slot of the block.
	[[nodiscard]] constexpr machine_part machine_part_at(std::size_t slot)
	{
		return static_cast<machine_part>(slot + first_machine_part);
	}

	// The block's wire shape (contract sect. 3.1): u8 version, u8 part_count, u16 present_mask, u16 placeholder_mask,
	// then part_count 32-byte digests in kind order.
	inline constexpr std::uint8_t machine_profile_version = 1;
	inline constexpr std::size_t machine_profile_header_size = 6;
	inline constexpr std::size_t machine_part_digest_size = hb::shared::password::sha256_digest_bytes;
	// the most parts a block may claim; a reader refuses more
	inline constexpr std::size_t machine_profile_max_parts = 16;
	inline constexpr std::size_t machine_profile_wire_size =
		machine_profile_header_size + machine_part_count * machine_part_digest_size;
	// Release refuses a login with fewer strong parts than this (D4)
	inline constexpr std::size_t machine_profile_min_strong_parts = 2;

	using machine_part_digest = hb::shared::password::sha256_digest;

	// One machine's parts as digests. A clear present bit = the part is absent and its digest is all zero; a set
	// placeholder bit = it was read but held a placeholder (diagnostic only, never matched).
	struct machine_profile
	{
		std::uint16_t present_mask = 0;
		std::uint16_t placeholder_mask = 0;
		std::array<machine_part_digest, machine_part_count> parts{};

		[[nodiscard]] bool operator==(const machine_profile&) const = default;

		[[nodiscard]] bool has(machine_part kind) const
		{
			return (present_mask & machine_part_bit(kind)) != 0;
		}
		[[nodiscard]] const machine_part_digest& digest(machine_part kind) const
		{
			return parts[static_cast<std::size_t>(static_cast<std::uint8_t>(kind) - first_machine_part)];
		}
		// Stores a part's digest and marks it present (clears its placeholder bit).
		void set(machine_part kind, const machine_part_digest& value);
		// Marks a part absent; `was_placeholder` records that it was read but dropped.
		void clear(machine_part kind, bool was_placeholder);
		// The strong parts present.
		[[nodiscard]] std::size_t strong_count() const;
	};

	// The canonical text of each part (contract sect. 1.2). Text: trimmed, inner whitespace runs collapsed to one
	// space, ASCII uppercase.
	[[nodiscard]] std::string canonical_machine_text(std::string_view raw);
	// Raw bytes as uppercase hex, no separators (UUID 32 digits, MAC 12).
	[[nodiscard]] std::string canonical_machine_hex(std::span<const std::uint8_t> bytes);
	// RAM in MiB, rounded UP to a whole GiB, as decimal GiB.
	[[nodiscard]] std::string canonical_ram_total(std::uint64_t mebibytes);
	// "<brand>|<logical cores>".
	[[nodiscard]] std::string canonical_cpu_model(std::string_view brand, std::uint32_t logical_cores);

	// One GPU adapter's PCI ids.
	struct gpu_adapter_ids
	{
		std::uint16_t vendor_id = 0;
		std::uint16_t device_id = 0;
	};
	// Every adapter's "<vendor hex4>:<device hex4>", sorted, joined with ','.
	[[nodiscard]] std::string canonical_gpu_model(std::span<const gpu_adapter_ids> adapters);
	// "<mfg hex4>:<product hex4>:<serial>": the EDID serial string descriptor when the monitor has one, else the u32
	// serial as 8 uppercase hex digits.
	[[nodiscard]] std::string canonical_monitor_serial(std::uint16_t manufacturer_id, std::uint16_t product_code,
	                                                   std::optional<std::string_view> serial_text,
	                                                   std::uint32_t serial_number);

	// Whether a canonical value is a placeholder for its kind (contract sect. 1.3): never digested, never matched.
	[[nodiscard]] bool is_machine_placeholder(machine_part kind, std::string_view canonical);

	// The client digest: SHA-256("hb.part.v1" || kind u8 || canonical UTF-8).
	[[nodiscard]] machine_part_digest machine_part_digest_of(machine_part kind, std::string_view canonical);

	// Server side: whether a received digest is the digest of a listed placeholder for its kind, so a client with an
	// old or missing list cannot inject one. The set is built once, on first use.
	[[nodiscard]] bool is_placeholder_digest(machine_part kind, const machine_part_digest& digest);

	// Drops every present part whose digest is a placeholder digest (marking it placeholder). Returns how many went.
	std::size_t drop_placeholder_digests(machine_profile& profile);

#ifdef DEF_CLAUDE_TESTING
	// Canonical forms, placeholder rules and the placeholder-digest filter against fixed cases; false on a failure.
	[[nodiscard]] bool self_test_machine_profile();
#endif

} // namespace hb::shared::net
