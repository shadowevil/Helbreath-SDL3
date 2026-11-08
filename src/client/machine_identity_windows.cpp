#include "machine_identity_os.h"

#ifdef _WIN32
// winsock2 and ws2ipdef come before iphlpapi under WIN32_LEAN_AND_MEAN (common.props)
#include <winsock2.h>
#include <ws2ipdef.h>
#include <windows.h>
#include <winioctl.h>
#include <iphlpapi.h>
#include <setupapi.h>
#include <dxgi.h>

#include <algorithm>
#include <format>
#include <memory>
#include <type_traits>

// Link dependencies iphlpapi.lib, setupapi.lib and dxgi.lib are declared in client.vcxproj, never via #pragma comment.

namespace hb::client::machine_identity
{

	namespace
	{
		namespace net = hb::shared::net;

		// SMBIOS: the RawSMBIOSData header before the table, the structure header, and the type 1 UUID
		constexpr DWORD smbios_provider = 'RSMB';
		constexpr std::size_t raw_smbios_header_size = 8;
		constexpr std::size_t raw_smbios_length_offset = 4;
		constexpr std::size_t smbios_structure_header_size = 4;
		constexpr std::uint8_t smbios_system_information = 1;
		constexpr std::uint8_t smbios_end_of_table = 127;
		constexpr std::size_t smbios_uuid_offset = 8;
		constexpr std::size_t smbios_uuid_size = 16;
		constexpr std::size_t smbios_uuid_end = smbios_uuid_offset + smbios_uuid_size;
		// the strings after a structure end with two zero bytes
		constexpr std::size_t smbios_string_set_end = 2;

		// room for this many disk extents of the system volume (one unless it spans disks)
		constexpr std::size_t volume_extent_room = 8;
		// GetIfTable2 rows that may name the machine: wired Ethernet and Wi-Fi
		constexpr IFTYPE if_type_ethernet = IF_TYPE_ETHERNET_CSMACD;
		constexpr IFTYPE if_type_wireless = IF_TYPE_IEEE80211;
		// a network card's PnP instance id starts with its bus: only built-in PCI cards name the machine
		constexpr std::wstring_view pci_instance_prefix = L"PCI\\";
		constexpr std::wstring_view network_class_key =
			L"SYSTEM\\CurrentControlSet\\Control\\Network\\{4D36E972-E325-11CE-BFC1-08002BE10318}\\";
		constexpr std::wstring_view network_connection_subkey = L"\\Connection";
		constexpr std::wstring_view pnp_instance_value = L"PnPInstanceId";
		constexpr std::wstring_view cryptography_key = L"SOFTWARE\\Microsoft\\Cryptography";
		constexpr std::wstring_view machine_guid_value = L"MachineGuid";
		constexpr std::wstring_view processor_key = L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0";
		constexpr std::wstring_view processor_name_value = L"ProcessorNameString";
		constexpr std::wstring_view edid_value = L"EDID";
		// GUID_DEVINTERFACE_MONITOR (devguid / ntddvdeo), spelled here so no initguid translation unit is needed
		constexpr GUID monitor_interface_class = {0xe6f07b5f, 0xee97, 0x4a90, {0xb0, 0x76, 0x33, 0xf5, 0x7b, 0xf4, 0xea, 0xa7}};
		constexpr POINT primary_origin = {0, 0};
		// DXGI's own software adapter (Microsoft Basic Render Driver) names no hardware
		constexpr UINT microsoft_vendor_id = 0x1414;

		struct handle_closer
		{
			void operator()(HANDLE handle) const
			{
				CloseHandle(handle);
			}
		};
		using unique_handle = std::unique_ptr<void, handle_closer>;

		struct device_list_closer
		{
			void operator()(HDEVINFO list) const
			{
				SetupDiDestroyDeviceInfoList(list);
			}
		};
		using unique_device_list = std::unique_ptr<void, device_list_closer>;

		struct key_closer
		{
			void operator()(HKEY key) const
			{
				RegCloseKey(key);
			}
		};
		using unique_key = std::unique_ptr<std::remove_pointer_t<HKEY>, key_closer>;

