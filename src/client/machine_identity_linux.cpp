#include "machine_identity_os.h"

#ifdef __linux__
#include <linux/ethtool.h>
#include <linux/sockios.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <sstream>
#include <system_error>

// Linux readers (documented, not yet run on Linux: contract sect. 1.1). Every path read here is world-readable on a
// stock distro except product_uuid (0400), which is read only when it is.

namespace hb::client::machine_identity
{

	namespace
	{
		namespace net = hb::shared::net;
		namespace fs = std::filesystem;

		const fs::path product_uuid_path = "/sys/class/dmi/id/product_uuid";
		const fs::path mountinfo_path = "/proc/self/mountinfo";
		const fs::path block_by_number = "/sys/dev/block";
		const fs::path block_class = "/sys/block";
		const fs::path udev_data = "/run/udev/data";
		const fs::path net_class = "/sys/class/net";
		const fs::path drm_class = "/sys/class/drm";
		const fs::path cpuinfo_path = "/proc/cpuinfo";
		const std::array<fs::path, 2> machine_id_paths = {"/etc/machine-id", "/var/lib/dbus/machine-id"};

		constexpr std::string_view root_mount_point = "/";
		constexpr std::string_view mountinfo_separator = "-"; // ends the optional fields of a mountinfo line
		constexpr std::size_t mountinfo_device_field = 2;     // 0-based: "major:minor"
		constexpr std::size_t mountinfo_mount_field = 4;      // 0-based: the mount point
		constexpr std::size_t mountinfo_source_after_separator = 2; // "- <fstype> <source>"
		constexpr unsigned int anonymous_major = 0;           // btrfs and friends: the real device is the mount source
		constexpr std::string_view device_mapper_prefix = "dm-";
		constexpr std::size_t device_mapper_depth_max = 4; // LUKS on LVM is two levels; more is a loop
		constexpr std::string_view udev_serial_key = "E:ID_SERIAL_SHORT=";
		constexpr std::string_view udev_block_prefix = "b";

		constexpr std::string_view subsystem_pci = "pci";
		constexpr std::string_view subsystem_platform = "platform";
		constexpr std::string_view arp_type_ether = "1"; // ARPHRD_ETHER: Ethernet and Wi-Fi both
		// ethtool_perm_addr carries the address after its header; this is room for any link-layer address
		constexpr std::size_t perm_addr_room = 32;

		constexpr std::string_view drm_connected = "connected";
		constexpr std::array<std::string_view, 2> internal_panels = {"-eDP-", "-LVDS-"};
		constexpr std::string_view drm_card_prefix = "card";
		constexpr char drm_connector_mark = '-'; // card0-HDMI-A-1 is a connector, card0 a card
		constexpr int hex_radix = 16;
		constexpr std::string_view hex_prefix = "0x";

		constexpr std::array<std::string_view, 2> cpuinfo_brand_keys = {"model name", "Hardware"};
		constexpr char cpuinfo_separator = ':';

		// A file's whole contents, or nothing when it cannot be read (permissions, missing).
		std::optional<std::string> read_file(const fs::path& path)
		{
			std::ifstream in(path, std::ios::binary);
			if (!in)
			{
				return std::nullopt;
			}
			std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
			if (in.bad())
			{
				return std::nullopt;
			}
			return text;
		}

		std::optional<std::string> read_line(const fs::path& path)
		{
			std::optional<std::string> text = read_file(path);
			if (!text.has_value())
			{
				return std::nullopt;
			}
			text->resize(std::min(text->size(), text->find('\n')));
			return text;
		}

		std::vector<std::string> split_fields(std::string_view line)
		{
			std::vector<std::string> fields;
			std::istringstream in{std::string(line)};
			std::string field;
			while (in >> field)
			{
				fields.push_back(field);
			}
			return fields;
		}

