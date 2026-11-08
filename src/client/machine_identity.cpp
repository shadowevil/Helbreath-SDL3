#include "machine_identity.h"

#include "machine_identity_os.h"

#include "shared/util/log.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <exception>
#include <functional>

#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
#include <intrin.h>
#define HB_MACHINE_IDENTITY_CPUID 1
#elif defined(__GNUC__) && (defined(__x86_64__) || defined(__i386__))
#include <cpuid.h>
#define HB_MACHINE_IDENTITY_CPUID 1
#endif

namespace hb::client::machine_identity
{

	namespace
	{
		namespace net = hb::shared::net;

		// EDID base block (VESA E-EDID 1.4): the 8-byte header, the ids, and the four 18-byte descriptors
		constexpr std::size_t edid_base_block_size = 128;
		constexpr std::array<std::uint8_t, 8> edid_header = {0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};
		constexpr std::size_t edid_manufacturer_offset = 8; // big-endian packed letters
		constexpr std::size_t edid_product_offset = 10;     // little-endian
		constexpr std::size_t edid_serial_offset = 12;      // little-endian u32
		constexpr std::array<std::size_t, 4> edid_descriptor_offsets = {54, 72, 90, 108};
		// a display descriptor opens with three zero bytes, then its tag; 0xFF is the serial string
		constexpr std::size_t edid_descriptor_tag_offset = 3;
		constexpr std::uint8_t edid_serial_descriptor_tag = 0xFF;
		constexpr std::size_t edid_descriptor_text_offset = 5;
		constexpr std::size_t edid_descriptor_size = 18;
		constexpr char edid_text_end = '\n'; // the descriptor text ends at a line feed, then space padding
		constexpr int bits_per_byte = 8;
		constexpr int bits_per_short = 16;
		constexpr int bits_per_three_bytes = 24;

		// cpuid: the highest extended leaf, then the three that hold the 48-character brand string
		constexpr unsigned int cpuid_extended_max = 0x80000000u;
		constexpr unsigned int cpuid_brand_first = 0x80000002u;
		constexpr unsigned int cpuid_brand_last = 0x80000004u;
		constexpr std::size_t cpuid_registers = 4; // eax, ebx, ecx, edx

		// a first read slower than this is reported (it runs once, on the login click)
		constexpr std::chrono::milliseconds slow_read_threshold{100};

		// Stores one part: absent when the reader had nothing, placeholder-dropped, else its digest.
		void take(net::machine_profile& profile, net::machine_part kind, const std::optional<std::string>& canonical)
		{
			if (!canonical.has_value())
			{
				profile.clear(kind, false);
				return;
			}
			if (net::is_machine_placeholder(kind, *canonical))
			{
				profile.clear(kind, true);
				return;
			}
			profile.set(kind, net::machine_part_digest_of(kind, *canonical));
		}

		// Runs one reader; a throw counts as absent, so one bad source never blocks the login.
		std::optional<std::string> guarded(std::string_view part, const std::function<std::optional<std::string>()>& read)
		{
			try
			{
				return read();
			}
			catch (const std::exception&)
			{
				log::warning("machine identity: the {} reader threw", part);
				return std::nullopt;
			}
		}

		std::optional<std::string> cpu_brand()
		{
#ifdef HB_MACHINE_IDENTITY_CPUID
			std::array<std::uint32_t, cpuid_registers> registers{};
			const auto query = [&registers](unsigned int leaf)
			{
#ifdef _MSC_VER
				std::array<int, cpuid_registers> raw{};
				__cpuid(raw.data(), static_cast<int>(leaf));
				std::ranges::transform(raw, registers.begin(), [](int value) { return static_cast<std::uint32_t>(value); });
#else
				__cpuid(leaf, registers[0], registers[1], registers[2], registers[3]);
#endif
			};
			query(cpuid_extended_max);
			if (registers[0] < cpuid_brand_last)
			{
				return std::nullopt;
			}
			std::string brand;
			for (unsigned int leaf = cpuid_brand_first; leaf <= cpuid_brand_last; ++leaf)
			{
				query(leaf);
				for (const std::uint32_t value : registers)
				{
					for (std::size_t byte = 0; byte < sizeof(std::uint32_t); ++byte)
					{
						brand.push_back(static_cast<char>(static_cast<std::uint8_t>(value >> (byte * bits_per_byte))));
					}
				}
			}
			return brand;
#else
			return os::cpu_brand();
#endif
		}

		std::optional<std::string> cpu_model()
		{
			const std::optional<std::string> brand = cpu_brand();
			const int cores = SDL_GetNumLogicalCPUCores();
			if (!brand.has_value() || net::canonical_machine_text(*brand).empty() || cores <= 0)
			{
				return std::nullopt;
			}
			return net::canonical_cpu_model(*brand, static_cast<std::uint32_t>(cores));
		}

