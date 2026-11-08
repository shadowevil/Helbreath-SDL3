#include "shared/net/machine_profile.h"

#include "shared/net/protocol.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <format>
#include <system_error>
#include <utility>

namespace hb::shared::net
{

	namespace
	{
		// Separates this digest from every other SHA-256 use; bump the digit if the canonical form ever changes.
		constexpr std::string_view part_domain_tag = "hb.part.v1";
		constexpr std::uint64_t mebibytes_per_gibibyte = 1024;
		constexpr char text_space = ' ';
		constexpr std::string_view gpu_separator = ",";
		constexpr char field_separator = ':';
		// characters that separate the digits of an id ("0000-...", "00:00:..") and say nothing about the machine
		constexpr std::string_view id_separators = "-: .";
		// MAC first-octet bits: multicast (bit 0) and locally administered (bit 1) - neither names a card
		constexpr std::uint8_t mac_multicast_bit = 0x01;
		constexpr std::uint8_t mac_local_bit = 0x02;
		constexpr std::size_t mac_hex_digits = 12;
		constexpr int hex_radix = 16;
		// the longest run of one repeated character the server's placeholder set pre-digests (a UUID's 32 digits and
		// a GUID's 36 characters are the longest ids a client reads)
		constexpr std::size_t placeholder_repeat_max_length = 64;

		// Placeholders a vendor leaves in a field it never filled (canonical form: uppercase, single spaces).
		constexpr std::array<std::string_view, 22> placeholder_texts = {
			"TO BE FILLED BY O.E.M.", "DEFAULT STRING", "NONE", "N/A", "NA", "NOT SPECIFIED", "NOT APPLICABLE",
			"NOT AVAILABLE", "UNKNOWN", "INVALID", "OEM", "O.E.M.", "SYSTEM SERIAL NUMBER", "SYSTEM PRODUCT NAME",
			"BASE BOARD SERIAL NUMBER", "CHASSIS SERIAL NUMBER", "SERIAL", "SN", "123456789", "0123456789", "1234567890",
			"12345678"};
		// SMBIOS UUIDs that firmware ships unset
		constexpr std::array<std::string_view, 1> placeholder_uuids = {"03000200040005000006000700080009"};
		// EDID u32 serials that mean "no serial"
		constexpr std::array<std::string_view, 1> placeholder_monitor_serials = {"01010101"};
		// the characters a repeated-run placeholder is made of, after canonicalisation
		constexpr std::array<char, 3> placeholder_repeat_chars = {'0', 'F', 'X'};
		// the GUID text form of the all-zero and all-F ids (os_install_id is read as text)
		constexpr std::array<std::string_view, 2> placeholder_guid_texts = {"00000000-0000-0000-0000-000000000000",
		                                                                    "FFFFFFFF-FFFF-FFFF-FFFF-FFFFFFFFFFFF"};
		// RAM that reads as nothing
		constexpr std::string_view placeholder_ram = "0";

		[[nodiscard]] bool is_space(char value)
		{
			return std::isspace(static_cast<unsigned char>(value)) != 0;
		}

		[[nodiscard]] std::string without_separators(std::string_view text)
		{
			std::string out;
			out.reserve(text.size());
			for (const char value : text)
			{
				if (id_separators.find(value) == std::string_view::npos)
				{
					out.push_back(value);
				}
			}
			return out;
		}

		// Empty, or one character repeated (all zeros, all F, ...), once the separators are gone.
		[[nodiscard]] bool is_blank_or_repeated(std::string_view text)
		{
			const std::string stripped = without_separators(text);
			return stripped.empty() || std::ranges::all_of(stripped, [&stripped](char value) { return value == stripped[0]; });
		}

		[[nodiscard]] bool is_listed_text(std::string_view text)
		{
			return std::ranges::find(placeholder_texts, text) != placeholder_texts.end();
		}

		// The general rule every strong text field follows.
		[[nodiscard]] bool is_placeholder_text(std::string_view text)
		{
			return is_blank_or_repeated(text) || is_listed_text(text);
		}

		[[nodiscard]] bool is_placeholder_mac(std::string_view canonical)
		{
			if (canonical.size() != mac_hex_digits || is_blank_or_repeated(canonical))
			{
				return true;
			}
			unsigned int octet = 0;
			const std::string_view first_octet = canonical.substr(0, hb::shared::password::hex_digits_per_byte);
			const auto [end, failure] =
				std::from_chars(first_octet.data(), first_octet.data() + first_octet.size(), octet, hex_radix);
			if (failure != std::errc() || end != first_octet.data() + first_octet.size())
			{
				return true; // not hex: not a MAC
			}
			return (octet & (mac_multicast_bit | mac_local_bit)) != 0;
		}