		// "major:minor" of the root filesystem's device.
		std::optional<std::string> root_device_number()
		{
			std::ifstream in(mountinfo_path);
			std::string line;
			while (std::getline(in, line))
			{
				const std::vector<std::string> fields = split_fields(line);
				if (fields.size() <= mountinfo_mount_field || fields[mountinfo_mount_field] != root_mount_point)
				{
					continue;
				}
				const std::string& number = fields[mountinfo_device_field];
				if (!number.starts_with(std::format("{}:", anonymous_major)))
				{
					return number;
				}
				// an anonymous device: the mount source after the "-" separator names the block device
				const auto separator = std::ranges::find(fields, mountinfo_separator);
				if (std::distance(separator, fields.end()) <= static_cast<std::ptrdiff_t>(mountinfo_source_after_separator))
				{
					return std::nullopt;
				}
				struct stat source{};
				const std::string& source_path = *(separator + static_cast<std::ptrdiff_t>(mountinfo_source_after_separator));
				if (stat(source_path.c_str(), &source) != 0 || !S_ISBLK(source.st_mode))
				{
					return std::nullopt;
				}
				return std::format("{}:{}", major(source.st_rdev), minor(source.st_rdev));
			}
			return std::nullopt;
		}

		// The whole disk under a block device: a partition's parent, a device-mapper volume's first slave.
		std::optional<fs::path> whole_disk(fs::path device)
		{
			std::error_code error;
			for (std::size_t depth = 0; depth <= device_mapper_depth_max; ++depth)
			{
				if (fs::exists(device / "partition", error))
				{
					device = device.parent_path();
				}
				if (!device.filename().string().starts_with(device_mapper_prefix))
				{
					return device;
				}
				fs::directory_iterator slaves(device / "slaves", error);
				if (error || slaves == fs::directory_iterator())
				{
					return std::nullopt;
				}
				device = fs::canonical(slaves->path(), error);
				if (error)
				{
					return std::nullopt;
				}
			}
			return std::nullopt;
		}

		std::optional<std::string> udev_serial(const fs::path& disk)
		{
			const std::optional<std::string> number = read_line(disk / "dev");
			if (!number.has_value())
			{
				return std::nullopt;
			}
			std::ifstream in(udev_data / (std::string(udev_block_prefix) + *number));
			std::string line;
			while (std::getline(in, line))
			{
				if (line.starts_with(udev_serial_key))
				{
					return line.substr(udev_serial_key.size());
				}
			}
			return std::nullopt;
		}

		std::optional<std::uint16_t> read_hex_id(const fs::path& path)
		{
			std::optional<std::string> text = read_line(path);
			if (!text.has_value())
			{
				return std::nullopt;
			}
			std::string_view digits = *text;
			if (digits.starts_with(hex_prefix))
			{
				digits.remove_prefix(hex_prefix.size());
			}
			std::uint16_t value = 0;
			const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(), value, hex_radix);
			if (parsed.ec != std::errc{})
			{
				return std::nullopt;
			}
			return value;
		}