		std::optional<std::string> gpu_model()
		{
			const std::vector<net::gpu_adapter_ids> adapters = os::gpu_adapters();
			if (adapters.empty())
			{
				return std::nullopt;
			}
			return net::canonical_gpu_model(adapters);
		}

		std::optional<std::string> ram_total()
		{
			const int mebibytes = SDL_GetSystemRAM();
			if (mebibytes <= 0)
			{
				return std::nullopt;
			}
			return net::canonical_ram_total(static_cast<std::uint64_t>(mebibytes));
		}

		net::machine_profile build_profile()
		{
			const auto started = std::chrono::steady_clock::now();
			net::machine_profile profile;
			take(profile, net::machine_part::system_uuid, guarded("system_uuid", os::system_uuid));
			take(profile, net::machine_part::boot_disk_serial, guarded("boot_disk_serial", os::boot_disk_serial));
			take(profile, net::machine_part::nic_mac, guarded("nic_mac", os::nic_mac));
			take(profile, net::machine_part::os_install_id, guarded("os_install_id", os::os_install_id));
			take(profile, net::machine_part::monitor_serial, guarded("monitor_serial", os::monitor_serial));
			take(profile, net::machine_part::cpu_model, guarded("cpu_model", cpu_model));
			take(profile, net::machine_part::gpu_model, guarded("gpu_model", gpu_model));
			take(profile, net::machine_part::ram_total, guarded("ram_total", ram_total));
			const auto spent = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started);
			if (spent > slow_read_threshold)
			{
				log::info("machine identity: reading the parts took {} ms", spent.count());
			}
			return profile;
		}
	} // namespace

	std::optional<std::string> pick_nic(std::span<const nic_candidate> candidates)
	{
		std::optional<std::string> best;
		bool best_wireless = true;
		for (const nic_candidate& candidate : candidates)
		{
			std::string canonical = net::canonical_machine_hex(candidate.permanent);
			if (net::is_machine_placeholder(net::machine_part::nic_mac, canonical))
			{
				continue;
			}
			// wired before wireless, then the lowest MAC (fixed-width hex sorts as the number does)
			const bool better = !best.has_value() || (best_wireless && !candidate.wireless) ||
			                    (best_wireless == candidate.wireless && canonical < *best);
			if (better)
			{
				best = std::move(canonical);
				best_wireless = candidate.wireless;
			}
		}
		return best;
	}

	std::optional<std::string> monitor_serial_of_edid(std::span<const std::uint8_t> edid)
	{
		if (edid.size() < edid_base_block_size || !std::equal(edid_header.begin(), edid_header.end(), edid.begin()))
		{
			return std::nullopt;
		}
		const auto manufacturer = static_cast<std::uint16_t>((edid[edid_manufacturer_offset] << bits_per_byte) |
		                                                     edid[edid_manufacturer_offset + 1]);
		const auto product = static_cast<std::uint16_t>(edid[edid_product_offset] |
		                                                (edid[edid_product_offset + 1] << bits_per_byte));
		const std::uint32_t serial_number = static_cast<std::uint32_t>(edid[edid_serial_offset]) |
		                                    (static_cast<std::uint32_t>(edid[edid_serial_offset + 1]) << bits_per_byte) |
		                                    (static_cast<std::uint32_t>(edid[edid_serial_offset + 2]) << bits_per_short) |
		                                    (static_cast<std::uint32_t>(edid[edid_serial_offset + 3]) << bits_per_three_bytes);
		std::optional<std::string> serial_text;
		for (const std::size_t offset : edid_descriptor_offsets)
		{
			const std::span<const std::uint8_t> descriptor = edid.subspan(offset, edid_descriptor_size);
			const bool display_descriptor = descriptor[0] == 0 && descriptor[1] == 0 && descriptor[2] == 0;
			if (!display_descriptor || descriptor[edid_descriptor_tag_offset] != edid_serial_descriptor_tag)
			{
				continue;
			}
			std::string text;
			for (std::size_t at = edid_descriptor_text_offset; at < descriptor.size(); ++at)
			{
				const char value = static_cast<char>(descriptor[at]);
				if (value == edid_text_end)
				{
					break;
				}
				text.push_back(value);
			}
			serial_text = std::move(text);
			break;
		}
		if (serial_text.has_value() && net::canonical_machine_text(*serial_text).empty())
		{
			serial_text.reset(); // a blank descriptor says nothing; the u32 serial decides
		}
		return net::canonical_monitor_serial(manufacturer, product, serial_text, serial_number);
	}

	void report_reader_failure(std::string_view call, std::int64_t code)
	{
		log::warning("machine identity: {} failed ({})", call, code);
	}

	const net::machine_profile& read_parts()
	{
		static const net::machine_profile profile = build_profile();
		return profile;
	}

} // namespace hb::client::machine_identity