		// "<mfg>:<product>:<serial>" -> the serial; the whole text when it is not in that shape.
		[[nodiscard]] std::string_view monitor_serial_of(std::string_view canonical)
		{
			const std::size_t first = canonical.find(field_separator);
			const std::size_t second = first == std::string_view::npos ? first : canonical.find(field_separator, first + 1);
			return second == std::string_view::npos ? std::string_view{} : canonical.substr(second + 1);
		}

		// Every (kind, digest) the server refuses as a placeholder, sorted for a binary search. Built once.
		using placeholder_entry = std::pair<std::uint8_t, machine_part_digest>;

		[[nodiscard]] std::vector<placeholder_entry> build_placeholder_digests()
		{
			std::vector<placeholder_entry> entries;
			const auto add = [&entries](machine_part kind, std::string_view canonical)
			{ entries.emplace_back(static_cast<std::uint8_t>(kind), machine_part_digest_of(kind, canonical)); };
			for (std::size_t slot = 0; slot < machine_part_count; ++slot)
			{
				const machine_part kind = machine_part_at(slot);
				add(kind, "");
				if (!is_strong_part(kind) || kind == machine_part::monitor_serial)
				{
					continue; // generic values and the composite monitor id cannot be listed whole
				}
				for (const std::string_view text : placeholder_texts)
				{
					add(kind, text);
				}
				for (const char repeated : placeholder_repeat_chars)
				{
					for (std::size_t length = 1; length <= placeholder_repeat_max_length; ++length)
					{
						add(kind, std::string(length, repeated));
					}
				}
			}
			for (const std::string_view uuid : placeholder_uuids)
			{
				add(machine_part::system_uuid, uuid);
			}
			for (const std::string_view guid : placeholder_guid_texts)
			{
				add(machine_part::os_install_id, guid);
			}
			add(machine_part::ram_total, placeholder_ram);
			std::ranges::sort(entries);
			return entries;
		}
	} // namespace

	void machine_profile::set(machine_part kind, const machine_part_digest& value)
	{
		parts[static_cast<std::size_t>(static_cast<std::uint8_t>(kind) - first_machine_part)] = value;
		present_mask = static_cast<std::uint16_t>(present_mask | machine_part_bit(kind));
		placeholder_mask = static_cast<std::uint16_t>(placeholder_mask & ~machine_part_bit(kind));
	}

	void machine_profile::clear(machine_part kind, bool was_placeholder)
	{
		parts[static_cast<std::size_t>(static_cast<std::uint8_t>(kind) - first_machine_part)] = machine_part_digest{};
		present_mask = static_cast<std::uint16_t>(present_mask & ~machine_part_bit(kind));
		if (was_placeholder)
		{
			placeholder_mask = static_cast<std::uint16_t>(placeholder_mask | machine_part_bit(kind));
		}
	}

	std::size_t machine_profile::strong_count() const
	{
		std::size_t count = 0;
		for (std::size_t slot = 0; slot < machine_part_count; ++slot)
		{
			const machine_part kind = machine_part_at(slot);
			if (is_strong_part(kind) && has(kind))
			{
				++count;
			}
		}
		return count;
	}