		// The burned-in address of one interface (ETHTOOL_GPERMADDR needs no root, unlike its set side).
		std::optional<mac_address> permanent_address(const std::string& interface_name)
		{
			const int sock = socket(AF_INET, SOCK_DGRAM, 0);
			if (sock < 0)
			{
				report_reader_failure("socket", errno);
				return std::nullopt;
			}
			std::vector<std::uint8_t> storage(sizeof(ethtool_perm_addr) + perm_addr_room);
			auto* request = reinterpret_cast<ethtool_perm_addr*>(storage.data());
			request->cmd = ETHTOOL_GPERMADDR;
			request->size = static_cast<std::uint32_t>(perm_addr_room);
			ifreq ifr{};
			std::copy_n(interface_name.begin(), std::min(interface_name.size(), std::size_t{IFNAMSIZ - 1}), ifr.ifr_name);
			ifr.ifr_data = reinterpret_cast<char*>(request);
			const int result = ioctl(sock, SIOCETHTOOL, &ifr);
			const int error = errno;
			close(sock);
			if (result != 0)
			{
				report_reader_failure("SIOCETHTOOL", error);
				return std::nullopt;
			}
			if (request->size != mac_bytes)
			{
				return std::nullopt;
			}
			mac_address address{};
			std::copy_n(request->data, mac_bytes, address.begin());
			return address;
		}
	} // namespace

	namespace os
	{
		std::optional<std::string> system_uuid()
		{
			std::optional<std::string> text = read_line(product_uuid_path);
			if (!text.has_value())
			{
				return std::nullopt; // 0400 on most distros: absent without root
			}
			std::erase(*text, '-');
			return net::canonical_machine_text(*text);
		}

		std::optional<std::string> boot_disk_serial()
		{
			const std::optional<std::string> number = root_device_number();
			if (!number.has_value())
			{
				return std::nullopt;
			}
			std::error_code error;
			const fs::path device = fs::canonical(block_by_number / *number, error);
			if (error)
			{
				return std::nullopt;
			}
			const std::optional<fs::path> disk = whole_disk(device);
			if (!disk.has_value())
			{
				return std::nullopt;
			}
			std::optional<std::string> serial = read_line(block_class / disk->filename() / "device" / "serial");
			if (!serial.has_value())
			{
				serial = udev_serial(*disk);
			}
			if (!serial.has_value())
			{
				return std::nullopt;
			}
			return net::canonical_machine_text(*serial);
		}

		std::optional<std::string> nic_mac()
		{
			std::vector<nic_candidate> candidates;
			std::error_code error;
			for (const fs::directory_entry& entry : fs::directory_iterator(net_class, error))
			{
				const fs::path interface_path = entry.path();
				const fs::path subsystem = fs::canonical(interface_path / "device" / "subsystem", error);
				if (error)
				{
					error.clear();
					continue; // a virtual interface has no device
				}
				const std::string bus = subsystem.filename().string();
				if ((bus != subsystem_pci && bus != subsystem_platform) ||
				    read_line(interface_path / "type") != std::optional<std::string>(arp_type_ether))
				{
					continue;
				}
				const std::optional<mac_address> address = permanent_address(interface_path.filename().string());
				if (!address.has_value())
				{
					continue;
				}
				nic_candidate candidate;
				candidate.permanent = *address;
				candidate.wireless = fs::exists(interface_path / "wireless", error) ||
				                     fs::exists(interface_path / "phy80211", error);
				candidates.push_back(candidate);
			}
			return pick_nic(candidates);
		}

		std::optional<std::string> os_install_id()
		{
			for (const fs::path& path : machine_id_paths)
			{
				const std::optional<std::string> id = read_line(path);
				if (id.has_value() && !id->empty())
				{
					return net::canonical_machine_text(*id);
				}
			}
			return std::nullopt;
		}

		std::optional<std::string> monitor_serial()
		{
			std::vector<fs::path> connected;
			std::error_code error;
			for (const fs::directory_entry& entry : fs::directory_iterator(drm_class, error))
			{
				const std::string name = entry.path().filename().string();
				if (name.starts_with(drm_card_prefix) && name.find(drm_connector_mark) != std::string::npos &&
				    read_line(entry.path() / "status") == std::optional<std::string>(drm_connected))
				{
					connected.push_back(entry.path());
				}
			}
			std::ranges::sort(connected);
			const auto internal = std::ranges::find_if(connected, [](const fs::path& path)
			{
				const std::string name = path.filename().string();
				return std::ranges::any_of(internal_panels, [&name](std::string_view panel)
				                           { return name.find(panel) != std::string::npos; });
			});
			const auto chosen = internal != connected.end() ? internal : connected.begin();
			if (chosen == connected.end())
			{
				return std::nullopt;
			}
			const std::optional<std::string> edid = read_file(*chosen / "edid");
			if (!edid.has_value())
			{
				return std::nullopt;
			}
			const std::vector<std::uint8_t> bytes(edid->begin(), edid->end());
			return monitor_serial_of_edid(bytes);
		}

		std::optional<std::string> cpu_brand()
		{
			std::ifstream in(cpuinfo_path);
			std::string line;
			while (std::getline(in, line))
			{
				for (const std::string_view key : cpuinfo_brand_keys)
				{
					const std::size_t separator = line.find(cpuinfo_separator);
					if (line.starts_with(key) && separator != std::string::npos)
					{
						return line.substr(separator + 1);
					}
				}
			}
			return std::nullopt;
		}

		std::vector<net::gpu_adapter_ids> gpu_adapters()
		{
			std::vector<net::gpu_adapter_ids> adapters;
			std::error_code error;
			for (const fs::directory_entry& entry : fs::directory_iterator(drm_class, error))
			{
				const std::string name = entry.path().filename().string();
				if (!name.starts_with(drm_card_prefix) || name.find(drm_connector_mark) != std::string::npos)
				{
					continue; // a connector, or not a card
				}
				const std::optional<std::uint16_t> vendor = read_hex_id(entry.path() / "device" / "vendor");
				const std::optional<std::uint16_t> device = read_hex_id(entry.path() / "device" / "device");
				if (vendor.has_value() && device.has_value())
				{
					adapters.push_back(net::gpu_adapter_ids{*vendor, *device});
				}
			}
			return adapters;
		}
	} // namespace os

} // namespace hb::client::machine_identity

#endif // __linux__
