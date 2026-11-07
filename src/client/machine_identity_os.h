#pragma once

#include "shared/net/machine_profile.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

// HB-0886: the per-OS readers behind machine_identity::read_parts(). Exactly one of machine_identity_windows.cpp and
// machine_identity_linux.cpp defines the os:: functions; the shared pieces both use live in machine_identity.cpp. No
// reader needs admin rights, and none logs a value it read.
namespace hb::client::machine_identity
{

	inline constexpr std::size_t mac_bytes = 6;
	using mac_address = std::array<std::uint8_t, mac_bytes>;

	// One network card that may name the machine: built in (PCI or SoC), never a USB dongle or dock.
	struct nic_candidate
	{
		mac_address permanent{};
		bool wireless = false;
	};

	// The canonical MAC of the card that names the machine: wired before wireless, then the lowest MAC; a
	// placeholder MAC (zero, locally administered, multicast) is skipped. Nothing when no card qualifies.
	[[nodiscard]] std::optional<std::string> pick_nic(std::span<const nic_candidate> candidates);

	// The canonical monitor serial of an EDID (its base 128-byte block); nothing when the block is malformed.
	[[nodiscard]] std::optional<std::string> monitor_serial_of_edid(std::span<const std::uint8_t> edid);

	// Logs that one reader's OS call failed: the call and its error code only, never a value.
	void report_reader_failure(std::string_view call, std::int64_t code);

	namespace os
	{
		// Each returns its part's CANONICAL form (machine_profile.h), or nothing when the source failed or this OS has
		// none. Placeholders are the caller's to drop.
		[[nodiscard]] std::optional<std::string> system_uuid();
		[[nodiscard]] std::optional<std::string> boot_disk_serial();
		[[nodiscard]] std::optional<std::string> nic_mac();
		[[nodiscard]] std::optional<std::string> os_install_id();
		[[nodiscard]] std::optional<std::string> monitor_serial();
		// The raw CPU brand text where cpuid has none (ARM).
		[[nodiscard]] std::optional<std::string> cpu_brand();
		// Every hardware GPU adapter's PCI ids; software adapters are left out.
		[[nodiscard]] std::vector<hb::shared::net::gpu_adapter_ids> gpu_adapters();
	} // namespace os

} // namespace hb::client::machine_identity