	std::string canonical_machine_text(std::string_view raw)
	{
		std::string out;
		out.reserve(raw.size());
		bool pending_space = false;
		for (const char value : raw)
		{
			if (is_space(value) || value == '\0')
			{
				pending_space = !out.empty();
				continue;
			}
			if (pending_space)
			{
				out.push_back(text_space);
				pending_space = false;
			}
			out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(value))));
		}
		return out;
	}

	std::string canonical_machine_hex(std::span<const std::uint8_t> bytes)
	{
		std::string out;
		out.reserve(bytes.size() * hb::shared::password::hex_digits_per_byte);
		for (const std::uint8_t byte : bytes)
		{
			out += std::format("{:02X}", byte);
		}
		return out;
	}

	std::string canonical_ram_total(std::uint64_t mebibytes)
	{
		return std::to_string((mebibytes + mebibytes_per_gibibyte - 1) / mebibytes_per_gibibyte);
	}

	std::string canonical_cpu_model(std::string_view brand, std::uint32_t logical_cores)
	{
		return std::format("{}|{}", canonical_machine_text(brand), logical_cores);
	}

	std::string canonical_gpu_model(std::span<const gpu_adapter_ids> adapters)
	{
		std::vector<std::string> ids;
		ids.reserve(adapters.size());
		for (const gpu_adapter_ids& adapter : adapters)
		{
			ids.push_back(std::format("{:04X}:{:04X}", adapter.vendor_id, adapter.device_id));
		}
		std::ranges::sort(ids);
		std::string out;
		for (const std::string& id : ids)
		{
			if (!out.empty())
			{
				out += gpu_separator;
			}
			out += id;
		}
		return out;
	}

	std::string canonical_monitor_serial(std::uint16_t manufacturer_id, std::uint16_t product_code,
	                                     std::optional<std::string_view> serial_text, std::uint32_t serial_number)
	{
		const std::string serial =
			serial_text.has_value() ? canonical_machine_text(*serial_text) : std::format("{:08X}", serial_number);
		return std::format("{:04X}:{:04X}:{}", manufacturer_id, product_code, serial);
	}

	bool is_machine_placeholder(machine_part kind, std::string_view canonical)
	{
		switch (kind)
		{
		case machine_part::system_uuid:
			return is_placeholder_text(canonical) ||
			       std::ranges::find(placeholder_uuids, canonical) != placeholder_uuids.end();
		case machine_part::nic_mac:
			return is_placeholder_mac(canonical);
		case machine_part::monitor_serial:
		{
			const std::string_view serial = monitor_serial_of(canonical);
			return is_placeholder_text(serial) ||
			       std::ranges::find(placeholder_monitor_serials, serial) != placeholder_monitor_serials.end();
		}
		case machine_part::boot_disk_serial:
		case machine_part::os_install_id:
			return is_placeholder_text(canonical);
		case machine_part::cpu_model:
		case machine_part::gpu_model:
			return canonical.empty();
		case machine_part::ram_total:
			return canonical.empty() || canonical == placeholder_ram;
		}
		return true;
	}

	machine_part_digest machine_part_digest_of(machine_part kind, std::string_view canonical)
	{
		std::vector<std::uint8_t> bytes;
		bytes.reserve(part_domain_tag.size() + 1 + canonical.size());
		bytes.insert(bytes.end(), part_domain_tag.begin(), part_domain_tag.end());
		bytes.push_back(static_cast<std::uint8_t>(kind));
		bytes.insert(bytes.end(), canonical.begin(), canonical.end());
		return hb::shared::password::sha256(bytes);
	}

	bool is_placeholder_digest(machine_part kind, const machine_part_digest& digest)
	{
		static const std::vector<placeholder_entry> entries = build_placeholder_digests();
		return std::ranges::binary_search(entries, placeholder_entry{static_cast<std::uint8_t>(kind), digest});
	}

	std::size_t drop_placeholder_digests(machine_profile& profile)
	{
		std::size_t dropped = 0;
		for (std::size_t slot = 0; slot < machine_part_count; ++slot)
		{
			const machine_part kind = machine_part_at(slot);
			if (profile.has(kind) && is_placeholder_digest(kind, profile.digest(kind)))
			{
				profile.clear(kind, true);
				++dropped;
			}
		}
		return dropped;
	}