		struct table_freer
		{
			void operator()(MIB_IF_TABLE2* table) const
			{
				FreeMibTable(table);
			}
		};

		struct com_releaser
		{
			void operator()(IUnknown* object) const
			{
				object->Release();
			}
		};
		template <typename com_type>
		using com_ptr = std::unique_ptr<com_type, com_releaser>;

		// Opens a device or volume with no access rights: enough for the query IOCTLs, and no admin needed.
		unique_handle open_for_query(const std::wstring& path)
		{
			HANDLE handle = CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0,
			                            nullptr);
			if (handle == INVALID_HANDLE_VALUE)
			{
				report_reader_failure("CreateFileW", GetLastError());
				return nullptr;
			}
			return unique_handle(handle);
		}

		// Text from a wide OS string, as UTF-8.
		std::string utf8_of(std::wstring_view wide)
		{
			if (wide.empty())
			{
				return {};
			}
			const int size = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0,
			                                     nullptr, nullptr);
			std::string out(static_cast<std::size_t>(std::max(size, 0)), '\0');
			WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), size, nullptr,
			                    nullptr);
			return out;
		}

		// A REG_SZ value under HKLM in the 64-bit view, or nothing.
		std::optional<std::wstring> machine_string(std::wstring_view key, std::wstring_view value, bool report)
		{
			const std::wstring key_text(key);
			const std::wstring value_text(value);
			constexpr DWORD flags = RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY;
			DWORD bytes = 0;
			LSTATUS status = RegGetValueW(HKEY_LOCAL_MACHINE, key_text.c_str(), value_text.c_str(), flags, nullptr,
			                              nullptr, &bytes);
			if (status != ERROR_SUCCESS || bytes == 0)
			{
				if (report)
				{
					report_reader_failure("RegGetValueW", status);
				}
				return std::nullopt;
			}
			std::wstring out(bytes / sizeof(wchar_t), L'\0');
			status = RegGetValueW(HKEY_LOCAL_MACHINE, key_text.c_str(), value_text.c_str(), flags, nullptr, out.data(),
			                      &bytes);
			if (status != ERROR_SUCCESS)
			{
				if (report)
				{
					report_reader_failure("RegGetValueW", status);
				}
				return std::nullopt;
			}
			if (const std::size_t terminator = out.find(L'\0'); terminator != std::wstring::npos)
			{
				out.resize(terminator); // the byte count includes the terminating zero
			}
			return out;
		}

		// The disk number the system volume lives on.
		std::optional<DWORD> system_disk_number()
		{
			std::wstring system_directory(MAX_PATH, L'\0');
			const UINT length = GetSystemDirectoryW(system_directory.data(), static_cast<UINT>(system_directory.size()));
			if (length == 0 || length >= system_directory.size())
			{
				report_reader_failure("GetSystemDirectoryW", GetLastError());
				return std::nullopt;
			}
			const unique_handle volume = open_for_query(std::format(L"\\\\.\\{}:", system_directory[0]));
			if (!volume)
			{
				return std::nullopt;
			}
			std::vector<std::uint8_t> extents(sizeof(VOLUME_DISK_EXTENTS) + volume_extent_room * sizeof(DISK_EXTENT));
			DWORD returned = 0;
			if (!DeviceIoControl(volume.get(), IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, nullptr, 0, extents.data(),
			                     static_cast<DWORD>(extents.size()), &returned, nullptr))
			{
				report_reader_failure("IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS", GetLastError());
				return std::nullopt;
			}
			const auto* found = reinterpret_cast<const VOLUME_DISK_EXTENTS*>(extents.data());
			if (found->NumberOfDiskExtents == 0)
			{
				return std::nullopt;
			}
			return found->Extents[0].DiskNumber;
		}

		// The built-in card's PnP bus check: true for a PCI card, false for USB and anything unreadable.
		bool is_pci_card(const GUID& interface_guid)
		{
			const std::wstring guid = std::format(
				L"{{{:08X}-{:04X}-{:04X}-{:02X}{:02X}-{:02X}{:02X}{:02X}{:02X}{:02X}{:02X}}}", interface_guid.Data1,
				interface_guid.Data2, interface_guid.Data3, interface_guid.Data4[0], interface_guid.Data4[1],
				interface_guid.Data4[2], interface_guid.Data4[3], interface_guid.Data4[4], interface_guid.Data4[5],
				interface_guid.Data4[6], interface_guid.Data4[7]);
			const std::wstring key = std::wstring(network_class_key) + guid + std::wstring(network_connection_subkey);
			const std::optional<std::wstring> instance = machine_string(key, pnp_instance_value, false);
			if (!instance.has_value() || instance->size() < pci_instance_prefix.size())
			{
				return false;
			}
			return CompareStringOrdinal(instance->data(), static_cast<int>(pci_instance_prefix.size()),
			                            pci_instance_prefix.data(), static_cast<int>(pci_instance_prefix.size()),
			                            TRUE) == CSTR_EQUAL;
		}

		// The device interface path of the primary monitor.
		std::optional<std::wstring> primary_monitor_interface()
		{
			const HMONITOR monitor = MonitorFromPoint(primary_origin, MONITOR_DEFAULTTOPRIMARY);
			MONITORINFOEXW info{};
			info.cbSize = sizeof(info);
			if (monitor == nullptr || !GetMonitorInfoW(monitor, &info))
			{
				report_reader_failure("GetMonitorInfoW", GetLastError());
				return std::nullopt;
			}
			DISPLAY_DEVICEW device{};
			device.cb = sizeof(device);
			if (!EnumDisplayDevicesW(info.szDevice, 0, &device, EDD_GET_DEVICE_INTERFACE_NAME))
			{
				report_reader_failure("EnumDisplayDevicesW", GetLastError());
				return std::nullopt;
			}
			return std::wstring(device.DeviceID);
		}

		// The EDID of the monitor device whose interface path is `wanted`.
		std::optional<std::vector<std::uint8_t>> edid_of(HDEVINFO list, const std::wstring& wanted)
		{
			for (DWORD index = 0;; ++index)
			{
				SP_DEVICE_INTERFACE_DATA interface_data{};
				interface_data.cbSize = sizeof(interface_data);
				if (!SetupDiEnumDeviceInterfaces(list, nullptr, &monitor_interface_class, index, &interface_data))
				{
					return std::nullopt;
				}
				DWORD detail_bytes = 0;
				SetupDiGetDeviceInterfaceDetailW(list, &interface_data, nullptr, 0, &detail_bytes, nullptr);
				if (detail_bytes < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W))
				{
					continue;
				}
				std::vector<std::uint8_t> detail_storage(detail_bytes);
				auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(detail_storage.data());
				detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
				SP_DEVINFO_DATA device{};
				device.cbSize = sizeof(device);
				if (!SetupDiGetDeviceInterfaceDetailW(list, &interface_data, detail, detail_bytes, nullptr, &device))
				{
					continue;
				}
				if (CompareStringOrdinal(detail->DevicePath, -1, wanted.c_str(), -1, TRUE) != CSTR_EQUAL)
				{
					continue;
				}
				const HKEY opened = SetupDiOpenDevRegKey(list, &device, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
				if (opened == INVALID_HANDLE_VALUE)
				{
					report_reader_failure("SetupDiOpenDevRegKey", GetLastError());
					return std::nullopt;
				}
				const unique_key key(opened);
				const std::wstring value(edid_value);
				DWORD bytes = 0;
				LSTATUS status = RegQueryValueExW(key.get(), value.c_str(), nullptr, nullptr, nullptr, &bytes);
				if (status != ERROR_SUCCESS || bytes == 0)
				{
					report_reader_failure("RegQueryValueExW", status);
					return std::nullopt;
				}
				std::vector<std::uint8_t> edid(bytes);
				status = RegQueryValueExW(key.get(), value.c_str(), nullptr, nullptr, edid.data(), &bytes);
				if (status != ERROR_SUCCESS)
				{
					report_reader_failure("RegQueryValueExW", status);
					return std::nullopt;
				}
				edid.resize(bytes);
				return edid;
			}
		}
	} // namespace

	namespace os
	{
		std::optional<std::string> system_uuid()
		{
			const UINT size = GetSystemFirmwareTable(smbios_provider, 0, nullptr, 0);
			if (size <= raw_smbios_header_size)
			{
				report_reader_failure("GetSystemFirmwareTable", GetLastError());
				return std::nullopt;
			}
			std::vector<std::uint8_t> table(size);
			if (GetSystemFirmwareTable(smbios_provider, 0, table.data(), size) != size)
			{
				report_reader_failure("GetSystemFirmwareTable", GetLastError());
				return std::nullopt;
			}
			std::uint32_t length = 0;
			std::copy_n(table.begin() + raw_smbios_length_offset, sizeof(length), reinterpret_cast<std::uint8_t*>(&length));
			const std::size_t end = std::min<std::size_t>(table.size(), raw_smbios_header_size + length);
			std::size_t at = raw_smbios_header_size;
			while (at + smbios_structure_header_size <= end)
			{
				const std::uint8_t type = table[at];
				const std::uint8_t formatted = table[at + 1];
				if (type == smbios_end_of_table || formatted < smbios_structure_header_size)
				{
					return std::nullopt;
				}
				if (type == smbios_system_information && formatted >= smbios_uuid_end && at + smbios_uuid_end <= end)
				{
					return net::canonical_machine_hex(std::span<const std::uint8_t>(table).subspan(
						at + smbios_uuid_offset, smbios_uuid_size));
				}
				// skip the formatted area, then the string set up to its double zero
				std::size_t strings = at + formatted;
				while (strings + 1 < end && !(table[strings] == 0 && table[strings + 1] == 0))
				{
					++strings;
				}
				at = strings + smbios_string_set_end;
			}
			return std::nullopt;
		}

		std::optional<std::string> boot_disk_serial()
		{
			const std::optional<DWORD> disk = system_disk_number();
			if (!disk.has_value())
			{
				return std::nullopt;
			}
			const unique_handle drive = open_for_query(std::format(L"\\\\.\\PhysicalDrive{}", *disk));
			if (!drive)
			{
				return std::nullopt;
			}
			STORAGE_PROPERTY_QUERY query{};
			query.PropertyId = StorageDeviceProperty;
			query.QueryType = PropertyStandardQuery;
			STORAGE_DESCRIPTOR_HEADER header{};
			DWORD returned = 0;
			if (!DeviceIoControl(drive.get(), IOCTL_STORAGE_QUERY_PROPERTY, &query, sizeof(query), &header, sizeof(header),
			                     &returned, nullptr) ||
			    header.Size < sizeof(STORAGE_DEVICE_DESCRIPTOR))
			{
				report_reader_failure("IOCTL_STORAGE_QUERY_PROPERTY", GetLastError());
				return std::nullopt;
			}
			std::vector<std::uint8_t> descriptor(header.Size);
			if (!DeviceIoControl(drive.get(), IOCTL_STORAGE_QUERY_PROPERTY, &query, sizeof(query), descriptor.data(),
			                     static_cast<DWORD>(descriptor.size()), &returned, nullptr))
			{
				report_reader_failure("IOCTL_STORAGE_QUERY_PROPERTY", GetLastError());
				return std::nullopt;
			}
			const auto* device = reinterpret_cast<const STORAGE_DEVICE_DESCRIPTOR*>(descriptor.data());
			const DWORD offset = device->SerialNumberOffset;
			if (offset == 0 || offset >= returned)
			{
				return std::nullopt; // the driver reports no serial
			}
			const auto first = descriptor.begin() + offset;
			const auto last = std::find(first, descriptor.begin() + returned, std::uint8_t{0});
			return net::canonical_machine_text(std::string(first, last));
		}

		std::optional<std::string> nic_mac()
		{
			MIB_IF_TABLE2* raw_table = nullptr;
			const DWORD status = GetIfTable2(&raw_table);
			if (status != NO_ERROR)
			{
				report_reader_failure("GetIfTable2", status);
				return std::nullopt;
			}
			const std::unique_ptr<MIB_IF_TABLE2, table_freer> table(raw_table);
			std::vector<nic_candidate> candidates;
			for (ULONG index = 0; index < table->NumEntries; ++index)
			{
				const MIB_IF_ROW2& row = table->Table[index];
				const bool wanted_type = row.Type == if_type_ethernet || row.Type == if_type_wireless;
				if (!row.InterfaceAndOperStatusFlags.HardwareInterface || !wanted_type ||
				    row.PhysicalAddressLength != mac_bytes || !is_pci_card(row.InterfaceGuid))
				{
					continue;
				}
				nic_candidate candidate;
				std::copy_n(std::begin(row.PermanentPhysicalAddress), mac_bytes, candidate.permanent.begin());
				candidate.wireless = row.Type == if_type_wireless;
				candidates.push_back(candidate);
			}
			return pick_nic(candidates);
		}

		std::optional<std::string> os_install_id()
		{
			const std::optional<std::wstring> guid = machine_string(cryptography_key, machine_guid_value, true);
			if (!guid.has_value())
			{
				return std::nullopt;
			}
			return net::canonical_machine_text(utf8_of(*guid));
		}

		std::optional<std::string> monitor_serial()
		{
			const std::optional<std::wstring> wanted = primary_monitor_interface();
			if (!wanted.has_value())
			{
				return std::nullopt;
			}
			const HDEVINFO opened = SetupDiGetClassDevsW(&monitor_interface_class, nullptr, nullptr,
			                                             DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
			if (opened == INVALID_HANDLE_VALUE)
			{
				report_reader_failure("SetupDiGetClassDevsW", GetLastError());
				return std::nullopt;
			}
			const unique_device_list list(opened);
			const std::optional<std::vector<std::uint8_t>> edid = edid_of(list.get(), *wanted);
			if (!edid.has_value())
			{
				return std::nullopt;
			}
			return monitor_serial_of_edid(*edid);
		}

		std::optional<std::string> cpu_brand()
		{
			const std::optional<std::wstring> name = machine_string(processor_key, processor_name_value, true);
			if (!name.has_value())
			{
				return std::nullopt;
			}
			return utf8_of(*name);
		}

		std::vector<net::gpu_adapter_ids> gpu_adapters()
		{
			std::vector<net::gpu_adapter_ids> adapters;
			IDXGIFactory1* raw_factory = nullptr;
			const HRESULT created = CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&raw_factory));
			if (FAILED(created))
			{
				report_reader_failure("CreateDXGIFactory1", created);
				return adapters;
			}
			const com_ptr<IDXGIFactory1> factory(raw_factory);
			for (UINT index = 0;; ++index)
			{
				IDXGIAdapter1* raw_adapter = nullptr;
				const HRESULT enumerated = factory->EnumAdapters1(index, &raw_adapter);
				if (enumerated == DXGI_ERROR_NOT_FOUND)
				{
					break; // past the last adapter
				}
				if (FAILED(enumerated) || raw_adapter == nullptr)
				{
					report_reader_failure("EnumAdapters1", enumerated);
					break; // the list is unreadable from here on
				}
				const com_ptr<IDXGIAdapter1> adapter(raw_adapter);
				DXGI_ADAPTER_DESC1 description{};
				if (FAILED(adapter->GetDesc1(&description)))
				{
					continue;
				}
				if ((description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0 || description.VendorId == microsoft_vendor_id)
				{
					continue;
				}
				adapters.push_back(net::gpu_adapter_ids{static_cast<std::uint16_t>(description.VendorId),
				                                        static_cast<std::uint16_t>(description.DeviceId)});
			}
			return adapters;
		}
	} // namespace os

} // namespace hb::client::machine_identity

#endif // _WIN32