#ifdef DEF_CLAUDE_TESTING
	bool self_test_machine_profile()
	{
		hb::shared::util::self_test_checks check;

		check(canonical_machine_text("  Intel(R)   Core(TM)\ti7  ") == "INTEL(R) CORE(TM) I7",
		      "machine profile: canonical text trims, collapses whitespace, uppercases");
		const std::array<std::uint8_t, 3> raw_bytes = {0x0a, 0xbc, 0x01};
		check(canonical_machine_hex(raw_bytes) == "0ABC01", "machine profile: canonical hex is uppercase, no separators");
		constexpr std::uint64_t usable_16_gib = 16 * mebibytes_per_gibibyte - 213;
		check(canonical_ram_total(usable_16_gib) == "16" && canonical_ram_total(8 * mebibytes_per_gibibyte) == "8",
		      "machine profile: RAM rounds up to a whole GiB");
		const std::array<gpu_adapter_ids, 2> adapters = {gpu_adapter_ids{0x8086, 0x46a6}, gpu_adapter_ids{0x10de, 0x2520}};
		check(canonical_gpu_model(adapters) == "10DE:2520,8086:46A6", "machine profile: GPU ids sorted, joined");
		check(canonical_cpu_model("amd ryzen", 16) == "AMD RYZEN|16", "machine profile: CPU brand and cores");
		check(canonical_monitor_serial(0x10ac, 0x4321, std::string_view("abc 123"), 0) == "10AC:4321:ABC 123" &&
		          canonical_monitor_serial(0x10ac, 0x4321, std::nullopt, 0x1a2b) == "10AC:4321:00001A2B",
		      "machine profile: monitor id, descriptor first");

		check(is_machine_placeholder(machine_part::system_uuid, "00000000000000000000000000000000") &&
		          is_machine_placeholder(machine_part::system_uuid, "03000200040005000006000700080009") &&
		          !is_machine_placeholder(machine_part::system_uuid, "4C4C4544004B3510804BC4C04F524E32"),
		      "machine profile: UUID placeholders");
		check(is_machine_placeholder(machine_part::boot_disk_serial, canonical_machine_text("To be filled by O.E.M.")) &&
		          is_machine_placeholder(machine_part::boot_disk_serial, "") &&
		          !is_machine_placeholder(machine_part::boot_disk_serial, "S4EWNX0R123456"),
		      "machine profile: listed and blank text placeholders");
		check(is_machine_placeholder(machine_part::nic_mac, "000000000000") &&
		          is_machine_placeholder(machine_part::nic_mac, "02AABBCCDDEE") &&
		          is_machine_placeholder(machine_part::nic_mac, "01AABBCCDDEE") &&
		          !is_machine_placeholder(machine_part::nic_mac, "A4BB6D112233"),
		      "machine profile: MAC placeholders (zero, local, multicast)");
		check(is_machine_placeholder(machine_part::os_install_id, "00000000-0000-0000-0000-000000000000") &&
		          !is_machine_placeholder(machine_part::os_install_id, "6F1C2B4E-1111-4A2B-9C3D-0123456789AB"),
		      "machine profile: install id placeholders");
		check(is_machine_placeholder(machine_part::monitor_serial, "10AC:4321:00000000") &&
		          is_machine_placeholder(machine_part::monitor_serial, "10AC:4321:01010101") &&
		          !is_machine_placeholder(machine_part::monitor_serial, "10AC:4321:ABC 123"),
		      "machine profile: monitor serial placeholders");
		check(!is_machine_placeholder(machine_part::ram_total, "8") && is_machine_placeholder(machine_part::ram_total, "0"),
		      "machine profile: a one-digit RAM total is not a placeholder");

		machine_profile profile;
		profile.set(machine_part::system_uuid, machine_part_digest_of(machine_part::system_uuid, "0000"));
		profile.set(machine_part::nic_mac, machine_part_digest_of(machine_part::nic_mac, "A4BB6D112233"));
		profile.set(machine_part::os_install_id,
		            machine_part_digest_of(machine_part::os_install_id, "00000000-0000-0000-0000-000000000000"));
		profile.set(machine_part::ram_total, machine_part_digest_of(machine_part::ram_total, "16"));
		check(drop_placeholder_digests(profile) == 2 && !profile.has(machine_part::system_uuid) &&
		          !profile.has(machine_part::os_install_id) && profile.has(machine_part::nic_mac) &&
		          profile.strong_count() == 1 &&
		          (profile.placeholder_mask & machine_part_bit(machine_part::system_uuid)) != 0,
		      "machine profile: the server drops placeholder digests and marks them");

		// the wire: the block rides login_request after the build token, and refuses a short or bad block as absent
		login_request request;
		request.name = "alice";
		request.password = "secret";
		request.build = client_build_token{};
		request.profile = profile;
		const message sent = request.serialize();
		check(sent.payload.size() == message_id_size + account_name_size + account_password_size +
		                                 client_build_token_size + machine_profile_wire_size,
		      "machine profile wire: login_request is 308 bytes with the block");
		const std::optional<login_request> read_back = login_request::deserialize(sent);
		check(read_back.has_value() && read_back->profile.has_value() && *read_back->profile == profile,
		      "machine profile wire: the block round-trips");
		message short_block = sent;
		short_block.payload.resize(short_block.payload.size() - 1);
		const std::optional<login_request> short_read = login_request::deserialize(short_block);
		check(short_read.has_value() && short_read->build.has_value() && !short_read->profile.has_value(),
		      "machine profile wire: a short block is absent, the request still reads");
		message bad_version = sent;
		bad_version.payload[message_id_size + account_name_size + account_password_size + client_build_token_size] = 2;
		const std::optional<login_request> version_read = login_request::deserialize(bad_version);
		check(version_read.has_value() && !version_read->profile.has_value(),
		      "machine profile wire: an unknown version is absent");
		message overlap = sent;
		const std::size_t placeholder_at = message_id_size + account_name_size + account_password_size +
		                                   client_build_token_size + sizeof(std::uint8_t) * 2 + sizeof(std::uint16_t);
		overlap.payload[placeholder_at] = static_cast<std::uint8_t>(profile.present_mask & 0xFF);
		const std::optional<login_request> overlap_read = login_request::deserialize(overlap);
		check(overlap_read.has_value() && !overlap_read->profile.has_value(),
		      "machine profile wire: overlapping masks are absent");
		// a newer client's wider block: its extra parts are read past and dropped, the known ones kept
		constexpr std::size_t wider_parts = machine_part_count + 2;
		constexpr std::uint8_t extra_parts_bits = 0x03; // parts 9 and 10, in the present mask's high byte
		const std::size_t block_at = message_id_size + account_name_size + account_password_size + client_build_token_size;
		const std::size_t present_high_at = block_at + sizeof(std::uint8_t) * 2 + sizeof(std::uint8_t);
		message wider = sent;
		wider.payload[block_at + sizeof(std::uint8_t)] = static_cast<std::uint8_t>(wider_parts);
		wider.payload[present_high_at] = extra_parts_bits;
		wider.payload.resize(wider.payload.size() + (wider_parts - machine_part_count) * machine_part_digest_size, 0xAB);
		const std::optional<login_request> wider_read = login_request::deserialize(wider);
		check(wider_read.has_value() && wider_read->profile.has_value() && *wider_read->profile == profile,
		      "machine profile wire: a block of 10 parts reads its first 8 and drops the rest");
		message narrower = sent;
		narrower.payload[block_at + sizeof(std::uint8_t)] = static_cast<std::uint8_t>(machine_part_count - 1);
		const std::optional<login_request> narrower_read = login_request::deserialize(narrower);
		check(narrower_read.has_value() && !narrower_read->profile.has_value(),
		      "machine profile wire: a block of fewer parts than this build knows is absent");
		message too_wide = sent;
		too_wide.payload[block_at + sizeof(std::uint8_t)] = static_cast<std::uint8_t>(machine_profile_max_parts + 1);
		const std::optional<login_request> too_wide_read = login_request::deserialize(too_wide);
		check(too_wide_read.has_value() && !too_wide_read->profile.has_value(),
		      "machine profile wire: a block over the part cap is absent");

		// the result-switched trailing reads
		login_response ok_reply;
		ok_reply.result = login_result::ok;
		ok_reply.ledger_id = 0x0102030405060708ULL;
		const std::optional<login_response> ok_read = login_response::deserialize(ok_reply.serialize());
		check(ok_read.has_value() && ok_read->ledger_id == ok_reply.ledger_id && ok_read->server_window == 0,
		      "login_response: ok carries the ledger id, never a window");
		login_response suspended;
		suspended.result = login_result::account_suspended;
		suspended.suspended_until = 1'800'000'000;
		const std::optional<login_response> suspended_read = login_response::deserialize(suspended.serialize());
		check(suspended_read.has_value() && suspended_read->suspended_until == suspended.suspended_until &&
		          suspended_read->ledger_id == 0,
		      "login_response: account_suspended carries its end time");
		login_response skew;
		skew.result = login_result::clock_skew;
		skew.server_window = 29'000'000;
		const std::optional<login_response> skew_read = login_response::deserialize(skew.serialize());
		check(skew_read.has_value() && skew_read->server_window == skew.server_window,
		      "login_response: clock_skew still carries the window");
		enter_game_request enter;
		enter.account = "alice";
		enter.password = "secret";
		enter.character = "Alice";
		enter.build = client_build_token{};
		enter.ledger_id = 77;
		const std::optional<enter_game_request> enter_read = enter_game_request::deserialize(enter.serialize());
		check(enter_read.has_value() && enter_read->ledger_id == std::optional<std::uint64_t>(77),
		      "enter_game_request: the ledger id round-trips");
		enter_game_response enter_suspended;
		enter_suspended.result = enter_game_result::account_suspended;
		enter_suspended.suspended_until = 1'900'000'000;
		const std::optional<enter_game_response> enter_suspended_read =
			enter_game_response::deserialize(enter_suspended.serialize());
		check(enter_suspended_read.has_value() &&
		          enter_suspended_read->suspended_until == enter_suspended.suspended_until &&
		          enter_suspended_read->server_window == 0,
		      "enter_game_response: account_suspended carries its end time");
		preload_request preload;
		preload.ticket = std::string(ticket_hex_size, 'a');
		preload.connection_id = 4242;
		const std::optional<preload_request> preload_read = preload_request::deserialize(preload.serialize());
		check(preload_read.has_value() && preload_read->connection_id == preload.connection_id,
		      "preload_request: the connection id round-trips");
		return check.ok();
	}
#endif

} // namespace hb::shared::net
